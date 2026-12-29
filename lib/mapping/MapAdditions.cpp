/*
 * MapAdditions.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"
#include "MapAdditions.h"

#include "CMap.h"

#include "../GameLibrary.h"
#include "../json/JsonNode.h"
#include "../mapObjectConstructors/AObjectTypeHandler.h"
#include "../mapObjectConstructors/CObjectClassesHandler.h"
#include "../mapObjectConstructors/CRewardableConstructor.h"
#include "../mapObjects/CGObjectInstance.h"
#include "../mapObjects/ObjectTemplate.h"
#include "../modding/IdentifierStorage.h"
#include "../modding/ModScope.h"
#include "../texts/MetaString.h"

void MapAdditions::applyToHeader(const JsonNode & additions, CMapHeader & header, const std::string & mapName)
{
	if(!additions["name"].String().empty())
	{
		header.name.clear();
		header.name.appendRawString(additions["name"].String());
	}

	// the text of the map follows the addition, so that its translation still applies
	if(!additions["descriptionPrefix"].String().empty())
	{
		MetaString description;
		description.appendRawString(additions["descriptionPrefix"].String());
		description.append(header.description);
		header.description = description;
	}

	if(additions["guardStrengthPercent"].isNull())
		return;

	const auto percent = additions["guardStrengthPercent"].Integer();
	if(percent >= 1 && percent <= 1000)
		header.guardStrengthPercent = static_cast<si32>(percent);
	else
		logMod->error("Additions of map '%s': guardStrengthPercent %d is outside [1, 1000], ignored", mapName, percent);
}

void MapAdditions::addObjects(const JsonNode & additions, CMap & map, IGameInfoCallback * cb, const std::string & mapName)
{
	for(const auto & entry : additions["objects"].Vector())
	{
		const std::string type = entry["type"].String();
		const std::string subtype = entry["subtype"].String();
		const int3 position(entry["x"].Integer(), entry["y"].Integer(), entry["l"].Integer());

		if(!map.isInTheMap(position))
		{
			logMod->error("Additions of map '%s': %s %s at %s is outside the map, skipped", mapName, type, subtype, position.toString());
			continue;
		}

		try
		{
			const auto & handler = LIBRARY->objtypeh->getHandlerFor(*LIBRARY->identifiers(), ModScope::scopeGame(), type, subtype);
			if(!dynamic_cast<const CRewardableConstructor *>(&handler))
			{
				logMod->error("Additions of map '%s': %s %s is not a configurable object, skipped", mapName, type, subtype);
				continue;
			}

			const auto templates = handler.getTemplates(map.getTile(position).getTerrainID());

			if(templates.empty())
			{
				logMod->error("Additions of map '%s': %s %s cannot stand on the terrain at %s, skipped", mapName, type, subtype, position.toString());
				continue;
			}

			auto object = handler.create(cb, templates.front());
			object->setAnchorPos(position);
			map.generateUniqueInstanceName(object.get());
			map.addNewObject(object);
		}
		catch(const IdentifierResolutionException & e)
		{
			logMod->error("Additions of map '%s': no object %s %s, the mod that has it is probably disabled: %s", mapName, type, subtype, e.what());
		}
	}
}
