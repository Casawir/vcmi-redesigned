/*
 * CCreatureTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../../lib/CCreatureHandler.h"
#include "../../lib/bonuses/Limiters.h"
#include "../../lib/bonuses/Propagators.h"
#include "../../lib/bonuses/Updaters.h"
#include "../../lib/json/JsonNode.h"

namespace test
{

using namespace ::testing;

class CCreatureTest : public Test
{
public:
	MOCK_METHOD4(registarCb, void(int32_t, int32_t, const std::string &, const std::string &));
protected:
	std::shared_ptr<CCreature> subject;

	void SetUp() override
	{
		subject = std::make_shared<CCreature>();
	}
};

TEST_F(CCreatureTest, RegistersIcons)
{
	subject->iconIndex = 4242;
	subject->smallIconName = "Test1";
	subject->largeIconName = "Test2";

	auto cb = [this](auto && PH1, auto && PH2, auto && PH3, auto && PH4) 
	{
		registarCb(std::forward<decltype(PH1)>(PH1), std::forward<decltype(PH2)>(PH2), std::forward<decltype(PH3)>(PH3), std::forward<decltype(PH4)>(PH4));
	};

	EXPECT_CALL(*this, registarCb(Eq(4242), Eq(0), "CPRSMALL", "Test1"));
	EXPECT_CALL(*this, registarCb(Eq(4242), Eq(0), "TWCRPORT", "Test2"));

	subject->registerIcons(cb);
}

static std::shared_ptr<Bonus> makeBonus(BonusType type, BonusSource source = BonusSource::CREATURE_ABILITY, int value = 1)
{
	return std::make_shared<Bonus>(BonusDuration::PERMANENT, type, source, value, BonusSourceID());
}

TEST_F(CCreatureTest, AbilitiesIncludePropagatedAndLimitedBonuses)
{
	auto own = makeBonus(BonusType::FLYING);
	auto forArmy = makeBonus(BonusType::MORALE);
	forArmy->addPropagator(std::make_shared<CPropagatorNodeType>(BonusNodeType::ARMY));
	auto limited = makeBonus(BonusType::LUCK);
	limited->addLimiter(std::make_shared<RankRangeLimiter>(1));
	auto experience = makeBonus(BonusType::STACKS_SPEED, BonusSource::STACK_EXPERIENCE);
	experience->addLimiter(std::make_shared<RankRangeLimiter>(1));

	for(const auto & bonus : {own, forArmy, limited, experience})
		subject->addNewBonus(bonus);

	EXPECT_THAT(subject->getAbilities(), UnorderedElementsAre(own, forArmy, limited));
}

TEST_F(CCreatureTest, AbilitiesDoNotRepeatBonusesWhoseLimiterAcceptsTheCreature)
{
	const auto whenFlying = std::make_shared<HasAnotherBonusLimiter>(BonusType::FLYING);

	auto flying = makeBonus(BonusType::FLYING);
	// stacking keeps only the stronger one
	auto strong = makeBonus(BonusType::MAGIC_RESISTANCE, BonusSource::CREATURE_ABILITY, 20);
	auto weak = makeBonus(BonusType::MAGIC_RESISTANCE, BonusSource::CREATURE_ABILITY, 10);
	strong->stacking = weak->stacking = "resistance";
	// the updater puts a copy into getBonuses()
	auto updated = makeBonus(BonusType::LUCK);
	updated->addUpdater(std::make_shared<OwnerUpdater>());
	// accepted while both resistances count, no longer accepted once stacking has dropped one of them
	const auto whenResistant = std::make_shared<HasAnotherBonusLimiter>(BonusType::MAGIC_RESISTANCE);
	whenResistant->minValue = 25;
	auto kept = makeBonus(BonusType::MORALE);
	kept->addLimiter(whenResistant);
	auto keptAsCopy = makeBonus(BonusType::STACKS_SPEED);
	keptAsCopy->addLimiter(whenResistant);
	keptAsCopy->addUpdater(std::make_shared<OwnerUpdater>());
	// both accepted before stacking, each behind a limiter of its own
	auto defence = makeBonus(BonusType::ENEMY_DEFENCE_REDUCTION, BonusSource::CREATURE_ABILITY, 40);
	auto weakDefence = makeBonus(BonusType::ENEMY_DEFENCE_REDUCTION, BonusSource::CREATURE_ABILITY, 30);
	for(const auto & bonus : {defence, weakDefence})
	{
		auto limiter = std::make_shared<HasAnotherBonusLimiter>(BonusType::MAGIC_RESISTANCE);
		limiter->minValue = 25;
		bonus->addLimiter(limiter);
		bonus->stacking = "defence";
		subject->addNewBonus(bonus);
	}
	// the creature does not shoot, so this one is not in getBonuses()
	auto whenShooting = makeBonus(BonusType::NO_MELEE_PENALTY);
	whenShooting->addLimiter(std::make_shared<HasAnotherBonusLimiter>(BonusType::SHOOTER));

	for(const auto & bonus : {strong, weak, updated})
		bonus->addLimiter(whenFlying);
	for(const auto & bonus : {flying, strong, weak, updated, kept, keptAsCopy, whenShooting})
		subject->addNewBonus(bonus);

	const auto abilities = subject->getAbilities();

	EXPECT_EQ(abilities.size(), 7);
	EXPECT_TRUE(vstd::contains(abilities, defence));
	EXPECT_FALSE(vstd::contains(abilities, weakDefence));
	EXPECT_EQ(std::count(abilities.begin(), abilities.end(), kept), 1);
	EXPECT_FALSE(vstd::contains(abilities, keptAsCopy));
	EXPECT_TRUE(vstd::contains(abilities, whenShooting));
	EXPECT_TRUE(vstd::contains(abilities, strong));
	EXPECT_FALSE(vstd::contains(abilities, weak));
	EXPECT_FALSE(vstd::contains(abilities, updated));
}

}
