/*
 * FightOracleTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Pathfinding/AIPathfinder.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/mapObjects/CGCreature.h"
#include "lib/mapObjects/CGHeroInstance.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);
const int3 HERO_POS(5, 12, 0);
const int3 WEAK_GUARD_POS(10, 11, 0); ///< 30 centaurs, a quarter of the army's AI value
const int3 GUARDED_TILE(9, 10, 0); ///< in the zone of control of the weak guard
const int3 STRONG_GUARD_POS(20, 20, 0); ///< 90 centaurs, three quarters of the army's AI value
const int3 ENEMY_POS(28, 5, 0);

/// Share of the army lost to the weak guard, computed by the Python model which the trees were fitted with
const double WEAK_GUARD_SHARE = 0.018139258498759636;

class Nullkiller2_Engine_FightOracle : public NullkillerTest
{
protected:
	void SetUp() override
	{
		NullkillerTest::SetUp();

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.monster(WEAK_GUARD_POS, CreatureID(14), 30, 4)
			.monster(STRONG_GUARD_POS, CreatureID(14), 90, 4)
			.hero(HERO_POS, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID(0), 100}, {CreatureID(2), 30}})
			.heroPrimary(4, 3, 2, 3)
			.heroSecondarySkills({{SecondarySkill::OFFENCE, 2}, {SecondarySkill::ARMORER, 1}})
			.heroSpells({SpellID::MAGIC_ARROW, SpellID::LIGHTNING_BOLT})
			.hero(ENEMY_POS, HeroTypeID(1), ENEMY)
			.heroGarrison({{CreatureID(14), 10}});
		startWithMap(std::move(builder));
		revealMap(PLAYER);

		hero = findHeroByOwner(PLAYER);
		ASSERT_NE(hero, nullptr);
		hero->setMovementPoints(2000);
		hero->mana = 30;

		gateway = makeGateway(PLAYER);
		NK2AI::HeroMap<NK2AI::HeroRole> heroes;
		heroes[hero] = NK2AI::HeroRole::MAIN;
		gateway->nullkiller->pathfinder->updatePaths(heroes, NK2AI::PathfinderSettings());
	}

	uint64_t lossByFormula(uint64_t armyValue, uint64_t danger) const
	{
		return NK2AI::evaluateArmyLossValue(armyValue, danger, gateway->nullkiller->heroManager->getFightingStrengthCached(hero));
	}

	uint64_t lossByStorage(const int3 & tile, uint64_t danger) const
	{
		return gateway->nullkiller->pathfinder->getStorage()->evaluateArmyLoss(hero, hero, hero->estimateCombatValue(), danger, tile);
	}

	NK2AI::AIPath pathTo(const int3 & tile) const
	{
		const auto paths = gateway->nullkiller->pathfinder->getPathInfo(tile);
		EXPECT_FALSE(paths.empty()) << "no path to " << tile.toString();
		return paths.empty() ? NK2AI::AIPath() : paths.front();
	}

	CGHeroInstance * hero = nullptr;
	std::unique_ptr<NK2AI::AIGateway> gateway;
};
}

TEST_F(Nullkiller2_Engine_FightOracle, readsTheHeroStateOfTheModel)
{
	const auto state = NK2AI::FightHero::read(*hero);

	EXPECT_EQ(state.attack, 4);
	EXPECT_EQ(state.defense, 3);
	EXPECT_EQ(state.spellPower, 2);
	EXPECT_EQ(state.mana, 30);
	EXPECT_EQ(state.offence, 2);
	EXPECT_EQ(state.armorer, 1);
	EXPECT_EQ(state.archery, 0);
	EXPECT_EQ(state.spellDamage, 60) << "lightning bolt at spell power 2";
}

TEST_F(Nullkiller2_Engine_FightOracle, weakNeutralGuardCostsTheShareTheModelPredicts)
{
	const auto expected = static_cast<uint64_t>(WEAK_GUARD_SHARE * hero->estimateCombatValue());

	// the fight on the way into the guard's zone of control, and the guard as the target of a path
	EXPECT_EQ(pathTo(GUARDED_TILE).getTotalArmyLoss(), expected);
	EXPECT_EQ(pathTo(WEAK_GUARD_POS).targetObjectArmyLoss, expected);
}

TEST_F(Nullkiller2_Engine_FightOracle, otherFightsKeepTheFormula)
{
	const auto armyValue = hero->estimateCombatValue();

	for(const auto & tile : {STRONG_GUARD_POS, findHeroByOwner(ENEMY)->visitablePos()})
	{
		const auto danger = gateway->nullkiller->dangerEvaluator->evaluateDanger(tile, hero, true);
		ASSERT_GT(danger, 0) << tile.toString();
		EXPECT_EQ(lossByStorage(tile, danger), lossByFormula(armyValue, danger)) << tile.toString();
	}
}
