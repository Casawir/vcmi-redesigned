/*
 * LibActionEntry.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LibActionEntry.h"
#include "BattleActionsController.h"

#include "BattleFieldController.h"
#include "BattleInterface.h"

#include "../CPlayerInterface.h"

#include "../../lib/CStack.h"
#include "../../lib/battle/BattleAction.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/battle/actions/BattleActionType.h"
#include "../../lib/bonuses/BonusList.h"
#include "../../lib/bonuses/BonusSelector.h"
#include "../../lib/bonuses/Limiters.h"
#include "../../lib/callback/CCallback.h"

/// says that the unit has taken the Defend action and how much defense that gave it
static void appendDefendingNote(MetaString & text, const battle::Unit & unit)
{
	const auto defense = unit.getBonuses(Selector::typeSubtype(BonusType::PRIMARY_SKILL, BonusSubtypeID(PrimarySkill::DEFENSE)));
	BonusList withoutDefend;
	for(const auto & bonus : *defense)
	{
		// the Defend action is what adds defense that lasts until the unit's next turn,
		// and it also switches on the bonuses that work only while the unit defends
		const auto * limiter = dynamic_cast<const HasAnotherBonusLimiter *>(bonus->limiter.get());
		if(limiter && limiter->type == BonusType::UNIT_DEFENDING)
			continue;

		if(!(bonus->duration & BonusDuration::STACK_GETS_TURN) || bonus->source != BonusSource::OTHER)
			withoutDefend.push_back(bonus);
	}

	text.appendTextID("vcmi.battleWindow.positionBonus.defending");
	text.replaceNumber(defense->totalValue() - withoutDefend.totalValue());
}

/// adds what backstab, flanking and Defend change in the attack that the preview is about
static void describeAttackModifiers(ActionPreview & preview, const CBattleInfoCallback & battle, const ActionContext & context)
{
	const bool melee = preview.cursor.starts_with("combatHit");
	// the catapult cursor also begins with "combatShoot", but it does not attack the unit on the hex
	if(!melee && preview.cursor != "combatShoot" && preview.cursor != "combatShootPenalty")
		return;

	const battle::Unit * target = battle.battleGetUnitByPos(context.hoveredHex, true);
	if(!context.actor || !target)
		return;

	if(melee && context.approach)
	{
		BattleAttackInfo attackInfo(context.actor, target, 0, false);
		attackInfo.attackerPos = context.approach->from;
		preview.positionBonus = battle.battleGetPositionBonus(attackInfo);
		preview.positionBonus.addText(preview.statusText);
	}

	if(target->hasBonusOfType(BonusType::UNIT_DEFENDING))
	{
		// the status bar shows two lines: a melee estimate has used both, so there the note follows the retaliation
		if(melee)
			preview.statusText.appendRawString(" ");
		else
			preview.statusText.appendEOL();
		appendDefendingNote(preview.statusText, *target);
	}
}

static bool attacksAfterMove(const ActionPreview & preview, const ActionContext & context)
{
	return preview.cursor.starts_with("combatHit") && context.approach;
}

/// where the move behind the preview takes the actor, invalid if the preview moves no unit
static BattleHex previewDestination(const ActionPreview & preview, const CBattleInfoCallback & battle, const ActionContext & context)
{
	if(!context.actor)
		return BattleHex::INVALID;

	if(attacksAfterMove(preview, context))
		return context.approach->from;
	if(preview.cursor == "combatMove" || preview.cursor == "combatFly")
		return battle.toWhichHexMove(context.actor, context.hoveredHex);
	return BattleHex::INVALID;
}

/// warns that the move behind the preview gives enemies a free strike: marks them and says how much it would hurt
static void describeOpportunityAttack(ActionPreview & preview, const CBattleInfoCallback & battle, const ActionContext & context)
{
	const BattleHex destination = previewDestination(preview, battle, context);
	if(!destination.isValid())
		return;

	const auto [strikers, total, stopsMover] = battle.battleEstimateOpportunityAttacks(context.actor, destination);
	if(strikers.empty())
		return;

	for(const auto * striker : strikers)
		preview.affectedUnits.push_back(striker->unitId());

	const auto range = [](int64_t min, int64_t max)
	{
		return min == max ? std::to_string(max) : std::to_string(min) + " - " + std::to_string(max);
	};

	MetaString warning;
	// short, so that the status bar keeps room for the attack estimate that follows
	const bool kills = total.kills.max > 0;
	warning.appendTextID(kills ? "vcmi.battleWindow.opportunityAttack.warning" : "vcmi.battleWindow.opportunityAttack.warningNoKills");
	warning.replaceRawString(range(total.damage.min, total.damage.max));
	const int64_t count = context.actor->getCount();
	if(kills)
		warning.replaceRawString(range(std::min(total.kills.min, count), std::min(total.kills.max, count)));

	// the status bar shows two lines: an attack estimate fills them, so there the warning goes first
	if(attacksAfterMove(preview, context))
	{
		warning.appendRawString(" ");
		warning.append(preview.statusText);
		preview.statusText = warning;
	}
	else
	{
		preview.statusText.appendEOL();
		preview.statusText.append(warning);
	}
	preview.opportunityAttack = true;
}

LibActionEntry::LibActionEntry(BattleInterface & owner, const CStack * actor, const ActionOption & option)
	: owner(owner)
	, actor(actor)
	, option(option)
{
}

ActionContext LibActionEntry::getContext(const BattleHex & hex) const
{
	ActionContext context{actor, hex, std::nullopt, owner.actionsController->getPartialTarget(), owner.getBattle()->battleGetMySide()};

	const auto approaches = getApproaches(hex);
	if(!approaches.empty())
		context.approach = owner.fieldController->selectApproach(hex, approaches);

	return context;
}

std::vector<ActionApproach> LibActionEntry::getApproaches(const BattleHex & hex) const
{
	if(!actor)
		return {};
	return option.type->getApproaches(*owner.getBattle(), option, *actor, hex);
}

int LibActionEntry::getPriority(const battle::Unit * target) const
{
	// an option of the hero is the only entry while it is offered
	if(!actor)
		return 0;

	return option.type->getPriority(*owner.getBattle(), option, *actor, target);
}

bool LibActionEntry::isLegal(const BattleHex & hex) const
{
	const ActionContext context = getContext(hex);
	return option.type->buildTargetStep(*owner.getBattle(), option, context).has_value()
		|| option.type->isLegal(*owner.curInt->cb, *owner.getBattle(), option, context);
}

ActionPreview LibActionEntry::preview(const BattleHex & hex) const
{
	const ActionContext context = getContext(hex);
	ActionPreview result = option.type->preview(*owner.curInt->cb, *owner.getBattle(), option, context);
	describeAttackModifiers(result, *owner.getBattle(), context);
	describeOpportunityAttack(result, *owner.getBattle(), context);
	return result;
}

std::vector<uint32_t> LibActionEntry::getStrikers(const ActionPreview & preview, const BattleHex & hex) const
{
	const ActionContext context = getContext(hex);
	const BattleHex destination = previewDestination(preview, *owner.getBattle(), context);
	std::vector<uint32_t> result;
	if(destination.isValid())
		for(const auto * striker : owner.getBattle()->battleEstimateOpportunityAttacks(context.actor, destination).strikers)
			result.push_back(striker->unitId());
	return result;
}

void LibActionEntry::realize(const BattleHex & hex) const
{
	const ActionContext context = getContext(hex);

	if(const auto step = option.type->buildTargetStep(*owner.getBattle(), option, context))
	{
		owner.actionsController->addTargetStep(*this, *step);
		return;
	}

	owner.actionsController->sendAction(option.type->build(*owner.getBattle(), option, context).value(), actor);
}

SpellID LibActionEntry::getSpell() const
{
	return option.spell;
}

bool LibActionEntry::needsNoTarget() const
{
	return option.spell.hasValue() && option.type->build(*owner.getBattle(), option, getContext(BattleHex::INVALID)).has_value();
}

std::optional<UnitActionButton> LibActionEntry::getPanelButton() const
{
	return option.button;
}

const BattleActionType * LibActionEntry::getType() const
{
	return option.type;
}
