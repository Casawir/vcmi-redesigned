/*
 * BuildingBehaviorTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIGateway.h"
#include "AI/Nullkiller2/Behaviors/BuildingBehavior.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Engine/PriorityEvaluator.h"
#include "AI/Nullkiller2/Goals/BuildThis.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/CPlayerState.h"
#include "lib/entities/faction/CTown.h"
#include "lib/entities/building/CBuilding.h"
#include "lib/ScopeGuard.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);

class Nullkiller2_Behaviors_BuildingBehavior : public NullkillerTest
{
protected:
	/// The player's towns, each with a Fort and every dwelling
	std::vector<CGTownInstance *> startWithTowns(int count, FactionID faction = FactionID::CASTLE)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2Building")
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.town({9, 5, 0}, faction, PLAYER)
			.town({30, 30, 0}, FactionID::CASTLE, ENEMY);
		if(count == 2)
			builder.town({9, 20, 0}, FactionID::CASTLE, PLAYER);
		startWithMap(std::move(builder));

		std::vector<CGTownInstance *> towns;
		for(auto * town : findAll<CGTownInstance>())
		{
			if(town->getOwner() != PLAYER)
				continue;

			add(town, {BuildingID::FORT, BuildingID::DWELL_LVL_1, BuildingID::DWELL_LVL_2, BuildingID::DWELL_LVL_3,
				BuildingID::DWELL_LVL_4, BuildingID::DWELL_LVL_5, BuildingID::DWELL_LVL_6, BuildingID::DWELL_LVL_7});
			// only a dwelling with its creature listed counts into the army cost
			for(int level = 0; level < 7; ++level)
				town->creatures.at(level).second = {town->getTown()->creatures.at(level).front()};
			towns.push_back(town);
		}
		return towns;
	}

	static void add(CGTownInstance * town, std::initializer_list<BuildingID> buildings)
	{
		for(const auto & building : buildings)
			town->addBuilding(building);
	}

	/// Returns what BuildingBehavior proposes with this much gold, which has to be too little for the army
	NK2AI::Goals::TGoalVec decomposeUnderGoldPressure(int gold)
	{
		grantResources(PLAYER, GameResID::GOLD, gold - gameState()->players.at(PLAYER).resources[GameResID::GOLD]);
		gateway = makeGateway(PLAYER);
		auto & ai = *gateway->nullkiller;
		NK2AI::NullkillerTestAccess::prepareState(ai);
		EXPECT_TRUE(ai.buildAnalyzer->isGoldPressureOverMax());
		return NK2AI::Goals::BuildingBehavior().decompose(&ai);
	}

	std::unique_ptr<NK2AI::AIGateway> gateway;
};
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, offersTheFourthMageGuildLevelOfACastle)
{
	const auto towns = startWithTowns(1);
	add(towns[0], {BuildingID::MAGES_GUILD_1, BuildingID::MAGES_GUILD_2, BuildingID::MAGES_GUILD_3});
	gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	const auto & developmentInfos = ai.buildAnalyzer->getDevelopmentInfo();
	ASSERT_EQ(developmentInfos.size(), 1);
	EXPECT_TRUE(std::ranges::any_of(developmentInfos.front().toBuild, [](const NK2AI::BuildingInfo & info)
	{
		return info.id == BuildingID::MAGES_GUILD_4;
	}));
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, offersTheFourthMageGuildLevelWhereTheFifthIsForbidden)
{
	const auto towns = startWithTowns(1, FactionID::TOWER);
	add(towns[0], {BuildingID::MAGES_GUILD_1, BuildingID::MAGES_GUILD_2, BuildingID::MAGES_GUILD_3});
	towns[0]->forbiddenBuildings.insert(BuildingID::MAGES_GUILD_5);
	gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	const auto & developmentInfos = ai.buildAnalyzer->getDevelopmentInfo();
	ASSERT_EQ(developmentInfos.size(), 1);
	EXPECT_TRUE(std::ranges::any_of(developmentInfos.front().toBuild, [](const NK2AI::BuildingInfo & info)
	{
		return info.id == BuildingID::MAGES_GUILD_4;
	}));
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, offersAFurtherLevelOfASpecialBuildingUnderAnUnlistedId)
{
	const auto towns = startWithTowns(1);

	// a mod's third level of a special building, like the Runic Shrine of the Highlands mod
	const BuildingID furtherLevel = BuildingID::EXTRA_TOWN_HALL;
	auto & buildings = const_cast<CTown *>(towns[0]->getTown())->buildings;
	auto building = std::make_unique<CBuilding>(*buildings.at(BuildingID::SPECIAL_3));
	building->bid = furtherLevel;
	building->upgrade = BuildingID::SPECIAL_3;
	ASSERT_TRUE(buildings.emplace(furtherLevel, std::move(building)).second);
	// the town type is shared by the other tests
	const auto restore = vstd::makeScopeGuard([&buildings, furtherLevel]() { buildings.erase(furtherLevel); });
	add(towns[0], {BuildingID::SPECIAL_3});

	gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	const auto & developmentInfos = ai.buildAnalyzer->getDevelopmentInfo();
	ASSERT_EQ(developmentInfos.size(), 1);
	EXPECT_TRUE(std::ranges::any_of(developmentInfos.front().toBuild, [furtherLevel](const NK2AI::BuildingInfo & info)
	{
		return info.id == furtherLevel;
	}));
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, buildsUnderGoldPressureOnceNoIncomeBuildingIsLeft)
{
	const auto towns = startWithTowns(1);
	add(towns[0], {BuildingID::CITADEL, BuildingID::CASTLE,
		BuildingID::TOWN_HALL, BuildingID::CITY_HALL, BuildingID::CAPITOL});

	EXPECT_FALSE(decomposeUnderGoldPressure(1000).empty());
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, savesForTheCityHallUnderGoldPressure)
{
	const auto towns = startWithTowns(1);
	add(towns[0], {BuildingID::CITADEL, BuildingID::CASTLE, BuildingID::TOWN_HALL});

	int offered = 0;
	// enough to pay for what the City Hall still needs
	for(const auto & task : decomposeUnderGoldPressure(5000))
	{
		// a composition saves for a building that is not affordable yet
		const auto * build = dynamic_cast<const NK2AI::Goals::BuildThis *>(task.get());
		if(build)
		{
			++offered;
			EXPECT_GT(build->buildingInfo.dailyIncome[EGameResID::GOLD], 0) << build->toString();
		}
	}
	EXPECT_GT(offered, 0);
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, savesForTheCapitolOfATownThatHasBuiltToday)
{
	const auto towns = startWithTowns(2);
	add(towns[0], {BuildingID::CITADEL, BuildingID::CASTLE, BuildingID::TOWN_HALL, BuildingID::CITY_HALL});
	towns[0]->built = 1;
	add(towns[1], {BuildingID::CITADEL, BuildingID::CASTLE, BuildingID::TOWN_HALL, BuildingID::CITY_HALL});
	towns[1]->forbiddenBuildings.insert(BuildingID::CAPITOL);

	EXPECT_TRUE(decomposeUnderGoldPressure(1000).empty());
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, buildsWhenTheTownThatHasBuiltTodayCanNeverHaveACapitol)
{
	const auto towns = startWithTowns(2);
	add(towns[0], {BuildingID::TOWN_HALL, BuildingID::CITY_HALL});
	// the Capitol needs a Castle
	towns[0]->forbiddenBuildings.insert(BuildingID::CASTLE);
	towns[0]->built = 1;
	add(towns[1], {BuildingID::CITADEL, BuildingID::CASTLE, BuildingID::TOWN_HALL, BuildingID::CITY_HALL});
	towns[1]->forbiddenBuildings.insert(BuildingID::CAPITOL);

	EXPECT_FALSE(decomposeUnderGoldPressure(1000).empty());
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, buildsWhatDoesNotDelayTheSavedCapitol)
{
	const auto towns = startWithTowns(1);
	// everything the Capitol needs
	add(towns[0], {BuildingID::CITADEL, BuildingID::CASTLE, BuildingID::TAVERN, BuildingID::MARKETPLACE,
		BuildingID::BLACKSMITH, BuildingID::MAGES_GUILD_1, BuildingID::TOWN_HALL, BuildingID::CITY_HALL});
	grantResources(PLAYER, GameResID::WOOD, 20);
	grantResources(PLAYER, GameResID::ORE, 20);
	// the City Hall brings 2000 gold a day, so the Capitol is 4 days away with 3000 gold and still 4 with 2500
	grantResources(PLAYER, GameResID::GOLD, 3000 - gameState()->players.at(PLAYER).resources[GameResID::GOLD]);
	gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);
	TResources capitol;
	capitol[GameResID::GOLD] = 10000;
	ai.lockResources(capitol);

	std::set<BuildingID> offered;
	for(const auto & task : NK2AI::Goals::BuildingBehavior().decompose(&ai))
	{
		if(const auto * build = dynamic_cast<const NK2AI::Goals::BuildThis *>(task.get()))
			offered.insert(build->buildingInfo.id);
	}
	// the Brotherhood of the Sword costs 500 gold, the Resource Silo 5000
	EXPECT_TRUE(offered.count(BuildingID::SPECIAL_3));
	EXPECT_FALSE(offered.count(BuildingID::RESOURCE_SILO));

	const auto & development = ai.buildAnalyzer->getDevelopmentInfo().front();
	const auto priority = [&](BuildingID id)
	{
		const auto info = std::ranges::find(development.toBuild, id, &NK2AI::BuildingInfo::id);
		EXPECT_NE(info, development.toBuild.end()) << id.getNum();
		return info == development.toBuild.end() ? -1.f : ai.priorityEvaluator->evaluate(
			NK2AI::Goals::sptr(NK2AI::Goals::BuildThis(*info, development)), NK2AI::PriorityEvaluator::BUILDINGS);
	};
	EXPECT_GT(priority(BuildingID::SPECIAL_3), 0);
	EXPECT_EQ(priority(BuildingID::RESOURCE_SILO), 0);
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, keepsEverySavingOnItsOwnSchedule)
{
	const auto towns = startWithTowns(1);
	// the Resource Silo brings wood and ore every day
	add(towns[0], {BuildingID::CITADEL, BuildingID::CASTLE, BuildingID::TAVERN, BuildingID::MARKETPLACE,
		BuildingID::BLACKSMITH, BuildingID::MAGES_GUILD_1, BuildingID::TOWN_HALL, BuildingID::CITY_HALL, BuildingID::RESOURCE_SILO});
	for(const auto resource : {GameResID::WOOD, GameResID::ORE, GameResID::CRYSTAL})
		grantResources(PLAYER, resource, 20 - gameState()->players.at(PLAYER).resources[resource]);
	grantResources(PLAYER, GameResID::GOLD, 3000 - gameState()->players.at(PLAYER).resources[GameResID::GOLD]);
	gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);
	TResources capitol;
	capitol[GameResID::GOLD] = 10000;
	ai.lockResources(capitol);
	// wood keeps this one 10 days away, far behind the Capitol
	TResources boat;
	boat[GameResID::WOOD] = 30;
	boat[GameResID::GOLD] = 1000;
	ai.lockResources(boat);

	const auto & development = ai.buildAnalyzer->getDevelopmentInfo().front();
	const auto priority = [&](BuildingID id)
	{
		const auto info = std::ranges::find(development.toBuild, id, &NK2AI::BuildingInfo::id);
		EXPECT_NE(info, development.toBuild.end()) << id.getNum();
		return info == development.toBuild.end() ? -1.f : ai.priorityEvaluator->evaluate(
			NK2AI::Goals::sptr(NK2AI::Goals::BuildThis(*info, development)), NK2AI::PriorityEvaluator::BUILDINGS);
	};
	// neither costs wood: the upgraded Griffins take 1000 gold, the upgraded Swordsmen 2000
	EXPECT_GT(priority(BuildingID::DWELL_LVL_3_UP), 0);
	EXPECT_EQ(priority(BuildingID::DWELL_LVL_4_UP), 0);
}

TEST_F(Nullkiller2_Behaviors_BuildingBehavior, keepsTwoSavingsThatNeedTheSameGold)
{
	const auto towns = startWithTowns(1);
	add(towns[0], {BuildingID::CITADEL, BuildingID::CASTLE, BuildingID::TAVERN, BuildingID::MARKETPLACE,
		BuildingID::BLACKSMITH, BuildingID::MAGES_GUILD_1, BuildingID::TOWN_HALL, BuildingID::CITY_HALL, BuildingID::RESOURCE_SILO});
	grantResources(PLAYER, GameResID::ORE, 20);
	grantResources(PLAYER, GameResID::WOOD, 8 - gameState()->players.at(PLAYER).resources[GameResID::WOOD]);
	grantResources(PLAYER, GameResID::GOLD, 7000 - gameState()->players.at(PLAYER).resources[GameResID::GOLD]);
	gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);
	// each is 2 days away and still is after spending 1000 gold, both together then take 3
	TResources capitol;
	capitol[GameResID::GOLD] = 10000;
	ai.lockResources(capitol);
	TResources boat;
	boat[GameResID::WOOD] = 10;
	boat[GameResID::GOLD] = 1000;
	ai.lockResources(boat);

	const auto & development = ai.buildAnalyzer->getDevelopmentInfo().front();
	const auto griffins = std::ranges::find(development.toBuild, BuildingID(BuildingID::DWELL_LVL_3_UP), &NK2AI::BuildingInfo::id);
	ASSERT_NE(griffins, development.toBuild.end());
	EXPECT_EQ(ai.priorityEvaluator->evaluate(
		NK2AI::Goals::sptr(NK2AI::Goals::BuildThis(*griffins, development)), NK2AI::PriorityEvaluator::BUILDINGS), 0);
}
