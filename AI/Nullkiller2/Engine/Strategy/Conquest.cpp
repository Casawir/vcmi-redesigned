/*
 * Conquest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"
#include "Conquest.h"

#include "../../../../lib/json/JsonNode.h"

namespace NK2AI
{

void Conquest::update(
	const std::vector<ConquestCandidate> & candidates,
	ObjectInstanceID strikeHero,
	const std::function<bool(ObjectInstanceID)> & isEnemyTown,
	int today)
{
	std::erase_if(abandoned, [today](const auto & entry){ return entry.second <= today; });

	if(isActive())
	{
		const bool wayFound = std::ranges::any_of(candidates, [this](const ConquestCandidate & way)
		{
			return way.town == town && way.hero == hero;
		});

		if(wayFound)
			lastSeenDay = today;

		// twice the first estimate and two days on top: the hero was held up or the town moved out of reach
		const bool late = today - startDay > 2 * estimatedTurns + 2;
		const bool noWay = today - lastSeenDay > DAYS_WITHOUT_A_WAY;

		if(late || noWay)
		{
			abandoned[town] = today + DAYS_ABANDONED;
		}

		if(late || noWay || hero != strikeHero || !isEnemyTown(town))
		{
			town = ObjectInstanceID();
			hero = ObjectInstanceID();
		}
	}

	if(isActive())
		return;

	const ConquestCandidate * nearest = nullptr;

	for(const auto & way : candidates)
	{
		if(way.hero != strikeHero || abandoned.contains(way.town))
			continue;

		if(!nearest || std::tie(way.turns, way.cost) < std::tie(nearest->turns, nearest->cost))
			nearest = &way;
	}

	if(nearest)
	{
		town = nearest->town;
		hero = nearest->hero;
		startDay = today;
		estimatedTurns = nearest->turns;
		lastSeenDay = today;
	}
}

JsonNode Conquest::toJson() const
{
	JsonNode node;
	node["town"].Integer() = town.getNum();
	node["hero"].Integer() = hero.getNum();
	node["startDay"].Integer() = startDay;
	node["estimatedTurns"].Integer() = estimatedTurns;
	node["lastSeenDay"].Integer() = lastSeenDay;
	for(const auto & [givenUp, until] : abandoned)
	{
		JsonNode entry;
		entry["town"].Integer() = givenUp.getNum();
		entry["until"].Integer() = until;
		node["abandoned"].Vector().push_back(std::move(entry));
	}
	return node;
}

Conquest Conquest::fromJson(const JsonNode & node)
{
	Conquest result;

	// a game saved before the bot kept a town has no node
	if(node.isNull())
		return result;

	result.town = ObjectInstanceID(static_cast<int32_t>(node["town"].Integer()));
	result.hero = ObjectInstanceID(static_cast<int32_t>(node["hero"].Integer()));
	result.startDay = static_cast<int>(node["startDay"].Integer());
	result.estimatedTurns = static_cast<int>(node["estimatedTurns"].Integer());
	result.lastSeenDay = static_cast<int>(node["lastSeenDay"].Integer());
	for(const auto & entry : node["abandoned"].Vector())
		result.abandoned[ObjectInstanceID(static_cast<int32_t>(entry["town"].Integer()))] = static_cast<int>(entry["until"].Integer());
	return result;
}

}
