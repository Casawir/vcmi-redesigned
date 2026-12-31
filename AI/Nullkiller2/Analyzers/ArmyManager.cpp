/*
* BuildingManager.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/

#include "StdInc.h"
#include "ArmyManager.h"
#include "../Engine/Nullkiller.h"
#include "../../../lib/battle/CombatValue.h"
#include "../../../lib/CCreatureHandler.h"
#include "../../../lib/mapObjects/MapObjects.h"
#include "../../../lib/mapping/TerrainTile.h"
#include "../../../lib/IGameSettings.h"
#include "../../../lib/GameConstants.h"
#include "../../../lib/TerrainHandler.h"

namespace NK2AI
{
class StackUpgradeInfo
{
public:
	CreatureID initialCreature;
	CreatureID upgradedCreature;
	TResources cost;
	int count;
	/// signed: a computed combat value does not guarantee that an upgrade is worth more than its base
	int64_t upgradeValue;

	StackUpgradeInfo(CreatureID initial, CreatureID upgraded, int count)
		:initialCreature(initial), upgradedCreature(upgraded), count(count)
	{
		cost = (upgradedCreature.toCreature()->getFullRecruitCost() - initialCreature.toCreature()->getFullRecruitCost()) * count;
		upgradeValue = (LIBRARY->creh->getCombatValue().getAIValue(upgradedCreature.toCreature()) - LIBRARY->creh->getCombatValue().getAIValue(initialCreature.toCreature())) * count;
	}
};

void ArmyUpgradeInfo::addArmyToBuy(std::vector<SlotInfo> army)
{
	for(auto slot : army)
	{
		resultingArmy.push_back(slot);

		upgradeValue += slot.power;
		upgradeCost += slot.creature->getFullRecruitCost() * slot.count;
	}
}

void ArmyUpgradeInfo::addArmyToGet(std::vector<SlotInfo> army)
{
	for(auto slot : army)
	{
		resultingArmy.push_back(slot);

		upgradeValue += slot.power;
	}
}

std::vector<SlotInfo> ArmyManager::toSlotInfo(std::vector<creInfo> army) const
{
	std::vector<SlotInfo> result;

	for(auto i : army)
	{
		SlotInfo slot;

		slot.creature = i.creID.toCreature();
		slot.count = i.count;
		slot.power = evaluateStackPower(i.creID.toCreature(), i.count);

		result.push_back(slot);
	}

	return result;
}

uint64_t ArmyManager::howManyReinforcementsCanGet(const CGHeroInstance * hero, const CCreatureSet * source) const
{
	return howManyReinforcementsCanGet(hero, hero, source, aiNk->cc->getTile(hero->visitablePos())->getTerrainID());
}

std::vector<SlotInfo> ArmyManager::getSortedSlots(const CCreatureSet * target, const CCreatureSet * source) const
{
	const CCreatureSet * armies[] = { target, source };

	//we calculate total strength for each creature type available in armies
	std::map<const CCreature *, SlotInfo> creToPower;
	std::vector<SlotInfo> resultingArmy;

	for(auto armyPtr : armies)
	{
		for(auto & i : armyPtr->Slots())
		{
			auto cre = dynamic_cast<const CCreature*>(i.second->getType());
			auto & slotInfp = creToPower[cre];

			slotInfp.creature = cre;
			slotInfp.power += i.second->estimateCombatValue();
			slotInfp.count += i.second->getCount();
		}
	}

	for(auto & pair : creToPower)
		resultingArmy.push_back(pair.second);

	std::ranges::sort(resultingArmy, [](const SlotInfo & left, const SlotInfo & right) -> bool
	{
		return left.power > right.power;
	});

	return resultingArmy;
}

std::vector<SlotInfo>::iterator ArmyManager::getBestUnitForScout(std::vector<SlotInfo> & army, const TerrainId & armyTerrain) const
{
	uint64_t totalPower = 0;

	for (const auto & unit : army)
		totalPower += unit.power;

	int baseMovementCost = cpsic->getSettings().getInteger(EGameSettings::HEROES_MOVEMENT_COST_BASE);
	bool terrainHasPenalty = armyTerrain.hasValue() && armyTerrain.toEntity(LIBRARY)->moveCost != baseMovementCost;

	// arbitrary threshold - don't give scout more than specified part of total AI value of our army
	uint64_t maxUnitValue = totalPower / 100;

	const auto & movementPointsLimits = cpsic->getSettings().getVector(EGameSettings::HEROES_MOVEMENT_POINTS_LAND);

	auto fastest = std::ranges::min_element(army, [&](const SlotInfo & left, const SlotInfo & right) -> bool
	{
		uint64_t leftUnitPower = left.power / left.count;
		uint64_t rightUnitPower = right.power / right.count;
		bool leftUnitIsWeak = leftUnitPower < maxUnitValue || left.creature->getLevel() < 4;
		bool rightUnitIsWeak = rightUnitPower < maxUnitValue || right.creature->getLevel() < 4;

		if (leftUnitIsWeak != rightUnitIsWeak)
			return leftUnitIsWeak;

		if (terrainHasPenalty)
		{
			const auto leftFaction = left.creature->getFactionID().toFaction();
			const auto rightFaction = right.creature->getFactionID().toFaction();
			const bool leftIsNative = leftFaction->isNativeTerrain(armyTerrain);
			const bool rightIsNative = rightFaction->isNativeTerrain(armyTerrain);

			if (leftIsNative != rightIsNative)
			{
				if (leftIsNative)
					return true;

				if (rightIsNative)
					return false;
			}
		}

		int leftEffectiveMovement = std::min<int>(movementPointsLimits.size() - 1, left.creature->getMovementRange());
		int rightEffectiveMovement = std::min<int>(movementPointsLimits.size() - 1, right.creature->getMovementRange());

		int leftMovementPointsLimit = movementPointsLimits[leftEffectiveMovement];
		int rightMovementPointsLimit = movementPointsLimits[rightEffectiveMovement];

		if (leftMovementPointsLimit != rightMovementPointsLimit)
			return leftMovementPointsLimit > rightMovementPointsLimit;

		return leftUnitPower < rightUnitPower;
	});

	return fastest;
}

// leadership, artifacts and the like; army penalties and bonuses of creatures come from the units in the army
static void addCarriedMorale(CArmedInstance & army, const IBonusBearer & carrier)
{
	const auto carriedBonuses = carrier.getBonuses(Selector::type()(BonusType::MORALE)
		.Or(Selector::type()(BonusType::MAX_MORALE))
		.Or(Selector::type()(BonusType::NO_MORALE))
		.Or(Selector::type()(BonusType::ALIGNMENT_MIX))
		.Or(Selector::type()(BonusType::NONEVIL_ALIGNMENT_MIX))
		.And(Selector::sourceTypeSel(BonusSource::ARMY).Not())
		.And(Selector::sourceTypeSel(BonusSource::CREATURE_ABILITY).Not())
		.And(Selector::sourceTypeSel(BonusSource::STACK_EXPERIENCE).Not()));

	for(const auto & bonus : *carriedBonuses)
	{
		// the army stays together after a temporary bonus, e.g. of a Warrior's Tomb, ends
		if(!Bonus::Permanent(bonus.get()))
			continue;

		auto copy = std::make_shared<Bonus>(*bonus);
		copy->propagator = nullptr;
		copy->updater = nullptr;
		copy->propagationUpdater = nullptr;
		army.addNewBonus(copy);
	}
}

namespace
{
void copySlots(const CCreatureSet & from, CCreatureSet & to)
{
	for(const auto & [slot, stack] : from.Slots())
		to.setCreature(slot, stack->getCreatureID(), stack->getCount());
}

/// Whether `army` has a slot for the creature and `hero` can still merge with it afterwards
bool leavesRoom(const CGHeroInstance & hero, const CCreatureSet & army, CreatureID creature)
{
	TemporaryArmy joined;
	copySlots(army, joined);
	const auto slot = joined.getSlotFor(creature);

	if(!slot.validSlot())
		return false;

	joined.addToSlot(slot, creature, 1);
	return hero.canBeMergedWith(joined);
}
}

std::vector<int> ArmyManager::purchaseOrder(const CGDwelling & dwelling)
{
	std::vector<int> order;

	for(int i = 0; i < dwelling.creatures.size(); i++)
	{
		if(!dwelling.creatures[i].second.empty())
			order.push_back(i);
	}

	std::ranges::stable_sort(order, std::ranges::greater(), [&dwelling](int i)
	{
		return LIBRARY->creh->getCombatValue().getAIValue(dwelling.creatures[i].second.back().toCreature());
	});

	return order;
}

bool ArmyManager::takesWholeSource(const CCreatureSet * source, const std::vector<SlotInfo> & army)
{
	return std::ranges::all_of(source->Slots(), [&army](const auto & slot)
	{
		return std::ranges::any_of(army, [&slot](const SlotInfo & info) { return info.creature == slot.second->getCreature(); });
	});
}

std::vector<SlotInfo> ArmyManager::getBestArmy(const IBonusBearer * armyCarrier, const CCreatureSet * target, const CCreatureSet * source, const TerrainId & armyTerrain) const
{
	auto sortedSlots = getSortedSlots(target, source);
	if(source->stacksCount() == 0)
		return sortedSlots;

	auto resultingArmy = pickByMorale(armyCarrier, sortedSlots);

	if(resultingArmy.size() <= GameConstants::ARMY_SIZE
		&& source->needsLastStack()
		&& takesWholeSource(source, resultingArmy))
	{
		auto weakest = getBestUnitForScout(resultingArmy, armyTerrain);
		if(weakest->count == 1)
		{
			// the only wanted unit must stay in source, so target keeps what it has
			if(resultingArmy.size() == 1)
			{
				const TemporaryArmy nothing;
				return getSortedSlots(target, &nothing);
			}

			resultingArmy.erase(weakest);
		}
		else
		{
			weakest->power -= weakest->power / weakest->count;
			weakest->count--;
		}
	}

	return resultingArmy;
}

std::vector<SlotID> ArmyManager::getMoraleOutcasts(const IBonusBearer * armyCarrier, const CCreatureSet * army) const
{
	const TemporaryArmy nothing;
	const auto kept = pickByMorale(armyCarrier, getSortedSlots(army, &nothing));
	std::vector<SlotID> outcasts;

	for(const auto & slot : army->Slots())
	{
		if(std::ranges::none_of(kept, [&slot](const SlotInfo & info) { return info.creature == slot.second->getCreature(); }))
			outcasts.push_back(slot.first);
	}

	return outcasts;
}

bool ArmyManager::hasLowMorale(const IBonusBearer * armyCarrier, const CCreatureSet * army) const
{
	TemporaryArmy copy;
	addCarriedMorale(copy, *armyCarrier);

	for(const auto & slot : army->Slots())
		copy.setCreature(slot.first, slot.second->getCreatureID(), slot.second->getCount());

	copy.updateMoraleBonusFromArmy();
	return std::ranges::any_of(copy.Slots(), [](const auto & slot) { return slot.second->moraleVal() < 0; });
}

std::vector<SlotID> ArmyManager::getSlotsForSkeletons(const CCreatureSet * heroArmy, const CCreatureSet * source) const
{
	std::map<FactionID, uint64_t> factionPower;
	for(const auto & slot : heroArmy->Slots())
		factionPower[slot.second->getCreature()->getFactionID()] += slot.second->estimateCombatValue();

	const auto necropolis = CreatureID(CreatureID::SKELETON).toCreature()->getFactionID();
	std::vector<SlotID> slots;

	if(factionPower.empty() || vstd::maxElementByFun(factionPower, [](const auto & pair) { return pair.second; })->first != necropolis)
		return slots;

	for(const auto & slot : source->Slots())
	{
		if(slot.second->hasBonusOfType(BonusType::UNDEAD))
			continue;

		const auto target = slot.second->getBonusesOfType(BonusType::SKELETON_TRANSFORMER_TARGET);
		const auto result = target->empty() ? CreatureID(CreatureID::SKELETON) : target->front()->subtype.as<CreatureID>();

		// the units turn one for one, so only the cheap ones are not mostly thrown away
		if(2 * result.toCreature()->getAIValue() >= slot.second->getCreature()->getAIValue())
			slots.push_back(slot.first);
	}

	return slots;
}

std::vector<SlotInfo> ArmyManager::pickByMorale(const IBonusBearer * armyCarrier, const std::vector<SlotInfo> & sortedSlots) const
{
	// undead are a group apart from their faction: any of them costs morale, e.g. mummies among other neutrals
	std::vector<std::pair<FactionID, bool>> groups;
	std::vector<size_t> groupOfSlot;

	for(const auto & slot : sortedSlots)
	{
		const std::pair<FactionID, bool> group(slot.creature->getFactionID(), slot.creature->hasBonusOfType(BonusType::UNDEAD));
		const auto found = std::ranges::find(groups, group);
		groupOfSlot.push_back(found - groups.begin());

		if(found == groups.end())
			groups.push_back(group);
	}

	std::vector<SlotInfo> resultingArmy;
	uint64_t armyValue = 0;
	TemporaryArmy newArmyInstance;

	const auto & badMoraleChance = cpsic->getSettings().getVector(EGameSettings::COMBAT_BAD_MORALE_CHANCE);
	const auto & highMoraleChance = cpsic->getSettings().getVector(EGameSettings::COMBAT_GOOD_MORALE_CHANCE);
	int moraleDiceSize = cpsic->getSettings().getInteger(EGameSettings::COMBAT_MORALE_DICE_SIZE);
	addCarriedMorale(newArmyInstance, *armyCarrier);

	const double maxMultiplier = highMoraleChance.empty() ? 1.0 : 1.0 + static_cast<double>(highMoraleChance.back()) / moraleDiceSize;

	// every set of groups, all of them first: two may pay off only together, and one may stop paying off next to another
	for(uint32_t set = (1u << groups.size()) - 1; set > 0; --set)
	{
		uint64_t power = 0;

		for(size_t i = 0; i < sortedSlots.size(); ++i)
		{
			if(set & (1u << groupOfSlot[i]))
				power += sortedSlots[i].power;
		}

		if(power * maxMultiplier <= armyValue)
			continue;

		std::vector<SlotInfo> newArmy;
		uint64_t newValue = 0;
		newArmyInstance.clearSlots();

		for(size_t i = 0; i < sortedSlots.size(); ++i)
		{
			if(set & (1u << groupOfSlot[i]))
			{
				const auto & slot = sortedSlots[i];
				auto slotID = newArmyInstance.getSlotFor(slot.creature->getId());

				if(slotID.validSlot())
				{
					newArmyInstance.setCreature(slotID, slot.creature->getId(), slot.count);
					newArmy.push_back(slot);
				}
			}
		}

		newArmyInstance.updateMoraleBonusFromArmy();

		for(auto & slot : newArmyInstance.Slots())
		{
			const auto morale = slot.second->moraleVal();
			auto multiplier = 1.0f;

			if(morale < 0 && !badMoraleChance.empty())
			{
				size_t chanceIndex = std::min<size_t>(badMoraleChance.size(), -morale) - 1;
				multiplier -= 1.0 / moraleDiceSize * badMoraleChance.at(chanceIndex);
			}
			else if(morale > 0 && !highMoraleChance.empty())
			{
				size_t chanceIndex = std::min<size_t>(highMoraleChance.size(), morale) - 1;
				multiplier += 1.0 / moraleDiceSize * highMoraleChance.at(chanceIndex);
			}

			newValue += multiplier * slot.second->estimateCombatValue();
		}

		if(newValue > armyValue)
		{
			resultingArmy = newArmy;
			armyValue = newValue;
		}
	}

	return resultingArmy;
}

ui64 ArmyManager::howManyReinforcementsCanBuy(const CCreatureSet * h, const CGDwelling * t) const
{
	return howManyReinforcementsCanBuy(h, t, aiNk->getFreeResources());
}

std::shared_ptr<CCreatureSet> ArmyManager::getArmyAvailableToBuyAsCCreatureSet(
	const CGDwelling * dwelling,
	TResources availableRes) const
{
	std::vector<creInfo> creaturesInDwellings;
	auto army = std::make_shared<TemporaryArmy>();

	for(int i : purchaseOrder(*dwelling))
	{
		auto ci = infoFromDC(dwelling->creatures[i]);

		if(!ci.count || ci.creID == CreatureID::NONE)
			continue;

		vstd::amin(ci.count, availableRes.affordableCount(ci.creID.toCreature()->getFullRecruitCost())); //max count we can afford

		if(!ci.count)
			continue;

		SlotID dst = army->getFreeSlot();

		if(!dst.validSlot())
			break;

		army->setCreature(dst, ci.creID, ci.count);
		availableRes -= ci.creID.toCreature()->getFullRecruitCost() * ci.count;
	}

	return army;
}

ui64 ArmyManager::howManyReinforcementsCanBuy(
	const CCreatureSet * targetArmy,
	const CGDwelling * dwelling,
	const TResources & availableResources,
	uint8_t turn) const
{
	ui64 aivalue = 0;
	auto army = getArmyAvailableToBuy(targetArmy, dwelling, availableResources, 0, aiNk->getDefenderNeedingRoom(targetArmy, dwelling));

	for(const creInfo & ci : army)
	{
		aivalue += ci.count * LIBRARY->creh->getCombatValue().getAIValue(ci.creID.toCreature());
	}

	return aivalue;
}

std::vector<creInfo> ArmyManager::getArmyAvailableToBuy(const CCreatureSet * hero, const CGDwelling * dwelling) const
{
	return getArmyAvailableToBuy(hero, dwelling, aiNk->getFreeResources(), 0, aiNk->getDefenderNeedingRoom(hero, dwelling));
}

std::vector<creInfo> ArmyManager::getArmyAvailableToBuy(
	const CCreatureSet * hero,
	const CGDwelling * dwelling,
	TResources availableRes,
	uint8_t turn,
	const CGHeroInstance * roomFor) const
{
	std::vector<creInfo> creaturesInDwellings;
	TemporaryArmy joined; // the army of `hero` with what is listed so far, kept only for `roomFor`

	if(roomFor)
		copySlots(*hero, joined);

	int freeHeroSlots = GameConstants::ARMY_SIZE - hero->stacksCount();
	auto calendar = cpsic->getCalendar();
	bool countGrowth = (calendar.getDayOfWeek() + turn) > calendar.getDaysInWeek();

	const CGTownInstance * town = dwelling->ID == Obj::TOWN
		? dynamic_cast<const CGTownInstance *>(dwelling)
		: nullptr;

	std::set<SlotID> alreadyDisbanded;

	for(int i : purchaseOrder(*dwelling))
	{
		auto ci = infoFromDC(dwelling->creatures[i]);

		if(ci.creID == CreatureID::NONE) continue;

		if(i < GameConstants::CREATURES_PER_TOWN && countGrowth)
		{
			ci.count += town ? town->creatureGrowth(i) : ci.creID.toCreature()->getGrowth();
		}

		if(!ci.count) continue;

		if(roomFor && !leavesRoom(*roomFor, joined, ci.creID))
			continue;

		// Calculate the market value of the new stack
		TResources newStackValue = ci.creID.toCreature()->getFullRecruitCost() * ci.count;

		SlotID dst = hero->getSlotFor(ci.creID);

		// Keep track of the least valuable slot in the hero's army
		SlotID leastValuableSlot;
		TResources leastValuableStackValue;
		leastValuableStackValue[6] = std::numeric_limits<int>::max();
		bool shouldDisband = false;
		if(!hero->hasStackAtSlot(dst)) //need another new slot for this stack
		{
			if(!freeHeroSlots) // No free slots; consider replacing
			{
				// Check for the least valuable existing stack
				for (auto& slot : hero->Slots())
				{
					if (alreadyDisbanded.find(slot.first) != alreadyDisbanded.end())
						continue;

					if(slot.second->getCreatureID() != CreatureID::NONE)
					{
						TResources currentStackValue = slot.second->getCreatureID().toCreature()->getFullRecruitCost() * slot.second->getCount();

						if (town && slot.second->getCreatureID().toCreature()->getFactionID() == town->getFactionID())
							continue;

						if(currentStackValue.marketValue() < leastValuableStackValue.marketValue())
						{
							leastValuableStackValue = currentStackValue;
							leastValuableSlot = slot.first;
						}
					}
				}

				// Decide whether to replace the least valuable stack
				if(newStackValue.marketValue() <= leastValuableStackValue.marketValue())
				{
					continue; // Skip if the new stack isn't worth replacing
				}
				else
				{
					shouldDisband = true;
				}
			}
			else
			{
				freeHeroSlots--; //new slot will be occupied
			}
		}

		vstd::amin(ci.count, availableRes.affordableCount(ci.creID.toCreature()->getFullRecruitCost())); //max count we can afford

		int disbandMalus = 0;
		
		if (shouldDisband)
		{
			disbandMalus = leastValuableStackValue.affordableCount(ci.creID.toCreature()->getFullRecruitCost());
			alreadyDisbanded.insert(leastValuableSlot);
		}

		ci.count -= disbandMalus;

		if(ci.count <= 0)
			continue;

		if(roomFor)
			joined.addToSlot(joined.getSlotFor(ci.creID), ci.creID, 1);

		ci.level = i; //this is important for Dungeon Summoning Portal
		creaturesInDwellings.push_back(ci);
		availableRes -= ci.creID.toCreature()->getFullRecruitCost() * ci.count;
	}

	return creaturesInDwellings;
}

ui64 ArmyManager::howManyReinforcementsCanGet(const IBonusBearer * armyCarrier, const CCreatureSet * target, const CCreatureSet * source, const TerrainId & armyTerrain) const
{
	if(source->stacksCount() == 0)
	{
		return 0;
	}

	auto bestArmy = getBestArmy(armyCarrier, target, source, armyTerrain);
	uint64_t newArmy = 0;
	uint64_t oldArmy = target->estimateCombatValue();

	for(auto & slot : bestArmy)
	{
		newArmy += slot.power;
	}

	return newArmy > oldArmy ? newArmy - oldArmy : 0;
}

uint64_t ArmyManager::evaluateStackPower(const Creature * creature, int count) const
{
	return LIBRARY->creh->getCombatValue().getAIValue(creature) * count;
}

SlotInfo ArmyManager::getTotalCreaturesAvailable(CreatureID creatureID) const
{
	auto creatureInfo = totalArmy.find(creatureID);

	return creatureInfo == totalArmy.end() ? SlotInfo() : creatureInfo->second;
}

void ArmyManager::update()
{
	logAi->trace("Start analysing army");

	std::vector<const CCreatureSet *> total;
	auto heroes = cpsic->getHeroesInfo();
	auto towns = cpsic->getTownsInfo();

	std::copy(heroes.begin(), heroes.end(), std::back_inserter(total));
	std::copy(towns.begin(), towns.end(), std::back_inserter(total));

	totalArmy.clear();

	for(auto army : total)
	{
		for(const auto & slot : army->Slots())
		{
			totalArmy[slot.second->getCreatureID()].count += slot.second->getCount();
		}
	}

	for(auto & army : totalArmy)
	{
		army.second.creature = army.first.toCreature();
		army.second.power = evaluateStackPower(army.second.creature, army.second.count);
	}
}

std::vector<SlotInfo> ArmyManager::convertToSlots(const CCreatureSet * army) const
{
	std::vector<SlotInfo> result;

	for(const auto & slot : army->Slots())
	{
		SlotInfo slotInfo;

		slotInfo.creature = slot.second->getCreatureID().toCreature();
		slotInfo.count = slot.second->getCount();
		slotInfo.power = evaluateStackPower(slotInfo.creature, slotInfo.count);

		result.push_back(slotInfo);
	}

	return result;
}

std::vector<StackUpgradeInfo> ArmyManager::getHillFortUpgrades(const CCreatureSet * army) const
{
	std::vector<StackUpgradeInfo> upgrades;

	for(const auto & creature : army->Slots())
	{
		CreatureID initial = creature.second->getCreatureID();
		auto possibleUpgrades = initial.toCreature()->upgrades;

		vstd::erase_if(possibleUpgrades, [initial](CreatureID creID) -> bool
		{
			return isAlternateOf(initial, creID);
		});

		if(possibleUpgrades.empty())
			continue;

		CreatureID strongestUpgrade = *vstd::maxElementByFun(possibleUpgrades, [](CreatureID cre) -> uint64_t
		{
			return LIBRARY->creh->getCombatValue().getAIValue(cre.toCreature());
		});

		StackUpgradeInfo upgrade = StackUpgradeInfo(initial, strongestUpgrade, creature.second->getCount());

		if(initial.toCreature()->getLevel() == 1)
			upgrade.cost = TResources();

		upgrades.push_back(upgrade);
	}

	return upgrades;
}

std::vector<StackUpgradeInfo> ArmyManager::getDwellingUpgrades(const CCreatureSet * army, const CGDwelling * dwelling) const
{
	std::vector<StackUpgradeInfo> upgrades;

	for(const auto & creature : army->Slots())
	{
		CreatureID initial = creature.second->getCreatureID();
		auto possibleUpgrades = initial.toCreature()->upgrades;

		vstd::erase_if(possibleUpgrades, [&](CreatureID creID) -> bool
		{
			for(auto pair : dwelling->creatures)
			{
				if(vstd::contains(pair.second, creID))
					return isAlternateOf(initial, creID);
			}

			return true;
		});

		if(possibleUpgrades.empty())
			continue;

		CreatureID strongestUpgrade = *vstd::maxElementByFun(possibleUpgrades, [](CreatureID cre) -> uint64_t
		{
			return LIBRARY->creh->getCombatValue().getAIValue(cre.toCreature());
		});

		StackUpgradeInfo upgrade = StackUpgradeInfo(initial, strongestUpgrade, creature.second->getCount());

		upgrades.push_back(upgrade);
	}

	return upgrades;
}

std::vector<StackUpgradeInfo> ArmyManager::getPossibleUpgrades(const CCreatureSet * army, const CGObjectInstance * upgrader) const
{
	std::vector<StackUpgradeInfo> upgrades;

	if(upgrader->ID == Obj::HILL_FORT)
	{
		upgrades = getHillFortUpgrades(army);
	}
	else
	{
		auto dwelling = dynamic_cast<const CGDwelling *>(upgrader);

		if(dwelling)
		{
			upgrades = getDwellingUpgrades(army, dwelling);
		}
	}

	return upgrades;
}

ArmyUpgradeInfo ArmyManager::calculateCreaturesUpgrade(
	const CCreatureSet * army,
	const CGObjectInstance * upgrader,
	const TResources & availableResources) const
{
	if(!upgrader)
		return ArmyUpgradeInfo();

	std::vector<StackUpgradeInfo> upgrades = getPossibleUpgrades(army, upgrader);

	vstd::erase_if(upgrades, [&](const StackUpgradeInfo & u) -> bool
	{
		return !availableResources.canAfford(u.cost);
	});

	if(upgrades.empty())
		return ArmyUpgradeInfo();

	std::sort(upgrades.begin(), upgrades.end(), [](const StackUpgradeInfo & u1, const StackUpgradeInfo & u2) -> bool
	{
		return u1.upgradeValue > u2.upgradeValue;
	});

	TResources resourcesLeft = availableResources;
	ArmyUpgradeInfo result;
	
	result.resultingArmy = convertToSlots(army);

	for(auto upgrade : upgrades)
	{
		if(resourcesLeft.canAfford(upgrade.cost))
		{
			SlotInfo upgradedArmy;

			upgradedArmy.creature = upgrade.upgradedCreature.toCreature();
			upgradedArmy.count = upgrade.count;
			upgradedArmy.power = evaluateStackPower(upgradedArmy.creature, upgradedArmy.count);

			auto slotToReplace = std::find_if(result.resultingArmy.begin(), result.resultingArmy.end(), [&](const SlotInfo & slot) -> bool {
				return slot.count == upgradedArmy.count && slot.creature->getId() == upgrade.initialCreature;
			});

			resourcesLeft -= upgrade.cost;
			result.upgradeCost += upgrade.cost;
			result.upgradeValue += upgrade.upgradeValue;

			*slotToReplace = upgradedArmy;
		}
	}

	return result;
}

}
