/*
 * ResourceSpellTest.cpp, part of VCMI engine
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
#include "../../../lib/bonuses/Bonus.h"
#include "../../../lib/battle/BattleInfo.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"

namespace
{
constexpr int pikeman = 0;
}

/// A hero spell with a price in resources
class ResourceSpellTest : public BattleTestFixture
{
public:
	static inline const BattleHex allyHex = BattleHex(3, 5);
	static inline const BattleHex enemyHex = BattleHex(12, 5);

	CStack * ally = nullptr;
	SpellID spell;

	void startRuneBattle(int wood, int crystal)
	{
		startGame();
		startBattle();
		ally = addStack(BattleSide::ATTACKER, CreatureID(pikeman), allyHex, 100);
		addStack(BattleSide::DEFENDER, CreatureID(pikeman), enemyHex, 100);
		spell = spellByName("vcmi-test:testResourceSpell");
		teachSpell(attackerSideHero, spell);
		resources()[GameResID::WOOD] = wood;
		resources()[GameResID::CRYSTAL] = crystal;
	}

	ResourceSet & resources()
	{
		return gameState()->players.at(attackerSideHero->getOwner()).resources;
	}
};

TEST_F(ResourceSpellTest, castTakesResourcesAndNoMana)
{
	startRuneBattle(5, 1);
	const auto mana = attackerSideHero->mana;

	ASSERT_TRUE(castAsHero(attackerSideHero, spell, ally));

	EXPECT_EQ(resources()[GameResID::WOOD], 3);
	EXPECT_EQ(resources()[GameResID::CRYSTAL], 0);
	EXPECT_EQ(attackerSideHero->mana, mana);
}

TEST_F(ResourceSpellTest, noCastWithoutEveryResource)
{
	startRuneBattle(5, 0);

	EXPECT_FALSE(castAsHero(attackerSideHero, spell, ally));

	EXPECT_EQ(resources()[GameResID::WOOD], 5);
}

TEST_F(ResourceSpellTest, castWithoutMana)
{
	startRuneBattle(2, 1);
	attackerSideHero->mana = 0;

	EXPECT_TRUE(castAsHero(attackerSideHero, spell, ally));
}

TEST_F(ResourceSpellTest, castsAreRememberedForAReplayOfTheBattle)
{
	startRuneBattle(5, 1);

	ASSERT_TRUE(castAsHero(attackerSideHero, spell, ally));

	const ResourceSet & spent = battle()->getSide(BattleSide::ATTACKER).spentResources;
	EXPECT_EQ(spent[GameResID::WOOD], 2);
	EXPECT_EQ(spent[GameResID::CRYSTAL], 1);
}

TEST_F(ResourceSpellTest, aSpellTurnedBackByAMagicMirrorIsPaidFor)
{
	startRuneBattle(5, 0);
	const SpellID curse = spellByName("vcmi-test:testResourceCurse");
	teachSpell(attackerSideHero, curse);
	auto * enemy = addStack(BattleSide::DEFENDER, CreatureID(pikeman), BattleHex(12, 3), 10);
	enemy->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::MAGIC_MIRROR, BonusSource::OTHER, 100, BonusSourceID()));

	ASSERT_TRUE(castAsHero(attackerSideHero, curse, enemy));

	EXPECT_EQ(resources()[GameResID::WOOD], 4);
}
