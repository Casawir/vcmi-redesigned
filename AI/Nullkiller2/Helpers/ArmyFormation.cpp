/*
* ArmyFormation.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#include "StdInc.h"
#include "ArmyFormation.h"
#include "../../../lib/battle/CombatValue.h"
#include "../../../lib/CCreatureHandler.h"
#include "../../../lib/mapObjects/CGTownInstance.h"
#include "../../../lib/mapObjects/MiscObjects.h"

namespace NK2AI
{

void ArmyFormation::rearrangeArmyForWhirlpool(const CGHeroInstance * hero)
{
	// protected hero loses no units, so his stacks are kept intact
	if(!CGWhirlpool::isProtected(hero))
		addSingleCreatureStacks(hero);
}

bool ArmyFormation::addSingleCreatureStacks(const CGHeroInstance * hero, int slotsLeftFree)
{
	auto freeSlots = hero->getFreeSlots();
	bool added = false;

	while(freeSlots.size() > slotsLeftFree)
	{
		TSlots::const_iterator weakestCreature = vstd::minElementByFun(hero->Slots(), [](const auto & slot) -> int
			{
				return slot.second->getCount() == 1
					? std::numeric_limits<int>::max()
					: LIBRARY->creh->getCombatValue().getAIValue(slot.second->getCreatureID().toCreature());
			});

		if(weakestCreature == hero->Slots().end() || weakestCreature->second->getCount() == 1)
		{
			break;
		}

		cb->splitStack(hero, hero, weakestCreature->first, freeSlots.back(), 1);
		freeSlots.pop_back();
		added = true;
	}

	return added;
}

void ArmyFormation::gatherSingleCreatureStacks(const CGHeroInstance * hero)
{
	std::map<CreatureID, SlotID> largest;

	for(const auto & [slot, stack] : hero->Slots())
	{
		const auto [found, added] = largest.try_emplace(stack->getCreatureID(), slot);

		if(!added && stack->getCount() > hero->getStackCount(found->second))
			found->second = slot;
	}

	// collected first, as a merge removes a slot
	std::vector<std::pair<SlotID, SlotID>> merges;

	for(const auto & [slot, stack] : hero->Slots())
	{
		const auto target = largest.at(stack->getCreatureID());

		if(stack->getCount() == 1 && target != slot)
			merges.emplace_back(slot, target);
	}

	for(const auto & [from, to] : merges)
		cb->mergeStacks(hero, hero, from, to);
}

void ArmyFormation::rearrangeArmyForSiege(const CGTownInstance * town, const CGHeroInstance * attacker)
{
	addSingleCreatureStacks(attacker);

	if(town->fortLevel() > CGTownInstance::FORT)
	{
		std::vector<const CStackInstance *> stacks;

		for(const auto & slot : attacker->Slots())
			stacks.push_back(slot.second.get());

		std::ranges::sort(
			stacks,
			[](const CStackInstance * slot1, const CStackInstance * slot2) -> bool
			{
				auto cre1 = slot1->getCreatureID().toCreature();
				auto cre2 = slot2->getCreatureID().toCreature();
				auto flying = cre1->hasBonusOfType(BonusType::FLYING) - cre2->hasBonusOfType(BonusType::FLYING);
			
				if(flying != 0) return flying < 0;
				else return LIBRARY->creh->getCombatValue().getAIValue(cre1) < LIBRARY->creh->getCombatValue().getAIValue(cre2);
			});

		for(int i = 0; i < stacks.size(); i++)
		{
			auto pos = stacks[i]->getArmy()->findStack(stacks[i]);

			if(pos.getNum() != i)
				cb->swapCreatures(attacker, attacker, static_cast<SlotID>(i), pos);
		}
	}
}

}
