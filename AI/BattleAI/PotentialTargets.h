/*
 * PotentialTargets.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once
#include "AttackPossibility.h"

bool hasWorkingTowers(const CBattleInfoCallback & battle);
/// Town defenders stay behind the walls while a tower works and the attackers have a unit without ranged attack.
/// Those of a computer player which are inside standing walls stay there without towers too,
/// while the units without ranged attack are two thirds of the attacker's army or more
bool mustStayInsideWalls(const CBattleInfoCallback & battle, const battle::Unit & unit, bool forHuman);

class PotentialTargets
{
public:
	std::vector<AttackPossibility> possibleAttacks;
	battle::Units unreachableEnemies;

	PotentialTargets(){};
	PotentialTargets(
		const battle::Unit * attacker,
		DamageCache & damageCache,
		std::shared_ptr<HypotheticBattle> hb);

	const AttackPossibility & bestAction() const;
	int64_t bestActionValue() const;
};
