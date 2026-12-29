/*
 * NullkillerTest.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#pragma once

#include "../mock/TinyMapGameTest.h"

#include "../../AI/Nullkiller2/AIGateway.h"
#include "../../AI/Nullkiller2/Engine/Nullkiller.h"

namespace NK2AI
{
/// Exposes private Nullkiller steps of makeTurn to tests
class NullkillerTestAccess
{
public:
	static bool executeTask(Nullkiller & ai, const Goals::TTask & task)
	{
		return ai.executeTask(task);
	}

	/// the state update of a further pass of the same turn, which keeps the locks
	static void updateState(Nullkiller & ai)
	{
		std::shared_lock gameStateLock(CGameState::mutex);
		ai.updateState();
	}

	static void updateConquest(Nullkiller & ai, const Goals::TGoalVec & tasks)
	{
		std::shared_lock gameStateLock(CGameState::mutex);
		ai.updateConquest(tasks);
	}

	static void reserveTownDefenders(Nullkiller & ai)
	{
		std::shared_lock gameStateLock(CGameState::mutex);
		ai.reserveRequiredTownDefenders();
	}

	static void prepareState(Nullkiller & ai, ScanDepth scanDepth = ScanDepth::MAIN_FULL)
	{
		// held as in makeTurn: waiting for open questions releases it
		std::shared_lock gameStateLock(CGameState::mutex);
		ai.resetState();
		ai.scanDepth = scanDepth;
		ai.updateState();
	}

	/// the tasks a pass would perform, taken in the tier that keeps the priorities the caller set
	static Goals::TTaskVec planTasks(Nullkiller & ai, Goals::TGoalVec & tasks)
	{
		return ai.buildPlanAndFilter(tasks, ai.buildEvaluationContexts(tasks), PriorityEvaluator::PriorityTier::BUILDINGS);
	}

	/// the tasks of the first tier of a turn which takes any, with the priorities of that tier
	static Goals::TTaskVec planTurnTasks(Nullkiller & ai, Goals::TGoalVec & tasks)
	{
		const auto contexts = ai.buildEvaluationContexts(tasks);
		Goals::TTaskVec result;

		for(int tier = PriorityEvaluator::PriorityTier::INSTAKILL; tier <= PriorityEvaluator::PriorityTier::MAX_PRIORITY_TIER && result.empty(); ++tier)
			result = ai.buildPlanAndFilter(tasks, contexts, tier);

		return result;
	}
};
}

class NullkillerTest : public TinyMapGameTest
{
protected:
	static NK2AI::AIPathNodeInfo pathNode(const CGHeroInstance & hero, const int3 & coordinate)
	{
		NK2AI::AIPathNodeInfo node{};
		node.coord = coordinate;
		node.layer = EPathfindingLayer::LAND;
		node.targetHero = &hero;
		node.parentIndex = -1;
		node.chainMask = 1;
		node.turns = 0;
		return node;
	}

	/// Refreshes hero roles and single-hero paths, as a planning pass does before decomposing behaviors
	void preparePlanning(NK2AI::AIGateway & gateway)
	{
		auto & ai = *gateway.nullkiller;
		ai.heroManager->update();

		NK2AI::PathfinderSettings settings;
		settings.useHeroChain = false;
		settings.useDimensionDoor = false;
		ai.pathfinder->updatePaths(ai.getHeroesForPathfinding(), settings);
		ai.decomposer->reset();
	}

	std::unique_ptr<NK2AI::AIGateway> makeGateway(const std::shared_ptr<CCallback> & callback)
	{
		auto gateway = std::make_unique<NK2AI::AIGateway>();
		gateway->initGameInterface(std::shared_ptr<Environment>(), callback);
		return gateway;
	}

	std::unique_ptr<NK2AI::AIGateway> makeGateway(PlayerColor player, IClient * client = nullptr)
	{
		return makeGateway(makeCallback(player, client));
	}
};
