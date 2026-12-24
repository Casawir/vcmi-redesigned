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

#include "../../../lib/CPlayerState.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/StartInfo.h"
#include "../../../lib/callback/CCallback.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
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
	std::vector<TradeItemSell> resources;
	std::vector<TradeItemBuy> receivers;
	std::vector<ui32> amounts;

	for(const auto resource : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		const auto spare = free[resource] - kept[resource];

		if(spare <= 0)
			continue;

		resources.emplace_back(resource);
		receivers.emplace_back(*champion);
		amounts.push_back(spare);
	}

	if(resources.empty())
		return;

	logAi->info("Sending spare resources to %s", champion->toString());
	ai.cc->trade((*market)->id, EMarketMode::RESOURCE_PLAYER, resources, receivers, amounts);
}

}
