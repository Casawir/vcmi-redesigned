/*
 * GuardStrengthTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "mock/TinyMapGameTest.h"

#include "../../lib/json/JsonNode.h"
#include "../../lib/mapObjects/CGCreature.h"
#include "../../lib/mapping/MapAdditions.h"
#include "../../lib/texts/MetaString.h"

namespace
{
const PlayerColor guardPlayer(0);
const int3 placedPos(12, 10, 0);
const int3 singlePos(16, 10, 0);
const int3 openPos(20, 10, 0);
}

/// The additions file of a map may resize its wandering neutral stacks and place more objects
class GuardStrengthTest : public TinyMapGameTest
{
protected:
	JsonNode additions;

	void mapLoaded(CMap * loadedMap) override
	{
		TinyMapGameTest::mapLoaded(loadedMap);
		MapAdditions::applyToHeader(additions, *loadedMap, "tiny");
		MapAdditions::addObjects(additions, *loadedMap, gameState().get(), "tiny");
	}

	void start(const std::string & description = "")
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.description(description)
			.playerActive(guardPlayer)
			.monster(placedPos, CreatureID(0), 50)
			.monster(singlePos, CreatureID::AZURE_DRAGON, 1)
			.monster(openPos, CreatureID(0), 0)
			.hero(int3(5, 5, 0), HeroTypeID(0), guardPlayer);
		startWithMap(std::move(builder));
	}

	TQuantity countAt(const int3 & pos) const
	{
		return expectAt<CGCreature>(pos)->getStackCount(SlotID(0));
	}
};

TEST_F(GuardStrengthTest, placedStacksKeepTheirSizeByDefault)
{
	start();

	EXPECT_EQ(countAt(placedPos), 50);
	EXPECT_EQ(countAt(singlePos), 1);
}

TEST_F(GuardStrengthTest, stacksGrowByThePercentOfTheMap)
{
	additions["guardStrengthPercent"].Integer() = 150;
	start();

	EXPECT_EQ(countAt(placedPos), 75);
	EXPECT_EQ(countAt(singlePos), 2);
	EXPECT_EQ(expectAt<CGCreature>(placedPos)->temppower, 75000);
}

TEST_F(GuardStrengthTest, stacksWithoutAPlacedSizeGrowTooWhenTheGameRollsIt)
{
	additions["guardStrengthPercent"].Integer() = 1000;
	start();

	// ten times the smallest roll is above the largest one
	const auto * creature = expectAt<CGCreature>(openPos)->getCreature();
	ASSERT_GT(creature->getAdvMapAmountMin() * 10, creature->getAdvMapAmountMax());
	EXPECT_GE(countAt(openPos), creature->getAdvMapAmountMin() * 10);
}

TEST_F(GuardStrengthTest, stacksNeverScaleDownToNothing)
{
	additions["guardStrengthPercent"].Integer() = 1;
	start();

	EXPECT_EQ(countAt(singlePos), 1);
	EXPECT_EQ(countAt(placedPos), 1);
}

TEST_F(GuardStrengthTest, strengthOutsideTheRangeIsIgnored)
{
	additions["guardStrengthPercent"].Integer() = 0;
	start();

	EXPECT_EQ(countAt(placedPos), 50);
}

TEST_F(GuardStrengthTest, additionsRenameTheMapAndPlaceOnlyConfigurableObjects)
{
	additions["name"].String() = "Ours";
	additions["descriptionPrefix"].String() = "Our copy. ";
	JsonNode & bank = additions["objects"].Vector().emplace_back();
	bank["type"].String() = "creatureBank";
	bank["subtype"].String() = "cyclopsStockpile";
	bank["x"].Integer() = 26;
	bank["y"].Integer() = 24;
	bank["l"].Integer() = 0;
	JsonNode & unknown = additions["objects"].Vector().emplace_back();
	unknown["type"].String() = "creatureBank";
	unknown["subtype"].String() = "noSuchBank";
	unknown["x"].Integer() = 10;
	unknown["y"].Integer() = 24;
	unknown["l"].Integer() = 0;
	JsonNode & monster = additions["objects"].Vector().emplace_back();
	monster["type"].String() = "monster";
	monster["subtype"].String() = "pikeman";
	monster["x"].Integer() = 30;
	monster["y"].Integer() = 24;
	monster["l"].Integer() = 0;

	start("Text of the map");

	EXPECT_EQ(map()->name.toString(map()->texts.get()), "Ours");
	EXPECT_EQ(map()->description.toString(map()->texts.get()), "Our copy. Text of the map");

	std::vector<const CGObjectInstance *> banks;
	for(const auto & object : map()->objects)
		if(object && object->ID == Obj::CREATURE_BANK)
			banks.push_back(object.get());
	ASSERT_EQ(banks.size(), 1);
	EXPECT_EQ(banks.front()->anchorPos(), int3(26, 24, 0));
	EXPECT_EQ(findObjectAt(int3(30, 24, 0)), nullptr);
}
