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
#include "AI/Nullkiller2/Goals/BuildThis.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/CPlayerState.h"
#include "lib/entities/faction/CTown.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);

class Nullkiller2_Behaviors_BuildingBehavior : public NullkillerTest
{
protected:
	/// The player's towns, each with a Fort and every dwelling
	std::vector<CGTownInstance *> startWithTowns(int count)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2Building")
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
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
