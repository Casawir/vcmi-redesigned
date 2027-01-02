/*
 * DefenceBehaviorTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Analyzers/DangerHitMapAnalyzer.h"
#include "AI/Nullkiller2/Behaviors/BuyArmyBehavior.h"
#include "AI/Nullkiller2/Behaviors/DefenceBehavior.h"
#include "AI/Nullkiller2/Behaviors/DefenceBehaviorUtils.h"
#include "AI/Nullkiller2/Engine/Strategy/DefenceAllocator.h"
#include "AI/Nullkiller2/Goals/ExchangeSwapTownHeroes.h"
#include "AI/Nullkiller2/Goals/ExecuteHeroChain.h"
#include "AI/Nullkiller2/Pathfinding/AINodeStorage.h"
#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "mock/TownFake.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/CCreatureHandler.h"
#include "lib/CPlayerState.h"
#include "lib/GameLibrary.h"
#include "lib/battle/CombatValue.h"
#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/networkPacks/PacksForClient.h"

namespace
{
NK2AI::AIPath sameTurnPath(const CGHeroInstance & hero, float movementCost)
{
	NK2AI::AIPath path;
	path.targetHero = &hero;
	path.heroArmy = &hero;
	path.exchangeCount = 1;
	path.targetObjectDanger = 0;
	path.armyLoss = 0;
	path.targetObjectArmyLoss = 0;
	path.chainMask = 1;

	NK2AI::AIPathNodeInfo node;
	node.cost = movementCost;
	node.turns = 0;
	node.coord = int3(1, 1, 0);
	node.layer = EPathfindingLayer::LAND;
	node.danger = 0;
	node.targetHero = &hero;
	node.parentIndex = -1;
	node.chainMask = 1;
	node.actionIsBlocked = false;

	path.nodes.push_back(node);

	return path;
}

test::TownFake townTarget()
{
	test::TownFake town;
	town.get()->ID = Obj::TOWN;
	return town;
}
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, wallsAddToTheArmyOfWhoeverDefendsTheTown)
{
	test::TownFake town;
	ASSERT_TRUE(town.get()->setCreature(SlotID(0), CreatureID::ARCHER, 100));
	const auto army = town.get()->estimateCombatValue();

	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 200));

	auto townDefence = NK2AI::Goals::estimateTownDefence(*town.get(), nullptr);
	EXPECT_EQ(townDefence, army);

	for(const auto building : {BuildingID::FORT, BuildingID::CITADEL, BuildingID::CASTLE})
	{
		town.withBuilding(building);
		const auto stronger = NK2AI::Goals::estimateTownDefence(*town.get(), nullptr);
		EXPECT_GT(stronger, townDefence) << "the town army has the walls with no hero in the town";
		townDefence = stronger;
	}

	EXPECT_GT(NK2AI::Goals::estimateTownDefence(*town.get(), &defender), defender.estimateHeroCombatValue());
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, sameTurnReturnPathAllowsSimpleRoundTrip)
{
	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 1));

	const auto path = sameTurnPath(defender, 0.45f);

	EXPECT_TRUE(NK2AI::Goals::isSafeSameTurnReturnPath(defender, path, 1.0f, 1.0f))
		<< "a garrison defender may raid only when the same turn has enough movement to return";
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, defenderReleaseAllowsEnemyTownCaptureAfterArmyIsMostlyBought)
{
	auto targetTown = townTarget();

	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 100));

	const auto remainingReinforcement = defender.estimateHeroCombatValue() / 20;
	EXPECT_TRUE(NK2AI::Goals::isDefenderReleaseAllowedForTownCapture(
		defender,
		*targetTown.get(),
		true,
		true,
		remainingReinforcement,
		3,
		7))
		<< "a defender can leave for an enemy town once the home town has no meaningful current-week army left to buy";
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, defenderReleaseAllowsEnemyTownCaptureWhenHomeStillNeedsFollowup)
{
	auto targetTown = townTarget();

	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 100));

	const auto remainingReinforcement = std::max<uint64_t>(1000, defender.estimateHeroCombatValue() / 20) + 1;
	EXPECT_TRUE(NK2AI::Goals::isDefenderReleaseAllowedForTownCapture(
		defender,
		*targetTown.get(),
		true,
		false,
		remainingReinforcement,
		3,
		7))
		<< "do not keep a defender idle when it cannot make the home town stable and can capture an enemy town instead";
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, defenderReleaseRejectsNonEnemyTownCapture)
{
	auto targetTown = townTarget();

	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 100));

	EXPECT_FALSE(NK2AI::Goals::isDefenderReleaseAllowedForTownCapture(
		defender,
		*targetTown.get(),
		false,
		false,
		0,
		3,
		7))
		<< "releasing a defender is reserved for enemy town captures, not neutral or allied visits";
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, defenderReleaseRejectsMeaningfulUnboughtArmy)
{
	auto targetTown = townTarget();

	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 100));

	const auto remainingReinforcement = std::max<uint64_t>(1000, defender.estimateHeroCombatValue() / 20) + 1;
	EXPECT_FALSE(NK2AI::Goals::isDefenderReleaseAllowedForTownCapture(
		defender,
		*targetTown.get(),
		true,
		true,
		remainingReinforcement,
		3,
		7))
		<< "buying the current-week army should happen before a defender takes a risky town-capture trip";
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, defenderReleaseRejectsEndOfWeekGrowthRisk)
{
	auto targetTown = townTarget();

	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 100));

	EXPECT_FALSE(NK2AI::Goals::isDefenderReleaseAllowedForTownCapture(
		defender,
		*targetTown.get(),
		true,
		true,
		1,
		7,
		7))
		<< "do not risk losing fresh week growth unless the town is fully bought out";
}

TEST(Nullkiller2_Behaviors_DefenceBehavior, sameTurnReturnPathRejectsPathWithoutReturnMovement)
{
	CGHeroInstance defender(nullptr);
	ASSERT_TRUE(defender.setCreature(SlotID(0), CreatureID::ARCHER, 1));

	const auto path = sameTurnPath(defender, 0.6f);

	EXPECT_FALSE(NK2AI::Goals::isSafeSameTurnReturnPath(defender, path, 1.0f, 1.0f))
		<< "a one-way reachable attack is not enough when the defender must be back after turn end";
}

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ALLY(1);
const PlayerColor ENEMY(2);

class Nullkiller2_Behaviors_DefenceBehaviorMap : public NullkillerTest
{
protected:
	void startGame()
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			.playerActive(ALLY)
			.playerActive(ENEMY)
			.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
			.hero({11, 8, 0}, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID::ARCHER, 20}})
			.hero({20, 20, 0}, HeroTypeID(1), ALLY)
			.heroGarrison({{CreatureID::ARCHER, 1}})
			.hero({14, 5, 0}, HeroTypeID(2), ENEMY)
			.heroGarrison({{CreatureID::ARCHER, 20}});

		startWithMap(std::move(builder));
	}

	void makeAllies(PlayerColor first, PlayerColor second)
	{
		auto & firstTeam = gameState()->teams.at(gameState()->players.at(first).team);
		auto & secondTeam = gameState()->teams.at(gameState()->players.at(second).team);
		secondTeam.players.erase(second);
		firstTeam.players.insert(second);
		gameState()->players.at(second).team = firstTeam.id;
	}

	struct DefenderDay
	{
		NK2AI::HeroLockedReason lockInFirstPass;
		NK2AI::HeroLockedReason lock;
		bool sentToDefend;
		bool takenOutOfGarrison;
	};

	/// The bot's hero in its town on each of the first `days` days, with an enemy of about its strength at `enemyPos`.
	/// From the fourth day on the enemy stands at `enemyPosLater`, when given. With `enemyPosInSecondPass`
	/// every day has a second planning pass with the enemy there
	std::vector<DefenderDay> watchDefender(const int3 & enemyPos, int days, bool inGarrison, std::optional<int3> enemyPosLater = {}, std::optional<int3> enemyPosInSecondPass = {})
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(72, false)
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
			.hero({11, 8, 0}, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID::ARCHER, 200}})
			.hero(enemyPos, HeroTypeID(2), ENEMY)
			.heroGarrison({{CreatureID::ARCHER, 180}});
		startWithMap(std::move(builder));
		revealMap(PLAYER);

		auto * town = findFirst<CGTownInstance>();
		auto * hero = findHeroByOwner(PLAYER);
		putHeroInTown(*hero, *town);
		if(inGarrison)
		{
			town->setVisitingHero(nullptr);
			town->setGarrisonedHero(hero);
		}

		auto gateway = makeGateway(PLAYER);
		auto & ai = *gateway->nullkiller;
		std::vector<DefenderDay> result;

		for(int day = 0; day < days; ++day)
		{
			const auto moveEnemy = [&](const int3 & pos)
			{
				ChangeObjPos move;
				move.objid = findHeroByOwner(ENEMY)->id;
				move.nPos = pos;
				move.initiator = ENEMY;
				gameState()->apply(move);
				ai.dangerHitMap->resetHitmap();
			};

			if(day == 3 && enemyPosLater)
				moveEnemy(*enemyPosLater);

			NK2AI::NullkillerTestAccess::prepareState(ai);
			NK2AI::NullkillerTestAccess::reserveTownDefenders(ai);
			const auto lockInFirstPass = ai.getHeroLockedReason(hero);

			if(enemyPosInSecondPass)
			{
				moveEnemy(*enemyPosInSecondPass);
				NK2AI::NullkillerTestAccess::updateState(ai);
				NK2AI::NullkillerTestAccess::reserveTownDefenders(ai);
				moveEnemy(enemyPos);
			}

			DefenderDay watched{lockInFirstPass, ai.getHeroLockedReason(hero), false, false};
			for(const auto & task : NK2AI::Goals::DefenceBehavior().decompose(&ai))
			{
				const auto text = task->toString();
				watched.sentToDefend |= text.find("Defend town") != std::string::npos;
				watched.takenOutOfGarrison |= text.starts_with("Exchange and swap heroes");
			}
			result.push_back(watched);
			++gameState()->day;
		}

		return result;
	}

	void putHeroInTown(CGHeroInstance & hero, CGTownInstance & town)
	{
		ChangeObjPos moveHero;
		moveHero.objid = hero.id;
		moveHero.nPos = town.visitablePos();
		moveHero.initiator = hero.getOwner();
		gameState()->apply(moveHero);
		town.setVisitingHero(&hero);
	}
};
}

TEST_F(Nullkiller2_Behaviors_DefenceBehaviorMap, alliedVisitingHeroIsNotUsedForTownDefence)
{
	startGame();
	makeAllies(PLAYER, ALLY);
	revealMap(PLAYER);

	auto * town = findFirst<CGTownInstance>();
	auto * allyHero = findHeroByOwner(ALLY);
	ASSERT_NE(town, nullptr);
	ASSERT_NE(allyHero, nullptr);
	putHeroInTown(*allyHero, *town);
	ASSERT_EQ(town->getVisitingHero(), allyHero);

	auto gateway = makeGateway(PLAYER);
	NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller);

	const auto tasks = NK2AI::Goals::DefenceBehavior().decompose(gateway->nullkiller.get());

	for(const auto & task : tasks)
	{
		const bool usesAllyHero = task->isElementar()
			? task->asTask()->isObjectAffected(allyHero->id)
			: task->hero == allyHero;
		EXPECT_FALSE(usesAllyHero) << task->toString();
	}
}

TEST_F(Nullkiller2_Behaviors_DefenceBehaviorMap, visitingHeroIsNotSentToTownTileHeStandsOn)
{
	startGame();
	revealMap(PLAYER);

	auto * town = findFirst<CGTownInstance>();
	auto * hero = findHeroByOwner(PLAYER);
	ASSERT_NE(town, nullptr);
	ASSERT_NE(hero, nullptr);
	putHeroInTown(*hero, *town);
	ASSERT_EQ(town->getVisitingHero(), hero);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID(4), 20));

	auto gateway = makeGateway(PLAYER);
	NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller);

	const auto tasks = NK2AI::Goals::DefenceBehavior().decompose(gateway->nullkiller.get());
	const auto chainOfVisitingHero = "ExecuteHeroChain town" + town->visitablePos().toString() + " by " + hero->getNameTextID();

	for(const auto & task : tasks)
		EXPECT_EQ(task->toString().find(chainOfVisitingHero), std::string::npos) << task->toString();
}

TEST_F(Nullkiller2_Behaviors_DefenceBehaviorMap, aThreatWaitingATurnAwayStopsHoldingTheVisitingDefender)
{
	const auto days = watchDefender({34, 5, 0}, 5, false);

	for(int day = 0; day < 5; ++day)
	{
		EXPECT_EQ(days[day].lock == NK2AI::HeroLockedReason::DEFENCE, day < 3) << "day " << day;
		EXPECT_EQ(days[day].sentToDefend, day < 3) << "day " << day;
	}
}

TEST_F(Nullkiller2_Behaviors_DefenceBehaviorMap, aThreatWaitingATurnAwayLetsTheDefenderOutOfTheGarrison)
{
	const auto days = watchDefender({34, 5, 0}, 5, true);

	for(int day = 0; day < 5; ++day)
	{
		EXPECT_EQ(days[day].lock == NK2AI::HeroLockedReason::DEFENCE, day < 3) << "day " << day;
		EXPECT_EQ(days[day].takenOutOfGarrison, day >= 3) << "day " << day;
		EXPECT_FALSE(day >= 3 && days[day].sentToDefend) << "day " << day;
	}
}

TEST_F(Nullkiller2_Behaviors_DefenceBehaviorMap, aThreatWhichCanAttackThisTurnKeepsHoldingTheDefender)
{
	const auto days = watchDefender({14, 5, 0}, 5, false);

	for(int day = 0; day < 5; ++day)
		EXPECT_EQ(days[day].lock, NK2AI::HeroLockedReason::DEFENCE) << "day " << day;
}

TEST_F(Nullkiller2_Behaviors_DefenceBehaviorMap, daysUnderAttackThreatDoNotCountAsWaiting)
{
	// three days within attack reach, then the enemy steps back to a turn away
	const auto days = watchDefender({14, 5, 0}, 7, false, int3(34, 5, 0));

	for(int day = 0; day < 7; ++day)
		EXPECT_EQ(days[day].lock == NK2AI::HeroLockedReason::DEFENCE, day < 6) << "day " << day;
}

TEST_F(Nullkiller2_Behaviors_DefenceBehaviorMap, anAttackThreatSeenLaterInTheDayEndsTheWaiting)
{
	const auto days = watchDefender({34, 5, 0}, 5, false, {}, int3(14, 5, 0));

	// every morning the enemy is a turn away again, so only the first pass can let the hero go
	for(int day = 0; day < 5; ++day)
		EXPECT_EQ(days[day].lockInFirstPass, NK2AI::HeroLockedReason::DEFENCE) << "day " << day;
}

namespace
{
const int3 PLAIN_TOWN(10, 10, 0);
const int3 CASTLE_TOWN(22, 10, 0);
const int3 ENEMY_HERO(16, 18, 0);

struct Stationed
{
	int3 pos;
	int archers;
};

class Nullkiller2_Behaviors_DefenceAssignment : public NullkillerTest
{
protected:
	void startDefence(const std::vector<int3> & towns, const std::vector<Stationed> & heroes, int enemyArchers, const int3 & enemyPos = ENEMY_HERO)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			.playerActive(ENEMY);

		for(const auto & pos : towns)
			builder.town(pos, FactionID::CASTLE, PLAYER);

		for(size_t i = 0; i < heroes.size(); ++i)
			builder.hero(heroes[i].pos, HeroTypeID(static_cast<int>(i)), PLAYER).heroGarrison({{CreatureID::ARCHER, static_cast<uint16_t>(heroes[i].archers)}});

		builder.hero(enemyPos, HeroTypeID(8), ENEMY).heroGarrison({{CreatureID::ARCHER, static_cast<uint16_t>(enemyArchers)}});

		startWithMap(std::move(builder));
		revealMap(PLAYER);
	}

	CGTownInstance * townAt(const int3 & pos)
	{
		return expectAt<CGTownInstance>(pos);
	}

	/// Moves the hero who starts at `from` into the town, as its visitor or into its garrison
	CGHeroInstance * station(const int3 & from, CGTownInstance & town, bool inGarrison = false)
	{
		auto * hero = findHeroAt(from);
		ChangeObjPos move;
		move.objid = hero->id;
		move.nPos = town.visitablePos();
		move.initiator = PLAYER;
		gameState()->apply(move);

		if(inGarrison)
		{
			// sent first, the pack removes a visitor who is in the town already
			SetHeroesInTown heroes;
			heroes.tid = town.id;
			heroes.visiting = ObjectInstanceID::NONE;
			heroes.garrison = hero->id;
			gameState()->apply(heroes);
		}
		else
		{
			HeroVisitCastle visit;
			visit.startVisit = true;
			visit.tid = town.id;
			visit.hid = hero->id;
			gameState()->apply(visit);
		}

		return hero;
	}

	/// The state of a turn before its first purchase, no defender is locked yet
	void startTurn()
	{
		client = std::make_unique<GameHandlerTestClient>(gameState(), PLAYER);
		gateway = makeGateway(PLAYER, client.get());
		NK2AI::NullkillerTestAccess::prepareState(*gateway->nullkiller);
	}

	/// The lock step and the defence tasks of a first pass
	std::vector<std::string> planDefence(const CGHeroInstance * lockedBefore = nullptr, NK2AI::HeroLockedReason reason = NK2AI::HeroLockedReason::DEFENCE)
	{
		startTurn();
		auto & ai = *gateway->nullkiller;
		if(lockedBefore)
			ai.lockHero(lockedBefore, reason);
		NK2AI::NullkillerTestAccess::reserveTownDefenders(ai);

		planned = NK2AI::Goals::DefenceBehavior().decompose(&ai);

		std::vector<std::string> result;
		for(const auto & task : planned)
			result.push_back(task->toString());

		return result;
	}

	bool isMain(const CGHeroInstance * hero) const
	{
		return gateway->nullkiller->heroManager->getHeroRoleOrDefaultInefficient(hero) == NK2AI::HeroRole::MAIN;
	}

	/// Runs the first planned task which puts the hero into a garrison
	void putIntoGarrison(const CGHeroInstance * hero)
	{
		for(const auto & task : planned)
		{
			const auto steps = task->decompose(nullptr);
			const bool putsHimThere = std::ranges::any_of(steps, [hero](const auto & step)
			{
				const auto * swap = dynamic_cast<const NK2AI::Goals::ExchangeSwapTownHeroes *>(step.get());
				return swap && swap->getGarrisonHero() == hero;
			});

			if(putsHimThere)
			{
				// not executeTask: the test client does not report sent requests, so it would call the task a failure
				NK2AI::Goals::taskptr(*task)->accept(gateway.get());
				return;
			}
		}

		ADD_FAILURE() << "no task puts " << hero->getNameTextID() << " into a garrison";
	}

	/// Selects from the planned tasks as a pass does and runs the best one
	void runBestTask()
	{
		NK2AI::Goals::TTaskVec selected;
		{
			std::shared_lock gameStateLock(CGameState::mutex);
			selected = NK2AI::NullkillerTestAccess::planTurnTasks(*gateway->nullkiller, planned);
		}
		ASSERT_FALSE(selected.empty());
		// not executeTask: the test client does not report sent requests, so it would call the task a failure
		selected.front()->accept(gateway.get());
	}

	/// Two heroes of 700 and 600 archers, neither of which holds a citadel against 1200 alone
	std::pair<CGTownInstance *, std::array<CGHeroInstance *, 2>> startTwoMediumHeroes()
	{
		startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 700}, {{14, 14, 0}, 600}}, 1200);
		auto * town = townAt(PLAIN_TOWN);
		town->addBuilding(BuildingID::CITADEL);
		return {town, {findHeroAt({10, 13, 0}), findHeroAt({14, 14, 0})}};
	}

	/// The hero holds the town from its garrison with the army of both, the other one is left with a single archer
	void expectArmiesPooled(const CGTownInstance & town, const std::array<CGHeroInstance *, 2> & heroes)
	{
		const auto * defender = town.getGarrisonHero();
		ASSERT_TRUE(defender == heroes[0] || defender == heroes[1]);
		const auto * helper = defender == heroes[0] ? heroes[1] : heroes[0];

		EXPECT_EQ(defender->getStackCount(SlotID(0)), 1299);
		EXPECT_EQ(helper->getStackCount(SlotID(0)), 1);

		gateway.reset();
		planDefence();
		EXPECT_TRUE(locked(defender));
		EXPECT_TRUE(plannedGoals<NK2AI::Goals::ExecuteHeroChain>().empty()) << "the army is handed over once";
	}

	/// Fills all seven slots with creatures of one faction, each stack of about the given AI value
	static void fillSlots(CArmedInstance & army, int firstCreature, uint64_t valueEach)
	{
		army.clearSlots();
		for(int i = 0; i < GameConstants::ARMY_SIZE; ++i)
		{
			const CreatureID creature(firstCreature + 2 * i); // every other one is not upgraded
			army.setCreature(SlotID(i), creature, std::max<int>(1, valueEach / LIBRARY->creh->getCombatValue().getAIValue(creature.toCreature())));
		}
	}

	/// Priority of the planned attack from the garrison and back
	float sortiePriority(const CGHeroInstance * hero) const
	{
		for(const auto & task : planned)
		{
			const auto text = task->toString();
			if(text.find("Exchange and swap heroes") != std::string::npos && text.find("ExecuteHeroChain hero") != std::string::npos
				&& text.find(" by " + hero->getNameTextID()) != std::string::npos)
				return dynamic_cast<const NK2AI::Goals::ITask &>(*task).priority;
		}

		ADD_FAILURE() << "no sortie of " << hero->getNameTextID();
		return 0;
	}

	bool locked(const CGHeroInstance * hero) const
	{
		return gateway->nullkiller->getHeroLockedReason(hero) == NK2AI::HeroLockedReason::DEFENCE;
	}

	/// Whether some task moves the hero into a town; an attack on the enemy hero is not one
	static bool isSentToTown(const std::vector<std::string> & tasks, const CGHeroInstance * hero)
	{
		return std::ranges::any_of(tasks, [hero](const std::string & task)
		{
			return task.find("ExecuteHeroChain town") != std::string::npos && task.find(" by " + hero->getNameTextID()) != std::string::npos;
		});
	}

	/// The goals of one kind which the planned tasks are made of
	template<typename Goal>
	std::vector<std::shared_ptr<Goal>> plannedGoals() const
	{
		std::vector<std::shared_ptr<Goal>> result;
		for(const auto & task : planned)
		{
			for(const auto & step : task->decompose(nullptr))
			{
				if(auto goal = std::dynamic_pointer_cast<Goal>(step))
					result.push_back(goal);
			}
		}

		return result;
	}

	std::vector<std::string> buyTasks() const
	{
		std::shared_lock gameStateLock(CGameState::mutex);
		std::vector<std::string> result;
		for(const auto & task : NK2AI::Goals::BuyArmyBehavior().decompose(gateway->nullkiller.get()))
			result.push_back(task->toString());

		return result;
	}

	/// Puts archers for hire into the town and the gold for all of them into the treasury
	void offerArchers(const CGTownInstance & town, uint32_t count)
	{
		SetAvailableCreatures available;
		available.tid = town.id;
		available.creatures = town.creatures;
		for(auto & level : available.creatures)
			level.first = 0;
		available.creatures.at(1) = {count, {CreatureID(CreatureID::ARCHER)}};
		gameState()->apply(available);
		grantResources(PLAYER, GameResID(GameResID::GOLD), 1000000);
	}

	/// Adds creatures to what the town has for hire
	void offer(const CGTownInstance & town, int level, CreatureID creature, uint32_t count)
	{
		SetAvailableCreatures available;
		available.tid = town.id;
		available.creatures = town.creatures;
		available.creatures.at(level) = {count, {creature}};
		gameState()->apply(available);
	}

	void offerHalberdiers(const CGTownInstance & town, uint32_t count)
	{
		offer(town, 0, CreatureID(1), count);
	}

	/// Runs the purchase which the defence plan asks for, as the first pass of a turn does
	void buyTheDefence()
	{
		NK2AI::Goals::TGoalVec purchases;
		{
			std::shared_lock gameStateLock(CGameState::mutex);
			purchases = NK2AI::Goals::BuyArmyBehavior().decompose(gateway->nullkiller.get());
		}
		ASSERT_FALSE(purchases.empty());
		// not executeTask: the test client does not report sent requests, so it would call the task a failure
		NK2AI::Goals::taskptr(*purchases.front())->accept(gateway.get());
	}

	/// The archers for sale are bought for `hero` and no halberdier joins the town army, not even by a later purchase
	void expectOnlyArchersBought(const CGTownInstance & town, const CGHeroInstance * hero)
	{
		startTurn();
		{
			std::shared_lock gameStateLock(CGameState::mutex);
			const auto plan = NK2AI::assignTownDefenders(*gateway->nullkiller);
			ASSERT_EQ(plan.towns.size(), 1);
			ASSERT_NE(plan.towns.front().bought, nullptr);
			EXPECT_TRUE(std::ranges::none_of(plan.towns.front().bought->Slots(), [](const auto & slot) { return slot.second->getCreatureID() == CreatureID(1); }));
		}

		buyTheDefence();

		// a visiting hero takes the new creatures at once, so count what is left for sale
		EXPECT_LT(town.creatures.at(1).first, 300) << "archers are bought";
		EXPECT_EQ(town.creatures.at(0).first, 10) << "the halberdiers stay for sale";
		EXPECT_TRUE(hero->canBeMergedWith(town));
		std::shared_lock gameStateLock(CGameState::mutex);
		EXPECT_EQ(gateway->nullkiller->armyManager->howManyReinforcementsCanBuy(&town, &town), 0) << "no other purchase takes the place";
	}

	std::unique_ptr<GameHandlerTestClient> client;
	std::unique_ptr<NK2AI::AIGateway> gateway;
	NK2AI::Goals::TGoalVec planned;
};
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, oneEnemyHeroLocksOneDefenderForTheMoreValuableTown)
{
	startDefence({PLAIN_TOWN, CASTLE_TOWN}, {{{10, 13, 0}, 300}, {{22, 13, 0}, 200}}, 100);
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CITADEL);
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CASTLE);
	const auto * atPlain = station({10, 13, 0}, *townAt(PLAIN_TOWN));
	const auto * atCastle = station({22, 13, 0}, *townAt(CASTLE_TOWN));

	const auto tasks = planDefence();

	EXPECT_TRUE(locked(atCastle));
	EXPECT_FALSE(locked(atPlain)) << "the enemy hero can take one town only, and it counts against the castle";
	EXPECT_FALSE(isSentToTown(tasks, atPlain));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aLockedDefenderKeepsHisTownBeforeAMoreValuableOne)
{
	startDefence({PLAIN_TOWN, CASTLE_TOWN}, {{{10, 13, 0}, 300}, {{22, 13, 0}, 200}}, 100);
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CITADEL);
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CASTLE);
	const auto * atPlain = station({10, 13, 0}, *townAt(PLAIN_TOWN));
	const auto * atCastle = station({22, 13, 0}, *townAt(CASTLE_TOWN));

	planDefence(atPlain);

	EXPECT_FALSE(locked(atCastle)) << "the enemy hero already counts against the town of the locked hero";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, onlyTheAssignedDefenderSortiesAsAnEmergency)
{
	startDefence({PLAIN_TOWN, CASTLE_TOWN}, {{{10, 13, 0}, 1000}, {{22, 13, 0}, 1000}}, 300, {14, 12, 0});
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CITADEL);
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CASTLE);
	const auto * atPlain = station({10, 13, 0}, *townAt(PLAIN_TOWN), true);
	const auto * atCastle = station({22, 13, 0}, *townAt(CASTLE_TOWN), true);

	planDefence();

	EXPECT_LT(sortiePriority(atPlain), sortiePriority(atCastle));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aHeroBehindAVisitorDoesNotCountOnTheTownArmy)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 10}, {{13, 10, 0}, 500}}, 1000);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID::ARCHER, 500));
	station({10, 13, 0}, *town);
	const auto * outside = findHeroAt({13, 10, 0});

	planDefence();

	// he comes only to hand his army to the visiting hero
	EXPECT_FALSE(std::ranges::any_of(plannedGoals<NK2AI::Goals::ExchangeSwapTownHeroes>(), [outside](const auto & swap)
	{
		return swap->getGarrisonHero() == outside;
	})) << "the visiting hero takes the town army before he arrives";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theTownArmyCountsOnceForAHeroWhoArrives)
{
	// 200 archers of the hero and 300 of the town do not hold against 1000, another 300 would
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 200}}, 1000);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID::ARCHER, 300));
	const auto * hero = findHeroAt({10, 13, 0});

	const auto tasks = planDefence();

	EXPECT_FALSE(isSentToTown(tasks, hero));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aTownWhichCanNotBeHeldKeepsNoHero)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 10}}, 1000);
	const auto * hero = station({10, 13, 0}, *townAt(PLAIN_TOWN));

	const auto tasks = planDefence();

	EXPECT_FALSE(locked(hero));
	EXPECT_FALSE(isSentToTown(tasks, hero));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aTownWhichCanNotBeHeldLetsTheHeroOutOfTheGarrison)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 10}}, 1000);
	station({10, 13, 0}, *townAt(PLAIN_TOWN), true);

	const auto tasks = planDefence();

	EXPECT_TRUE(std::ranges::any_of(tasks, [](const std::string & task) { return task.starts_with("Exchange and swap heroes"); }));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aTownArmyBehindWallsNeedsNoHero)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 100}}, 1100);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID::ARCHER, 1000));
	const auto * hero = station({10, 13, 0}, *town);

	planDefence();

	EXPECT_FALSE(locked(hero)) << "1000 archers in a citadel hold against 1100";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aWeakerHeroIsSentToHoldACitadel)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}}, 1150);
	townAt(PLAIN_TOWN)->addBuilding(BuildingID::CITADEL);
	const auto * hero = findHeroAt({10, 13, 0});

	const auto tasks = planDefence();

	EXPECT_TRUE(std::ranges::any_of(tasks, [hero](const std::string & task)
	{
		// the swap after the move locks the hero in the town
		return task.find(" by " + hero->getNameTextID()) != std::string::npos && task.find("Exchange and swap heroes") != std::string::npos;
	}));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theWeakestHeroWhoHoldsTheTownDefendsIt)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 3000}, {{13, 10, 0}, 1000}}, 900);
	townAt(PLAIN_TOWN)->addBuilding(BuildingID::CITADEL);
	const auto * strong = station({10, 13, 0}, *townAt(PLAIN_TOWN));
	const auto * weak = findHeroAt({13, 10, 0});

	const auto tasks = planDefence();

	EXPECT_FALSE(locked(strong));
	EXPECT_FALSE(isSentToTown(tasks, strong));
	EXPECT_TRUE(isSentToTown(tasks, weak));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theGarrisonIsBoughtBeforeAHeroIsKept)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 10}}, 1100);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	offerArchers(*town, 2000);
	const auto * hero = station({10, 13, 0}, *town);

	planDefence();

	EXPECT_FALSE(locked(hero));
	EXPECT_FALSE(buyTasks().empty());
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theGarrisonOfATownIsBoughtWithoutAnyHero)
{
	startDefence({PLAIN_TOWN}, {}, 1100);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	offerArchers(*town, 2000);

	planDefence();

	EXPECT_FALSE(buyTasks().empty());
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aVisitingHeroLeavesTheTownTheArmyWhichHoldsIt)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 100}}, 1000);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID::ARCHER, 3000));
	auto * hero = station({10, 13, 0}, *town);
	planDefence();
	ASSERT_FALSE(locked(hero));

	gateway->performObjectInteraction(town, NK2AI::HeroPtr(hero, gateway->cc.get()));

	const auto * enemy = findHeroByOwner(ENEMY);
	EXPECT_GE(NK2AI::Goals::estimateTownDefence(*town, nullptr), enemy->estimateHeroCombatValue());
	EXPECT_LT(town->getStackCount(SlotID(0)), 3000) << "the hero takes what the town does not need";
	EXPECT_GT(hero->getStackCount(SlotID(0)), 100);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, noHeroIsHiredAgainstAnEnemyCountedAtAnotherTown)
{
	startDefence({CASTLE_TOWN, PLAIN_TOWN}, {{{22, 13, 0}, 200}}, 100);
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CITADEL);
	townAt(CASTLE_TOWN)->addBuilding(BuildingID::CASTLE);
	townAt(PLAIN_TOWN)->addBuilding(BuildingID::TAVERN);
	station({22, 13, 0}, *townAt(CASTLE_TOWN));
	grantResources(PLAYER, GameResID(GameResID::GOLD), 10000);

	SetAvailableHero offer;
	offer.player = PLAYER;
	offer.slotID = TavernHeroSlot::NATIVE;
	offer.roleID = TavernSlotRole::SINGLE_UNIT;
	offer.hid = HeroTypeID(5);
	offer.army.setCreature(SlotID(0), CreatureID::ARCHER, 500);
	offer.replenishPoints = false;
	gameState()->apply(offer);

	const auto tasks = planDefence();

	EXPECT_FALSE(std::ranges::any_of(tasks, [](const std::string & task) { return task.find("Recruit ") != std::string::npos; }));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theArmyOfAGarrisonHeroCountsOnceWhenSomethingCanBeBought)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 500}}, 1000);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	offerArchers(*town, 10);
	const auto * hero = station({10, 13, 0}, *town, true);

	planDefence();

	EXPECT_FALSE(locked(hero)) << "10 archers more do not hold the town";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theArmyBoughtForAGarrisonHeroJoinsHis)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 500}}, 1000);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	offerArchers(*town, 600);
	const auto * hero = station({10, 13, 0}, *town, true);

	planDefence();

	EXPECT_TRUE(locked(hero));
	EXPECT_FALSE(buyTasks().empty());
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aVisitingHeroReplacesAWeakGarrisonHero)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 1}}, 1150);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	station({13, 10, 0}, *town, true);
	const auto * visitor = station({10, 13, 0}, *town);

	planDefence();

	EXPECT_TRUE(locked(visitor));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, anArrivingHeroReplacesAWeakGarrisonHero)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 1}}, 1150);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	station({13, 10, 0}, *town, true);
	const auto * arriving = findHeroAt({10, 13, 0});

	const auto tasks = planDefence();

	EXPECT_TRUE(isSentToTown(tasks, arriving));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aWeakerVisitorWhoHoldsTheTownFreesTheGarrisonHero)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 3000}}, 900);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	station({13, 10, 0}, *town, true);
	const auto * visitor = station({10, 13, 0}, *town);

	planDefence();

	EXPECT_TRUE(std::ranges::any_of(plannedGoals<NK2AI::Goals::ExchangeSwapTownHeroes>(), [visitor](const auto & swap)
	{
		return swap->getGarrisonHero() == visitor;
	}));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theDefenderIsSentOnlyOnAPathWhichBringsEnoughArmy)
{
	// neither hero holds alone, one who first collects the army of the other does
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 600}, {{11, 14, 0}, 600}}, 1200);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);

	planDefence();

	const auto moves = plannedGoals<NK2AI::Goals::ExecuteHeroChain>();
	EXPECT_FALSE(moves.empty());
	for(const auto & move : moves)
	{
		EXPECT_GE(move->getPath().getHeroStrength() * NK2AI::Goals::getTownWallAdvantage(*town), findHeroByOwner(ENEMY)->estimateHeroCombatValue())
			<< move->getPath().toString();
	}
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aHeroWhoLosesTooMuchArmyOnTheWayIsNotTheDefender)
{
	// the road of the first hero goes through guards, which leave him too little to hold the town
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.playerActive(PLAYER)
		.playerActive(ENEMY)
		.town(PLAIN_TOWN, FactionID::CASTLE, PLAYER)
		.hero({19, 12, 0}, HeroTypeID(0), PLAYER).heroGarrison({{CreatureID::ARCHER, 1300}})
		.hero({10, 16, 0}, HeroTypeID(1), PLAYER).heroGarrison({{CreatureID::ARCHER, 4000}})
		.hero({5, 16, 0}, HeroTypeID(8), ENEMY).heroGarrison({{CreatureID::ARCHER, 1000}})
		.monster({16, 12, 0}, CreatureID(CreatureID::ARCHER), 1000);
	for(int y = 0; y < 36; ++y)
	{
		if(y != 12)
			builder.terrain({16, y, 0}, TerrainId::WATER);
	}
	startWithMap(std::move(builder));
	revealMap(PLAYER);
	const auto * guarded = findHeroAt({19, 12, 0});
	const auto * free = findHeroAt({10, 16, 0});

	const auto tasks = planDefence();

	EXPECT_FALSE(isSentToTown(tasks, guarded));
	EXPECT_TRUE(isSentToTown(tasks, free));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aReplacedGarrisonHeroKeepsHisArmy)
{
	// the second town makes both heroes main ones: a scout takes nothing from a main hero anyway
	startDefence({PLAIN_TOWN, {30, 30, 0}}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 3000}}, 900);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	const auto * garrisoned = station({13, 10, 0}, *town, true);
	const auto * visitor = station({10, 13, 0}, *town);
	planDefence();
	ASSERT_TRUE(isMain(visitor));

	putIntoGarrison(visitor);

	ASSERT_EQ(town->getGarrisonHero(), visitor);
	EXPECT_EQ(garrisoned->getStackCount(SlotID(0)), 3000);
	EXPECT_EQ(visitor->getStackCount(SlotID(0)), 1000);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aGarrisonHeroReplacedByAnArrivingOneKeepsHisArmy)
{
	startDefence({PLAIN_TOWN, {30, 30, 0}}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 3000}}, 900);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	const auto * garrisoned = station({13, 10, 0}, *town, true);
	const auto * arriving = findHeroAt({10, 13, 0});
	planDefence();
	ASSERT_TRUE(isMain(arriving));

	putIntoGarrison(arriving);

	ASSERT_EQ(town->getGarrisonHero(), arriving);
	EXPECT_EQ(garrisoned->getStackCount(SlotID(0)), 3000);
	EXPECT_EQ(arriving->getStackCount(SlotID(0)), 1000);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aVisitorBehindALockedGarrisonHeroHasNoWalls)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 1}}, 1150);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	const auto * garrisoned = station({13, 10, 0}, *town, true);
	const auto * visitor = station({10, 13, 0}, *town);

	planDefence(garrisoned, NK2AI::HeroLockedReason::HERO_CHAIN);

	EXPECT_FALSE(locked(visitor)) << "no task takes the garrison hero out, so the visitor fights outside";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aHeroWhoCanNotReplaceALockedGarrisonHeroDefendsElsewhere)
{
	// the hero fights so much better than the garrison one that his army in other hands does not hold the castle
	startDefence({CASTLE_TOWN, PLAIN_TOWN}, {{{14, 12, 0}, 3000}, {{22, 13, 0}, 1}}, 5000);
	auto * castle = townAt(CASTLE_TOWN);
	castle->addBuilding(BuildingID::CITADEL);
	castle->addBuilding(BuildingID::CASTLE);
	const auto * garrisoned = station({22, 13, 0}, *castle, true);
	auto * hero = findHeroAt({14, 12, 0});
	hero->setPrimarySkill(PrimarySkill::ATTACK, 40, ChangeValueMode::ABSOLUTE);
	hero->setPrimarySkill(PrimarySkill::DEFENSE, 40, ChangeValueMode::ABSOLUTE);

	const auto tasks = planDefence(garrisoned, NK2AI::HeroLockedReason::HERO_CHAIN);

	EXPECT_TRUE(isSentToTown(tasks, hero)) << "the enemy counts against the town the hero can get into";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aHeroBringsHisArmyToTheGarrisonHero)
{
	const auto [town, heroes] = startTwoMediumHeroes();
	station({10, 13, 0}, *town, true);
	planDefence();

	runBestTask();

	EXPECT_EQ(town->getGarrisonHero(), heroes[0]);
	expectArmiesPooled(*town, heroes);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aHeroBringsHisArmyToTheVisitingHero)
{
	const auto [town, heroes] = startTwoMediumHeroes();
	station({10, 13, 0}, *town);
	planDefence();

	runBestTask();

	EXPECT_EQ(town->getGarrisonHero(), heroes[0]);
	expectArmiesPooled(*town, heroes);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theVisitorHandsHisArmyToTheGarrisonHero)
{
	const auto [town, heroes] = startTwoMediumHeroes();
	station({10, 13, 0}, *town, true);
	station({14, 14, 0}, *town);
	planDefence();

	runBestTask();

	expectArmiesPooled(*town, heroes);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theGarrisonHeroHandsHisArmyToTheVisitor)
{
	const auto [town, heroes] = startTwoMediumHeroes();
	station({14, 14, 0}, *town, true);
	station({10, 13, 0}, *town);
	planDefence();

	runBestTask();

	expectArmiesPooled(*town, heroes);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aLockedGarrisonHeroGetsTheArmyOfTheVisitor)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 1}}, 1150);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	const auto * garrisoned = station({13, 10, 0}, *town, true);
	const auto * visitor = station({10, 13, 0}, *town);
	planDefence(garrisoned, NK2AI::HeroLockedReason::HERO_CHAIN);

	runBestTask();

	EXPECT_EQ(town->getGarrisonHero(), garrisoned);
	EXPECT_EQ(garrisoned->getStackCount(SlotID(0)), 1000);
	EXPECT_EQ(visitor->getStackCount(SlotID(0)), 1);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aHeroWhoHoldsTheTownAloneIsNotJoinedByASecondOne)
{
	// the two together would be a cheaper force: the army of the visitor led by the weaker fighter
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{13, 10, 0}, 1}}, 1150);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	station({13, 10, 0}, *town, true);
	auto * visitor = station({10, 13, 0}, *town);
	visitor->setPrimarySkill(PrimarySkill::ATTACK, 10, ChangeValueMode::ABSOLUTE);

	planDefence();

	EXPECT_TRUE(locked(visitor));
	EXPECT_TRUE(plannedGoals<NK2AI::Goals::ExecuteHeroChain>().empty()) << "nobody hands over an army";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theTownArmyAndTheHelperShareTheSameSlots)
{
	// the armies of the town and of the helper are of different creatures: seven slots can not take both gains
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{14, 14, 0}, 1000}}, 1896);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	fillSlots(*visitor, 0, 10000);
	fillSlots(*town, 0, 8000);
	fillSlots(*findHeroAt({14, 14, 0}), 14, 18000);

	planDefence();

	EXPECT_FALSE(locked(visitor));
	EXPECT_TRUE(plannedGoals<NK2AI::Goals::ExecuteHeroChain>().empty()) << "nobody hands over an army";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, noArmyIsHandedOverWhereTheDefenderWouldDismissTheTownArmy)
{
	// the visitor has no slot for the creatures of the town, so he does not get into the garrison.
	// Neither hero holds alone, both together would even without the walls
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}, {{14, 14, 0}, 500}}, 950);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	fillSlots(*visitor, 0, 11000);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID(14), 60));

	planDefence();

	EXPECT_TRUE(plannedGoals<NK2AI::Goals::ExchangeSwapTownHeroes>().empty());
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aVisitorWithNoSlotForTheTownArmyStillFightsBehindTheWalls)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}}, 1150);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	fillSlots(*visitor, 0, 17000);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID(14), 10));

	planDefence();

	EXPECT_TRUE(locked(visitor));
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theTownArmyAndTheHelperAddUpWhenTheyShareASlot)
{
	// neither the town army nor the helper is enough alone, all three armies are one kind of creature
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 400}, {{14, 14, 0}, 400}}, 1300);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID::ARCHER, 400));

	planDefence();
	runBestTask();

	ASSERT_EQ(town->getGarrisonHero(), visitor);
	// the helper keeps one creature
	EXPECT_EQ(visitor->getStackCount(SlotID(0)), 1199);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theHelperIsNotCountedForCreaturesWhichTheDefenderLeavesForMorale)
{
	// archers, gogs in the town and walking dead with the helper: the defender takes only two of the three groups
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 400}, {{14, 14, 0}, 400}}, 920);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	const auto countWorth = [](CreatureID creature, uint64_t value)
	{
		return static_cast<int>(value / LIBRARY->creh->getCombatValue().getAIValue(creature.toCreature()));
	};
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID(44), countWorth(CreatureID(44), 20000)));
	auto * helper = findHeroAt({14, 14, 0});
	helper->clearSlots();
	ASSERT_TRUE(helper->setCreature(SlotID(0), CreatureID(58), countWorth(CreatureID(58), 8000)));

	planDefence();

	EXPECT_FALSE(locked(visitor));
	EXPECT_TRUE(plannedGoals<NK2AI::Goals::ExecuteHeroChain>().empty()) << "nobody hands over an army";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theDefenderIsNotCountedForHisOwnCreaturesWhichHeLeavesForMorale)
{
	// the walking dead of the visitor go to the helper once archers of the town join him
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 400}, {{14, 14, 0}, 400}}, 900);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	const auto countWorth = [](CreatureID creature, uint64_t value)
	{
		return static_cast<int>(value / LIBRARY->creh->getCombatValue().getAIValue(creature.toCreature()));
	};
	ASSERT_TRUE(visitor->setCreature(SlotID(1), CreatureID(58), countWorth(CreatureID(58), 3500)));
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID::ARCHER, countWorth(CreatureID::ARCHER, 400)));
	auto * helper = findHeroAt({14, 14, 0});
	helper->clearSlots();
	ASSERT_TRUE(helper->setCreature(SlotID(0), CreatureID(6), countWorth(CreatureID(6), 20000)));

	planDefence();

	EXPECT_FALSE(locked(visitor));
	EXPECT_TRUE(plannedGoals<NK2AI::Goals::ExecuteHeroChain>().empty()) << "nobody hands over an army";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theDefenderKeepsHisCreaturesWhichMatchTheArmyOfTheHelper)
{
	// the walking dead of the visitor cost morale next to the archers of the town, the ones of the helper outweigh that
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 400}, {{14, 14, 0}, 400}}, 880);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	const auto countWorth = [](CreatureID creature, uint64_t value)
	{
		return static_cast<int>(value / LIBRARY->creh->getCombatValue().getAIValue(creature.toCreature()));
	};
	ASSERT_TRUE(visitor->setCreature(SlotID(1), CreatureID(58), countWorth(CreatureID(58), 3500)));
	ASSERT_TRUE(town->setCreature(SlotID(0), CreatureID::ARCHER, countWorth(CreatureID::ARCHER, 400)));
	auto * helper = findHeroAt({14, 14, 0});
	helper->clearSlots();
	ASSERT_TRUE(helper->setCreature(SlotID(0), CreatureID(58), countWorth(CreatureID(58), 20000)));

	planDefence();

	EXPECT_TRUE(locked(visitor));
	EXPECT_FALSE(plannedGoals<NK2AI::Goals::ExecuteHeroChain>().empty()) << "the helper hands over his army";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, theHelpedDefenderGetsWhatHeHasASlotForOfAPurchase)
{
	// the visitor needs both the archers for sale and the helper, and has no slot for the halberdiers
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 400}, {{14, 14, 0}, 300}}, 1800);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	fillSlots(*visitor, 0, 14000);
	offerArchers(*town, 300);
	offerHalberdiers(*town, 10);

	planDefence();

	EXPECT_TRUE(locked(visitor));
	expectOnlyArchersBought(*town, visitor);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aHeroSentToATownGetsWhatHeHasASlotForOfAPurchase)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 400}}, 1450);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * hero = findHeroAt({10, 13, 0});
	fillSlots(*hero, 0, 14000);
	offerArchers(*town, 300);
	offerHalberdiers(*town, 10);

	const auto tasks = planDefence();

	EXPECT_TRUE(isSentToTown(tasks, hero));
	expectOnlyArchersBought(*town, hero);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aStrongerCreatureWithoutASlotTakesNoGoldFromTheOnesWhichFit)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 400}}, 1450);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	fillSlots(*findHeroAt({10, 13, 0}), 0, 14000);
	offerArchers(*town, 300);
	// royal griffins are not the griffins of the hero, and the gold is just enough for the archers
	offer(*town, 2, CreatureID(5), 10);
	const auto gold = CreatureID(CreatureID::ARCHER).toCreature()->getFullRecruitCost()[EGameResID::GOLD] * 300;
	grantResources(PLAYER, GameResID(GameResID::GOLD), gold - gameState()->getPlayerState(PLAYER)->resources[EGameResID::GOLD]);

	startTurn();
	buyTheDefence();

	EXPECT_EQ(town->getStackCount(town->getSlotFor(CreatureID(CreatureID::ARCHER))), 300);
	EXPECT_EQ(town->creatures.at(2).first, 10) << "the royal griffins stay for sale";
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, aVisitorWhoDefendsAloneDoesNotStopTheTownFromBuying)
{
	startDefence({PLAIN_TOWN}, {{{10, 13, 0}, 1000}}, 1150);
	auto * town = townAt(PLAIN_TOWN);
	town->addBuilding(BuildingID::CITADEL);
	auto * visitor = station({10, 13, 0}, *town);
	fillSlots(*visitor, 0, 17000);
	offerHalberdiers(*town, 10);

	planDefence();

	ASSERT_TRUE(locked(visitor));
	std::shared_lock gameStateLock(CGameState::mutex);
	EXPECT_GT(gateway->nullkiller->armyManager->howManyReinforcementsCanBuy(town, town), 0);
}

TEST_F(Nullkiller2_Behaviors_DefenceAssignment, noArmyIsHandedToADefenderReleasedFromAWaitingEnemy)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(72, false)
		.playerActive(PLAYER)
		.playerActive(ENEMY)
		.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
		.hero({11, 8, 0}, HeroTypeID(0), PLAYER).heroGarrison({{CreatureID::ARCHER, 200}})
		.hero({12, 9, 0}, HeroTypeID(1), PLAYER).heroGarrison({{CreatureID::ARCHER, 150}})
		.hero({34, 5, 0}, HeroTypeID(2), ENEMY).heroGarrison({{CreatureID::ARCHER, 170}});
	startWithMap(std::move(builder));
	revealMap(PLAYER);
	auto * town = findFirst<CGTownInstance>();
	const auto * defender = station({11, 8, 0}, *town);
	client = std::make_unique<GameHandlerTestClient>(gameState(), PLAYER);
	gateway = makeGateway(PLAYER, client.get());
	auto & ai = *gateway->nullkiller;

	// the enemy waits a turn away; on the last day it has grown so much that only two heroes together hold
	for(int day = 0; day < 5; ++day)
	{
		if(day == 4)
			findHeroByOwner(ENEMY)->setStackCount(SlotID(0), 260);

		ai.dangerHitMap->resetHitmap();
		NK2AI::NullkillerTestAccess::prepareState(ai);
		NK2AI::NullkillerTestAccess::reserveTownDefenders(ai);
		planned = NK2AI::Goals::DefenceBehavior().decompose(&ai);
		++gameState()->day;
	}

	--gameState()->day;
	ASSERT_TRUE(ai.isDefenderInStandoff(defender));
	EXPECT_TRUE(plannedGoals<NK2AI::Goals::ExecuteHeroChain>().empty()) << "a waiting enemy does not tie up two heroes";
}
