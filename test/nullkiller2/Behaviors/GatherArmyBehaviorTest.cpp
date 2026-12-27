/*
 * GatherArmyBehaviorTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIGateway.h"
#include "AI/Nullkiller2/Behaviors/GatherArmyBehavior.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Goals/ExecuteHeroChain.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/callback/CCallback.h"
#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/networkPacks/PacksForClient.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);

TinyH3M::TinyH3MBuilder makeGarrisonUpgradeMap()
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2GarrisonUpgrade")
		.playerActive(PLAYER)
		.playerActive(ENEMY)
		.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
		.hero({5, 5, 0}, HeroTypeID(HeroTypeID::decode("orrin")), PLAYER)
		.town({30, 30, 0}, FactionID::CASTLE, ENEMY);

	return builder;
}

TinyH3M::TinyH3MBuilder makeSharedUpgradeDestinationMap()
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2SharedUpgradeDestination")
		.playerActive(PLAYER)
		.playerActive(ENEMY)
		.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
		.hero({5, 5, 0}, HeroTypeID(HeroTypeID::decode("orrin")), PLAYER)
		.hero({13, 5, 0}, HeroTypeID(HeroTypeID::decode("valeska")), PLAYER)
		.town({30, 30, 0}, FactionID::CASTLE, ENEMY);

	return builder;
}

TinyH3M::TinyH3MBuilder makeTwoCarriersMap()
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2TwoCarriers")
		.playerActive(PLAYER)
		.playerActive(ENEMY)
		.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
		.hero({5, 5, 0}, HeroTypeID(HeroTypeID::decode("orrin")), PLAYER)
		.hero({13, 5, 0}, HeroTypeID(HeroTypeID::decode("valeska")), PLAYER)
		.hero({5, 11, 0}, HeroTypeID(HeroTypeID::decode("edric")), PLAYER)
		.town({30, 30, 0}, FactionID::CASTLE, ENEMY);

	return builder;
}

TinyH3M::TinyH3MBuilder makeTwoTownMap()
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2TwoTowns")
		.playerActive(PLAYER)
		.playerActive(ENEMY)
		.town({9, 5, 0}, FactionID::CASTLE, PLAYER)
		.town({9, 20, 0}, FactionID::CASTLE, PLAYER)
		.hero({5, 5, 0}, HeroTypeID(HeroTypeID::decode("orrin")), PLAYER)
		.town({30, 30, 0}, FactionID::CASTLE, ENEMY);

	return builder;
}

/// a task that only claims the given heroes
class ClaimingGoal : public NK2AI::Goals::ElementarGoal<ClaimingGoal>
{
public:
	std::vector<ObjectInstanceID> claimed;

	ClaimingGoal(std::vector<ObjectInstanceID> heroes, float taskPriority)
		: NK2AI::Goals::ElementarGoal<ClaimingGoal>(NK2AI::Goals::INVALID)
		, claimed(std::move(heroes))
	{
		priority = taskPriority;
	}

	bool operator==(const ClaimingGoal & other) const override
	{
		return this == &other;
	}

	void accept(NK2AI::AIGateway * aiGw) override
	{
	}

	std::string toString() const override
	{
		return "claiming goal";
	}

	bool isObjectAffected(ObjectInstanceID id) const override
	{
		return vstd::contains(claimed, id);
	}

	std::vector<ObjectInstanceID> getAffectedObjects() const override
	{
		return claimed;
	}
};

class Nullkiller2_Behaviors_GatherArmyBehavior : public NullkillerTest
{
protected:
	/// Plans the delivery of a large army of the second hero to the first one, which already has a task worth more
	void planDeliveryAgainstReceiversTask(int carrierMovementPoints, size_t expectedTasks)
	{
		startWithMap(makeSharedUpgradeDestinationMap());

		const auto gateway = makeGateway(PLAYER);
		const auto heroes = gateway->cc->getHeroesInfo();
		ASSERT_EQ(heroes.size(), 2);
		auto * receiver = gameState()->getHero(heroes.at(0)->id);
		auto * carrier = gameState()->getHero(heroes.at(1)->id);
		receiver->clearSlots();
		ASSERT_TRUE(receiver->setCreature(SlotID(0), CreatureID(CreatureID::decode("angel")), 20));
		carrier->clearSlots();
		ASSERT_TRUE(carrier->setCreature(SlotID(0), CreatureID(CreatureID::decode("pikeman")), 1000));
		receiver->setMovementPoints(2500);
		carrier->setMovementPoints(carrierMovementPoints);

		auto * ai = gateway->nullkiller.get();
		// the priorities need the danger map, which the planning-only setup does not build
		NK2AI::NullkillerTestAccess::prepareState(*ai);

		NK2AI::Goals::TSubgoal delivery;
		for(const auto & goal : NK2AI::Goals::GatherArmyBehavior().decompose(ai))
		{
			const auto parts = goal->decompose(ai);
			if(std::ranges::any_of(parts, [&](const auto & part)
				{
					return part->goalType == NK2AI::Goals::HERO_EXCHANGE && part->hero == receiver;
				}))
				delivery = goal;
		}
		ASSERT_TRUE(delivery);

		NK2AI::Goals::TSubgoal receiversTask;
		for(const auto & path : ai->pathfinder->getPathInfo(int3(5, 9, 0), ai->isObjectGraphAllowed()))
		{
			if(path.targetHero == receiver && !path.containsHero(carrier))
				receiversTask = NK2AI::Goals::sptr(NK2AI::Goals::ExecuteHeroChain(path));
		}
		ASSERT_TRUE(receiversTask);

		delivery->asTask()->priority = 100;
		receiversTask->asTask()->priority = 1000;
		NK2AI::Goals::TGoalVec tasks = {receiversTask, delivery};
		const auto plan = NK2AI::NullkillerTestAccess::planTasks(*ai, tasks);

		ASSERT_EQ(plan.size(), expectedTasks);
		EXPECT_TRUE(std::ranges::any_of(plan, [&](const auto & task)
		{
			return task->isObjectAffected(carrier->id);
		})) << "the delivery must be in the plan";
	}

	void putHeroInGarrison(const CGHeroInstance & hero, const CGTownInstance & town) const
	{
		ChangeObjPos moveHero;
		moveHero.objid = hero.id;
		moveHero.nPos = town.visitablePos();
		moveHero.initiator = PLAYER;
		gameState()->apply(moveHero);

		SetHeroesInTown setHeroes;
		setHeroes.tid = town.id;
		setHeroes.visiting = ObjectInstanceID::NONE;
		setHeroes.garrison = hero.id;
		gameState()->apply(setHeroes);
	}
};
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, upgradesPikemenCarriedByGarrisonHero)
{
	startWithMap(makeGarrisonUpgradeMap());

	auto * hero = findHeroByOwner(PLAYER);
	auto * town = findFirst<CGTownInstance>();
	ASSERT_NE(hero, nullptr);
	ASSERT_NE(town, nullptr);
	ASSERT_EQ(town->getFactionID(), FactionID::CASTLE);

	const CreatureID pikeman(CreatureID::decode("pikeman"));
	const CreatureID halberdier(CreatureID::decode("halberdier"));
	town->addBuilding(BuildingID::DWELL_LVL_1_UP);
	town->creatures.at(0).second.push_back(halberdier);
	hero->clearSlots();
	ASSERT_TRUE(hero->setCreature(SlotID(0), pikeman, 1000));
	putHeroInGarrison(*hero, *town);
	grantResources(PLAYER, GameResID(GameResID::GOLD), 1000000);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	gateway->nullkiller->makeTurn();

	ASSERT_NE(hero->getStackPtr(SlotID(0)), nullptr);
	EXPECT_EQ(hero->getStackPtr(SlotID(0))->getCreatureID(), halberdier);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, upgradesPikemenThatAreASmallPartOfAStrongArmy)
{
	startWithMap(makeGarrisonUpgradeMap());

	auto * hero = findHeroByOwner(PLAYER);
	auto * town = findFirst<CGTownInstance>();
	ASSERT_NE(hero, nullptr);
	ASSERT_NE(town, nullptr);

	const CreatureID pikeman(CreatureID::decode("pikeman"));
	const CreatureID halberdier(CreatureID::decode("halberdier"));
	town->addBuilding(BuildingID::DWELL_LVL_1_UP);
	town->creatures.at(0).second.push_back(halberdier);
	hero->clearSlots();
	ASSERT_TRUE(hero->setCreature(SlotID(0), pikeman, 1000));
	// the upgrade adds less than a quarter of the hero's strength
	ASSERT_TRUE(hero->setCreature(SlotID(1), CreatureID(CreatureID::decode("angel")), 20));
	putHeroInGarrison(*hero, *town);
	grantResources(PLAYER, GameResID(GameResID::GOLD), 1000000);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	gateway->nullkiller->makeTurn();

	ASSERT_NE(hero->getStackPtr(SlotID(0)), nullptr);
	EXPECT_EQ(hero->getStackPtr(SlotID(0))->getCreatureID(), halberdier);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, hiresACarrierBeforeBuyingAllItCan)
{
	startWithMap(makeTwoTownMap());

	auto towns = gameState()->getMap().getObjects<CGTownInstance>();
	std::erase_if(towns, [](const auto * town) { return town->getOwner() != PLAYER; });
	ASSERT_EQ(towns.size(), 2);
	const CreatureID pikeman(CreatureID::decode("pikeman"));
	for(auto * town : towns)
	{
		auto * mutableTown = gameState()->getTown(town->id);
		mutableTown->addBuilding(BuildingID::TAVERN);
		mutableTown->built = 1; // nothing more gets built this day
	}
	auto * second = gameState()->getTown(towns.at(1)->id);
	ASSERT_TRUE(second->setCreature(SlotID(0), pikeman, 1000));
	// more than all gold buys, also after the surplus resources are sold
	second->creatures.at(0) = {10000, {pikeman}};
	grantResources(PLAYER, GameResID(GameResID::GOLD), 3000);
	// the test map starts without heroes for hire
	SetAvailableHero offer;
	offer.player = PLAYER;
	offer.slotID = TavernHeroSlot::NATIVE;
	offer.roleID = TavernSlotRole::SINGLE_UNIT;
	offer.hid = HeroTypeID(HeroTypeID::decode("valeska"));
	offer.replenishPoints = false;
	gameState()->apply(offer);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	gateway->nullkiller->makeTurn();

	EXPECT_EQ(gateway->cc->getHeroesInfo().size(), 2);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, deliversASmallArmyToAStrongHero)
{
	startWithMap(makeSharedUpgradeDestinationMap());

	const auto gateway = makeGateway(PLAYER);
	const auto heroes = gateway->cc->getHeroesInfo();
	ASSERT_EQ(heroes.size(), 2);
	auto * strong = gameState()->getHero(heroes.at(0)->id);
	auto * carrier = gameState()->getHero(heroes.at(1)->id);
	strong->clearSlots();
	ASSERT_TRUE(strong->setCreature(SlotID(0), CreatureID(CreatureID::decode("angel")), 20));
	carrier->clearSlots();
	// under a tenth of the strength of the angels
	ASSERT_TRUE(carrier->setCreature(SlotID(0), CreatureID(CreatureID::decode("pikeman")), 100));
	strong->setMovementPoints(2500);
	carrier->setMovementPoints(2500);

	preparePlanning(*gateway);

	const auto goals = NK2AI::Goals::GatherArmyBehavior().decompose(gateway->nullkiller.get());
	const bool delivers = std::ranges::any_of(goals, [&](const auto & goal)
	{
		const auto parts = goal->decompose(gateway->nullkiller.get());
		return std::ranges::any_of(parts, [&](const auto & part)
		{
			return part->goalType == NK2AI::Goals::HERO_EXCHANGE && part->hero == strong;
		});
	});

	EXPECT_TRUE(delivers);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, meetsTheReceiverOfALargeArmyBeforeHeLeaves)
{
	// the receiver's own task waits for the next pass
	planDeliveryAgainstReceiversTask(2500, 1);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, leavesTheReceiverFreeWhileTheDeliveryIsOnItsWay)
{
	planDeliveryAgainstReceiversTask(100, 2);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, meetsTheReceiverWithTheBetterOfTwoDeliveries)
{
	startWithMap(makeTwoCarriersMap());

	const auto gateway = makeGateway(PLAYER);
	const auto heroes = gateway->cc->getHeroesInfo();
	ASSERT_EQ(heroes.size(), 3);
	auto * receiver = gameState()->getHero(heroes.at(0)->id);
	auto * better = gameState()->getHero(heroes.at(1)->id);
	auto * smaller = gameState()->getHero(heroes.at(2)->id);
	receiver->clearSlots();
	ASSERT_TRUE(receiver->setCreature(SlotID(0), CreatureID(CreatureID::decode("angel")), 20));
	better->clearSlots();
	ASSERT_TRUE(better->setCreature(SlotID(0), CreatureID(CreatureID::decode("pikeman")), 1000));
	smaller->clearSlots();
	ASSERT_TRUE(smaller->setCreature(SlotID(0), CreatureID(CreatureID::decode("pikeman")), 400));
	for(auto * hero : {receiver, better, smaller})
		hero->setMovementPoints(2500);

	auto * ai = gateway->nullkiller.get();
	NK2AI::NullkillerTestAccess::prepareState(*ai);

	NK2AI::Goals::TSubgoal betterDelivery;
	NK2AI::Goals::TSubgoal smallerDelivery;
	for(const auto & goal : NK2AI::Goals::GatherArmyBehavior().decompose(ai))
	{
		const auto parts = goal->decompose(ai);
		if(std::ranges::none_of(parts, [&](const auto & part)
			{
				return part->goalType == NK2AI::Goals::HERO_EXCHANGE && part->hero == receiver;
			}))
			continue;

		const bool fromBetter = goal->asTask()->isObjectAffected(better->id);
		const bool fromSmaller = goal->asTask()->isObjectAffected(smaller->id);
		if(fromBetter && !fromSmaller)
			betterDelivery = goal;
		if(fromSmaller && !fromBetter)
			smallerDelivery = goal;
	}
	ASSERT_TRUE(betterDelivery);
	ASSERT_TRUE(smallerDelivery);

	NK2AI::Goals::TSubgoal receiversTask;
	for(const auto & path : ai->pathfinder->getPathInfo(int3(2, 8, 0), ai->isObjectGraphAllowed()))
	{
		if(path.targetHero == receiver && !path.containsHero(better) && !path.containsHero(smaller))
			receiversTask = NK2AI::Goals::sptr(NK2AI::Goals::ExecuteHeroChain(path));
	}
	ASSERT_TRUE(receiversTask);

	betterDelivery->asTask()->priority = 500;
	smallerDelivery->asTask()->priority = 100;
	receiversTask->asTask()->priority = 1000;
	NK2AI::Goals::TGoalVec tasks = {betterDelivery, smallerDelivery, receiversTask};
	const auto plan = NK2AI::NullkillerTestAccess::planTasks(*ai, tasks);

	ASSERT_EQ(plan.size(), 1);
	EXPECT_TRUE(plan.front()->isObjectAffected(better->id));

	// with the better carrier busy elsewhere, the other one still meets the receiver before he leaves
	NK2AI::Goals::TSubgoal carriersTask;
	for(const auto & path : ai->pathfinder->getPathInfo(int3(16, 8, 0), ai->isObjectGraphAllowed()))
	{
		if(path.targetHero == better && !path.containsHero(receiver) && !path.containsHero(smaller))
			carriersTask = NK2AI::Goals::sptr(NK2AI::Goals::ExecuteHeroChain(path));
	}
	ASSERT_TRUE(carriersTask);

	betterDelivery->asTask()->priority = 500;
	smallerDelivery->asTask()->priority = 100;
	receiversTask->asTask()->priority = 1000;
	carriersTask->asTask()->priority = 5000;
	tasks = {betterDelivery, smallerDelivery, receiversTask, carriersTask};
	const auto secondPlan = NK2AI::NullkillerTestAccess::planTasks(*ai, tasks);

	ASSERT_EQ(secondPlan.size(), 2);
	EXPECT_TRUE(std::ranges::any_of(secondPlan, [&](const auto & task)
	{
		return task->isObjectAffected(smaller->id) && task->isObjectAffected(receiver->id);
	}));
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, keepsTheDeliveryThatTheReceiverHimselfMakes)
{
	startWithMap(makeTwoCarriersMap());

	const auto gateway = makeGateway(PLAYER);
	const auto heroes = gateway->cc->getHeroesInfo();
	ASSERT_EQ(heroes.size(), 3);
	const auto * champion = heroes.at(0);
	const auto * second = heroes.at(1);
	const auto * scout = heroes.at(2);

	// the scout brings a little to the second hero, who takes a lot to the champion
	const auto fromScout = NK2AI::Goals::sptr(ClaimingGoal({scout->id, second->id}, 100));
	const auto toChampion = NK2AI::Goals::sptr(ClaimingGoal({second->id, champion->id}, 1000));
	const auto championsTask = NK2AI::Goals::sptr(ClaimingGoal({champion->id}, 50));
	// worth more than both deliveries put together, and still put off
	const auto secondsTask = NK2AI::Goals::sptr(ClaimingGoal({second->id}, 5000));
	const auto scoutsTask = NK2AI::Goals::sptr(ClaimingGoal({scout->id}, 10));
	const NK2AI::Goals::TGoalVec tasks = {secondsTask, toChampion, fromScout, championsTask, scoutsTask};

	std::map<const NK2AI::Goals::AbstractGoal *, NK2AI::EvaluationContext> contexts;
	for(const auto & task : tasks)
		contexts.try_emplace(task.get(), gateway->nullkiller.get());
	contexts.at(fromScout.get()).deliveryReceiver = second;
	contexts.at(toChampion.get()).deliveryReceiver = champion;

	NK2AI::waitForDeliveries(tasks, contexts);
	NK2AI::TaskPlan plan;
	for(const auto & task : tasks)
		plan.mergeAndFilter(task);

	// the plan keeps no order, so look up its tasks by the heroes they claim
	const auto planned = plan.getTasks();
	const auto claiming = [&planned](const CGHeroInstance * hero, const CGHeroInstance * other)
	{
		return std::ranges::count_if(planned, [&](const auto & task)
		{
			return task->isObjectAffected(hero->id) && task->isObjectAffected(other->id);
		});
	};
	ASSERT_EQ(planned.size(), 2);
	EXPECT_EQ(claiming(second, champion), 1) << "the large delivery stays";
	EXPECT_EQ(claiming(scout, scout), 1) << "a hero whose delivery lost does something else";
	EXPECT_EQ(claiming(scout, second), 0);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, cancelsADeliveryWhoseReceiverIsGone)
{
	startWithMap(makeSharedUpgradeDestinationMap());

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	const auto heroes = gateway->cc->getHeroesInfo();
	ASSERT_EQ(heroes.size(), 2);
	auto * receiver = gameState()->getHero(heroes.at(0)->id);
	auto * carrier = gameState()->getHero(heroes.at(1)->id);
	receiver->clearSlots();
	ASSERT_TRUE(receiver->setCreature(SlotID(0), CreatureID(CreatureID::decode("angel")), 20));
	carrier->clearSlots();
	ASSERT_TRUE(carrier->setCreature(SlotID(0), CreatureID(CreatureID::decode("pikeman")), 1000));
	receiver->setMovementPoints(2500);
	// too little to arrive today
	carrier->setMovementPoints(400);

	auto * ai = gateway->nullkiller.get();
	NK2AI::NullkillerTestAccess::prepareState(*ai);

	NK2AI::Goals::TSubgoal delivery;
	for(const auto & goal : NK2AI::Goals::GatherArmyBehavior().decompose(ai))
	{
		const auto parts = goal->decompose(ai);
		if(std::ranges::any_of(parts, [&](const auto & part)
			{
				return part->goalType == NK2AI::Goals::HERO_EXCHANGE && part->hero == receiver;
			}))
			delivery = goal;
	}
	ASSERT_TRUE(delivery);

	RemoveObject lost(receiver->id, PLAYER);
	gameState()->apply(lost);
	const int3 before = carrier->visitablePos();

	EXPECT_FALSE(NK2AI::NullkillerTestAccess::executeTask(*ai, NK2AI::Goals::taskptr(*delivery)));
	EXPECT_EQ(carrier->visitablePos(), before);
}

TEST_F(Nullkiller2_Behaviors_GatherArmyBehavior, reservesTownAcrossCompetingUpgradeRoutes)
{
	startWithMap(makeSharedUpgradeDestinationMap());

	auto * town = findFirst<CGTownInstance>();
	ASSERT_NE(town, nullptr);
	const CreatureID pikeman(CreatureID::decode("pikeman"));
	const CreatureID halberdier(CreatureID::decode("halberdier"));
	town->addBuilding(BuildingID::DWELL_LVL_1_UP);
	town->creatures.at(0).second.push_back(halberdier);
	grantResources(PLAYER, GameResID(GameResID::GOLD), 1000000);

	const auto gateway = makeGateway(PLAYER);
	const auto heroes = gateway->cc->getHeroesInfo();
	ASSERT_EQ(heroes.size(), 2);
	for(auto * hero : heroes)
	{
		auto * mutableHero = gameState()->getHero(hero->id);
		mutableHero->clearSlots();
		ASSERT_TRUE(mutableHero->setCreature(SlotID(0), pikeman, 1000));
		mutableHero->setMovementPoints(2500);
	}

	preparePlanning(*gateway);

	const auto goals = NK2AI::Goals::GatherArmyBehavior().decompose(gateway->nullkiller.get());
	NK2AI::TaskPlan plan;
	int upgradeRoutes = 0;
	for(const auto & goal : goals)
	{
		const auto parts = goal->decompose(gateway->nullkiller.get());
		const bool isUpgradeRoute = std::ranges::any_of(parts, [](const auto & part)
		{
			return part->goalType == NK2AI::Goals::ARMY_UPGRADE;
		});
		if(!isUpgradeRoute)
			continue;

		++upgradeRoutes;
		EXPECT_TRUE(goal->asTask()->isObjectAffected(town->id))
			<< "every route to the same town must claim that destination";
		goal->asTask()->priority = static_cast<float>(100 - upgradeRoutes);
		plan.mergeAndFilter(goal);
	}

	ASSERT_GE(upgradeRoutes, 2);
	EXPECT_EQ(plan.getTasks().size(), 1)
		<< "only one upgrade route may reserve a town in a planning batch";
}
