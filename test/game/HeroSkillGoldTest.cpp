/*
 * HeroSkillGoldTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../mock/TinyMapGameTest.h"

#include "../../lib/bonuses/Bonus.h"
#include "../../lib/entities/hero/CHeroHandler.h"
#include "../../lib/entities/hero/HeroSpecialization.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/modding/ModScope.h"

namespace
{
const PlayerColor OWNER(0);

class HeroSkillGoldTest : public TinyMapGameTest
{
protected:
	void startGame(int earners)
	{
		const std::string text = R"({"treasurer" : {
			"bonuses" : {"gold" : {"type" : "GENERATE_RESOURCE", "subtype" : "resource.gold", "val" : 500, "valueType" : "BASE_NUMBER"}},
			"aiValue" : {"might" : 5, "magic" : 5}},
			"growing" : {"bonuses" : {"gold" : {"type" : "GENERATE_RESOURCE", "subtype" : "resource.gold", "val" : 20, "valueType" : "BASE_NUMBER", "updater" : "TIMES_HERO_LEVEL"}}},
			"lordHaart" : {"hero" : "core:lordHaart", "aiValue" : {"might" : 5, "magic" : 5}},
			"flyers" : {"bonuses" : {"gold" : {"type" : "GENERATE_RESOURCE", "subtype" : "resource.gold", "val" : 300, "valueType" : "BASE_NUMBER",
				"limiters" : [{"type" : "HAS_ANOTHER_BONUS_LIMITER", "bonusType" : "FLYING"}]}}}})";
		JsonNode specializations(text.data(), text.size(), "specializations");
		specializations.setModScope(ModScope::scopeGame());
		overrideSettingBeforeInit(EGameSettings::HEROES_SPECIALIZATIONS, specializations);

		JsonNode limit;
		limit.Integer() = earners;
		overrideSettingBeforeInit(EGameSettings::HEROES_SKILL_GOLD_EARNERS, limit);

		TinyH3M::TinyH3MBuilder builder(EMapFormat::SOD);
		builder.size(36, false)
			.playerActive(OWNER)
			.hero({14, 12, 0}, HeroTypeID(HeroTypeID::decode("orrin")), OWNER)
			.hero({18, 12, 0}, HeroTypeID(HeroTypeID::decode("lordHaart")), OWNER);
		startWithMap(std::move(builder));

		first = findHeroAt({14, 12, 0});
		specialist = findHeroAt({18, 12, 0});
		ASSERT_NE(first, nullptr);
		ASSERT_NE(specialist, nullptr);
		for(auto * hero : {first, specialist})
			estates(hero, MasteryLevel::NONE);
	}

	static void estates(CGHeroInstance * hero, int level)
	{
		hero->setSecSkillLevel(SecondarySkill::ESTATES, level, ChangeValueMode::ABSOLUTE);
	}

	static int gold(const CGHeroInstance * hero)
	{
		return hero->dailyIncome()[EGameResID::GOLD];
	}

	CGHeroInstance * first = nullptr;
	CGHeroInstance * specialist = nullptr;
};
}

TEST_F(HeroSkillGoldTest, everyHeroIsPaidWithoutALimit)
{
	startGame(0);
	estates(first, MasteryLevel::EXPERT);
	estates(specialist, MasteryLevel::BASIC);

	EXPECT_EQ(gold(first), 500);
	EXPECT_EQ(gold(specialist), specialist->skillGold());
	EXPECT_EQ(first->skillGoldThreshold(), 0);
}

TEST_F(HeroSkillGoldTest, onlyTheHeroWithTheMostSkillGoldIsPaid)
{
	startGame(1);
	estates(first, MasteryLevel::EXPERT);
	estates(specialist, MasteryLevel::BASIC);
	ASSERT_GT(specialist->skillGold(), 125) << "the specialty must raise the gold of the skill";

	EXPECT_EQ(gold(first), 500);
	EXPECT_EQ(gold(specialist), 0) << "the part added by the specialty must go with the skill";
	EXPECT_EQ(specialist->skillGoldThreshold(), 500);

	estates(specialist, MasteryLevel::EXPERT);
	EXPECT_EQ(gold(first), 0);
	EXPECT_GT(gold(specialist), 500);
}

TEST_F(HeroSkillGoldTest, ofEqualHeroesOneIsPaid)
{
	startGame(1);
	// without Estates both have the 500 of the specialization and nothing else
	first->addSpecialization("treasurer");
	specialist->addSpecialization("treasurer");

	EXPECT_EQ(gold(first) + gold(specialist), 500);
}

TEST_F(HeroSkillGoldTest, anUnpaidHeroGetsNothingFromAnyFormOfSpecializationGold)
{
	startGame(1);
	first->level = 10;
	estates(first, MasteryLevel::BASIC);
	first->addSpecialization("growing");
	first->addSpecialization("lordHaart");
	const int whilePaid = gold(first);
	EXPECT_GT(whilePaid, 125 + 200) << "both specializations must raise the gold";
	EXPECT_EQ(first->skillGold(), whilePaid);

	estates(specialist, MasteryLevel::EXPERT);
	specialist->addSpecialization("treasurer");
	EXPECT_EQ(gold(first), 0);

	first->addSpecialization("flyers");
	EXPECT_EQ(gold(first), 0) << "gold whose condition the hero does not meet must not be taken from the player";
}

TEST_F(HeroSkillGoldTest, goldFromOtherSourcesIsNotLimited)
{
	startGame(1);
	estates(first, MasteryLevel::EXPERT);
	for(const auto source : {BonusSource::ARTIFACT, BonusSource::HERO_SPECIAL})
	{
		specialist->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::GENERATE_RESOURCE, source, 350,
			BonusSourceID(), BonusSubtypeID(GameResID(EGameResID::GOLD))));
	}

	EXPECT_EQ(gold(specialist), 700);
}

TEST_F(HeroSkillGoldTest, botWantsNoGoldThatWouldNotBePaid)
{
	startGame(1);
	const HeroSpecialization treasurer("treasurer", first->cb->getSettings());
	EXPECT_EQ(treasurer.aiValue(*first), 5);

	const HeroSpecialization moreEstates("lordHaart", first->cb->getSettings());
	estates(first, MasteryLevel::BASIC);
	EXPECT_EQ(moreEstates.aiValue(*first), 5);

	specialist->addSpecialization("treasurer");
	estates(specialist, MasteryLevel::EXPERT);
	EXPECT_EQ(treasurer.aiValue(*first), 0);
	EXPECT_EQ(moreEstates.aiValue(*first), 0);
}
