/*
 * BattleAttackInfo.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "BattleHex.h"

namespace battle
{
	class Unit;
	class CUnitState;
}

class MetaString;

/// Extra damage of a melee attack that depends on where the attacker and its allies stand
struct DLL_LINKAGE AttackPositionBonus
{
	static constexpr int BACKSTAB_PERCENT = 25;
	static constexpr int FLANKING_PERCENT_PER_UNIT = 10;
	static constexpr int FLANKING_PERCENT_MAX = 30;
	/// how much of each bonus a target loses once it has taken the Defend action
	static constexpr int DEFENDING_REDUCTION_PERCENT = 50;

	int backstabPercent = 0;
	int flankingPercent = 0;

	int totalPercent() const { return backstabPercent + flankingPercent; }
	/// applies what the attacker adds and a defending target takes away; an immune target takes no bonus
	void applyUnitBonuses(const battle::Unit & attacker, const battle::Unit & defender);
	/// appends one sentence for each bonus that applies, nothing if neither does
	void addText(MetaString & text) const;
};

struct DLL_LINKAGE BattleAttackInfo
{
	const battle::Unit * attacker;
	const battle::Unit * defender;
	const battle::Unit * mainTarget = nullptr; ///< unit the attack is aimed at; nullptr counts as the defender

	BattleHex attackerPos;
	BattleHex defenderPos;

	int chargeDistance = 0;
	bool shooting      = false;
	bool luckyStrike   = false;
	bool unluckyStrike = false;
	bool deathBlow     = false;
	bool doubleDamage  = false;
	bool spellDoubleDamage = false;
	bool retaliation   = false;

	BattleAttackInfo(const battle::Unit * Attacker, const battle::Unit * Defender, int chargeDistance, bool Shooting);
	BattleAttackInfo reverse() const;
};
