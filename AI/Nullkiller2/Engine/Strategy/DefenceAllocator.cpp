/*
* DefenceAllocator.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#include "StdInc.h"
#include "DefenceAllocator.h"

#include "../Nullkiller.h"
#include "../../Behaviors/DefenceBehaviorUtils.h"
#include "../../../../lib/mapObjects/MapObjects.h"
#include "../../../../lib/mapping/TerrainTile.h"

namespace NK2AI
{

namespace
{
/// An enemy hero within a turn of a town, with the threat of his which needs the most defence
struct Assault
{
	ObjectInstanceID enemy;
	HitMapInfo threat;
};

std::vector<Assault> findAssaults(const std::vector<HitMapInfo> & threats, float safeAttackRatio)
{
	std::vector<Assault> result;

	for(const auto & threat : threats)
	{
		if(threat.danger == 0 || threat.turn > 1)
			continue;

		const auto enemy = threat.heroPtr.idOrNone();
		const auto found = std::ranges::find(result, enemy, &Assault::enemy);

		if(found == result.end())
			result.push_back({enemy, threat});
		else if(Goals::requiredTownDefence(threat, safeAttackRatio) > Goals::requiredTownDefence(found->threat, safeAttackRatio))
			found->threat = threat;
	}

	return result;
}

/// Smallest army value which holds the town against the threat from behind its walls
uint64_t armyNeeded(const CGTownInstance & town, const HitMapInfo & threat, float safeAttackRatio)
{
	return static_cast<uint64_t>(std::ceil(std::ceil(Goals::requiredTownDefence(threat, safeAttackRatio)) / Goals::getTownWallAdvantage(town)));
}

struct Purchase
{
	std::shared_ptr<CCreatureSet> army; ///< the army of the town after buying
	uint64_t value = 0;
	TResources cost;
};

/// Buys strongest first until `wanted` AI value is bought, as BuyArmy does.
/// With `roomFor` only creatures which leave that hero able to merge with the town army
Purchase planPurchase(const CGTownInstance & town, const TResources & resources, uint64_t wanted, const Nullkiller & aiNk, const CGHeroInstance * roomFor = nullptr)
{
	const auto * target = town.getUpperArmy();
	auto army = std::make_shared<TemporaryArmy>();

	for(const auto & [slot, stack] : target->Slots())
		army->setCreature(slot, stack->getCreatureID(), stack->getCount());

	Purchase result{army, 0, {}};

	for(const auto & creature : aiNk.armyManager->getArmyAvailableToBuy(target, &town, resources, 0, roomFor))
	{
		if(result.value >= wanted)
			break;

		const auto slot = army->getSlotFor(creature.creID);
		if(!slot.validSlot())
			continue;

		army->addToSlot(slot, creature.creID, creature.count);
		result.value += aiNk.armyManager->evaluateStackPower(creature.creID.toCreature(), creature.count);
		result.cost += creature.creID.toCreature()->getFullRecruitCost() * creature.count;
	}

	return result;
}

const CGHeroInstance * findLockedDefender(const CGTownInstance & town, const Nullkiller & aiNk)
{
	for(const auto * hero : {town.getGarrisonHero(), town.getVisitingHero()})
	{
		if(hero && hero->getOwner() == aiNk.playerID && aiNk.getHeroLockedReason(hero) == HeroLockedReason::DEFENCE)
			return hero;
	}

	return nullptr;
}

/// Whether another hero can take the place of the garrison hero: a defence task moves neither an ally nor a locked hero out
bool canReplaceGarrisonHero(const CGTownInstance & town, const Nullkiller & aiNk)
{
	const auto * hero = town.getGarrisonHero();

	return !hero || (hero->getOwner() == aiNk.playerID && !aiNk.isHeroLocked(hero));
}

/// Army value the defender gets from the hero who takes this path to him in the town
uint64_t getBroughtArmy(const CGTownInstance & town, const CGHeroInstance * defender, const CCreatureSet * army, const AIPath & path, const Nullkiller & aiNk)
{
	const auto terrain = aiNk.cc->getTile(town.visitablePos())->getTerrainID();
	const uint64_t gained = aiNk.armyManager->howManyReinforcementsCanGet(defender, army, path.heroArmy, terrain);

	return gained - std::min(gained, path.getTotalArmyLoss());
}

/// Whether the hero holds the town against the threat with this army, of which armyLoss is lost on the way.
/// `bought` is the army of the town after buying, or nullptr when nothing is bought.
/// `reinforcement` is the path of a hero who hands him his army, or nullptr
bool canHold(
	const CGTownInstance & town,
	const CGHeroInstance * hero,
	const CCreatureSet * army,
	uint64_t armyLoss,
	const CCreatureSet * bought,
	const AIPath * reinforcement,
	const HitMapInfo & threat,
	const Nullkiller & aiNk)
{
	const auto * garrisonHero = town.getGarrisonHero();
	// what is bought in a town with a garrison hero joins his army
	const CCreatureSet * armyAfterBuying = bought && garrisonHero == hero ? bought : army;
	const CCreatureSet * townArmy = bought && !garrisonHero ? bought : &town;
	// a visiting hero takes the town army with him to the garrison before another hero arrives
	const bool getsTownArmy = !town.getVisitingHero() || town.getVisitingHero() == hero || garrisonHero == hero;
	// an army combined along a chain of heroes may already hold the town army
	const bool ownArmy = army == hero;

	if(!ownArmy && !getsTownArmy)
		return false;

	const auto terrain = aiNk.cc->getTile(town.visitablePos())->getTerrainID();
	const uint64_t gained = getsTownArmy && ownArmy ? aiNk.armyManager->howManyReinforcementsCanGet(hero, army, townArmy, terrain) : 0;
	uint64_t strength = getHeroArmyStrengthWithCommander(hero, armyAfterBuying) + gained;

	if(reinforcement)
	{
		// the defender takes the town army first and leaves nothing of it for morale, creatures are left out only
		// when the helper hands over his army. What is bought may need more slots than there are
		TemporaryArmy together;
		const TemporaryArmy nothing;
		const CCreatureSet * taken = getsTownArmy && ownArmy ? townArmy : &nothing;

		for(const auto * part : {armyAfterBuying, taken})
		{
			for(const auto & [slot, stack] : part->Slots())
			{
				const auto target = together.getSlotFor(stack->getCreature());
				if(target.validSlot())
					together.addToSlot(target, stack->getCreatureID(), stack->getCount());
			}
		}

		TemporaryArmy handedOver;

		for(const auto & slot : aiNk.armyManager->getBestArmy(hero, &together, reinforcement->heroArmy, terrain))
			handedOver.setCreature(handedOver.getFreeSlot(), slot.creature->getId(), slot.count);

		strength = getHeroArmyStrengthWithCommander(hero, &handedOver);
		strength -= std::min(strength, reinforcement->getTotalArmyLoss());
	}

	// the visitor of a town without a garrison hero fights behind the walls too
	const bool behindWalls = garrisonHero == hero || canReplaceGarrisonHero(town, aiNk);
	const double walls = behindWalls ? Goals::getTownWallAdvantage(town) : 1.0;

	return Goals::isTownDefenceSufficient(
		normalizeHeroStrength(hero->getHeroStrength()) * (strength - std::min(strength, armyLoss)) * walls,
		threat,
		aiNk.settings->getSafeAttackRatio());
}

struct Force
{
	const CGHeroInstance * hero;
	uint64_t strength; ///< of the hero and his own army: the smallest force is the cheapest one
	uint64_t purchase;
	std::vector<const CGHeroInstance *> heroes; ///< the defender and the heroes who bring him their armies
	std::shared_ptr<const AIPath> reinforcement; ///< see TownDefence
	const CGHeroInstance * roomFor; ///< see TownDefence
	std::shared_ptr<const CCreatureSet> bought; ///< see TownDefence
	TResources cost; ///< of what is bought
};

/// The weakest hero who holds the town against the threat, alone or with what can be bought there
std::optional<Force> findCheapestDefender(
	const CGTownInstance & town,
	const HitMapInfo & threat,
	const Purchase & everything,
	const TResources & resources,
	const CGHeroInstance * lockedDefender,
	const std::set<const CGHeroInstance *> & assigned,
	const Nullkiller & aiNk)
{
	std::optional<Force> result;

	const auto consider = [&](
		const CGHeroInstance * hero,
		const CCreatureSet * army,
		uint64_t armyLoss,
		const AIPath * reinforcement,
		std::vector<const CGHeroInstance *> heroes)
	{
		const double heroStrength = normalizeHeroStrength(hero->getHeroStrength());
		const uint64_t brought = reinforcement ? getBroughtArmy(town, hero, army, *reinforcement, aiNk) : 0;
		// without a garrison hero the purchase joins the town army first, a hero who is sent there or helped
		// has to have a slot for all of it
		const bool mustMerge = !town.getGarrisonHero() && (reinforcement || hero != town.getVisitingHero());
		Force force{hero, static_cast<uint64_t>(heroStrength * (getHeroArmyStrengthWithCommander(hero, army) + brought)), 0, std::move(heroes),
			nullptr, mustMerge ? hero : nullptr, nullptr, {}};

		if(!canHold(town, hero, army, armyLoss, nullptr, reinforcement, threat, aiNk))
		{
			Purchase purchase = everything;

			// what he has no slot for stays for sale
			if(mustMerge && everything.value && !hero->canBeMergedWith(*everything.army))
				purchase = planPurchase(town, resources, std::numeric_limits<uint64_t>::max(), aiNk, hero);

			if(!purchase.value || !canHold(town, hero, army, armyLoss, purchase.army.get(), reinforcement, threat, aiNk))
				return;

			force.purchase = purchase.value;
			force.bought = purchase.army;
			force.cost = purchase.cost;
		}

		if(!result || force.strength < result->strength)
		{
			if(reinforcement)
				force.reinforcement = std::make_shared<AIPath>(*reinforcement);

			result = std::move(force);
		}
	};

	const auto paths = aiNk.pathfinder->getPathInfo(town.visitablePos());

	const auto canBeSent = [&](const AIPath & path)
	{
		const auto * hero = path.targetHero;

		if(path.getFirstBlockedAction() || aiNk.arePathHeroesLocked(path))
			return false;

		if(hero->isGarrisoned() && hero->getVisitedTown() && !aiNk.canSwapGarrisonHero(hero->getVisitedTown()))
			return false;

		return std::ranges::none_of(assigned, [&path](const CGHeroInstance * other) { return path.containsHero(other); });
	};

	// the other hero of the town hands over his army without moving, one from outside needs the free place in the town
	const auto canReinforce = [&](const CGHeroInstance * defender, const AIPath & path)
	{
		const auto * helper = path.targetHero;

		if(helper == defender || path.turn() != 0 || path.exchangeCount != 1 || assigned.contains(helper))
			return false;

		// a visiting defender moves to the garrison, where ExchangeSwapTownHeroes dismisses a town army he can not merge with
		if(!defender->canBeMergedWith(town))
			return false;

		// a visiting defender takes his place in the garrison
		if(helper == town.getGarrisonHero())
			return canReplaceGarrisonHero(town, aiNk);

		return helper == town.getVisitingHero()
			|| (!(town.getGarrisonHero() && town.getVisitingHero()) && canBeSent(path));
	};

	std::vector<const CGHeroInstance *> townHeroes;

	for(const auto * hero : {town.getGarrisonHero(), town.getVisitingHero()})
	{
		if(hero && hero->getOwner() == aiNk.playerID && !assigned.contains(hero) && (!lockedDefender || hero == lockedDefender))
			townHeroes.push_back(hero);
	}

	for(const auto * hero : townHeroes)
		consider(hero, hero, 0, nullptr, {hero});

	const auto * visitor = town.getVisitingHero();

	// no hero from outside becomes the defender where the garrison hero stays, an ally is in the town or both places are taken
	const bool canEnter = !lockedDefender && canReplaceGarrisonHero(town, aiNk)
		&& (!visitor || (visitor->getOwner() == aiNk.playerID && !town.getGarrisonHero()));

	for(const auto & path : paths)
	{
		const auto * hero = path.targetHero;

		if(!canEnter || path.turn() != 0 || hero == town.getGarrisonHero() || hero == town.getVisitingHero())
			continue;

		if(!hero->canBeMergedWith(town) || !canBeSent(path))
			continue;

		std::vector<const CGHeroInstance *> heroes = {hero};

		for(const auto & node : path.nodes)
			heroes.push_back(node.targetHero);

		consider(hero, path.heroArmy, path.getTotalArmyLoss(), nullptr, std::move(heroes));
	}

	// a second hero hands over his army only where no hero holds the town without it
	if(result)
		return result;

	for(const auto * hero : townHeroes)
	{
		for(const auto & path : paths)
		{
			if(canReinforce(hero, path))
				consider(hero, hero, 0, &path, {hero, path.targetHero});
		}
	}

	return result;
}
}

const TownDefence * DefencePlan::find(const CGTownInstance * town) const
{
	const auto found = std::ranges::find(towns, town, &TownDefence::town);

	return found == towns.end() ? nullptr : &*found;
}

const CGHeroInstance * DefencePlan::defenderOf(const CGTownInstance * town) const
{
	const auto * defence = find(town);

	return defence ? defence->defender : nullptr;
}

bool DefencePlan::isCounted(ObjectInstanceID enemy) const
{
	return std::ranges::any_of(towns, [enemy](const TownDefence & defence)
	{
		return defence.threat.heroPtr.idOrNone() == enemy;
	});
}

bool isHeldByPath(const TownDefence & defence, const AIPath & path, const Nullkiller & aiNk)
{
	return canHold(*defence.town, path.targetHero, path.heroArmy, path.getTotalArmyLoss(), defence.bought.get(), nullptr, defence.threat, aiNk);
}

DefencePlan assignTownDefenders(const Nullkiller & aiNk)
{
	const float safeAttackRatio = aiNk.settings->getSafeAttackRatio();
	const RewardEvaluator evaluator(&aiNk);
	std::vector<std::pair<std::tuple<bool, float, int>, const CGTownInstance *>> towns;

	// a locked defender stays in his town, so those towns come first and the most valuable of the rest after them
	for(const auto * town : aiNk.cc->getTownsInfo())
		towns.push_back({{findLockedDefender(*town, aiNk) != nullptr, evaluator.getStrategicalValue(town), town->fortLevel()}, town});

	std::ranges::stable_sort(towns, std::greater<>(), [](const auto & entry) { return entry.first; });

	DefencePlan plan;
	std::set<const CGHeroInstance *> assigned;
	TResources resources = aiNk.getFreeResources();

	for(const auto & [value, town] : towns)
	{
		const auto townDefence = Goals::estimateTownDefence(*town, nullptr);
		auto assaults = findAssaults(getTownThreatsForDefenderReservation(town, &aiNk), safeAttackRatio);

		std::erase_if(assaults, [&](const Assault & assault)
		{
			return plan.isCounted(assault.enemy) || Goals::isTownDefenceSufficient(townDefence, assault.threat, safeAttackRatio);
		});

		if(assaults.empty())
			continue;

		const auto strongest = std::ranges::max_element(assaults, {}, [safeAttackRatio](const Assault & assault)
		{
			return Goals::requiredTownDefence(assault.threat, safeAttackRatio);
		});
		const auto * lockedDefender = findLockedDefender(*town, aiNk);
		const auto * garrisonHero = town->getGarrisonHero();

		// the garrison is bought before a hero is taken for the defence
		if(!lockedDefender && !garrisonHero)
		{
			const uint64_t deficit = armyNeeded(*town, strongest->threat, safeAttackRatio) - town->estimateCombatValue();
			const auto purchase = planPurchase(*town, resources, deficit, aiNk);

			if(purchase.value >= deficit)
			{
				plan.towns.push_back({town, nullptr, strongest->threat, deficit, nullptr, {}, nullptr});
				resources -= purchase.cost;
				continue;
			}
		}

		const bool canBuy = !garrisonHero || garrisonHero->getOwner() == aiNk.playerID;
		const auto everything = canBuy
			? planPurchase(*town, resources, std::numeric_limits<uint64_t>::max(), aiNk)
			: Purchase{};
		const auto force = findCheapestDefender(*town, strongest->threat, everything, resources, lockedDefender, assigned, aiNk);

		if(!force)
			continue;

		plan.towns.push_back({town, force->hero, strongest->threat, force->purchase, force->bought, force->heroes, force->reinforcement, force->roomFor});
		assigned.insert(force->heroes.begin(), force->heroes.end());
		resources -= force->cost;
	}

	return plan;
}

uint64_t getTownArmyToKeep(const CGTownInstance & town, const Nullkiller & aiNk)
{
	const float safeAttackRatio = aiNk.settings->getSafeAttackRatio();
	const auto townDefence = Goals::estimateTownDefence(town, nullptr);
	uint64_t result = 0;

	// the threats of the town only: the hit map of its tile does not exist before the first turn
	for(const auto & assault : findAssaults(aiNk.dangerHitMap->getTownThreats(&town), safeAttackRatio))
	{
		if(Goals::isTownDefenceSufficient(townDefence, assault.threat, safeAttackRatio))
			result = std::max(result, armyNeeded(town, assault.threat, safeAttackRatio));
	}

	return result;
}

}
