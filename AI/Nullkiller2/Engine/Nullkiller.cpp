/*
* Nullkiller.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#include "StdInc.h"
#include "Nullkiller.h"

#include "../../../lib/CPlayerState.h"
#include "../../../lib/IGameSettings.h"
#include "../../../lib/StartInfo.h"
#include "../../../lib/pathfinder/PathfinderCache.h"
#include "../../../lib/pathfinder/PathfinderOptions.h"
#include "../../../lib/spells/CSpellHandler.h"
#include "../../../lib/spells/ISpellMechanics.h"
#include "../../../lib/spells/Problem.h"
#include "../../../lib/spells/adventure/ViewWorldEffect.h"
#include "../AIGateway.h"
#include "../Behaviors/BuildingBehavior.h"
#include "../Behaviors/BuyArmyBehavior.h"
#include "../Behaviors/CaptureObjectsBehavior.h"
#include "../Behaviors/ClusterBehavior.h"
#include "../Behaviors/DefenceBehavior.h"
#include "../Behaviors/DefenceBehaviorUtils.h"
#include "../Behaviors/EscapeBehavior.h"
#include "../Behaviors/ExplorationBehavior.h"
#include "../Goals/ExecuteHeroChain.h"
#include "../Behaviors/GatherArmyBehavior.h"
#include "../Behaviors/RecruitHeroBehavior.h"
#include "../Behaviors/StayAtTownBehavior.h"
#include "../Goals/Composition.h"
#include "../Goals/ExchangeSwapTownHeroes.h"
#include "../Goals/Invalid.h"
#include "Goals/RecruitHero.h"
#include "ResourceTrader.h"

namespace NK2AI
{

using namespace Goals;

namespace
{
const char * heroLockReasonName(HeroLockedReason reason)
{
	switch(reason)
	{
	case HeroLockedReason::STARTUP:
		return "startup";
	case HeroLockedReason::DEFENCE:
		return "defence";
	case HeroLockedReason::HERO_CHAIN:
		return "hero chain";
	case HeroLockedReason::NOT_LOCKED:
		return "not locked";
	}

	return "unknown reason";
}

constexpr size_t MAX_FAILED_PATHS_PER_HERO = 2;
constexpr int DAYS_HELD_BY_A_WAITING_ENEMY = 3;

/// Whether the fight for the monster at the end of the path costs at most breakthroughArmyLossRatio of the army.
/// A path through the guarded square counts that fight twice, on the square and on the monster, so no sum is taken.
bool isGuardFightAffordable(const AIPath & path)
{
	return std::max(path.armyLoss, path.targetObjectArmyLoss) <= breakthroughArmyLossRatio * path.heroArmy->estimateCombatValue();
}
}

// while we play vcmieagles graph can be shared
std::unique_ptr<ObjectGraph> Nullkiller::baseGraph;

Nullkiller::Nullkiller()
	: activeHero(nullptr)
	, activeHeroID(ObjectInstanceID::NONE)
	, targetTile(int3(-1))
	, activePathHero(nullptr)
	, activePathHeroID(ObjectInstanceID::NONE)
	, activePathDestination(int3(-1))
	, scanDepth(ScanDepth::MAIN_FULL)
	, useHeroChain(true)
	, lastTaskFailureHadPath(false)
	, lastTaskFailureStalePlan(false)
	, memory(std::make_unique<AIMemory>())
{

}

Nullkiller::~Nullkiller() = default;

bool canUseOpenMap(const std::shared_ptr<CCallback>& cb, const PlayerColor playerID)
{
	if(!cb->getStartInfo()->extraOptionsInfo.cheatsAllowed)
	{
		return false;
	}

	const TeamState * team = cb->getPlayerTeam(playerID);

	const auto hasHumanInTeam = vstd::contains_if(
		team->players,
		[cb](const PlayerColor teamMateID) -> bool
		{
			return cb->getPlayerState(teamMateID)->isHuman();
		}
	);

	return !hasHumanInTeam;
}

std::vector<HitMapInfo> getTownThreatsForDefenderReservation(const CGTownInstance * town, const Nullkiller * aiNk)
{
	std::vector<HitMapInfo> threats = aiNk->dangerHitMap->getTownThreats(town);
	threats.push_back(aiNk->dangerHitMap->getObjectThreat(town).fastestDanger);

	return threats;
}

void Nullkiller::init(const std::shared_ptr<CCallback> & cbInput, AIGateway * aiGwInput)
{
	cc = cbInput;
	aiGw = aiGwInput;
	playerID = aiGwInput->playerID;

	settings = std::make_unique<Settings>();

	PathfinderOptions pathfinderOptions(*cc);
	pathfinderOptions.useTeleportTwoWay = true;
	pathfinderOptions.useTeleportOneWay = false;
	pathfinderOptions.useTeleportOneWayRandom = false;
	pathfinderOptions.useCastleGate = true;
	// only a protected hero chooses the whirlpool exit, an unprotected one is routed onto the whirlpool and continues from where he lands
	pathfinderOptions.useTeleportWhirlpool = true;

	pathfinderCache = std::make_unique<PathfinderCache>(cc.get(), pathfinderOptions);

	if(canUseOpenMap(cc, playerID))
	{
		useObjectGraph = settings->isObjectGraphAllowed();
		openMap = settings->isOpenMap() || useObjectGraph;
	}
	else
	{
		useObjectGraph = false;
		openMap = false;
	}

	baseGraph.reset();
	priorityEvaluator.reset(new PriorityEvaluator(this));
	priorityEvaluators.reset(
		new SharedPool<PriorityEvaluator>(
			[&]()->std::unique_ptr<PriorityEvaluator>
			{
				return std::make_unique<PriorityEvaluator>(this);
			}));

	dangerHitMap.reset(new DangerHitMapAnalyzer(this));
	buildAnalyzer.reset(new BuildAnalyzer(this));
	objectClusterizer.reset(new ObjectClusterizer(this));
	dangerEvaluator.reset(new FuzzyHelper(this));
	fightOracle = std::make_unique<FightOracle>();
	pathfinder.reset(new AIPathfinder(this));
	armyManager.reset(new ArmyManager(cc.get(), this));
	heroManager.reset(new HeroManager(cc.get(), this));
	decomposer.reset(new DeepDecomposer(this));
	armyFormation.reset(new ArmyFormation(cc, this));
}

TaskPlanItem::TaskPlanItem(const TSubgoal & task)
	: affectedObjects(task->asTask()->getAffectedObjects())
	, task(task)
{
}

Goals::TTaskVec TaskPlan::getTasks() const
{
	Goals::TTaskVec result;

	for(auto & item : tasks)
	{
		result.push_back(taskptr(*item.task));
	}

	vstd::removeDuplicates(result);

	return result;
}

void TaskPlan::mergeAndFilter(const TSubgoal & task)
{
	TGoalVec blockers;

	if (task->asTask()->priority <= 0)
		return;

	for(auto & item : tasks)
	{
		for(auto objid : item.affectedObjects)
		{
			if(task == item.task || task->asTask()->isObjectAffected(objid) || (task->asTask()->getHero() != nullptr && task->asTask()->getHero() == item.task->asTask()->getHero()))
			{
				if(item.task->asTask()->priority >= task->asTask()->priority)
					return;

				blockers.push_back(item.task);
				break;
			}
		}
	}

	vstd::erase_if(tasks, [&](const TaskPlanItem & item)
		{
			return vstd::contains(blockers, item.task);
		});

	tasks.emplace_back(task);
}

void waitForDeliveries(const Goals::TGoalVec & tasks, const std::map<const Goals::AbstractGoal *, EvaluationContext> & contexts)
{
	std::set<ObjectInstanceID> receivers;

	for(const auto & task : tasks)
	{
		const auto * receiver = contexts.at(task.get()).deliveryReceiver;

		if(receiver && task->asTask()->priority > 0)
			receivers.insert(receiver->id);
	}

	// the large deliveries themselves stay: a receiver may carry an army on to a stronger hero
	for(const auto & task : tasks)
	{
		if(contexts.at(task.get()).deliveryReceiver)
			continue;

		// composed tasks report no hero of their own, so ask which tasks claim a receiver
		if(std::ranges::any_of(receivers, [&task](ObjectInstanceID receiver) { return task->asTask()->isObjectAffected(receiver); }))
			task->asTask()->priority = 0;
	}
}

TaskFailureAction chooseTaskFailureAction(bool hasAnySuccess, bool hasRemainingTasks, bool canReplan)
{
	if(hasAnySuccess)
		return TaskFailureAction::REPLAN;

	if(hasRemainingTasks)
		return TaskFailureAction::TRY_NEXT_TASK;

	if(canReplan)
		return TaskFailureAction::REPLAN;

	return TaskFailureAction::STOP_TURN;
}

Goals::TTask Nullkiller::choseBestTask(Goals::TGoalVec & tasks) const
{
	if(tasks.empty())
	{
		return taskptr(Invalid());
	}

	for(const TSubgoal & task : tasks)
	{
		if(task->asTask()->priority <= 0)
			task->asTask()->priority = priorityEvaluator->evaluate(task);
	}

	auto bestTask = *vstd::maxElementByFun(tasks, [](const Goals::TSubgoal& task) -> float
		{
			return task->asTask()->priority;
		});

	return taskptr(*bestTask);
}

Nullkiller::EvaluationContextMap Nullkiller::buildEvaluationContexts(const TGoalVec & tasks) const
{
	std::vector<std::optional<EvaluationContext>> contexts(tasks.size());

	tbb::parallel_for(
		tbb::blocked_range<size_t>(0, tasks.size(), 128),
		[this, &tasks, &contexts](const tbb::blocked_range<size_t> & r)
		{
			const auto evaluator = priorityEvaluators->acquire();
			for(size_t i = r.begin(); i != r.end(); ++i)
				contexts[i].emplace(evaluator->buildEvaluationContext(tasks[i]));
		}
	);

	EvaluationContextMap result;
	for(size_t i = 0; i != tasks.size(); ++i)
		result.try_emplace(tasks[i].get(), std::move(contexts[i].value()));

	return result;
}

Goals::TTaskVec Nullkiller::buildPlanAndFilter(
	TGoalVec & tasks,
	const EvaluationContextMap & evaluationContexts,
	int priorityTier) const
{
	TaskPlan taskPlan;

	tbb::parallel_for(
		tbb::blocked_range<size_t>(0, tasks.size(), 128),
		[this, &tasks, &evaluationContexts, priorityTier](const tbb::blocked_range<size_t> & r)
		{
			const auto evaluator = this->priorityEvaluators->acquire();
			for(size_t i = r.begin(); i != r.end(); i++)
			{
				const auto & task = tasks[i];
				if(task->asTask()->priority <= 0 || priorityTier != PriorityEvaluator::PriorityTier::BUILDINGS)
					task->asTask()->priority = evaluator->evaluate(
						task,
						priorityTier,
						evaluationContexts.at(task.get()));
			}
		}
	);

	// a threatened receiver has to run
	if(priorityTier != PriorityEvaluator::PriorityTier::ESCAPE)
		waitForDeliveries(tasks, evaluationContexts);

	std::ranges::sort(
		tasks,
		[](const TSubgoal & g1, const TSubgoal & g2) -> bool
		{
			return g2->asTask()->priority < g1->asTask()->priority;
		}
	);

	for(const TSubgoal & task : tasks)
	{
		taskPlan.mergeAndFilter(task);
	}

	return taskPlan.getTasks();
}

void Nullkiller::decompose(Goals::TGoalVec & results, const Goals::TSubgoal& behavior, int decompositionMaxDepth) const
{
	makingTurnInterruption.interruptionPoint();
	logAi->debug("Decomposing behavior %s", behavior->toString());
	const auto start = std::chrono::high_resolution_clock::now();
	decomposer->decompose(results, behavior, decompositionMaxDepth);

	makingTurnInterruption.interruptionPoint();
	logAi->debug("Decomposing behavior %s done in %ld", behavior->toString(), timeElapsed(start));
}

void Nullkiller::resetState()
{
	std::unique_lock lockGuard(aiStateMutex);

	lockedResources = TResources();
	savings.clear();
	scanDepth = ScanDepth::MAIN_FULL;
	lockedHeroes.clear();
	failedHeroPaths.clear();
	idleInteractions.clear();
	resetTaskExecutionContext();
	dangerHitMap->resetHitmap();
	useHeroChain = true;
	objectClusterizer->reset();

	if(!baseGraph && isObjectGraphAllowed())
	{
		baseGraph = std::make_unique<ObjectGraph>();
		baseGraph->updateGraph(this);
	}
}

void Nullkiller::invalidatePathfinderData()
{
	pathfinderInvalidated = true;
}

void Nullkiller::updateState()
{
	const auto start = std::chrono::high_resolution_clock::now();
	auto startMethod = start;
	std::map<std::string, uint64_t> methodToElapsedMs = {};
	logAi->trace("PERFORMANCE: NK2 AI updateState started");

	// a building may level up the visiting hero: the server rejects requests until the answer,
	// and answering rebuilds the hero roles that planning reads without aiStateMutex
	aiGw->waitTillFree();

	makingTurnInterruption.interruptionPoint();
	// planning expects one stack per creature; done before the lock, as the server replies to each merge
	for(const auto * hero : cc->getHeroesInfo())
		armyFormation->gatherSingleCreatureStacks(hero);
	std::unique_lock lockGuard(aiStateMutex);

	resetTaskExecutionContext();
	decomposer->reset();

	buildAnalyzer->update();
	methodToElapsedMs.emplace("buildAnalyzer->update", timeElapsed(startMethod));

	if(!pathfinderInvalidated && dangerHitMap->isHitMapUpToDate() && dangerHitMap->isTileOwnersUpToDate())
		logAi->trace("Skipping full state regeneration - up to date");
	else
	{
		startMethod = std::chrono::high_resolution_clock::now();
		memory->removeInvisibleOrDeletedObjects(*cc);
		methodToElapsedMs.emplace("memory->removeInvisibleOrDeletedObjects(*cc)", timeElapsed(startMethod));
		startMethod = std::chrono::high_resolution_clock::now();
		dangerHitMap->updateHitMap();
		methodToElapsedMs.emplace("dangerHitMap->updateHitMap()", timeElapsed(startMethod));
		startMethod = std::chrono::high_resolution_clock::now();
		dangerHitMap->calculateTileOwners();
		methodToElapsedMs.emplace("dangerHitMap->calculateTileOwners()", timeElapsed(startMethod));

		startMethod = std::chrono::high_resolution_clock::now();
		makingTurnInterruption.interruptionPoint();
		heroManager->update();
		methodToElapsedMs.emplace("heroManager->update()", timeElapsed(startMethod));

		logAi->trace("Updating paths");
		PathfinderSettings cfg;
		cfg.useHeroChain = useHeroChain;
		cfg.allowBypassObjects = true;

		if(scanDepth == ScanDepth::SMALL || isObjectGraphAllowed())
			cfg.mainTurnDistanceLimit = settings->getMainHeroTurnDistanceLimit();
		if(scanDepth != ScanDepth::ALL_FULL || isObjectGraphAllowed())
			cfg.scoutTurnDistanceLimit = settings->getScoutHeroTurnDistanceLimit();

		makingTurnInterruption.interruptionPoint();
		startMethod = std::chrono::high_resolution_clock::now();
		const auto heroes = getHeroesForPathfinding();
		methodToElapsedMs.emplace("getHeroesForPathfinding()", timeElapsed(startMethod));
		startMethod = std::chrono::high_resolution_clock::now();
		pathfinder->updatePaths(heroes, cfg);
		methodToElapsedMs.emplace("pathfinder->updatePaths(heroes, cfg)", timeElapsed(startMethod));

		if(isObjectGraphAllowed())
		{
			startMethod = std::chrono::high_resolution_clock::now();
			pathfinder->updateGraphs(
				heroes,
				scanDepth == ScanDepth::SMALL ? PathfinderSettings::MaxTurnDistanceLimit : 10, // TODO: Mircea: Move to constant
				scanDepth == ScanDepth::ALL_FULL ? PathfinderSettings::MaxTurnDistanceLimit : 3); // TODO: Mircea: Move to constant
			methodToElapsedMs.emplace("pathfinder->updateGraphs", timeElapsed(startMethod));
		}

		makingTurnInterruption.interruptionPoint();
		startMethod = std::chrono::high_resolution_clock::now();
		objectClusterizer->clusterize();
		methodToElapsedMs.emplace("objectClusterizer->clusterize()", timeElapsed(startMethod));
		pathfinderInvalidated = false;
	}

	startMethod = std::chrono::high_resolution_clock::now();
	armyManager->update();
	methodToElapsedMs.emplace("armyManager->update()", timeElapsed(startMethod));

	if(const auto timeElapsedMs = timeElapsed(start); timeElapsedMs > 250)
	{
		logAi->warn("PERFORMANCE: NK2 updateState took %ld ms", timeElapsedMs);

#if NK2AI_TRACE_LEVEL >= 1
		for(const auto & [name, elapsedMs] : methodToElapsedMs)
		{
			if(elapsedMs > 25)
				logAi->warn("PERFORMANCE: NK2 updateState %s took %ld ms", name, elapsedMs);
		}
#endif
	}
	else
	{
		logAi->info("PERFORMANCE: NK2 updateState took %ld ms", timeElapsedMs);
	}
}

const CGHeroInstance * Nullkiller::findRequiredTownDefender(const CGTownInstance * town) const
{
	const auto threats = getTownThreatsForDefenderReservation(town, this);
	const auto safeAttackRatio = settings->getSafeAttackRatio();
	const CGHeroInstance * result = nullptr;
	int bestCoveredThreats = 0;
	uint64_t bestStrength = 0;

	const auto evaluateHero = [&](const CGHeroInstance * hero)
	{
		if(!hero || hero->getOwner() != playerID)
			return;

		const int coveredThreats = Goals::countTownThreatsCoveredByDefender(*town, *hero, threats, safeAttackRatio);
		const bool reserveDefender = Goals::shouldReserveTownDefender(*town, *hero, threats, safeAttackRatio);
		const uint64_t strength = hero->estimateHeroCombatValue();

		if(!reserveDefender)
			return;

		if(coveredThreats > bestCoveredThreats || (coveredThreats == bestCoveredThreats && strength > bestStrength))
		{
			result = hero;
			bestCoveredThreats = coveredThreats;
			bestStrength = strength;
		}
	};

	evaluateHero(town->getGarrisonHero());
	evaluateHero(town->getVisitingHero());

	return result;
}

void Nullkiller::reserveRequiredTownDefenders()
{
	// Only urgent town threats reserve heroes here. Safe garrison heroes must
	// stay available for extraction, otherwise large town armies become idle.
	for(const auto * town : cc->getTownsInfo())
	{
		const auto * defender = findRequiredTownDefender(town);

		if(!defender)
			continue;

		const auto threats = getTownThreatsForDefenderReservation(town, this);
		const bool canBeAttackedNow = std::ranges::any_of(threats, [](const HitMapInfo & threat)
			{
				return threat.danger > 0 && threat.turn == 0;
			});

		// only days on which every enemy stays a turn away count: after some of them in a row
		// the waiting enemy does not hold the defender in the town anymore. An enemy seen later
		// in the day resets the count of a hero who is locked already
		if(canBeAttackedNow)
			defenderDays.erase(defender->id);

		if(getHeroLockedReason(defender) != HeroLockedReason::NOT_LOCKED)
			continue;

		if(!canBeAttackedNow)
		{
			auto & days = defenderDays[defender->id];
			const int today = cc->getCalendar().getCurrentDay();

			if(days.lastDay != today)
			{
				days.inRow = days.lastDay == today - 1 ? days.inRow + 1 : 1;
				days.lastDay = today;
			}
		}

		if(isDefenderInStandoff(defender))
			continue;

		logAi->debug("Reserving %s as defender of %s", defender->getNameTextID(), town->getNameTextID());
		lockHero(defender, HeroLockedReason::DEFENCE);
	}
}

bool Nullkiller::isDefenderInStandoff(const CGHeroInstance * hero) const
{
	const auto found = defenderDays.find(hero->id);

	return found != defenderDays.end()
		&& found->second.lastDay == cc->getCalendar().getCurrentDay()
		&& found->second.inRow > DAYS_HELD_BY_A_WAITING_ENEMY;
}

bool Nullkiller::isHeroLocked(const CGHeroInstance * hero) const
{
	return getHeroLockedReason(hero) != HeroLockedReason::NOT_LOCKED;
}

void Nullkiller::lockHero(const CGHeroInstance * hero, HeroLockedReason lockReason)
{
	if(!hero)
		return;

	// Hero locks record one current reason for this turn. They are not nested;
	// assigning another reason replaces the previous state.
	logAi->debug(
		"Setting lock reason for hero %s to %s (was %s).",
        hero->getNameTextID(),
		heroLockReasonName(lockReason),
		heroLockReasonName(getHeroLockedReason(hero)));
	lockedHeroes[hero] = lockReason;
}

void Nullkiller::unlockHero(const CGHeroInstance * hero)
{
	if(!hero)
		return;

	logAi->debug(
		"Clearing lock for hero %s (was %s).",
        hero->getNameTextID(),
		heroLockReasonName(getHeroLockedReason(hero)));

	lockedHeroes.erase(hero);
}

bool defenderMakesTownStableAfterTurnEnd(const CGTownInstance * town, const CGHeroInstance * defender, const Nullkiller * aiNk)
{
	const auto threats = getTownThreatsForDefenderReservation(town, aiNk);
	const auto defence = Goals::estimateTownDefence(*town, defender);
	const auto safeAttackRatio = aiNk->settings->getSafeAttackRatio();

	for(const auto & threat : threats)
	{
		if(threat.danger == 0 || threat.turn > 1)
			continue;

		if(!Goals::isTownDefenceSufficient(defence, threat, safeAttackRatio))
			return false;
	}

	return true;
}

bool Nullkiller::canReleaseDefenderForTownCapture(const CGHeroInstance * hero, const CGObjectInstance * target, const AIPath & path) const
{
	if(!hero || !target || path.targetHero != hero)
		return false;

	if(getHeroLockedReason(hero) != HeroLockedReason::DEFENCE)
		return false;

	if(path.exchangeCount != 1 || path.turn() > 1 || path.getFirstBlockedAction())
		return false;

	const auto * defendedTown = hero->getVisitedTown();
	if(!defendedTown || defendedTown->getOwner() != playerID)
		return false;

	if(defendedTown->getGarrisonHero() != hero && defendedTown->getVisitingHero() != hero)
		return false;

	const auto relation = cc->getPlayerRelations(target->tempOwner, playerID);
	const auto defenderMakesHomeStable = defenderMakesTownStableAfterTurnEnd(defendedTown, hero, this);
	const auto remainingTownReinforcement = armyManager->howManyReinforcementsCanBuy(defendedTown->getUpperArmy(), defendedTown);
	const auto calendar = cc->getCalendar();

	return Goals::isDefenderReleaseAllowedForTownCapture(
		*hero,
		*target,
		relation == PlayerRelations::ENEMIES,
		defenderMakesHomeStable,
		remainingTownReinforcement,
		calendar.getDayOfWeek(),
		calendar.getDaysInWeek());
}

bool Nullkiller::arePathHeroesLocked(const AIPath & path, const CGHeroInstance * releasedDefender) const
{
	if(getHeroLockedReason(path.targetHero) == HeroLockedReason::STARTUP)
	{
#if NK2AI_TRACE_LEVEL >= 1
		logAi->trace("Hero %s is locked by STARTUP. Discarding %s", path.targetHero->getNameTextID(), path.toString());
#endif
		return true;
	}

	for(const auto & node : path.nodes)
	{
		if(isPathKnownToFail(node))
		{
#if NK2AI_TRACE_LEVEL >= 1
			logAi->trace(
				"Hero %s already failed to reach %s this turn. Discarding %s",
				node.targetHero->getNameTextID(),
				node.coord.toString(),
				path.toString());
#endif
			return true;
		}

		auto lockReason = getHeroLockedReason(node.targetHero);

		if(lockReason != HeroLockedReason::NOT_LOCKED)
		{
			if(releasedDefender && node.targetHero == releasedDefender && lockReason == HeroLockedReason::DEFENCE)
				continue;

#if NK2AI_TRACE_LEVEL >= 1
			logAi->trace("Hero %s is locked by %d. Discarding %s", path.targetHero->getNameTextID(), (int)lockReason,  path.toString());
#endif
			return true;
		}
	}

	return false;
}

HeroLockedReason Nullkiller::getHeroLockedReason(const CGHeroInstance * hero) const
{
	const auto found = lockedHeroes.find(hero);
	return found != lockedHeroes.end() ? found->second : HeroLockedReason::NOT_LOCKED;
}

void Nullkiller::castViewSpell()
{
	if(cc->getCalendar().getDayOfWeek() != 1)
		return;

	// heroes move and objects get taken, so last week's sightings are dropped even if nobody casts today
	memory->spottedUnderFog.clear();

	for(const auto * hero : cc->getHeroesInfo())
	{
		for(const CSpell * spell : LIBRARY->spellh->getObjects())
		{
			// half of the mana stays for the battles
			if(!spell || !spell->isAdventure() || !hero->canCastThisSpell(spell) || hero->mana < 2 * hero->getSpellCost(spell))
				continue;

			const auto & mechanics = spell->getAdventureMechanics();
			spells::detail::ProblemImpl problem;
			if(!mechanics.getEffectAs<ViewWorldEffect>(hero) || !mechanics.canBeCast(problem, cc.get(), hero))
				continue;

			const auto wait = cc->waitTillRealize;
			cc->waitTillRealize = true;
			cc->castSpell(hero, spell->getId(), int3(-1, -1, -1));
			cc->waitTillRealize = wait;
			return;
		}
	}
}

void Nullkiller::makeTurn()
{
	pathfinderTurnStorageMisses.store(0);
	const int MAX_DEPTH = 10;
	resetState();
	Goals::TGoalVec tasks;
	tracePlayerStatus(true);
	bool resourcesTradedThisTurn = false;

	castViewSpell();

	// a sale for the new creatures is the trade of this turn, so that nothing sold is bought back
	if(cc->getCalendar().getDayOfWeek() == 1)
		resourcesTradedThisTurn = ResourceTrader::sellSurplusForArmy(*cc, getFreeResources());

	for(int pass = 1; pass <= settings->getMaxPass() && cc->getPlayerStatus(playerID) == EPlayerStatus::INGAME; pass++)
	{
		if (pathfinderTurnStorageMisses.load() != 0)
		{
			logAi->trace("Nullkiller::makeTurn AINodeStorage had %d nodeAllocationFailures in previous pass", pathfinderTurnStorageMisses.load());
			pathfinderTurnStorageMisses.store(0);
		}

		if (!updateStateAndExecutePriorityPass(tasks, pass))
			return;

		reserveRequiredTownDefenders();

		tasks.clear();
		decompose(tasks, sptr(CaptureObjectsBehavior()), 1);
		decompose(tasks, sptr(ClusterBehavior()), MAX_DEPTH);
		decompose(tasks, sptr(DefenceBehavior()), MAX_DEPTH);
		decompose(tasks, sptr(EscapeBehavior()), 1);
		decompose(tasks, sptr(GatherArmyBehavior()), MAX_DEPTH);
		// decompose(tasks, sptr(StayAtTownBehavior()), MAX_DEPTH);

		decompose(tasks, sptr(ExplorationBehavior()), MAX_DEPTH);
		updateConquest(tasks);
		updateOpeningGuard(tasks);

		const auto evaluationContexts = buildEvaluationContexts(tasks);
		TTaskVec selectedTasks;
		int prioOfTask = 0;
		// a guard is broken through only after the whole map was searched for something cheaper
		const int lastTier = scanDepth == ScanDepth::ALL_FULL
			? PriorityEvaluator::PriorityTier::MAX_PRIORITY_TIER
			: PriorityEvaluator::PriorityTier::DEFEND;
		for(int prio = PriorityEvaluator::PriorityTier::INSTAKILL; prio <= lastTier; ++prio)
		{
			prioOfTask = prio;
			selectedTasks = buildPlanAndFilter(tasks, evaluationContexts, prio);
			if (!selectedTasks.empty())
			{
				// Activate for deep debugging, otherwise too noisy even for trace level 2
// #if NK2AI_TRACE_LEVEL >= 2
// 				for(auto t : tasks)
// 				{
// 					logAi->info("task of prio %d: %s, prio: %f", prio, t->toString(), t->asTask()->priority);
// 				}
// 				for(auto t : selectedTasks)
// 				{
// 					logAi->info("selected task of prio %d: %s, prio: %f", prio, t->toString(), t->priority);
// 				}
// #endif
				break;
			}
		}

		std::ranges::sort(selectedTasks, [](const TTask& a, const TTask& b)
		{
			return a->priority > b->priority;
		});

		bool hasAnySuccess = false;
		bool hasAnyFailure = false;
		if(selectedTasks.empty())
		{
			if(hasUnlockedHeroWithMovement() && scanDepth != ScanDepth::ALL_FULL)
			{
				logAi->info(
					"Pass %d: No worthwhile tasks found while unlocked heroes can still move. Increasing to ScanDepth::ALL_FULL",
					pass);
				scanDepth = ScanDepth::ALL_FULL;
				useHeroChain = false;
				hasAnySuccess = true;
			}
			else
			{
				logAi->debug("Pass %d: No worthwhile tasks found.", pass);
			}
		}

		for(size_t selectedTaskIndex = 0; selectedTaskIndex < selectedTasks.size(); ++selectedTaskIndex)
		{
			const auto & selectedTask = selectedTasks[selectedTaskIndex];

			if(cc->getPlayerStatus(playerID) != EPlayerStatus::INGAME)
				return;

			if(!areAffectedObjectsPresent(selectedTask))
			{
				logAi->debug("Affected object not found. Canceling task.");
				continue;
			}

			// an earlier task of this pass may have used up the last free wandering hero slot
			if(const auto * hero = findHeroUnableToLeaveGarrison(selectedTask))
			{
				logAi->debug("Hero %s can no longer leave garrison. Canceling task.", hero->getNameTextID());
				continue;
			}

			std::string taskDescription = selectedTask->toString();
			HeroRole heroRole = getTaskRole(selectedTask);

			if(heroRole != HeroRole::MAIN || selectedTask->getHeroExchangeCount() <= 1)
				useHeroChain = false;

			// TODO: Mircea: AI suffers from lack of capability, no point to activate SMALL, to test more before deleting the code entirely
			// old-todo: better to check turn distance here instead of priority
			// if((heroRole != HeroRole::MAIN || selectedTask->priority < SMALL_SCAN_MIN_PRIORITY)
			// 	&& scanDepth == ScanDepth::MAIN_FULL)
			// {
			// 	useHeroChain = false;
			// 	scanDepth = ScanDepth::SMALL;
			//
			// 	logAi->trace(
			// 		"Goal %s has low priority %f so decreasing scan depth to gain performance.",
			// 		taskDescription,
			// 		selectedTask->priority);
			// }

			if(selectedTask->priority <= 0)
			{
				if(hasUnlockedHeroWithMovement() && scanDepth != ScanDepth::ALL_FULL)
				{
					logAi->info(
						"Pass %d: Unlocked heroes can still move but goal %s has too low priority %f. Increasing to ScanDepth::ALL_FULL",
						pass,
						taskDescription,
						selectedTask->priority);

					scanDepth = ScanDepth::ALL_FULL;
					useHeroChain = false;
					hasAnySuccess = true;
					break;
				}

				logAi->trace("Pass %d: Goal %s has too low priority. It is not worth doing it.", pass, taskDescription);
				continue;
			}

			logAi->info("Pass %d: Performing task (prioOfTask %d) %s with prio: %d", pass, prioOfTask, selectedTask->toString(), selectedTask->priority);

			if(HeroPtr heroPtr(selectedTask->getHero(), cc.get()); selectedTask->getHero() && !heroPtr.isVerified(false))
			{
				logAi->error("Nullkiller::makeTurn Skipping pass due to unverified hero: %s", heroPtr.nameOrDefault());
			}
			else
			{
				if(!executeTask(selectedTask))
				{
					hasAnyFailure = true;
					if(!lastTaskFailureHadPath && !lastTaskFailureStalePlan)
						lockTaskHeroes(selectedTask, HeroLockedReason::HERO_CHAIN);

					const bool hasRemainingTasks = selectedTaskIndex + 1 < selectedTasks.size();
					const auto failureAction = chooseTaskFailureAction(hasAnySuccess, hasRemainingTasks, hasUnlockedHeroWithMovement());

					if(failureAction == TaskFailureAction::TRY_NEXT_TASK)
					{
						logAi->warn("Task failed to execute. Trying the next available task.");
						continue;
					}

					if(failureAction == TaskFailureAction::REPLAN)
					{
						logAi->warn("Task failed to execute. Replanning.");
						hasAnySuccess = true;
						break;
					}

					return;
				}
				hasAnySuccess = true;
			}
		}

		if(!resourcesTradedThisTurn)
		{
			resourcesTradedThisTurn = ResourceTrader::trade(*buildAnalyzer, *cc, getFreeResources());
			hasAnySuccess |= resourcesTradedThisTurn;
		}

		// the tasks after a failed one may all have been skipped, while the ones left out of this pass still wait
		if(!hasAnySuccess && hasAnyFailure)
			hasAnySuccess = chooseTaskFailureAction(false, false, hasUnlockedHeroWithMovement()) == TaskFailureAction::REPLAN;

		if(!hasAnySuccess)
		{
			if(hasUnlockedHeroWithMovement())
				logAi->debug("Pass %d: No worthwhile task was found at full scan depth. AI turn is complete.", pass);
			else
				logAi->debug("Pass %d: No unlocked mobile hero remains. AI turn is complete.", pass);

			tracePlayerStatus(false);
			return;
		}

		for(const auto * heroInfo : cc->getHeroesInfo())
			AIGateway::pickBestArtifacts(cc, heroInfo);

		if(pass == settings->getMaxPass())
			logAi->warn("MaxPass reached. Terminating AI turn.");
	}
}

const CGHeroInstance * Nullkiller::findStrikeHero() const
{
	const CGHeroInstance * strongest = nullptr;
	const CGHeroInstance * marching = nullptr;
	uint64_t bestStrength = 0;
	uint64_t marchingStrength = 0;

	for(const auto * hero : cc->getHeroesInfo())
	{
		if(heroManager->getHeroRoleOrDefaultInefficient(hero) != HeroRole::MAIN)
			continue;

		const uint64_t strength = getHeroArmyStrengthWithCommander(hero, hero);

		if(!strongest || strength > bestStrength)
		{
			strongest = hero;
			bestStrength = strength;
		}

		if(hero->id == conquest.hero)
		{
			marching = hero;
			marchingStrength = strength;
		}
	}

	// the hero on the way keeps the town while he is about as strong, so two equal heroes do not take turns
	if(marching && marchingStrength >= bestStrength * 4 / 5)
		strongest = marching;

	return strongest;
}

void Nullkiller::updateConquest(const Goals::TGoalVec & tasks)
{
	const CGHeroInstance * strongest = findStrikeHero();
	std::vector<ConquestCandidate> candidates;

	for(const auto & task : tasks)
	{
		const auto * chain = dynamic_cast<const Goals::ExecuteHeroChain *>(task.get());

		if(!chain || !isEnemyTownCaptureTarget(cc->tryGetObj(ObjectInstanceID(chain->objid)), this))
			continue;

		const AIPath & path = chain->getPath();
		candidates.push_back({ObjectInstanceID(chain->objid), path.targetHero->id, static_cast<int>(path.turn()), path.movementCost()});
	}

	const ObjectInstanceID previous = conquest.town;

	conquest.update(
		candidates,
		strongest ? strongest->id : ObjectInstanceID(),
		[this](ObjectInstanceID town)
		{
			return isEnemyTownCaptureTarget(cc->tryGetObj(town), this);
		},
		cc->getCalendar().getCurrentDay());

	if(conquest.town != previous)
		logAi->info("Conquest of town %d by hero %d, was town %d", conquest.town.getNum(), conquest.hero.getNum(), previous.getNum());
}

bool Nullkiller::isConquestTask(const Goals::ITask & task) const
{
	const auto * hero = task.getHero();

	return conquest.isActive() && hero && hero->id == conquest.hero && task.isObjectAffected(conquest.town);
}

void Nullkiller::updateOpeningGuard(const Goals::TGoalVec & tasks)
{
	const CGHeroInstance * hero = findStrikeHero();
	std::map<ObjectInstanceID, int> turnsToGuard;

	for(const auto & task : tasks)
	{
		const auto * chain = dynamic_cast<const Goals::ExecuteHeroChain *>(task.get());

		if(!chain)
			continue;

		const AIPath & path = chain->getPath();
		const auto * target = cc->tryGetObj(ObjectInstanceID(chain->objid));

		if(!target || target->ID != Obj::MONSTER || path.targetHero != hero || chain->getHeroExchangeCount() > 1 || !isGuardFightAffordable(path))
			continue;

		const auto [found, inserted] = turnsToGuard.try_emplace(target->id, path.turn());

		if(!inserted)
			vstd::amin(found->second, path.turn());
	}

	const ObjectInstanceID previous = openingGuard;
	openingGuard = ObjectInstanceID();
	openingHero = ObjectInstanceID();

	if(turnsToGuard.empty())
		return;

	std::set<ObjectInstanceID> guards;

	for(const auto & [guard, turns] : turnsToGuard)
		guards.insert(guard);

	// a fight has to open more than the hero sees from one tile
	const int sight = hero->getSightRadius();
	const int fewTiles = 3 * sight * sight;
	std::pair<int, int> best;

	for(const auto & [guard, opening] : findGuardOpenings(*this, guards))
	{
		if(!opening.towns && opening.tiles <= fewTiles)
			continue;

		// towns first, then land for each turn of the way
		std::pair<int, int> value(opening.towns, opening.tiles / (turnsToGuard.at(guard) + 1));

		// the chosen monster is kept while it still opens enough, so the hero does not turn back halfway
		if(guard == previous)
			value.first = std::numeric_limits<int>::max();

		if(!openingGuard.hasValue() || value > best)
		{
			best = value;
			openingGuard = guard;
			openingHero = hero->id;
		}
	}

	if(openingGuard.hasValue() && openingGuard != previous)
		logAi->info("Hero %d is to clear monster %d, which closes the way", openingHero.getNum(), openingGuard.getNum());
}

bool Nullkiller::isOpeningTask(const Goals::ITask & task) const
{
	const auto * chain = dynamic_cast<const Goals::ExecuteHeroChain *>(&task);

	return chain && openingGuard.hasValue() && ObjectInstanceID(chain->objid) == openingGuard && chain->getPath().targetHero->id == openingHero
		&& chain->getHeroExchangeCount() <= 1 && isGuardFightAffordable(chain->getPath());
}

bool Nullkiller::updateStateAndExecutePriorityPass(Goals::TGoalVec & tempResults, const int passIndex)
{
	updateState();

	Goals::TTask bestPrioPassTask = taskptr(Goals::Invalid());
	for(int i = 1; i <= settings->getMaxPriorityPass() && cc->getPlayerStatus(playerID) == EPlayerStatus::INGAME; i++)
	{
		tempResults.clear();

		// TODO: Mircea: Should merge recruiting from DefenseBehavior
		decompose(tempResults, sptr(RecruitHeroBehavior()), 1);
		// TODO: Mircea: Should merge recruiting from DefenseBehavior
		decompose(tempResults, sptr(BuyArmyBehavior()), 1);
		decompose(tempResults, sptr(BuildingBehavior()), 1);

		bestPrioPassTask = choseBestTask(tempResults);

		if(bestPrioPassTask->priority > 0)
		{
			logAi->info("Pass %d: priorityPass %d: Performing task %s with prio: %d", passIndex, i, bestPrioPassTask->toString(), bestPrioPassTask->priority);

			const bool isRecruitHeroGoal = dynamic_cast<RecruitHero*>(bestPrioPassTask.get()) != nullptr;
			HeroPtr heroPtr(bestPrioPassTask->getHero(), cc.get());
			if(!isRecruitHeroGoal && bestPrioPassTask->getHero() && !heroPtr.isVerified(false))
			{
				logAi->error("Nullkiller::updateStateAndExecutePriorityPass Skipping priorityPass due to unverified hero: %s", heroPtr.nameOrDefault());
			}
			else if(!executeTask(bestPrioPassTask))
			{
				logAi->warn("Task failed to execute during priority pass. Continuing with regular turn planning.");
				break;
			}

			updateState();
		}
		else
		{
			break;
		}

		if(i == settings->getMaxPriorityPass())
		{
			logAi->warn("MaxPriorityPass reached. Terminating priorityPass loop.");
		}
	}
	return true;
}

bool Nullkiller::areAffectedObjectsPresent(const Goals::TTask & task) const
{
	auto affectedObjs = task->getAffectedObjects();

	for(auto oid : affectedObjs)
	{
		if(!cc->tryGetObj(oid))
			return false;
	}

	return true;
}

HeroRole Nullkiller::getTaskRole(const Goals::TTask & task) const
{
	HeroPtr heroPtr(task->getHero(), cc.get());
	HeroRole heroRole = HeroRole::MAIN;

	if(heroPtr.isVerified())
		heroRole = heroManager->getHeroRoleOrDefault(heroPtr);

	return heroRole;
}

std::vector<const CGHeroInstance *> Nullkiller::getTaskHeroes(const Goals::TTask & task) const
{
	std::vector<const CGHeroInstance *> heroes;

	if(const auto * hero = task->getHero())
		heroes.push_back(hero);

	for(const auto objectId : task->getAffectedObjects())
	{
		if(const auto * hero = cc->getHero(objectId))
			heroes.push_back(hero);
	}

	vstd::removeDuplicates(heroes);

	return heroes;
}

void Nullkiller::lockTaskHeroes(const Goals::TTask & task, HeroLockedReason lockReason)
{
	for(const auto * hero : getTaskHeroes(task))
	{
		if(hero->getOwner() == playerID)
			lockHero(hero, lockReason);
	}
}

bool Nullkiller::hasUnlockedHeroWithMovement() const
{
	return vstd::contains_if(
		cc->getHeroesInfo(),
		[this](const CGHeroInstance * hero) -> bool
		{
			return !hero->isGarrisoned()
				&& !isHeroLocked(hero)
				&& hero->movementPointsRemaining() > 100;
		});
}

void Nullkiller::resetTaskExecutionContext()
{
	activePathHero = nullptr;
	activePathHeroID = ObjectInstanceID::NONE;
	activePathDestination = int3(-1);
	setActive(nullptr, int3(-1));
	setTargetObject(-1);
	lastTaskFailureHadPath = false;
	lastTaskFailureStalePlan = false;
}

bool Nullkiller::rememberActivePathFailure()
{
	if(!activePathHeroID.hasValue() || !activePathDestination.isValid())
		return false;

	const auto alreadyRemembered = vstd::contains_if(
		failedHeroPaths,
		[this](const FailedHeroPath & failedPath)
		{
			return failedPath.hero == activePathHeroID && failedPath.destination == activePathDestination;
		});

	if(!alreadyRemembered)
		failedHeroPaths.push_back({ activePathHeroID, activePathDestination });

	const size_t heroFailureCount = std::count_if(
		failedHeroPaths.begin(),
		failedHeroPaths.end(),
		[this](const FailedHeroPath & failedPath)
		{
			return failedPath.hero == activePathHeroID;
		});

	if(heroFailureCount >= MAX_FAILED_PATHS_PER_HERO)
	{
		lockHero(activePathHero, HeroLockedReason::HERO_CHAIN);
		logAi->warn(
			"Hero %d failed %zu different paths. Excluding it from further tasks this turn.",
			activePathHeroID.getNum(),
			heroFailureCount);
	}

	logAi->debug(
		"Rejecting failed path for hero %d to %s for the rest of this turn.",
		activePathHeroID.getNum(),
		activePathDestination.toString());
	return true;
}

bool Nullkiller::repeatsIdleInteraction(const CGHeroInstance * hero, const int3 & tile)
{
	const FailedHeroPath interaction{ hero->id, tile };
	const auto sameInteraction = [&interaction](const FailedHeroPath & other)
	{
		return other.hero == interaction.hero && other.destination == interaction.destination;
	};

	if(vstd::contains_if(idleInteractions, sameInteraction))
		return true;

	idleInteractions.push_back(interaction);
	return false;
}

bool Nullkiller::canSwapGarrisonHero(const CGTownInstance * town) const
{
	// without a visiting hero to take its place, the garrison hero becomes one more wandering hero
	return town->getVisitingHero() || cc->getHeroCount(playerID, false) < cc->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP);
}

const CGHeroInstance * Nullkiller::findHeroUnableToLeaveGarrison(const Goals::TTask & task) const
{
	const auto cannotLeave = [this](const CGHeroInstance * hero)
	{
		return hero && hero->isGarrisoned() && hero->getVisitedTown() && !canSwapGarrisonHero(hero->getVisitedTown());
	};

	if(cannotLeave(task->getHero()))
		return task->getHero();

	const auto * composition = dynamic_cast<const Composition *>(task.get());

	if(!composition)
		return nullptr;

	for(const auto & goal : composition->decompose(this))
	{
		if(!goal->isElementar())
			continue;

		if(const auto * hero = taskptr(*goal)->getHero(); cannotLeave(hero))
			return hero;

		// a swap with no hero to put into the garrison moves the current garrison hero out
		if(const auto * swap = dynamic_cast<const ExchangeSwapTownHeroes *>(goal.get()); swap && !swap->getGarrisonHero() && cannotLeave(swap->getTargetTown()->getGarrisonHero()))
			return swap->getTargetTown()->getGarrisonHero();
	}

	return nullptr;
}

bool Nullkiller::isPathKnownToFail(const AIPathNodeInfo & node) const
{
	return node.targetHero && isDestinationKnownToFail(node.targetHero->id, node.coord);
}

bool Nullkiller::isDestinationKnownToFail(const ObjectInstanceID & hero, const int3 & tile) const
{
	return vstd::contains_if(
		failedHeroPaths,
		[&hero, &tile](const FailedHeroPath & failedPath)
		{
			return failedPath.hero == hero && failedPath.destination == tile;
		});
}

bool Nullkiller::executeTask(const Goals::TTask & task)
{
	auto start = std::chrono::high_resolution_clock::now();
	std::string taskDescr = task->toString();
	resetTaskExecutionContext();

	// previous task may have opened a question, e.g. building that levels up visiting hero,
	// and server rejects any action until it is answered
	aiGw->waitTillFree();

	makingTurnInterruption.interruptionPoint();
	logAi->debug("Trying to realize %s (value %2.3f)", taskDescr, task->priority);
	const int sentRequestsBefore = aiGw->sentRequestsCount;

	try
	{
		task->accept(aiGw);
		logAi->trace("Task %s completed in %lld", taskDescr, timeElapsed(start));
	}
	catch(goalFulfilledException &)
	{
		logAi->trace("Task %s completed in %lld", taskDescr, timeElapsed(start));
	}
	catch(stalePlanException & e)
	{
		// the task is planned again with fresh paths, so neither its destination nor its heroes are excluded for the turn
		lastTaskFailureStalePlan = true;
		invalidatePathfinderData();
		logAi->warn("Task %s was planned before an earlier task changed the map: %s", taskDescr, e.what());
		return false;
	}
	catch(unreachableTargetException & e)
	{
		lastTaskFailureHadPath = rememberActivePathFailure();
		invalidatePathfinderData();
		logAi->warn("Task %s can not reach its target: %s", taskDescr, e.what());
		return false;
	}
	catch(cannotFulfillGoalException & e)
	{
		lastTaskFailureHadPath = rememberActivePathFailure();
		invalidatePathfinderData();
		logAi->error("Failed to realize subgoal of type %s.", taskDescr);
		logAi->error("The error message was: %s", e.what());
		return false;
	}

	// game state is unchanged, so the same task would be selected again on every following pass
	if(activePathHeroID.hasValue() && aiGw->sentRequestsCount == sentRequestsBefore)
	{
		logAi->warn("Task %s sent no requests to the server. Treating it as failed.", taskDescr);
		lastTaskFailureHadPath = rememberActivePathFailure();
		return false;
	}

	return true;
}

TResources Nullkiller::getFreeResources() const
{
	auto freeRes = cc->getResourceAmount() - lockedResources;
	// a purchase proposed with this gold would fail and end the pass that hires the carrier
	freeRes[EGameResID::GOLD] -= heroManager->carrierGoldReserve();
	freeRes.removeNegative();
	return freeRes;
}

void Nullkiller::lockResources(const TResources & res)
{
	lockedResources += res;
	savings.push_back(res);
}

bool Nullkiller::keepsSavingsOnSchedule(const TResources & cost) const
{
	const auto stock = cc->getResourceAmount();
	const auto income = buildAnalyzer->getDailyIncome();
	const auto keepsDay = [&](const TResources & saving)
	{
		const auto daysWith = [&](const TResources & available)
		{
			auto missing = saving - available;
			missing.removeNegative();
			return missing.turnsToAccumulate(income);
		};
		const int days = daysWith(stock);

		// a saving out of reach of the income allows no spending at all
		return days != INT_MAX && daysWith(stock - cost) == days;
	};

	// the sum alone would hide one saving behind a rare resource of another, the savings alone would count gold twice
	return stock.canAfford(cost) && keepsDay(lockedResources) && std::ranges::all_of(savings, keepsDay);
}

std::shared_ptr<const CPathsInfo> Nullkiller::getPathsInfo(const CGHeroInstance * h) const
{
	return pathfinderCache->getPathsInfo(h);
}

void Nullkiller::invalidatePaths()
{
	pathfinderCache->invalidatePaths();
}

void Nullkiller::tracePlayerStatus(bool beginning) const
{
#if NK2AI_TRACE_LEVEL >= 1
	float totalHeroesStrength = 0;
	int totalTownsLevel = 0;
	for (const auto *heroInfo : cc->getHeroesInfo())
	{
		totalHeroesStrength += heroInfo->estimateHeroCombatValue();
	}
	for (const auto *townInfo : cc->getTownsInfo())
	{
		totalTownsLevel += townInfo->getTownLevel();
	}

	const auto *firstWord = beginning ? "Beginning:" : "End:";
	logAi->info("%s totalHeroesStrength: %f, totalTownsLevel: %d, resources: %s", firstWord, totalHeroesStrength, totalTownsLevel, cc->getResourceAmount().toString());
#endif
}

HeroMap<HeroRole> Nullkiller::getHeroesForPathfinding() const
{
	HeroMap<HeroRole> activeHeroes;
	for(auto hero : cc->getHeroesInfo())
	{
		activeHeroes[hero] = heroManager->getHeroRoleOrDefaultInefficient(hero);
	}
	return activeHeroes;
}

}
