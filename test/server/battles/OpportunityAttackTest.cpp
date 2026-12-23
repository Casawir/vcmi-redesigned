/*
 * OpportunityAttackTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "BattleTestFixture.h"

#include "../../../lib/battle/CPlayerBattleCallback.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"

/// An enemy strikes a unit that walks or flies out of its reach. The units stand in one row, placed by
/// their column, with the enemy right of the mover, so that "adjacent" and "away" are plain to read.
class OpportunityAttackTest : public BattleTestFixture
{
public:
	static constexpr int row = 5;
	static constexpr int start = 6;
	static constexpr int away = 4;

	void SetUp() override
	{
		BattleTestFixture::SetUp();
		startGame();
		startBattle();
	}

	CStack * mover(const std::string & creature, int count)
	{
		return addStack(BattleSide::ATTACKER, creatureByName(creature), BattleHex(start, row), count);
	}

	CStack * enemy(int count)
	{
		return addStack(BattleSide::DEFENDER, creatureByName("core:angel"), BattleHex(start + 1, row), count);
	}

	/// strikers of the move away, as the preview of the mover's player lists them
	battle::Units previewedStrikers(const CStack * unit)
	{
		CPlayerBattleCallback playerBattle(battle(), attackerSideHero->getOwner());
		return playerBattle.battleEstimateOpportunityAttacks(unit, BattleHex(away, row)).strikers;
	}
};

TEST_F(OpportunityAttackTest, walkingAwayGivesTheEnemyAStrikeThatUsesItsRetaliation)
{
	auto * walker = mover("core:pikeman", 100);
	auto * striker = enemy(1);

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_LT(walker->getCount(), 100);
	EXPECT_EQ(walker->getPosition(), BattleHex(away, row));
	EXPECT_FALSE(striker->ableToRetaliate());
}

TEST_F(OpportunityAttackTest, steppingAroundTheEnemyCostsNothing)
{
	auto * walker = mover("core:pikeman", 100);
	auto * striker = enemy(1);

	// one row up, still next to the enemy
	ASSERT_TRUE(move(walker, BattleHex(start, row - 1)));

	EXPECT_EQ(walker->getPosition(), BattleHex(start, row - 1));
	EXPECT_EQ(walker->getCount(), 100);
	EXPECT_TRUE(striker->ableToRetaliate());
}

TEST_F(OpportunityAttackTest, teleportingUnitLeavesFreely)
{
	auto * devil = mover("core:archDevil", 10);
	auto * striker = enemy(1);

	ASSERT_TRUE(move(devil, BattleHex(away, row)));

	EXPECT_EQ(devil->getPosition(), BattleHex(away, row));
	EXPECT_TRUE(striker->ableToRetaliate());
}

TEST_F(OpportunityAttackTest, unitImmuneToOpportunityAttacksLeavesFreely)
{
	auto * walker = mover("core:pikeman", 100);
	auto * striker = enemy(1);
	walker->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::OPPORTUNITY_ATTACK_IMMUNITY, BonusSource::OTHER, 0, BonusSourceID()));

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_EQ(walker->getCount(), 100);
	EXPECT_TRUE(striker->ableToRetaliate());
}

TEST_F(OpportunityAttackTest, enemyWithNoRetaliationLeftDoesNotStrike)
{
	auto * walker = mover("core:pikeman", 100);
	auto * striker = enemy(1);
	striker->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::NO_RETALIATION, BonusSource::OTHER, 0, BonusSourceID()));

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_EQ(walker->getCount(), 100);
}

TEST_F(OpportunityAttackTest, unitThatIsNotRetaliatedAgainstLeavesFreely)
{
	auto * walker = mover("core:pikeman", 100);
	enemy(1);
	blockRetaliation(walker);

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_EQ(walker->getCount(), 100);
}

TEST_F(OpportunityAttackTest, unitKilledByTheStrikeDoesNotMove)
{
	auto * walker = mover("core:pikeman", 1);
	enemy(100);

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_FALSE(walker->alive());
	EXPECT_EQ(walker->getPosition(), BattleHex(start, row));
}

TEST_F(OpportunityAttackTest, unitBoundByTheStrikeDoesNotMove)
{
	auto * walker = mover("core:pikeman", 1000);
	addStack(BattleSide::DEFENDER, creatureByName("core:dendroidGuard"), BattleHex(start + 1, row), 10);

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_TRUE(walker->hasBonusOfType(BonusType::BIND_EFFECT));
	EXPECT_EQ(walker->getPosition(), BattleHex(start, row));
}

TEST_F(OpportunityAttackTest, enemyKilledByAnEarlierStrikeDoesNotStrike)
{
	auto * walker = mover("core:pikeman", 1000);
	// the breath of the dragon goes through the walker and hits the stack on its other side
	addStack(BattleSide::DEFENDER, creatureByName("core:greenDragon"), BattleHex(start + 1, row), 10);
	auto * behind = addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(start - 1, row), 1);

	ASSERT_TRUE(move(walker, BattleHex(start, row - 2)));

	ASSERT_FALSE(behind->alive());
	const auto strikes = std::ranges::count_if(server.battleLog, [](const MetaString & line)
	{
		return vstd::contains(textIDsOf(line), "vcmi.battleWindow.opportunityAttack.log");
	});
	EXPECT_EQ(strikes, 1);
}

TEST_F(OpportunityAttackTest, wayBackAfterOwnStrikeGivesNoFreeStrike)
{
	// a harpy returns to its hex after the attack, leaving the bystander next to the hex it attacked from
	auto * harpy = mover("core:harpy", 100);
	const BattleHex strikeFrom(start + 4, row);
	auto * bystander = addStack(BattleSide::DEFENDER, creatureByName("core:angel"), BattleHex(start + 4, row - 1), 1);
	auto * target = addStack(BattleSide::DEFENDER, creatureByName("core:angel"), BattleHex(start + 5, row), 10);

	ASSERT_TRUE(attackFrom(harpy, target->getPosition(), strikeFrom));

	EXPECT_EQ(harpy->getPosition(), BattleHex(start, row));
	EXPECT_TRUE(bystander->ableToRetaliate());
}

TEST_F(OpportunityAttackTest, noEnemyStrikesAfterOneThatBinds)
{
	auto * walker = mover("core:pikeman", 1000);
	auto * binder = addStack(BattleSide::DEFENDER, creatureByName("core:dendroidGuard"), BattleHex(start + 1, row), 10);
	auto * other = addStack(BattleSide::DEFENDER, creatureByName("core:angel"), BattleHex(start, row - 1), 1);

	EXPECT_EQ(previewedStrikers(walker), battle::Units{binder});

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_TRUE(other->ableToRetaliate());
}

TEST_F(OpportunityAttackTest, enemiesAfterABinderStillStrikeAUnitThatCanNotBeBound)
{
	auto * walker = mover("core:pikeman", 1000);
	walker->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_IMMUNITY, BonusSource::OTHER, 0, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::BIND))));
	auto * binder = addStack(BattleSide::DEFENDER, creatureByName("core:dendroidGuard"), BattleHex(start + 1, row), 10);
	auto * other = addStack(BattleSide::DEFENDER, creatureByName("core:angel"), BattleHex(start, row - 1), 1);

	EXPECT_EQ(previewedStrikers(walker), (battle::Units{binder, other}));

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_EQ(walker->getPosition(), BattleHex(away, row));
	EXPECT_FALSE(other->ableToRetaliate());
}

TEST_F(OpportunityAttackTest, enemiesAfterABinderStillStrikeAUnitThatResistsAllMagic)
{
	auto * walker = mover("core:pikeman", 1000);
	walker->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::MAGIC_RESISTANCE, BonusSource::OTHER, 100, BonusSourceID()));
	auto * binder = addStack(BattleSide::DEFENDER, creatureByName("core:dendroidGuard"), BattleHex(start + 1, row), 10);
	auto * other = addStack(BattleSide::DEFENDER, creatureByName("core:angel"), BattleHex(start, row - 1), 1);

	EXPECT_EQ(previewedStrikers(walker), (battle::Units{binder, other}));

	ASSERT_TRUE(move(walker, BattleHex(away, row)));

	EXPECT_EQ(walker->getPosition(), BattleHex(away, row));
	EXPECT_FALSE(other->ableToRetaliate());
}
