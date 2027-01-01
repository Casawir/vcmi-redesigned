/*
 * CHeroSpecialtyTextTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/bonuses/Bonus.h"
#include "../../lib/bonuses/Limiters.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/Languages.h"

namespace test
{

class CHeroSpecialtyTextTest : public ::testing::Test
{
protected:
	CHero * hero = const_cast<CHero *>(HeroTypeID(HeroTypeID::decode("core:drakon")).toHeroType());
	const CreatureID gnoll{CreatureID::decode("core:gnoll")};
	const CreatureID marauder{CreatureID::decode("core:gnollMarauder")};
	const CreatureID alternate{CreatureID::decode("core:peasant")};
	const std::string written = LIBRARY->generaltexth->translate(hero->getSpecialtyDescriptionTextID());
	const BonusList specialty = hero->specialty;

	void TearDown() override
	{
		hero->specialty = specialty;
		upgradedFrom(alternate).erase(gnoll);
		describe(written);
	}

	static std::set<CreatureID> & upgradedFrom(const CreatureID & creature)
	{
		return const_cast<CCreature *>(creature.toCreature())->upgradedFrom;
	}

	/// as a mod that gives gnolls a second upgrade leaves them after loading
	void addAlternate()
	{
		upgradedFrom(alternate).insert(gnoll);
	}

	void addLimiter(const CreatureID & creature, BonusType type = BonusType::NONE)
	{
		auto limiter = std::make_shared<CCreatureTypeLimiter>();
		limiter->setCreature(creature);
		auto bonus = std::make_shared<Bonus>();
		bonus->type = type;
		bonus->limiter = limiter;
		hero->specialty.push_back(bonus);
	}

	void describe(const std::string & text) const
	{
		JsonNode translation;
		translation[hero->getSpecialtyDescriptionTextID()].String() = text;
		const_cast<CGeneralTextHandler &>(*LIBRARY->generaltexth).loadTranslationOverrides("core", Languages::getPreferredLanguage(), translation);
	}

	static std::string pluralName(const CreatureID & creature)
	{
		return creature.toCreature()->getNamePluralTranslated();
	}

	static std::string listed(const std::string & units)
	{
		return "\n\n" + LIBRARY->generaltexth->translate("vcmi.specialization.appliesTo") + " " + units;
	}
};

TEST_F(CHeroSpecialtyTextTest, ListsNothingForACreatureAndItsUpgrade)
{
	EXPECT_EQ(hero->getSpecialtyDescriptionTranslated(), written);
}

TEST_F(CHeroSpecialtyTextTest, ListsTheUnitsOfACreatureSpecialtyWithAnAlternateUpgrade)
{
	addAlternate();

	EXPECT_EQ(hero->getSpecialtyDescriptionTranslated(), written + listed(pluralName(gnoll) + ", " + pluralName(marauder) + ", " + pluralName(alternate)));
}

TEST_F(CHeroSpecialtyTextTest, ListsNothingWhenTheTextNamesEveryUnit)
{
	addAlternate();
	const std::string text = pluralName(gnoll) + ", " + pluralName(marauder) + ", " + pluralName(alternate);
	describe(text);

	EXPECT_EQ(hero->getSpecialtyDescriptionTranslated(), text);
}

TEST_F(CHeroSpecialtyTextTest, ListsACreatureAcceptedWithoutItsUpgrades)
{
	addAlternate();
	const CreatureID pikeman{CreatureID::decode("core:pikeman")};
	addLimiter(pikeman);

	EXPECT_THAT(hero->getSpecialtyDescriptionTranslated(), ::testing::HasSubstr(pluralName(pikeman)));
}

TEST_F(CHeroSpecialtyTextTest, LeavesOutCreaturesWhichTheHeroOnlyConverts)
{
	addAlternate();
	const CreatureID pikeman{CreatureID::decode("core:pikeman")};
	addLimiter(pikeman, BonusType::SPECIAL_UPGRADE);

	EXPECT_THAT(hero->getSpecialtyDescriptionTranslated(), ::testing::Not(::testing::HasSubstr(pluralName(pikeman))));
}

TEST_F(CHeroSpecialtyTextTest, SkipsALimiterWhoseCreatureIsNotLoaded)
{
	addLimiter(CreatureID());

	EXPECT_EQ(hero->getSpecialtyDescriptionTranslated(), written);
}

}
