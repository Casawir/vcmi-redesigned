/*
 * Frontier.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"
#include "Frontier.h"

#include "../Nullkiller.h"
#include "../../AIUtility.h"
#include "../../../../lib/mapObjects/CGTownInstance.h"
#include "../../../../lib/mapObjects/MiscObjects.h"
#include "../../../../lib/mapObjects/Quest.h"
#include "../../../../lib/mapping/TerrainTile.h"

namespace NK2AI
{

namespace
{
/// steps by which the way past a monster has to be shorter, as walking round its guarded square takes a few
constexpr int DETOUR_STEPS = 3;
constexpr int UNREACHED = std::numeric_limits<int>::max();

/// Whether getting past the object takes a fight or a quest which is not fulfilled. Not for monsters.
bool isShut(const Nullkiller & ai, const CGObjectInstance * object)
{
	if(object->ID == Obj::GARRISON || object->ID == Obj::GARRISON2)
		return !isObjectPassable(&ai, object) && dynamic_cast<const CArmedInstance *>(object)->estimateCombatValue() > 0;

	if(!isQuestBlocker(object))
		return false;

	const auto * quest = object->asQuestSource()->getActiveQuest();

	if(!quest)
		return !isObjectPassable(&ai, object);

	const auto heroes = ai.cc->getHeroesInfo();

	// a hero who fulfils the quest removes the guard on a visit, such as a border guard whose key the player has
	if(object->isBlockedVisitable())
		return !vstd::contains_if(heroes, [quest](const CGHeroInstance * hero) { return quest->checkQuest(hero); });

	// a toll gate charges on every pass, and what another gate asks for can depend on the hero, not only the player
	return quest->isToll() || !vstd::contains_if(heroes, [object](const CGHeroInstance * hero) { return object->passableFor(hero); });
}
}

std::map<ObjectInstanceID, GuardOpening> findGuardOpenings(const Nullkiller & ai, const std::set<ObjectInstanceID> & guards)
{
	const auto & cc = *ai.cc;
	const int3 size = cc.getMapSize();
	const size_t tileCount = static_cast<size_t>(size.x) * size.y * size.z;
	const auto index = [&size](const int3 & tile)
	{
		return (static_cast<size_t>(tile.z) * size.y + tile.y) * size.x + tile.x;
	};

	std::vector<bool> walkable(tileCount);
	for(int3 tile(0, 0, 0); tile.z < size.z; ++tile.z)
	{
		for(tile.y = 0; tile.y < size.y; ++tile.y)
		{
			for(tile.x = 0; tile.x < size.x; ++tile.x)
			{
				const auto * terrain = cc.tryGetTile(tile);
				walkable[index(tile)] = !terrain || (terrain->entrableTerrain(true, false) && (!terrain->blocked() || terrain->visitable()));
			}
		}
	}

	std::vector<int> monstersAround(tileCount, 0);
	std::vector<ObjectInstanceID> guardOfTile(tileCount);
	std::multimap<size_t, int3> teleports;

	for(const auto id : ai.memory->visitableObjs)
	{
		const auto * object = cc.tryGetObj(id);
		if(!object || !cc.isVisible(object->visitablePos()))
			continue;

		if(object->ID == Obj::MONSTER)
		{
			for(int dx = -1; dx <= 1; ++dx)
			{
				for(int dy = -1; dy <= 1; ++dy)
				{
					const int3 tile = object->visitablePos() + int3(dx, dy, 0);
					if(!cc.isInTheMap(tile))
						continue;

					++monstersAround[index(tile)];
					if(guards.contains(id))
						guardOfTile[index(tile)] = id;
				}
			}
		}
		else if(object->ID == Obj::MONOLITH_TWO_WAY || object->ID == Obj::SUBTERRANEAN_GATE)
		{
			const auto * teleport = dynamic_cast<const CGTeleport *>(object);
			for(const auto exitId : cc.getTeleportChannelExits(teleport->channel))
			{
				const auto * exit = cc.tryGetObj(exitId);
				if(exit && exit != object && cc.isVisible(exit->visitablePos()))
					teleports.emplace(index(object->visitablePos()), exit->visitablePos());
			}
		}
		else if(isShut(ai, object))
		{
			walkable[index(object->visitablePos())] = false;
		}
	}

	// breadth first from starts which lie different numbers of steps away, the nearest first
	const auto flood = [&](std::multimap<int, int3> & starts, std::vector<int> & steps, const auto & enter)
	{
		std::deque<int3> queue;

		while(!starts.empty() || !queue.empty())
		{
			int3 from;

			if(!starts.empty() && (queue.empty() || starts.begin()->first <= steps[index(queue.front())]))
			{
				const auto [distance, start] = *starts.begin();
				starts.erase(starts.begin());

				if(steps[index(start)] < distance)
					continue;

				from = start;
				steps[index(from)] = distance;
			}
			else
			{
				from = queue.front();
				queue.pop_front();
			}

			const auto step = [&](const int3 & to)
			{
				if(cc.isInTheMap(to) && walkable[index(to)] && steps[index(to)] == UNREACHED && enter(index(from), to))
				{
					steps[index(to)] = steps[index(from)] + 1;
					queue.push_back(to);
				}
			};

			for(const int3 & direction : int3::getDirs())
				step(from + direction);

			const auto exits = teleports.equal_range(index(from));
			for(auto exit = exits.first; exit != exits.second; ++exit)
				step(exit->second);
		}
	};

	std::vector<int> freeSteps(tileCount, UNREACHED);
	std::multimap<int, int3> starts;

	for(const auto * hero : cc.getHeroesInfo())
		starts.emplace(0, hero->visitablePos());
	for(const auto * town : cc.getTownsInfo())
		starts.emplace(0, town->visitablePos());

	// the ground which needs no fight
	flood(starts, freeSteps, [&](size_t from, const int3 & to)
	{
		return monstersAround[index(to)] == 0;
	});

	// a tile of a guarded square is as far as the nearest free tile next to it
	for(int3 tile(0, 0, 0); tile.z < size.z; ++tile.z)
	{
		for(tile.y = 0; tile.y < size.y; ++tile.y)
		{
			for(tile.x = 0; tile.x < size.x; ++tile.x)
			{
				const size_t i = index(tile);
				// a tile next to two monsters takes two fights
				if(!walkable[i] || monstersAround[i] != 1 || !guardOfTile[i].hasValue())
					continue;

				int distance = freeSteps[i];
				for(const int3 & direction : int3::getDirs())
				{
					const int3 next = tile + direction;
					if(cc.isInTheMap(next) && freeSteps[index(next)] != UNREACHED)
						vstd::amin(distance, freeSteps[index(next)] + 1);
				}

				if(distance != UNREACHED)
					starts.emplace(distance, tile);
			}
		}
	}

	// from all the guarded squares at once, so each tile counts for the nearest guard only
	std::vector<int> guardSteps(tileCount, UNREACHED);
	std::map<ObjectInstanceID, GuardOpening> openings;

	flood(starts, guardSteps, [&](size_t from, const int3 & to)
	{
		const size_t i = index(to);

		// the rest of the same guarded square is crossed without another fight
		if(monstersAround[i])
			return monstersAround[i] == 1 && guardOfTile[i] == guardOfTile[from];

		if(freeSteps[i] - DETOUR_STEPS <= guardSteps[from] + 1)
			return false;

		guardOfTile[i] = guardOfTile[from];
		auto & opening = openings[guardOfTile[i]];
		++opening.tiles;

		if(cc.isVisible(to))
		{
			const auto * town = findObjectOfType(cc.getVisitableObjs(to), Obj::TOWN);
			if(town && cc.getPlayerRelations(ai.playerID, town->getOwner()) == PlayerRelations::ENEMIES)
				++opening.towns;
		}
		return true;
	});

	return openings;
}

}
