/*
 * AIGatewayRetreatTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "NullkillerTest.h"
#include "../server/battles/BattleTestFixture.h"

#include "lib/GameLibrary.h"
#include "lib/StartInfo.h"
#include "lib/battle/BattleHex.h"
#include "lib/battle/BattleStateInfoForRetreat.h"
#include "lib/callback/CCallback.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "server/CGameHandler.h"

namespace
{
const PlayerColor ENEMY(0);
const PlayerColor BOT(1);

class Nullkiller2_AIGatewayRetreat : public BattleTestFixture
{
protected:
	bool enemyIsHuman = false;
	std::shared_ptr<CCallback> callback;
	NK2AI::AIGateway gateway;
	BattleStateInfoForRetreat state;

	void configurePlayer(PlayerSettings & settings) const override
	{
		if(settings.color != ENEMY || !enemyIsHuman)
			settings.connectedPlayerIDs.clear();
	}

	/// The bot has a town with a tavern and defends with one angel against 200
	void startLostBattle()
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2Retreat")
			.playerActive(ENEMY)
			.playerActive(BOT)
			.hero({5, 5, 0}, HeroTypeID(0), ENEMY)
			.hero({7, 7, 0}, HeroTypeID(1), BOT)
			.town({12, 12, 0}, FactionID::CASTLE, BOT);
		startWithMap(std::move(builder));

		server.gameState = gameState();
		gameHandler = std::make_shared<CGameHandler>(server, gameState());
		gameHandler->randomizer->setSeed(seed);

		attackerSideHero = findHeroAt({5, 5, 0});
		defenderSideHero = findHeroAt({7, 7, 0});
		findFirst<CGTownInstance>()->addBuilding(BuildingID::TAVERN);
		setupBattle({attackerSideHero, defenderSideHero}, {attackerSideHero, defenderSideHero}, nullptr, ETerrainId::SAND);

		const CreatureID angel(CreatureID::decode("angel"));
		state.canFlee = true;
		state.ourSide = BattleSide::DEFENDER;
		state.ourHero = defenderSideHero;
		state.enemyHero = attackerSideHero;
		state.ourStacks.push_back(addStack(BattleSide::DEFENDER, angel, BattleHex(leftHex), 1));
		state.enemyStacks.push_back(addStack(BattleSide::ATTACKER, angel, BattleHex(rightHex), 200));

		callback = makeCallback(BOT, nullptr);
		gateway.initGameInterface(std::shared_ptr<Environment>(), callback);
		callback->onBattleStarted(battle());
	}

	bool flees()
	{
		const auto action = gateway.makeSurrenderRetreatDecision(BattleID(0), state);
		EXPECT_TRUE(!action || action->actionType == BattleActionID::RETREAT);
		return action.has_value();
	}
};
}

TEST_F(Nullkiller2_AIGatewayRetreat, aBeatenArmyFleesFromAnAiPlayer)
{
	startLostBattle();

	EXPECT_TRUE(flees());
}

TEST_F(Nullkiller2_AIGatewayRetreat, aBeatenArmyDoesNotFleeFromAHumanPlayer)
{
	enemyIsHuman = true;
	startLostBattle();

	EXPECT_FALSE(flees());
}

TEST_F(Nullkiller2_AIGatewayRetreat, aStalemateDoesNotMakeABotFleeFromAHumanPlayer)
{
	enemyIsHuman = true;
	startLostBattle();
	state.turnsWithoutEnemyLosses = 31;

	EXPECT_FALSE(flees());
}
