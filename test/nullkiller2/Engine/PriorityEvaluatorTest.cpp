/*
 * PriorityEvaluatorTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIUtility.h"
#include "AI/Nullkiller2/Analyzers/ArmyManager.h"
#include "AI/Nullkiller2/Behaviors/CaptureObjectsBehavior.h"
#include "AI/Nullkiller2/Behaviors/ClusterBehavior.h"
#include "AI/Nullkiller2/Behaviors/ExplorationBehavior.h"
#include "AI/Nullkiller2/Engine/PriorityEvaluator.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Goals/Composition.h"
#include "AI/Nullkiller2/Goals/ExploreNeighbourTile.h"
#include "AI/Nullkiller2/Goals/ExecuteHeroChain.h"
#include "AI/Nullkiller2/Analyzers/ObjectClusterizer.h"
#include "AI/Nullkiller2/Markers/ArmyUpgrade.h"
#include "AI/Nullkiller2/Markers/UnlockCluster.h"
#include "AI/Nullkiller2/Markers/ExplorationPoint.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/mapObjects/CGCreature.h"
#include "lib/mapObjects/CGDwelling.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGResource.h"
#include "lib/mapObjects/MiscObjects.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/mapObjects/CRewardableObject.h"
#include "lib/mapObjects/army/CCommanderInstance.h"

namespace
{
const PlayerColor PLAYER(0);

TinyH3M::TinyH3MBuilder makePlannedArmyEvaluationMap()
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2PlannedArmyEvaluation")
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 10}})
		.hero({6, 5, 0}, HeroTypeID(1), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 50}})
		.hero({7, 5, 0}, HeroTypeID(2), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 40}})
		.town({10, 10, 0}, FactionID::CASTLE, PLAYER)
		.playerActive(PlayerColor(1))
		.hero({20, 20, 0}, HeroTypeID(3), PlayerColor(1));

	return builder;
}

TinyH3M::TinyH3MBuilder makeSpellCasterMap(std::vector<SpellID> spells)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2ManaRecovery")
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 100}})
		.heroPrimary(1, 1, 5, 5)
		.heroEquipped({{ArtifactPosition::SPELLBOOK, ArtifactID::SPELLBOOK}})
		.heroSpells(std::move(spells));

	return builder;
}

using Nullkiller2_Engine_PriorityEvaluatorMap = NullkillerTest;

class Nullkiller2_Engine_SecondFighter : public NullkillerTest
{
protected:
	/// The priority of the fight of a helper who holds pikemen, next to a champion with `mainStacks` stronger stacks
	float helperFightPriority(int mainStacks, int pikemen, bool withTown = true)
	{
		// every stack is worth more than the helper's army
		const std::vector<std::pair<std::string, uint16_t>> strong = {
			{"angel", 10}, {"archangel", 5}, {"cavalier", 25}, {"champion", 20}, {"monk", 90}, {"zealot", 70}, {"crusader", 80}};
		std::vector<std::pair<CreatureID, uint16_t>> mainArmy;
		for(int i = 0; i < mainStacks; ++i)
			mainArmy.emplace_back(CreatureID(CreatureID::decode(strong.at(i).first)), strong.at(i).second);

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2SecondFighter")
			.playerActive(PLAYER)
			.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
			.heroGarrison(mainArmy)
			.hero({5, 25, 0}, HeroTypeID(1), PLAYER)
			.heroGarrison({{CreatureID(CreatureID::decode("pikeman")), pikemen}})
			.monster({8, 25, 0}, CreatureID(CreatureID::decode("pikeman")), 3, 4)
			.resource({9, 25, 0}, GameResID::GOLD);
		if(withTown)
			builder.town({30, 5, 0}, FactionID::CASTLE, PLAYER);
		startWithMap(std::move(builder));

		const auto gateway = makeGateway(PLAYER);
		auto & ai = *gateway->nullkiller;
		const auto * helper = findHeroAt({5, 25, 0});
		preparePlanning(*gateway);
		ai.armyManager->update();
		ai.dangerHitMap->updateHitMap();
		ai.objectClusterizer->clusterize();

		float best = 0;
		for(const auto & task : NK2AI::Goals::ClusterBehavior().decompose(&ai))
		{
			if(task->asTask()->isObjectAffected(helper->id))
				best = std::max(best, ai.priorityEvaluator->evaluate(task, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER));
		}
		return best;
	}
};
}

TEST_F(Nullkiller2_Engine_SecondFighter, helperWithAnArmyTheChampionCannotUseFightsWithIt)
{
	EXPECT_GT(helperFightPriority(7, 400), 1000.0f);
}

TEST_F(Nullkiller2_Engine_SecondFighter, helperWhoseArmyTheChampionCanTakeIsNoSecondFighter)
{
	const float priority = helperFightPriority(6, 400);

	EXPECT_GT(priority, 0.0f);
	EXPECT_LT(priority, 200.0f);
}

TEST_F(Nullkiller2_Engine_SecondFighter, helperWithASmallArmyIsNoSecondFighter)
{
	const float priority = helperFightPriority(7, 100);

	EXPECT_GT(priority, 0.0f);
	EXPECT_LT(priority, 200.0f);
}

TEST_F(Nullkiller2_Engine_SecondFighter, noSecondFighterWithoutAMainHero)
{
	// no town before day 21 leaves every hero a scout
	EXPECT_LT(helperFightPriority(7, 400, false), 200.0f);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, strongHeroExpectsWeakMonstersToJoin)
{
	constexpr int8_t AGGRESSIVE = 2;

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2Joining")
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID::AZURE_DRAGON, 20}})
		.hero({7, 5, 0}, HeroTypeID(1), PLAYER)
		.heroGarrison({{CreatureID::AZURE_DRAGON, 20}})
		.heroSecondarySkills({{SecondarySkill::DIPLOMACY, 3}})
		.hero({9, 5, 0}, HeroTypeID(2), PLAYER)
		.heroGarrison({{CreatureID::PEASANT, 1}})
		.monster({20, 20, 0}, CreatureID::ARCHER, 20, AGGRESSIVE)
		.monster({25, 25, 0}, CreatureID::ARCHER, 60000, AGGRESSIVE);
	startWithMap(std::move(builder));
	revealMap(PLAYER);

	const auto gateway = makeGateway(PLAYER);
	const auto * plain = findHeroAt({5, 5, 0});
	const auto * diplomat = findHeroAt({7, 5, 0});
	const auto * alone = findHeroAt({9, 5, 0});
	const auto * weak = findObjectAt({20, 20, 0});
	const auto * strong = findObjectAt({25, 25, 0});
	const NK2AI::RewardEvaluator evaluator(gateway->nullkiller.get());

	const auto plainReward = evaluator.getArmyReward(weak, plain, plain, false);
	EXPECT_GT(plainReward, 0u);
	EXPECT_GT(evaluator.getArmyReward(weak, diplomat, diplomat, false), plainReward);
	EXPECT_EQ(evaluator.getArmyReward(strong, diplomat, diplomat, false), 0u);

	// some of the dispositions that let the stack join ask for gold, so part of its price is expected
	const auto * stack = dynamic_cast<const CGCreature *>(weak);
	const int price = stack->getCreature()->getRecruitCost(GameResID::GOLD) * stack->getStackCount(SlotID(0));
	const int goldCost = evaluator.getGoldCost(weak, diplomat, diplomat);
	EXPECT_GT(goldCost, 0);
	EXPECT_LT(goldCost, price);

	// the army taken over on the way counts, not the one the hero has now
	EXPECT_EQ(evaluator.getArmyReward(weak, alone, alone, false), 0u);
	EXPECT_GT(evaluator.getArmyReward(weak, alone, plain, false), 0u);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, heroWithCombatSpellsValuesRestoringMana)
{
	startWithMap(makeSpellCasterMap({SpellID::MAGIC_ARROW}));

	const auto gateway = makeGateway(PLAYER);
	auto * hero = findHeroByOwner(PLAYER);
	ASSERT_NE(hero, nullptr);
	const NK2AI::RewardEvaluator evaluator(gateway->nullkiller.get());

	hero->mana = 0;
	EXPECT_FLOAT_EQ(evaluator.getManaRecoveryArmyReward(hero), hero->getArmyStrength() * 0.1f);

	// a Magic Spring raises mana above the limit
	hero->mana = hero->manaLimit() * 2;
	EXPECT_FLOAT_EQ(evaluator.getManaRecoveryArmyReward(hero), 0.0f);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, heroOutOfManaPlansToVisitMagicWell)
{
	auto builder = makeSpellCasterMap({SpellID::MAGIC_ARROW});
	builder.magicWell({8, 5, 0});
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(PLAYER);
	auto * hero = findHeroByOwner(PLAYER);
	ASSERT_NE(hero, nullptr);
	hero->mana = 0;
	hero->setMovementPoints(2000);

	const auto wellPriority = [&]()
	{
		preparePlanning(*gateway);
		gateway->nullkiller->dangerHitMap->updateHitMap();
		gateway->nullkiller->objectClusterizer->clusterize();

		float priority = 0;
		for(const auto & goal : NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get()))
			priority = std::max(priority, gateway->nullkiller->priorityEvaluator->evaluate(goal, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER));
		return priority;
	};

	EXPECT_GT(wellPriority(), 0.0f);

	// the bonus of a visit: the well gives nothing more that day
	hero->addNewBonus(std::make_shared<Bonus>(BonusDuration::ONE_DAY, BonusType::NONE, BonusSource::OBJECT_TYPE, 0, BonusSourceID(MapObjectID(Obj::MAGIC_WELL))));
	EXPECT_FLOAT_EQ(wellPriority(), 0.0f);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, championWithNoEnemyInSightSearchesBeforeRefillingMana)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2Champion")
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID(CreatureID::decode("angel")), 100}})
		.heroPrimary(1, 1, 5, 5)
		.heroEquipped({{ArtifactPosition::SPELLBOOK, ArtifactID::SPELLBOOK}})
		.heroSpells({SpellID::MAGIC_ARROW})
		.magicWell({8, 5, 0})
		// a player without a town has no main hero
		.town({30, 30, 0}, FactionID::CASTLE, PLAYER)
		// in sight of the own town: a neutral town is no enemy to search for
		.town({25, 30, 0}, FactionID::CASTLE, PlayerColor::NEUTRAL)
		.hero({5, 8, 0}, HeroTypeID(1), PLAYER);
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(PLAYER);
	auto * hero = findHeroAt({5, 5, 0});
	const auto * helper = findHeroAt({5, 8, 0});
	ASSERT_NE(hero, nullptr);
	ASSERT_NE(helper, nullptr);
	ASSERT_GT(hero->getArmyStrength(), 200000u);
	hero->mana = 0;
	hero->setMovementPoints(2000);

	preparePlanning(*gateway);
	gateway->nullkiller->dangerHitMap->updateHitMap();
	gateway->nullkiller->objectClusterizer->clusterize();
	ASSERT_TRUE(gateway->nullkiller->cc->isVisible(int3(25, 30, 0)));

	const auto bestPriority = [&](const NK2AI::Goals::TGoalVec & goals)
	{
		float best = 0;
		for(const auto & goal : goals)
			best = std::max(best, gateway->nullkiller->priorityEvaluator->evaluate(goal, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER));
		return best;
	};

	// without the cap the refill would be worth a tenth of the whole army
	const NK2AI::RewardEvaluator evaluator(gateway->nullkiller.get());
	EXPECT_FLOAT_EQ(evaluator.getManaRecoveryArmyReward(hero), 100000 * 0.1f);

	const float well = bestPriority(NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get()));
	const float search = bestPriority(NK2AI::Goals::ExplorationBehavior().decompose(gateway->nullkiller.get()));
	EXPECT_GT(well, 0.0f);
	EXPECT_GT(search, well);

	// a search without a hero chain, as with Dimension Door or a single step
	NK2AI::Goals::Composition step;
	step.addNext(NK2AI::Goals::ExplorationPoint({9, 9, 0}, 20)).addNext(NK2AI::Goals::ExploreNeighbourTile(hero, 5));
	EXPECT_GT(bestPriority({NK2AI::Goals::sptr(step)}), well);

	// a relay of two heroes longer than a day is dropped before its losses are counted, so it gets no boost
	NK2AI::AIPath relay;
	relay.targetHero = hero;
	relay.heroArmy = hero;
	relay.exchangeCount = 1;
	relay.targetObjectDanger = 0;
	relay.armyLoss = 0;
	relay.targetObjectArmyLoss = 0;
	relay.chainMask = 1;
	auto arrival = pathNode(*hero, {9, 9, 0});
	arrival.cost = 2.0f;
	auto handOver = pathNode(*helper, {6, 8, 0});
	handOver.cost = 0.5f;
	relay.nodes.push_back(arrival);
	relay.nodes.push_back(handOver);
	NK2AI::Goals::Composition longRelay;
	longRelay.addNext(NK2AI::Goals::ExplorationPoint({9, 9, 0}, 20)).addNext(NK2AI::Goals::ExecuteHeroChain(relay, nullptr));
	EXPECT_EQ(gateway->nullkiller->priorityEvaluator->buildEvaluationContext(NK2AI::Goals::sptr(longRelay)).heroArmyStrength, 0u);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, championSearchesPastAFarWeakerEnemy)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2Dominating")
		.playerActive(PLAYER)
		.playerActive(PlayerColor(1))
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID(CreatureID::decode("angel")), 100}})
		.town({30, 30, 0}, FactionID::CASTLE, PLAYER)
		// in sight of the own town
		.hero({26, 26, 0}, HeroTypeID(1), PlayerColor(1))
		.heroGarrison({{CreatureID(CreatureID::decode("pikeman")), 10}});
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(PLAYER);
	auto * hero = findHeroAt({5, 5, 0});
	auto * enemy = findHeroAt({26, 26, 0});
	ASSERT_NE(hero, nullptr);
	ASSERT_NE(enemy, nullptr);
	hero->setMovementPoints(2000);

	preparePlanning(*gateway);
	gateway->nullkiller->dangerHitMap->updateHitMap();
	gateway->nullkiller->objectClusterizer->clusterize();
	ASSERT_TRUE(gateway->nullkiller->cc->isVisible(int3(26, 26, 0)));

	const auto searchPriority = [&]()
	{
		NK2AI::Goals::Composition step;
		step.addNext(NK2AI::Goals::ExplorationPoint({9, 9, 0}, 20)).addNext(NK2AI::Goals::ExploreNeighbourTile(hero, 5));
		return gateway->nullkiller->priorityEvaluator->evaluate(NK2AI::Goals::sptr(step), NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER);
	};

	const float pastAWeakOne = searchPriority();
	enemy->setStackCount(SlotID(0), 100000);
	const float besideAStrongOne = searchPriority();

	EXPECT_GT(besideAStrongOne, 0.0f);
	EXPECT_GT(pastAWeakOne, besideAStrongOne * 100);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, heroWithoutSpellsDoesNotValueMana)
{
	startWithMap(makeSpellCasterMap({}));

	const auto gateway = makeGateway(PLAYER);
	auto * hero = findHeroByOwner(PLAYER);
	ASSERT_NE(hero, nullptr);
	const NK2AI::RewardEvaluator evaluator(gateway->nullkiller.get());

	hero->mana = 0;
	EXPECT_FLOAT_EQ(evaluator.getManaRecoveryArmyReward(hero), 0.0f);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, pickupIsNoEscapeForAHeroInNoDanger)
{
	auto builder = makeSpellCasterMap({});
	builder.resource({8, 5, 0}, GameResID::GOLD, 1000);
	startWithMap(std::move(builder));
	revealMap(PLAYER);

	const auto gateway = makeGateway(PLAYER);
	auto * hero = findHeroByOwner(PLAYER);
	ASSERT_NE(hero, nullptr);
	hero->setMovementPoints(2000);

	const auto priority = [&](int tier)
	{
		preparePlanning(*gateway);
		gateway->nullkiller->dangerHitMap->updateHitMap();
		gateway->nullkiller->objectClusterizer->clusterize();

		float best = 0;
		for(const auto & goal : NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get()))
			best = std::max(best, gateway->nullkiller->priorityEvaluator->evaluate(goal, tier));
		return best;
	};

	// the ESCAPE tier is tried first and does not check for enemy heroes near the target
	EXPECT_FLOAT_EQ(priority(NK2AI::PriorityEvaluator::ESCAPE), 0.0f);
	EXPECT_GT(priority(NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER), 0.0f);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, scoutValuesTheCreaturesOfAnOwnDwellingInFull)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2Dwelling")
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 100}})
		.hero({5, 9, 0}, HeroTypeID(1), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 1}})
		.dwelling({9, 9, 0}, MapObjectSubID(0), PLAYER);
	startWithMap(std::move(builder));
	revealMap(PLAYER);
	grantResources(PLAYER, GameResID::GOLD, 100000);

	auto * dwelling = dynamic_cast<CGDwelling *>(findObjectAt({9, 9, 0}));
	ASSERT_NE(dwelling, nullptr);
	ASSERT_FALSE(dwelling->creatures.empty());
	dwelling->creatures.front().first = 1;

	const auto gateway = makeGateway(PLAYER);
	const auto * scout = findHeroAt({5, 9, 0});
	// the builder places the first dwelling type only; golem factories and conflux-like dwellings are the fourth
	for(const auto type : {Obj::CREATURE_GENERATOR1, Obj::CREATURE_GENERATOR4})
	{
		SCOPED_TRACE(static_cast<int>(type));
		dwelling->ID = type;
		preparePlanning(*gateway);
		gateway->nullkiller->dangerHitMap->updateHitMap();
		gateway->nullkiller->objectClusterizer->clusterize();
		ASSERT_EQ(gateway->nullkiller->heroManager->getHeroRoleOrDefaultInefficient(scout), NK2AI::HeroRole::SCOUT);

		int evaluated = 0;
		for(const auto & goal : NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get()))
		{
			if(goal->asTask()->getHero() != scout)
				continue;

			auto context = gateway->nullkiller->priorityEvaluator->buildEvaluationContext(goal);
			const auto asScout = gateway->nullkiller->priorityEvaluator->evaluate(goal, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER, context);
			context.heroRole = NK2AI::HeroRole::MAIN;
			const auto asMain = gateway->nullkiller->priorityEvaluator->evaluate(goal, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER, context);

			EXPECT_GT(asScout, 0.0f);
			EXPECT_FLOAT_EQ(asScout, asMain) << "the creatures join a scout the same as the main hero";
			++evaluated;
		}
		EXPECT_GT(evaluated, 0);
	}

	// nothing can be bought by a hero without a slot, so the way there is wasted
	dwelling->ID = Obj::CREATURE_GENERATOR4;
	auto * full = findHeroAt({5, 9, 0});
	EXPECT_TRUE(NK2AI::shouldVisit(gateway->nullkiller.get(), full, dwelling));
	const std::array<const char *, 7> others = {"pikeman", "archer", "griffin", "swordsman", "monk", "cavalier", "angel"};
	for(int slot = 0; slot < others.size(); ++slot)
		full->setCreature(SlotID(slot), CreatureID(CreatureID::decode(others[slot])), 1);
	EXPECT_FALSE(NK2AI::shouldVisit(gateway->nullkiller.get(), full, dwelling));
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, onlyAMainHeroPaysMoreToBreakThroughANeutralGuard)
{
	startWithMap(makePlannedArmyEvaluationMap());
	revealMap(PLAYER);

	const auto gateway = makeGateway(PLAYER);
	const auto * hero = findHeroAt({6, 5, 0});
	ASSERT_NE(hero, nullptr);
	gateway->nullkiller->armyManager->update();

	NK2AI::AIPath path;
	path.targetHero = hero;
	path.heroArmy = hero;
	path.exchangeCount = 1;
	path.targetObjectDanger = 0;
	path.armyLoss = 0;
	path.targetObjectArmyLoss = 0;
	path.chainMask = 1;
	auto node = pathNode(*hero, {8, 5, 0});
	node.cost = 0.5f;
	path.nodes.push_back(node);

	const auto task = sptr(NK2AI::Goals::Composition()
		.addNext(NK2AI::Goals::ExplorationPoint({8, 5, 0}, 80))
		.addNext(NK2AI::Goals::ExecuteHeroChain(path, nullptr)));
	gateway->nullkiller->dangerHitMap->updateHitMap();
	auto context = gateway->nullkiller->priorityEvaluator->buildEvaluationContext(task);
	context.heroRole = NK2AI::HeroRole::MAIN;
	context.powerRatio = 1;
	context.armyLossRatio = 2 * gateway->nullkiller->settings->getMaxNeutralArmyLossTarget();

	const auto worth = [&](NK2AI::PriorityEvaluator::PriorityTier tier)
	{
		return gateway->nullkiller->priorityEvaluator->evaluate(task, tier, context);
	};
	EXPECT_FLOAT_EQ(worth(NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER), 0.0f);
	EXPECT_GT(worth(NK2AI::PriorityEvaluator::BREAKTHROUGH), 0.0f);

	context.heroRole = NK2AI::HeroRole::SCOUT;
	EXPECT_FLOAT_EQ(worth(NK2AI::PriorityEvaluator::BREAKTHROUGH), 0.0f);
	context.heroRole = NK2AI::HeroRole::MAIN;

	context.fightsPlayerOnTheWay = true;
	context.armyLossRatio = 1.2f * gateway->nullkiller->settings->getMaxArmyLossTarget();
	EXPECT_FLOAT_EQ(worth(NK2AI::PriorityEvaluator::BREAKTHROUGH), 0.0f);
	context.fightsPlayerOnTheWay = false;

	context.armyLossRatio = 0.3f;
	EXPECT_FLOAT_EQ(worth(NK2AI::PriorityEvaluator::BREAKTHROUGH), 0.0f);

	// a fight which reveals nothing
	context.armyLossRatio = 2 * gateway->nullkiller->settings->getMaxNeutralArmyLossTarget();
	context.explorePriority = 0;
	context.skillReward = 10;
	EXPECT_FLOAT_EQ(worth(NK2AI::PriorityEvaluator::BREAKTHROUGH), 0.0f);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, lossBudgetScalesWithCommittedArmyShare)
{
	startWithMap(makePlannedArmyEvaluationMap());
	revealMap(PLAYER);

	const auto gateway = makeGateway(PLAYER);
	const auto * targetHero = findHeroAt({5, 5, 0});
	const auto * plannedArmy = findHeroAt({6, 5, 0});
	ASSERT_NE(targetHero, nullptr);
	ASSERT_NE(plannedArmy, nullptr);
	gateway->nullkiller->armyManager->update();

	NK2AI::AIPath path;
	path.targetHero = targetHero;
	path.heroArmy = plannedArmy;
	path.exchangeCount = 1;
	path.targetObjectDanger = 0;
	// more than the player-wide budget, lost by an army that is half of the matching forces
	path.armyLoss = static_cast<uint64_t>(plannedArmy->estimateCombatValue() * 1.5f * gateway->nullkiller->settings->getMaxNeutralArmyLossTarget());
	path.targetObjectArmyLoss = 0;
	path.chainMask = 1;
	auto node = pathNode(*targetHero, {8, 5, 0});
	node.cost = 0.5f;
	path.nodes.push_back(node);

	const auto task = sptr(NK2AI::Goals::Composition()
		.addNext(NK2AI::Goals::ExplorationPoint({8, 5, 0}, 80))
		.addNext(NK2AI::Goals::ExecuteHeroChain(path, nullptr)));
	gateway->nullkiller->dangerHitMap->updateHitMap();
	auto context = gateway->nullkiller->priorityEvaluator->buildEvaluationContext(task);

	EXPECT_NEAR(context.powerRatio, 0.5f, 0.001f);
	EXPECT_GT(gateway->nullkiller->priorityEvaluator->evaluate(
		task,
		NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER,
		context), 0.0f);

	// more than is risked against neutral creatures, but within what is risked against a player
	context.armyLossRatio = 1.5f * gateway->nullkiller->settings->getMaxArmyLossTarget();
	EXPECT_FLOAT_EQ(gateway->nullkiller->priorityEvaluator->evaluate(
		task,
		NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER,
		context), 0.0f);

	context.isEnemy = true;
	EXPECT_GT(gateway->nullkiller->priorityEvaluator->evaluate(
		task,
		NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER,
		context), 0.0f);

	// the same loss on a way through an enemy hero
	auto * enemyHero = findHeroAt({20, 20, 0});
	ASSERT_NE(enemyHero, nullptr);
	path.armyLoss = static_cast<uint64_t>(plannedArmy->estimateCombatValue() * 1.5f * gateway->nullkiller->settings->getMaxArmyLossTarget());
	path.nodes.push_back(pathNode(*targetHero, enemyHero->visitablePos()));
	const auto throughEnemy = sptr(NK2AI::Goals::Composition()
		.addNext(NK2AI::Goals::ExplorationPoint({8, 5, 0}, 80))
		.addNext(NK2AI::Goals::ExecuteHeroChain(path, nullptr)));
	const auto contextThroughEnemy = gateway->nullkiller->priorityEvaluator->buildEvaluationContext(throughEnemy);

	EXPECT_TRUE(contextThroughEnemy.fightsPlayerOnTheWay);
	EXPECT_GT(gateway->nullkiller->priorityEvaluator->evaluate(
		throughEnemy,
		NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER,
		contextThroughEnemy), 0.0f);

	const auto fightsOnTheWay = [&]()
	{
		const auto chain = sptr(NK2AI::Goals::ExecuteHeroChain(path, nullptr));
		return gateway->nullkiller->priorityEvaluator->buildEvaluationContext(chain).fightsPlayerOnTheWay;
	};

	path.nodes.back().layer = EPathfindingLayer::AIR;
	EXPECT_FALSE(fightsOnTheWay()) << "flying over an army starts no battle";

	path.nodes.back().layer = EPathfindingLayer::LAND;
	enemyHero->clearSlots();
	EXPECT_FALSE(fightsOnTheWay()) << "an object without an army, such as an empty garrison, starts no battle";
}

TEST(Nullkiller2_Engine_PriorityEvaluator, enemyTownConquestBeatsOrdinaryHeroHunting)
{
	EXPECT_GT(NK2AI::evaluateEnemyTownConquestValue(0.8f, 3), 2.0f * 1.5f)
		<< "visible enemy towns should clearly outrank the capped strategic value of a loose enemy hero";
}

TEST(Nullkiller2_Engine_PriorityEvaluator, lastVisibleEnemyTownGetsEliminationPressure)
{
	EXPECT_GT(
		NK2AI::evaluateEnemyTownConquestValue(1.0f, 1),
		NK2AI::evaluateEnemyTownConquestValue(1.5f, 3))
		<< "taking the last visible enemy town should outrank a normal enemy capital capture";
}

TEST(Nullkiller2_Engine_PriorityEvaluator, nonEnemyTownKeepsBaseConquestValue)
{
	EXPECT_FLOAT_EQ(
		NK2AI::evaluateEnemyTownConquestValue(1.2f, 0),
		1.2f)
		<< "only visible enemy towns should get extra conquest pressure";
}

TEST(Nullkiller2_Engine_PriorityEvaluator, enemyTownConquestCanRelaxArmyLossLimit)
{
	EXPECT_GT(
		NK2AI::evaluateMaxArmyLossForConquest(0.35f, 5.25f, true),
		0.39f)
		<< "enemy town conquest should not be rejected by the ordinary creeping loss cap";
}

TEST(Nullkiller2_Engine_PriorityEvaluator, ordinaryTargetsKeepArmyLossLimit)
{
	EXPECT_FLOAT_EQ(
		NK2AI::evaluateMaxArmyLossForConquest(0.35f, 5.25f, false),
		0.35f)
		<< "the relaxed loss cap is only for enemy-town conquest";
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, armyWaitingInTownCountsInFullForTheMainHero)
{
	startWithMap(makePlannedArmyEvaluationMap());
	const auto gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	NK2AI::ArmyUpgradeInfo army;
	army.upgradeValue = 10000;
	const auto * town = findFirst<CGTownInstance>();
	const NK2AI::PriorityEvaluator evaluator(&ai);
	const auto growthFor = [&](const CGHeroInstance * hero)
	{
		return evaluator.buildEvaluationContext(NK2AI::Goals::sptr(NK2AI::Goals::ArmyUpgrade(hero, town, army))).armyGrowth;
	};

	std::map<NK2AI::HeroRole, uint64_t> growth;
	for(const auto * hero : ai.cc->getHeroesInfo())
		growth[ai.heroManager->getHeroRoleOrDefaultInefficient(hero)] = growthFor(hero);

	EXPECT_EQ(growth.at(NK2AI::HeroRole::MAIN), 10000u);
	EXPECT_EQ(growth.at(NK2AI::HeroRole::SCOUT), 2000u);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, aGoldMineIsWorthALargerLossToNeutrals)
{
	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2GoldMine")
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 100}})
		.abandonedMine({12, 5, 0})
		.resource({5, 8, 0}, GameResID::GOLD, 500)
		.resource({5, 10, 0}, GameResID::GOLD, 500)
		.resource({5, 12, 0}, GameResID::GOLD, 500)
		.resource({5, 14, 0}, GameResID::GOLD, 500)
		.resource({5, 16, 0}, GameResID::GOLD, 500);
	startWithMap(std::move(builder));
	revealMap(PLAYER);

	const auto gateway = makeGateway(PLAYER);
	const auto * hero = findHeroByOwner(PLAYER);
	ASSERT_NE(hero, nullptr);
	gateway->nullkiller->armyManager->update();

	NK2AI::AIPath path;
	path.targetHero = hero;
	path.heroArmy = hero;
	path.exchangeCount = 1;
	path.targetObjectDanger = 0;
	path.armyLoss = 0;
	path.targetObjectArmyLoss = 0;
	path.chainMask = 1;
	auto node = pathNode(*hero, {8, 5, 0});
	node.cost = 0.5f;
	path.nodes.push_back(node);
	gateway->nullkiller->dangerHitMap->updateHitMap();

	const auto contextFor = [&](const CGObjectInstance * target)
	{
		return gateway->nullkiller->priorityEvaluator->buildEvaluationContext(sptr(NK2AI::Goals::ExecuteHeroChain(path, target)));
	};
	EXPECT_TRUE(contextFor(findFirst<CGMine>()).opensGoldMine);
	EXPECT_FALSE(contextFor(findFirst<CGResource>()).opensGoldMine);

	// the guard of a cluster stands for the mine behind it
	const auto cluster = std::make_shared<NK2AI::ObjectCluster>(findFirst<CGResource>());
	cluster->addObject(findFirst<CGMine>(), path, 1);
	// the mine is the least wanted of five
	for(const auto * gold : findAll<CGResource>())
	{
		if(gold != cluster->blocker)
			cluster->addObject(gold, path, 2);
	}
	EXPECT_TRUE(gateway->nullkiller->priorityEvaluator->buildEvaluationContext(sptr(NK2AI::Goals::UnlockCluster(cluster, path))).opensGoldMine);

	const auto task = sptr(NK2AI::Goals::Composition()
		.addNext(NK2AI::Goals::ExplorationPoint({8, 5, 0}, 80))
		.addNext(NK2AI::Goals::ExecuteHeroChain(path, nullptr)));
	auto context = gateway->nullkiller->priorityEvaluator->buildEvaluationContext(task);
	context.powerRatio = 1;
	// more than is risked for anything else from a neutral guard
	context.armyLossRatio = 2 * gateway->nullkiller->settings->getMaxNeutralArmyLossTarget();

	const auto worth = [&]()
	{
		return gateway->nullkiller->priorityEvaluator->evaluate(task, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER, context);
	};
	EXPECT_FLOAT_EQ(worth(), 0.0f);
	context.opensGoldMine = true;
	EXPECT_GT(worth(), 0.0f);
}

TEST_F(Nullkiller2_Engine_PriorityEvaluatorMap, mainHeroGoesForACommanderStone)
{
	overrideSettingBeforeInit(EGameSettings::MODULE_COMMANDERS, true);

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("NK2CommanderStone")
		.playerActive(PLAYER)
		.hero({5, 5, 0}, HeroTypeID(0), PLAYER)
		.heroGarrison({{CreatureID::ARCHER, 100}})
		// a player without a town has no main hero
		.town({30, 30, 0}, FactionID::CASTLE, PLAYER)
		.terrainOverlay({9, 5, 0}, Obj::IDOL_OF_FORTUNE);
	startWithMap(std::move(builder));
	revealMap(PLAYER);

	const auto gateway = makeGateway(PLAYER);
	auto * hero = findHeroAt({5, 5, 0});
	const auto * stone = findObjectAt({9, 5, 0});

	// a commander stone of the wog-commanders mod, without its limiter so that the evaluator checks the commander itself
	auto & reward = expectAt<CRewardableObject>({9, 5, 0})->configuration;
	Rewardable::VisitInfo info;
	info.visitType = Rewardable::EEventType::EVENT_FIRST_VISIT;
	info.reward.commanderBonuses.push_back(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CASTS, BonusSource::OBJECT_TYPE, 1, BonusSourceID(stone->ID)));
	reward.info = {info};
	reward.visitMode = Rewardable::VISIT_UNLIMITED;

	preparePlanning(*gateway);
	gateway->nullkiller->dangerHitMap->updateHitMap();
	gateway->nullkiller->armyManager->update();
	ASSERT_EQ(gateway->nullkiller->heroManager->getHeroRoleOrDefaultInefficient(hero), NK2AI::HeroRole::MAIN);
	ASSERT_NE(hero->getCommander(), nullptr);

	gateway->nullkiller->objectClusterizer->clusterize();
	auto goals = NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get());
	const auto tasks = NK2AI::NullkillerTestAccess::planTurnTasks(*gateway->nullkiller, goals);
	ASSERT_EQ(tasks.size(), 1u);
	EXPECT_EQ(tasks.front()->getHero(), hero);
	EXPECT_GT(tasks.front()->priority, 0);

	const auto rewardOfTheStone = [&]()
	{
		NK2AI::AIPath path;
		path.targetHero = hero;
		path.heroArmy = hero;
		path.exchangeCount = 1;
		path.targetObjectDanger = 0;
		path.armyLoss = 0;
		path.targetObjectArmyLoss = 0;
		path.chainMask = 1;
		auto node = pathNode(*hero, stone->visitablePos());
		node.cost = 1;
		path.nodes.push_back(node);
		const auto task = sptr(NK2AI::Goals::ExecuteHeroChain(path, stone));
		return gateway->nullkiller->priorityEvaluator->buildEvaluationContext(task).skillReward;
	};

	EXPECT_FLOAT_EQ(rewardOfTheStone(), 1.0f);

	hero->getCommander()->alive = false;
	EXPECT_FLOAT_EQ(rewardOfTheStone(), 0.0f) << "a dead commander gets nothing from the stone";
}
