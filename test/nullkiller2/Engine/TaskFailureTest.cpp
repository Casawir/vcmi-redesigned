/*
 * TaskFailureTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIGateway.h"
#include "AI/Nullkiller2/Behaviors/EscapeBehavior.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Goals/CGoal.h"
#include "AI/Nullkiller2/Goals/ExecuteHeroChain.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/callback/CCallback.h"
#include "lib/mapObjects/CGHeroInstance.h"

#include <tbb/global_control.h>

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);

class FailingMultiNodePathGoal : public NK2AI::Goals::ElementarGoal<FailingMultiNodePathGoal>
{
	NK2AI::Nullkiller * nullkiller;
	const CGHeroInstance * movingHero;
	int3 destination;
	int3 failedStep;

public:
	FailingMultiNodePathGoal(
		NK2AI::Nullkiller & nullkillerToFail,
		const CGHeroInstance & heroToMove,
		const int3 & routeDestination,
		const int3 & failedRouteStep)
		: ElementarGoal(NK2AI::Goals::EXECUTE_HERO_CHAIN)
		, nullkiller(&nullkillerToFail)
		, movingHero(&heroToMove)
		, destination(routeDestination)
		, failedStep(failedRouteStep)
	{
	}

	bool operator==(const FailingMultiNodePathGoal & other) const override
	{
		return movingHero == other.movingHero
			&& destination == other.destination
			&& failedStep == other.failedStep;
	}

	void accept(NK2AI::AIGateway *) override
	{
		nullkiller->setActive(movingHero, destination);
		nullkiller->setActive(movingHero, failedStep);
		throw NK2AI::cannotFulfillGoalException("expected route failure");
	}

	std::string toString() const override
	{
		return "FailingMultiNodePathGoal";
	}
};

const NK2AI::Goals::ExecuteHeroChain * findHeroChain(
	const NK2AI::Goals::TGoalVec & goals,
	const CGHeroInstance * hero)
{
	for(const auto & goal : goals)
	{
		const auto * chain = dynamic_cast<const NK2AI::Goals::ExecuteHeroChain *>(goal.get());
		if(chain && chain->getHero() == hero)
			return chain;
	}

	return nullptr;
}

class FailedEscapeRouteTest : public NullkillerTest
{
protected:
	void startGame()
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID(0), 1}})
			.hero({7, 5, 0}, HeroTypeID(1), ENEMY)
			.heroGarrison({{CreatureID(13), 20}});

		startWithMap(std::move(builder));
	}
};

class CrowdedEscapeTest : public NullkillerTest
{
protected:
	/// Our heroes at the given tiles and a strong enemy hero next to the first of them
	void startGameWithHeroes(const std::vector<int3> & positions)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			.playerActive(ENEMY);

		for(size_t i = 0; i < positions.size(); ++i)
			builder.hero(positions[i], HeroTypeID(static_cast<int>(i)), PLAYER).heroGarrison({{CreatureID(0), 1}});

		builder.hero({7, 5, 0}, HeroTypeID(5), ENEMY).heroGarrison({{CreatureID(13), 20}});
		startWithMap(std::move(builder));
		revealMap(PLAYER);
		findHeroByOwner(ENEMY)->setMovementPoints(1000);
	}

	CGHeroInstance * ourHeroOfType(int type)
	{
		for(auto * hero : gameState()->getMap().getObjects<CGHeroInstance>())
			if(hero->getOwner() == PLAYER && hero->getHeroTypeID() == HeroTypeID(type))
				return hero;

		return nullptr;
	}
};

/// A wall of rock with a single gap, behind which the hero has a target
class NarrowPassageTest : public NullkillerTest
{
protected:
	static constexpr int WALL = 18;
	const int3 GAP{WALL, 10, 0};

	/// Plans a route through the gap, puts another hero of ours into it and runs the route.
	/// Returns whether the target is then excluded for the rest of the turn
	void walkIntoAClosedPassage(const int3 & target, bool aiSawTheMove, bool & excluded)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(PLAYER)
			.hero({5, 10, 0}, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID::ARCHER, 1}})
			.hero({5, 30, 0}, HeroTypeID(1), PLAYER)
			.heroGarrison({{CreatureID::ARCHER, 1}});
		for(int y = 0; y < 36; ++y)
			if(y != GAP.y)
				builder.terrain({WALL, y, 0}, TerrainId::ROCK);
		startWithMap(std::move(builder));
		revealMap(PLAYER);

		CGHeroInstance * walking = nullptr;
		CGHeroInstance * closing = nullptr;
		for(auto * hero : gameState()->getMap().getObjects<CGHeroInstance>())
			(hero->getHeroTypeID() == HeroTypeID(0) ? walking : closing) = hero;
		ASSERT_NE(walking, nullptr);
		ASSERT_NE(closing, nullptr);
		walking->setMovementPoints(2000);

		auto gateway = makeGateway(PLAYER);
		auto & ai = *gateway->nullkiller;
		NK2AI::NullkillerTestAccess::prepareState(ai);

		NK2AI::Goals::TSubgoal task;
		for(const auto & path : ai.pathfinder->getPathInfo(target))
			if(path.targetHero == walking && path.exchangeCount <= 1)
				task = NK2AI::Goals::sptr(NK2AI::Goals::ExecuteHeroChain(path));
		ASSERT_TRUE(task);

		TryMoveHero move;
		move.id = closing->id;
		move.result = TryMoveHero::TELEPORTATION;
		move.start = closing->pos;
		move.end = closing->convertFromVisitablePos(GAP);
		move.movePoints = closing->movementPointsRemaining();
		gameState()->apply(move);
		if(aiSawTheMove)
			gateway->heroMoved(move, false);
		else
			ai.invalidatePathfinderData(); // as after any failed task, which moves nobody
		gateway->invalidatePaths();

		EXPECT_FALSE(NK2AI::NullkillerTestAccess::executeTask(ai, NK2AI::Goals::taskptr(*task)));
		excluded = ai.isDestinationKnownToFail(walking->id, target);
	}
};
}

TEST_F(NarrowPassageTest, keepsATargetOfALaterDayWhoseRouteAnEarlierMoveClosed)
{
	bool excluded = true;
	walkIntoAClosedPassage({34, 10, 0}, true, excluded);
	EXPECT_FALSE(excluded);
}

TEST_F(NarrowPassageTest, keepsATargetOfTodayWhoseRouteAnEarlierMoveClosed)
{
	bool excluded = true;
	walkIntoAClosedPassage({21, 10, 0}, true, excluded);
	EXPECT_FALSE(excluded);
}

// else the same route is planned and fails in every pass
TEST_F(NarrowPassageTest, excludesATargetOutOfReachWhenNoHeroMovedSincePlanning)
{
	bool excluded = false;
	walkIntoAClosedPassage({34, 10, 0}, false, excluded);
	EXPECT_TRUE(excluded);
}

TEST(Nullkiller2_Engine_TaskFailure, triesNextTaskWhenAnotherCandidateIsAvailable)
{
	EXPECT_EQ(
		NK2AI::chooseTaskFailureAction(false, true, false),
		NK2AI::TaskFailureAction::TRY_NEXT_TASK);
}

TEST(Nullkiller2_Engine_TaskFailure, replansAfterPreviousProgressEvenWithRemainingTasks)
{
	EXPECT_EQ(
		NK2AI::chooseTaskFailureAction(true, true, false),
		NK2AI::TaskFailureAction::REPLAN);
}

TEST(Nullkiller2_Engine_TaskFailure, replansAfterPreviousProgress)
{
	EXPECT_EQ(
		NK2AI::chooseTaskFailureAction(true, false, false),
		NK2AI::TaskFailureAction::REPLAN);
}

TEST(Nullkiller2_Engine_TaskFailure, replansWhenAnotherHeroCanStillMove)
{
	EXPECT_EQ(
		NK2AI::chooseTaskFailureAction(false, false, true),
		NK2AI::TaskFailureAction::REPLAN);
}

TEST(Nullkiller2_Engine_TaskFailure, stopsWhenNoProgressOrAlternativeExists)
{
	EXPECT_EQ(
		NK2AI::chooseTaskFailureAction(false, false, false),
		NK2AI::TaskFailureAction::STOP_TURN);
}

TEST_F(FailedEscapeRouteTest, replanningAvoidsFailedMultiNodeEscapeRoute)
{
	tbb::global_control singleThread(tbb::global_control::max_allowed_parallelism, 1);
	startGame();
	revealMap(PLAYER);

	auto * escapingHero = findHeroByOwner(PLAYER);
	auto * threateningHero = findHeroByOwner(ENEMY);
	ASSERT_NE(escapingHero, nullptr);
	ASSERT_NE(threateningHero, nullptr);
	escapingHero->setMovementPoints(2000);
	threateningHero->setMovementPoints(1000);

	auto gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	NK2AI::Goals::EscapeBehavior escape;
	const auto initialGoals = escape.decompose(&ai);
	const auto * initialChain = findHeroChain(initialGoals, escapingHero);
	ASSERT_NE(initialChain, nullptr);
	const int3 failedDestination = initialChain->getPath().targetTile();

	const auto failedTask = NK2AI::Goals::taskptr(FailingMultiNodePathGoal(
		ai,
		*escapingHero,
		failedDestination,
		escapingHero->visitablePos()));
	ASSERT_FALSE(NK2AI::NullkillerTestAccess::executeTask(ai, failedTask));

	const auto replannedGoals = escape.decompose(&ai);
	const auto * replannedChain = findHeroChain(replannedGoals, escapingHero);
	ASSERT_NE(replannedChain, nullptr);
	EXPECT_NE(replannedChain->getPath().targetTile(), failedDestination)
		<< "the failed final destination must not be selected again";
}

// a hero can not walk onto the tile of another, he only meets him there and stays where he was
TEST_F(CrowdedEscapeTest, escapeSkipsATileWhereAnotherHeroOfOursStands)
{
	tbb::global_control singleThread(tbb::global_control::max_allowed_parallelism, 1);
	startGameWithHeroes({{5, 5, 0}, {30, 30, 0}});

	auto * fleeing = ourHeroOfType(0);
	auto * other = ourHeroOfType(1);
	ASSERT_NE(fleeing, nullptr);
	ASSERT_NE(other, nullptr);
	fleeing->setMovementPoints(2000);

	auto gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	NK2AI::Goals::EscapeBehavior escape;
	const auto goals = escape.decompose(&ai);
	const auto * chain = findHeroChain(goals, fleeing);
	ASSERT_NE(chain, nullptr);
	const int3 refuge = chain->getPath().targetTile();

	TryMoveHero move;
	move.id = other->id;
	move.result = TryMoveHero::TELEPORTATION;
	move.start = other->pos;
	move.end = other->convertFromVisitablePos(refuge);
	move.movePoints = other->movementPointsRemaining();
	gameState()->apply(move);
	ASSERT_EQ(other->visitablePos(), refuge);
	gateway->heroMoved(move, false);
	NK2AI::NullkillerTestAccess::prepareState(ai);

	const auto goalsAfter = escape.decompose(&ai);
	const auto * chainAfter = findHeroChain(goalsAfter, fleeing);
	ASSERT_NE(chainAfter, nullptr);
	EXPECT_NE(chainAfter->getPath().targetTile(), refuge);
}

TEST_F(CrowdedEscapeTest, escapeSendsNoTwoHeroesToOneTile)
{
	tbb::global_control singleThread(tbb::global_control::max_allowed_parallelism, 1);
	startGameWithHeroes({{5, 5, 0}, {5, 6, 0}});

	auto * first = ourHeroOfType(0);
	auto * second = ourHeroOfType(1);
	ASSERT_NE(first, nullptr);
	ASSERT_NE(second, nullptr);
	first->setMovementPoints(2000);
	second->setMovementPoints(2000);

	auto gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	NK2AI::Goals::EscapeBehavior escape;
	auto goals = escape.decompose(&ai);
	const auto planned = NK2AI::NullkillerTestAccess::planTurnTasks(ai, goals);

	std::set<int3> refuges;
	for(const auto & task : planned)
	{
		const auto * chain = dynamic_cast<const NK2AI::Goals::ExecuteHeroChain *>(task.get());
		ASSERT_NE(chain, nullptr);
		EXPECT_TRUE(refuges.insert(chain->getPath().targetTile()).second)
			<< "two heroes are sent to " << chain->getPath().targetTile().toString();
	}
	EXPECT_FALSE(refuges.empty());
}

// a little stronger than the enemy, yet not by the safe margin: he is proposed but not sent away
TEST_F(CrowdedEscapeTest, escapeLeavesTheTileToTheHeroWhoRuns)
{
	tbb::global_control singleThread(tbb::global_control::max_allowed_parallelism, 1);
	startGameWithHeroes({{5, 5, 0}, {5, 6, 0}});

	auto * staying = ourHeroOfType(0);
	auto * running = ourHeroOfType(1);
	ASSERT_NE(staying, nullptr);
	ASSERT_NE(running, nullptr);
	staying->clearSlots();
	ASSERT_TRUE(staying->setCreature(SlotID(0), CreatureID(13), 21));
	staying->setMovementPoints(2000);
	running->setMovementPoints(2000);

	auto gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	NK2AI::Goals::EscapeBehavior escape;
	auto goals = escape.decompose(&ai);
	const auto * stayingChain = findHeroChain(goals, staying);
	const auto * runningChain = findHeroChain(goals, running);
	ASSERT_NE(stayingChain, nullptr);
	ASSERT_NE(runningChain, nullptr);
	ASSERT_EQ(stayingChain->getPath().targetTile(), runningChain->getPath().targetTile());

	const auto planned = NK2AI::NullkillerTestAccess::planTurnTasks(ai, goals);

	ASSERT_EQ(planned.size(), 1);
	EXPECT_EQ(planned.front()->getHero(), running);
}
