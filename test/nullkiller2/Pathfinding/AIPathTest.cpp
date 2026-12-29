/*
 * AIPathTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIUtility.h"
#include "AI/Nullkiller2/Pathfinding/AINodeStorage.h"
#include "lib/mapObjects/CGHeroInstance.h"

// The hero reaches the tile on the second day. The steps of two helpers, both made today, are listed
// before his: one to him at that tile and one elsewhere
TEST(Nullkiller2_Pathfinding_AIPath, targetsTheStepOfTheHeroWhenSeveralStepsOfHelpersAreListedFirst)
{
	CGHeroInstance hero(nullptr);
	CGHeroInstance helper(nullptr);
	CGHeroInstance secondHelper(nullptr);

	const auto step = [](const CGHeroInstance & who, int3 coord, uint8_t turns, float cost, uint64_t danger)
	{
		NK2AI::AIPathNodeInfo node{};
		node.targetHero = &who;
		node.coord = coord;
		node.turns = turns;
		node.cost = cost;
		node.danger = danger;
		return node;
	};

	NK2AI::AIPath path;
	path.targetHero = &hero;
	path.nodes.push_back(step(helper, int3(8, 7, 0), 0, 0.5f, 1));
	path.nodes.push_back(step(secondHelper, int3(5, 4, 0), 0, 0.25f, 2));
	path.nodes.push_back(step(hero, int3(8, 7, 0), 1, 1.5f, 3));

	EXPECT_EQ(path.turn(), 1);
	EXPECT_EQ(path.targetTile(), int3(8, 7, 0));
	EXPECT_FLOAT_EQ(path.movementCost(), 1.5f);
	EXPECT_EQ(path.getPathDanger(), 3);
}
