/*
 * AIGatewayDialogTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "NullkillerTest.h"

#include "lib/AsyncRunner.h"
#include "lib/CPlayerState.h"
#include "lib/IGameSettings.h"
#include "lib/callback/IClient.h"
#include "lib/mapObjects/army/CCommanderInstance.h"
#include "lib/networkPacks/PacksForServer.h"

namespace
{
const PlayerColor PLAYER = PlayerColor(0);

/// Records answers that AI sends to the server
class AnswerRecordingClient : public IClient
{
public:
	std::vector<QuestionAnswer> answers;

	std::optional<BattleAction> makeSurrenderRetreatDecision(PlayerColor, const BattleID &, const BattleStateInfoForRetreat &) override
	{
		return std::nullopt;
	}

	int sendRequest(const CPackForServer & request, PlayerColor, bool) override
	{
		if(const auto * answer = dynamic_cast<const QuestionAnswer *>(&request))
			answers.push_back(*answer);
		return static_cast<int>(answers.size());
	}
};

class Nullkiller2_AIGatewayDialog : public NullkillerTest
{
protected:
	/// Answer of the bot to a level-up of its only hero, who starts with the given base skills
	int answerToLevelUp(const std::string & heroType, bool choosePrimary, const std::array<int, GameConstants::PRIMARY_SKILLS> & primaries, PrimarySkill rolled)
	{
		overrideSettingBeforeInit(EGameSettings::HEROES_LEVELUP_CHOOSE_PRIMARY_SKILL, choosePrimary);

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false).playerActive(PLAYER).hero({5, 5, 0}, HeroTypeID(HeroTypeID::decode(heroType)), PLAYER);
		startWithMap(std::move(builder));

		AnswerRecordingClient client;
		auto gateway = makeGateway(PLAYER, &client);
		auto * hero = findHeroByOwner(PLAYER);

		for(int i = 0; i < GameConstants::PRIMARY_SKILLS; ++i)
			hero->setPrimarySkill(PrimarySkill(i), primaries[i], ChangeValueMode::ABSOLUTE);

		gateway->heroGotLevel(hero, rolled, {SecondarySkill::ESTATES, SecondarySkill::OFFENCE}, false, QuestionID(7));
		gateway->asyncTasks->wait();
		// server would resolve the question once it applies the answer
		gateway->status.removeQuestion(QuestionID(7));

		return client.answers.at(0).reply.value();
	}

	/// Skill the bot takes for the commander of its only hero, who knows the given levels of the secondary skills
	ui32 commanderSkillTaken(const std::vector<ui8> & levels, const std::vector<ui32> & offered)
	{
		overrideSettingBeforeInit(EGameSettings::MODULE_COMMANDERS, true);

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false).playerActive(PLAYER).hero({5, 5, 0}, HeroTypeID(0), PLAYER);
		startWithMap(std::move(builder));

		AnswerRecordingClient client;
		auto gateway = makeGateway(PLAYER, &client);
		auto * commander = findHeroByOwner(PLAYER)->getCommander();
		commander->secondarySkills = levels;

		gateway->commanderGotLevel(commander, offered, false, QuestionID(8));
		gateway->asyncTasks->wait();
		gateway->status.removeQuestion(QuestionID(8));

		return offered.at(client.answers.at(0).reply.value());
	}
};

/// The second of the two offered skills, plus two for every step of the primary choice
int withPrimary(PrimarySkill primary)
{
	return 1 + 2 * (primary.getNum() + 1);
}
}

/// Dialogs such as commander resurrection are not caused by a visit, so AI has no target tile for them
TEST_F(Nullkiller2_AIGatewayDialog, answersDialogWithoutTargetTile)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false).playerActive(PLAYER).hero({5, 5, 0}, HeroTypeID(0), PLAYER);
	startWithMap(std::move(builder));

	AnswerRecordingClient client;
	auto gateway = makeGateway(PLAYER, &client);

	gateway->showBlockingDialog("resurrect commander?", {}, QuestionID(55), 0, false, true, false);
	gateway->asyncTasks->wait();

	ASSERT_EQ(client.answers.size(), 1u);
	EXPECT_EQ(client.answers.front().questionID, QuestionID(55));
	EXPECT_EQ(client.answers.front().reply, 1);

	// server would resolve the question once it applies the answer
	gateway->status.removeQuestion(QuestionID(55));
}

TEST_F(Nullkiller2_AIGatewayDialog, theMainHeroTakesExperienceFromAChestUnderGoldPressure)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false).playerActive(PLAYER).hero({5, 5, 0}, HeroTypeID(0), PLAYER).town({9, 5, 0}, FactionID::CASTLE, PLAYER);
	startWithMap(std::move(builder));
	// dwellings with creatures to buy and no gold
	auto * town = findAll<CGTownInstance>().front();
	town->addBuilding(BuildingID::DWELL_LVL_7);
	town->creatures.at(6).second = {town->getTown()->creatures.at(6).front()};
	grantResources(PLAYER, GameResID::GOLD, -gameState()->players.at(PLAYER).resources[GameResID::GOLD]);

	AnswerRecordingClient client;
	auto gateway = makeGateway(PLAYER, &client);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);
	ASSERT_TRUE(ai.buildAnalyzer->isGoldPressureOverMax());

	const auto * hero = findHeroByOwner(PLAYER);
	ai.setActive(hero, hero->visitablePos());
	const std::vector<Component> chest = {Component(ComponentType::RESOURCE, GameResID(GameResID::GOLD), 1000), Component(ComponentType::EXPERIENCE, 500)};
	gateway->showBlockingDialog("treasure chest", chest, QuestionID(7), 0, true, false, false);
	gateway->asyncTasks->wait();
	gateway->status.removeQuestion(QuestionID(7));

	// the components are numbered from 1, experience is the second
	ASSERT_EQ(client.answers.size(), 1u);
	EXPECT_EQ(client.answers.front().reply, 2);
}

// commander skills: attack, defense, health, damage, speed, spell power; 100 + n is the n-th special ability

TEST_F(Nullkiller2_AIGatewayDialog, aNewCommanderLearnsHealthTowardsASecondAttack)
{
	EXPECT_EQ(commanderSkillTaken({0, 0, 0, 0, 0, 0}, {0, 1, 2, 3, 4, 5}), ECommander::HEALTH);
}

TEST_F(Nullkiller2_AIGatewayDialog, aCommanderRaisesTheLowerSkillOfTheWantedAbility)
{
	EXPECT_EQ(commanderSkillTaken({0, 0, 2, 1, 0, 0}, {0, 1, 2, 3, 4, 5}), ECommander::DAMAGE);
}

TEST_F(Nullkiller2_AIGatewayDialog, aCommanderTakesASpecialAbilityOnceOffered)
{
	EXPECT_EQ(commanderSkillTaken({0, 0, 4, 4, 0, 0}, {0, 1, 2, 3, 4, 5, 109}), 109);
}

// the base skills below are what the hero has when asked: with the primary choice on, the rolled one is not raised yet

TEST_F(Nullkiller2_AIGatewayDialog, aMightHeroRaisesTheLowerOfAttackAndDefense)
{
	EXPECT_EQ(answerToLevelUp("orrin", true, {3, 2, 1, 1}, PrimarySkill::ATTACK), withPrimary(PrimarySkill::DEFENSE));
}

TEST_F(Nullkiller2_AIGatewayDialog, theRolledSkillIsNotCountedAsAlreadyGained)
{
	// attack and defense are equal until the answer, so attack is taken
	EXPECT_EQ(answerToLevelUp("orrin", true, {3, 3, 1, 1}, PrimarySkill::DEFENSE), withPrimary(PrimarySkill::ATTACK));
}

TEST_F(Nullkiller2_AIGatewayDialog, aMagicHeroRaisesTheLowerOfPowerAndKnowledge)
{
	EXPECT_EQ(answerToLevelUp("solmyr", true, {1, 0, 4, 2}, PrimarySkill::ATTACK), withPrimary(PrimarySkill::KNOWLEDGE));
}

TEST_F(Nullkiller2_AIGatewayDialog, theAnswerIsTheSkillAloneWhenTheGameRollsThePrimary)
{
	EXPECT_EQ(answerToLevelUp("orrin", false, {3, 3, 1, 1}, PrimarySkill::DEFENSE), 1);
}

TEST_F(Nullkiller2_AIGatewayDialog, planningWaitsForAnUnansweredQuestion)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false).playerActive(PLAYER).hero({5, 5, 0}, HeroTypeID(0), PLAYER);
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(PLAYER);
	// e.g. a level-up from a building, answered on another thread
	gateway->status.addQuestion(QuestionID(7), "Hero got a level");

	auto planning = std::async(std::launch::async, [&gateway]() { NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller); });
	EXPECT_EQ(planning.wait_for(std::chrono::milliseconds(500)), std::future_status::timeout);

	gateway->status.attemptedAnsweringQuestion(QuestionID(7), 1);
	gateway->status.receivedAnswerConfirmation(1, 1);
	planning.get();
}
