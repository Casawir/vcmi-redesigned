/*
 * MapAdditions.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#pragma once

class CMap;
class CMapHeader;
class IGameInfoCallback;
class JsonNode;

/// Changes that "<map name>.additions.json" next to a map makes to it, so that the map file stays as its author made it
namespace MapAdditions
{
	/// "name", "descriptionPrefix" and "guardStrengthPercent"
	DLL_LINKAGE void applyToHeader(const JsonNode & additions, CMapHeader & header, const std::string & mapName);
	/// "objects": list of {"type", "subtype", "x", "y", "l"}, where the position is the bottom right tile of the object.
	/// Only objects with the "configurable" handler, such as creature banks: others may need data that the list has no place for
	DLL_LINKAGE void addObjects(const JsonNode & additions, CMap & map, IGameInfoCallback * cb, const std::string & mapName);
}
