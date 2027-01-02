/*
 * TeamChampion.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"
#include "TeamChampion.h"

#include "../AIUtility.h"
#include "../Analyzers/ArmyManager.h"

#include "../../../lib/CPlayerState.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/StartInfo.h"
#include "../../../lib/callback/CCallback.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
#include "../../../lib/entities/artifact/ArtifactUtils.h"
#include "../../../lib/entities/artifact/CArtifact.h"
#include "../../../lib/entities/artifact/CArtifactInstance.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapping/TerrainTile.h"
#include "../../../lib/mapObjects/CGTownInstance.h"

namespace NK2AI
{

std::optional<PlayerColor> TeamChampion::receiverFor(const CCallback & cc, PlayerColor player)
{
	std::optional<PlayerColor> champion;
	size_t championTowns = 0;
	int candidates = 0;

	// a human player keeps everything, also while the AI plays for them (gosolo)
	if(!cc.getStartInfo()->playerInfos.at(player).isControlledByAI())
		return std::nullopt;

	// ordered by colour, so every member of the team picks the same one
	for(const auto & [color, settings] : cc.getStartInfo()->playerInfos)
	{
		if(!settings.isControlledByAI() || cc.getPlayerStatus(color) != EPlayerStatus::INGAME
		   || cc.getPlayerRelations(player, color) == PlayerRelations::ENEMIES)
			continue;

		++candidates;
		const auto towns = cc.getPlayerState(color)->getTowns().size();

		if(!champion || towns > championTowns)
		{
			champion = color;
			championTowns = towns;
		}
	}

	if(candidates < 2 || champion == player)
		return std::nullopt;

	return champion;
}

TResources TeamChampion::keptByHelper()
{
	TResources kept;

	for(const auto resource : LIBRARY->resourceTypeHandler->getAllObjects())
		kept[resource] = 10;

	kept[EGameResID::WOOD] = 20;
	kept[EGameResID::ORE] = 20;
	kept[EGameResID::GOLD] = 5000;
	return kept;
}

TResources TeamChampion::championStock()
{
	TResources stock;

	for(const auto resource : LIBRARY->resourceTypeHandler->getAllObjects())
		stock[resource] = 15;

	stock[EGameResID::WOOD] = 30;
	stock[EGameResID::ORE] = 30;
	stock[EGameResID::GOLD] = 15000;
	return stock;
}

void TeamChampion::sendSpareResources(Nullkiller & ai)
{
	const auto champion = receiverFor(*ai.cc, ai.playerID);

	if(!champion)
		return;

	const auto towns = ai.cc->getTownsInfo();
	const auto market = std::ranges::find_if(towns, [](const CGTownInstance * town)
	{
		return town->hasBuiltResourceMarketplace();
	});

	if(market == towns.end())
		return;

	const TResources kept = keptByHelper();
	const TResources free = ai.getFreeResources();
	const TResources needed = ai.buildAnalyzer->getPendingCosts();
	const TResources wanted = championStock();
	const TResources held = ai.cc->getPlayerState(*champion)->resources;
	std::vector<TradeItemSell> resources;
	std::vector<TradeItemBuy> receivers;
	std::vector<ui32> amounts;

	for(const auto resource : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		const auto spare = free[resource] - std::max(kept[resource], needed[resource]);
		const auto amount = std::min(spare, wanted[resource] - held[resource]);

		if(amount <= 0)
			continue;

		resources.emplace_back(resource);
		receivers.emplace_back(*champion);
		amounts.push_back(amount);
	}

	if(resources.empty())
		return;

	logAi->info("Sending spare resources to %s", champion->toString());
	ai.cc->trade((*market)->id, EMarketMode::RESOURCE_PLAYER, resources, receivers, amounts);
}

bool TeamChampion::leftForChampion(const CCallback & cc, PlayerColor player, const CGObjectInstance & object)
{
	// objects whose experience or skills go to whoever takes them first; creature banks are not listed,
	// as helpers collect artifacts and resources there
	if(object.ID != Obj::TREASURE_CHEST && object.ID != Obj::SCHOLAR && object.ID != Obj::PANDORAS_BOX)
		return false;

	const auto champion = receiverFor(cc, player);

	if(!champion)
		return false;

	const int3 position = object.visitablePos();
	const auto distance = [&position](const CGObjectInstance * place) -> uint32_t
	{
		const int3 from = place->visitablePos();
		return from.z == position.z ? from.dist2dSQ(position) : std::numeric_limits<uint32_t>::max();
	};

	auto championDistance = std::numeric_limits<uint32_t>::max();
	auto ownDistance = std::numeric_limits<uint32_t>::max();

	for(const auto * town : cc.getPlayerState(*champion)->getTowns())
		vstd::amin(championDistance, distance(town));

	if(const auto * hero = heroToFeed(cc, player))
		vstd::amin(championDistance, distance(hero));

	for(const auto * town : cc.getPlayerState(player)->getTowns())
		vstd::amin(ownDistance, distance(town));

	return championDistance < ownDistance;
}

const CGHeroInstance * TeamChampion::heroToFeed(const CCallback & cc, PlayerColor player)
{
	const auto champion = receiverFor(cc, player);

	if(!champion)
		return nullptr;

	auto heroes = cc.getPlayerState(*champion)->getHeroes();
	std::erase_if(heroes, [](const CGHeroInstance * hero)
	{
		return hero->isGarrisoned();
	});

	if(heroes.empty())
		return nullptr;

	return *std::ranges::max_element(heroes, {}, [](const CGHeroInstance * hero)
	{
		return hero->getArmyStrength();
	});
}

namespace
{
struct Transfer
{
	SlotID from;
	SlotID to;
	int count;
	int total; // in the receiving stack afterwards
	uint64_t strength;
};
}

/// The stacks `giver` hands to the ally's hero. Stacks of an ally can not be moved aside,
/// so a creature goes only into a matching or an empty slot
static std::vector<Transfer> planTransfers(const Nullkiller & ai, const CGHeroInstance * receiver, const CCreatureSet & giver, const TerrainId & terrain)
{
	const uint64_t strength = giver.getArmyStrength();
	uint64_t spare = strength > TeamChampion::KEPT_ARMY ? strength - TeamChampion::KEPT_ARMY : 0;
	// the creatures of the strongest army the two heroes could form, morale included
	const auto best = ai.armyManager->getBestArmy(receiver, receiver, &giver, terrain);
	std::array<const CCreature *, GameConstants::ARMY_SIZE> army{};
	std::array<int, GameConstants::ARMY_SIZE> counts{};

	for(const auto & [slot, stack] : receiver->Slots())
	{
		army.at(slot.getNum()) = receiver->getCreature(slot);
		counts.at(slot.getNum()) = receiver->getStackCount(slot);
	}

	std::vector<SlotID> offered;

	for(const auto & [slot, stack] : giver.Slots())
		offered.push_back(slot);

	// the strongest creatures go first, so the helper keeps cheap ones
	std::ranges::stable_sort(offered, std::greater<>(), [&](SlotID slot)
	{
		return giver.getCreature(slot)->getAIValue();
	});

	std::vector<Transfer> transfers;
	int stacksLeft = giver.stacksCount();

	for(const auto from : offered)
	{
		const auto * creature = giver.getCreature(from);
		auto target = std::ranges::find(army, creature);

		if(target == army.end() && vstd::contains_if(best, [creature](const SlotInfo & slot) { return slot.creature == creature; }))
			target = std::ranges::find(army, nullptr);

		if(target == army.end())
			continue;

		const uint64_t unitStrength = std::max(1, creature->getAIValue());
		const int owned = giver.getStackCount(from);
		int count = static_cast<int>(std::min<uint64_t>(owned, spare / unitStrength));

		if(stacksLeft == 1)
			count = std::min(count, owned - 1); // a hero keeps at least one creature

		if(count <= 0)
			continue;

		const auto to = static_cast<int>(target - army.begin());
		*target = creature;
		counts.at(to) += count;
		spare -= count * unitStrength;
		stacksLeft -= count == owned;
		transfers.push_back({from, SlotID(to), count, counts.at(to), count * unitStrength});
	}

	return transfers;
}

uint64_t TeamChampion::handOverStrength(const Nullkiller & ai, const CGHeroInstance * receiver, const CCreatureSet & giver, const TerrainId & terrain)
{
	uint64_t result = 0;

	for(const auto & transfer : planTransfers(ai, receiver, giver, terrain))
		result += transfer.strength;

	return result;
}

static void feedCreatures(Nullkiller & ai, const CGHeroInstance * receiver, const CGHeroInstance * giver)
{
	const auto terrain = ai.cc->getTile(giver->visitablePos())->getTerrainID();

	for(const auto & transfer : planTransfers(ai, receiver, *giver, terrain))
	{
		if(transfer.count == giver->getStackCount(transfer.from))
			ai.cc->mergeOrSwapStacks(giver, receiver, transfer.from, transfer.to);
		else
			ai.cc->splitStack(giver, receiver, transfer.from, transfer.to, transfer.total);
	}
}

std::vector<TeamChampion::ArtifactHandOver> TeamChampion::artifactsToHandOver(const CGHeroInstance * receiver, const CGHeroInstance * giver)
{
	using Scored = std::pair<int64_t, const CArtifactInstance *>;

	const auto bestFirst = [receiver](const std::vector<const CArtifactInstance *> & artifacts)
	{
		std::vector<Scored> scored;

		for(const auto * artifact : artifacts)
			scored.emplace_back(getArtifactScoreForHero(receiver, artifact), artifact);

		std::ranges::stable_sort(scored, std::greater<>(), [](const Scored & entry) { return entry.first; });
		return scored;
	};

	// score of the best artifact the receiver has for a slot, where it differs from the worn one
	std::map<ArtifactPosition, int64_t> held;

	// puts the artifact into the slot it improves most
	const auto claim = [&](const Scored & entry) -> std::optional<ArtifactHandOver>
	{
		const auto & [score, artifact] = entry;
		std::optional<ArtifactHandOver> result;

		for(const auto slot : artifact->getType()->getPossibleSlots().at(receiver->bearerType()))
		{
			// war machines and the spellbook stay with their hero
			if(!ArtifactUtils::isSlotEquipment(slot) || slot == ArtifactPosition::SPELLBOOK
				|| (slot >= ArtifactPosition::MACH1 && slot <= ArtifactPosition::MACH4) || !artifact->canBePutAt(receiver, slot, true))
				continue;

			const auto * worn = receiver->getSlot(slot);
			const bool occupied = worn && worn->getArt();

			if(!occupied && !receiver->isPositionFree(slot))
				continue;

			// a combined artifact changes hands only to be worn at once: packed, it leaves the slots
			// of its other parts looking free and later artifacts would fill them
			if(artifact->getType()->isCombined() && !receiver->isPositionFree(slot))
				continue;

			const int64_t current = held.count(slot) ? held.at(slot) : (occupied ? getArtifactScoreForHero(receiver, worn->getArt()) : 0);
			const int64_t gain = score - current;

			if(gain > 0 && (!result || gain > result->gain))
				result = ArtifactHandOver{artifact, slot, gain};
		}

		if(result)
			held[result->slot] = score;

		return result;
	};

	// a set the ally's hero will put on in its own turn: anything equipped before that could take
	// one of its slots, so nothing changes hands until then
	for(const auto & info : receiver->artifactsInBackpack)
	{
		const auto * artifact = info.getArt();

		if(!artifact->getType()->isCombined())
			continue;

		const int64_t score = getArtifactScoreForHero(receiver, artifact);

		// as AIGateway::pickBestArtifacts decides: into a free slot, or in place of a weaker artifact
		if(std::ranges::any_of(artifact->getType()->getPossibleSlots().at(receiver->bearerType()), [&](ArtifactPosition slot)
		{
			if(!ArtifactUtils::isSlotEquipment(slot) || !artifact->canBePutAt(receiver, slot, true))
				return false;

			const auto * worn = receiver->getSlot(slot);
			return receiver->isPositionFree(slot) || (worn && worn->getArt() && score > getArtifactScoreForHero(receiver, worn->getArt()));
		}))
			return {};
	}

	std::vector<const CArtifactInstance *> packed;

	for(const auto & info : receiver->artifactsInBackpack)
		packed.push_back(info.getArt());

	// what the ally's hero was given earlier counts, although it is not equipped yet
	for(const auto & entry : bestFirst(packed))
		claim(entry);

	std::vector<const CArtifactInstance *> offered;

	for(const auto & [slot, info] : giver->artifactsWorn)
	{
		if(!info.locked && info.getArt() && ArtifactUtils::isSlotEquipment(slot))
			offered.push_back(info.getArt());
	}

	for(const auto & info : giver->artifactsInBackpack)
		offered.push_back(info.getArt());

	std::vector<ArtifactHandOver> result;

	for(const auto & entry : bestFirst(offered))
	{
		if(const auto handOver = claim(entry))
			result.push_back(*handOver);
	}

	return result;
}

static void feedArtifacts(Nullkiller & ai, const CGHeroInstance * receiver, const CGHeroInstance * giver)
{
	for(const auto & handOver : TeamChampion::artifactsToHandOver(receiver, giver))
	{
		// a combined artifact handed over before this one may have taken its slot too
		if(!handOver.artifact->canBePutAt(receiver, handOver.slot, true))
			continue;

		// an ally's worn artifact can not be replaced, so a better one goes to the backpack to be equipped later
		const auto target = receiver->isPositionFree(handOver.slot) ? handOver.slot : ArtifactPosition(ArtifactPosition::BACKPACK_START);
		ai.cc->swapArtifacts(ArtifactLocation(giver->id, giver->getArtPos(handOver.artifact)), ArtifactLocation(receiver->id, target));
	}
}

void TeamChampion::feed(Nullkiller & ai, const CGHeroInstance * receiver, const CGHeroInstance * giver)
{
	logAi->info("Hero %s supplies the ally's hero %s", giver->getNameTextID(), receiver->getNameTextID());
	feedCreatures(ai, receiver, giver);
	feedArtifacts(ai, receiver, giver);
}

}
