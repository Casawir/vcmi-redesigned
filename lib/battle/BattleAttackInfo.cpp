/*
 * BattleAttackInfo.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleAttackInfo.h"
#include "CUnitState.h"
#include "../texts/MetaString.h"

BattleAttackInfo::BattleAttackInfo(const battle::Unit * Attacker, const battle::Unit * Defender, int chargeDistance, bool Shooting)
	: attacker(Attacker),
	defender(Defender),
	shooting(Shooting),
	attackerPos(BattleHex::INVALID),
	defenderPos(BattleHex::INVALID),
	chargeDistance(chargeDistance)
{}

BattleAttackInfo BattleAttackInfo::reverse() const
{
	BattleAttackInfo ret(defender, attacker, 0, false);

	ret.defenderPos = attackerPos;
	ret.attackerPos = defenderPos;
	ret.retaliation = true;
	return ret;
}

void AttackPositionBonus::applyUnitBonuses(const battle::Unit & attacker, const battle::Unit & defender)
{
	if(defender.hasBonusOfType(BonusType::FLANKING_IMMUNITY))
	{
		backstabPercent = 0;
		flankingPercent = 0;
		return;
	}

	const int larger = 100 + attacker.valOfBonuses(BonusType::FLANKING_DAMAGE_PERCENTAGE);
	backstabPercent = backstabPercent * larger / 100;
	flankingPercent = flankingPercent * larger / 100;

	if(defender.hasBonusOfType(BonusType::UNIT_DEFENDING))
	{
		const int kept = 100 - DEFENDING_REDUCTION_PERCENT;
		backstabPercent = backstabPercent * kept / 100;
		flankingPercent = flankingPercent * kept / 100;
	}
}

void AttackPositionBonus::addText(MetaString & text) const
{
	const auto addSentence = [&text](const char * textID, int percent)
	{
		if(percent == 0)
			return;

		text.appendRawString(" ");
		text.appendTextID(textID);
		text.replaceNumber(percent);
	};

	addSentence("vcmi.battleWindow.positionBonus.backstab", backstabPercent);
	addSentence("vcmi.battleWindow.positionBonus.flanking", flankingPercent);
}
