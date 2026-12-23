/*
 * LevelSplitTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../../lib/rmg/CZonePlacer.h"

namespace
{
/// Zones 1..n joined into a ring, on the given levels
std::vector<LevelSplitZone> makeRing(const std::vector<int> & levels, bool movable = true)
{
	std::vector<LevelSplitZone> zones;
	const int count = static_cast<int>(levels.size());
	for(int i = 0; i < count; ++i)
		zones.push_back({i + 1, levels[i], 10, false, movable, {(i + count - 1) % count + 1, (i + 1) % count + 1}});
	return zones;
}

int crossLevelLinks(const std::vector<LevelSplitZone> & zones)
{
	int ends = 0;
	for(const auto & zone : zones)
	{
		for(const auto link : zone.links)
			ends += zones.at(link - 1).level != zone.level;
	}
	return ends / 2;
}

int zonesOnSurface(const std::vector<LevelSplitZone> & zones)
{
	return static_cast<int>(std::ranges::count(zones, 0, &LevelSplitZone::level));
}
}

TEST(LevelSplitTest, ringCrossesLevelsTwiceInsteadOfOnEveryLink)
{
	auto zones = makeRing({0, 1, 0, 1, 0, 1, 0, 1});
	ASSERT_EQ(crossLevelLinks(zones), 8);

	reduceLevelCrossings(zones);

	EXPECT_EQ(crossLevelLinks(zones), 2);
	EXPECT_EQ(zonesOnSurface(zones), 4);
}

TEST(LevelSplitTest, fixedZonesStayOnTheirLevel)
{
	auto zones = makeRing({0, 1, 0, 1}, false);

	reduceLevelCrossings(zones);

	EXPECT_EQ(crossLevelLinks(zones), 4);
}

TEST(LevelSplitTest, playerZonesDoNotSwapWithOtherZones)
{
	// Only a swap of a player zone with another zone would help, and it would gather the players on one level
	auto zones = makeRing({0, 1, 0, 1});
	zones[0].isPlayer = true;
	zones[2].isPlayer = true;

	reduceLevelCrossings(zones);

	EXPECT_EQ(crossLevelLinks(zones), 4);
}
