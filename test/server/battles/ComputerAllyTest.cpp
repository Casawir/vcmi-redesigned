/*
 * ComputerAllyTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "BattleTestFixture.h"

#include "../../../lib/CPlayerState.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/IGameSettings.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/mapObjects/CGCreature.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/army/CStackBasicDescriptor.h"
#include "../../../lib/mapping/CMap.h"
#include "../../../lib/serializer/CMemorySerializer.h"
#include "../../../server/CGameHandler.h"
#include "../../../server/battles/BattleProcessor.h"

namespace
{
const PlayerColor BOT(0);
const PlayerColor OTHER(1);
constexpr int pikemanCount = 10;
constexpr int guardCount = 20;
}

/// A computer player's hero gets temporary creatures for a battle against a side without player owner
class ComputerAllyTest : public BattleTestFixture
{
public:
	std::set<PlayerColor> computers{BOT};
	CGCreature * guard = nullptr;

	void configurePlayer(PlayerSettings & settings) const override
	{
		if(computers.count(settings.color))
			settings.connectedPlayerIDs.clear();
	}

	void startWorld()
	{
		const CreatureID pikeman(0);

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("ComputerAlly")
			.playerActive(BOT)
			.playerActive(OTHER)
			.hero({5, 5, 0}, HeroTypeID(0), BOT).heroGarrison({{pikeman, pikemanCount}})
			.hero({20, 20, 0}, HeroTypeID(1), OTHER).heroGarrison({{pikeman, pikemanCount}})
			.monster({12, 5, 0}, pikeman, guardCount);

		startWithMap(std::move(builder));

		server.gameState = gameState();
		gameHandler = std::make_shared<CGameHandler>(server, gameState());
		gameHandler->randomizer->setSeed(seed);

		attackerSideHero = findHeroByOwner(BOT);
		defenderSideHero = findHeroByOwner(OTHER);
		guard = findFirst<CGCreature>();
		ASSERT_NE(attackerSideHero, nullptr);
		ASSERT_NE(defenderSideHero, nullptr);
		ASSERT_NE(guard, nullptr);
	}

	std::optional<CStackBasicDescriptor> ally(PlayerColor player, PlayerColor enemy)
	{
		return BattleInfo::computerAlly(*gameState(), player, enemy);
	}

	std::vector<CStack *> allies() const
	{
		std::vector<CStack *> result;
		for(const auto & unit : battle()->stacks)
			if(unit->unitSlot() == SlotID::SUMMONED_SLOT_PLACEHOLDER)
				result.push_back(unit.get());
		return result;
	}

	CStack * stackOf(BattleSide side, const SlotID & slot) const
	{
		for(const auto & unit : battle()->stacks)
			if(unit->unitSide() == side && unit->unitSlot() == slot)
				return unit.get();
		return nullptr;
	}

	void kill(const CStack * stack)
	{
		injure(stack, stack->getAvailableHealth());
	}

	/// Ends the battle once one side has no permanent units left
	void finishBattle()
	{
		for(const auto & unit : battle()->stacks)
		{
			if(unit->alive())
			{
				ASSERT_TRUE(defend(unit.get()));
				return;
			}
		}
		FAIL() << "nobody is left to act";
	}
};

TEST_F(ComputerAllyTest, computerHeroFightsNeutralsWithOneAzureDragon)
{
	startWorld();
	gameHandler->battles->startBattle(attackerSideHero, guard);

	ASSERT_EQ(allies().size(), 1u);
	const auto * dragon = allies().front();
	EXPECT_EQ(dragon->creatureId(), CreatureID(CreatureID::AZURE_DRAGON));
	EXPECT_EQ(dragon->getCount(), 1);
	EXPECT_EQ(dragon->unitSide(), BattleSide::ATTACKER);
	EXPECT_TRUE(dragon->summoned);
	EXPECT_TRUE(dragon->getPosition().isValid());
}

/// A computer player moves units in a tactics phase as soon as it gets BattleStart, so the ally can not join later
TEST_F(ComputerAllyTest, dragonIsPartOfTheBattleFromItsStart)
{
	startWorld();
	setupBattle({attackerSideHero, nullptr}, {attackerSideHero, guard}, nullptr, ETerrainId::SAND);

	ASSERT_EQ(allies().size(), 1u);
	const auto * dragon = allies().front();
	EXPECT_TRUE(dragon->summoned);

	// the layout puts the only stack of the hero on the hex the dragon aims for
	for(const auto & unit : battle()->stacks)
	{
		if(unit.get() == dragon)
			continue;
		for(const BattleHex & hex : unit->getHexes())
			EXPECT_FALSE(dragon->getHexes().contains(hex)) << "hex " << hex.toInt();
	}
}

TEST_F(ComputerAllyTest, oneMoreDragonEveryFourteenDays)
{
	startWorld();

	const std::map<int, int> countOnDay = {{1, 1}, {14, 1}, {15, 2}, {28, 2}, {29, 3}, {43, 4}};
	for(const auto & [day, count] : countOnDay)
	{
		gameState()->day = day;
		ASSERT_TRUE(ally(BOT, PlayerColor::NEUTRAL)) << "day " << day;
		EXPECT_EQ(ally(BOT, PlayerColor::NEUTRAL)->getCount(), count) << "day " << day;
	}

	gameState()->day = 29;
	gameHandler->battles->startBattle(attackerSideHero, guard);
	ASSERT_EQ(allies().size(), 1u);
	EXPECT_EQ(allies().front()->getCount(), 3);
}

TEST_F(ComputerAllyTest, noAllyForHumansOrBetweenPlayers)
{
	startWorld();

	EXPECT_TRUE(ally(BOT, PlayerColor::NEUTRAL));
	EXPECT_FALSE(ally(BOT, OTHER)) << "a computer against a human";
	EXPECT_FALSE(ally(OTHER, BOT)) << "a human against a computer";
	EXPECT_FALSE(ally(OTHER, PlayerColor::NEUTRAL)) << "a human against neutrals";
	EXPECT_FALSE(ally(PlayerColor::NEUTRAL, BOT)) << "the neutral side";

	gameHandler->battles->startBattle(attackerSideHero, defenderSideHero);
	EXPECT_TRUE(allies().empty());
}

TEST_F(ComputerAllyTest, noAllyAgainstTheGuardsOfAHumansDwelling)
{
	startWorld();
	guard->ID = Obj::CREATURE_GENERATOR1;
	guard->tempOwner = OTHER;
	setupBattle({attackerSideHero, nullptr}, {attackerSideHero, guard}, nullptr, ETerrainId::SAND);

	EXPECT_TRUE(allies().empty());
}

TEST_F(ComputerAllyTest, noAllyBetweenComputerPlayers)
{
	computers = {BOT, OTHER};
	startWorld();

	EXPECT_TRUE(ally(BOT, PlayerColor::NEUTRAL));
	EXPECT_TRUE(ally(OTHER, PlayerColor::NEUTRAL));

	gameHandler->battles->startBattle(attackerSideHero, defenderSideHero);
	EXPECT_TRUE(allies().empty());
}

TEST_F(ComputerAllyTest, creatureAndPeriodAreSettings)
{
	startWorld();
	gameState()->day = 8;
	auto & map = gameState()->getMap();

	// the values of config/gameConfig.json, which a loaded save takes as well: they are not overrides of the map
	EXPECT_EQ(gameState()->getSettings().getValue(EGameSettings::COMBAT_COMPUTER_ALLY_CREATURE).String(), "core:azureDragon");
	EXPECT_EQ(gameState()->getSettings().getInteger(EGameSettings::COMBAT_COMPUTER_ALLY_PERIOD_DAYS), 14);

	map.overrideGameSetting(EGameSettings::COMBAT_COMPUTER_ALLY_CREATURE, JsonNode("core:pikeman"));
	map.overrideGameSetting(EGameSettings::COMBAT_COMPUTER_ALLY_PERIOD_DAYS, JsonNode(7));
	ASSERT_TRUE(ally(BOT, PlayerColor::NEUTRAL));
	EXPECT_EQ(ally(BOT, PlayerColor::NEUTRAL)->getId(), CreatureID(0));
	EXPECT_EQ(ally(BOT, PlayerColor::NEUTRAL)->getCount(), 2);

	map.overrideGameSetting(EGameSettings::COMBAT_COMPUTER_ALLY_PERIOD_DAYS, JsonNode(0));
	EXPECT_FALSE(ally(BOT, PlayerColor::NEUTRAL));

	map.overrideGameSetting(EGameSettings::COMBAT_COMPUTER_ALLY_PERIOD_DAYS, JsonNode(7));
	map.overrideGameSetting(EGameSettings::COMBAT_COMPUTER_ALLY_CREATURE, JsonNode(""));
	EXPECT_FALSE(ally(BOT, PlayerColor::NEUTRAL));
}

TEST_F(ComputerAllyTest, dragonNeverJoinsTheArmyAndGivesNoExperienceOfItsOwn)
{
	startWorld();
	const auto experience = attackerSideHero->exp;
	gameHandler->battles->startBattle(attackerSideHero, guard);
	ASSERT_EQ(allies().size(), 1u);

	kill(stackOf(BattleSide::DEFENDER, SlotID(0)));
	finishBattle();

	ASSERT_EQ(server.battleResults.size(), 1u);
	const auto & result = server.battleResults.front();
	EXPECT_EQ(result.winner, BattleSide::ATTACKER);
	EXPECT_TRUE(result.casualties[BattleSide::ATTACKER].empty());
	EXPECT_EQ(attackerSideHero->stacksCount(), 1);
	EXPECT_EQ(attackerSideHero->getStackCount(SlotID(0)), pikemanCount);
	const int pikemanHealth = 10;
	EXPECT_EQ(attackerSideHero->exp - experience, attackerSideHero->calculateXp(guardCount * pikemanHealth));
}

TEST_F(ComputerAllyTest, deadDragonIsNotACasualty)
{
	startWorld();
	gameHandler->battles->startBattle(attackerSideHero, guard);
	ASSERT_EQ(allies().size(), 1u);

	kill(allies().front());
	kill(stackOf(BattleSide::DEFENDER, SlotID(0)));
	finishBattle();

	ASSERT_EQ(server.battleResults.size(), 1u);
	EXPECT_TRUE(server.battleResults.front().casualties[BattleSide::ATTACKER].empty());
	EXPECT_EQ(attackerSideHero->stacksCount(), 1);
}

/// As with summoned elementals, a side left with temporary units alone can not win
TEST_F(ComputerAllyTest, heroLeftWithTheDragonAloneIsLost)
{
	startWorld();
	gameHandler->battles->startBattle(attackerSideHero, guard);
	ASSERT_EQ(allies().size(), 1u);

	kill(stackOf(BattleSide::ATTACKER, SlotID(0)));
	kill(stackOf(BattleSide::DEFENDER, SlotID(0)));
	finishBattle();

	ASSERT_EQ(server.battleResults.size(), 1u);
	EXPECT_EQ(server.battleResults.front().winner, BattleSide::NONE);
	EXPECT_TRUE(gameState()->getPlayerState(BOT)->getHeroes().empty());
	EXPECT_TRUE(gameState()->currentBattles.empty());
}

TEST_F(ComputerAllyTest, savedGameHoldsNoDragon)
{
	startWorld();
	gameHandler->battles->startBattle(attackerSideHero, guard);
	ASSERT_EQ(allies().size(), 1u);

	CMemorySerializer game;
	CMemorySerializer replay;
	gameState()->saveGame(game.oser, replay.oser);

	auto loaded = std::make_shared<CGameState>();
	loaded->preInit(LIBRARY);
	game.iser.cb = loaded.get();
	loaded->loadGame(game.iser);

	EXPECT_TRUE(loaded->currentBattles.empty());
	const auto heroes = loaded->getPlayerState(BOT)->getHeroes();
	ASSERT_EQ(heroes.size(), 1u);
	EXPECT_EQ(heroes.front()->stacksCount(), 1);
	EXPECT_EQ(heroes.front()->getStackCount(SlotID(0)), pikemanCount);
}
