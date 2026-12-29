/*
* DefenceAllocator.h, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#pragma once

#include "../../AIUtility.h"
#include "../../Analyzers/DangerHitMapAnalyzer.h"

namespace NK2AI
{

class Nullkiller;
struct AIPath;

/// What holds one town against one enemy army this turn
struct TownDefence
{
	const CGTownInstance * town = nullptr;
	const CGHeroInstance * defender = nullptr; ///< nullptr when the town army holds the town once `purchase` is bought
	HitMapInfo threat; ///< the strongest threat of the enemy hero counted against this town
	uint64_t purchase = 0; ///< AI value of the creatures to buy in the town first
	std::shared_ptr<const CCreatureSet> bought; ///< the army of the town after the purchase the defender needs
	std::vector<const CGHeroInstance *> heroes; ///< the defender and the heroes who bring him their armies
	std::shared_ptr<const AIPath> reinforcement; ///< the path of the hero who hands his army to a defender in the town
	const CGHeroInstance * roomFor = nullptr; ///< the defender who has to merge with the town army, purchases leave him slots
};

struct DefencePlan
{
	std::vector<TownDefence> towns;

	const TownDefence * find(const CGTownInstance * town) const;
	const CGHeroInstance * defenderOf(const CGTownInstance * town) const;
	bool isCounted(ObjectInstanceID enemy) const;
};

/// Counts each enemy hero within a turn of the towns against one town only: the most valuable one which can be held.
/// A town gets the least force which holds it, and nothing if no force does
DefencePlan assignTownDefenders(const Nullkiller & aiNk);

/// Whether the assigned defender holds the town if he takes this path to it
bool isHeldByPath(const TownDefence & defence, const AIPath & path, const Nullkiller & aiNk);

/// AI value the town army needs to go on holding the town against the enemies in reach, 0 if it holds against none
uint64_t getTownArmyToKeep(const CGTownInstance & town, const Nullkiller & aiNk);

}
