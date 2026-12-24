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

/// Allied AI players send their spare resources to one of them, so that the team has one strong army
class TeamChampion
{
public:
	/// The ally this player sends its spare resources to; empty for a human player, that ally itself and without an AI ally
	static std::optional<PlayerColor> receiverFor(const CCallback & cc, PlayerColor player);

	/// What a helper keeps for its own buildings, heroes and creatures
	static TResources keptByHelper();

	/// Sends everything free above keptByHelper() through a marketplace in an own town
	static void sendSpareResources(Nullkiller & ai);
};

}
