/*
 * TownLineupTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../mock/TinyMapGameTest.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/serializer/CMemorySerializer.h"

class TownLineupTest : public TinyMapGameTest
{
protected:
	const Services * gameServices() override { return LIBRARY; }
};

TEST_F(TownLineupTest, loadedTownRecruitsCurrentCreaturesOfItsFaction)
{
	const PlayerColor player(0);
	const int3 townPos(10, 10, 0);
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.playerMainTown(player, townPos, true)
		.town(townPos, FactionID::CASTLE, player);
	startWithMap(std::move(builder));

	auto * town = findAll<CGTownInstance>().front();
	town->addBuilding(BuildingID::DWELL_LVL_1);
	// a creature which the Castle does not recruit, as after an update of a mod which replaced it
	town->creatures.at(0) = {7, {CreatureID(CreatureID::IMP)}};

	// declared first: the serializer must release the loaded objects while the state still holds them,
	// or it destroys them in an arbitrary order
	auto loadedState = std::make_shared<CGameState>();
	loadedState->preInit(gameServices());

	CMemorySerializer game;
	CMemorySerializer replay;
	gameState()->saveGame(game.oser, replay.oser);

	game.iser.cb = loadedState.get();
	game.iser.loadingGamestate = true;
	loadedState->loadGame(game.iser);

	const auto * loaded = loadedState->getTown(town->id);
	ASSERT_NE(loaded, nullptr);
	EXPECT_EQ(loaded->creatures.at(0).first, 7);
	EXPECT_EQ(loaded->creatures.at(0).second, std::vector{loaded->getTown()->creatures.at(0).at(0)});
}
