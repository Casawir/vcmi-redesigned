/*
 * ExplorationHelperTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIGateway.h"
#include "AI/Nullkiller2/Behaviors/ExplorationBehavior.h"
#include "AI/Nullkiller2/Engine/AIMemory.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Engine/PriorityEvaluator.h"
#include "AI/Nullkiller2/Helpers/ExplorationHelper.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/CPlayerState.h"
#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/spells/CSpell.h"
#include "lib/spells/ViewSpellInt.h"

namespace
{
const PlayerColor PLAYER(0);

class Nullkiller2_Helpers_ViewSpell : public NullkillerTest
{
protected:
	static SpellID viewAir()
	{
		return SpellID(SpellID::decode("viewAir"));
	}

	/// A hero who knows View Air, on a map that is explored only around them
	void startWithSeer(const int3 & pos = {5, 5, 0}, const std::vector<SpellID> & spells = {viewAir()})
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2ViewSpell")
			.playerActive(PLAYER)
			.hero(pos, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID::ARCHER, 100}})
			.heroPrimary(1, 1, 5, 5)
			.heroEquipped({{ArtifactPosition::SPELLBOOK, ArtifactID::SPELLBOOK}})
			.heroSpells(spells);
		startWithMap(std::move(builder));

		client = std::make_unique<GameHandlerTestClient>(gameState(), PLAYER);
		callback = makeCallback(PLAYER, client.get());
		gateway = makeGateway(callback);
		seer = findHeroByOwner(PLAYER);
	}

	std::unique_ptr<GameHandlerTestClient> client;
	std::shared_ptr<CCallback> callback;
	std::unique_ptr<NK2AI::AIGateway> gateway;
	CGHeroInstance * seer = nullptr;
};

/// A large hidden area behind a guarded gap in a wall of rock, a smaller and farther one without a fight, or both
class Nullkiller2_Helpers_GuardedExploration : public NullkillerTest
{
protected:
	struct Scene
	{
		bool guardedAreaHidden = false;
		bool smallGuardedArea = false; ///< only a few tiles behind the guard are hidden
		bool freeAreaHidden = false;
		int freeAreaFromY = 28;
		int size = 36;
		/// the fog behind the belt can be seen across it, but never reached
		bool rockBelt = false;
		NK2AI::ScanDepth scanDepth = NK2AI::ScanDepth::MAIN_FULL;
	};

	/// Number of offered exploration tasks which the bot would run
	int worthwhileExplorationTasks(const Scene & scene)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(scene.size, false)
			.playerActive(PLAYER)
			.hero({15, 5, 0}, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID::ARCHER, 30}})
			// stronger against the army than the fight model covers, so the loss is the pessimistic formula's
			.monster({20, 5, 0}, CreatureID(0), 32);
		for(int y = 0; y < scene.size; ++y)
			if(y != 5)
				builder.terrain({20, y, 0}, TerrainId::ROCK);
		if(scene.rockBelt)
		{
			for(int y = 24; y <= 25; ++y)
				for(int x = 0; x < 20; ++x)
					builder.terrain({x, y, 0}, TerrainId::ROCK);
		}
		startWithMap(std::move(builder));
		revealMap(PLAYER);

		auto & fog = gameState()->getPlayerTeam(PLAYER)->fogOfWarMap;
		for(int y = 0; y < scene.size; ++y)
		{
			for(int x = 0; x < scene.size; ++x)
			{
				const bool guarded = scene.guardedAreaHidden && x >= 26
					&& (!scene.smallGuardedArea || (x <= 27 && y >= 4 && y <= 6));
				const bool free = scene.freeAreaHidden && x < (scene.rockBelt ? 19 : 10) && y >= scene.freeAreaFromY;
				if(guarded || free)
					fog[int3(x, y, 0)] = 0;
			}
		}
		findHeroByOwner(PLAYER)->setMovementPoints(2000);

		auto gateway = makeGateway(PLAYER);
		auto & ai = *gateway->nullkiller;
		NK2AI::NullkillerTestAccess::prepareState(ai, scene.scanDepth);

		NK2AI::Goals::ExplorationBehavior exploration;
		return std::ranges::count_if(exploration.decompose(&ai), [&ai](const auto & goal)
		{
			return ai.priorityEvaluator->evaluate(goal, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER) > 0;
		});
	}
};

NK2AI::DimensionDoorExplorationCandidate makeCandidate()
{
	NK2AI::DimensionDoorExplorationCandidate candidate;
	candidate.movementPointsRemaining = 1000;
	candidate.movementPointsLimit = 1000;
	candidate.movementPointsTaken = 250;
	return candidate;
}

void expectCastsDimensionDoor(const NK2AI::DimensionDoorExplorationCandidate & candidate)
{
	EXPECT_TRUE(NK2AI::evaluateDimensionDoorExplorationCandidate(candidate).accepted);
}

void expectDoesNotCastDimensionDoor(const NK2AI::DimensionDoorExplorationCandidate & candidate)
{
	EXPECT_FALSE(NK2AI::evaluateDimensionDoorExplorationCandidate(candidate).accepted);
}
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsForHiddenDiscoveryWhenGuardsDoNotTrigger)
{
	auto candidate = makeCandidate();
	candidate.visible = false;
	candidate.tilesDiscovered = 5;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_TRUE(evaluation.accepted);
	EXPECT_EQ(evaluation.tilesDiscovered, 5);
	EXPECT_FLOAT_EQ(evaluation.value, 100.0f);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsForPostLandingContinuation)
{
	auto candidate = makeCandidate();
	candidate.visible = false;
	candidate.tilesDiscovered = 5;
	candidate.continuationTilesDiscovered = 10;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_TRUE(evaluation.accepted);
	EXPECT_EQ(evaluation.tilesDiscovered, 5);
	EXPECT_FLOAT_EQ(evaluation.value, 500.0f);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsForPostLandingContinuationWithoutImmediateDiscovery)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.continuationTilesDiscovered = 10;

	const auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_TRUE(evaluation.accepted);
	EXPECT_EQ(evaluation.tilesDiscovered, 1);
	EXPECT_FLOAT_EQ(evaluation.value, 400.0f);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsWhenPostLandingContinuationBeatsRawDiscovery)
{
	auto rawDiscovery = makeCandidate();
	rawDiscovery.visible = false;
	rawDiscovery.tilesDiscovered = 12;

	const auto rawEvaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(rawDiscovery);
	ASSERT_TRUE(rawEvaluation.accepted);

	auto continuation = makeCandidate();
	continuation.visible = false;
	continuation.tilesDiscovered = 6;
	continuation.continuationTilesDiscovered = 12;
	continuation.currentBestValue = rawEvaluation.value;

	auto continuationEvaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(continuation);

	EXPECT_TRUE(continuationEvaluation.accepted);
	EXPECT_GT(continuationEvaluation.value, rawEvaluation.value);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsWhenMultiCastChainBeatsRawDiscovery)
{
	auto rawDiscovery = makeCandidate();
	rawDiscovery.visible = false;
	rawDiscovery.tilesDiscovered = 12;

	const auto rawEvaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(rawDiscovery);
	ASSERT_TRUE(rawEvaluation.accepted);

	auto chain = makeCandidate();
	chain.visible = false;
	chain.tilesDiscovered = 6;
	chain.chainTilesDiscovered = 12;
	chain.currentBestValue = rawEvaluation.value;

	auto chainEvaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(chain);

	EXPECT_TRUE(chainEvaluation.accepted);
	EXPECT_EQ(chainEvaluation.tilesDiscovered, 18);
	EXPECT_GT(chainEvaluation.value, rawEvaluation.value);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsForChainDiscoveryWithoutImmediateDiscovery)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.chainTilesDiscovered = 5;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_TRUE(evaluation.accepted);
	EXPECT_EQ(evaluation.tilesDiscovered, 5);
	EXPECT_FLOAT_EQ(evaluation.value, 100.0f);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, doesNotCastForWalkingReachableLanding)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.tilesDiscovered = 20;
	candidate.chainTilesDiscovered = 20;
	candidate.strategicScore = 10.0f;
	candidate.reachableWithoutDimensionDoor = true;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_FALSE(evaluation.accepted);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, doesNotCastIntoHiddenTilesWhenDimensionDoorTriggersGuards)
{
	auto candidate = makeCandidate();
	candidate.visible = false;
	candidate.tilesDiscovered = 5;
	candidate.dimensionDoorTriggersGuards = true;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_FALSE(evaluation.accepted);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsForVisibleStrategicTargetWithoutNewDiscovery)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.tilesDiscovered = 0;
	candidate.strategicScore = 4.0f;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_TRUE(evaluation.accepted);
	EXPECT_EQ(evaluation.tilesDiscovered, 1);
	EXPECT_FLOAT_EQ(evaluation.value, 400.0f);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, doesNotCastForVisibleTileWithoutDiscoveryOrStrategicProgress)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.tilesDiscovered = 0;
	candidate.strategicScore = 0.0f;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_FALSE(evaluation.accepted);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsForSafeVisibleGuardedLanding)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.tilesDiscovered = 5;
	candidate.dimensionDoorTriggersGuards = true;
	candidate.guardedLandingDanger = 100;
	candidate.guardedLandingSafe = true;

	expectCastsDimensionDoor(candidate);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsForUnguardedVisibleLandingEvenWhenGuardRuleIsEnabled)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.tilesDiscovered = 5;
	candidate.dimensionDoorTriggersGuards = true;
	candidate.guardedLandingDanger = 0;
	candidate.guardedLandingSafe = false;

	expectCastsDimensionDoor(candidate);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, doesNotCastForUnsafeVisibleGuardedLanding)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.tilesDiscovered = 5;
	candidate.dimensionDoorTriggersGuards = true;
	candidate.guardedLandingDanger = 100;
	candidate.guardedLandingSafe = false;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_FALSE(evaluation.accepted);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, doesNotCastWhenLandingDoesNotImproveCurrentBest)
{
	auto candidate = makeCandidate();
	candidate.visible = true;
	candidate.strategicScore = 1.0f;
	candidate.currentBestValue = 100.0f;

	auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_FALSE(evaluation.accepted);

	candidate.currentBestValue = 99.0f;
	evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_TRUE(evaluation.accepted);
	EXPECT_FLOAT_EQ(evaluation.value, 100.0f);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, doesNotCastWhenCurrentBestHasEqualValue)
{
	auto candidate = makeCandidate();
	candidate.visible = false;
	candidate.tilesDiscovered = 5;
	candidate.currentBestValue = 100.0f;

	expectDoesNotCastDimensionDoor(candidate);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsWhenCurrentBestHasLowerValue)
{
	auto candidate = makeCandidate();
	candidate.visible = false;
	candidate.tilesDiscovered = 5;
	candidate.currentBestValue = 99.0f;

	expectCastsDimensionDoor(candidate);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, castsWithClampedMovementCostWhenCastConsumesNoMovement)
{
	auto candidate = makeCandidate();
	candidate.visible = false;
	candidate.tilesDiscovered = 5;
	candidate.movementPointsTaken = 0;

	const auto evaluation = NK2AI::evaluateDimensionDoorExplorationCandidate(candidate);

	EXPECT_TRUE(evaluation.accepted);
	EXPECT_FLOAT_EQ(evaluation.value, 250.0f);
}

TEST(Nullkiller2_Helpers_DimensionDoorExploration, dimensionDoorReturnsToPlannerBeforeNeighbourExploration)
{
	EXPECT_FALSE(NK2AI::shouldExploreNeighbourAfterExplorationGoal(NK2AI::Goals::ADVENTURE_SPELL_CAST));
	EXPECT_TRUE(NK2AI::shouldExploreNeighbourAfterExplorationGoal(NK2AI::Goals::EXECUTE_HERO_CHAIN));
}

TEST_F(Nullkiller2_Helpers_ViewSpell, aHeroWithManaToSpareCastsItAndKeepsHalfForBattles)
{
	startWithSeer();
	const auto * spell = viewAir().toSpell();
	const int cost = seer->getSpellCost(spell);
	ASSERT_GT(cost, 0);

	// the map starts before its first turn, and the spell is cast on the first day of a week
	gameState()->day = 1;

	gateway->nullkiller->memory->spottedUnderFog.insert({30, 30, 0});
	seer->mana = 2 * cost - 1;
	gateway->nullkiller->castViewSpell();
	EXPECT_EQ(seer->mana, 2 * cost - 1);
	EXPECT_TRUE(gateway->nullkiller->memory->spottedUnderFog.empty()) << "last week's sightings are stale";

	seer->mana = 2 * cost;
	gateway->nullkiller->castViewSpell();
	EXPECT_EQ(seer->mana, cost);
}

TEST_F(Nullkiller2_Helpers_ViewSpell, explorationHeadsTowardsAnObjectDeepInTheFog)
{
	startWithSeer({18, 18, 0});
	preparePlanning(*gateway);

	// the fog is the same on every side, so only the sighting tells the sides apart
	for(const int x : {34, 2})
	{
		SCOPED_TRACE(x);
		gateway->nullkiller->memory->spottedUnderFog.clear();
		ObjectPosInfo artifact;
		artifact.pos = int3(x, 18, 0);
		artifact.id = Obj::ARTIFACT;
		gateway->showWorldViewEx({artifact}, false);

		NK2AI::ExplorationHelper helper(seer, gateway->nullkiller.get());
		ASSERT_TRUE(helper.scanSector(1));
		EXPECT_EQ(helper.getBestTile().x, seer->visitablePos().x + (x > 18 ? 1 : -1));
	}
}

TEST_F(Nullkiller2_Helpers_ViewSpell, dimensionDoorJumpsTowardsAnObjectDeepInTheFog)
{
	startWithSeer({18, 18, 0}, {SpellID(SpellID::decode("dimensionDoor"))});
	seer->setMovementPoints(2000);
	preparePlanning(*gateway);

	for(const int x : {34, 2})
	{
		SCOPED_TRACE(x);
		gateway->nullkiller->memory->spottedUnderFog.clear();
		ObjectPosInfo artifact;
		artifact.pos = int3(x, 18, 0);
		artifact.id = Obj::ARTIFACT;
		gateway->showWorldViewEx({artifact}, false);

		NK2AI::ExplorationHelper helper(seer, gateway->nullkiller.get());
		ASSERT_TRUE(helper.considerDimensionDoorExplorationTargets());
		if(x > 18)
			EXPECT_GT(helper.getBestTile().x, seer->visitablePos().x);
		else
			EXPECT_LT(helper.getBestTile().x, seer->visitablePos().x);
	}
}

TEST_F(Nullkiller2_Helpers_GuardedExploration, doesNotPayAHighPriceForExploring)
{
	EXPECT_EQ(worthwhileExplorationTasks({.guardedAreaHidden = true}), 0);
}

TEST_F(Nullkiller2_Helpers_GuardedExploration, exploresAFreeArea)
{
	EXPECT_EQ(worthwhileExplorationTasks({.freeAreaHidden = true}), 1);
}

TEST_F(Nullkiller2_Helpers_GuardedExploration, offersAFreeAreaEvenWhenAGuardedOneIsBetter)
{
	EXPECT_EQ(worthwhileExplorationTasks({.guardedAreaHidden = true, .freeAreaHidden = true}), 1);
}

TEST_F(Nullkiller2_Helpers_GuardedExploration, searchesTheWholeMapForAFreeAreaWhenTheNearOneIsGuarded)
{
	EXPECT_EQ(worthwhileExplorationTasks({.guardedAreaHidden = true, .freeAreaHidden = true, .freeAreaFromY = 50,
		.size = 72, .scanDepth = NK2AI::ScanDepth::ALL_FULL}), 1);
}

TEST_F(Nullkiller2_Helpers_GuardedExploration, looksAcrossRocksWhenTheReachableFogIsGuarded)
{
	EXPECT_EQ(worthwhileExplorationTasks({.guardedAreaHidden = true, .freeAreaHidden = true, .freeAreaFromY = 26,
		.rockBelt = true, .scanDepth = NK2AI::ScanDepth::ALL_FULL}), 1);
}

// the area across the rocks reveals more than the guarded one, so it is the best of all, but not of the first pass
TEST_F(Nullkiller2_Helpers_GuardedExploration, looksAcrossRocksWhenTheGuardedAreaIsSmall)
{
	EXPECT_EQ(worthwhileExplorationTasks({.guardedAreaHidden = true, .smallGuardedArea = true, .freeAreaHidden = true,
		.freeAreaFromY = 26, .rockBelt = true, .scanDepth = NK2AI::ScanDepth::ALL_FULL}), 1);
}
