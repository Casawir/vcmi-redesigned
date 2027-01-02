/*
 * HeroStrengthTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIUtility.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Engine/Strategy/FightOracle.h"
#include "AI/Nullkiller2/Pathfinding/AIPathfinder.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/CSkillHandler.h"
#include "lib/bonuses/Limiters.h"
#include "lib/entities/hero/CHero.h"
#include "lib/mapObjects/CGCreature.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/mapObjects/army/CCommanderInstance.h"
#include "lib/mapping/CMap.h"
#include "lib/mapping/TerrainTile.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);
const int3 HERO_POS(5, 12, 0);
const int3 ENEMY_POS(28, 5, 0);
const int3 ENEMY_TOWN_POS(20, 28, 0);
const int3 GUARD_POS(10, 11, 0); ///< 30 centaurs, well under the army's AI value

class Nullkiller2_HeroStrength : public NullkillerTest
{
protected:
	void SetUp() override
	{
		NullkillerTest::SetUp();
		overrideSettingBeforeInit(EGameSettings::MODULE_COMMANDERS, true);

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.monster(GUARD_POS, CreatureID(14), 30, 4)
			.hero(HERO_POS, HeroTypeID(0), PLAYER)
			.heroGarrison({{CreatureID(0), 100}})
			.hero(ENEMY_POS, HeroTypeID(1), ENEMY)
			.heroGarrison({{CreatureID(0), 10}})
			.town(ENEMY_TOWN_POS, FactionID::CASTLE, ENEMY);
		startWithMap(std::move(builder));
		revealMap(PLAYER);

		hero = findHeroByOwner(PLAYER);
		enemy = findHeroByOwner(ENEMY);
		ASSERT_NE(hero, nullptr);
		ASSERT_NE(enemy, nullptr);
		ASSERT_NE(hero->getCommander(), nullptr);
		ASSERT_NE(enemy->getCommander(), nullptr);

		for(auto * each : {hero, enemy})
		{
			for(const auto & bonus : each->getHeroType()->specialty)
				each->removeBonus(bonus);
			for(int skill = 0; skill < LIBRARY->skillh->size(); ++skill)
				each->setSecSkillLevel(SecondarySkill(skill), 0, ChangeValueMode::ABSOLUTE);
			for(auto skill : {PrimarySkill::ATTACK, PrimarySkill::DEFENSE, PrimarySkill::SPELL_POWER, PrimarySkill::KNOWLEDGE})
				each->setPrimarySkill(skill, 0, ChangeValueMode::ABSOLUTE);
			each->getCommander()->setAlive(false);
		}
	}

	static double factorOf(const CGHeroInstance * of)
	{
		return NK2AI::getNormalizedHeroStrength(of);
	}

	static uint64_t armyOf(const CGHeroInstance * of)
	{
		return NK2AI::getHeroArmyStrengthWithCommander(of, of);
	}

	void learn(SecondarySkill skill, int level) const
	{
		hero->setSecSkillLevel(skill, level, ChangeValueMode::ABSOLUTE);
	}

	CGHeroInstance * hero = nullptr;
	CGHeroInstance * enemy = nullptr;
};
}

TEST_F(Nullkiller2_HeroStrength, damageAndProtectionSkillsRaiseTheStrength)
{
	ASSERT_DOUBLE_EQ(factorOf(hero), 1.0);

	learn(SecondarySkill::OFFENCE, 3);
	EXPECT_NEAR(factorOf(hero), std::sqrt(1.3), 1e-6);

	learn(SecondarySkill::ARMORER, 3);
	EXPECT_NEAR(factorOf(hero), std::sqrt(1.3 / 0.85), 1e-6);
}

TEST_F(Nullkiller2_HeroStrength, archeryCountsForShootersOnly)
{
	learn(SecondarySkill::ARCHERY, 3);
	EXPECT_DOUBLE_EQ(factorOf(hero), 1.0) << "pikemen do not shoot";

	hero->setCreature(SlotID(0), CreatureID::ARCHER, 100);
	EXPECT_NEAR(factorOf(hero), std::sqrt(1.5), 1e-6);
}

/// A fifth of the morale chance and most of the luck chance showed in benched fights
TEST_F(Nullkiller2_HeroStrength, moraleAndLuckCountByThePartOfTheirChanceSeenInFights)
{
	learn(SecondarySkill::LEADERSHIP, 3);
	EXPECT_NEAR(factorOf(hero), std::sqrt(1 + 0.2 * 3 / 24), 1e-6);

	learn(SecondarySkill::LUCK, 3);
	EXPECT_NEAR(factorOf(hero), std::sqrt((1 + 0.2 * 3 / 24) * (1 + 0.85 * 3 / 24)), 1e-6);

	// the dead have no morale, so only the luck is left
	hero->setCreature(SlotID(0), CreatureID::SKELETON, 100);
	EXPECT_NEAR(factorOf(hero), std::sqrt(1 + 0.85 * 3 / 24), 1e-6);
}

/// A mod skill which gives its bonus only to some creatures: the hero himself does not have it
TEST_F(Nullkiller2_HeroStrength, aSkillBonusLimitedToSomeStacksCountsByTheirValue)
{
	hero->setCreature(SlotID(1), CreatureID(4), 30); // griffins
	const double pikemen = hero->getStack(SlotID(0)).estimateCombatValue();
	const double griffins = hero->getStack(SlotID(1)).estimateCombatValue();

	auto bonus = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::PERCENTAGE_DAMAGE_BOOST,
		BonusSource::SECONDARY_SKILL, 44, BonusSourceID(SecondarySkill(SecondarySkill::OFFENCE)),
		BonusCustomSubtype::damageTypeMelee);
	bonus->limiter = std::make_shared<CCreatureTypeLimiter>(*CreatureID(4).toCreature(), false);
	hero->addNewBonus(bonus);

	EXPECT_NEAR(factorOf(hero), (pikemen + griffins * std::sqrt(1.44)) / (pikemen + griffins), 1e-6);
}

TEST_F(Nullkiller2_HeroStrength, theCommanderIsValuedByHisStats)
{
	const auto creatures = armyOf(hero);
	auto * commander = hero->getCommander();
	commander->setAlive(true);

	const auto fresh = armyOf(hero);
	EXPECT_GT(fresh, creatures);

	// the same level, twice the health
	commander->accumulateBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::STACK_HEALTH,
		BonusSource::COMMANDER, commander->getMaxHealth(), BonusSourceID()));
	EXPECT_GT(armyOf(hero), fresh);
}

TEST_F(Nullkiller2_HeroStrength, aLevelUpOfTheCommanderChangesTheValueAlreadyComputed)
{
	auto * commander = hero->getCommander();
	commander->setAlive(true);

	// the first level up adds the bonuses of a level, the next ones raise their values in place
	commander->levelUp();
	const auto before = armyOf(hero);
	commander->levelUp();

	EXPECT_GT(armyOf(hero), before);
}

TEST_F(Nullkiller2_HeroStrength, stacksWhichDealNoDamageKeepAPositiveStrength)
{
	hero->getCommander()->setAlive(true);
	const uint64_t creatures = hero->estimateCombatValue();

	auto bonus = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::PERCENTAGE_DAMAGE_BOOST,
		BonusSource::ARTIFACT, -150, BonusSourceID(), BonusCustomSubtype::damageTypeMelee);
	// the commander is not a pikeman, so he keeps his value
	bonus->limiter = std::make_shared<CCreatureTypeLimiter>(*CreatureID(0).toCreature(), false);
	hero->addNewBonus(bonus);

	EXPECT_NEAR(factorOf(hero), std::sqrt(0.1), 1e-6);
	EXPECT_GT(armyOf(hero), creatures);
	EXPECT_LT(armyOf(hero), 2 * creatures);
}

TEST_F(Nullkiller2_HeroStrength, theCommanderCountsInTheDecisionToAttack)
{
	auto * commander = hero->getCommander();
	commander->setAlive(true);

	const uint64_t creatures = hero->estimateCombatValue();
	ASSERT_GT(armyOf(hero), creatures);
	EXPECT_TRUE(NK2AI::isSafeToVisit(hero, hero, creatures, 1.0f));
}

TEST_F(Nullkiller2_HeroStrength, anEnemyHeroIsJudgedWithHisSkillsAndCommander)
{
	const auto gateway = makeGateway(PLAYER);
	auto & evaluator = *gateway->nullkiller->dangerEvaluator;
	const auto plain = evaluator.evaluateDanger(enemy->visitablePos(), hero, true);

	enemy->setSecSkillLevel(SecondarySkill::OFFENCE, 3, ChangeValueMode::ABSOLUTE);
	const auto offence = evaluator.evaluateDanger(enemy->visitablePos(), hero, true);
	EXPECT_NEAR(offence, plain * std::sqrt(1.3), 2);

	enemy->getCommander()->setAlive(true);
	EXPECT_GT(evaluator.evaluateDanger(enemy->visitablePos(), hero, true), offence);
}

TEST_F(Nullkiller2_HeroStrength, theCommanderOfAGarrisonHeroDefendsTheTown)
{
	auto * town = expectAt<CGTownInstance>(ENEMY_TOWN_POS);
	town->setGarrisonedHero(enemy);
	enemy->getCommander()->setAlive(true);
	ASSERT_EQ(town->getGarrisonHero(), enemy);

	const auto gateway = makeGateway(PLAYER);
	const uint64_t walls = town->fortLevel() == CGTownInstance::CASTLE ? 10000 : town->fortLevel() == CGTownInstance::CITADEL ? 4000 : 0;

	EXPECT_EQ(gateway->nullkiller->dangerEvaluator->evaluateDanger(town), armyOf(enemy) + walls);
	EXPECT_GT(armyOf(enemy), enemy->estimateCombatValue());
}

/// The fight model predicts the creatures lost, the commander is none of them
TEST_F(Nullkiller2_HeroStrength, theLossToANeutralGuardDoesNotGrowWithTheCommander)
{
	hero->setMovementPoints(2000);
	hero->getCommander()->setAlive(true);

	const auto gateway = makeGateway(PLAYER);
	NK2AI::HeroMap<NK2AI::HeroRole> heroes;
	heroes[hero] = NK2AI::HeroRole::MAIN;
	gateway->nullkiller->pathfinder->updatePaths(heroes, NK2AI::PathfinderSettings());
	const auto paths = gateway->nullkiller->pathfinder->getPathInfo(GUARD_POS);
	ASSERT_FALSE(paths.empty());

	const auto * guard = expectAt<CGCreature>(GUARD_POS);
	const auto share = NK2AI::FightOracle().lossShare(
		NK2AI::FightHero::read(*hero), *hero, *guard, gameState()->getMap().getTile(guard->visitablePos()).getTerrainID());
	ASSERT_TRUE(share.has_value());
	EXPECT_EQ(paths.front().targetObjectArmyLoss, static_cast<uint64_t>(*share * hero->estimateCombatValue()));
}
