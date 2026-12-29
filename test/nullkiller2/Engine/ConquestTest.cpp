/*
 * ConquestTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Behaviors/CaptureObjectsBehavior.h"
#include "AI/Nullkiller2/Engine/PriorityEvaluator.h"
#include "AI/Nullkiller2/Engine/Strategy/Conquest.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/CPlayerState.h"
#include "lib/gameState/CGameState.h"
#include "lib/json/JsonNode.h"
#include "lib/mapObjects/CGHeroInstance.h"

namespace
{
const ObjectInstanceID HERO(1);
const ObjectInstanceID OTHER_HERO(2);
const ObjectInstanceID NEAR_TOWN(10);
const ObjectInstanceID FAR_TOWN(11);

bool enemy(ObjectInstanceID)
{
	return true;
}
}

using NK2AI::Conquest;

TEST(Nullkiller2Conquest, takesTheNearestTownOfTheStrikeHero)
{
	Conquest conquest;
	conquest.update({{NEAR_TOWN, OTHER_HERO, 0, 1}, {FAR_TOWN, HERO, 4, 4}, {NEAR_TOWN, HERO, 2, 2}}, HERO, enemy, 5);

	EXPECT_EQ(conquest.town, NEAR_TOWN);
	EXPECT_EQ(conquest.hero, HERO);
	EXPECT_EQ(conquest.estimatedTurns, 2);
}

TEST(Nullkiller2Conquest, keepsTheTownWhenANearerOneAppears)
{
	Conquest conquest;
	conquest.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 5);
	conquest.update({{FAR_TOWN, HERO, 3, 3}, {NEAR_TOWN, HERO, 1, 1}}, HERO, enemy, 6);

	EXPECT_EQ(conquest.town, FAR_TOWN);
}

TEST(Nullkiller2Conquest, givesUpATownWithoutASafeWayAndDoesNotTakeItRightBack)
{
	Conquest conquest;
	conquest.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 5);
	conquest.update({}, HERO, enemy, 7);
	EXPECT_EQ(conquest.town, FAR_TOWN);

	conquest.update({}, HERO, enemy, 8);
	EXPECT_FALSE(conquest.isActive());

	conquest.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 9);
	EXPECT_FALSE(conquest.isActive());

	conquest.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 8 + Conquest::DAYS_ABANDONED);
	EXPECT_EQ(conquest.town, FAR_TOWN);
}

TEST(Nullkiller2Conquest, remembersEveryTownWhichWasGivenUp)
{
	Conquest conquest;
	conquest.update({{NEAR_TOWN, HERO, 1, 1}}, HERO, enemy, 1);
	conquest.update({}, HERO, enemy, 4);
	conquest.update({{FAR_TOWN, HERO, 1, 1}}, HERO, enemy, 5);
	ASSERT_EQ(conquest.town, FAR_TOWN);
	conquest.update({}, HERO, enemy, 8);

	Conquest loaded = Conquest::fromJson(conquest.toJson());
	loaded.update({{NEAR_TOWN, HERO, 1, 1}, {FAR_TOWN, HERO, 2, 2}}, HERO, enemy, 9);
	EXPECT_FALSE(loaded.isActive());
}

TEST(Nullkiller2Conquest, givesUpATownWhichTakesMoreThanTwiceTheEstimate)
{
	Conquest conquest;
	conquest.update({{FAR_TOWN, HERO, 1, 1}}, HERO, enemy, 5);
	conquest.update({{FAR_TOWN, HERO, 1, 1}}, HERO, enemy, 9);
	EXPECT_EQ(conquest.town, FAR_TOWN);

	conquest.update({{FAR_TOWN, HERO, 1, 1}}, HERO, enemy, 10);
	EXPECT_FALSE(conquest.isActive());
}

TEST(Nullkiller2Conquest, dropsATakenTownAndTheTownOfAHeroWhoIsNoLongerTheStrongest)
{
	Conquest conquest;
	conquest.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 5);
	conquest.update({}, HERO, [](ObjectInstanceID) { return false; }, 6);
	EXPECT_FALSE(conquest.isActive());

	conquest.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 7);
	conquest.update({{FAR_TOWN, HERO, 4, 4}}, OTHER_HERO, enemy, 8);
	EXPECT_FALSE(conquest.isActive());
}

TEST(Nullkiller2Conquest, survivesASaveAndStartsEmptyFromAnOldOne)
{
	Conquest conquest;
	conquest.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 5);

	const Conquest loaded = Conquest::fromJson(conquest.toJson());
	EXPECT_EQ(loaded.town, FAR_TOWN);
	EXPECT_EQ(loaded.hero, HERO);
	EXPECT_EQ(loaded.startDay, 5);
	EXPECT_EQ(loaded.estimatedTurns, 4);

	EXPECT_FALSE(Conquest::fromJson(JsonNode()).isActive());
}

namespace
{
class Nullkiller2ConquestMarch : public NullkillerTest
{
public:
	const PlayerColor player{0};

	/// a strong hero on the sixth day of a week, two turns of marching away from the only enemy town,
	/// next to which an enemy hero with the given number of dragons may stand
	void startMarch(int enemyDragons = 0)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2Conquest")
			.playerActive(player)
			.hero({5, 5, 0}, HeroTypeID(0), player)
			.heroGarrison({{CreatureID::AZURE_DRAGON, 20}})
			// a player without a town has no main hero
			.town({5, 12, 0}, FactionID::CASTLE, player)
			.playerActive(PlayerColor(1))
			.town({32, 32, 0}, FactionID::CASTLE, PlayerColor(1));
		if(enemyDragons > 0)
		{
			builder
				.hero({24, 32, 0}, HeroTypeID(1), PlayerColor(1))
				.heroGarrison({{CreatureID::AZURE_DRAGON, enemyDragons}});
		}
		startWithMap(std::move(builder));
		revealMap(player);
		// the sixth day of a week: two turns of marching end in the next one
		gameState()->day = 6;
	}
};
}

TEST_F(Nullkiller2ConquestMarch, goesOnToAChosenTownWhichIsReachedNextWeek)
{
	startMarch();

	const auto gateway = makeGateway(player);
	auto * hero = findHeroAt({5, 5, 0});
	ASSERT_NE(hero, nullptr);
	hero->setMovementPoints(1500);

	// the hit map is built from the paths of the enemy heroes, so it comes before the paths of the own heroes
	gateway->nullkiller->dangerHitMap->updateHitMap();
	preparePlanning(*gateway);
	gateway->nullkiller->objectClusterizer->clusterize();

	const auto attackPriority = [&](const NK2AI::Goals::TGoalVec & goals)
	{
		float priority = 0;
		for(const auto & goal : goals)
		{
			if(!goal->invalid())
				priority = std::max(priority, gateway->nullkiller->priorityEvaluator->evaluate(goal, NK2AI::PriorityEvaluator::KILL));
		}
		return priority;
	};

	const auto goals = NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get());
	EXPECT_FLOAT_EQ(attackPriority(goals), 0.0f);

	NK2AI::NullkillerTestAccess::updateConquest(*gateway->nullkiller, goals);
	ASSERT_TRUE(gateway->nullkiller->conquest.isActive());
	EXPECT_GT(attackPriority(goals), 0.0f);
}

TEST_F(Nullkiller2ConquestMarch, attacksAChosenTownNearAnEnemyHeroWhoIsSlightlyWeaker)
{
	startMarch(19);
	const auto gateway = makeGateway(player);
	auto * hero = findHeroAt({5, 5, 0});
	ASSERT_NE(hero, nullptr);
	hero->setMovementPoints(1500);

	// the hit map is built from the paths of the enemy heroes, so it comes before the paths of the own heroes
	gateway->nullkiller->dangerHitMap->updateHitMap();
	preparePlanning(*gateway);
	gateway->nullkiller->objectClusterizer->clusterize();
	const auto goals = NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get());
	NK2AI::NullkillerTestAccess::updateConquest(*gateway->nullkiller, goals);
	ASSERT_TRUE(gateway->nullkiller->conquest.isActive());

	float priority = 0;
	for(const auto & goal : goals)
	{
		if(!goal->invalid())
			priority = std::max(priority, gateway->nullkiller->priorityEvaluator->evaluate(goal, NK2AI::PriorityEvaluator::KILL));
	}
	EXPECT_GT(priority, 0.0f);
}

TEST_F(Nullkiller2ConquestMarch, readsTheChosenTownOfASavedGame)
{
	startMarch();
	Conquest saved;
	saved.update({{FAR_TOWN, HERO, 4, 4}}, HERO, enemy, 5);
	(*gameState()->players.at(player).playerLocalSettings)["nullkiller2"]["conquest"] = saved.toJson();

	const auto gateway = makeGateway(player);

	EXPECT_EQ(gateway->nullkiller->conquest.town, FAR_TOWN);
}

TEST_F(Nullkiller2ConquestMarch, keepsTheChosenTownInTheNextTurn)
{
	startMarch();
	GameHandlerTestClient client(gameState(), player);
	const auto gateway = makeGateway(player, &client);
	auto * hero = findHeroAt({5, 5, 0});
	ASSERT_NE(hero, nullptr);

	preparePlanning(*gateway);
	NK2AI::NullkillerTestAccess::updateConquest(*gateway->nullkiller, NK2AI::Goals::CaptureObjectsBehavior().decompose(gateway->nullkiller.get()));
	const Conquest chosen = gateway->nullkiller->conquest;
	ASSERT_TRUE(chosen.isActive());

	gameState()->day += 1;
	hero->setMovementPoints(0);
	gateway->nullkiller->makeTurn();

	EXPECT_EQ(gateway->nullkiller->conquest.town, chosen.town);
	EXPECT_EQ(gateway->nullkiller->conquest.startDay, chosen.startDay);
}
