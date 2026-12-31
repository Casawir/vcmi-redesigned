/*
* Settings.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#include "StdInc.h"
#include <limits>

#include "Settings.h"

#include "../../../lib/mapObjectConstructors/AObjectTypeHandler.h"
#include "../../../lib/mapObjectConstructors/CObjectClassesHandler.h"
#include "../../../lib/mapObjects/MapObjects.h"
#include "../../../lib/modding/CModHandler.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/filesystem/Filesystem.h"
#include "../../../lib/json/JsonUtils.h"

namespace NK2AI
{
	Settings::Settings():
		maxRoamingHeroes(8),
		maxRoamingHeroesPerTown(0),
		mainHeroTurnDistanceLimit(10),
		scoutHeroTurnDistanceLimit(5),
		threatTurnDistanceLimit(5),
		maxGoldPressure(0.3f),
		retreatThresholdRelative(0.3),
		retreatThresholdAbsolute(10000),
		safeAttackRatio(1.1),
		maxNeutralArmyLossTarget(0.1f),
		maxGoldMineArmyLossTarget(0.5f),
		maxPass(10),
		maxPriorityPass(10),
		pathfinderBucketsCount(1),
		pathfinderBucketSize(32),
		allowObjectGraph(true),
		useTroopsFromGarrisons(false),
		updateHitmapOnTileReveal(false),
		openMap(true)
	{
		const JsonNode & node = JsonUtils::assembleFromFiles("config/ai/nk2ai/nk2ai-settings");

		maxRoamingHeroes = node["maxRoamingHeroes"].Integer();
		maxRoamingHeroesPerTown = node["maxRoamingHeroesPerTown"].Integer();
		mainHeroTurnDistanceLimit = node["mainHeroTurnDistanceLimit"].Integer();
		scoutHeroTurnDistanceLimit = node["scoutHeroTurnDistanceLimit"].Integer();
		maxPass = node["maxPass"].Integer();
		maxPriorityPass = node["maxPriorityPass"].Integer();
		pathfinderBucketsCount = node["pathfinderBucketsCount"].Integer();
		pathfinderBucketSize = node["pathfinderBucketSize"].Integer();
		maxGoldPressure = node["maxGoldPressure"].Float();
		retreatThresholdRelative = node["retreatThresholdRelative"].Float();
		retreatThresholdAbsolute = node["retreatThresholdAbsolute"].Float();
		maxArmyLossTarget = node["maxArmyLossTarget"].Float();
		maxNeutralArmyLossTarget = node["maxNeutralArmyLossTarget"].Float();
		maxGoldMineArmyLossTarget = node["maxGoldMineArmyLossTarget"].Float();
		safeAttackRatio = node["safeAttackRatio"].Float();
		allowObjectGraph = node["allowObjectGraph"].Bool();
		updateHitmapOnTileReveal = node["updateHitmapOnTileReveal"].Bool();
		openMap = node["openMap"].Bool();
		useTroopsFromGarrisons = node["useTroopsFromGarrisons"].Bool();
	}
}
