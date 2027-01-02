/*
 * HeroManagerTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Analyzers/HeroManager.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/GameLibrary.h"
#include "lib/CSkillHandler.h"
#include "lib/callback/CCallback.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"

namespace
{
const PlayerColor BOT(0);

class Nullkiller2_Analyzers_HeroManagerLevelUp : public NullkillerTest
{
protected:
	/// With one town only the hero with the army is a main hero, with two both are
	void startGame(int ownTowns = 1, const std::string & fighterType = "orrin", FactionID faction = FactionID::CASTLE)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(BOT)
			.playerActive(PlayerColor(1))
			.town({9, 5, 0}, faction, BOT)
			.town({30, 30, 0}, faction, PlayerColor(1))
			.hero({14, 12, 0}, HeroTypeID(HeroTypeID::decode(fighterType)), BOT)
			.hero({15, 12, 0}, HeroTypeID(HeroTypeID::decode("valeska")), BOT);
		if(ownTowns > 1)
			builder.town({20, 5, 0}, faction, BOT);
		startWithMap(std::move(builder));

		for(auto * hero : findAll<CGHeroInstance>())
		{
			const bool carriesArmy = hero->getHeroTypeID() == HeroTypeID(HeroTypeID::decode(fighterType));
			hero->clearSlots();
			ASSERT_TRUE(hero->setCreature(SlotID(0), CreatureID(CreatureID::decode("pikeman")), carriesArmy ? 1000 : 1));
			(carriesArmy ? fighter : support) = hero;
		}

		client = std::make_unique<GameHandlerTestClient>(gameState(), BOT);
		callback = makeCallback(BOT, client.get());
		gateway = makeGateway(callback);
		gateway->nullkiller->heroManager->update();
	}

	/// The skill the bot takes, for a hero who has `owned` at basic level
	SecondarySkill chosen(CGHeroInstance * hero, const std::vector<SecondarySkill> & owned, const std::vector<SecondarySkill> & offered)
	{
		hero->secSkills.clear();
		for(const auto & skill : owned)
			hero->setSecSkillLevel(skill, MasteryLevel::BASIC, ChangeValueMode::ABSOLUTE);

		const NK2AI::HeroPtr heroPtr(hero, callback.get());
		return offered.at(gateway->nullkiller->heroManager->selectBestSkillIndex(heroPtr, offered));
	}

	/// Gives a blacksmith to every town of the player, the one of a Rampart sells the First Aid Tent
	void buildBlacksmith(PlayerColor owner)
	{
		for(auto * town : findAll<CGTownInstance>())
		{
			if(town->getOwner() == owner)
			{
				town->addBuilding(BuildingID::BLACKSMITH);
				ASSERT_TRUE(town->isWarMachineAvailable(ArtifactID::FIRST_AID_TENT));
			}
		}
	}

	/// Puts the hero into the garrison of one of the bot's towns
	void garrison(CGHeroInstance * hero)
	{
		for(auto * town : findAll<CGTownInstance>())
		{
			if(town->getOwner() == BOT)
			{
				// a town takes only a hero standing on its entrance
				hero->setAnchorPos(hero->convertFromVisitablePos(town->visitablePos()));
				town->setGarrisonedHero(hero);
				gateway->nullkiller->heroManager->update();
				return;
			}
		}
	}

	CGHeroInstance * fighter = nullptr;
	CGHeroInstance * support = nullptr;
	std::unique_ptr<GameHandlerTestClient> client;
	std::shared_ptr<CCallback> callback;
	std::unique_ptr<NK2AI::AIGateway> gateway;
};
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, theFightingHeroTakesCombatSkills)
{
	startGame();

	EXPECT_EQ(chosen(fighter, {SecondarySkill::LEADERSHIP}, {SecondarySkill::SCOUTING, SecondarySkill::ARCHERY}), SecondarySkill::ARCHERY);
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::DIPLOMACY, SecondarySkill::OFFENCE}), SecondarySkill::OFFENCE);
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::ARMORER, SecondarySkill::DIPLOMACY}), SecondarySkill::DIPLOMACY)
		<< "monsters that join are free army";
	EXPECT_EQ(chosen(fighter, {SecondarySkill::NECROMANCY}, {SecondarySkill::INTELLIGENCE, SecondarySkill::NECROMANCY}), SecondarySkill::NECROMANCY);
	EXPECT_EQ(chosen(fighter, {SecondarySkill::MYSTICISM}, {SecondarySkill::EAGLE_EYE, SecondarySkill::MYSTICISM}), SecondarySkill::MYSTICISM)
		<< "a useless skill must not take a free slot";
	// neither level-up table lists Resistance, like a skill a mod adds
	EXPECT_EQ(chosen(fighter, {SecondarySkill::EAGLE_EYE}, {SecondarySkill::EAGLE_EYE, SecondarySkill::RESISTANCE}), SecondarySkill::RESISTANCE);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, theFightingHeroTakesTheRunesOfAModdedTown)
{
	startGame();
	const SecondarySkill runes(SecondarySkill::decode("vcmi-test:runes"));

	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::DIPLOMACY, runes}), runes);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, theFightingHeroWithRunesTakesRuneloreBeforeRaisingOtherSkills)
{
	startGame();
	const SecondarySkill runes(SecondarySkill::decode("vcmi-test:runes"));
	const SecondarySkill runelore(SecondarySkill::decode("vcmi-test:runelore"));
	const std::vector<SecondarySkill> owned = {runes, SecondarySkill::OFFENCE, SecondarySkill::EARTH_MAGIC};

	// every skill on offer, as with the whole list on level-up
	std::vector<SecondarySkill> wholeList = owned;
	wholeList.push_back(runelore);
	fighter->secSkills.clear();

	for(int i = 0; i < LIBRARY->skillh->size(); i++)
	{
		if(!vstd::contains(wholeList, SecondarySkill(i)) && fighter->canLearnSkillOnLevelUp(SecondarySkill(i)))
			wholeList.emplace_back(i);
	}

	EXPECT_EQ(chosen(fighter, owned, wholeList), runelore);

	auto withRunelore = owned;
	withRunelore.push_back(runelore);
	EXPECT_NE(chosen(fighter, withRunelore, wholeList), runelore) << "only the first level comes early";
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, aSupportHeroTakesEconomyAndMovementSkills)
{
	startGame();

	EXPECT_EQ(chosen(support, {}, {SecondarySkill::OFFENCE, SecondarySkill::ESTATES}), SecondarySkill::ESTATES);
	EXPECT_EQ(chosen(support, {}, {SecondarySkill::INTELLIGENCE, SecondarySkill::DIPLOMACY}), SecondarySkill::DIPLOMACY);
	EXPECT_EQ(chosen(support, {SecondarySkill::OFFENCE}, {SecondarySkill::EAGLE_EYE, SecondarySkill::OFFENCE}), SecondarySkill::OFFENCE);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, aSupportHeroTakesEstatesBeforeRaisingLogistics)
{
	startGame();

	// every skill on offer, as for the starting skills picked at hire
	std::vector<SecondarySkill> wholeList = {SecondarySkill::LOGISTICS};
	support->secSkills.clear();

	for(int i = 0; i < LIBRARY->skillh->size(); i++)
	{
		if(SecondarySkill(i) != SecondarySkill::LOGISTICS && support->canLearnSkillOnLevelUp(SecondarySkill(i)))
			wholeList.emplace_back(i);
	}

	EXPECT_EQ(chosen(support, {}, wholeList), SecondarySkill::LOGISTICS);
	EXPECT_EQ(chosen(support, {SecondarySkill::LOGISTICS}, wholeList), SecondarySkill::ESTATES);
	EXPECT_EQ(chosen(support, {SecondarySkill::LOGISTICS, SecondarySkill::ESTATES}, wholeList), SecondarySkill::LOGISTICS);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, aSupportHeroKeepsTheRolledPrimarySkill)
{
	startGame();

	const NK2AI::HeroPtr heroPtr(support, callback.get());
	EXPECT_EQ(gateway->nullkiller->heroManager->selectPrimarySkill(heroPtr, PrimarySkill::ATTACK), std::nullopt);
}

TEST(Nullkiller2_Analyzers_HeroManager, armyCarrierBeatsBetterHeroProfileForMainRole)
{
	constexpr uint64_t strongestArmy = 10000;

	EXPECT_GT(
		NK2AI::evaluateMainHeroRoleScore(5.0f, strongestArmy, strongestArmy),
		NK2AI::evaluateMainHeroRoleScore(40.0f, strongestArmy / 20, strongestArmy))
		<< "the hero carrying the army should not be treated as a scout just because another hero has better skills";
}

TEST(Nullkiller2_Analyzers_HeroManager, heroProfileBreaksSimilarArmyTies)
{
	constexpr uint64_t strongestArmy = 10000;

	EXPECT_GT(
		NK2AI::evaluateMainHeroRoleScore(30.0f, strongestArmy, strongestArmy),
		NK2AI::evaluateMainHeroRoleScore(20.0f, strongestArmy, strongestArmy))
		<< "normal hero profile scoring should still decide between comparable army carriers";
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, aSecondMainHeroSittingInATownTakesSupportSkills)
{
	startGame(2);
	garrison(support);
	ASSERT_EQ(gateway->nullkiller->heroManager->getHeroRoleOrDefaultInefficient(support), NK2AI::HeroRole::MAIN);

	EXPECT_EQ(chosen(support, {}, {SecondarySkill::OFFENCE, SecondarySkill::ESTATES}), SecondarySkill::ESTATES);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, afterThreeWeeksOnlyOneHeroStaysAMainHero)
{
	startGame(2);
	auto & heroManager = *gateway->nullkiller->heroManager;

	gameState()->day = 21;
	heroManager.update();
	EXPECT_EQ(heroManager.getHeroRoleOrDefaultInefficient(support), NK2AI::HeroRole::MAIN);

	gameState()->day = 22;
	heroManager.update();
	EXPECT_EQ(heroManager.getHeroRoleOrDefaultInefficient(fighter), NK2AI::HeroRole::MAIN);
	EXPECT_EQ(heroManager.getHeroRoleOrDefaultInefficient(support), NK2AI::HeroRole::SCOUT);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, theHeroWithTheBiggestArmyFightsAlsoFromATown)
{
	startGame();
	garrison(fighter);

	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::ESTATES, SecondarySkill::OFFENCE}), SecondarySkill::OFFENCE);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, aSupportHeroLeavesEstatesThatWouldNotBePaid)
{
	startGame();
	JsonNode earners;
	earners.Integer() = 1;
	gameState()->getMap().overrideGameSetting(EGameSettings::HEROES_SKILL_GOLD_EARNERS, earners);
	fighter->setSecSkillLevel(SecondarySkill::ESTATES, MasteryLevel::BASIC, ChangeValueMode::ABSOLUTE);

	EXPECT_EQ(chosen(support, {}, {SecondarySkill::ESTATES, SecondarySkill::OFFENCE}), SecondarySkill::OFFENCE);
	EXPECT_EQ(chosen(support, {}, {SecondarySkill::ESTATES, SecondarySkill::EAGLE_EYE}), SecondarySkill::EAGLE_EYE)
		<< "even a useless skill is worth more";

	fighter->setSecSkillLevel(SecondarySkill::ESTATES, MasteryLevel::NONE, ChangeValueMode::ABSOLUTE);
	EXPECT_EQ(chosen(support, {}, {SecondarySkill::ESTATES, SecondarySkill::OFFENCE}), SecondarySkill::ESTATES);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, fromTheWholeListAStartedSkillIsFinishedFirst)
{
	startGame();

	std::vector<SecondarySkill> wholeList = {SecondarySkill::EARTH_MAGIC};
	// without the skills he starts with, which he is then able to learn as new ones
	fighter->secSkills.clear();

	for(int i = 0; i < LIBRARY->skillh->size(); i++)
	{
		if(SecondarySkill(i) != SecondarySkill::EARTH_MAGIC && fighter->canLearnSkillOnLevelUp(SecondarySkill(i)))
			wholeList.emplace_back(i);
	}

	EXPECT_EQ(chosen(fighter, {SecondarySkill::EARTH_MAGIC}, wholeList), SecondarySkill::EARTH_MAGIC);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, aLongRandomOfferIsNotTheWholeList)
{
	startGame();

	EXPECT_EQ(chosen(fighter, {SecondarySkill::EARTH_MAGIC}, {SecondarySkill::EARTH_MAGIC, SecondarySkill::LOGISTICS, SecondarySkill::LEADERSHIP, SecondarySkill::SCOUTING}),
		SecondarySkill::LOGISTICS);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, anOwnedSkillThatGrantsALevelBeatsAUselessOne)
{
	startGame();

	const SecondarySkill granting(SecondarySkill::decode("vcmi-test:levelGranting"));
	ASSERT_TRUE(granting.toSkill()->grantsLevelUp());

	EXPECT_EQ(chosen(support, {SecondarySkill::EAGLE_EYE, granting}, {SecondarySkill::EAGLE_EYE, granting}), granting);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, onlyTheFightingHeroTakesASkillThatGrantsALevelFirst)
{
	startGame();

	const SecondarySkill granting(SecondarySkill::decode("vcmi-test:levelGranting"));
	ASSERT_TRUE(granting.toSkill()->grantsLevelUp());

	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::EARTH_MAGIC, granting}), granting);
	EXPECT_EQ(chosen(support, {}, {SecondarySkill::LOGISTICS, granting}), SecondarySkill::LOGISTICS);

	// at the level limit the skill grants no level
	fighter->level = gameState()->getHeroLevelLimit();
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::EARTH_MAGIC, granting}), SecondarySkill::EARTH_MAGIC);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, theHeroSpecialtyCountsForASkill)
{
	// Orrin's specialty is archery
	startGame();

	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::OFFENCE, SecondarySkill::ARCHERY}), SecondarySkill::ARCHERY);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, theFightingHeroTakesFirstAidOnlyWithATent)
{
	startGame();
	ASSERT_EQ(fighter->getArt(ArtifactPosition::MACH3), nullptr);
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::FIRST_AID, SecondarySkill::AIR_MAGIC}), SecondarySkill::AIR_MAGIC);

	NewArtifact tent;
	tent.artHolder = fighter->id;
	tent.artId = ArtifactID::FIRST_AID_TENT;
	tent.pos = ArtifactPosition::MACH3;
	gameState()->apply(tent);

	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::FIRST_AID, SecondarySkill::AIR_MAGIC}), SecondarySkill::FIRST_AID);
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::FIRST_AID, SecondarySkill::ARMORER}), SecondarySkill::ARMORER);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, theFightingHeroTakesFirstAidWhenAnOwnTownSellsTheTent)
{
	// the blacksmith of a Castle sells the ballista, the one of a Rampart the tent
	startGame(1, "orrin", FactionID::RAMPART);
	buildBlacksmith(PlayerColor(1));
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::FIRST_AID, SecondarySkill::AIR_MAGIC}), SecondarySkill::AIR_MAGIC);

	buildBlacksmith(BOT);
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::FIRST_AID, SecondarySkill::AIR_MAGIC}), SecondarySkill::FIRST_AID);
	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::FIRST_AID, SecondarySkill::ARMORER}), SecondarySkill::ARMORER);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, anotherWarMachineInTheTentSlotIsNoReasonForFirstAid)
{
	startGame(1, "orrin", FactionID::RAMPART);
	buildBlacksmith(BOT);

	// a mod may give its own war machine the slot of the tent
	auto * cart = gameState()->getMap().createArtifact(ArtifactID::AMMO_CART);
	// CGHeroInstance::putArtifact asserts that the artifact fits the slot
	fighter->CArtifactSet::putArtifact(ArtifactPosition::MACH3, cart);
	ASSERT_NE(fighter->getArt(ArtifactPosition::MACH3), nullptr);

	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::FIRST_AID, SecondarySkill::AIR_MAGIC}), SecondarySkill::AIR_MAGIC);
}

TEST_F(Nullkiller2_Analyzers_HeroManagerLevelUp, aWizardTakesWisdomBeforeOffense)
{
	startGame(1, "solmyr");

	EXPECT_EQ(chosen(fighter, {}, {SecondarySkill::OFFENCE, SecondarySkill::WISDOM}), SecondarySkill::WISDOM);
}
