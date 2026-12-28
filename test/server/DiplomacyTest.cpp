/*
 * DiplomacyTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../mock/GameHandlerTestServer.h"
#include "../mock/TinyH3MBuilder.h"
#include "../mock/TinyMapGameTest.h"

#include "../../server/CGameHandler.h"
#include "../../server/activities/ActivityProcessor.h"
#include "../../server/activities/DiplomacyActivity.h"
#include "../../server/processors/TurnOrderProcessor.h"

#include "../../lib/CPlayerState.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/bonuses/BonusParameters.h"
#include "../../lib/bonuses/Limiters.h"
#include "../../lib/bonuses/Propagators.h"
#include "../../lib/bonuses/Updaters.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/mapping/CMap.h"
#include "../../lib/networkPacks/PacksForServer.h"
#include "../../lib/serializer/CMemorySerializer.h"

namespace
{

const PlayerColor red(0);
const PlayerColor blue(1);
const PlayerColor bot(2);
const PlayerColor green(3);

class DiplomacyTest : public TinyMapGameTest
{
protected:
	const Services * gameServices() override { return LIBRARY; }

	void configurePlayer(PlayerSettings & settings) const override
	{
		if(settings.color == bot)
			settings.connectedPlayerIDs.clear();
		if(settings.color == red)
			settings.name = "Ada";
		if(settings.color == blue)
			settings.name = "Bea";
		if(settings.color == green)
			settings.name = "Cleo";
	}

	/// Two human players, a computer one and a third human one if asked for, each with a town
	void start(bool withBot, bool withGreen = false)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(red)
			.playerActive(blue)
			.town({8, 8, 0}, FactionID::CASTLE, red)
			.town({30, 30, 0}, FactionID::CASTLE, blue)
			.hero({4, 20, 0}, HeroTypeID(0), red)
			.hero({20, 30, 0}, HeroTypeID(1), blue)
			.garrison(blueGarrisonPos, blue, {{CreatureID(0), 10}}, true)
			.dwelling(blueDwellingPos, MapObjectSubID(0), blue)
			// an obelisk has no data of its own in the map file
			.terrainOverlay({18, 18, 0}, Obj::OBELISK);
		if(withBot)
			builder.playerActive(bot).town({30, 8, 0}, FactionID::CASTLE, bot);
		if(withGreen)
			builder.playerActive(green).town({20, 8, 0}, FactionID::CASTLE, green);
		startWithMap(std::move(builder));

		server = std::make_unique<GameHandlerTestServer>(gameState(), red);
		handler = std::make_unique<CGameHandler>(*server, gameState());
		handler->turnOrder->addPlayer(red);
		handler->turnOrder->addPlayer(blue);
		if(withBot)
			handler->turnOrder->addPlayer(bot);
		if(withGreen)
			handler->turnOrder->addPlayer(green);
		handler->turnOrder->onGameStarted();
	}

	/// Answers the alliance question that the player has in front of it
	void answer(PlayerColor player, int32_t reply)
	{
		auto activity = handler->activities->topActivity(player);
		ASSERT_NE(activity, nullptr);
		ASSERT_EQ(activity->getType(), ActivityType::Diplomacy);
		EXPECT_EQ(handler->activities->submitReply(activity->getActiveQuestionID(), player, reply), ReplyOutcome::Accepted);
	}

	/// What the buttons of the alliance window send
	bool request(PlayerColor player, PlayerColor other, bool leave = false)
	{
		return DiplomacyActivity::request(*handler, player, other, leave);
	}

	/// Ends turns until the player begins a new one. Players either take turns one by one
	/// or all at once, the question about an offer comes with the turn start either way
	void startNextTurnOf(PlayerColor color)
	{
		auto acting = [this](PlayerColor who){ return handler->turnOrder->isPlayerMakingTurn(who); };

		if(acting(color))
			handler->turnOrder->onPlayerEndsTurn(color);

		for(int ended = 0; ended < 8 && !acting(color); ++ended)
		{
			for(const auto other : {red, blue, bot, green})
			{
				if(acting(other))
				{
					handler->turnOrder->onPlayerEndsTurn(other);
					break;
				}
			}
		}
		ASSERT_TRUE(acting(color));
	}

	const PlayerState & player(PlayerColor color) const
	{
		return *gameState()->getPlayerState(color);
	}

	bool sees(PlayerColor color, const int3 & tile) const
	{
		return gameState()->getPlayerTeam(color)->fogOfWarMap[tile] != 0;
	}

	PlayerRelations relations() const
	{
		return gameState()->getPlayerRelations(red, blue);
	}

	/// The messages that opened in a window for the player
	std::vector<std::string> windowsOf(PlayerColor color) const
	{
		std::vector<std::string> texts;
		for(const auto & window : server->infoWindows)
			if(window.player == color)
				texts.push_back(window.text.toString(LIBRARY->staticTexts()));
		return texts;
	}

	static bool mentions(const std::string & text, const std::string & name)
	{
		return text.find(name) != std::string::npos;
	}

	CGTownInstance * townOf(PlayerColor color) const
	{
		for(auto * town : findAll<CGTownInstance>())
			if(town->getOwner() == color)
				return town;
		return nullptr;
	}

	void place(const CGHeroInstance * hero, const int3 & tile)
	{
		ChangeObjPos pack;
		pack.objid = hero->id;
		pack.nPos = tile;
		pack.initiator = hero->getOwner();
		gameState()->apply(pack);
	}

	/// One step of the hero onto the tile, as if ordered by its owner
	bool step(const CGHeroInstance * hero, const int3 & tile)
	{
		return handler->moveHero(hero->id, hero->convertFromVisitablePos(tile), EMovementMode::STANDARD, false, hero->getOwner(), EPathfindingLayer::LAND);
	}

	/// Stands the hero below the object and orders it to step onto the object
	bool visitFromBelow(const CGHeroInstance * hero, const CGObjectInstance * object)
	{
		place(hero, object->visitablePos() + int3(0, 1, 0));
		return step(hero, object->visitablePos());
	}

	/// Red and blue become allies and red leaves the alliance on the same day
	void breakAlliance()
	{
		// distant players share the first turn of the test and may not meet in it
		startNextTurnOf(red);
		gameState()->formAlliance(red, blue);
		request(red, blue, true);
		ASSERT_EQ(relations(), PlayerRelations::ENEMIES);
		server->infoWindows.clear();
	}

	/// The only window of the player tells that the other player cannot be attacked yet
	void expectRefusal(PlayerColor color, const std::string & formerAlly) const
	{
		const auto windows = windowsOf(color);
		ASSERT_EQ(windows.size(), 1);
		EXPECT_TRUE(mentions(windows.front(), formerAlly)) << windows.front();
		EXPECT_EQ(server->infoWindows.front().text.getTextIDs(), std::vector<std::string>{"vcmi.alliance.truce"});
	}

	std::unique_ptr<GameHandlerTestServer> server;
	std::unique_ptr<CGameHandler> handler;

	const int3 redTownTile{8, 8, 0};
	const int3 blueGarrisonPos{26, 18, 0};
	const int3 blueDwellingPos{14, 26, 0};
};

}

TEST_F(DiplomacyTest, offerAcceptedOnTheOtherTurnSharesSightAndEndsTheEnmity)
{
	start(true);

	request(red, blue);
	EXPECT_TRUE(player(blue).allianceOffers.contains(red));
	EXPECT_EQ(relations(), PlayerRelations::ENEMIES);
	EXPECT_FALSE(sees(blue, redTownTile));

	startNextTurnOf(blue);
	answer(blue, 1);

	EXPECT_EQ(relations(), PlayerRelations::ALLIES);
	EXPECT_TRUE(sees(blue, redTownTile));
	EXPECT_TRUE(player(blue).allianceOffers.empty());
	EXPECT_EQ(gameState()->getPlayerRelations(red, bot), PlayerRelations::ENEMIES);
	EXPECT_EQ(player(red).status, EPlayerStatus::INGAME);
}

TEST_F(DiplomacyTest, declinedOfferLeavesThemEnemies)
{
	start(true);

	request(red, blue);
	startNextTurnOf(blue);
	answer(blue, 0);

	EXPECT_EQ(relations(), PlayerRelations::ENEMIES);
	EXPECT_TRUE(player(blue).allianceOffers.empty());
	EXPECT_EQ(handler->activities->topActivity(blue), nullptr);
}

TEST_F(DiplomacyTest, breakingSplitsTheTeamAndTellsTheFormerAlly)
{
	start(true);

	request(red, blue);
	startNextTurnOf(blue);
	answer(blue, 1);

	request(blue, red, true);

	EXPECT_EQ(relations(), PlayerRelations::ENEMIES);
	EXPECT_TRUE(player(red).brokenAlliances.contains(blue));
	// what was learned together stays known
	EXPECT_TRUE(sees(blue, redTownTile));

	startNextTurnOf(red);
	EXPECT_TRUE(player(red).brokenAlliances.empty());
}

TEST_F(DiplomacyTest, allianceCannotBeLeftWhileAHeroStandsInTheAllysTown)
{
	start(true);
	gameState()->formAlliance(red, blue);

	auto towns = findAll<CGTownInstance>();
	auto blueTown = std::ranges::find_if(towns, [](const CGTownInstance * town) { return town->getOwner() == blue; });
	ASSERT_NE(blueTown, towns.end());
	EXPECT_TRUE(gameState()->canLeaveAlliance(red));

	CGHeroInstance * hero = findHeroByOwner(red);
	ChangeObjPos moveHero;
	moveHero.objid = hero->id;
	moveHero.nPos = (*blueTown)->visitablePos();
	moveHero.initiator = red;
	gameState()->apply(moveHero);
	(*blueTown)->setVisitingHero(hero);
	EXPECT_FALSE(gameState()->canLeaveAlliance(red));
	EXPECT_FALSE(gameState()->canLeaveAlliance(blue));
}

TEST_F(DiplomacyTest, computerPlayerCannotBeAllied)
{
	start(true);

	EXPECT_FALSE(gameState()->canFormAlliance(red, bot));
	EXPECT_TRUE(gameState()->canFormAlliance(red, blue));
}

TEST_F(DiplomacyTest, allyingTheLastEnemyWinsTheGame)
{
	start(false);

	request(red, blue);
	startNextTurnOf(blue);
	answer(blue, 1);

	EXPECT_EQ(player(blue).status, EPlayerStatus::WINNER);
}

TEST_F(DiplomacyTest, brokenAllianceIsReportedBeforeANewOfferIsAnswered)
{
	start(true);
	gameState()->formAlliance(red, blue);
	request(red, blue, true);
	request(red, blue);
	ASSERT_TRUE(player(blue).brokenAlliances.contains(red));

	startNextTurnOf(blue);

	EXPECT_TRUE(player(blue).brokenAlliances.empty());
	answer(blue, 1);
	EXPECT_EQ(relations(), PlayerRelations::ALLIES);
}

TEST_F(DiplomacyTest, allianceMadeAgainInTheSameTurnDropsThePendingNotice)
{
	start(true);
	gameState()->formAlliance(red, blue);
	request(red, blue, true);
	request(red, blue);

	// both players take their turn at the same time, blue accepts from its own window
	request(blue, red);

	EXPECT_EQ(relations(), PlayerRelations::ALLIES);
	EXPECT_TRUE(player(blue).brokenAlliances.empty());
}

TEST_F(DiplomacyTest, obeliskShownByAnAllyStaysKnownAfterTheSplit)
{
	start(true);
	auto obelisks = findAll<CGObelisk>();
	ASSERT_EQ(obelisks.size(), 1);
	// found by red alone, before the alliance
	obelisks.front()->onHeroVisit(*handler, findHeroByOwner(red));
	gameState()->formAlliance(red, blue);

	gameState()->leaveAlliance(blue);

	EXPECT_EQ(gameState()->getMap().obelisksVisited.at(player(red).team), 1);
	EXPECT_EQ(gameState()->getMap().obelisksVisited.at(player(blue).team), 1);
	EXPECT_TRUE(obelisks.front()->wasVisited(blue));
}

TEST_F(DiplomacyTest, requestsThatTheWindowCannotSendAreRefused)
{
	start(true);

	EXPECT_FALSE(request(red, red));
	EXPECT_FALSE(request(red, bot));
	EXPECT_FALSE(request(bot, red));
	EXPECT_FALSE(request(red, PlayerColor(5)));
	EXPECT_FALSE(request(red, PlayerColor::NEUTRAL));
}

TEST_F(DiplomacyTest, requestOutOfTurnChangesNothing)
{
	start(false);
	handler->turnOrder->onPlayerEndsTurn(red);

	EXPECT_TRUE(request(red, blue));
	EXPECT_TRUE(player(blue).allianceOffers.empty());
}

TEST_F(DiplomacyTest, requestChosenBeforeTheAlliancesChangedDoesNothing)
{
	start(true);

	// asked to leave an alliance that is gone
	request(red, blue, true);
	EXPECT_TRUE(player(blue).allianceOffers.empty());

	// asked to offer one that exists already
	gameState()->formAlliance(red, blue);
	request(red, blue);
	EXPECT_EQ(relations(), PlayerRelations::ALLIES);
}

TEST_F(DiplomacyTest, offerQuestionNamesEveryFutureAlly)
{
	start(true, true);
	gameState()->formAlliance(red, green);

	request(red, blue);
	startNextTurnOf(blue);

	ASSERT_FALSE(server->blockingDialogs.empty());
	const auto & question = server->blockingDialogs.back();
	const auto text = question.text.toString(LIBRARY->staticTexts());
	EXPECT_TRUE(mentions(text, "Ada")) << text;
	EXPECT_TRUE(mentions(text, "Cleo")) << text;
	EXPECT_EQ(question.components.size(), 2);
}

TEST_F(DiplomacyTest, acceptedOfferIsToldToEveryOtherHumanOfBothTeams)
{
	start(true, true);
	gameState()->formAlliance(red, green);

	request(red, blue);
	startNextTurnOf(blue);
	answer(blue, 1);

	EXPECT_TRUE(player(blue).allianceAnswers.empty());
	ASSERT_EQ(player(red).allianceAnswers.size(), 1);
	ASSERT_EQ(player(green).allianceAnswers.size(), 1);
	server->infoWindows.clear();

	startNextTurnOf(red);
	startNextTurnOf(green);

	ASSERT_EQ(windowsOf(red).size(), 1);
	EXPECT_TRUE(mentions(windowsOf(red).front(), "Bea")) << windowsOf(red).front();
	EXPECT_TRUE(mentions(windowsOf(red).front(), "Cleo")) << windowsOf(red).front();
	ASSERT_EQ(windowsOf(green).size(), 1);
	EXPECT_TRUE(mentions(windowsOf(green).front(), "Bea")) << windowsOf(green).front();
	EXPECT_TRUE(mentions(windowsOf(green).front(), "Ada")) << windowsOf(green).front();
	EXPECT_TRUE(player(red).allianceAnswers.empty());
	EXPECT_TRUE(player(green).allianceAnswers.empty());
}

TEST_F(DiplomacyTest, declinedOfferIsToldToTheProposerAtTheirTurnStart)
{
	start(true);

	request(red, blue);
	startNextTurnOf(blue);
	server->infoWindows.clear();
	answer(blue, 0);
	EXPECT_TRUE(windowsOf(red).empty());

	startNextTurnOf(red);

	ASSERT_EQ(windowsOf(red).size(), 1);
	EXPECT_TRUE(mentions(windowsOf(red).front(), "Bea")) << windowsOf(red).front();
	EXPECT_TRUE(player(red).allianceAnswers.empty());
}

TEST_F(DiplomacyTest, formerAlliesCannotFightOnTheDayTheAllianceWasBroken)
{
	start(true);
	const auto * redHero = findHeroByOwner(red);
	const auto * blueHero = findHeroByOwner(blue);
	breakAlliance();

	place(redHero, blueHero->visitablePos() + int3(0, 1, 0));
	const int3 redTile = redHero->visitablePos();
	const int movement = redHero->movementPointsRemaining();
	EXPECT_TRUE(step(redHero, blueHero->visitablePos()));

	EXPECT_EQ(gameState()->getBattle(red), nullptr);
	EXPECT_EQ(redHero->visitablePos(), redTile);
	EXPECT_EQ(redHero->movementPointsRemaining(), movement);
	expectRefusal(red, "Bea");

	// the player that was left cannot strike first either
	server->infoWindows.clear();
	EXPECT_TRUE(step(blueHero, redTile));
	EXPECT_EQ(gameState()->getBattle(blue), nullptr);
	expectRefusal(blue, "Ada");
}

TEST_F(DiplomacyTest, refusedAttackOfAPlayerIsNoErrorButASpellLearnsThatTheHeroDidNotMove)
{
	start(true);
	const auto * redHero = findHeroByOwner(red);
	const auto * blueHero = findHeroByOwner(blue);
	breakAlliance();
	place(redHero, blueHero->visitablePos() + int3(0, 1, 0));
	const int3 target = redHero->convertFromVisitablePos(blueHero->visitablePos());

	EXPECT_FALSE(handler->moveHero(redHero->id, target, EMovementMode::DIMENSION_DOOR));

	server->infoWindows.clear();
	server->systemMessages.clear();
	MoveHero request({target}, EPathfindingLayer::LAND, redHero->id, false);
	request.player = red;
	handler->handleReceivedPack(GameConnectionID::FIRST_CONNECTION, request);

	expectRefusal(red, "Bea");
	EXPECT_TRUE(server->systemMessages.empty());
}

TEST_F(DiplomacyTest, formerAlliesMayFightFromTheNextDay)
{
	start(true);
	const auto * redHero = findHeroByOwner(red);
	const auto * blueHero = findHeroByOwner(blue);
	breakAlliance();
	const auto day = gameState()->day;

	startNextTurnOf(red);
	ASSERT_EQ(gameState()->day, day + 1);
	server->infoWindows.clear();
	visitFromBelow(redHero, blueHero);

	EXPECT_NE(gameState()->getBattle(red), nullptr);
	EXPECT_TRUE(windowsOf(red).empty());
}

TEST_F(DiplomacyTest, formerAlliesCannotCaptureOnTheDayTheAllianceWasBroken)
{
	start(true);
	const auto * redHero = findHeroByOwner(red);
	const std::vector<const CGObjectInstance *> targets = {townOf(blue), findFirst<CGGarrison>(), findObjectAt(blueDwellingPos)};
	breakAlliance();

	for(const auto * target : targets)
	{
		ASSERT_NE(target, nullptr);
		SCOPED_TRACE(target->visitablePos().toString());
		server->infoWindows.clear();

		EXPECT_TRUE(visitFromBelow(redHero, target));

		EXPECT_EQ(target->getOwner(), blue);
		EXPECT_EQ(gameState()->getBattle(red), nullptr);
		expectRefusal(red, "Bea");
	}

	startNextTurnOf(red);
	visitFromBelow(redHero, townOf(blue));
	EXPECT_EQ(townOf(blue), nullptr);
}

TEST_F(DiplomacyTest, formerAllyInATownOfAThirdPlayerCannotBeAttackedOnTheSameDay)
{
	start(true, true);
	breakAlliance();
	gameState()->formAlliance(blue, green);
	auto * town = townOf(green);
	auto * blueHero = findHeroByOwner(blue);
	place(blueHero, town->visitablePos());
	town->setVisitingHero(blueHero);

	EXPECT_TRUE(visitFromBelow(findHeroByOwner(red), town));

	EXPECT_EQ(gameState()->getBattle(red), nullptr);
	expectRefusal(red, "Bea");
}

TEST_F(DiplomacyTest, playersThatWereNotAlliedMayFightOnTheDayOfTheBreak)
{
	start(true);
	breakAlliance();
	const auto * redHero = findHeroByOwner(red);

	visitFromBelow(redHero, townOf(bot));

	EXPECT_EQ(townOf(bot), nullptr);
}

TEST_F(DiplomacyTest, alliesAgainOnTheSameDayMayMeet)
{
	start(true);
	breakAlliance();
	gameState()->formAlliance(red, blue);

	EXPECT_TRUE(visitFromBelow(findHeroByOwner(red), townOf(blue)));

	EXPECT_TRUE(windowsOf(red).empty());
}

/// Computer players ask this before they choose a target
TEST_F(DiplomacyTest, contactOfFormerAlliesIsNotAllowedUntilTheNextDay)
{
	start(true);
	breakAlliance();

	EXPECT_FALSE(gameState()->isContactAllowed(red, blue));
	EXPECT_FALSE(gameState()->isContactAllowed(blue, red));
	EXPECT_TRUE(gameState()->isContactAllowed(red, bot));

	startNextTurnOf(red);
	EXPECT_TRUE(gameState()->isContactAllowed(red, blue));
}

TEST_F(DiplomacyTest, formerAlliesCannotFightAfterTheGameIsLoaded)
{
	start(true);
	breakAlliance();

	gameState()->loadFromMemory(gameState()->saveToMemory(), nullptr);

	EXPECT_FALSE(gameState()->isContactAllowed(red, blue));
	EXPECT_FALSE(gameState()->isContactAllowed(blue, red));
}

TEST_F(DiplomacyTest, playerOfAnOlderSaveHasNoTruce)
{
	start(true);
	breakAlliance();

	CMemorySerializer serializer;
	serializer.oser.version = ESerializationVersion::OPENING_DAMAGE_SPELL;
	serializer.iser.version = ESerializationVersion::OPENING_DAMAGE_SPELL;
	serializer.oser & player(red);
	PlayerState loaded(gameState().get());
	serializer.iser & loaded;

	EXPECT_TRUE(serializer.isFullyRead());
	EXPECT_TRUE(loaded.allianceEndDays.empty());
}
