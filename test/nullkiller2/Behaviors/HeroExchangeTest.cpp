/*
 * HeroExchangeTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIGateway.h"
#include "AI/Nullkiller2/Behaviors/GatherArmyBehavior.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Markers/HeroExchange.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/networkPacks/PacksForClient.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);

const int3 MAIN_POS(5, 5, 0);
const int3 SCOUT_POS(7, 5, 0);
const int3 TOWN_POS(15, 15, 0);
const int3 SECOND_TOWN_POS(25, 5, 0);

class Nullkiller2_HeroExchange : public NullkillerTest
{
protected:
	/// A strong hero wearing a Centaur's Axe and a weak one wearing a better weapon.
	/// With one town only the strong hero is a main one, with two towns both are
	void startWithStrongAndWeakHero(bool secondTown = false, int weakPikemen = 10, int strongPikemen = 0)
	{
		std::vector<std::pair<CreatureID, uint16_t>> strongArmy{{CreatureID(CreatureID::decode("angel")), 20}};

		if(strongPikemen > 0)
			strongArmy.emplace_back(CreatureID(CreatureID::decode("pikeman")), strongPikemen);

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2HeroExchange")
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.town(TOWN_POS, FactionID::CASTLE, PLAYER)
			.hero(MAIN_POS, HeroTypeID(HeroTypeID::decode("orrin")), PLAYER)
			.heroGarrison(strongArmy)
			.heroEquipped({{ArtifactPosition::RIGHT_HAND, ArtifactID(ArtifactID::decode("centaurAxe"))}})
			.hero(SCOUT_POS, HeroTypeID(HeroTypeID::decode("valeska")), PLAYER)
			.heroGarrison({{CreatureID(CreatureID::decode("pikeman")), weakPikemen}})
			.heroEquipped({{ArtifactPosition::RIGHT_HAND, ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight"))}})
			.town({30, 30, 0}, FactionID::CASTLE, ENEMY);

		if(secondTown)
			builder.town(SECOND_TOWN_POS, FactionID::CASTLE, PLAYER);

		startWithMap(std::move(builder));
	}

	/// Planned paths on which the carrier arrives with the army of the other hero
	static int countChains(NK2AI::Nullkiller & ai, const CGHeroInstance * carrier, const CGHeroInstance * other)
	{
		int chains = 0;

		for(int x = 0; x < 36; ++x)
		{
			for(int y = 0; y < 36; ++y)
			{
				for(const auto & path : ai.pathfinder->getPathInfo(int3(x, y, 0)))
				{
					if(path.targetHero == carrier && path.containsHero(other))
						++chains;
				}
			}
		}

		return chains;
	}

	/// The server lets two heroes trade without an exchange window only inside the same town
	void putIntoOneTown(const CGHeroInstance & visiting, const CGHeroInstance & garrisoned) const
	{
		const auto * town = expectAt<CGTownInstance>(TOWN_POS);

		for(const auto * hero : {&visiting, &garrisoned})
		{
			ChangeObjPos moveHero;
			moveHero.objid = hero->id;
			moveHero.nPos = town->visitablePos();
			moveHero.initiator = PLAYER;
			gameState()->apply(moveHero);
		}

		SetHeroesInTown setHeroes;
		setHeroes.tid = town->id;
		setHeroes.visiting = ObjectInstanceID::NONE;
		setHeroes.garrison = garrisoned.id;
		gameState()->apply(setHeroes);

		HeroVisitCastle visit;
		visit.startVisit = true;
		visit.tid = town->id;
		visit.hid = visiting.id;
		gameState()->apply(visit);
	}

	/// Plans and runs the delivery of the gather army behavior to the strong hero
	static void deliverToStrongHero(NK2AI::AIGateway & gateway)
	{
		auto & ai = *gateway.nullkiller;
		NK2AI::NullkillerTestAccess::prepareState(ai);

		const auto goals = NK2AI::Goals::GatherArmyBehavior().decompose(&ai);
		const auto delivery = std::ranges::find_if(goals, [&ai](const auto & goal)
		{
			return std::ranges::any_of(goal->decompose(&ai), [](const auto & part)
			{
				return part->goalType == NK2AI::Goals::HERO_EXCHANGE;
			});
		});

		ASSERT_NE(delivery, goals.end()) << "no delivery was planned";
		const auto evaluator = ai.priorityEvaluators->acquire();
		EXPECT_GT(evaluator->evaluate(*delivery, NK2AI::PriorityEvaluator::EXPLORE_AND_GATHER), 0);
		EXPECT_GE(evaluator->buildEvaluationContext(*delivery).armyGrowth, 1000) << "the artifact does not count towards the delivery";
		// accepted directly: the mock client does not report sent requests, so executeTask would call it a failure
		NK2AI::Goals::taskptr(**delivery)->accept(&gateway);
	}

	static ArtifactID weaponOf(const CGHeroInstance & hero)
	{
		const auto * slot = hero.getSlot(ArtifactPosition::RIGHT_HAND);
		return slot && slot->getArt() ? slot->getArt()->getTypeId() : ArtifactID::NONE;
	}
};
}

TEST_F(Nullkiller2_HeroExchange, strongHeroKeepsArmyAndTakesBetterWeaponWhenReachingWeakOne)
{
	startWithStrongAndWeakHero();

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	preparePlanning(*gateway);
	putIntoOneTown(*strong, *weak);
	gateway->nullkiller->setActive(strong, weak->visitablePos());

	const auto armyBefore = strong->getArmyStrength();
	const auto weakArmyBefore = weak->getArmyStrength();
	gateway->exchangeArmyAndArtifacts(strong, weak);

	EXPECT_GE(strong->getArmyStrength(), armyBefore);
	EXPECT_LE(weak->getArmyStrength(), weakArmyBefore);
	EXPECT_EQ(weaponOf(*strong), ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight")));
}

TEST_F(Nullkiller2_HeroExchange, weakHeroReachingStrongOneHandsOverArmyAndWeapon)
{
	startWithStrongAndWeakHero();

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	preparePlanning(*gateway);
	putIntoOneTown(*weak, *strong);
	gateway->nullkiller->setActive(weak, strong->visitablePos());

	const auto armyBefore = strong->getArmyStrength();
	gateway->exchangeArmyAndArtifacts(weak, strong);

	EXPECT_GT(strong->getArmyStrength(), armyBefore);
	EXPECT_EQ(weaponOf(*strong), ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight")));
}

TEST_F(Nullkiller2_HeroExchange, betterWeaponIsWorthADeliveryToTheStrongHero)
{
	startWithStrongAndWeakHero();

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	NK2AI::AIPath fromWeak;
	fromWeak.targetHero = weak;
	fromWeak.heroArmy = weak;

	NK2AI::AIPath fromStrong;
	fromStrong.targetHero = strong;
	fromStrong.heroArmy = strong;

	EXPECT_GT(NK2AI::Goals::HeroExchange(strong, fromWeak).getArtifactUpgradeValue(), 0u);
	EXPECT_EQ(NK2AI::Goals::HeroExchange(weak, fromStrong).getArtifactUpgradeValue(), 0u)
		<< "the worn axe is worse than the weapon the receiving hero already carries";
}

TEST_F(Nullkiller2_HeroExchange, betterWeaponReachesTheVisitingStrongHeroFromTheGarrison)
{
	startWithStrongAndWeakHero();

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	putIntoOneTown(*strong, *weak);

	const auto armyBefore = strong->getArmyStrength();
	deliverToStrongHero(*gateway);

	EXPECT_GE(strong->getArmyStrength(), armyBefore);
	EXPECT_FALSE(strong->isGarrisoned());
	EXPECT_EQ(weaponOf(*strong), ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight")));
}

TEST_F(Nullkiller2_HeroExchange, betterWeaponReachesTheGarrisonedStrongHeroFromTheVisitor)
{
	startWithStrongAndWeakHero();

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	putIntoOneTown(*weak, *strong);

	const auto armyBefore = strong->getArmyStrength();
	deliverToStrongHero(*gateway);

	EXPECT_GE(strong->getArmyStrength(), armyBefore);
	EXPECT_EQ(weaponOf(*strong), ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight")));
}

TEST_F(Nullkiller2_HeroExchange, weakHeroLeavingTheGarrisonDoesNotTakeTheStrongHeroArmy)
{
	startWithStrongAndWeakHero();

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	preparePlanning(*gateway);
	// the heroes of the town have just swapped: the weak one is on the way out, the strong one stays
	putIntoOneTown(*weak, *strong);

	const auto armyBefore = strong->getArmyStrength();
	gateway->moveCreaturesToHero(expectAt<CGTownInstance>(TOWN_POS));

	EXPECT_EQ(strong->getArmyStrength(), armyBefore);
}

TEST_F(Nullkiller2_HeroExchange, mainHeroCollectsTheArmyOfAStrongerMainHeroInTheGarrison)
{
	startWithStrongAndWeakHero(true);

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	// the garrisoned hero also has the better skills, so only the two main roles let the visitor take the army
	strong->setPrimarySkill(PrimarySkill::ATTACK, 10, ChangeValueMode::ABSOLUTE);
	preparePlanning(*gateway);
	putIntoOneTown(*weak, *strong);
	auto & heroManager = *gateway->nullkiller->heroManager;
	ASSERT_GT(heroManager.evaluateHero(strong), heroManager.evaluateHero(weak));
	ASSERT_EQ(heroManager.getHeroRoleOrDefaultInefficient(weak), NK2AI::HeroRole::MAIN);

	const auto weakArmyBefore = weak->getArmyStrength();
	gateway->moveCreaturesToHero(expectAt<CGTownInstance>(TOWN_POS));

	EXPECT_GT(weak->getArmyStrength(), weakArmyBefore) << "hero chains count on this army";
}

TEST_F(Nullkiller2_HeroExchange, armyAndWeaponStayTogetherWhenTwoMainHeroesMeet)
{
	startWithStrongAndWeakHero(true);

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	preparePlanning(*gateway);
	putIntoOneTown(*strong, *weak);
	gateway->nullkiller->setActive(strong, weak->visitablePos());

	ASSERT_EQ(gateway->nullkiller->heroManager->getHeroRoleOrDefaultInefficient(weak), NK2AI::HeroRole::MAIN);
	const auto weakArmyBefore = weak->getArmyStrength();
	gateway->exchangeArmyAndArtifacts(strong, weak);

	EXPECT_GT(weak->getArmyStrength(), weakArmyBefore);
	EXPECT_EQ(weaponOf(*weak), ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight")))
		<< "the hero who got the army would fight it without the better weapon";
}

TEST_F(Nullkiller2_HeroExchange, betterFighterReachingAnotherMainHeroKeepsTheArmyAndTakesTheirs)
{
	startWithStrongAndWeakHero(true);

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	GameHandlerTestClient client(gameState(), PLAYER);
	const auto gateway = makeGateway(PLAYER, &client);
	strong->setPrimarySkill(PrimarySkill::ATTACK, 10, ChangeValueMode::ABSOLUTE);
	preparePlanning(*gateway);
	putIntoOneTown(*strong, *weak);
	gateway->nullkiller->setActive(strong, weak->visitablePos());

	auto & heroManager = *gateway->nullkiller->heroManager;
	ASSERT_GT(heroManager.evaluateHero(strong), heroManager.evaluateHero(weak));
	ASSERT_EQ(heroManager.getHeroRoleOrDefaultInefficient(weak), NK2AI::HeroRole::MAIN);
	const auto armyBefore = strong->getArmyStrength();
	gateway->exchangeArmyAndArtifacts(strong, weak);

	EXPECT_GT(strong->getArmyStrength(), armyBefore);
	EXPECT_EQ(weaponOf(*strong), ArtifactID(ArtifactID::decode("blackshardOfTheDeadKnight")));
}

TEST_F(Nullkiller2_HeroExchange, chainsNeverHandTheArmyOfAMainHeroToAScout)
{
	// enough pikemen for the strong hero to plan a chain that collects them, and one pikeman of his own,
	// so he does not outrun the weak hero: a slower carrier with less experience is skipped anyway
	startWithStrongAndWeakHero(false, 300, 1);

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	const auto gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	NK2AI::NullkillerTestAccess::prepareState(ai);

	EXPECT_GT(countChains(ai, strong, weak), 0);
	EXPECT_EQ(countChains(ai, weak, strong), 0);
}

TEST_F(Nullkiller2_HeroExchange, chainsNeverHandTheArmyOfABetterMainHeroToAWeakerOne)
{
	// the armies of the scout case above, with two towns so that both heroes are main ones
	startWithStrongAndWeakHero(true, 300, 1);

	auto * strong = findHeroAt(MAIN_POS);
	auto * weak = findHeroAt(SCOUT_POS);
	ASSERT_NE(strong, nullptr);
	ASSERT_NE(weak, nullptr);

	const auto gateway = makeGateway(PLAYER);
	auto & ai = *gateway->nullkiller;
	strong->setPrimarySkill(PrimarySkill::ATTACK, 10, ChangeValueMode::ABSOLUTE);
	NK2AI::NullkillerTestAccess::prepareState(ai);

	ASSERT_EQ(ai.heroManager->getHeroRoleOrDefaultInefficient(weak), NK2AI::HeroRole::MAIN);
	ASSERT_GT(ai.heroManager->evaluateHero(strong), ai.heroManager->evaluateHero(weak));

	EXPECT_GT(countChains(ai, strong, weak), 0);
	EXPECT_EQ(countChains(ai, weak, strong), 0);
}
