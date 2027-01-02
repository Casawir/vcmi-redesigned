/*
 * BuildingGuardGrowthTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "CGameHandler.h"

#include "mock/GameHandlerTestServer.h"
#include "mock/TinyMapGameTest.h"

#include "lib/GameLibrary.h"
#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGDwelling.h"
#include "lib/mapObjects/CGPandoraBox.h"
#include "lib/mapObjects/CRewardableObject.h"
#include "lib/mapObjects/MiscObjects.h"

class BuildingGuardGrowthTest : public TinyMapGameTest
{
protected:
	const Services * gameServices() override { return LIBRARY; }

	static TinyH3M::TinyH3MBuilder emptyMap()
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(PlayerColor(0));
		return builder;
	}

	static std::vector<int> counts(const CArmedInstance * army)
	{
		std::vector<int> result;
		for(const auto & [slot, stack] : army->Slots())
			result.push_back(stack->getCount());
		return result;
	}

	/// Runs the turn that starts the given day
	void startDay(CGameHandler & gameHandler, int day)
	{
		gameState()->day = day - 1;
		gameHandler.onNewTurn();
	}
};

TEST_F(BuildingGuardGrowthTest, neutralGarrisonGrowsEverySecondWeek)
{
	auto builder = emptyMap();
	builder.garrison({10, 10, 0}, PlayerColor::NEUTRAL, {{CreatureID(0), 20}, {CreatureID(2), 1}}, true);
	startWithMap(std::move(builder));
	auto * garrison = findFirst<CGGarrison>();

	GameHandlerTestServer server(gameState());
	CGameHandler gameHandler(server, gameState());

	startDay(gameHandler, 8);
	EXPECT_EQ(counts(garrison), (std::vector<int>{20, 1}));

	startDay(gameHandler, 15);
	EXPECT_EQ(counts(garrison), (std::vector<int>{22, 2}));

	startDay(gameHandler, 22);
	EXPECT_EQ(counts(garrison), (std::vector<int>{22, 2}));

	startDay(gameHandler, 29);
	EXPECT_EQ(counts(garrison), (std::vector<int>{25, 3}));
}

TEST_F(BuildingGuardGrowthTest, ownedGarrisonAndPandoraBoxDoNotGrow)
{
	auto builder = emptyMap();
	builder.garrison({10, 10, 0}, PlayerColor(0), {{CreatureID(0), 20}}, true)
		.pandora({20, 20, 0}, {{CreatureID(0), 20}});
	startWithMap(std::move(builder));
	auto * garrison = findFirst<CGGarrison>();
	auto * pandora = findFirst<CGPandoraBox>();
	const auto pandoraBefore = counts(pandora);

	GameHandlerTestServer server(gameState());
	CGameHandler gameHandler(server, gameState());

	startDay(gameHandler, 15);
	EXPECT_EQ(counts(garrison), (std::vector<int>{20}));
	EXPECT_EQ(counts(pandora), pandoraBefore);
}

TEST_F(BuildingGuardGrowthTest, dragonUtopiaGuardsGrow)
{
	auto builder = emptyMap();
	builder.dragonUtopia({10, 10, 0});
	startWithMap(std::move(builder));
	auto * utopia = findFirst<CRewardableObject>();
	const auto before = counts(utopia);
	ASSERT_FALSE(before.empty());

	GameHandlerTestServer server(gameState());
	CGameHandler gameHandler(server, gameState());

	startDay(gameHandler, 15);
	const auto after = counts(utopia);
	ASSERT_EQ(after.size(), before.size());
	for(size_t i = 0; i < before.size(); ++i)
		EXPECT_EQ(after[i], before[i] + (before[i] + 9) / 10);
}

TEST_F(BuildingGuardGrowthTest, dwellingKeepsGrownGuardsThroughTheWeeklyRestore)
{
	auto builder = emptyMap();
	builder.dwelling({10, 10, 0}, MapObjectSubID(13), PlayerColor::NEUTRAL);
	startWithMap(std::move(builder));
	auto * dwelling = findFirst<CGDwelling>();

	GameHandlerTestServer server(gameState());
	CGameHandler gameHandler(server, gameState());

	startDay(gameHandler, 8);
	const auto restored = counts(dwelling);
	ASSERT_EQ(restored.size(), 1u) << "the test needs a dwelling of level 5 or higher, which has guards";

	startDay(gameHandler, 15);
	const int grown = restored[0] + (restored[0] + 9) / 10;
	EXPECT_EQ(counts(dwelling), (std::vector<int>{grown}));

	startDay(gameHandler, 22);
	EXPECT_EQ(counts(dwelling), (std::vector<int>{grown}));

	// the second growth is counted from the grown stack, so the restore did not lower it
	startDay(gameHandler, 29);
	EXPECT_EQ(counts(dwelling), (std::vector<int>{grown + (grown + 9) / 10}));
}
