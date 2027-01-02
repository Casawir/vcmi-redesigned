/*
 * AIGatewayTownVisitTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/AIGateway.h"
#include "AI/Nullkiller2/Analyzers/ArmyManager.h"
#include "AI/Nullkiller2/Engine/Nullkiller.h"
#include "AI/Nullkiller2/Goals/StayAtTown.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/entities/artifact/CArtifact.h"
#include "lib/gameState/CGameState.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/mapObjects/army/CCommanderInstance.h"
#include "lib/networkPacks/PacksForClient.h"

namespace
{
const PlayerColor PLAYER(0);
const PlayerColor ENEMY(1);

const int3 MAIN_POS(5, 5, 0);
const int3 SCOUT_POS(7, 5, 0);
const int3 TOWN_POS(15, 15, 0);

const std::string COMMANDER_ARTIFACT = "vcmi-test:testCommanderBadge";

/// Lets an artifact into one more slot for the time of a test, as a mod's war machine would fit there
class ExtraSlot
{
public:
	ExtraSlot(ArtifactID artifact, ArtifactPosition slot)
		: slots(const_cast<std::vector<ArtifactPosition> &>(artifact.toArtifact()->getPossibleSlots().at(ArtBearer::HERO)))
		, original(slots)
	{
		slots.push_back(slot);
	}

	~ExtraSlot()
	{
		slots = original;
	}

private:
	std::vector<ArtifactPosition> & slots;
	const std::vector<ArtifactPosition> original;
};

/// Makes two creatures alternates of each other for the time of a test, as a mod's alternate upgrade is
class Alternates
{
public:
	Alternates(CreatureID first, CreatureID second)
		: first(const_cast<CCreature *>(first.toCreature()))
		, second(const_cast<CCreature *>(second.toCreature()))
		, firstUpgrades(this->first->upgrades)
		, secondUpgrades(this->second->upgrades)
	{
		this->first->upgrades.insert(second);
		this->second->upgrades.insert(first);
	}

	~Alternates()
	{
		first->upgrades = firstUpgrades;
		second->upgrades = secondUpgrades;
	}

private:
	CCreature * first;
	CCreature * second;
	const std::set<CreatureID> firstUpgrades;
	const std::set<CreatureID> secondUpgrades;
};

class Nullkiller2_TownVisit : public NullkillerTest
{
protected:
	/// A strong hero and a weak one, the latter is a scout as long as there is one town
	void start(FactionID faction, const std::string & mainCreature, std::optional<int3> helmetPos = std::nullopt)
	{
		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder
			.size(36, false)
			.name("NK2TownVisit")
			.playerActive(PLAYER)
			.playerActive(ENEMY)
			.town(TOWN_POS, faction, PLAYER)
			.hero(MAIN_POS, HeroTypeID(HeroTypeID::decode("orrin")), PLAYER)
			.heroGarrison({{CreatureID(CreatureID::decode(mainCreature)), 200}})
			.hero(SCOUT_POS, HeroTypeID(HeroTypeID::decode("valeska")), PLAYER)
			.heroGarrison({{CreatureID(CreatureID::decode("pikeman")), 1}})
			.town({30, 30, 0}, FactionID::CASTLE, ENEMY);

		if(helmetPos)
			builder.artifact(*helmetPos, ArtifactID(ArtifactID::decode("hellstormHelmet")));

		startWithMap(std::move(builder));
	}

	/// Lets the hero at the given position visit the town holding a smithy and the given gold
	const CGHeroInstance * visitTownWith(const int3 & heroPos, int gold, std::optional<ArtifactID> inBallistaSlot = std::nullopt)
	{
		auto * town = expectAt<CGTownInstance>(TOWN_POS);
		town->addBuilding(BuildingID::BLACKSMITH);

		const auto * hero = findHeroAt(heroPos);
		EXPECT_NE(hero, nullptr);

		if(inBallistaSlot)
		{
			NewArtifact artifact;
			artifact.artHolder = hero->id;
			artifact.artId = *inBallistaSlot;
			artifact.pos = ArtifactPosition::MACH1;
			gameState()->apply(artifact);
		}

		SetResources resources;
		resources.player = PLAYER;
		resources.res[EGameResID::GOLD] = gold;
		gameState()->apply(resources);

		ChangeObjPos moveHero;
		moveHero.objid = hero->id;
		moveHero.nPos = town->visitablePos();
		moveHero.initiator = PLAYER;
		gameState()->apply(moveHero);

		HeroVisitCastle visit;
		visit.startVisit = true;
		visit.tid = town->id;
		visit.hid = hero->id;
		gameState()->apply(visit);

		client = std::make_unique<GameHandlerTestClient>(gameState(), PLAYER);
		gateway = makeGateway(PLAYER, client.get());
		preparePlanning(*gateway);
		gateway->performObjectInteraction(town, NK2AI::HeroPtr(hero, gateway->cc.get()));

		return hero;
	}

	static ArtifactID artifact(const std::string & name)
	{
		return ArtifactID(ArtifactID::decode(name));
	}

	void give(const CGHeroInstance * hero, const std::string & name, ArtifactPosition position)
	{
		NewArtifact pack;
		pack.artHolder = hero->id;
		pack.artId = artifact(name);
		pack.pos = position;
		gameState()->apply(pack);
	}

	/// Puts one hero into the garrison and the other into the town, so that they can trade
	void meetInTown(const CGHeroInstance & garrison, const CGHeroInstance & visiting)
	{
		const auto * town = expectAt<CGTownInstance>(TOWN_POS);
		const auto moveToTown = [this, town](const CGHeroInstance & hero)
		{
			ChangeObjPos move;
			move.objid = hero.id;
			move.nPos = town->visitablePos();
			move.initiator = PLAYER;
			gameState()->apply(move);
		};

		moveToTown(garrison);
		SetHeroesInTown heroes;
		heroes.tid = town->id;
		heroes.garrison = garrison.id;
		gameState()->apply(heroes);

		moveToTown(visiting);
		HeroVisitCastle visit;
		visit.startVisit = true;
		visit.tid = town->id;
		visit.hid = visiting.id;
		gameState()->apply(visit);
	}

	static bool commanderWears(const CGHeroInstance & hero, const std::string & name)
	{
		return hero.getCommander()->hasArt(artifact(name), true);
	}

	/// A strong and a weak hero in one town, each with a commander, the weak one's wearing a commander artifact
	std::pair<const CGHeroInstance *, const CGHeroInstance *> meetWithCommanderArtifactOnTheScout()
	{
		overrideSettingBeforeInit(EGameSettings::MODULE_COMMANDERS, true);
		start(FactionID::CASTLE, "griffin");
		const auto * hero = findHeroAt(MAIN_POS);
		const auto * other = findHeroAt(SCOUT_POS);
		give(other, COMMANDER_ARTIFACT, ArtifactPosition::BACKPACK_START);
		connect();
		NK2AI::AIGateway::pickBestArtifacts(gateway->cc, other);
		EXPECT_TRUE(commanderWears(*other, COMMANDER_ARTIFACT));
		meetInTown(*hero, *other);

		return {hero, other};
	}

	/// Lets the AI send requests to the server
	void connect()
	{
		client = std::make_unique<GameHandlerTestClient>(gameState(), PLAYER);
		gateway = makeGateway(PLAYER, client.get());
	}

	std::unique_ptr<GameHandlerTestClient> client;
	std::unique_ptr<NK2AI::AIGateway> gateway;
};
}

TEST_F(Nullkiller2_TownVisit, mainHeroLeavesUnitsThatLowerMoraleInAnEmptyTown)
{
	start(FactionID::CASTLE, "griffin");
	// three factions and the undead: morale -1 for a hero with basic Leadership
	findHeroAt(MAIN_POS)->setCreature(SlotID(1), CreatureID::SKELETON, 5);
	findHeroAt(MAIN_POS)->setCreature(SlotID(2), CreatureID::PEASANT, 5);

	const auto * hero = visitTownWith(MAIN_POS, 0);

	EXPECT_EQ(hero->stacksCount(), 1);
	EXPECT_EQ(expectAt<CGTownInstance>(TOWN_POS)->stacksCount(), 2);
}

TEST_F(Nullkiller2_TownVisit, shortOfGoldTheHighestLevelIsBoughtFirst)
{
	start(FactionID::CASTLE, "griffin");
	const auto pikeman = CreatureID(CreatureID::decode("pikeman"));
	const auto angel = CreatureID(CreatureID::decode("angel"));
	const auto * town = expectAt<CGTownInstance>(TOWN_POS);

	SetAvailableCreatures available;
	available.tid = town->id;
	available.creatures = town->creatures;
	available.creatures.at(0) = {14, {pikeman}};
	available.creatures.at(6) = {1, {angel}};
	gameState()->apply(available);

	const auto * hero = visitTownWith(MAIN_POS, 0);

	// the price of one angel, which 14 pikemen would cut into
	SetResources resources;
	resources.player = PLAYER;
	resources.res[EGameResID::GOLD] = 3000;
	resources.res[EGameResID::GEMS] = 1;
	gameState()->apply(resources);

	gateway->recruitCreatures(town, hero);

	const auto count = [hero](CreatureID creature)
	{
		int total = 0;
		for(const auto & [slot, stack] : hero->Slots())
		{
			if(stack->getCreatureID() == creature)
				total += stack->getCount();
		}
		return total;
	};

	EXPECT_EQ(count(angel), 1);
	EXPECT_EQ(count(pikeman), 0);
}

TEST_F(Nullkiller2_TownVisit, mainHeroKeepsUnitsThatOnlyTakeTheMoraleBonus)
{
	start(FactionID::CASTLE, "griffin");
	findHeroAt(MAIN_POS)->setCreature(SlotID(1), CreatureID::PEASANT, 5);
	// as after a Warrior's Tomb: the morale is below 0 only until the next battle
	findHeroAt(MAIN_POS)->addNewBonus(std::make_shared<Bonus>(BonusDuration::ONE_BATTLE, BonusType::MORALE, BonusSource::OBJECT_TYPE, -3, BonusSourceID()));

	const auto * hero = visitTownWith(MAIN_POS, 0);

	EXPECT_EQ(hero->stacksCount(), 2);
}

TEST_F(Nullkiller2_TownVisit, stackIsNotExchangedForItsAlternate)
{
	start(FactionID::CASTLE, "griffin");
	const auto pikeman = CreatureID(CreatureID::decode("pikeman"));
	const auto halberdier = CreatureID(CreatureID::decode("halberdier"));
	// stands in for an alternate which the AI rates higher than the stack
	const auto swordsman = CreatureID(CreatureID::decode("swordsman"));
	const Alternates alternates(halberdier, swordsman);
	findHeroAt(MAIN_POS)->setCreature(SlotID(1), halberdier, 10);
	findHeroAt(MAIN_POS)->setCreature(SlotID(2), pikeman, 10);
	auto * town = expectAt<CGTownInstance>(TOWN_POS);
	town->creatures.at(0) = {0, {pikeman, halberdier, swordsman}};

	const auto * hero = visitTownWith(MAIN_POS, 20000);
	gateway->makePossibleUpgrades(hero);

	EXPECT_EQ(hero->getCreature(SlotID(1))->getId(), halberdier);
	// an ordinary upgrade is still taken, and it ends at the usual creature or the alternate, without a swap after it
	EXPECT_EQ(hero->getCreature(SlotID(2))->getId(), halberdier);
	// nor does a swap count as something to walk to the town for
	TResources resources;
	resources[EGameResID::GOLD] = 100000;
	EXPECT_EQ(gateway->nullkiller->armyManager->calculateCreaturesUpgrade(hero, town, resources).upgradeValue, 0);
}

TEST_F(Nullkiller2_TownVisit, necromancerTurnsCheapUnitsIntoSkeletons)
{
	start(FactionID::NECROPOLIS, "skeleton");
	findHeroAt(MAIN_POS)->setCreature(SlotID(1), CreatureID::PEASANT, 5);
	expectAt<CGTownInstance>(TOWN_POS)->addBuilding(BuildingID::SPECIAL_3);

	const auto * hero = visitTownWith(MAIN_POS, 0);

	ASSERT_EQ(hero->stacksCount(), 1);
	EXPECT_EQ(hero->getCreature(SlotID(0))->getId(), CreatureID::SKELETON);
	EXPECT_EQ(hero->getStackCount(SlotID(0)), 205);
}

TEST_F(Nullkiller2_TownVisit, heroAssemblesTheArtifactItHasAllPartsOf)
{
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	give(hero, "ringOfVitality", ArtifactPosition::RIGHT_RING);
	give(hero, "equestriansGloves", ArtifactPosition::LEFT_RING);
	give(hero, "vialOfLifeblood", ArtifactPosition::MISC1);
	give(hero, "ringOfLife", ArtifactPosition::BACKPACK_START);

	connect();
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero);

	EXPECT_TRUE(hero->hasArt(artifact("elixirOfLife"), true));
}

TEST_F(Nullkiller2_TownVisit, heroKeepsAnArtifactBetterThanTheCombinedOne)
{
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	give(hero, "spellBook", ArtifactPosition::SPELLBOOK);
	give(hero, "celestialNecklaceOfBliss", ArtifactPosition::NECK);
	give(hero, "ringOfConjuring", ArtifactPosition::RIGHT_RING);
	give(hero, "capeOfConjuring", ArtifactPosition::SHOULDERS);
	give(hero, "collarOfConjuring", ArtifactPosition::BACKPACK_START);

	connect();
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero);

	// the Ring of the Magi would take the neck, so the necklace with its primary skills would go
	EXPECT_TRUE(hero->hasArt(artifact("celestialNecklaceOfBliss"), true));
}

TEST_F(Nullkiller2_TownVisit, heroAssemblesTheAngelicAllianceInPlaceOfAStrongerArtifact)
{
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	give(hero, "helmOfHeavenlyEnlightenment", ArtifactPosition::HEAD);
	give(hero, "celestialNecklaceOfBliss", ArtifactPosition::NECK);
	give(hero, "swordOfJudgement", ArtifactPosition::RIGHT_HAND);
	give(hero, "lionsShieldOfCourage", ArtifactPosition::LEFT_HAND);
	give(hero, "armorOfWonder", ArtifactPosition::TORSO);
	give(hero, "bootsOfSpeed", ArtifactPosition::FEET);
	give(hero, "sandalsOfTheSaint", ArtifactPosition::BACKPACK_START);

	connect();
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero);

	// the boots count for more than the sandals, not for more than what the whole set adds
	EXPECT_TRUE(hero->hasArt(artifact("angelicAlliance"), true));
}

TEST_F(Nullkiller2_TownVisit, combinedArtifactTakesThePlaceOfTheWeakerRing)
{
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	give(hero, "spellBook", ArtifactPosition::SPELLBOOK);
	give(hero, "capeOfConjuring", ArtifactPosition::SHOULDERS);
	give(hero, "collarOfConjuring", ArtifactPosition::NECK);
	give(hero, "ringOfTheWayfarer", ArtifactPosition::RIGHT_RING);
	give(hero, "equestriansGloves", ArtifactPosition::LEFT_RING);
	give(hero, "ringOfConjuring", ArtifactPosition::BACKPACK_START);

	connect();
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero);

	EXPECT_TRUE(hero->hasArt(artifact("ringOfTheMagi"), true));
	EXPECT_TRUE(hero->hasArt(artifact("ringOfTheWayfarer"), true));
}

TEST_F(Nullkiller2_TownVisit, combinedArtifactStaysOnAfterTheNextLook)
{
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	give(hero, "spellBook", ArtifactPosition::SPELLBOOK);
	give(hero, "talismanOfMana", ArtifactPosition::MISC1);
	give(hero, "loinsOfLegion", ArtifactPosition::MISC2);
	give(hero, "torsoOfLegion", ArtifactPosition::MISC3);
	give(hero, "armsOfLegion", ArtifactPosition::MISC4);
	give(hero, "headOfLegion", ArtifactPosition::MISC5);
	give(hero, "legsOfLegion", ArtifactPosition::BACKPACK_START);

	connect();
	// the AI looks at the artifacts after every pass, and the statue must not give way to the talisman then
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero);
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero);

	EXPECT_TRUE(hero->hasArt(artifact("statueOfLegion"), true));
}

// a player cannot move a spellbook between heroes either
TEST_F(Nullkiller2_TownVisit, mainHeroLeavesTheOtherItsSpellbook)
{
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	auto * other = findHeroAt(SCOUT_POS);
	give(other, "spellBook", ArtifactPosition::SPELLBOOK);
	ASSERT_FALSE(hero->hasSpellbook());
	meetInTown(*hero, *other);

	connect();
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero, other);

	EXPECT_TRUE(other->hasSpellbook());
	EXPECT_FALSE(hero->hasSpellbook());
}

TEST_F(Nullkiller2_TownVisit, heroAssemblesBeforeTheOtherHeroTakesTheParts)
{
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	auto * other = findHeroAt(SCOUT_POS);
	give(hero, "ringOfTheWayfarer", ArtifactPosition::RIGHT_RING);
	give(hero, "equestriansGloves", ArtifactPosition::LEFT_RING);
	give(hero, "ringOfVitality", ArtifactPosition::BACKPACK_START);
	give(hero, "ringOfLife", ArtifactPosition::BACKPACK_START);
	give(other, "vialOfLifeblood", ArtifactPosition::MISC1);
	meetInTown(*hero, *other);

	connect();
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero, other);

	EXPECT_TRUE(hero->hasArt(artifact("elixirOfLife"), true));
}

TEST_F(Nullkiller2_TownVisit, commanderWearsTheArtifactFromTheBackpackOfItsHero)
{
	overrideSettingBeforeInit(EGameSettings::MODULE_COMMANDERS, true);
	start(FactionID::CASTLE, "griffin");
	auto * hero = findHeroAt(MAIN_POS);
	give(hero, COMMANDER_ARTIFACT, ArtifactPosition::BACKPACK_START);

	connect();
	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero);

	EXPECT_TRUE(commanderWears(*hero, COMMANDER_ARTIFACT));
	EXPECT_TRUE(hero->artifactsInBackpack.empty());
}

TEST_F(Nullkiller2_TownVisit, commanderArtifactsFollowTheArmy)
{
	const auto [hero, other] = meetWithCommanderArtifactOnTheScout();

	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero, other);

	EXPECT_TRUE(commanderWears(*hero, COMMANDER_ARTIFACT));
	EXPECT_FALSE(commanderWears(*other, COMMANDER_ARTIFACT));
}

TEST_F(Nullkiller2_TownVisit, deadCommanderTakesNoArtifactFromALivingOne)
{
	const auto [hero, other] = meetWithCommanderArtifactOnTheScout();
	gameState()->getHero(hero->id)->getCommander()->setAlive(false);

	NK2AI::AIGateway::pickBestArtifacts(gateway->cc, hero, other);

	EXPECT_TRUE(commanderWears(*other, COMMANDER_ARTIFACT));
}

TEST_F(Nullkiller2_TownVisit, mainHeroBuysTheWarMachineOfTheSmithy)
{
	start(FactionID::CASTLE, "angel");

	const auto * hero = visitTownWith(MAIN_POS, 20000);

	EXPECT_TRUE(hero->hasArt(ArtifactID::BALLISTA));
}

TEST_F(Nullkiller2_TownVisit, heroWithFirstAidBuysTheTentWithLessGoldToSpare)
{
	start(FactionID::RAMPART, "angel");
	findHeroAt(MAIN_POS)->setSecSkillLevel(SecondarySkill::FIRST_AID, MasteryLevel::BASIC, ChangeValueMode::ABSOLUTE);

	const auto * hero = visitTownWith(MAIN_POS, 3000);

	EXPECT_TRUE(hero->hasArt(ArtifactID::FIRST_AID_TENT));
}

TEST_F(Nullkiller2_TownVisit, heroWithoutFirstAidDoesNotBuyATentShortOfGold)
{
	start(FactionID::RAMPART, "angel");

	const auto * hero = visitTownWith(MAIN_POS, 3000);

	EXPECT_FALSE(hero->hasArt(ArtifactID::FIRST_AID_TENT));
}

TEST_F(Nullkiller2_TownVisit, heroWithTheBiggestArmyBuysTheSpellbookAlsoWhenNotTheMainOne)
{
	start(FactionID::CASTLE, "angel");
	findHeroAt(MAIN_POS)->setPrimarySkill(PrimarySkill::ATTACK, 40, ChangeValueMode::ABSOLUTE);
	findHeroAt(SCOUT_POS)->setCreature(SlotID(0), CreatureID(CreatureID::decode("angel")), 220);
	expectAt<CGTownInstance>(TOWN_POS)->addBuilding(BuildingID::MAGES_GUILD_1);

	const auto * hero = visitTownWith(SCOUT_POS, 20000);

	EXPECT_TRUE(hero->hasSpellbook());
}

TEST_F(Nullkiller2_TownVisit, mainHeroAlreadyInTownBuysTheSpellbookOnItsTurn)
{
	start(FactionID::CASTLE, "angel");
	// visits before the guild stands, so the visit itself buys nothing
	const auto * hero = visitTownWith(MAIN_POS, 20000);
	expectAt<CGTownInstance>(TOWN_POS)->addBuilding(BuildingID::MAGES_GUILD_1);
	ASSERT_FALSE(hero->hasSpellbook());
	SetMovePoints stopHero(hero->id, 0);
	gameState()->apply(stopHero);

	gateway->nullkiller->makeTurn();

	EXPECT_TRUE(hero->hasSpellbook());
}

TEST_F(Nullkiller2_TownVisit, mainHeroGoesBackToItsTownForNewSpells)
{
	start(FactionID::CASTLE, "angel");
	auto * town = expectAt<CGTownInstance>(TOWN_POS);
	town->addBuilding(BuildingID::MAGES_GUILD_1);
	const auto * hero = findHeroAt(MAIN_POS);
	give(hero, "spellBook", ArtifactPosition::SPELLBOOK);
	revealMap(PLAYER);
	ASSERT_FALSE(town->spells.at(0).empty());
	const auto spell = town->spells.at(0).front();
	ASSERT_FALSE(hero->spellbookContainsSpell(spell));

	connect();
	gateway->nullkiller->makeTurn();

	EXPECT_TRUE(hero->spellbookContainsSpell(spell));
}

TEST_F(Nullkiller2_TownVisit, mainHeroLowOnManaGoesToStayInItsTown)
{
	start(FactionID::CASTLE, "angel");
	auto * town = expectAt<CGTownInstance>(TOWN_POS);
	town->addBuilding(BuildingID::MAGES_GUILD_1);
	auto * hero = findHeroAt(MAIN_POS);
	give(hero, "spellBook", ArtifactPosition::SPELLBOOK);
	// he knows what the guild has, so only the mana leads him there
	for(const auto spell : town->spells.at(0))
		hero->addSpellToSpellbook(spell);
	hero->addSpellToSpellbook(SpellID::MAGIC_ARROW);
	hero->mana = 0;
	revealMap(PLAYER);

	connect();
	gateway->nullkiller->makeTurn();

	EXPECT_EQ(hero->getVisitedTown(), town);
}

TEST_F(Nullkiller2_TownVisit, mainHeroLowOnManaDoesNotLeaveItsTownForAnArtifact)
{
	// within one day's ride of the town
	start(FactionID::CASTLE, "angel", int3(15, 29, 0));
	auto * town = expectAt<CGTownInstance>(TOWN_POS);
	town->addBuilding(BuildingID::MAGES_GUILD_1);
	auto * mainHero = findHeroAt(MAIN_POS);
	give(mainHero, "spellBook", ArtifactPosition::SPELLBOOK);
	for(const auto spell : town->spells.at(0))
		mainHero->addSpellToSpellbook(spell);
	mainHero->addSpellToSpellbook(SpellID::MAGIC_ARROW);
	mainHero->mana = 0;
	// the scout would take the artifact first
	SetMovePoints stopScout(findHeroAt(SCOUT_POS)->id, 0);
	gameState()->apply(stopScout);
	revealMap(PLAYER);
	ChangeObjPos moveHero;
	moveHero.objid = mainHero->id;
	moveHero.nPos = town->visitablePos();
	moveHero.initiator = PLAYER;
	gameState()->apply(moveHero);
	HeroVisitCastle visit;
	visit.startVisit = true;
	visit.tid = town->id;
	visit.hid = mainHero->id;
	gameState()->apply(visit);

	// part of the day is gone: with all of it left, the artifact is worth more than the refill
	mainHero->setMovementPoints(1500);

	connect();
	gateway->nullkiller->makeTurn();

	EXPECT_EQ(mainHero->getVisitedTown(), town);
}

TEST_F(Nullkiller2_TownVisit, heroStoppedShortOfItsTownIsNotHeldForTheDay)
{
	start(FactionID::CASTLE, "angel");
	const auto * town = expectAt<CGTownInstance>(TOWN_POS);
	const auto * hero = findHeroAt(MAIN_POS);
	revealMap(PLAYER);
	connect();
	preparePlanning(*gateway);
	std::vector<NK2AI::AIPath> paths;
	gateway->nullkiller->pathfinder->calculatePathInfo(paths, town->visitablePos());
	ASSERT_FALSE(paths.empty());
	ASSERT_EQ(paths.front().targetHero, hero);

	// the chain to the town can end early, and then the goal finds the hero still on the way
	NK2AI::Goals::StayAtTown(town, paths.front()).accept(gateway.get());

	EXPECT_EQ(gateway->nullkiller->getHeroLockedReason(hero), NK2AI::HeroLockedReason::NOT_LOCKED);
}

TEST_F(Nullkiller2_TownVisit, scoutDoesNotBuyWarMachines)
{
	start(FactionID::CASTLE, "angel");

	const auto * hero = visitTownWith(SCOUT_POS, 20000);

	EXPECT_FALSE(hero->hasArt(ArtifactID::BALLISTA));
}

TEST_F(Nullkiller2_TownVisit, heroWithTheBiggestArmyBuysTheWarMachineAlsoWhenNotTheMainOne)
{
	start(FactionID::CASTLE, "angel");
	// his skills keep the first hero the main one, although the other now has a bigger army
	findHeroAt(MAIN_POS)->setPrimarySkill(PrimarySkill::ATTACK, 40, ChangeValueMode::ABSOLUTE);
	findHeroAt(SCOUT_POS)->setCreature(SlotID(0), CreatureID(CreatureID::decode("angel")), 220);

	const auto * hero = visitTownWith(SCOUT_POS, 20000);

	ASSERT_EQ(gateway->nullkiller->heroManager->getHeroRoleOrDefault(NK2AI::HeroPtr(hero, gateway->cc.get())), NK2AI::HeroRole::SCOUT);
	EXPECT_TRUE(hero->hasArt(ArtifactID::BALLISTA));
}

TEST_F(Nullkiller2_TownVisit, warMachineDoesNotTakeTheGoldNeededForTheArmy)
{
	start(FactionID::CASTLE, "angel");

	const auto * hero = visitTownWith(MAIN_POS, 6000);

	EXPECT_FALSE(hero->hasArt(ArtifactID::BALLISTA));
}

TEST_F(Nullkiller2_TownVisit, warMachineDoesNotDestroyAnotherOneInItsSlot)
{
	// a mod may put its own war machine into the ballista slot, the ammo cart stands in for it here
	start(FactionID::CASTLE, "angel");
	const ExtraSlot modWarMachine(ArtifactID::AMMO_CART, ArtifactPosition::MACH1);

	const auto * hero = visitTownWith(MAIN_POS, 20000, ArtifactID(ArtifactID::AMMO_CART));

	ASSERT_NE(hero->getSlot(ArtifactPosition::MACH1), nullptr);
	EXPECT_EQ(hero->getSlot(ArtifactPosition::MACH1)->getArt()->getTypeId(), ArtifactID(ArtifactID::AMMO_CART));
	EXPECT_FALSE(hero->hasArt(ArtifactID::BALLISTA));
}

TEST_F(Nullkiller2_TownVisit, ammoCartIsNotBoughtForAnArmyWithoutShooters)
{
	start(FactionID::TOWER, "angel");

	const auto * hero = visitTownWith(MAIN_POS, 20000);

	EXPECT_FALSE(hero->hasArt(ArtifactID::AMMO_CART));
}

TEST_F(Nullkiller2_TownVisit, ammoCartIsBoughtForShooters)
{
	start(FactionID::TOWER, "marksman");

	const auto * hero = visitTownWith(MAIN_POS, 20000);

	EXPECT_TRUE(hero->hasArt(ArtifactID::AMMO_CART));
}
