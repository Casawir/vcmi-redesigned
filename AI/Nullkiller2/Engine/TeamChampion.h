/*
 * TeamChampion.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#pragma once

#include "Nullkiller.h"

namespace NK2AI
{

/// Allied AI players send resources, creatures and artifacts to one of them, so that the team has one strong army
class TeamChampion
{
public:
	/// An artifact a helper's hero would hand over: the slot it is for and how much it beats what the ally's hero has there
	struct ArtifactHandOver
	{
		const CArtifactInstance * artifact;
		ArtifactPosition slot;
		int64_t gain;
	};

	/// Army strength a helper's hero keeps to itself, enough to go on taking mines
	static constexpr uint64_t KEPT_ARMY = 15000;

	/// The ally this player sends its spare resources to; empty for a human player, that ally itself and without an AI ally
	static std::optional<PlayerColor> receiverFor(const CCallback & cc, PlayerColor player);

	/// The least a helper keeps for its own buildings, heroes and creatures
	static TResources keptByHelper();

	/// The stock of the champion up to which helpers send resources
	static TResources championStock();

	/// Sends what is free above keptByHelper() and above what the own towns still need, through a marketplace in an own town
	static void sendSpareResources(Nullkiller & ai);

	/// Whether a helper leaves the object to the champion: a chest, scholar or Pandora's box
	/// nearer to the champion than to any town of the helper
	static bool leftForChampion(const CCallback & cc, PlayerColor player, const CGObjectInstance & object);

	/// The champion's strongest hero outside a garrison; nullptr for the champion itself and without such a hero
	static const CGHeroInstance * heroToFeed(const CCallback & cc, PlayerColor player);

	/// Army strength `giver` could hand to the ally's hero now: 0 when no spare creature fits into its slots
	static uint64_t handOverStrength(const Nullkiller & ai, const CGHeroInstance * receiver, const CCreatureSet & giver, const TerrainId & terrain);

	/// Better artifacts than the ally's hero wears or already carries, one per slot
	static std::vector<ArtifactHandOver> artifactsToHandOver(const CGHeroInstance * receiver, const CGHeroInstance * giver);

	/// Moves spare creatures and better artifacts to the ally's hero while both are in one exchange
	static void feed(Nullkiller & ai, const CGHeroInstance * receiver, const CGHeroInstance * giver);
};

}
