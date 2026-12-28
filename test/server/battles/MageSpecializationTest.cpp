/*
 * MageSpecializationTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "BattleTestFixture.h"

#include "../../../lib/battle/CPlayerBattleCallback.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/spells/CSpell.h"

namespace
{
constexpr int pikeman = 0;
constexpr int archer = 2;

const std::string counterName = "core:counterspell";
const std::string imbueName = "core:imbueArrows";

bool isCursed(const CStack * unit)
{
	return unit->hasBonusFrom(BonusSource::SPELL_EFFECT, BonusSourceID(SpellID(SpellID::CURSE)));
}
}

/// The bonuses that the specializations of a spellcasting hero grant
class MageSpecializationTest : public BattleTestFixture
{
public:
	static inline const BattleHex allyHex = BattleHex(3, 5);
	static inline const BattleHex enemyHex = BattleHex(12, 5);
	static inline const BattleHex secondEnemyHex = BattleHex(12, 8);

	CStack * ally = nullptr;
	CStack * enemy = nullptr;

	void startMageBattle()
	{
		overrideSettingBeforeInit(EGameSettings::COMBAT_HERO_ORDERS, true);
		startGame();
		startBattle();
		ally = addStack(BattleSide::ATTACKER, CreatureID(pikeman), allyHex, 1000);
		enemy = addStack(BattleSide::DEFENDER, CreatureID(pikeman), enemyHex, 1000);
		for(auto * hero : {attackerSideHero, defenderSideHero})
		{
			for(const auto spell : {SpellID::MAGIC_ARROW, SpellID::ICE_BOLT, SpellID::LIGHTNING_BOLT, SpellID::CURSE})
				teachSpell(hero, SpellID(spell));
			hero->setPrimarySkill(PrimarySkill::SPELL_POWER, 10, ChangeValueMode::ABSOLUTE);
		}
	}

	static void grant(CGHeroInstance * hero, BonusType type, int val, BonusSubtypeID subtype = BonusSubtypeID())
	{
		hero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, type, BonusSource::OTHER, val, BonusSourceID(), subtype));
	}

	bool loadArrows(SpellID spell)
	{
		BattleAction action = BattleAction::makeHeroSpell(BattleSide::ATTACKER, battle::Target(1), spellByName(imbueName));
		action.subtype = BonusSubtypeID(spell);
		// a hero action needs a unit of the side to be active
		battle()->activeStack = ally->unitId();
		return act(action);
	}

	/// Health that one cast of the attacking hero takes from the unit
	int64_t damageOf(SpellID spell, CStack * target)
	{
		const auto before = target->getAvailableHealth();
		EXPECT_TRUE(castAsHero(attackerSideHero, spell, target));
		return before - target->getAvailableHealth();
	}
};

TEST_F(MageSpecializationTest, echoHitsAgainForHalf)
{
	startMageBattle();
	const auto plain = damageOf(SpellID::MAGIC_ARROW, enemy);
	endRound();

	grant(attackerSideHero, BonusType::SPELL_ECHO_CHANCE, 100);

	EXPECT_EQ(damageOf(SpellID::MAGIC_ARROW, enemy), plain + plain / 2);
	// the echo is shown as a second cast, but it is not one
	EXPECT_EQ(gameState()->getBattle(BattleID(0))->getSide(BattleSide::ATTACKER).castSpellsCount, 1);
}

TEST_F(MageSpecializationTest, secondDamageSpellOfARoundDoesHalf)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, 1);
	attackerSideHero->mana = 100;

	const auto plain = damageOf(SpellID::MAGIC_ARROW, enemy);
	EXPECT_EQ(damageOf(SpellID::MAGIC_ARROW, enemy), plain / 2);
	endRound();
	EXPECT_EQ(damageOf(SpellID::MAGIC_ARROW, enemy), plain);
}

TEST_F(MageSpecializationTest, spellWithoutDamageDoesNotHalveTheNextOne)
{
	startMageBattle();
	const auto plain = damageOf(SpellID::MAGIC_ARROW, enemy);
	endRound();
	grant(attackerSideHero, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, 1);
	attackerSideHero->mana = 100;

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::CURSE, enemy));
	EXPECT_EQ(damageOf(SpellID::MAGIC_ARROW, enemy), plain);
}

TEST_F(MageSpecializationTest, echoOfASecondDamageSpellIsHalfOfItsHalf)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, 1);
	attackerSideHero->mana = 100;
	const auto plain = damageOf(SpellID::MAGIC_ARROW, enemy);

	grant(attackerSideHero, BonusType::SPELL_ECHO_CHANCE, 100);
	EXPECT_EQ(damageOf(SpellID::MAGIC_ARROW, enemy), plain / 2 + plain / 2 / 2);
}

TEST_F(MageSpecializationTest, reflectedSecondDamageSpellDoesHalfToo)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, 1);
	attackerSideHero->mana = 100;
	// the mirror picks any unit of the caster, so only the large stack is left to be picked
	for(const auto & stack : battle()->stacks)
		if(stack->unitSide() == BattleSide::ATTACKER && stack.get() != ally)
			injure(stack.get(), stack->getAvailableHealth());
	const auto plain = damageOf(SpellID::MAGIC_ARROW, enemy);
	endRound();

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, enemy));
	enemy->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::MAGIC_MIRROR, BonusSource::OTHER, 100, BonusSourceID()));
	const auto before = ally->getAvailableHealth();
	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, enemy));

	EXPECT_EQ(before - ally->getAvailableHealth(), plain / 2);
}

TEST_F(MageSpecializationTest, wallOfASecondDamageSpellBurnsForHalf)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, 1);
	teachSpell(attackerSideHero, SpellID(SpellID::FIRE_WALL));
	attackerSideHero->mana = 200;
	const auto burnAt = [this](const BattleHex & hex)
	{
		EXPECT_TRUE(castAsHero(attackerSideHero, SpellID::FIRE_WALL, battle::Target{battle::Destination(hex)}));
		const auto before = enemy->getAvailableHealth();
		EXPECT_TRUE(move(enemy, hex));
		return before - enemy->getAvailableHealth();
	};
	const auto plain = burnAt(BattleHex(11, 5));
	ASSERT_GT(plain, 0);
	endRound();

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, enemy));
	EXPECT_EQ(burnAt(BattleHex(10, 5)), plain / 2);
}

TEST_F(MageSpecializationTest, focusedWallBurnsHarder)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::SPELL_FOCUS_DAMAGE, 50);
	teachSpell(attackerSideHero, SpellID(SpellID::FIRE_WALL));
	attackerSideHero->mana = 200;
	const auto burnAt = [this](const BattleHex & hex)
	{
		EXPECT_TRUE(castAsHero(attackerSideHero, SpellID::FIRE_WALL, battle::Target{battle::Destination(hex)}));
		const auto before = enemy->getAvailableHealth();
		EXPECT_TRUE(move(enemy, hex));
		return before - enemy->getAvailableHealth();
	};
	const auto focused = burnAt(BattleHex(11, 5));
	ASSERT_TRUE(act(BattleAction::makeDefend(ally)));
	endRound();

	// a spell the round before leaves the hero without Focus
	EXPECT_EQ(focused, burnAt(BattleHex(10, 5)) * 3 / 2);
}

TEST_F(MageSpecializationTest, noEchoWithoutASurvivingVictim)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::SPELL_ECHO_CHANCE, 100);
	const CStack * single = addStack(BattleSide::DEFENDER, CreatureID(pikeman), secondEnemyHex, 1);

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, single));

	EXPECT_FALSE(single->alive());
	EXPECT_EQ(server.castsOf(SpellID(SpellID::MAGIC_ARROW)).size(), 1);
}

TEST_F(MageSpecializationTest, noEchoOfASpellThatOnlyPlacesObstacles)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::SPELL_ECHO_CHANCE, 100);
	teachSpell(attackerSideHero, SpellID(SpellID::FIRE_WALL));

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::FIRE_WALL, battle::Target{battle::Destination(BattleHex(8, 5))}));

	EXPECT_EQ(server.castsOf(SpellID(SpellID::FIRE_WALL)).size(), 1);
}

TEST_F(MageSpecializationTest, echoKeepsTheShareOfEveryTargetOfAChain)
{
	startMageBattle();
	teachSpell(attackerSideHero, SpellID(SpellID::CHAIN_LIGHTNING));
	// two casts of a spell of level 4
	attackerSideHero->mana = 100;
	// the chain goes from the single pikeman, who dies of the first hit, on to the large stack
	const CStack * first = addStack(BattleSide::DEFENDER, CreatureID(pikeman), BattleHex(12, 7), 1);
	const auto chainAt = [this](const CStack * target)
	{
		const auto before = enemy->getAvailableHealth();
		EXPECT_TRUE(castAsHero(attackerSideHero, SpellID::CHAIN_LIGHTNING, target));
		EXPECT_FALSE(target->alive());
		return before - enemy->getAvailableHealth();
	};
	const auto plain = chainAt(first);
	ASSERT_GT(plain, 0);
	endRound();

	grant(attackerSideHero, BonusType::SPELL_ECHO_CHANCE, 100);
	// added only now, or the first chain would have reached and killed him
	const CStack * second = addStack(BattleSide::DEFENDER, CreatureID(pikeman), BattleHex(12, 3), 1);

	EXPECT_EQ(chainAt(second), plain + plain / 2);
}

TEST_F(MageSpecializationTest, spellOfAnotherSchoolThanTheLastHitsHarder)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::SPELL_SCHOOL_SWITCH_DAMAGE, 30);
	const auto ice = damageOf(SpellID::ICE_BOLT, enemy);
	endRound();
	EXPECT_EQ(damageOf(SpellID::ICE_BOLT, enemy), ice);
	endRound();
	damageOf(SpellID::LIGHTNING_BOLT, enemy);
	endRound();

	EXPECT_EQ(damageOf(SpellID::ICE_BOLT, enemy), ice * 130 / 100);
}

TEST_F(MageSpecializationTest, roundWithoutASpellStrengthensTheNextOne)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::SPELL_FOCUS_DAMAGE, 30);
	// endRound() needs an active unit, which the fixture has only after an action
	const auto passRound = [this]()
	{
		ASSERT_TRUE(act(BattleAction::makeDefend(ally)));
		endRound();
	};
	// the first spell of the battle has no spell before it
	const auto first = damageOf(SpellID::MAGIC_ARROW, enemy);
	passRound();
	const auto plain = damageOf(SpellID::MAGIC_ARROW, enemy);
	EXPECT_EQ(first, plain * 130 / 100);
	passRound();
	passRound();

	EXPECT_EQ(damageOf(SpellID::MAGIC_ARROW, enemy), first);
}

TEST_F(MageSpecializationTest, counterspellStopsOnlyTheNextEnemySpell)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::COUNTERSPELL, 1);
	ASSERT_TRUE(castAsHero(attackerSideHero, spellByName(counterName), battle::Target(1)));

	const auto healthBefore = ally->getAvailableHealth();
	const auto manaBefore = defenderSideHero->mana;
	ASSERT_TRUE(castAsHero(defenderSideHero, SpellID::MAGIC_ARROW, ally));
	EXPECT_EQ(ally->getAvailableHealth(), healthBefore);
	EXPECT_LT(defenderSideHero->mana, manaBefore);
	endRound();

	ASSERT_TRUE(castAsHero(defenderSideHero, SpellID::MAGIC_ARROW, ally));
	EXPECT_LT(ally->getAvailableHealth(), healthBefore);
	EXPECT_FALSE(castAsHero(attackerSideHero, spellByName(counterName), battle::Target(1)));
}

TEST_F(MageSpecializationTest, counterspellTakesNoCastOfTheRound)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::COUNTERSPELL, 1);
	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, enemy));

	EXPECT_TRUE(castAsHero(attackerSideHero, spellByName(counterName), battle::Target(1)));
	EXPECT_FALSE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, enemy));
}

TEST_F(MageSpecializationTest, counterspellNeedsItsSpecialization)
{
	startMageBattle();

	EXPECT_FALSE(attackerSideHero->canCastThisSpell(spellByName(counterName).toSpell()));
}

TEST_F(MageSpecializationTest, shotsPutTheChosenSpellOnTheTargetOnly)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::IMBUED_ARROWS, 100, BonusSubtypeID(SpellID(SpellID::CURSE)));
	// at expert level an ordinary curse takes the whole army
	attackerSideHero->setSecSkillLevel(SecondarySkill::FIRE_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	const CStack * shooter = addStack(BattleSide::ATTACKER, CreatureID(archer), BattleHex(1, 1), 10);
	const CStack * other = addStack(BattleSide::DEFENDER, CreatureID(pikeman), secondEnemyHex, 1000);
	const auto manaBefore = attackerSideHero->mana;
	const auto cost = battle()->battleGetImbuedSpellCost(SpellID(SpellID::CURSE).toSpell(), attackerSideHero);

	ASSERT_TRUE(loadArrows(SpellID::CURSE));
	EXPECT_EQ(attackerSideHero->mana, manaBefore - cost);
	EXPECT_FALSE(isCursed(enemy));
	// loading the arrows takes the place of the spell of the round
	EXPECT_FALSE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, enemy));

	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, enemy)));

	EXPECT_TRUE(isCursed(enemy));
	EXPECT_FALSE(isCursed(other));
}

TEST_F(MageSpecializationTest, arrowsCostTheManaOfTheLevelTheyCast)
{
	startMageBattle();
	// 5 mana, and 12 at expert level
	const SpellID spell = spellByName("vcmi-test:dearMassSpell");
	ASSERT_NE(spell, SpellID::NONE);
	teachSpell(attackerSideHero, spell);
	grant(attackerSideHero, BonusType::IMBUED_ARROWS, 100, BonusSubtypeID(spell));
	attackerSideHero->setSecSkillLevel(SecondarySkill::EARTH_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	ASSERT_EQ(battle()->battleGetSpellCost(spell.toSpell(), attackerSideHero), 12);
	EXPECT_EQ(battle()->battleGetImbuedSpellCost(spell.toSpell(), attackerSideHero), 5);

	attackerSideHero->mana = 4;
	EXPECT_FALSE(loadArrows(spell));
	attackerSideHero->mana = 7;
	EXPECT_FALSE(castAsHero(attackerSideHero, spell, enemy));
	EXPECT_TRUE(loadArrows(spell));
	EXPECT_EQ(attackerSideHero->mana, 2);
}

TEST_F(MageSpecializationTest, shotsStayOnTheTargetWhereTheFieldRaisesEverySpellToExpert)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::IMBUED_ARROWS, 100, BonusSubtypeID(SpellID(SpellID::CURSE)));
	// what Magic Plains give; the units of the army take it from their hero
	grant(attackerSideHero, BonusType::MAGIC_SCHOOL_SKILL, 3, BonusSubtypeID(SpellSchool::ANY));
	const CStack * shooter = addStack(BattleSide::ATTACKER, CreatureID(archer), BattleHex(1, 1), 10);
	const CStack * other = addStack(BattleSide::DEFENDER, CreatureID(pikeman), secondEnemyHex, 1000);

	ASSERT_TRUE(loadArrows(SpellID::CURSE));
	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, enemy)));

	EXPECT_TRUE(isCursed(enemy));
	EXPECT_FALSE(isCursed(other));
}

TEST_F(MageSpecializationTest, specializationsDoNotRaiseDamageAboveTheCapOfTheTarget)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::SPELL_SCHOOL_SWITCH_DAMAGE, 30);
	// a pikeman has 10 health, so no spell may take more than that
	enemy->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::DAMAGE_RECEIVED_CAP,
		BonusSource::OTHER, 100, BonusSourceID()));
	EXPECT_EQ(damageOf(SpellID::ICE_BOLT, enemy), 10);
	endRound();

	EXPECT_EQ(damageOf(SpellID::LIGHTNING_BOLT, enemy), 10);
}

TEST_F(MageSpecializationTest, aHypnotizedShooterDoesNotUseTheArrowsOfItsOwnSide)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::IMBUED_ARROWS, 100, BonusSubtypeID(SpellID(SpellID::CURSE)));
	CStack * shooter = addStack(BattleSide::ATTACKER, CreatureID(archer), BattleHex(1, 1), 10);
	ASSERT_TRUE(loadArrows(SpellID::CURSE));
	hypnotize(shooter);

	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, ally)));

	EXPECT_FALSE(isCursed(ally));
}

TEST_F(MageSpecializationTest, anOrdinaryCastPutsNothingOnTheArrows)
{
	startMageBattle();
	grant(attackerSideHero, BonusType::IMBUED_ARROWS, 100, BonusSubtypeID(SpellID(SpellID::CURSE)));
	const CStack * shooter = addStack(BattleSide::ATTACKER, CreatureID(archer), BattleHex(1, 1), 10);
	const CStack * other = addStack(BattleSide::DEFENDER, CreatureID(pikeman), secondEnemyHex, 1000);

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::CURSE, other));
	ASSERT_TRUE(act(BattleAction::makeRangedAttack(shooter, enemy)));

	EXPECT_FALSE(isCursed(enemy));
}

TEST_F(MageSpecializationTest, onlyASpellOfTheSpecializationGoesOnTheArrows)
{
	startMageBattle();
	EXPECT_FALSE(attackerSideHero->canCastThisSpell(spellByName(imbueName).toSpell()));
	grant(attackerSideHero, BonusType::IMBUED_ARROWS, 100, BonusSubtypeID(SpellID(SpellID::CURSE)));

	EXPECT_FALSE(loadArrows(SpellID::MAGIC_ARROW));
	attackerSideHero->mana = 0;
	EXPECT_FALSE(loadArrows(SpellID::CURSE));
}

TEST_F(MageSpecializationTest, armageddonDoesNotEcho)
{
	startMageBattle();
	teachSpell(attackerSideHero, SpellID(SpellID::ARMAGEDDON));
	grant(attackerSideHero, BonusType::SPELL_ECHO_CHANCE, 100);

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::ARMAGEDDON, enemy));

	ASSERT_TRUE(enemy->alive());
	EXPECT_EQ(server.castsOf(SpellID(SpellID::ARMAGEDDON)).size(), 1);
}

/// The setting that reduces the damage of hero spells in the first round
class FirstRoundSpellTest : public MageSpecializationTest
{
public:
	static constexpr int percent = 50;

	void startReducedBattle()
	{
		overrideSettingBeforeInit(EGameSettings::COMBAT_HERO_SPELL_FIRST_ROUND_DAMAGE, JsonNode(percent));
		startMageBattle();
	}

	/// The spell is cast by a skill of the hero, the way Electromancy does it
	static void grantOpeningSpell(CGHeroInstance * hero, SpellID spell)
	{
		const auto skill = BonusSourceID(SecondarySkill(SecondarySkill::SORCERY));
		hero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::OPENING_BATTLE_SPELL, BonusSource::SECONDARY_SKILL, 1, skill, BonusSubtypeID(spell)));
	}
};

TEST_F(FirstRoundSpellTest, spellsOfBothHeroesAreReducedOnlyInTheFirstRound)
{
	startReducedBattle();
	beginCombat();
	ASSERT_EQ(battle()->getRound(), 1);
	const auto damageOfDefender = [this]()
	{
		const auto before = ally->getAvailableHealth();
		EXPECT_TRUE(castAsHero(defenderSideHero, SpellID::MAGIC_ARROW, ally));
		return before - ally->getAvailableHealth();
	};

	const auto first = damageOf(SpellID::MAGIC_ARROW, enemy);
	const auto firstOfDefender = damageOfDefender();
	endRound();
	const auto second = damageOf(SpellID::MAGIC_ARROW, enemy);
	const auto secondOfDefender = damageOfDefender();

	ASSERT_GT(second, 0);
	EXPECT_EQ(first, second * percent / 100);
	EXPECT_EQ(firstOfDefender, secondOfDefender * percent / 100);
}

TEST_F(FirstRoundSpellTest, aSpellWhichKillsANumberOfCreaturesKillsFewerInTheFirstRound)
{
	const SpellID destroyer(SpellID::decode("vcmi-test:testHeroDestroyer"));
	startReducedBattle();
	teachSpell(attackerSideHero, destroyer);
	beginCombat();
	const auto killedByCast = [this, destroyer]()
	{
		const auto before = enemy->getCount();
		EXPECT_TRUE(castAsHero(attackerSideHero, destroyer, enemy));
		return before - enemy->getCount();
	};

	const auto first = killedByCast();
	endRound();
	const auto second = killedByCast();

	ASSERT_EQ(second, 10);
	EXPECT_EQ(first, second * percent / 100);
}

TEST_F(FirstRoundSpellTest, secondSpellOfTheFirstRoundIsReducedTwice)
{
	startReducedBattle();
	grant(attackerSideHero, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, 1);
	attackerSideHero->mana = 100;
	beginCombat();

	EXPECT_EQ(battle()->battleGetHeroSpellDamagePercent(BattleSide::ATTACKER), percent);
	damageOf(SpellID::MAGIC_ARROW, enemy);
	const auto second = damageOf(SpellID::MAGIC_ARROW, enemy);
	endRound();

	EXPECT_EQ(battle()->battleGetHeroSpellDamagePercent(BattleSide::ATTACKER), 100);
	EXPECT_EQ(second, damageOf(SpellID::MAGIC_ARROW, enemy) * percent / 100 / 2);
}

TEST_F(FirstRoundSpellTest, openingSpellIsReduced)
{
	startReducedBattle();
	grantOpeningSpell(attackerSideHero, SpellID::LIGHTNING_BOLT);
	const auto before = enemy->getAvailableHealth();
	beginCombat();
	const auto opening = before - enemy->getAvailableHealth();
	ASSERT_EQ(server.castsOf(SpellID(SpellID::LIGHTNING_BOLT)).size(), 1);
	endRound();
	// the bonus casts at expert level
	setMagicMastery(attackerSideHero, MasteryLevel::EXPERT);

	EXPECT_EQ(opening, damageOf(SpellID::LIGHTNING_BOLT, enemy) * percent / 100);
}

TEST_F(FirstRoundSpellTest, spellsOfCreaturesAndTheHeroStrikeAreNotReduced)
{
	startReducedBattle();
	const SpellID strike = spellByName("core:heroStrike");
	const auto addCaster = [](CStack * unit)
	{
		grantSpell(unit, BonusType::SPELLCASTER, SpellID::MAGIC_ARROW, 1);
		return unit;
	};
	const CStack * firstCaster = addCaster(addStack(BattleSide::ATTACKER, CreatureID(pikeman), BattleHex(1, 1), 10));
	const CStack * secondCaster = addCaster(addStack(BattleSide::ATTACKER, CreatureID(pikeman), BattleHex(1, 9), 10));
	const auto roundDamage = [&](const CStack * caster)
	{
		const auto start = enemy->getAvailableHealth();
		EXPECT_TRUE(castAsUnit(caster, SpellID::MAGIC_ARROW, enemyHex));
		const auto afterUnit = enemy->getAvailableHealth();
		EXPECT_TRUE(castAsHero(attackerSideHero, strike, enemy));
		return std::pair(start - afterUnit, afterUnit - enemy->getAvailableHealth());
	};
	beginCombat();
	const auto first = roundDamage(firstCaster);
	endRound();

	EXPECT_GT(first.first, 0);
	EXPECT_GT(first.second, 0);
	EXPECT_EQ(first, roundDamage(secondCaster));
}
