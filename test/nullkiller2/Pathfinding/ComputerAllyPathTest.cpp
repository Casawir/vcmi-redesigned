/*
 * ComputerAllyPathTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIUtility.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Pathfinding/AIPathfinder.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/mapObjects/CGHeroInstance.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);
const CreatureID PIKEMAN(0);
const int3 HERO_POS(5, 12, 0);
const int3 GUARD_POS(12, 12, 0);
const int3 ENEMY_POS(5, 20, 0);
constexpr int ARMY = 10;

/// The paths of a computer player's hero with 10 pikemen to a stack of pikemen and to an enemy hero with 5 of them
class Nullkiller2_Pathfinding_ComputerAlly : public NullkillerTest
{
protected:
	bool computer = true;
	const CGHeroInstance * hero = nullptr;
	std::unique_ptr<NK2AI::AIGateway> gateway;

	void configurePlayer(PlayerSettings & settings) const override
	{
		if(computer && settings.color == PLAYER)
			settings.connectedPlayerIDs.clear();
	}

	void start(int guardCount)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.monster(GUARD_POS, PIKEMAN, guardCount, 4)
			.hero(HERO_POS, HeroTypeID(0), PLAYER).heroGarrison({{PIKEMAN, ARMY}})
			.hero(ENEMY_POS, HeroTypeID(1), ENEMY).heroGarrison({{PIKEMAN, 5}});
		startWithMap(std::move(builder));
		revealMap(PLAYER);

		auto * found = findHeroByOwner(PLAYER);
		ASSERT_NE(found, nullptr);
		found->setMovementPoints(5000);
		hero = found;

		gateway = makeGateway(PLAYER);
		NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller);
	}

	std::vector<NK2AI::AIPath> pathsTo(const int3 & tile) const
	{
		return gateway->nullkiller->pathfinder->getPathInfo(tile);
	}

	/// Whether some path to the guard passes both checks of the planner: the predicted loss and the strength
	bool canTakeGuard() const
	{
		const auto armyValue = hero->estimateCombatValue();
		return vstd::contains_if(pathsTo(GUARD_POS), [&](const NK2AI::AIPath & path)
		{
			return path.getTotalArmyLoss() < armyValue
				&& NK2AI::isSafeToVisit(hero, path.heroArmy, path.getTotalDanger(), gateway->nullkiller->settings->getSafeAttackRatio(), path.allyValue);
		});
	}
};
}

TEST_F(Nullkiller2_Pathfinding_ComputerAlly, computerTakesAGuardItsArmyAloneCannot)
{
	start(30);

	EXPECT_GT(gateway->nullkiller->getAllyValue(hero, GUARD_POS), 0);
	EXPECT_TRUE(canTakeGuard());
}

TEST_F(Nullkiller2_Pathfinding_ComputerAlly, humanPlayerGetsNoAlly)
{
	computer = false;
	start(30);

	EXPECT_EQ(gateway->nullkiller->getAllyValue(hero, GUARD_POS), 0);
	EXPECT_FALSE(canTakeGuard());
}

TEST_F(Nullkiller2_Pathfinding_ComputerAlly, allyIsNotCountedAgainstAPlayer)
{
	start(30);

	EXPECT_GT(gateway->nullkiller->getAllyValue(hero, GUARD_POS), 0);
	const int3 enemy = findHeroByOwner(ENEMY)->visitablePos();
	EXPECT_EQ(gateway->nullkiller->getAllyValue(hero, enemy), 0);

	const auto armyValue = hero->estimateCombatValue();
	const auto paths = pathsTo(enemy);
	ASSERT_FALSE(paths.empty());
	for(const auto & path : paths)
	{
		EXPECT_EQ(path.allyValue, 0);
		// 5 pikemen against 10 cost a good part of the army, next to nothing with the ally
		EXPECT_GT(path.getTotalArmyLoss(), armyValue / 10);
	}
}

/// The guard is weaker than the army with the ally, but the fight would cost more than the hero's own army
TEST_F(Nullkiller2_Pathfinding_ComputerAlly, tinyArmyIsNotSentToDieWithTheAlly)
{
	start(300);

	const auto armyValue = hero->estimateCombatValue();
	const auto allyValue = gateway->nullkiller->getAllyValue(hero, GUARD_POS);
	const auto danger = gateway->nullkiller->dangerEvaluator->evaluateDanger(GUARD_POS, hero);
	const float ratio = gateway->nullkiller->settings->getSafeAttackRatio();

	ASSERT_GT(NK2AI::getNormalizedHeroStrength(hero) * (armyValue + allyValue), danger * ratio);
	EXPECT_FALSE(NK2AI::isSafeToVisit(hero, hero, danger, ratio, allyValue));
	EXPECT_FALSE(canTakeGuard());
}
