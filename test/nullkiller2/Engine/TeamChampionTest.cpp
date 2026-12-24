/*
 * TeamChampionTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Engine/TeamChampion.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/CPlayerState.h"
#include "lib/StartInfo.h"
#include "lib/callback/CCallback.h"
#include "lib/mapObjects/CGTownInstance.h"

namespace
{
const PlayerColor HELPER(0);
const PlayerColor CHAMPION(1);
const PlayerColor ENEMY(2);
const PlayerColor OTHER_HELPER(3);

class Nullkiller2_Engine_TeamChampion : public NullkillerTest
{
protected:
	std::optional<PlayerColor> human;

	// every player but `human` is a bot
	void configurePlayer(PlayerSettings & settings) const override
	{
		if(settings.color != human)
			settings.connectedPlayerIDs.clear();
	}

	/// Three allies against one enemy; CHAMPION has two towns, the others one, HELPER's with a marketplace
	void startTeamGame()
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(HELPER)
			.playerActive(CHAMPION)
			.playerActive(ENEMY)
			.playerActive(OTHER_HELPER)
			.team(HELPER, TeamID(0))
			.team(CHAMPION, TeamID(0))
			.team(ENEMY, TeamID(1))
			.team(OTHER_HELPER, TeamID(0))
			.town({9, 5, 0}, FactionID::CASTLE, HELPER)
			.town({20, 5, 0}, FactionID::CASTLE, CHAMPION)
			.town({20, 20, 0}, FactionID::CASTLE, CHAMPION)
			.town({30, 30, 0}, FactionID::CASTLE, ENEMY)
			.town({9, 20, 0}, FactionID::CASTLE, OTHER_HELPER);
		startWithMap(std::move(builder));

		for(auto * town : findAll<CGTownInstance>())
			if(town->getOwner() == HELPER)
				town->addBuilding(BuildingID::MARKETPLACE);

		grantResources(HELPER, GameResID::GOLD, 20000 - goldOf(HELPER));
		client = std::make_unique<GameHandlerTestClient>(gameState(), HELPER);
		callback = makeCallback(HELPER, client.get());
		gateway = makeGateway(callback);
	}

	int goldOf(PlayerColor player)
	{
		return gameState()->players.at(player).resources[GameResID::GOLD];
	}

	std::unique_ptr<GameHandlerTestClient> client;
	std::shared_ptr<CCallback> callback;
	std::unique_ptr<NK2AI::AIGateway> gateway;
};
}

TEST_F(Nullkiller2_Engine_TeamChampion, theAllyWithMoreTownsIsTheChampion)
{
	startTeamGame();

	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*callback, HELPER), CHAMPION);
	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*makeCallback(CHAMPION, client.get()), CHAMPION), std::nullopt);
	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*makeCallback(ENEMY, client.get()), ENEMY), std::nullopt);
}

TEST_F(Nullkiller2_Engine_TeamChampion, aHumanAllyHasNoChampionWhileTheAiPlaysForThem)
{
	human = HELPER;
	startTeamGame();

	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*callback, HELPER), std::nullopt);
	EXPECT_EQ(NK2AI::TeamChampion::receiverFor(*makeCallback(OTHER_HELPER, client.get()), OTHER_HELPER), CHAMPION);
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperSendsItsSpareGoldToTheChampion)
{
	startTeamGame();
	const int championGold = goldOf(CHAMPION);

	NK2AI::TeamChampion::sendSpareResources(*gateway->nullkiller);

	EXPECT_EQ(goldOf(HELPER), NK2AI::TeamChampion::keptByHelper()[GameResID::GOLD]);
	EXPECT_EQ(goldOf(CHAMPION), championGold + 20000 - goldOf(HELPER));
}

TEST_F(Nullkiller2_Engine_TeamChampion, helperEndsItsTurnWithItsSparesSent)
{
	startTeamGame();
	const int championGold = goldOf(CHAMPION);

	gateway->makeTurn();

	EXPECT_LE(goldOf(HELPER), NK2AI::TeamChampion::keptByHelper()[GameResID::GOLD]);
	EXPECT_GT(goldOf(CHAMPION), championGold);
}
