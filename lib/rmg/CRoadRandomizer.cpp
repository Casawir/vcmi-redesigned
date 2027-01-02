/*
 * CRoadRandomizer.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"
#include "CRoadRandomizer.h"

namespace
{
bool isRoadCapable(const rmg::ZoneConnection & connection)
{
	return connection.getZoneA() != connection.getZoneB()
		&& connection.getConnectionType() != rmg::EConnectionType::REPULSIVE
		&& connection.getConnectionType() != rmg::EConnectionType::FICTIVE;
}
}

CRoadRandomizer::CRoadRandomizer(CRmgTemplate::Zones zones)
	: zones(std::move(zones))
{
}

void CRoadRandomizer::resolveRandomRoads()
{
	// Both zones of a connection store a copy of it, and each copy is set here
	for(const auto & zone : zones)
	{
		for(const auto & connection : zone.second->getConnections())
		{
			if(!isRoadCapable(connection))
				zone.second->setRoadOption(connection.getId(), rmg::ERoadOption::ROAD_FALSE);
			else if(connection.getRoadOption() == rmg::ERoadOption::ROAD_RANDOM)
				zone.second->setRoadOption(connection.getId(), rmg::ERoadOption::ROAD_TRUE);
		}
	}
}
