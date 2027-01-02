/*
 * CRoadRandomizerTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/json/JsonNode.h"
#include "../../lib/rmg/CRoadRandomizer.h"
#include "../../lib/rmg/CRmgTemplate.h"
#include "../../lib/serializer/JsonDeserializer.h"

namespace test
{
using namespace ::rmg;
using namespace ::testing;

class CRoadRandomizerTest : public Test
{
protected:
	static std::shared_ptr<CRmgTemplate> loadTemplate(const std::string & json)
	{
		JsonNode config(json.data(), json.size(), "test");
		auto subject = std::make_shared<CRmgTemplate>();
		subject->setId("roadRandomizerTest");

		{
			InstantIdentifierResolver resolver(*LIBRARY->identifiers());
			JsonDeserializer handler(nullptr, resolver, config);
			subject->serializeJson(handler, *LIBRARY->objtypeh);
		}

		subject->afterLoad(*LIBRARY);
		return subject;
	}

	static void resolve(const CRmgTemplate & tmpl)
	{
		CRoadRandomizer(tmpl.getZones()).resolveRandomRoads();
	}

	static ERoadOption roadBetween(const CRmgTemplate & tmpl, TRmgTemplateZoneId a, TRmgTemplateZoneId b)
	{
		for(const auto & connection : tmpl.getZones().at(a)->getConnections())
		{
			if((connection.getZoneA() == a && connection.getZoneB() == b)
				|| (connection.getZoneA() == b && connection.getZoneB() == a))
			{
				return connection.getRoadOption();
			}
		}

		ADD_FAILURE() << "No connection between zones " << a << " and " << b;
		return ERoadOption::ROAD_RANDOM;
	}
};

TEST_F(CRoadRandomizerTest, RepulsivePairDoesNotCarryRoad)
{
	const std::string json = R"({
		"minSize" : "s", "maxSize" : "s",
		"players" : "1",
		"zones" :
		{
			"1" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"2" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"3" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } }
		},
		"connections" :
		[
			{ "a" : "1", "b" : "2" },
			{ "a" : "2", "b" : "3" },
			{ "a" : "1", "b" : "3", "type" : "repulsive" }
		]
	})";

	auto tmpl = loadTemplate(json);
	resolve(*tmpl);
	EXPECT_EQ(roadBetween(*tmpl, 1, 2), ERoadOption::ROAD_TRUE);
	EXPECT_EQ(roadBetween(*tmpl, 2, 3), ERoadOption::ROAD_TRUE);
	EXPECT_EQ(roadBetween(*tmpl, 1, 3), ERoadOption::ROAD_FALSE);
}

TEST_F(CRoadRandomizerTest, TownlessDeadEndGetsRoad)
{
	const std::string json = R"({
		"minSize" : "s", "maxSize" : "s",
		"players" : "1",
		"zones" :
		{
			"1" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"2" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"3" : { "type" : "treasure", "size" : 1 }
		},
		"connections" :
		[
			{ "a" : "1", "b" : "2" },
			{ "a" : "2", "b" : "3" }
		]
	})";

	auto tmpl = loadTemplate(json);
	resolve(*tmpl);
	EXPECT_EQ(roadBetween(*tmpl, 1, 2), ERoadOption::ROAD_TRUE);
	EXPECT_EQ(roadBetween(*tmpl, 2, 3), ERoadOption::ROAD_TRUE);
}

TEST_F(CRoadRandomizerTest, ExplicitFalseStaysWithoutRoad)
{
	const std::string json = R"({
		"minSize" : "s", "maxSize" : "s",
		"players" : "1",
		"zones" :
		{
			"1" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"2" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"3" : { "type" : "treasure", "size" : 1 }
		},
		"connections" :
		[
			{ "a" : "1", "b" : "2" },
			{ "a" : "2", "b" : "3", "road" : "false" }
		]
	})";

	auto tmpl = loadTemplate(json);
	resolve(*tmpl);
	EXPECT_EQ(roadBetween(*tmpl, 1, 2), ERoadOption::ROAD_TRUE);
	EXPECT_EQ(roadBetween(*tmpl, 2, 3), ERoadOption::ROAD_FALSE);
}

TEST_F(CRoadRandomizerTest, EveryConnectionOfACycleGetsRoad)
{
	const std::string json = R"({
		"minSize" : "s", "maxSize" : "s",
		"players" : "1",
		"zones" :
		{
			"1" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"2" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } },
			"3" : { "type" : "treasure", "size" : 1, "neutralTowns" : { "towns" : 1 } }
		},
		"connections" :
		[
			{ "a" : "1", "b" : "2" },
			{ "a" : "2", "b" : "3" },
			{ "a" : "3", "b" : "1" }
		]
	})";

	auto tmpl = loadTemplate(json);
	resolve(*tmpl);

	EXPECT_EQ(roadBetween(*tmpl, 1, 2), ERoadOption::ROAD_TRUE);
	EXPECT_EQ(roadBetween(*tmpl, 2, 3), ERoadOption::ROAD_TRUE);
	EXPECT_EQ(roadBetween(*tmpl, 3, 1), ERoadOption::ROAD_TRUE);
}

}
