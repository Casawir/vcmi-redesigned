/*
* Nullkiller.h, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#pragma once

#include "PriorityEvaluator.h"
#include "FuzzyHelper.h"
#include "Strategy/FightOracle.h"
#include "Settings.h"
#include "AIMemory.h"
#include "DeepDecomposer.h"
#include "../Analyzers/DangerHitMapAnalyzer.h"
#include "../Analyzers/BuildAnalyzer.h"
#include "../Analyzers/ArmyManager.h"
#include "../Analyzers/HeroManager.h"
#include "../Analyzers/ObjectClusterizer.h"
#include "../Helpers/ArmyFormation.h"

#include "../../../lib/ConditionalWait.h"
#include "../../../lib/mapObjects/army/CStackBasicDescriptor.h"

class PathfinderCache;

namespace NK2AI
{

const float MIN_PRIORITY = 0.01f;
const float SMALL_SCAN_MIN_PRIORITY = 0.4f;

enum class HeroLockedReason
{
	NOT_LOCKED = 0,

	STARTUP = 1,

	DEFENCE = 2,

	HERO_CHAIN = 3
};

enum class ScanDepth
{
	MAIN_FULL = 0,

	SMALL = 1,

	ALL_FULL = 2
};

struct TaskPlanItem
{
	std::vector<ObjectInstanceID> affectedObjects;
	Goals::TSubgoal task;

	TaskPlanItem(const Goals::TSubgoal& goal);
};

class TaskPlan
{
private:
	std::vector<TaskPlanItem> tasks;

public:
	Goals::TTaskVec getTasks() const;
	void mergeAndFilter(const Goals::TSubgoal& task);
};

enum class TaskFailureAction
{
	TRY_NEXT_TASK,
	REPLAN,
	STOP_TURN
};

TaskFailureAction chooseTaskFailureAction(bool hasAnySuccess, bool hasRemainingTasks, bool canReplan);

std::vector<HitMapInfo> getTownThreatsForDefenderReservation(const CGTownInstance * town, const Nullkiller * aiNk);

/// Puts off the own tasks of a hero who can be given a large army this turn, so that he is still there when it arrives
void waitForDeliveries(const Goals::TGoalVec & tasks, const std::map<const Goals::AbstractGoal *, EvaluationContext> & contexts);

class NullkillerTestAccess;

class Nullkiller
{
private:
	friend class NullkillerTestAccess;

	struct FailedHeroPath
	{
		ObjectInstanceID hero;
		int3 destination;
	};

	const CGHeroInstance * activeHero;
	ObjectInstanceID activeHeroID;
	int3 targetTile;
	const CGHeroInstance * activePathHero;
	ObjectInstanceID activePathHeroID;
	int3 activePathDestination;
	ObjectInstanceID targetObject;
	HeroMap<HeroLockedReason> lockedHeroes;
	/// garrison heroes whom the defence plan of this pass replaces with another hero
	std::set<const CGHeroInstance *> replacedGarrisonHeroes;
	std::map<ObjectInstanceID, ObjectInstanceID> defendersNeedingRoom; ///< town to the hero who has to merge with its army
	/// Days in a row on which a hero was needed against an enemy which could not attack that turn, kept across turns
	struct DefenderDays
	{
		int lastDay = -1;
		int inRow = 0;
	};
	std::map<ObjectInstanceID, DefenderDays> defenderDays;
	std::vector<FailedHeroPath> failedHeroPaths;
	std::vector<FailedHeroPath> idleInteractions;
	std::unique_ptr<PathfinderCache> pathfinderCache;
	std::optional<CStackBasicDescriptor> computerAlly; ///< BattleInfo::computerAlly of the current day
	uint64_t computerAllyValue = 0;
	ScanDepth scanDepth;
	TResources lockedResources;
	std::vector<TResources> savings; ///< each lockResources call of the turn, lockedResources is their sum
	bool useHeroChain;
	bool openMap;
	bool useObjectGraph;
	bool pathfinderInvalidated;
	std::atomic_bool heroMovedSincePaths = false; ///< since the paths of the pathfinder were calculated
	bool lastTaskFailureHadPath;
	bool lastTaskFailureStalePlan; ///< last task failed because its path was calculated before an earlier task of the pass

public:
	static std::unique_ptr<ObjectGraph> baseGraph;

	std::unique_ptr<DangerHitMapAnalyzer> dangerHitMap;
	std::unique_ptr<BuildAnalyzer> buildAnalyzer;
	std::unique_ptr<ObjectClusterizer> objectClusterizer;
	std::unique_ptr<PriorityEvaluator> priorityEvaluator;
	std::unique_ptr<SharedPool<PriorityEvaluator>> priorityEvaluators;
	std::unique_ptr<AIPathfinder> pathfinder;
	std::atomic_int32_t pathfinderTurnStorageMisses;
	std::unique_ptr<HeroManager> heroManager;
	std::unique_ptr<ArmyManager> armyManager;
	std::unique_ptr<AIMemory> memory;
	std::unique_ptr<FuzzyHelper> dangerEvaluator;
	std::unique_ptr<FightOracle> fightOracle;
	std::unique_ptr<DeepDecomposer> decomposer;
	std::unique_ptr<ArmyFormation> armyFormation;
	std::unique_ptr<Settings> settings;
	/// Same value as AIGateway->playerID
	PlayerColor playerID;
	AIGateway * aiGw;
	/// Same value as AIGateway->cc
	std::shared_ptr<CCallback> cc;
	std::mutex aiStateMutex;
	mutable ThreadInterruption makingTurnInterruption;

	Nullkiller();
	virtual ~Nullkiller();
	void init(const std::shared_ptr<CCallback> & cbInput, AIGateway * aiGwInput);
	virtual void makeTurn();
	/// On the first day of a week one hero with mana to spare casts a view spell, so exploration knows where objects are
	void castViewSpell();
	bool updateStateAndExecutePriorityPass(Goals::TGoalVec& tempResults, int passIndex);
	bool isActive(const CGHeroInstance * hero) const { return activeHero == hero; }
	bool isHeroLocked(const CGHeroInstance * hero) const;
	bool isReplacedGarrisonHero(const CGHeroInstance * hero) const { return replacedGarrisonHeroes.contains(hero); }
	/// The creatures which join our hero for the fight on the tile, nullptr without them
	const CStackBasicDescriptor * getAlly(const CGHeroInstance * hero, const int3 & tile) const;
	/// AI value of the creatures of getAlly, 0 without them
	uint64_t getAllyValue(const CGHeroInstance * hero, const int3 & tile) const;
	/// The defender for whom purchases into `army` from the dwelling have to leave slots, nullptr if there is none
	const CGHeroInstance * getDefenderNeedingRoom(const CCreatureSet * army, const CGDwelling * dwelling) const;
	/// True once the hero waited as a town defender for an enemy a turn away on so many days in a row
	/// that such an enemy no longer keeps the hero there
	bool isDefenderInStandoff(const CGHeroInstance * hero) const;
	HeroPtr getActiveHero() { return HeroPtr(activeHero, cc.get()); }
	HeroLockedReason getHeroLockedReason(const CGHeroInstance * hero) const;
	int3 getTargetTile() const { return targetTile; }
	/// Whether the hero already failed to get to this tile during the current turn
	bool isDestinationKnownToFail(const ObjectInstanceID & hero, const int3 & tile) const;
	ObjectInstanceID getTargetObject() const { return targetObject; }
	void setTargetObject(int objid) { targetObject = ObjectInstanceID(objid); }
	void setActive(const CGHeroInstance * hero, int3 tile)
	{
		if(hero && !activePathHeroID.hasValue())
		{
			activePathHero = hero;
			activePathHeroID = hero->id;
			activePathDestination = tile;
		}

		activeHero = hero;
		activeHeroID = hero ? hero->id : ObjectInstanceID::NONE;
		targetTile = tile;
	}
	void lockHero(const CGHeroInstance * hero, HeroLockedReason lockReason);
	void unlockHero(const CGHeroInstance * hero);
	bool canReleaseDefenderForTownCapture(const CGHeroInstance * hero, const CGObjectInstance * target, const AIPath & path) const;
	bool arePathHeroesLocked(const AIPath & path, const CGHeroInstance * releasedDefender = nullptr) const;
	/// Records an interaction that left the hero in place; true if it already happened this turn
	bool repeatsIdleInteraction(const CGHeroInstance * hero, const int3 & tile);
	/// Returns true if the server allows swapping garrison and visiting heroes of the town
	bool canSwapGarrisonHero(const CGTownInstance * town) const;
	/// Hero that would have to leave a town garrison while the wandering heroes limit is reached, if any
	const CGHeroInstance * findHeroUnableToLeaveGarrison(const Goals::TTask & task) const;
	TResources getFreeResources() const;
	int32_t getFreeGold() const { return getFreeResources()[EGameResID::GOLD]; }
	void lockResources(const TResources & res);
	const TResources & getLockedResources() const { return lockedResources; }
	/// Whether spending cost now leaves each of the savings, and all of them together, affordable on the same day as before
	bool keepsSavingsOnSchedule(const TResources & cost) const;
	ScanDepth getScanDepth() const { return scanDepth; }
	bool isOpenMap() const { return openMap; }
	bool isObjectGraphAllowed() const { return useObjectGraph; }
	void invalidatePathfinderData();
	void noteHeroMoved() { heroMovedSincePaths = true; }
	std::shared_ptr<const CPathsInfo> getPathsInfo(const CGHeroInstance * h) const;
	void invalidatePaths();
	HeroMap<HeroRole> getHeroesForPathfinding() const;

private:
	void resetState();
	void updateState();
	void reserveRequiredTownDefenders();
	void updateDefendersNeedingRoom();
	void decompose(Goals::TGoalVec & results, const Goals::TSubgoal& behavior, int decompositionMaxDepth) const;
	Goals::TTask choseBestTask(Goals::TGoalVec & tasks) const;
	using EvaluationContextMap = std::map<const Goals::AbstractGoal *, EvaluationContext>;
	EvaluationContextMap buildEvaluationContexts(const Goals::TGoalVec & tasks) const;
	Goals::TTaskVec buildPlanAndFilter(
		Goals::TGoalVec & tasks,
		const EvaluationContextMap & evaluationContexts,
		int priorityTier) const;
	bool executeTask(const Goals::TTask & task);
	bool areAffectedObjectsPresent(const Goals::TTask & task) const;
	HeroRole getTaskRole(const Goals::TTask & task) const;
	std::vector<const CGHeroInstance *> getTaskHeroes(const Goals::TTask & task) const;
	void lockTaskHeroes(const Goals::TTask & task, HeroLockedReason lockReason);
	void resetTaskExecutionContext();
	bool rememberActivePathFailure();
	bool isPathKnownToFail(const AIPathNodeInfo & node) const;
	bool hasUnlockedHeroWithMovement() const;
	void tracePlayerStatus(bool beginning) const;
};

}
