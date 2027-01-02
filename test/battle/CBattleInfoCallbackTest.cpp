/*
 * CBattleInfoCallbackTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../../lib/battle/CBattleInfoCallback.h"
#include "../../lib/battle/CObstacleInstance.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/battle/CUnitState.h"
#include "../../lib/battle/actions/AutomaticActions.h"
#include "../../lib/callback/CBattleCallback.h"
#include "../../lib/GameLibrary.h"

#include <vcmi/scripting/Service.h>

#include <vstd/RNG.h>

#include "mock/mock_BonusBearer.h"
#include "mock/mock_battle_IBattleState.h"
#include "mock/mock_battle_Unit.h"
#include "mock/mock_scripting_Pool.h"
#include "mock/mock_Environment.h"

using namespace battle;
using namespace testing;

class UnitFake : public UnitMock
{
private:
	std::shared_ptr<CUnitState> state;

public:
	UnitFake()
	{
		state.reset(new CUnitStateDetached(this, this));
	}

	void addNewBonus(const std::shared_ptr<Bonus> & b)
	{
		bonusFake.addNewBonus(b);
	}

	void addCreatureAbility(BonusType bonusType)
	{
		addNewBonus(
			std::make_shared<Bonus>(
				BonusDuration::PERMANENT,
				bonusType,
				BonusSource::CREATURE_ABILITY,
				0,
				CreatureID(0)));
	}

	void makeAlive()
	{
		EXPECT_CALL(*this, alive()).WillRepeatedly(Return(true));
		EXPECT_CALL(*this, isValidTarget(_)).WillRepeatedly(Return(true));
	}

	void makeDead()
	{
		EXPECT_CALL(*this, alive()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, isGhost()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, isValidTarget(_)).WillRepeatedly(Return(false));
	}

	void setupPoisition(BattleHex pos)
	{
		EXPECT_CALL(*this, getPosition()).WillRepeatedly(Return(pos));
	}

	void makeDoubleWide()
	{
		EXPECT_CALL(*this, doubleWide()).WillRepeatedly(Return(true));
	}

	void makeWarMachine()
	{
		addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SIEGE_WEAPON, BonusSource::CREATURE_ABILITY, 1, BonusSourceID()));
	}

	bool isHypnotized() const override
	{
		return hasBonusOfType(BonusType::HYPNOTIZED);
	}

	bool isInvincible() const override
	{
		return hasBonusOfType(BonusType::INVINCIBLE);
	}

	void redirectBonusesToFake()
	{
		ON_CALL(*this, getAllBonuses(_, _)).WillByDefault(Invoke(&bonusFake, &BonusBearerMock::getAllBonuses));
		ON_CALL(*this, getTreeVersion()).WillByDefault(Invoke(&bonusFake, &BonusBearerMock::getTreeVersion));
	}

	void expectAnyBonusSystemCall()
	{
		EXPECT_CALL(*this, getAllBonuses(_, _)).Times(AtLeast(0));
		EXPECT_CALL(*this, getTreeVersion()).Times(AtLeast(0));
	}

	void setDefaultExpectations()
	{
		EXPECT_CALL(*this, unitSlot()).WillRepeatedly(Return(SlotID(0)));
		EXPECT_CALL(*this, creatureIndex()).WillRepeatedly(Return(0));
	}

	void setDefaultState()
	{
		EXPECT_CALL(*this, isClone()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, isCaster()).WillRepeatedly(Return(false));
		EXPECT_CALL(*this, acquireState()).WillRepeatedly(Return(state));
	}
private:
	BonusBearerMock bonusFake;
};

class UnitsFake
{
public:
	std::vector<std::shared_ptr<UnitFake>> allUnits;

	UnitFake & add(BattleSide side)
	{
		auto * unit = new UnitFake();
		EXPECT_CALL(*unit, unitSide()).WillRepeatedly(Return(side));
		unit->setDefaultExpectations();

		allUnits.emplace_back(unit);
		return *allUnits.back().get();
	}

	Units getUnitsIf(UnitFilter predicate) const
	{
		Units ret;

		for(auto & unit : allUnits)
		{
			if(predicate(unit.get()))
				ret.push_back(unit.get());
		}
		return ret;
	}

	void setDefaultBonusExpectations()
	{
		for(auto & unit : allUnits)
		{
			unit->redirectBonusesToFake();
			unit->expectAnyBonusSystemCall();
		}
	}
};

class CBattleInfoCallbackTest : public Test
{
public:
	class TestSubject : public CBattleInfoCallback
	{
	public:

		const IBattleInfo * battle = nullptr;
		scripting::Pool * pool;

		TestSubject(scripting::Pool * p)
			: CBattleInfoCallback(),
			pool(p)
		{
		}

		const IBattleInfo * getBattle() const override
		{
			return battle;
		}

		std::optional<PlayerColor> getPlayerID() const override
		{
			return std::nullopt;
		}
	};

	StrictMock<scripting::PoolMock> pool;

	TestSubject subject;

	BattleStateMock battleMock;
	UnitsFake unitsFake;

	CBattleInfoCallbackTest()
		: pool(),
		subject(&pool)
	{

	}

	void startBattle()
	{
		subject.battle = &battleMock;
	}

	void redirectUnitsToFake()
	{
		ON_CALL(battleMock, getUnitsIf(_)).WillByDefault(Invoke(&unitsFake, &UnitsFake::getUnitsIf));
	}

	/// Lets the battle run action type scripts, which collecting the options of a unit does
	void enableScripts()
	{
		scriptPool = LIBRARY->scripts()->createPoolInstance(&scriptEnvironment);
		ON_CALL(battleMock, getScriptContextPool()).WillByDefault(ReturnRef(*scriptPool));
	}

private:
	NiceMock<EnvironmentMock> scriptEnvironment;
	std::unique_ptr<scripting::Pool> scriptPool;
};

class AttackableHexesTest : public CBattleInfoCallbackTest
{
public:
	UnitFake & addRegularMelee(BattleHex hex, BattleSide side)
	{
		auto & unit = unitsFake.add(side);

		unit.makeAlive();
		unit.setDefaultState();
		unit.setupPoisition(hex);
		unit.redirectBonusesToFake();

		return unit;
	}

	UnitFake & addCerberi(BattleHex hex, BattleSide side)
	{
		auto & unit = addRegularMelee(hex, side);

		unit.addCreatureAbility(BonusType::THREE_HEADED_ATTACK);
		unit.makeDoubleWide();

		return unit;
	}

	UnitFake & addDragon(BattleHex hex, BattleSide side)
	{
		auto & unit = addRegularMelee(hex, side);

		unit.addCreatureAbility(BonusType::TWO_HEX_ATTACK_BREATH);
		unit.makeDoubleWide();

		return unit;
	}

	/// Berserk shooter with Steel Elves ability: shoots freely while blocked, but only in melee at adjacent units
	UnitFake & addBerserkElves(BattleHex hex, BattleSide side)
	{
		auto & unit = addRegularMelee(hex, side);
		unit.addCreatureAbility(BonusType::ATTACKS_NEAREST_CREATURE);
		unit.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::FREE_SHOOTING, BonusSource::CREATURE_ABILITY, 0, BonusSourceID(), BonusCustomSubtype::freeShootingExceptAdjacent));
		EXPECT_CALL(unit, canShoot()).WillRepeatedly(Return(true));
		EXPECT_CALL(unit, canShootBlocked()).WillRepeatedly(Return(true));
		EXPECT_CALL(unit, unitType()).WillRepeatedly(Return(CreatureID(CreatureID::ARCHER).toCreature()));
		return unit;
	}

	UnitFake & addLongWeaponUnit(BattleHex hex, BattleSide side)
	{
		auto & unit = addRegularMelee(hex, side);
		unit.addCreatureAbility(BonusType::LONG_WEAPON);
		return unit;
	}

	UnitFake & addLongWeaponDoubleWide(BattleHex hex, BattleSide side)
	{
		auto & unit = addLongWeaponUnit(hex, side);
		unit.makeDoubleWide();
		return unit;
	}

	Units getAttackedUnits(UnitFake & attacker, UnitFake & defender, BattleHex defenderHex)
	{
		startBattle();
		redirectUnitsToFake();
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::ATTACKER))).WillRepeatedly(Return(PlayerColor(0)));
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::DEFENDER))).WillRepeatedly(Return(PlayerColor(1)));

		return subject.getAttackedBattleUnits(
			&attacker, &defender,
			defenderHex, false,
			attacker.getPosition(),
			defender.getPosition());
	}
};

///// getAttackableHexes tests

TEST_F(AttackableHexesTest, getAttackableHexes_SingleWideAttacker_SingleWideDefender)
{
	UnitFake & attacker = addRegularMelee(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		89,
		91,
		106,
		107
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, getAttackableHexes_SingleWideAttacker_DoubleWideDefender)
{
	UnitFake & attacker = addRegularMelee(60, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		74,
		89,
		92,
		106,
		107,
		108
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, getAttackableHexes_DoubleWideAttacker_SingleWideDefender)
{
	UnitFake & attacker = addDragon(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		74,
		89,
		92,
		106,
		107,
		108
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, getAttackableHexes_DoubleWideAttacker_DoubleWideDefender)
{
	UnitFake & attacker = addDragon(60, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(90, BattleSide::DEFENDER);

	static const BattleHexArray expectedDef =
	{
		72,
		73,
		74,
		75,
		89,
		93,
		106,
		107,
		108,
		109
	};

	auto attackable = defender.getAttackableHexes(&attacker);
	attackable.sort([](const auto & l, const auto & r) { return l < r; });
	EXPECT_EQ(expectedDef, attackable);
}

TEST_F(AttackableHexesTest, LongWeaponCanAttackWithOneEmptyHexGap)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_EQ(subject.findAttackPosition(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT, true), attacker.getPosition());
	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, AdjacentAttackPositionIgnoresLongWeapon)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();

	const BattleHex adjacentAttackHex = defender.getPosition().cloneInDirection(BattleHex::LEFT);
	EXPECT_EQ(subject.fromWhichHexAttack(&attacker, defender.getPosition(), BattleHex::LEFT), adjacentAttackHex);
}

TEST_F(AttackableHexesTest, LongWeaponRequiresEmptyMiddleHex)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	const BattleHex middleHex = attacker.getPosition().cloneInDirection(BattleHex::RIGHT);
	UnitFake & blocker = addRegularMelee(middleHex, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(middleHex.cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	(void)blocker;

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_FALSE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponCanAttackOverCorpseInMiddleHex)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	const BattleHex middleHex = attacker.getPosition().cloneInDirection(BattleHex::RIGHT);
	UnitFake & corpse = addRegularMelee(middleHex, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(middleHex.cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	corpse.makeDead();

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, DoubleWideCanStepOffStoppingObstacleAndAttack)
{
	UnitFake & attacker = addRegularMelee(60, BattleSide::ATTACKER);
	attacker.makeDoubleWide();
	const BattleHex fromHex = attacker.getPosition().cloneInDirection(BattleHex::RIGHT);
	UnitFake & defender = addRegularMelee(fromHex.cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	auto trap = std::make_shared<SpellCreatedObstacle>();
	trap->obstacleType = CObstacleInstance::SPELL_CREATED;
	trap->trap = true;
	trap->customSize.insert(attacker.getPosition());

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList{trap}));

	BattleHexArray availableHexes;
	availableHexes.insert(fromHex);

	// rear hex ends on the obstacle the unit already stands on, which does not stop it
	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));

	trap->customSize.clear();
	trap->customSize.insert(fromHex);
	EXPECT_FALSE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponDoubleWideCanAttackWithOneEmptyHexGap)
{
	UnitFake & attacker = addLongWeaponDoubleWide(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	BattleHexArray availableHexes;
	availableHexes.insert(attacker.getPosition());

	EXPECT_EQ(subject.findAttackPosition(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT, true), attacker.getPosition());
	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponDoubleWideFallsBackToAdjacentReachableHexWhenLongHexIsUnavailable)
{
	UnitFake & attacker = addLongWeaponDoubleWide(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	startBattle();
	redirectUnitsToFake();
	ON_CALL(battleMock, getAllObstacles()).WillByDefault(Return(IBattleInfo::ObstacleCList()));

	const BattleHex expectedAttackHex = defender.getPosition().cloneInDirection(BattleHex::LEFT);
	BattleHexArray availableHexes;
	availableHexes.insert(expectedAttackHex);

	EXPECT_EQ(subject.findAttackPosition(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT, true), BattleHex::INVALID);
	EXPECT_EQ(subject.findAttackPosition(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT, false), expectedAttackHex);
	EXPECT_TRUE(subject.battleCanAttackHex(availableHexes, &attacker, defender.getPosition(), BattleHex::LEFT));
}

TEST_F(AttackableHexesTest, LongWeaponSingleWideInvalidDirectionReturnsInvalidHex)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);

	startBattle();
	redirectUnitsToFake();

	EXPECT_NO_THROW(
	{
		const BattleHex attackFrom = subject.fromWhichHexAttack(&attacker, BattleHex(0), BattleHex::LEFT);
		EXPECT_EQ(attackFrom, BattleHex::INVALID);
	});
}

TEST_F(AttackableHexesTest, LongWeaponSingleWideGetAttackedUnitsFromGapThrows)
{
	UnitFake & attacker = addLongWeaponUnit(60, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);

	EXPECT_THROW(getAttackedUnits(attacker, defender, defender.getPosition()), std::runtime_error);
}

//// CERBERI 3-HEADED ATTACKS

TEST_F(AttackableHexesTest, CerberiAttackerRight)
{
	//    #
	// X A D
	//    #
	UnitFake & attacker = addCerberi(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerTopRight)
{
	//  # D
	// X A #
	//
	UnitFake & attacker = addCerberi(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerTopMiddle)
{
	// # D #
	//  X A
	//
	UnitFake & attacker = addCerberi(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.getPosition().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerTopLeft)
{
	//  D #
	// # X A
	//
	UnitFake & attacker = addCerberi(40, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

TEST_F(AttackableHexesTest, CerberiAttackerLeft)
{
	//  #
	// D X A
	//  #
	UnitFake & attacker = addCerberi(40, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);
	UnitFake & right = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);
	UnitFake & left = addRegularMelee(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &right));
	EXPECT_TRUE(vstd::contains(attacked, &left));
}

//// DRAGON BREATH AS ATTACKER

TEST_F(AttackableHexesTest, DragonRightRegular_RightHorithontalBreath)
{
	// X A D #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addRegularMelee(36, BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(37, BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonBottomRightHead_BottomRightBreathFromHead)
{
	// X A
	//    D X		target D
	//     #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonVerticalDownHead_VerticalDownBreathFromHead)
{
	// X A
	//  D X		target D
	//     #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonVerticalDownHead_VerticalRightBreathFromHead)
{
	// X A
	//  D X		target X
	//     #
	UnitFake & attacker = addDragon(35, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonVerticalDownBack_VerticalDownBreath)
{
	//  X A
	// D X		target X
	//  #
	UnitFake & attacker = addDragon(37, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonDragonHeadBottomRight_BottomRightBreathFromHead)
{
	//  X A
	// D X		target D
	//  #
	UnitFake & attacker = addDragon(37, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonLeftBottomDragonBackToBack_LeftBottomBreathFromBackHex)
{
	//    X A
	// D X		target X
	//  #
	UnitFake & attacker = addDragon(8, BattleSide::ATTACKER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT).cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::DEFENDER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

//// DRAGON BREATH AS DEFENDER

TEST_F(AttackableHexesTest, DragonDragonVerticalDownHeadReverse_VerticalDownBreathFromHead)
{
	//   A X
	//  X D		target D
	// #
	UnitFake & attacker = addDragon(36, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(attacker.getPosition().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::ATTACKER);
	UnitFake & next = addRegularMelee(defender.occupiedHex().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::ATTACKER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonVerticalDownDragonBackReverse_VerticalDownBreath)
{
	// A X
	//  X D		target X
	//   #
	UnitFake & attacker = addDragon(36, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::ATTACKER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::ATTACKER);

	auto attacked = getAttackedUnits(attacker, defender, defender.occupiedHex());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DragonRightBottomDragonHeadReverse_RightBottomBreathFromHeadHex)
{
	// A X
	//  X D		target D
	UnitFake & attacker = addDragon(36, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(attacker.occupiedHex().cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::ATTACKER);
	UnitFake & next = addRegularMelee(defender.getPosition().cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::ATTACKER);

	auto attacked = getAttackedUnits(attacker, defender, defender.getPosition());

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, DefenderPositionOverride_BreathCountsHypoteticDefenderPosition)
{
	// # N
	//  X D		target D
	//   A X
	UnitFake & attacker = addDragon(35, BattleSide::DEFENDER);
	UnitFake & defender = addDragon(8, BattleSide::ATTACKER);
	UnitFake & next = addDragon(1, BattleSide::ATTACKER);

	startBattle();
	redirectUnitsToFake();

	auto attacked = subject.getAttackedBattleUnits(
		&attacker,
		&defender,
		19,
		false,
		attacker.getPosition(),
		19);

	EXPECT_TRUE(vstd::contains(attacked, &next));
}

TEST_F(AttackableHexesTest, BerserkShooterAttacksAdjacentUnitItCanNotShootInMelee)
{
	UnitFake & shooter = addBerserkElves(60, BattleSide::ATTACKER);
	UnitFake & neighbour = addRegularMelee(61, BattleSide::DEFENDER);
	UnitFake & distant = addRegularMelee(100, BattleSide::DEFENDER);
	EXPECT_CALL(shooter, unitId()).WillRepeatedly(Return(1));
	EXPECT_CALL(neighbour, unitId()).WillRepeatedly(Return(2));
	EXPECT_CALL(distant, unitId()).WillRepeatedly(Return(3));

	startBattle();
	enableScripts();
	redirectUnitsToFake();
	EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::ATTACKER))).WillRepeatedly(Return(PlayerColor(0)));
	EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::DEFENDER))).WillRepeatedly(Return(PlayerColor(1)));

	const BattleAction action = AutomaticActions::chooseBerserkAction(subject, shooter);
	EXPECT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
	EXPECT_EQ(action.getTarget(&subject).back().hexValue, neighbour.getPosition());
}

TEST_F(AttackableHexesTest, BerserkShooterShootsNearestAlly)
{
	UnitFake & shooter = addBerserkElves(60, BattleSide::ATTACKER);
	UnitFake & ally = addRegularMelee(63, BattleSide::ATTACKER);
	UnitFake & enemy = addRegularMelee(100, BattleSide::DEFENDER);
	EXPECT_CALL(shooter, unitId()).WillRepeatedly(Return(1));
	EXPECT_CALL(ally, unitId()).WillRepeatedly(Return(2));
	EXPECT_CALL(enemy, unitId()).WillRepeatedly(Return(3));

	startBattle();
	enableScripts();
	redirectUnitsToFake();
	EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::ATTACKER))).WillRepeatedly(Return(PlayerColor(0)));
	EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::DEFENDER))).WillRepeatedly(Return(PlayerColor(1)));

	const BattleAction action = AutomaticActions::chooseBerserkAction(subject, shooter);
	EXPECT_EQ(action.actionType, BattleActionID::RANGED_ATTACK);
	EXPECT_EQ(action.getTarget(&subject).back().unitValue, &ally);
}

class BattleFinishedTest : public CBattleInfoCallbackTest
{
public:
	void expectBattleNotFinished()
	{
		auto ret = subject.battleIsFinished();
		EXPECT_FALSE(ret);
	}

	void expectBattleDraw()
	{
		auto ret = subject.battleIsFinished();

		EXPECT_TRUE(ret);
		EXPECT_EQ(*ret, BattleSide::NONE);
	}

	void expectBattleWinner(BattleSide side)
	{
		auto ret = subject.battleIsFinished();

		EXPECT_TRUE(ret);
		EXPECT_EQ(*ret, side);
	}

	void expectBattleLooser(BattleSide side)
	{
		auto ret = subject.battleIsFinished();

		EXPECT_TRUE(ret);
		EXPECT_NE(*ret, side);
	}

	void setDefaultExpectations()
	{
		redirectUnitsToFake();
		unitsFake.setDefaultBonusExpectations();
		EXPECT_CALL(battleMock, getUnitsIf(_)).Times(1);
	}
};

TEST_F(BattleFinishedTest, NoBattleThrows)
{
	EXPECT_THROW(subject.battleIsFinished(), std::logic_error);
}

TEST_F(BattleFinishedTest, EmptyBattleIsDraw)
{
	setDefaultExpectations();
	startBattle();
	expectBattleDraw();
}

TEST_F(BattleFinishedTest, LastAliveUnitWins)
{
	UnitFake & unit = unitsFake.add(BattleSide::DEFENDER);
	unit.makeAlive();
	unit.setDefaultState();

	setDefaultExpectations();
	startBattle();
	expectBattleWinner(BattleSide::DEFENDER);
}

TEST_F(BattleFinishedTest, TwoUnitsContinueFight)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	unit1.makeAlive();

	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	unit2.makeAlive();

	setDefaultExpectations();
	startBattle();

	expectBattleNotFinished();
}

TEST_F(BattleFinishedTest, LastWarMachineNotWins)
{
	UnitFake & unit = unitsFake.add(BattleSide::ATTACKER);
	unit.makeAlive();
	unit.makeWarMachine();
	unit.setDefaultState();

	setDefaultExpectations();
	startBattle();

	expectBattleLooser(BattleSide::ATTACKER);
}

TEST_F(BattleFinishedTest, LastWarMachineLoose)
{
	try
	{
		UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
		unit1.makeAlive();
		unit1.setDefaultState();

		UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
		unit2.makeAlive();
		unit2.makeWarMachine();
		unit2.setDefaultState();

		setDefaultExpectations();
		startBattle();

		expectBattleWinner(BattleSide::ATTACKER);
	}
	catch(const std::exception & e)
	{
		logGlobal->error(e.what());
	}
}

class BattleMatchOwnerTest : public CBattleInfoCallbackTest
{
public:
	void setDefaultExpectations()
	{
		redirectUnitsToFake();
		unitsFake.setDefaultBonusExpectations();

		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::ATTACKER))).WillRepeatedly(Return(PlayerColor(0)));
		EXPECT_CALL(battleMock, getSidePlayer(Eq(BattleSide::DEFENDER))).WillRepeatedly(Return(PlayerColor(1)));
	}
};

TEST_F(BattleMatchOwnerTest, normalToSelf)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit1, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit1, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToSelf)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit1, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit1, false));
}

TEST_F(BattleMatchOwnerTest, normalToNormalAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToNormalAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, normalToHypnotizedAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToHypnotizedAlly)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}


TEST_F(BattleMatchOwnerTest, normalToNormalEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToNormalEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, normalToHypnotizedEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST_F(BattleMatchOwnerTest, hypnotizedToHypnotizedEnemy)
{
	UnitFake & unit1 = unitsFake.add(BattleSide::ATTACKER);
	EXPECT_CALL(unit1, unitId()).WillRepeatedly(Return(42));
	unit1.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	UnitFake & unit2 = unitsFake.add(BattleSide::DEFENDER);
	EXPECT_CALL(unit2, unitId()).WillRepeatedly(Return(4242));
	unit2.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HYPNOTIZED, BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	setDefaultExpectations();

	startBattle();

	EXPECT_TRUE(subject.battleMatchOwner(&unit1, &unit2, true));
	EXPECT_FALSE(subject.battleMatchOwner(&unit1, &unit2, false));
}

TEST(CBattleCallbackTest, playerNotTakingPartWatchesBattleAsSpectator)
{
	NiceMock<BattleStateMock> battle;
	ON_CALL(battle, getBattleID()).WillByDefault(Return(BattleID(0)));
	ON_CALL(battle, getSidePlayer(BattleSide::ATTACKER)).WillByDefault(Return(PlayerColor(0)));
	ON_CALL(battle, getSidePlayer(BattleSide::DEFENDER)).WillByDefault(Return(PlayerColor(1)));

	CBattleCallback participant(PlayerColor(1), nullptr);
	participant.onBattleStarted(&battle);
	EXPECT_EQ(participant.getBattle(BattleID(0))->battleGetMySide(), BattleSide::DEFENDER);

	CBattleCallback watcher(PlayerColor(2), nullptr);
	watcher.onBattleStarted(&battle);
	EXPECT_EQ(watcher.getBattle(BattleID(0))->battleGetMySide(), BattleSide::ALL_KNOWING);
}

class PositionBonusTest : public AttackableHexesTest
{
public:
	const BattleHex center = BattleHex(8, 5);

	UnitFake & addUnit(BattleHex hex, BattleSide side)
	{
		UnitFake & unit = addRegularMelee(hex, side);
		EXPECT_CALL(unit, unitId()).WillRepeatedly(Return(unitsFake.allUnits.size()));
		unit.expectAnyBonusSystemCall();
		return unit;
	}

	void start()
	{
		startBattle();
		redirectUnitsToFake();
		EXPECT_CALL(battleMock, getSidePlayer(BattleSide::ATTACKER)).WillRepeatedly(Return(PlayerColor(0)));
		EXPECT_CALL(battleMock, getSidePlayer(BattleSide::DEFENDER)).WillRepeatedly(Return(PlayerColor(1)));
	}

	AttackPositionBonus bonusOf(const UnitFake & attacker, const UnitFake & defender)
	{
		return subject.battleGetPositionBonus(BattleAttackInfo(&attacker, &defender, 0, false));
	}
};

TEST_F(PositionBonusTest, backstabComesFromTheSideTheDefenderCameFrom)
{
	UnitFake & defender = addUnit(center, BattleSide::DEFENDER);
	start();

	for(auto direction : {BattleHex::RIGHT, BattleHex::TOP_RIGHT, BattleHex::BOTTOM_RIGHT})
	{
		UnitFake & attacker = addUnit(center.cloneInDirection(direction), BattleSide::ATTACKER);
		EXPECT_EQ(bonusOf(attacker, defender).backstabPercent, 25) << direction;
		unitsFake.allUnits.pop_back();
	}

	for(auto direction : {BattleHex::LEFT, BattleHex::TOP_LEFT, BattleHex::BOTTOM_LEFT})
	{
		UnitFake & attacker = addUnit(center.cloneInDirection(direction), BattleSide::ATTACKER);
		EXPECT_EQ(bonusOf(attacker, defender).backstabPercent, 0) << direction;
		unitsFake.allUnits.pop_back();
	}
}

TEST_F(PositionBonusTest, backOfAnAttackingSideUnitIsOnTheLeft)
{
	UnitFake & defender = addUnit(center, BattleSide::ATTACKER);
	UnitFake & behind = addUnit(center.cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);
	start();

	EXPECT_EQ(bonusOf(behind, defender).backstabPercent, 25);
}

TEST_F(PositionBonusTest, twoHexDefenderIsNotBackstabbedFromItsFlank)
{
	// an attacking side unit faces right, so its second hex is on the left of its head
	UnitFake & defender = addUnit(center, BattleSide::ATTACKER);
	defender.makeDoubleWide();
	const BattleHex tail = center.cloneInDirection(BattleHex::LEFT);

	UnitFake & behind = addUnit(tail.cloneInDirection(BattleHex::LEFT), BattleSide::DEFENDER);
	start();
	EXPECT_EQ(bonusOf(behind, defender).backstabPercent, 25);

	// touches both halves: behind the head, but in front of the second hex
	UnitFake & above = addUnit(center.cloneInDirection(BattleHex::TOP_LEFT), BattleSide::DEFENDER);
	EXPECT_EQ(bonusOf(above, defender).backstabPercent, 0);
}

TEST_F(PositionBonusTest, noBackstabOnlyWhenTheBackIsAgainstTheEdge)
{
	start();

	for(const BattleSide side : {BattleSide::ATTACKER, BattleSide::DEFENDER})
	{
		const bool facesRight = side == BattleSide::ATTACKER;
		const auto back = facesRight
			? std::array{BattleHex::LEFT, BattleHex::TOP_LEFT, BattleHex::BOTTOM_LEFT}
			: std::array{BattleHex::RIGHT, BattleHex::TOP_RIGHT, BattleHex::BOTTOM_RIGHT};

		// both row parities: which diagonals stay in the same column depends on the row
		for(const int row : {4, 5})
		{
			for(const int column : {1, 2, GameConstants::BFIELD_WIDTH - 3, GameConstants::BFIELD_WIDTH - 2})
			{
				// at the other side's edge the back is toward the open field
				const bool backToTheEdge = column == (facesRight ? 1 : GameConstants::BFIELD_WIDTH - 2);
				UnitFake & defender = addUnit(BattleHex(column, row), side);

				for(const auto direction : back)
				{
					const BattleHex from = BattleHex(column, row).cloneInDirection(direction, false);
					if(!from.isAvailable())
						continue;

					UnitFake & attacker = addUnit(from, facesRight ? BattleSide::DEFENDER : BattleSide::ATTACKER);
					EXPECT_EQ(bonusOf(attacker, defender).backstabPercent, backToTheEdge ? 0 : 25)
						<< "column " << column << ", row " << row << ", direction " << direction;
					unitsFake.allUnits.pop_back();
				}

				unitsFake.allUnits.pop_back();
			}
		}
	}
}

TEST_F(PositionBonusTest, twoHexUnitWithItsTailAtItsOwnEdgeIsNotBackstabbed)
{
	// an attacking side unit faces right, so its second hex is on the left of its head
	UnitFake & defender = addUnit(BattleHex(2, 4), BattleSide::ATTACKER);
	defender.makeDoubleWide();
	UnitFake & behind = addUnit(BattleHex(1, 3), BattleSide::DEFENDER);
	[[maybe_unused]] UnitFake & ally = addUnit(BattleHex(3, 4), BattleSide::DEFENDER);
	start();

	EXPECT_EQ(bonusOf(behind, defender).backstabPercent, 0);
	EXPECT_EQ(bonusOf(behind, defender).flankingPercent, 10) << "flanking still applies at the edge";
}

TEST_F(PositionBonusTest, flankingCountsOtherAlliesNextToTheTargetUpToTheLimit)
{
	UnitFake & defender = addUnit(center, BattleSide::DEFENDER);
	UnitFake & attacker = addUnit(center.cloneInDirection(BattleHex::LEFT), BattleSide::ATTACKER);
	start();
	EXPECT_EQ(bonusOf(attacker, defender).flankingPercent, 0);

	addUnit(center.cloneInDirection(BattleHex::TOP_LEFT), BattleSide::ATTACKER);
	EXPECT_EQ(bonusOf(attacker, defender).flankingPercent, 10);

	// neither an enemy of the attacker, nor a war machine, nor a stack two hexes away counts
	addUnit(center.cloneInDirection(BattleHex::TOP_RIGHT), BattleSide::DEFENDER);
	addUnit(center.cloneInDirection(BattleHex::BOTTOM_LEFT), BattleSide::ATTACKER).makeWarMachine();
	addUnit(center.cloneInDirection(BattleHex::LEFT).cloneInDirection(BattleHex::LEFT), BattleSide::ATTACKER);
	EXPECT_EQ(bonusOf(attacker, defender).flankingPercent, 10);

	addUnit(center.cloneInDirection(BattleHex::BOTTOM_RIGHT), BattleSide::ATTACKER);
	addUnit(center.cloneInDirection(BattleHex::RIGHT), BattleSide::ATTACKER);
	EXPECT_EQ(bonusOf(attacker, defender).flankingPercent, 30);
}

TEST_F(PositionBonusTest, noBonusForShotsRetaliationsOrAttacksFromADistance)
{
	UnitFake & defender = addUnit(center, BattleSide::DEFENDER);
	UnitFake & attacker = addUnit(center.cloneInDirection(BattleHex::RIGHT), BattleSide::ATTACKER);
	addUnit(center.cloneInDirection(BattleHex::TOP_LEFT), BattleSide::ATTACKER);
	UnitFake & distant = addUnit(center.cloneInDirection(BattleHex::RIGHT).cloneInDirection(BattleHex::RIGHT), BattleSide::ATTACKER);
	start();

	EXPECT_EQ(bonusOf(attacker, defender).totalPercent(), 35);
	EXPECT_EQ(subject.battleGetPositionBonus(BattleAttackInfo(&attacker, &defender, 0, true)).totalPercent(), 0);
	EXPECT_EQ(subject.battleGetPositionBonus(BattleAttackInfo(&defender, &attacker, 0, false).reverse()).totalPercent(), 0);
	EXPECT_EQ(bonusOf(distant, defender).totalPercent(), 0);
}

TEST_F(PositionBonusTest, attackerRaisesBothBonusesWithFlankingDamagePercentage)
{
	UnitFake & defender = addUnit(center, BattleSide::DEFENDER);
	UnitFake & attacker = addUnit(center.cloneInDirection(BattleHex::RIGHT), BattleSide::ATTACKER);
	addUnit(center.cloneInDirection(BattleHex::TOP_LEFT), BattleSide::ATTACKER);
	attacker.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::FLANKING_DAMAGE_PERCENTAGE, BonusSource::HERO_SPECIAL, 100, BonusSourceID()));
	start();

	EXPECT_EQ(bonusOf(attacker, defender).backstabPercent, 50);
	EXPECT_EQ(bonusOf(attacker, defender).flankingPercent, 20);
}

TEST_F(PositionBonusTest, targetImmuneToFlankingGivesNoBonus)
{
	UnitFake & defender = addUnit(center, BattleSide::DEFENDER);
	defender.addCreatureAbility(BonusType::FLANKING_IMMUNITY);
	UnitFake & attacker = addUnit(center.cloneInDirection(BattleHex::RIGHT), BattleSide::ATTACKER);
	addUnit(center.cloneInDirection(BattleHex::TOP_LEFT), BattleSide::ATTACKER);
	start();

	EXPECT_EQ(bonusOf(attacker, defender).totalPercent(), 0);
}

TEST_F(PositionBonusTest, targetThatStrikesFirstIsNotBackstabbedButIsFlanked)
{
	UnitFake & defender = addUnit(center, BattleSide::DEFENDER);
	defender.addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::FIRST_STRIKE, BonusSource::CREATURE_ABILITY, 0, BonusSourceID(), BonusCustomSubtype::damageTypeMelee));
	UnitFake & attacker = addUnit(center.cloneInDirection(BattleHex::RIGHT), BattleSide::ATTACKER);
	addUnit(center.cloneInDirection(BattleHex::TOP_LEFT), BattleSide::ATTACKER);
	start();

	EXPECT_EQ(bonusOf(attacker, defender).backstabPercent, 0);
	EXPECT_EQ(bonusOf(attacker, defender).flankingPercent, 10);
}

TEST_F(PositionBonusTest, defendingTargetKeepsOnlyHalfOfEachBonus)
{
	UnitFake & defender = addUnit(center, BattleSide::DEFENDER);
	defender.addCreatureAbility(BonusType::UNIT_DEFENDING);
	UnitFake & attacker = addUnit(center.cloneInDirection(BattleHex::RIGHT), BattleSide::ATTACKER);
	addUnit(center.cloneInDirection(BattleHex::TOP_LEFT), BattleSide::ATTACKER);
	start();

	EXPECT_EQ(bonusOf(attacker, defender).backstabPercent, 12);
	EXPECT_EQ(bonusOf(attacker, defender).flankingPercent, 5);
}
