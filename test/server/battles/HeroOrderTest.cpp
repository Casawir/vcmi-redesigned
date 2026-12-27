/*
 * HeroOrderTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "BattleTestFixture.h"

#include "../../../lib/battle/BattleAction.h"
#include "../../../lib/battle/CPlayerBattleCallback.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/spells/CSpell.h"

namespace
{
constexpr int pikeman = 0;
constexpr int archer = 2; // shoots once

const std::string strikeName = "core:heroStrike";
const std::string chargeName = "core:orderCharge";
const std::string finishName = "core:orderFinishOff";
}

class HeroOrderTest : public BattleTestFixture
{
public:
	static constexpr int32_t stackCount = 100;

	static inline const BattleHex allyHex = BattleHex(3, 5);
	static inline const BattleHex enemyHex = BattleHex(12, 5);

	CStack * ally = nullptr;
	CStack * enemy = nullptr;

	void startOrderBattle()
	{
		overrideSettingBeforeInit(EGameSettings::COMBAT_HERO_ORDERS, true);
		startGame();
		startBattle();
		ally = addStack(BattleSide::ATTACKER, CreatureID(pikeman), allyHex, stackCount);
		enemy = addStack(BattleSide::DEFENDER, CreatureID(pikeman), enemyHex, stackCount);
	}

	int32_t zeal() const
	{
		return battle()->getZeal(BattleSide::ATTACKER);
	}

	bool canGive(const std::string & order) const
	{
		return spellByName(order).toSpell()->canBeCast(battle(), spells::Mode::HERO, attackerSideHero);
	}
};

TEST_F(HeroOrderTest, heroesGiveNoOrdersUnlessEnabled)
{
	startGame();
	startBattle();

	EXPECT_FALSE(attackerSideHero->canCastThisSpell(spellByName(strikeName).toSpell()));
	EXPECT_EQ(battle()->battleCanCastSpell(attackerSideHero, spells::Mode::HERO), ESpellCastProblem::NO_SPELLBOOK);
}

TEST_F(HeroOrderTest, strikeDamageGrowsWithAttackAndCostsNothing)
{
	startOrderBattle();
	attackerSideHero->setPrimarySkill(PrimarySkill::ATTACK, 8, ChangeValueMode::ABSOLUTE);
	const auto healthBefore = enemy->getAvailableHealth();
	const auto manaBefore = attackerSideHero->mana;
	const auto zealBefore = zeal();

	ASSERT_TRUE(castAsHero(attackerSideHero, spellByName(strikeName), enemy));

	EXPECT_EQ(healthBefore - enemy->getAvailableHealth(), 20 + 10 * 8);
	EXPECT_EQ(attackerSideHero->mana, manaBefore);
	EXPECT_EQ(zeal(), zealBefore);
	EXPECT_EQ(battle()->getCastSpells(BattleSide::ATTACKER), 1);
}

TEST_F(HeroOrderTest, magicMirrorDoesNotTurnTheStrikeBack)
{
	startOrderBattle();
	enemy->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::MAGIC_MIRROR,
		BonusSource::OTHER, 100, BonusSourceID()));
	const auto allyBefore = ally->getAvailableHealth();
	const auto enemyBefore = enemy->getAvailableHealth();

	ASSERT_TRUE(castAsHero(attackerSideHero, spellByName(strikeName), enemy));

	EXPECT_LT(enemy->getAvailableHealth(), enemyBefore);
	EXPECT_EQ(ally->getAvailableHealth(), allyBefore);
}

TEST_F(HeroOrderTest, strikeTakesThePlaceOfTheSpellOfTheTurn)
{
	startOrderBattle();

	ASSERT_TRUE(castAsHero(attackerSideHero, spellByName(strikeName), enemy));

	EXPECT_EQ(battle()->battleCanCastSpell(attackerSideHero, spells::Mode::HERO), ESpellCastProblem::CASTS_PER_TURN_LIMIT);
}

TEST_F(HeroOrderTest, strikeCanBeGivenFiveTimesInABattle)
{
	startOrderBattle();
	attackerSideHero->setPrimarySkill(PrimarySkill::ATTACK, 0, ChangeValueMode::ABSOLUTE);
	attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT,
		BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, BonusSource::OTHER, 20, BonusSourceID()));
	for(int i = 0; i < 5; i++)
		ASSERT_TRUE(castAsHero(attackerSideHero, spellByName(strikeName), enemy));

	EXPECT_FALSE(canGive(strikeName));
}

TEST_F(HeroOrderTest, anAttackOfAHypnotizedUnitGivesZealToTheSideThatControlsIt)
{
	startOrderBattle();
	CStack * shooter = addStack(BattleSide::ATTACKER, CreatureID(archer), BattleHex(1, 1), 1);
	hypnotize(shooter);
	const auto zealBefore = zeal();
	const auto enemyZealBefore = battle()->getZeal(BattleSide::DEFENDER);

	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, ally)));

	EXPECT_EQ(zeal(), zealBefore);
	EXPECT_EQ(battle()->getZeal(BattleSide::DEFENDER), enemyZealBefore + 1);
}

TEST_F(HeroOrderTest, orderIsPaidWithZealGainedFromAttacks)
{
	startOrderBattle();
	ASSERT_EQ(zeal(), 3);
	EXPECT_FALSE(canGive(chargeName));

	const CStack * shooter = addStack(BattleSide::ATTACKER, CreatureID(archer), BattleHex(1, 1), 1);
	for(int i = 0; i < 3; i++)
	{
		ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, enemy)));
		endRound();
	}
	ASSERT_EQ(zeal(), 6);

	const auto speedBefore = ally->getMovementRange();
	ASSERT_TRUE(castAsHero(attackerSideHero, spellByName(chargeName), battle::Target()));

	EXPECT_EQ(zeal(), 0);
	EXPECT_EQ(ally->getMovementRange(), speedBefore + 2);
}

TEST_F(HeroOrderTest, finishingOrderNeedsAWoundedTarget)
{
	overrideSettingBeforeInit(EGameSettings::COMBAT_HERO_ORDERS_STARTING_ZEAL, JsonNode(12));
	startOrderBattle();

	EXPECT_FALSE(castAsHero(attackerSideHero, spellByName(finishName), enemy));
	injure(enemy, 5);
	EXPECT_TRUE(castAsHero(attackerSideHero, spellByName(finishName), enemy));
	EXPECT_EQ(zeal(), 9);
}

TEST_F(HeroOrderTest, holdTheLineAndVolleyLastTwoRounds)
{
	overrideSettingBeforeInit(EGameSettings::COMBAT_HERO_ORDERS_STARTING_ZEAL, JsonNode(12));
	startOrderBattle();
	const CStack * shooter = addStack(BattleSide::ATTACKER, CreatureID(archer), BattleHex(1, 1), 1);
	const auto reduction = [&](){ return ally->valOfBonuses(BonusType::GENERAL_DAMAGE_REDUCTION, BonusCustomSubtype::damageTypeMelee); };
	const auto rangedBoost = [](const CStack * unit){ return unit->valOfBonuses(BonusType::PERCENTAGE_DAMAGE_BOOST, BonusCustomSubtype::damageTypeRanged); };

	// the battle of the fixture is at round 0, orders are given from round 1 on in a game
	ASSERT_TRUE(act(BattleAction::makeDefend(ally)));
	endRound();

	ASSERT_TRUE(castAsHero(attackerSideHero, spellByName("core:orderHoldLine"), battle::Target()));
	EXPECT_EQ(reduction(), 20);
	endRound();
	EXPECT_EQ(reduction(), 20);

	ASSERT_TRUE(castAsHero(attackerSideHero, spellByName("core:orderVolley"), battle::Target()));
	EXPECT_EQ(rangedBoost(shooter), 25);
	EXPECT_EQ(rangedBoost(ally), 0);
	endRound();
	EXPECT_EQ(reduction(), 0);
}

TEST_F(HeroOrderTest, magicHeroGivesOrdersToo)
{
	overrideSettingBeforeInit(EGameSettings::COMBAT_HERO_ORDERS, true);
	const HeroTypeID cleric(8);

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder
		.size(36, false)
		.name("HeroOrderTest")
		.playerActive(PlayerColor(0))
		.playerActive(PlayerColor(1))
		.hero({5, 5, 0}, cleric, PlayerColor(0)).heroGarrison({{CreatureID(pikeman), 1}})
		.hero({7, 7, 0}, HeroTypeID(1), PlayerColor(1)).heroGarrison({{CreatureID(pikeman), 1}});
	startWithMap(std::move(builder));

	const auto * hero = findHeroByOwner(PlayerColor(0));
	ASSERT_NE(hero, nullptr);

	EXPECT_TRUE(hero->canCastThisSpell(spellByName(strikeName).toSpell()));
	EXPECT_TRUE(hero->canCastThisSpell(spellByName(chargeName).toSpell()));
}
