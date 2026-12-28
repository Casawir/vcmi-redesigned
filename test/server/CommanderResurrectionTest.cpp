/*
 * CommanderResurrectionTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "CGameHandler.h"

#include "mock/GameHandlerTestServer.h"
#include "mock/TinyMapGameTest.h"

#include "lib/CPlayerState.h"
#include "lib/GameLibrary.h"
#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"

class CommanderResurrectionTest : public TinyMapGameTest
{
protected:
	const Services * gameServices() override { return LIBRARY; }

	/// A hero with a dead commander of the given level enters a town of its player, who has the given amount of gold.
	/// Checks the price in the offer, accepts it and returns the gold that is left
	int resurrect(int commanderLevel, int gold, int expectedPrice)
	{
		const PlayerColor player(0);
		overrideSettingBeforeInit(EGameSettings::MODULE_COMMANDERS, true);
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(player)
			.town({10, 10, 0}, FactionID::CASTLE, player)
			.hero({20, 20, 0}, HeroTypeID(0), player);
		startWithMap(std::move(builder));

		GameHandlerTestServer server(gameState());
		CGameHandler gameHandler(server, gameState());

		const auto * town = findFirst<CGTownInstance>();
		auto * hero = findHeroByOwner(player);
		hero->pos = hero->convertFromVisitablePos(town->visitablePos());
		commander = hero->getCommander();
		while(commander->getLevel() < commanderLevel)
			commander->levelUp();
		commander->setAlive(false);
		auto & resources = gameState()->getPlayerState(player)->resources;
		resources[GameResID::GOLD] = gold;

		town->onHeroVisit(gameHandler, hero);
		EXPECT_EQ(server.blockingDialogs.size(), 1);
		const auto & components = server.blockingDialogs.back().components;
		EXPECT_EQ(components.size(), 2); // the commander and the gold
		EXPECT_EQ(components.back().type, ComponentType::RESOURCE);
		EXPECT_EQ(components.back().value, -expectedPrice);

		town->blockingDialogAnswered(gameHandler, hero, 1, JsonNode());
		return resources[GameResID::GOLD];
	}

	CCommanderInstance * commander = nullptr;
};

TEST_F(CommanderResurrectionTest, firstLevelCosts250Gold)
{
	EXPECT_EQ(resurrect(1, 2000, 250), 1750);
	EXPECT_TRUE(commander->alive);
}

TEST_F(CommanderResurrectionTest, priceGrowsWithLevel)
{
	EXPECT_EQ(resurrect(3, 750, 750), 0);
	EXPECT_TRUE(commander->alive);
}

TEST_F(CommanderResurrectionTest, priceIsAtMost1500Gold)
{
	EXPECT_EQ(resurrect(8, 2000, 1500), 500);
	EXPECT_TRUE(commander->alive);
}

TEST_F(CommanderResurrectionTest, commanderStaysDeadWithoutEnoughGold)
{
	EXPECT_EQ(resurrect(3, 749, 750), 749);
	EXPECT_FALSE(commander->alive);
}
