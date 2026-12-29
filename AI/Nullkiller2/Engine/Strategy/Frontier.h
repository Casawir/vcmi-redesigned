/*
 * Frontier.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#pragma once

#include "../../../../lib/constants/EntityIdentifiers.h"

namespace NK2AI
{

class Nullkiller;

/// the share of his army a main hero may lose to a neutral guard in order to get past it
constexpr float breakthroughArmyLossRatio = 0.25f;

/// What lies past a monster: the way through its guarded square is shorter than any way without a fight
struct GuardOpening
{
	int tiles = 0;
	int towns = 0; ///< neutral and enemy towns, included in tiles
};

/// Openings of the given monsters, with ways counted from the own heroes and towns. Tiles under the fog count as walkable.
std::map<ObjectInstanceID, GuardOpening> findGuardOpenings(const Nullkiller & ai, const std::set<ObjectInstanceID> & guards);

}
