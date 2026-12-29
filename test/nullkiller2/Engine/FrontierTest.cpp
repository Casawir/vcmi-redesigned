/*
 * FrontierTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Engine/Strategy/Frontier.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"
#include "nullkiller2/ScriptedMovementClient.h"

#include "lib/CPlayerState.h"
#include "lib/callback/CCallback.h"
#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/Quest.h"
#include "lib/networkPacks/PacksForClient.h"

namespace
{
const PlayerColor PLAYER(0);
const int3 PASSAGE{20, 5, 0};
const int3 PILE{10, 5, 0};
const int3 IN_THE_OPEN{30, 30, 0};
// a monster here has the second square of the passage behind it, where a border guard stands
const int3 BEFORE_PASSAGE{18, 5, 0};

class Nullkiller2Frontier : public NullkillerTest
{
protected:
	static TinyH3M::TinyH3MBuilder scene()
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			// a player without a town has no main hero
			.town({5, 25, 0}, FactionID::CASTLE, PLAYER)
			.hero({15, 5, 0}, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID::ARCHER, 30}});
		return builder;
	}

	/// a wall of rock from north to south
	static void wall(TinyH3M::TinyH3MBuilder & builder, const std::set<int> & gaps)
	{
		for(int y = 0; y < 36; ++y)
			if(!gaps.contains(y))
				builder.terrain({PASSAGE.x, y, 0}, TerrainId::ROCK);
	}

	NK2AI::GuardOpening openingOf(const int3 & monsterTile)
	{
		const auto callback = makeCallback(PLAYER, nullptr);
		const auto gateway = makeGateway(callback);
		const ObjectInstanceID monster = callback->getVisitableObjs(monsterTile).at(0)->id;
		const auto openings = NK2AI::findGuardOpenings(*gateway->nullkiller, {monster});
		return openings.contains(monster) ? openings.at(monster) : NK2AI::GuardOpening();
	}

	/// a main hero between a pile of gold and a guarded passage in a wall of rock with hidden land behind it
	void startPassage(int pikemen)
	{
		auto builder = scene();
		builder
			.resource(PILE, EGameResID::GOLD)
			.monster(PASSAGE, CreatureID(0), pikemen);
		wall(builder, {PASSAGE.y});
		startWithMap(std::move(builder));
		revealMap(PLAYER);
		auto & fog = gameState()->getPlayerTeam(PLAYER)->fogOfWarMap;
		for(int y = 0; y < 36; ++y)
			for(int x = 26; x < 36; ++x)
				fog[int3(x, y, 0)] = 0;
	}
};

struct Barrier
{
	const char * name;
	void (*add)(TinyH3M::TinyH3MBuilder &);
};

class Nullkiller2FrontierBarrier : public Nullkiller2Frontier, public ::testing::WithParamInterface<Barrier>
{
};
}

TEST_F(Nullkiller2Frontier, fightsTheGuardOfAPassageBeforeCollecting)
{
	startPassage(20);
	auto * hero = findHeroByOwner(PLAYER);
	// enough to reach the guard or the gold, not both
	hero->setMovementPoints(800);
	ScriptedMovementClient client(gameState());
	const auto callback = makeCallback(PLAYER, &client);
	const auto gateway = makeGateway(callback);
	client.notify(*gateway);
	client.afterMovement = [hero]()
	{
		hero->setMovementPoints(std::max(0, hero->movementPointsRemaining() - 100));
	};

	gateway->nullkiller->makeTurn();

	EXPECT_TRUE(client.requested(PASSAGE));
}

TEST_F(Nullkiller2Frontier, findsNothingBehindAMonsterInTheOpen)
{
	auto builder = scene();
	builder.monster(IN_THE_OPEN, CreatureID(0), 20);
	startWithMap(std::move(builder));
	revealMap(PLAYER);

	EXPECT_EQ(openingOf(IN_THE_OPEN).tiles, 0);
}

TEST_F(Nullkiller2Frontier, findsNothingBehindAMonsterBeforeAShutBorderGuard)
{
	auto builder = scene();
	wall(builder, {PASSAGE.y});
	builder.monster(BEFORE_PASSAGE, CreatureID(0), 20).borderGuard(PASSAGE, 0);
	startWithMap(std::move(builder));
	revealMap(PLAYER);

	EXPECT_EQ(openingOf(BEFORE_PASSAGE).tiles, 0);
}

TEST_F(Nullkiller2Frontier, findsTheLandBehindABorderGuardWhoseKeyThePlayerHas)
{
	const int3 tent{5, 5, 0};
	auto builder = scene();
	wall(builder, {PASSAGE.y});
	builder.monster(BEFORE_PASSAGE, CreatureID(0), 20).borderGuard(PASSAGE, 0).keymaster(tent, 0);
	startWithMap(std::move(builder));
	revealMap(PLAYER);
	ChangeObjectVisitors visit(ChangeObjectVisitors::VISITOR_ADD_PLAYER, findObjectAt(tent)->id, findHeroByOwner(PLAYER)->id);
	gameState()->apply(visit);

	EXPECT_GT(openingOf(BEFORE_PASSAGE).tiles, 0);
}

// TinyH3M writes a gate of this map format with a key only, so the test gives it the mission of a HotA quest gate
TEST_F(Nullkiller2Frontier, countsAQuestGateAsShutUntilAHeroFulfilsIt)
{
	// the entrance of the gate is one tile west of its position, in the gap
	const int3 gatePosition{PASSAGE.x + 1, PASSAGE.y, 0};
	auto builder = scene();
	wall(builder, {PASSAGE.y});
	builder.monster(BEFORE_PASSAGE, CreatureID(0), 20).borderGate(gatePosition, 0);
	startWithMap(std::move(builder));
	revealMap(PLAYER);
	auto & quest = const_cast<Quest &>(*dynamic_cast<QuestGate *>(findObjectAt(gatePosition))->getActiveQuest());
	quest.mission.requiredKeys.clear();
	quest.missionKind = EQuestMission::LEVEL;

	quest.mission.heroLevel = 30;
	EXPECT_EQ(openingOf(BEFORE_PASSAGE).tiles, 0);

	quest.mission.heroLevel = 1;
	EXPECT_GT(openingOf(BEFORE_PASSAGE).tiles, 0);
}

TEST_P(Nullkiller2FrontierBarrier, isNoWayRoundAMonster)
{
	auto builder = scene();
	wall(builder, {PASSAGE.y, 8});
	builder.monster(PASSAGE, CreatureID(0), 20);
	GetParam().add(builder);
	startWithMap(std::move(builder));
	revealMap(PLAYER);

	EXPECT_GT(openingOf(PASSAGE).tiles, 0);
}

// gates and garrisons are three tiles wide with the entrance in the middle, west of the position of the object
INSTANTIATE_TEST_SUITE_P(Kinds, Nullkiller2FrontierBarrier, ::testing::Values(
	Barrier{"borderGuard", [](TinyH3M::TinyH3MBuilder & builder) { builder.borderGuard({20, 8, 0}, 0); }},
	Barrier{"borderGate", [](TinyH3M::TinyH3MBuilder & builder) { builder.borderGate({21, 8, 0}, 0); }},
	Barrier{"questGuard", [](TinyH3M::TinyH3MBuilder & builder) { builder.questGuard({20, 8, 0}, TinyH3M::TinyH3MBuilder::missionLevel(30)); }},
	Barrier{"garrison", [](TinyH3M::TinyH3MBuilder & builder) { builder.garrison({21, 8, 0}, PlayerColor::NEUTRAL, {{CreatureID::ARCHER, 100}}, true); }}
), [](const ::testing::TestParamInfo<Barrier> & info) { return std::string(info.param.name); });
