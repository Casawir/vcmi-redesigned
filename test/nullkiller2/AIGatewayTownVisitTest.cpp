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
#include "AI/Nullkiller2/Engine/Nullkiller.h"

#include "mock/GameHandlerTestClient.h"
#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/entities/artifact/CArtifact.h"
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

class Nullkiller2_TownVisit : public NullkillerTest
{
protected:
	/// A strong hero and a weak one, the latter is a scout as long as there is one town
	void start(FactionID faction, const std::string & mainCreature)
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

	std::unique_ptr<GameHandlerTestClient> client;
	std::unique_ptr<NK2AI::AIGateway> gateway;
};
}

TEST_F(Nullkiller2_TownVisit, mainHeroLeavesUnitsThatLowerMoraleInAnEmptyTown)
{
	start(FactionID::CASTLE, "griffin");
	findHeroAt(MAIN_POS)->setCreature(SlotID(1), CreatureID::PEASANT, 5);

	const auto * hero = visitTownWith(MAIN_POS, 0);

	EXPECT_EQ(hero->stacksCount(), 1);
	EXPECT_TRUE(expectAt<CGTownInstance>(TOWN_POS)->getSlotFor(CreatureID(CreatureID::PEASANT)).validSlot());
	EXPECT_EQ(expectAt<CGTownInstance>(TOWN_POS)->stacksCount(), 1);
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

TEST_F(Nullkiller2_TownVisit, mainHeroBuysTheWarMachineOfTheSmithy)
{
	start(FactionID::CASTLE, "angel");

	const auto * hero = visitTownWith(MAIN_POS, 20000);

	EXPECT_TRUE(hero->hasArt(ArtifactID::BALLISTA));
}

TEST_F(Nullkiller2_TownVisit, scoutDoesNotBuyWarMachines)
{
	start(FactionID::CASTLE, "angel");

	const auto * hero = visitTownWith(SCOUT_POS, 20000);

	EXPECT_FALSE(hero->hasArt(ArtifactID::BALLISTA));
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
