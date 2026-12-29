/*
 * Conquest.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#pragma once

#include "../../../../lib/constants/EntityIdentifiers.h"

class JsonNode;

namespace NK2AI
{

/// A safe way of a hero to an enemy town
struct ConquestCandidate
{
	ObjectInstanceID town;
	ObjectInstanceID hero;
	int turns = 0; ///< turns until the hero arrives, 0 is this turn
	float cost = 0;
};

/// The enemy town which the strongest hero marches on, kept from turn to turn
struct Conquest
{
	/// days without a safe way to the town after which it is given up
	static constexpr int DAYS_WITHOUT_A_WAY = 2;
	/// days for which a town that was given up is not chosen again
	static constexpr int DAYS_ABANDONED = 7;

	ObjectInstanceID town;
	ObjectInstanceID hero;
	int startDay = 0;
	int estimatedTurns = 0;
	int lastSeenDay = 0; ///< last day with a safe way to the town
	std::map<ObjectInstanceID, int> abandoned; ///< given up town -> first day on which it may be chosen again

	bool isActive() const { return town.hasValue(); }

	/// Keeps or drops the current town, then takes the nearest one when there is none
	void update(
		const std::vector<ConquestCandidate> & candidates,
		ObjectInstanceID strikeHero,
		const std::function<bool(ObjectInstanceID)> & isEnemyTown,
		int today);

	JsonNode toJson() const;
	static Conquest fromJson(const JsonNode & node);
};

}
