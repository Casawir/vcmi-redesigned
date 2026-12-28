/*
 * AttackSequenceTest.cpp, part of VCMI engine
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
#include "../../../lib/battle/actions/BattleActionType.h"
#include "../../../lib/bonuses/Bonus.h"

namespace
{

struct AttackSequenceCase
{
	const char * name;
	const char * creature;
	bool returns;
};

}

class AttackSequenceTest : public BattleTestFixture, public ::testing::WithParamInterface<AttackSequenceCase>
{
public:
	static constexpr int32_t attackerCount = 100;
	static constexpr int32_t defenderCount = 1000;

	/// Positions requiring movement before the melee attack
	static constexpr int originHex = leftHex;
	static constexpr int attackFromHex = leftHex + 3;
	static constexpr int targetHex = leftHex + 4;
};

TEST_P(AttackSequenceTest, EndsWhereTheCreatureIsSupposedTo)
{
	startGame();
	startBattle();

	CStack * attacker = addStack(BattleSide::ATTACKER, creatureByName(GetParam().creature), BattleHex(originHex), attackerCount);
	CStack * defender = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(targetHex), defenderCount);

	// Keep the attacker alive for RETURN_AFTER_STRIKE.
	blockRetaliation(attacker);

	// Return movement requires initialized movement state.
	beginCombat();

	const int64_t healthBefore = defender->getAvailableHealth();

	ASSERT_TRUE(attackFrom(attacker, BattleHex(targetHex), BattleHex(attackFromHex)));
	ASSERT_LT(defender->getAvailableHealth(), healthBefore) << "attack dealt no damage";

	EXPECT_EQ(attacker->getPosition(), BattleHex(GetParam().returns ? originHex : attackFromHex));
}

INSTANTIATE_TEST_SUITE_P(Creatures, AttackSequenceTest, ::testing::Values(
	AttackSequenceCase{"harpyReturnsToStartingHex", "core:harpy", true},
	AttackSequenceCase{"griffinStaysWhereItStruck", "core:griffin", false}
),
	[](const ::testing::TestParamInfo<AttackSequenceCase> & info) { return info.param.name; });

/// Bonuses that last until the unit has made its own attack, such as those of the runes of Tears of Ashan
class OwnAttackSequenceTest : public BattleTestFixture
{
public:
	static constexpr int row = 5;
	static constexpr int center = 7;
	static inline const BattleHex unitHex = BattleHex(center, row);
	static inline const BattleHex targetHex = BattleHex(center + 1, row);

	CStack * unit = nullptr;
	CStack * target = nullptr;

	void SetUp() override
	{
		BattleTestFixture::SetUp();
		startGame();
		startBattle();
		unit = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), unitHex, 1000);
		target = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), targetHex, 1000);
	}

	static void grantUntilOwnAttack(CStack * stack, BonusType type, int val)
	{
		stack->addNewBonus(std::make_shared<Bonus>(BonusDuration::UNTIL_AFTER_OWN_ATTACK_SEQUENCE, type, BonusSource::OTHER, val, BonusSourceID()));
	}

	static void grantForBattle(CStack * stack, BonusType type, int val)
	{
		stack->addNewBonus(std::make_shared<Bonus>(BonusDuration::ONE_BATTLE, type, BonusSource::OTHER, val, BonusSourceID()));
	}

	int attacksLeft() const
	{
		return unit->getTotalAttacks(false);
	}

	/// Numbers in the hint of the unit's attack on the target without moving
	std::vector<int64_t> previewNumbers()
	{
		return numbersOf(previewText());
	}

	MetaString previewText()
	{
		const ActionOption option = optionOf(unit, BattleActionID::MELEE_ATTACK);
		ActionContext context{unit, targetHex};
		for(const auto & approach : option.type->getApproaches(*battle(), option, *unit, targetHex))
			if(approach.from == unitHex)
				context.approach = approach;
		EXPECT_TRUE(context.approach.has_value());
		return preview(option, context).statusText;
	}

	static void leaveHealth(CStack * stack, int64_t health)
	{
		int64_t damage = stack->getAvailableHealth() - health;
		stack->damage(damage);
	}
};

TEST_F(OwnAttackSequenceTest, previewCountsEveryBlow)
{
	grantUntilOwnAttack(unit, BonusType::ADDITIONAL_ATTACK, 1);
	forceMaximumDamage(unit);
	forceMaximumDamage(target);
	const auto shown = previewNumbers();
	const auto healthBefore = target->getAvailableHealth();
	const int countBefore = target->getCount();
	const int unitBefore = unit->getCount();

	ASSERT_TRUE(attack(unit, targetHex));

	ASSERT_LT(unit->getCount(), unitBefore) << "the retaliation weakens the second blow";
	EXPECT_TRUE(vstd::contains(shown, healthBefore - target->getAvailableHealth()));
	EXPECT_TRUE(vstd::contains(shown, countBefore - target->getCount()));
}

TEST_F(OwnAttackSequenceTest, previewCountsEveryShotThatTheUnitHas)
{
	CStack * shooter = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 8), 100);
	forceMaximumDamage(shooter);
	const auto shownDamage = [&]()
	{
		return numbersOf(preview(optionOf(shooter, BattleActionID::RANGED_ATTACK), {shooter, targetHex}).statusText);
	};
	const auto oneShot = shownDamage();
	grantForBattle(shooter, BonusType::ADDITIONAL_ATTACK, 1);
	const auto twoShots = shownDamage();
	const auto healthBefore = target->getAvailableHealth();

	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, target)));
	EXPECT_TRUE(vstd::contains(twoShots, healthBefore - target->getAvailableHealth()));

	shooter->shots.use(shooter->shots.available() - 1);
	const int64_t oneShotDamage = (healthBefore - target->getAvailableHealth()) / 2;
	EXPECT_TRUE(vstd::contains(oneShot, oneShotDamage));
	EXPECT_TRUE(vstd::contains(shownDamage(), oneShotDamage));
}

TEST_F(OwnAttackSequenceTest, previewLeavesOutTheBlowsAfterTheOneThatKillsTheTarget)
{
	forceMaximumDamage(unit);
	leaveHealth(target, 1000);
	const auto oneBlow = previewNumbers();

	grantUntilOwnAttack(unit, BonusType::ADDITIONAL_ATTACK, 1);

	EXPECT_EQ(previewNumbers(), oneBlow);
}

TEST_F(OwnAttackSequenceTest, previewLeavesOutTheBlowsAtACloneWhichDiesFromTheFirst)
{
	forceMaximumDamage(unit);
	target->cloned = true;
	const auto oneBlow = previewNumbers();

	grantUntilOwnAttack(unit, BonusType::ADDITIONAL_ATTACK, 1);

	// the damage comes first in the hint
	EXPECT_EQ(previewNumbers().front(), oneBlow.front());
}

TEST_F(OwnAttackSequenceTest, previewSaysWillRetaliateIfOnlyALaterBlowMayKill)
{
	grantUntilOwnAttack(unit, BonusType::ADDITIONAL_ATTACK, 1);
	forceMaximumDamage(unit);
	leaveHealth(target, 5000);

	const auto shown = textIDsOf(previewText());

	EXPECT_TRUE(vstd::contains(shown, "vcmi.battleWindow.damageRetaliation.will"));
	ASSERT_TRUE(attack(unit, targetHex));
	EXPECT_FALSE(target->alive()) << "the second blow was able to kill";
}

TEST_F(OwnAttackSequenceTest, previewCountsTheShotsThatAnAmmoCartAllows)
{
	CStack * shooter = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 8), 100);
	forceMaximumDamage(shooter);
	grantForBattle(shooter, BonusType::ADDITIONAL_ATTACK, 1);
	// used up before the cart arrives, as shots are not counted while there is one
	shooter->shots.use(shooter->shots.available() - 1);
	addStack(BattleSide::ATTACKER, creatureByName("core:ammoCart"), BattleHex(1, 2), 1);
	ASSERT_EQ(shooter->shots.available(), 1);
	const auto shown = numbersOf(preview(optionOf(shooter, BattleActionID::RANGED_ATTACK), {shooter, targetHex}).statusText);
	const auto healthBefore = target->getAvailableHealth();

	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, target)));

	EXPECT_TRUE(vstd::contains(shown, healthBefore - target->getAvailableHealth()));
}

TEST_F(OwnAttackSequenceTest, bonusStaysAfterARetaliationAndEndsWithTheOwnAttack)
{
	grantUntilOwnAttack(unit, BonusType::ADDITIONAL_ATTACK, 1);
	const int withBonus = attacksLeft();

	ASSERT_TRUE(attack(target, unitHex));
	ASSERT_FALSE(unit->ableToRetaliate()) << "the unit has retaliated";
	EXPECT_EQ(attacksLeft(), withBonus);

	ASSERT_TRUE(attack(unit, targetHex));
	EXPECT_EQ(attacksLeft(), withBonus - 1);
}

TEST_F(OwnAttackSequenceTest, bonusStaysAfterAShotAtTheUnitAndEndsWithTheOwnShot)
{
	CStack * enemyShooter = addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(14, 8), 10);
	CStack * shooter = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 8), 100);
	grantUntilOwnAttack(shooter, BonusType::ADDITIONAL_ATTACK, 1);
	const int withBonus = shooter->getTotalAttacks(true);
	const int shots = shooter->shots.available();

	ASSERT_TRUE(act(BattleAction::makeRangedAttack(enemyShooter, shooter)));
	EXPECT_EQ(shooter->getTotalAttacks(true), withBonus);

	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, target)));
	EXPECT_EQ(shooter->shots.available(), shots - withBonus);
	EXPECT_EQ(shooter->getTotalAttacks(true), withBonus - 1);
}

TEST_F(OwnAttackSequenceTest, opportunityAttackHitsOnlyTheMoverAndKeepsTheBonus)
{
	const CStack * bystander = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(center - 1, row), 1000);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 0);
	const auto before = bystander->getAvailableHealth();

	ASSERT_TRUE(move(target, BattleHex(center + 4, row)));

	ASSERT_LT(target->getAvailableHealth(), 10000) << "the unit has struck";
	EXPECT_EQ(bystander->getAvailableHealth(), before);
	EXPECT_TRUE(unit->hasBonusOfType(BonusType::ATTACKS_ALL_ADJACENT));
}

TEST_F(OwnAttackSequenceTest, creatureThatAlwaysSweepsDoesSoInAnOpportunityAttack)
{
	const CStack * bystander = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(center - 1, row), 1000);
	grantForBattle(unit, BonusType::ATTACKS_ALL_ADJACENT, 0);
	const auto before = bystander->getAvailableHealth();

	ASSERT_TRUE(move(target, BattleHex(center + 4, row)));

	EXPECT_LT(bystander->getAvailableHealth(), before);
}

/// ATTACKS_ALL_ADJACENT with a value, which reduces the damage to units other than the target
class SweepDamageTest : public OwnAttackSequenceTest
{
public:
	CStack * bystander = nullptr;

	void SetUp() override
	{
		OwnAttackSequenceTest::SetUp();
		bystander = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(center - 1, row), 1000);
		forceMaximumDamage(unit);
		blockRetaliation(unit);
	}

	/// Damage that one attack at the target does to the target and to the bystander
	std::pair<int64_t, int64_t> strike()
	{
		const auto targetBefore = target->getAvailableHealth();
		const auto bystanderBefore = bystander->getAvailableHealth();
		EXPECT_TRUE(attack(unit, targetHex));
		return {targetBefore - target->getAvailableHealth(), bystanderBefore - bystander->getAvailableHealth()};
	}
};

TEST_F(SweepDamageTest, valueReducesDamageToTheOthersOnly)
{
	// flanking would raise the damage to one of the two
	grantForBattle(target, BonusType::FLANKING_IMMUNITY, 0);
	grantForBattle(bystander, BonusType::FLANKING_IMMUNITY, 0);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 50);

	const auto [main, other] = strike();

	ASSERT_GT(main, 0);
	EXPECT_EQ(other, main / 2);
}

TEST_F(SweepDamageTest, creatureThatAlwaysSweepsKeepsItsFullDamage)
{
	grantForBattle(target, BonusType::FLANKING_IMMUNITY, 0);
	grantForBattle(bystander, BonusType::FLANKING_IMMUNITY, 0);
	grantForBattle(unit, BonusType::ATTACKS_ALL_ADJACENT, 0);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 50);

	const auto [main, other] = strike();

	ASSERT_GT(main, 0);
	EXPECT_EQ(other, main);
}

TEST_F(SweepDamageTest, retaliationIgnoresTheValueOfABonusThatDoesNotWorkInIt)
{
	grantForBattle(target, BonusType::FLANKING_IMMUNITY, 0);
	grantForBattle(bystander, BonusType::FLANKING_IMMUNITY, 0);
	grantForBattle(unit, BonusType::ATTACKS_ALL_ADJACENT, 50);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 0);
	const auto targetBefore = target->getAvailableHealth();
	const auto bystanderBefore = bystander->getAvailableHealth();

	ASSERT_TRUE(attack(target, unitHex));

	const auto main = targetBefore - target->getAvailableHealth();
	ASSERT_GT(main, 0) << "the unit has retaliated";
	EXPECT_EQ(bystanderBefore - bystander->getAvailableHealth(), main / 2);
}

TEST_F(SweepDamageTest, breathReachesTheUnitBehindTheTargetWithFullDamage)
{
	CStack * behind = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(center + 2, row), 1000);
	for(CStack * stack : {target, behind})
		grantForBattle(stack, BonusType::FLANKING_IMMUNITY, 0);
	grantForBattle(unit, BonusType::TWO_HEX_ATTACK_BREATH, 0);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 50);
	const auto before = behind->getAvailableHealth();

	const auto [main, other] = strike();

	EXPECT_EQ(before - behind->getAvailableHealth(), main);
	EXPECT_LT(other, main);
}

TEST_F(SweepDamageTest, previewGivesTheOthersNoLaterBlowIfTheTargetDiesFromTheFirst)
{
	for(CStack * stack : {target, bystander})
		grantForBattle(stack, BonusType::FLANKING_IMMUNITY, 0);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 0);
	grantUntilOwnAttack(unit, BonusType::ADDITIONAL_ATTACK, 1);
	leaveHealth(target, 1000);

	const auto shown = previewNumbers();
	const int countBefore = target->getCount() + bystander->getCount();
	const auto [main, other] = strike();
	const int killed = countBefore - target->getCount() - bystander->getCount();

	// the estimate counts the whole blow at the target, also the damage beyond its health
	EXPECT_TRUE(vstd::contains(shown, 2 * other));
	EXPECT_TRUE(vstd::contains(shown, killed));
}

TEST_F(SweepDamageTest, previewGivesNoLaterBlowToAUnitThatDiesFromTheFirst)
{
	for(CStack * stack : {target, bystander})
		grantForBattle(stack, BonusType::FLANKING_IMMUNITY, 0);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 0);
	grantUntilOwnAttack(unit, BonusType::ADDITIONAL_ATTACK, 1);
	leaveHealth(bystander, 100);

	const auto shown = previewNumbers();
	const auto [main, other] = strike();

	// two blows at the target and one, counted in full, at the unit beside it
	EXPECT_EQ(shown.front(), main + main / 2);
}

TEST_F(SweepDamageTest, previewCountsTheReducedDamageAndKills)
{
	for(CStack * stack : {target, bystander})
		grantForBattle(stack, BonusType::FLANKING_IMMUNITY, 0);
	grantUntilOwnAttack(unit, BonusType::ATTACKS_ALL_ADJACENT, 50);

	const auto shown = previewNumbers();
	const int countBefore = target->getCount() + bystander->getCount();
	const auto [main, other] = strike();
	const int killed = countBefore - target->getCount() - bystander->getCount();

	ASSERT_GT(killed, 0);
	EXPECT_TRUE(vstd::contains(shown, killed));
	EXPECT_TRUE(vstd::contains(shown, main + other));
}
