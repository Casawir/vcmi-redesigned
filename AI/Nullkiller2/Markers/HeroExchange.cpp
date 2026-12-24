/*
* HeroExchange.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#include "StdInc.h"
#include "HeroExchange.h"
#include "../AIGateway.h"
#include "../Engine/Nullkiller.h"
#include "../AIUtility.h"
#include "../Analyzers/ArmyManager.h"
#include "../Engine/TeamChampion.h"
#include "../../../lib/entities/artifact/ArtifactUtils.h"
#include "../../../lib/entities/artifact/CArtifact.h"
#include "../../../lib/entities/artifact/CArtifactInstance.h"
#include "../../../lib/mapping/TerrainTile.h"

namespace NK2AI
{

using namespace Goals;

bool HeroExchange::operator==(const HeroExchange & other) const
{
	return false;
}

std::string HeroExchange::toString() const
{
	return "Hero exchange for " +hero->getNameTextID() + " by " + exchangePath.toString();
}

uint64_t HeroExchange::getReinforcementArmyStrength(const Nullkiller * aiNk) const
{
	assert(exchangePath.targetHero && exchangePath.heroArmy);

	const uint64_t gain = aiNk->armyManager->howManyReinforcementsCanGet(
		hero,
		hero,
		exchangePath.heroArmy,
		aiNk->cc->getTile(exchangePath.targetTile())->getTerrainID());

	// a hero of an ally gets only what the giver can hand over
	if(hero->getOwner() != aiNk->playerID)
	{
		const auto terrain = aiNk->cc->getTile(exchangePath.targetTile())->getTerrainID();
		return std::min(gain, TeamChampion::handOverStrength(*aiNk, hero, *exchangePath.heroArmy, terrain));
	}

	return gain;
}

uint64_t HeroExchange::getArtifactUpgradeValue() const
{
	const CGHeroInstance * receiver = hero;
	const CGHeroInstance * giver = exchangePath.targetHero;

	// a hero of an ally gets only what the giver would hand over
	if(receiver->getOwner() != giver->getOwner())
	{
		uint64_t result = 0;

		for(const auto & handOver : TeamChampion::artifactsToHandOver(receiver, giver))
			result += handOver.gain;

		return result;
	}

	std::vector<std::pair<int64_t, const CArtifactInstance *>> offered;

	const auto offer = [&](const CArtifactInstance * artifact)
	{
		offered.emplace_back(getArtifactScoreForHero(receiver, artifact), artifact);
	};

	for(const auto & [slot, info] : giver->artifactsWorn)
	{
		if(!info.locked && info.getArt() && ArtifactUtils::isSlotEquipment(slot))
			offer(info.getArt());
	}

	for(const auto & info : giver->artifactsInBackpack)
		offer(info.getArt());

	std::ranges::stable_sort(offered, std::greater<>(), [](const auto & entry) { return entry.first; });

	std::set<ArtifactPosition> takenSlots;
	uint64_t result = 0;

	for(const auto & [score, artifact] : offered)
	{
		int64_t bestGain = 0;
		std::optional<ArtifactPosition> bestSlot;

		for(const auto slot : artifact->getType()->getPossibleSlots().at(receiver->bearerType()))
		{
			// war machines and the spellbook do not count towards a delivery
			if(!ArtifactUtils::isSlotEquipment(slot) || slot == ArtifactPosition::SPELLBOOK
				|| (slot >= ArtifactPosition::MACH1 && slot <= ArtifactPosition::MACH4))
				continue;

			if(takenSlots.count(slot) || !artifact->canBePutAt(receiver, slot, true))
				continue;

			const auto * worn = receiver->getSlot(slot);
			const int64_t wornScore = worn && worn->getArt() ? getArtifactScoreForHero(receiver, worn->getArt()) : 0;

			if(score - wornScore > bestGain)
			{
				bestGain = score - wornScore;
				bestSlot = slot;
			}
		}

		if(bestSlot)
		{
			takenSlots.insert(*bestSlot);
			result += bestGain;
		}
	}

	return result;
}

}
