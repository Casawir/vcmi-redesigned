/*
 * ArmyManagerTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 */
#include "StdInc.h"

#include "AI/Nullkiller2/Analyzers/ArmyManager.h"

#include "mock/TinyH3MBuilder.h"
#include "nullkiller2/NullkillerTest.h"

#include "lib/mapObjects/CGDwelling.h"
#include "lib/mapObjects/CGHeroInstance.h"

TEST(Nullkiller2_Analyzers_ArmyManager, armyWithoutOneSourceCreatureDoesNotTakeWholeSource)
{
	CGHeroInstance source(nullptr);
	ASSERT_TRUE(source.setCreature(SlotID(0), CreatureID(0), 1));
	ASSERT_TRUE(source.setCreature(SlotID(1), CreatureID(14), 5));

	// e.g. the best army kept only one faction, so creature 14 stays in the source
	const std::vector<NK2AI::SlotInfo> partial = { { CreatureID(0).toCreature(), 1, 1 } };
	EXPECT_FALSE(NK2AI::ArmyManager::takesWholeSource(&source, partial));

	const std::vector<NK2AI::SlotInfo> whole = { { CreatureID(0).toCreature(), 1, 1 }, { CreatureID(14).toCreature(), 5, 5 } };
	EXPECT_TRUE(NK2AI::ArmyManager::takesWholeSource(&source, whole));
}

using Nullkiller2_Analyzers_ArmyManagerMap = NullkillerTest;

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, shortOfGoldTheStrongestCreatureOfADwellingIsBoughtFirst)
{
	const PlayerColor player(0);
	const CreatureID redDragon(CreatureID::decode("redDragon"));

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.hero({5, 5, 0}, HeroTypeID(0), player)
		.heroGarrison({{CreatureID::PEASANT, 1}});
	startWithMap(std::move(builder));
	const auto gateway = makeGateway(player);

	// as with a Portal of Summoning, which follows the town's own levels
	CGDwelling dwelling(nullptr);
	dwelling.creatures = {{1, {redDragon}}, {12, {CreatureID(CreatureID::decode("gnoll"))}}};

	TResources resources;
	resources[EGameResID::GOLD] = 2500;
	resources[EGameResID::SULFUR] = 1;

	const auto army = gateway->nullkiller->armyManager->getArmyAvailableToBuy(findHeroAt({5, 5, 0}), &dwelling, resources);

	ASSERT_EQ(army.size(), 1);
	EXPECT_EQ(army.front().creID, redDragon);
}

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, warMachinesAreBoughtBallistaFirst)
{
	CGDwelling factory(nullptr);
	for(const auto * machine : {"ballista", "firstAidTent", "ammoCart"})
		factory.creatures.push_back({1, {CreatureID(CreatureID::decode(machine))}});

	// the ballista deals damage, so gold must not go to the other two first
	EXPECT_EQ(NK2AI::ArmyManager::purchaseOrder(factory).front(), 0);
}

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, targetKeepsOwnArmyWhenOnlyWantedUnitMustStayInSource)
{
	const PlayerColor player(0);

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.hero({5, 5, 0}, HeroTypeID(0), player)
		.heroGarrison({{CreatureID::SKELETON, 1}})
		.hero({6, 5, 0}, HeroTypeID(1), player)
		.heroGarrison({{CreatureID(13), 1}});
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(player);
	const auto * target = findHeroAt({5, 5, 0});
	const auto * source = findHeroAt({6, 5, 0});
	ASSERT_NE(target, nullptr);
	ASSERT_NE(source, nullptr);

	// undead would only lower morale of the archangel (13), which is the last unit of its hero
	const auto army = gateway->nullkiller->armyManager->getBestArmy(target, target, source, TerrainId::GRASS);

	ASSERT_EQ(army.size(), 1) << "an empty army makes the AI move away the last unit of the target";
	EXPECT_EQ(army.front().creature->getId(), CreatureID::SKELETON);
}

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, unitsThatLowerMoraleAreOutcastsUnlessTheHeroLeads)
{
	const PlayerColor player(0);
	const std::vector<std::pair<CreatureID, uint16_t>> army = {{CreatureID(CreatureID::decode("griffin")), 200}, {CreatureID::PEASANT, 5}};

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.hero({5, 5, 0}, HeroTypeID(0), player)
		.heroGarrison(army)
		.heroSecondarySkills({})
		.hero({7, 5, 0}, HeroTypeID(1), player)
		.heroGarrison(army)
		.heroSecondarySkills({{SecondarySkill::LEADERSHIP, 3}});
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(player);
	const auto * plain = findHeroAt({5, 5, 0});
	const auto * leader = findHeroAt({7, 5, 0});
	const auto & armyManager = gateway->nullkiller->armyManager;

	// peasants take the +1 of an army of one faction from the griffins
	EXPECT_EQ(armyManager->getMoraleOutcasts(plain, plain), std::vector<SlotID>{SlotID(1)});
	// the morale of an expert leader is at its limit with or without them
	EXPECT_TRUE(armyManager->getMoraleOutcasts(leader, leader).empty());
}

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, temporaryMoraleIsNotCounted)
{
	const PlayerColor player(0);

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.hero({5, 5, 0}, HeroTypeID(0), player)
		.heroGarrison({{CreatureID(CreatureID::decode("griffin")), 200}, {CreatureID(CreatureID::decode("centaur")), 45}})
		.heroSecondarySkills({});
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(player);
	auto * cursed = findHeroAt({5, 5, 0});

	// as after a Warrior's Tomb: until the next battle the centaurs would not be worth their morale
	cursed->addNewBonus(std::make_shared<Bonus>(BonusDuration::ONE_BATTLE, BonusType::MORALE, BonusSource::OBJECT_TYPE, -3, BonusSourceID()));

	EXPECT_TRUE(gateway->nullkiller->armyManager->getMoraleOutcasts(cursed, cursed).empty());
}

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, unitsThatCostNoMoraleAreNotOutcasts)
{
	const PlayerColor player(0);
	const std::vector<std::pair<CreatureID, uint16_t>> withAngels = {{CreatureID(CreatureID::decode("angel")), 20}, {CreatureID(CreatureID::decode("centaur")), 20}};
	const std::vector<std::pair<CreatureID, uint16_t>> mixed = {{CreatureID(CreatureID::decode("griffin")), 200}, {CreatureID(CreatureID::decode("centaur")), 20}};

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.hero({5, 5, 0}, HeroTypeID(0), player)
		.heroGarrison(withAngels)
		.heroSecondarySkills({{SecondarySkill::LEADERSHIP, 2}})
		.hero({7, 5, 0}, HeroTypeID(1), player)
		.heroGarrison(mixed);
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(player);
	const auto * angels = findHeroAt({5, 5, 0});
	auto * alliance = findHeroAt({7, 5, 0});
	const auto & armyManager = gateway->nullkiller->armyManager;

	// the morale of the angels keeps this army at the limit, with or without the centaurs
	EXPECT_TRUE(armyManager->getMoraleOutcasts(angels, angels).empty());

	NewArtifact artifact;
	artifact.artHolder = alliance->id;
	artifact.artId = ArtifactID(ArtifactID::decode("angelicAlliance"));
	artifact.pos = ArtifactPosition::RIGHT_HAND;
	gameState()->apply(artifact);

	// Angelic Alliance mixes good and neutral units at no cost
	EXPECT_TRUE(armyManager->getMoraleOutcasts(alliance, alliance).empty());
}

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, unitsAreOutcastsOnlyIfTheBestMixIsWithoutThem)
{
	const PlayerColor player(0);
	const CreatureID griffin(CreatureID::decode("griffin"));
	const CreatureID centaur(CreatureID::decode("centaur"));

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.hero({5, 5, 0}, HeroTypeID(0), player)
		.heroGarrison({{griffin, 1000}, {CreatureID::SKELETON, 400}, {centaur, 240}})
		.hero({7, 5, 0}, HeroTypeID(1), player)
		.heroGarrison({{griffin, 1000}, {CreatureID::SKELETON, 500}, {centaur, 250}});
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(player);
	const auto * first = findHeroAt({5, 5, 0});
	const auto * second = findHeroAt({7, 5, 0});
	const auto & armyManager = gateway->nullkiller->armyManager;

	// the skeletons are stronger than the centaurs; alone with the griffins they pay off in the second army,
	// but the centaurs pay off more, and next to them the skeletons do not
	EXPECT_EQ(armyManager->getMoraleOutcasts(first, first), std::vector<SlotID>{SlotID(1)});
	EXPECT_EQ(armyManager->getMoraleOutcasts(second, second), std::vector<SlotID>{SlotID(1)});
}

TEST_F(Nullkiller2_Analyzers_ArmyManagerMap, onlyCheapUnitsOfANecropolisArmyBecomeSkeletons)
{
	const PlayerColor player(0);

	TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
	builder.size(36, false)
		.playerActive(player)
		.hero({5, 5, 0}, HeroTypeID(0), player)
		.heroGarrison({{CreatureID::SKELETON, 200}, {CreatureID::PEASANT, 50}, {CreatureID(CreatureID::decode("archangel")), 1}})
		.hero({7, 5, 0}, HeroTypeID(1), player)
		.heroGarrison({{CreatureID(CreatureID::decode("griffin")), 200}, {CreatureID::PEASANT, 50}});
	startWithMap(std::move(builder));

	const auto gateway = makeGateway(player);
	const auto * necromancer = findHeroAt({5, 5, 0});
	const auto * knight = findHeroAt({7, 5, 0});
	const auto & armyManager = gateway->nullkiller->armyManager;

	EXPECT_EQ(armyManager->getSlotsForSkeletons(necromancer, necromancer), std::vector<SlotID>{SlotID(1)});
	EXPECT_TRUE(armyManager->getSlotsForSkeletons(knight, knight).empty());
}
