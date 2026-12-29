/*
 * AttackPossibility.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once
#include "../../lib/battle/CUnitState.h"
#include "../../lib/battle/CombatValue.h"
#include "StackWithBonuses.h"

#define BATTLE_TRACE_LEVEL 0

namespace spells
{
class Mechanics;
}

uint64_t averageDmg(const DamageRange & range);

/// False for a unit of the other side: the callback of a player throws when asked whether it may cast
bool mayAskAboutCasts(const CBattleInfoCallback & state, const PlayerColor & owner);

/// Mechanics of the area shots of a unit with SPELL_LIKE_ATTACK, nullptr for any other unit
std::unique_ptr<spells::Mechanics> areaShotMechanics(const battle::Unit * shooter, const CBattleInfoCallback & state);
/// Units of both sides which a shot at the hex damages besides the unit aimed at, the shooter included
battle::Units unitsInAreaShot(const spells::Mechanics & mechanics, const BattleHex & aim, const CBattleInfoCallback & state);

class DamageCache
{
private:
	std::unordered_map<uint32_t, std::unordered_map<uint32_t, float>> damageCache;
	std::unordered_map<uint32_t, float> unitValues;
	std::map<BattleHex, std::unordered_map<uint32_t, int64_t>> obstacleDamage;
	DamageCache * parent;

	void buildObstacleDamageCache(std::shared_ptr<HypotheticBattle> hb, BattleSide side);

public:
	/// Data of units opposing each side, computed once per cache so that all units use the same data
	BattleSideArray<CombatValueContext> facing;
	/// The AI fights for a human player (quick combat, auto-fight), so attacks are evaluated without
	/// what only computer players and neutrals take into account
	bool fightsForHuman = false;

	DamageCache() : parent(nullptr) {}
	DamageCache(DamageCache * parent) : parent(parent), fightsForHuman(parent->fightsForHuman) {}

	void cacheDamage(const battle::Unit * attacker, const battle::Unit * defender, std::shared_ptr<CBattleInfoCallback> hb);
	int64_t getDamage(const battle::Unit * attacker, const battle::Unit * defender, std::shared_ptr<CBattleInfoCallback> hb);
	int64_t getObstacleDamage(const BattleHex & hex, const battle::Unit * defender);
	int64_t getOriginalDamage(const battle::Unit * attacker, const battle::Unit * defender, std::shared_ptr<CBattleInfoCallback> hb);
    /// Value of a single creature of this unit, as it was when the cache was built
	float getOriginalValue(const battle::Unit * unit) const;
	void buildDamageCache(std::shared_ptr<HypotheticBattle> hb, BattleSide side);
};

/// <summary>
/// Evaluate attack value of one particular attack taking into account various effects like
/// retaliation, 2-hex breath, collateral damage, shooters blocked damage
/// </summary>
class AttackPossibility
{
public:
	BattleHex from; //tile from which we attack
	BattleHex dest; //tile which we attack
	BattleAttackInfo attack;

	std::shared_ptr<battle::CUnitState> attackerState;

	std::vector<std::shared_ptr<battle::CUnitState>> affectedUnits;

	float defenderDamageReduce = 0;
	float effectDamageReduce = 0; // expected loss of the target from the spells cast after the strikes
	float attackerDamageReduce = 0; //usually by counter-attack
	float positionRiskReduce = 0; // later attacks of adjacent enemies from behind or with allies around
	float opportunityDamageReduce = 0; // free strikes of the enemies the unit moves away from
	float collateralDamageReduce = 0; // friendly fire (usually by two-hex attacks)
	int64_t shootersBlockedDmg = 0;
	bool defenderDead = false;
	bool defenderRetaliated = false;
	bool moveFails = false; // a free strike binds or kills the unit, so it never makes this attack
	std::vector<uint32_t> opportunityStrikers; // each spends a retaliation on its free strike

	AttackPossibility(const BattleHex & from, const BattleHex & dest, const BattleAttackInfo & attack_);

	/// An area shot at a hex next to attack.defender, which is one of the units it hits
	bool aimsAtEmptyHex() const { return attack.shooting && !attack.defender->coversPos(dest); }

	float damageDiff() const;
	float attackValue() const;
	float damageDiff(float positiveEffectMultiplier, float negativeEffectMultiplier) const;

	static AttackPossibility evaluate(
		const BattleAttackInfo & attackInfo,
		BattleHex hex,
		DamageCache & damageCache,
		std::shared_ptr<CBattleInfoCallback> state);

	static float calculateDamageReduce(
		const battle::Unit * defender,
		uint64_t damageDealt,
		const DamageCache & damageCache);

	/// positionRiskReduce of a unit that ends the turn where it stands without attacking
	static float riskOfStaying(
		const battle::Unit * unit,
		const DamageCache & damageCache,
		std::shared_ptr<CBattleInfoCallback> state);

private:
	static int64_t evaluateBlockedShootersDmg(
		const BattleAttackInfo & attackInfo,
		BattleHex hex,
		DamageCache & damageCache,
		std::shared_ptr<CBattleInfoCallback> state);
};
