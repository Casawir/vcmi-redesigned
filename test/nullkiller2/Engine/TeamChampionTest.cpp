/*
 * TeamChampionTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIUtility.h"
#include "AI/Nullkiller2/Analyzers/BuildAnalyzer.h"
#include "AI/Nullkiller2/Behaviors/GatherArmyBehavior.h"
#include "AI/Nullkiller2/Engine/TeamChampion.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/AsyncRunner.h"
#include "lib/CPlayerState.h"
#include "lib/StartInfo.h"
#include "lib/callback/CCallback.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/networkPacks/PacksForClient.h"

namespace
{
const PlayerColor HELPER(0);
const PlayerColor CHAMPION(1);
const PlayerColor ENEMY(2);
const PlayerColor OTHER_HELPER(3);

class Nullkiller2_Engine_TeamChampion : public NullkillerTest
{
protected:
	std::optional<PlayerColor> human;

	// every player but `human` is a bot
	void configurePlayer(PlayerSettings & settings) const override
	{
		if(settings.color != human)
			settings.connectedPlayerIDs.clear();
	}

	/// Three allies against one enemy; CHAMPION has two towns, the others one, HELPER's with a marketplace
	void startTeamGame(bool withHeroes = false, bool secondHelperTown = false)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(HELPER)
			.playerActive(CHAMPION)
			.playerActive(ENEMY)
			.playerActive(OTHER_HELPER)
			.team(HELPER, TeamID(0))
			.team(CHAMPION, TeamID(0))
			.team(ENEMY, TeamID(1))
			.team(OTHER_HELPER, TeamID(0))
			.town({9, 5, 0}, FactionID::CASTLE, HELPER)
			.town({20, 5, 0}, FactionID::CASTLE, CHAMPION)
			.town({20, 20, 0}, FactionID::CASTLE, CHAMPION)
			.town({30, 30, 0}, FactionID::CASTLE, ENEMY)
			.town({9, 20, 0}, FactionID::CASTLE, OTHER_HELPER);
		if(secondHelperTown)
			builder.town({9, 28, 0}, FactionID::CASTLE, HELPER);
		if(withHeroes)
		{
			builder.hero({14, 12, 0}, HeroTypeID(HeroTypeID::decode("orrin")), HELPER)
				.heroEquipped({{ArtifactPosition::RIGHT_HAND, ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight"))}})
				.heroBackpack({ArtifactID(ArtifactID::decode("greaterGnollsFlail"))})
				.hero({15, 12, 0}, HeroTypeID(HeroTypeID::decode("valeska")), CHAMPION)
				.heroEquipped({{ArtifactPosition::RIGHT_HAND, ArtifactID(ArtifactID::decode("centaurAxe"))}});
		}
		startWithMap(std::move(builder));

		for(auto * town : findAll<CGTownInstance>())
			if(town->getOwner() == HELPER)
				town->addBuilding(BuildingID::MARKETPLACE);

		grantResources(HELPER, GameResID::GOLD, 20000 - goldOf(HELPER));
		client = std::make_unique<GameHandlerTestClient>(gameState(), HELPER);
		callback = makeCallback(HELPER, client.get());
		gateway = makeGateway(callback);
	}

	std::vector<CGTownInstance *> findHelperTowns()
	{
		std::vector<CGTownInstance *> result;
		for(auto * town : findAll<CGTownInstance>())
			if(town->getOwner() == HELPER)
				result.push_back(town);
		return result;
	}

	/// Both heroes get only pikemen
	void giveArmies(int helperCount, int championCount)
	{
		const CreatureID pikeman(CreatureID::decode("pikeman"));

		for(const auto & [owner, count] : {std::pair{HELPER, helperCount}, std::pair{CHAMPION, championCount}})
		{
			auto * hero = findHeroByOwner(owner);
			hero->clearSlots();
			ASSERT_TRUE(hero->setCreature(SlotID(0), pikeman, count));
		}
	}

	static ArtifactID armorOfTheDamned()
	{
		return ArtifactID(ArtifactID::decode("armorOfTheDamned"));
	}

	static ArtifactID centaurAxe()
	{
		return ArtifactID(ArtifactID::decode("centaurAxe"));
	}

	void give(const CGHeroInstance & hero, ArtifactID artifact, ArtifactPosition position)
	{
		NewArtifact pack;
		pack.artHolder = hero.id;
		pack.artId = artifact;
		pack.pos = position;
		gameState()->apply(pack);
	}

	/// The helper's hero wears a set, one part of which is a weapon, and carries an axe; the champion's hero has no artifacts
	void startWithACombinedArtifact()
	{
		startTeamGame(true);
		auto * giver = findHeroByOwner(HELPER);
		giveArmies(10, 10);
		findHeroByOwner(CHAMPION)->removeArtifact(ArtifactPosition::RIGHT_HAND);
		giver->removeArtifact(ArtifactPosition::RIGHT_HAND);
		giver->removeArtifact(ArtifactPosition::BACKPACK_START);
		give(*giver, armorOfTheDamned(), ArtifactPosition::TORSO);
		give(*giver, centaurAxe(), ArtifactPosition::BACKPACK_START);
	}

	/// The helper's hero walks onto the champion's hero
	void handOver(const CGHeroInstance & giver, const CGHeroInstance & receiver)
	{
		callback->moveHero(&giver, receiver.anchorPos(), false, EPathfindingLayer::LAND);
		gateway->heroExchangeStarted(giver.id, receiver.id, QuestionID(1));
		gateway->asyncTasks->wait();
		gateway->status.removeQuestion(QuestionID(1));
	}

	int stockOf(PlayerColor player, GameResID resource)
	{
		return gameState()->players.at(player).resources[resource];
	}

	int goldOf(PlayerColor player)
	{
		return stockOf(player, GameResID::GOLD);
	}

	void setStock(PlayerColor player, GameResID resource, int amount)
	{
		grantResources(player, resource, amount - stockOf(player, resource));
	}

	std::unique_ptr<GameHandlerTestClient> client;
	std::shared_ptr<CCallback> callback;
	std::unique_ptr<NK2AI::AIGateway> gateway;
};
}

TEST_F(Nullkiller2_Engine_TeamChampion, theAllyWithMoreTownsIsTheChampion)
{
	startTeamGame();

	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*callback, HELPER), CHAMPION);
	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*makeCallback(CHAMPION, client.get()), CHAMPION), std::nullopt);
	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*makeCallback(ENEMY, client.get()), ENEMY), std::nullopt);
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperLeavesExperienceNearTheChampionToIt)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(HELPER)
		.playerActive(CHAMPION)
		.team(HELPER, TeamID(0))
		.team(CHAMPION, TeamID(0))
		.town({5, 5, 0}, FactionID::CASTLE, HELPER)
		.town({30, 5, 0}, FactionID::CASTLE, CHAMPION)
		.town({30, 30, 0}, FactionID::CASTLE, CHAMPION)
		.hero({5, 12, 0}, HeroTypeID(0), HELPER)
		.pandora({12, 12, 0})
		.pandora({24, 12, 0})
		.resource({26, 12, 0}, GameResID::GOLD);
	startWithMap(std::move(builder));
	revealMap(HELPER);
	client = std::make_unique<GameHandlerTestClient>(gameState(), HELPER);
	callback = makeCallback(HELPER, client.get());
	gateway = makeGateway(callback);
	const auto * hero = findHeroByOwner(HELPER);

	const auto objectAt = [&](const int3 & tile)
	{
		return callback->getVisitableObjs(tile).front();
	};

	EXPECT_TRUE(NK2AI::shouldVisit(gateway->nullkiller.get(), hero, objectAt({12, 12, 0})));
	EXPECT_FALSE(NK2AI::shouldVisit(gateway->nullkiller.get(), hero, objectAt({24, 12, 0})));
	EXPECT_TRUE(NK2AI::shouldVisit(gateway->nullkiller.get(), hero, objectAt({26, 12, 0}))) << "resources are not left behind";
	EXPECT_FALSE(NK2AI::TeamChampion::leftForChampion(*makeCallback(CHAMPION, client.get()), CHAMPION, *objectAt({24, 12, 0})));
}

TEST_F(Nullkiller2_Engine_TeamChampion, aHumanAllyHasNoChampionWhileTheAiPlaysForThem)
{
	human = HELPER;
	startTeamGame();

	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*callback, HELPER), std::nullopt);
	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*makeCallback(OTHER_HELPER, client.get()), OTHER_HELPER), CHAMPION);
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperSendsItsSpareGoldToTheChampion)
{
	startTeamGame();
	setStock(CHAMPION, GameResID::GOLD, 0);

	NK2AI::TeamChampion::sendSpareResources(*gateway->nullkiller);

	EXPECT_EQ(goldOf(HELPER), NK2AI::TeamChampion::keptByHelper()[GameResID::GOLD]);
	EXPECT_EQ(goldOf(CHAMPION), 20000 - goldOf(HELPER));
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperFillsTheChampionOnlyUpToItsStock)
{
	startTeamGame();
	setStock(CHAMPION, GameResID::GOLD, 10000);
	setStock(CHAMPION, GameResID::WOOD, 0);
	setStock(CHAMPION, GameResID::GEMS, 40);
	setStock(HELPER, GameResID::WOOD, 100);
	setStock(HELPER, GameResID::GEMS, 40);

	NK2AI::TeamChampion::sendSpareResources(*gateway->nullkiller);

	EXPECT_EQ(goldOf(CHAMPION), 15000);
	EXPECT_EQ(goldOf(HELPER), 15000);
	EXPECT_EQ(stockOf(CHAMPION, GameResID::WOOD), 30);
	EXPECT_EQ(stockOf(HELPER, GameResID::WOOD), 70);
	EXPECT_EQ(stockOf(CHAMPION, GameResID::GEMS), 40);
	EXPECT_EQ(stockOf(HELPER, GameResID::GEMS), 40);
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperKeepsWhatItsTownsStillNeedAlsoAfterBuildingToday)
{
	startTeamGame();
	setStock(CHAMPION, GameResID::GOLD, 0);
	setStock(HELPER, GameResID::GOLD, 12000);
	// the resources are sent at the end of a turn, when the town has built already
	for(auto * town : findAll<CGTownInstance>())
		if(town->getOwner() == HELPER)
			town->built = 1;
	NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller);

	NK2AI::TeamChampion::sendSpareResources(*gateway->nullkiller);

	EXPECT_EQ(goldOf(HELPER), 12000);
	EXPECT_EQ(goldOf(CHAMPION), 0);
}

TEST_F(Nullkiller2_Engine_TeamChampion, aMissingPrerequisiteIsCountedOnce)
{
	startTeamGame();
	auto * town = findHelperTowns().front();
	// City Hall and the Resource Silo then lack the Marketplace only
	for(const auto building : {BuildingID::TAVERN, BuildingID::TOWN_HALL, BuildingID::MAGES_GUILD_1, BuildingID::BLACKSMITH})
		town->addBuilding(building);

	const auto pendingCosts = [&]()
	{
		NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller);
		return gateway->nullkiller->buildAnalyzer->getPendingCosts();
	};

	const TResources withMarketplace = pendingCosts();
	town->removeBuilding(BuildingID::MARKETPLACE);

	EXPECT_EQ(pendingCosts(), withMarketplace + town->getTown()->buildings.at(BuildingID::MARKETPLACE)->resources);
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperKeepsNothingForASecondCapitol)
{
	startTeamGame(false, true);
	const auto towns = findHelperTowns();
	ASSERT_EQ(towns.size(), 2u);
	// the Capitol is then the next building of both town halls
	for(auto * town : towns)
		for(const auto building : {BuildingID::TOWN_HALL, BuildingID::CITY_HALL})
			town->addBuilding(building);
	towns.front()->addBuilding(BuildingID::CAPITOL);

	const auto pendingCosts = [&]()
	{
		NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller);
		return gateway->nullkiller->buildAnalyzer->getPendingCosts();
	};

	const TResources kept = pendingCosts();
	towns.back()->forbiddenBuildings.insert(BuildingID::CAPITOL);

	EXPECT_EQ(kept, pendingCosts());
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperPlansToBringItsArmyToTheChampionsHero)
{
	startTeamGame(true);
	auto * receiver = findHeroByOwner(CHAMPION);
	giveArmies(2000, 10);
	preparePlanning(*gateway);

	const auto goals = NK2AI::Goals::GatherArmyBehavior().decompose(gateway->nullkiller.get());

	EXPECT_TRUE(std::ranges::any_of(goals, [&](const NK2AI::Goals::TSubgoal & goal)
	{
		return goal->toString().find("Hero exchange for " + receiver->getNameTextID()) != std::string::npos;
	}));
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperDoesNotPlanADeliveryThatWouldMoveNothing)
{
	startTeamGame(true);
	auto * giver = findHeroByOwner(HELPER);
	auto * receiver = findHeroByOwner(CHAMPION);
	giver->removeArtifact(ArtifactPosition::RIGHT_HAND);
	giver->removeArtifact(ArtifactPosition::BACKPACK_START);
	giveArmies(2000, 1);
	const auto plansDelivery = [&]
	{
		preparePlanning(*gateway);
		return std::ranges::any_of(NK2AI::Goals::GatherArmyBehavior().decompose(gateway->nullkiller.get()), [&](const NK2AI::Goals::TSubgoal & goal)
		{
			return goal->toString().find("Hero exchange for " + receiver->getNameTextID()) != std::string::npos;
		});
	};
	ASSERT_TRUE(plansDelivery());

	// all seven slots taken, none by pikemen
	const std::array creatures{"halberdier", "archer", "griffin", "swordsman", "monk", "cavalier", "angel"};
	receiver->clearSlots();
	for(int slot = 0; slot < creatures.size(); ++slot)
		ASSERT_TRUE(receiver->setCreature(SlotID(slot), CreatureID(CreatureID::decode(creatures[slot])), 1));
	EXPECT_FALSE(plansDelivery()) << "no free and no matching slot";

	// one archangel is worth more than the helper can spare
	giveArmies(1, 1);
	giver->clearSlots();
	ASSERT_TRUE(giver->setCreature(SlotID(0), CreatureID(CreatureID::decode("archangel")), 2));
	EXPECT_FALSE(plansDelivery()) << "no whole creature to spare";
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperAtTheChampionsHeroHandsOverWhatItCanSpare)
{
	startTeamGame(true);
	auto * giver = findHeroByOwner(HELPER);
	auto * receiver = findHeroByOwner(CHAMPION);
	giveArmies(2000, 10);
	const CreatureID archangel(CreatureID::decode("archangel"));
	ASSERT_TRUE(giver->setCreature(SlotID(1), archangel, 5));
	const uint64_t before = receiver->getArmyStrength();
	// moving onto the ally's hero opens the exchange in which the hand-over happens
	callback->moveHero(giver, receiver->anchorPos(), false, EPathfindingLayer::LAND);

	// a second visit must not take the helper's other weapon, though the better one is not equipped yet
	for(const QuestionID question : {QuestionID(1), QuestionID(2)})
	{
		gateway->heroExchangeStarted(giver->id, receiver->id, question);
		gateway->asyncTasks->wait();
		gateway->status.removeQuestion(question);
	}

	EXPECT_GT(receiver->getArmyStrength(), 5 * before);
	EXPECT_GE(giver->getArmyStrength(), NK2AI::TeamChampion::KEPT_ARMY);
	EXPECT_LT(giver->getArmyStrength(), 2 * NK2AI::TeamChampion::KEPT_ARMY);
	EXPECT_EQ(receiver->getStackCount(receiver->getSlotFor(archangel.toCreature())), 5);
	// both of the helper's weapons beat the champion's axe, but only the better one changes hands
	EXPECT_TRUE(receiver->hasArt(ArtifactID(ArtifactID::decode("greaterGnollsFlail"))));
	EXPECT_TRUE(giver->hasArt(ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight"))));
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperKeepsAWeaponTheChampionsHeroCouldNotUse)
{
	startWithACombinedArtifact();
	auto * giver = findHeroByOwner(HELPER);
	auto * receiver = findHeroByOwner(CHAMPION);

	handOver(*giver, *receiver);

	EXPECT_TRUE(receiver->hasArt(armorOfTheDamned()));
	EXPECT_TRUE(giver->hasArt(centaurAxe()));
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperKeepsACombinedArtifactTheChampionsHeroCanNotWearAtOnce)
{
	startWithACombinedArtifact();
	auto * giver = findHeroByOwner(HELPER);
	auto * receiver = findHeroByOwner(CHAMPION);
	give(*receiver, ArtifactID(ArtifactID::decode("breastplateOfPetrifiedWood")), ArtifactPosition::TORSO);

	handOver(*giver, *receiver);

	// packed, the armor would lose the weapon slot to the axe and stay unused
	EXPECT_TRUE(giver->hasArt(armorOfTheDamned()));
	EXPECT_TRUE(receiver->hasArt(centaurAxe()));
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperWaitsWhileTheChampionsHeroHasASetToPutOn)
{
	startTeamGame(true);
	auto * giver = findHeroByOwner(HELPER);
	auto * receiver = findHeroByOwner(CHAMPION);
	giveArmies(10, 10);
	receiver->removeArtifact(ArtifactPosition::RIGHT_HAND);
	giver->removeArtifact(ArtifactPosition::RIGHT_HAND);
	giver->removeArtifact(ArtifactPosition::BACKPACK_START);
	give(*receiver, ArtifactID(ArtifactID::decode("breastplateOfPetrifiedWood")), ArtifactPosition::TORSO);
	give(*receiver, armorOfTheDamned(), ArtifactPosition::BACKPACK_START);
	give(*giver, centaurAxe(), ArtifactPosition::BACKPACK_START);

	handOver(*giver, *receiver);

	// the axe would take the slot of one of the set's parts
	EXPECT_TRUE(giver->hasArt(centaurAxe()));
}

TEST_F(Nullkiller2_Engine_TeamChampion, aSetTheChampionsHeroHasNoUseForDoesNotStopTheHandOver)
{
	startTeamGame(true);
	auto * giver = findHeroByOwner(HELPER);
	auto * receiver = findHeroByOwner(CHAMPION);
	giveArmies(10, 10);
	receiver->removeArtifact(ArtifactPosition::RIGHT_HAND);
	giver->removeArtifact(ArtifactPosition::RIGHT_HAND);
	giver->removeArtifact(ArtifactPosition::BACKPACK_START);
	// the cloak is worth nothing to a hero who raises no undead, so it stays packed
	give(*receiver, ArtifactID(ArtifactID::decode("capeOfVelocity")), ArtifactPosition::SHOULDERS);
	give(*receiver, ArtifactID(ArtifactID::decode("cloakOfTheUndeadKing")), ArtifactPosition::BACKPACK_START);
	give(*giver, centaurAxe(), ArtifactPosition::BACKPACK_START);

	handOver(*giver, *receiver);

	EXPECT_TRUE(receiver->hasArt(centaurAxe()));
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperEndsItsTurnWithItsSparesSent)
{
	startTeamGame();
	setStock(CHAMPION, GameResID::GOLD, 0);
	// more than the helper's town can still need
	setStock(HELPER, GameResID::GOLD, 1000000);

	gateway->makeTurn();

	EXPECT_EQ(goldOf(CHAMPION), NK2AI::TeamChampion::championStock()[GameResID::GOLD]);
}
