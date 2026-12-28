/*
 * NoTargetActionTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "BattleTestFixture.h"

#include "../../../lib/bonuses/Limiters.h"

#include "../../../lib/CPlayerState.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/GameSettings.h"
#include "../../../lib/battle/BattleAction.h"
#include "../../../lib/battle/CPlayerBattleCallback.h"
#include "../../../lib/battle/actions/BattleActionType.h"
#include "../../../lib/bonuses/Bonus.h"
#include "../../../lib/gameState/CGameState.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapping/CMap.h"
#include "../../../lib/spells/CSpell.h"
#include "../../../server/CGameHandler.h"
#include "../../../server/activities/ActivityProcessor.h"
#include "../../../server/activities/BattleActivities.h"

namespace
{

constexpr int pikeman = 0;

using S = battle::UnitTurnStatus;

/// How the start of one action changes the turn state of the unit making it.
struct StartStateCase
{
	const char * name;
	BattleActionID action;
	const char * spell; ///< full identifier, or nullptr for an action without one
	battle::UnitTurnStatus status;
	bool castSpellThisTurn;
};

}

/// StartAction is applied before every action runs, and sets the turn status of the acting unit.
class ActionStartStateTest : public BattleTestFixture, public ::testing::WithParamInterface<StartStateCase>
{
};

TEST_P(ActionStartStateTest, setsTurnStateOfActingUnit)
{
	const auto & scenario = GetParam();

	startGame();
	startBattle();

	CStack * unit = addStack(BattleSide::ATTACKER, CreatureID(pikeman), BattleHex(leftHex), 10);
	ASSERT_NE(unit, nullptr);

	// tells an action that ends waiting apart from one that leaves it alone
	unit->setTurnStatus(battle::UnitTurnStatus::WAITING);

	BattleAction action;
	action.side = BattleSide::ATTACKER;
	action.stackNumber = unit->unitId();
	action.actionType = scenario.action;
	action.spell = scenario.spell ? spellByName(scenario.spell) : SpellID::NONE;

	StartAction pack = BattleActionType::makeStartAction(*battle(), action);
	gameHandler->sendAndApply(pack);

	EXPECT_EQ(unit->getTurnStatus(), scenario.status) << scenario.name;
	EXPECT_EQ(unit->castSpellThisTurn(), scenario.castSpellThisTurn) << scenario.name;
}

INSTANTIATE_TEST_SUITE_P(Actions, ActionStartStateTest, ::testing::Values(
	StartStateCase{"wait",            BattleActionID::WAIT,            nullptr,                         S::WAITING, false},
	StartStateCase{"defend",          BattleActionID::DEFEND,          nullptr,                         S::DEFENDED, false},
	StartStateCase{"creatureSpell",   BattleActionID::UNIT_SPELL,   "core:bless",                    S::ACTED, true},
	// a genie action carries no spell, the server rolls it while applying the action
	StartStateCase{"randomSpell",     BattleActionID::RANDOM_SPELL,    nullptr,                         S::ACTED, true},
	StartStateCase{"castWithoutSkip", BattleActionID::UNIT_SPELL,   "vcmi-test:testCastWithoutSkip", S::WAITING, true},
	StartStateCase{"walk",            BattleActionID::MOVE,            nullptr,                         S::ACTED, false},
	StartStateCase{"attack",          BattleActionID::MELEE_ATTACK, nullptr,                         S::ACTED, false},
	StartStateCase{"shoot",           BattleActionID::RANGED_ATTACK,           nullptr,                         S::ACTED, false},
	StartStateCase{"catapult",        BattleActionID::CATAPULT,        nullptr,                         S::ACTED, false},
	StartStateCase{"heal",            BattleActionID::HEAL,      nullptr,                         S::ACTED, false},
	// the walk ends the turn, so the flag that refuses a second cast in the same turn is not needed
	StartStateCase{"walkAndCast",     BattleActionID::ADJACENT_SPELL,   "core:bless",                    S::ACTED, false},
	StartStateCase{"badMorale",       BattleActionID::BAD_MORALE,      nullptr,                         S::ACTED, false},
	StartStateCase{"noAction",        BattleActionID::SKIP_TURN,       nullptr,                         S::ACTED, false}
),
	[](const ::testing::TestParamInfo<StartStateCase> & info) { return info.param.name; });

/// Actions that name no target: the stances a unit can take instead of acting, and the ways to
/// leave the battle. The end of the tactics phase is covered by every test that calls beginCombat.
class NoTargetActionTest : public BattleTestFixture
{
public:
	/// A retreat or surrender is only accepted while a unit of the player is the active one.
	CStack * activateUnitOfAttacker()
	{
		CStack * unit = addStack(BattleSide::ATTACKER, CreatureID(pikeman), BattleHex(leftHex), 10);
		battle()->activeStack = unit->unitId();
		return unit;
	}

	/// The server ends a battle through the battle activity of its players, which a battle started
	/// from a BattleStart pack does not have.
	void addBattleActivity()
	{
		gameHandler->activities->addActivity(std::make_shared<BattleActivity>(gameHandler.get(), battle()));
	}
};

namespace
{

/// Defence a unit gains by defending: a fifth of its own rounded down, and at least one point,
/// plus its DEFENSIVE_STANCE.
struct DefendCase
{
	const char * name;
	const char * creature;
	int stance;
	int defenceGained;
};

}

class DefendActionTest : public BattleTestFixture, public ::testing::WithParamInterface<DefendCase>
{
};

TEST_P(DefendActionTest, raisesDefenceForTheTurn)
{
	const auto & scenario = GetParam();

	startGame();
	startBattle();

	CStack * unit = addStack(BattleSide::ATTACKER, creatureByName(scenario.creature), BattleHex(leftHex), 10);
	ASSERT_NE(unit, nullptr);

	if(scenario.stance != 0)
		unit->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::DEFENSIVE_STANCE, BonusSource::OTHER, scenario.stance, BonusSourceID()));

	const int defenceBefore = unit->getDefense(false);

	ASSERT_TRUE(act(BattleAction::makeDefend(unit)));

	EXPECT_EQ(unit->getDefense(false), defenceBefore + scenario.defenceGained) << scenario.name;
	EXPECT_TRUE(unit->defended()) << scenario.name;
	EXPECT_TRUE(unit->hasBonusOfType(BonusType::UNIT_DEFENDING)) << scenario.name;
}

INSTANTIATE_TEST_SUITE_P(Creatures, DefendActionTest, ::testing::Values(
	DefendCase{"angel",           "core:angel",   0, 4},
	// a fifth of 8 is 1.6
	DefendCase{"griffin",         "core:griffin", 0, 1},
	// a fifth of 1 rounds to nothing, so the weakest units get a flat point instead
	DefendCase{"peasant",         "core:peasant", 0, 1},
	DefendCase{"angelWithStance", "core:angel",   3, 7}
),
	[](const ::testing::TestParamInfo<DefendCase> & info) { return info.param.name; });

TEST_F(NoTargetActionTest, defendMessageCountsBonusesThatOnlyWorkWhileDefending)
{
	startGame();
	startBattle();
	CStack * unit = addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(leftHex), 10);
	auto armored = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::PRIMARY_SKILL, BonusSource::OTHER, 50,
		BonusSourceID(), BonusSubtypeID(PrimarySkill::DEFENSE), BonusValueType::PERCENT_TO_ALL);
	armored->limiter = std::make_shared<HasAnotherBonusLimiter>(BonusType::UNIT_DEFENDING);
	unit->addNewBonus(armored);
	const int defenceBefore = unit->getDefense(false);

	ASSERT_TRUE(act(BattleAction::makeDefend(unit)));

	const auto line = std::ranges::find_if(server.battleLog, [](const MetaString & text)
	{
		return vstd::contains(textIDsOf(text), "core.genrltxt.121");
	});
	ASSERT_NE(line, server.battleLog.end());
	EXPECT_EQ(numbersOf(*line), std::vector<int64_t>{unit->getDefense(false) - defenceBefore});
}

TEST_F(NoTargetActionTest, playerCanNotMakeActionsThatOnlyServerMakes)
{
	startGame();
	startBattle();
	const CStack * unit = activateUnitOfAttacker();

	EXPECT_FALSE(act(BattleAction::makeBadMorale(unit)));
	EXPECT_FALSE(act(BattleAction::makeSkipTurn(unit)));
	EXPECT_EQ(unit->getTurnStatus(), battle::UnitTurnStatus::READY);
}

TEST_F(NoTargetActionTest, sideWithoutTacticsCanNotEndTacticsPhaseOfEnemy)
{
	startGame();
	startBattle();
	battle()->tacticDistance = 2;
	battle()->tacticsSide = BattleSide::ATTACKER;

	EXPECT_FALSE(act(BattleAction::makeEndTacticsPhase(BattleSide::DEFENDER)));
	EXPECT_EQ(battle()->tacticDistance, 2);
}

TEST_F(NoTargetActionTest, tacticsPhaseCanNotBeEndedAfterItIsOver)
{
	startGame();
	startBattle();
	beginCombat();
	activateUnitOfAttacker();

	EXPECT_FALSE(act(BattleAction::makeEndTacticsPhase(BattleSide::ATTACKER)));
}

TEST_F(NoTargetActionTest, retreatEndsBattleWithEnemyAsWinner)
{
	startGame();
	startBattle();
	activateUnitOfAttacker();
	addBattleActivity();

	ASSERT_TRUE(act(BattleAction::makeRetreat(BattleSide::ATTACKER)));

	ASSERT_EQ(server.battleResults.size(), 1u);
	EXPECT_EQ(server.battleResults.front().result, EBattleResult::ESCAPE);
	EXPECT_EQ(server.battleResults.front().winner, BattleSide::DEFENDER);
}

TEST_F(NoTargetActionTest, retreatIsRefusedWhenFleeingIsForbidden)
{
	startGame();
	startBattle();
	activateUnitOfAttacker();

	ASSERT_TRUE(battle()->battleCanFlee(PlayerColor(0)));

	// the penalty Shackles of War put on the opposing hero
	attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BATTLE_CAN_FLEE, BonusSource::OTHER, -1, BonusSourceID()));
	ASSERT_FALSE(battle()->battleCanFlee(PlayerColor(0)));

	EXPECT_FALSE(act(BattleAction::makeRetreat(BattleSide::ATTACKER)));
	EXPECT_EQ(gameState()->currentBattles.size(), 1u);
}

/// The attacker can not leave in the first round after its hero cast a spell, or after a skill of
/// the hero dealt damage at the start of battle.
class HitAndRunTest : public NoTargetActionTest
{
public:
	static void forbidHitAndRunFor(int rounds)
	{
		// the rule reads the settings of the library, which a map can not override
		auto & settings = const_cast<GameSettings &>(*LIBRARY->settingsHandler);
		settings.addOverride(EGameSettings::COMBAT_NO_SPELL_HIT_AND_RUN_ROUNDS, JsonNode(rounds));
	}

	void SetUp() override
	{
		NoTargetActionTest::SetUp();
		roundsBefore = LIBRARY->engineSettings()->getInteger(EGameSettings::COMBAT_NO_SPELL_HIT_AND_RUN_ROUNDS);
		forbidHitAndRunFor(1);
	}

	void TearDown() override
	{
		forbidHitAndRunFor(roundsBefore);
		NoTargetActionTest::TearDown();
	}

	/// The spell is cast by a skill of the hero, the way Electromancy does it
	void startWithOpeningSpell(CGHeroInstance * hero, SpellID spell)
	{
		startBattle();
		unit = addStack(BattleSide::ATTACKER, CreatureID(pikeman), BattleHex(leftHex), 100);
		enemy = addStack(BattleSide::DEFENDER, CreatureID(pikeman), BattleHex(rightHex + 3), 100);
		const auto skill = BonusSourceID(SecondarySkill(SecondarySkill::SORCERY));
		hero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::OPENING_BATTLE_SPELL, BonusSource::SECONDARY_SKILL, 1, skill, BonusSubtypeID(spell)));
	}

	bool botCanFlee(PlayerColor player) const
	{
		return CPlayerBattleCallback(battle(), player).battleCanFlee();
	}

	bool canSurrender(PlayerColor player) const
	{
		return battle()->battleGetSurrenderCost(player) >= 0;
	}

	CStack * unit = nullptr;
	CStack * enemy = nullptr;

private:
	int roundsBefore = 0;
};

TEST_F(HitAndRunTest, openingDamageOfSkillForbidsLeavingInFirstRound)
{
	startGame();
	startWithOpeningSpell(attackerSideHero, SpellID::LIGHTNING_BOLT);
	EXPECT_TRUE(battle()->battleCanFlee(PlayerColor(0))) << "nothing was hit before the battle began";

	beginCombat();
	ASSERT_EQ(battle()->getRound(), 1);
	ASSERT_EQ(server.castsOf(SpellID::LIGHTNING_BOLT).size(), 1u);
	ASSERT_LT(enemy->getAvailableHealth(), enemy->getTotalHealth());

	EXPECT_FALSE(botCanFlee(PlayerColor(0)));
	EXPECT_FALSE(canSurrender(PlayerColor(0)));
	battle()->activeStack = unit->unitId();
	EXPECT_FALSE(act(BattleAction::makeRetreat(BattleSide::ATTACKER)));
	EXPECT_FALSE(act(BattleAction::makeSurrender(BattleSide::ATTACKER)));
	EXPECT_TRUE(server.battleResults.empty());

	endRound();
	ASSERT_EQ(battle()->getRound(), 2);
	EXPECT_TRUE(botCanFlee(PlayerColor(0)));
	EXPECT_TRUE(canSurrender(PlayerColor(0)));
}

TEST_F(HitAndRunTest, heroSpellForbidsLeavingInFirstRound)
{
	startGame();
	startBattle();
	enemy = addStack(BattleSide::DEFENDER, CreatureID(pikeman), BattleHex(rightHex + 3), 100);
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	beginCombat();
	ASSERT_TRUE(battle()->battleCanFlee(PlayerColor(0)));

	ASSERT_TRUE(castAsHero(attackerSideHero, SpellID::MAGIC_ARROW, enemy));
	EXPECT_FALSE(battle()->battleCanFlee(PlayerColor(0)));
	EXPECT_FALSE(canSurrender(PlayerColor(0)));

	endRound();
	EXPECT_TRUE(battle()->battleCanFlee(PlayerColor(0)));
}

TEST_F(HitAndRunTest, openingSpellWithoutDamageLetsAttackerLeave)
{
	startGame();
	startWithOpeningSpell(attackerSideHero, SpellID::SLOW);
	beginCombat();

	ASSERT_EQ(server.castsOf(SpellID::SLOW).size(), 1u);
	EXPECT_TRUE(battle()->battleCanFlee(PlayerColor(0)));
}

TEST_F(HitAndRunTest, openingDamageLetsDefenderLeave)
{
	startGame();
	startWithOpeningSpell(defenderSideHero, SpellID::LIGHTNING_BOLT);
	beginCombat();

	ASSERT_EQ(server.castsOf(SpellID::LIGHTNING_BOLT).size(), 1u);
	EXPECT_TRUE(battle()->battleCanFlee(PlayerColor(0)));
	EXPECT_TRUE(battle()->battleCanFlee(PlayerColor(1)));
}

TEST_F(HitAndRunTest, openingDamageLetsAttackerLeaveWhenSettingIsOff)
{
	forbidHitAndRunFor(0);
	startGame();
	startWithOpeningSpell(attackerSideHero, SpellID::LIGHTNING_BOLT);
	beginCombat();

	ASSERT_EQ(server.castsOf(SpellID::LIGHTNING_BOLT).size(), 1u);
	EXPECT_TRUE(battle()->battleCanFlee(PlayerColor(0)));
}

class BattleRoundLimitTest : public NoTargetActionTest, public ::testing::WithParamInterface<bool>
{
};

TEST_P(BattleRoundLimitTest, endsAfterTheLastAllowedRound)
{
	const bool canRetreat = GetParam();
	const int roundLimit = 2;
	startGame();
	gameState()->getMap().overrideGameSetting(EGameSettings::COMBAT_MAX_ROUNDS, JsonNode(roundLimit));
	startBattle();
	addBattleActivity();
	if(!canRetreat)
		attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BATTLE_CAN_FLEE, BonusSource::OTHER, -1, BonusSourceID()));

	beginCombat();
	ASSERT_EQ(battle()->getRound(), 1);

	int lastPlayedRound = 0;
	while(server.battleResults.empty() && battle()->getRound() <= roundLimit)
	{
		lastPlayedRound = battle()->getRound();
		const auto * active = battle()->battleActiveUnit();
		ASSERT_NE(active, nullptr);
		ASSERT_TRUE(act(BattleAction::makeDefend(active)));
	}
	EXPECT_EQ(lastPlayedRound, roundLimit);
	ASSERT_EQ(server.battleResults.size(), 1u);
	EXPECT_EQ(server.battleResults.front().winner, BattleSide::DEFENDER);
	EXPECT_EQ(server.battleResults.front().result, canRetreat ? EBattleResult::ESCAPE : EBattleResult::NORMAL);
}

INSTANTIATE_TEST_SUITE_P(RetreatPermission, BattleRoundLimitTest, ::testing::Bool());

TEST_F(NoTargetActionTest, surrenderPaysGoldAndEndsBattleWithEnemyAsWinner)
{
	startGame();
	startBattle();
	activateUnitOfAttacker();
	addBattleActivity();

	const auto cost = battle()->battleGetSurrenderCost(PlayerColor(0));
	ASSERT_GT(cost, 0);
	const auto goldBefore = gameState()->getPlayerState(PlayerColor(0))->resources[EGameResID::GOLD];

	ASSERT_TRUE(act(BattleAction::makeSurrender(BattleSide::ATTACKER)));

	EXPECT_EQ(gameState()->getPlayerState(PlayerColor(0))->resources[EGameResID::GOLD], goldBefore - cost);
	ASSERT_EQ(server.battleResults.size(), 1u);
	EXPECT_EQ(server.battleResults.front().result, EBattleResult::SURRENDER);
	EXPECT_EQ(server.battleResults.front().winner, BattleSide::DEFENDER);
}

TEST_F(NoTargetActionTest, surrenderIsRefusedWhenForbidden)
{
	startGame();
	startBattle();
	activateUnitOfAttacker();

	ASSERT_GT(battle()->battleGetSurrenderCost(PlayerColor(0)), 0);

	attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BATTLE_CAN_SURRENDER, BonusSource::OTHER, -1, BonusSourceID()));
	ASSERT_LT(battle()->battleGetSurrenderCost(PlayerColor(0)), 0);

	const auto goldBefore = gameState()->getPlayerState(PlayerColor(0))->resources[EGameResID::GOLD];

	EXPECT_FALSE(act(BattleAction::makeSurrender(BattleSide::ATTACKER)));
	EXPECT_EQ(gameState()->getPlayerState(PlayerColor(0))->resources[EGameResID::GOLD], goldBefore);
	EXPECT_EQ(gameState()->currentBattles.size(), 1u);
}

TEST_F(NoTargetActionTest, surrenderIsRefusedWithoutEnoughGold)
{
	startGame();
	startBattle();
	activateUnitOfAttacker();

	const auto cost = battle()->battleGetSurrenderCost(PlayerColor(0));
	ASSERT_GT(cost, 0);

	const auto gold = gameState()->getPlayerState(PlayerColor(0))->resources[EGameResID::GOLD];
	gameHandler->giveResource(PlayerColor(0), EGameResID::GOLD, cost - 1 - gold);
	ASSERT_EQ(gameState()->getPlayerState(PlayerColor(0))->resources[EGameResID::GOLD], cost - 1);

	EXPECT_FALSE(act(BattleAction::makeSurrender(BattleSide::ATTACKER)));
	EXPECT_EQ(gameState()->getPlayerState(PlayerColor(0))->resources[EGameResID::GOLD], cost - 1);
	EXPECT_EQ(gameState()->currentBattles.size(), 1u);
}

TEST_F(NoTargetActionTest, firstAidSkillSetsTheSpellLevelOfTheTentAndGivesNoOtherUnitTheHeal)
{
	startGame();
	giveArtifact(attackerSideHero, ArtifactID(ArtifactID::FIRST_AID_TENT), ArtifactPosition::MACH3);
	attackerSideHero->setSecSkillLevel(SecondarySkill::FIRST_AID, 3, ChangeValueMode::ABSOLUTE);
	startBattle();

	const auto tent = std::ranges::find_if(battle()->stacks, [](const auto & unit)
	{
		return unit->creatureId() == CreatureID::FIRST_AID_TENT;
	});
	ASSERT_NE(tent, battle()->stacks.end());
	const CStack * other = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(leftHex), 10);
	const CSpell * firstAid = spellByName("core:firstAid").toSpell();

	EXPECT_EQ((*tent)->getSpellSchoolLevel(firstAid), 3);
	EXPECT_FALSE(other->hasBonusOfType(BonusType::HEALER));

	attackerSideHero->setSecSkillLevel(SecondarySkill::FIRST_AID, 1, ChangeValueMode::ABSOLUTE);
	EXPECT_EQ((*tent)->getSpellSchoolLevel(firstAid), 1);
}

/// A healing unit, a stack whose top creature has 1 health left and a stack that lost 5 of its 10 creatures
class HealLevelActionTest : public BattleTestFixture
{
public:
	CStack * healer = nullptr;
	CStack * hurt = nullptr;
	CStack * fallen = nullptr;

	void startHealing(int level)
	{
		startGame();
		startBattle();
		healer = addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(2, 2), 1);
		healer->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HEALER, BonusSource::OTHER,
			level, BonusSourceID(), BonusSubtypeID(spellByName("vcmi-test:testResurrectingAid"))));
		hurt = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(2, 5), 10);
		fallen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(2, 8), 10);
		injure(hurt, 9);
		injure(fallen, 50);
	}
};

TEST_F(HealLevelActionTest, healOfAdvancedLevelGoesToTheStackWithFallenCreaturesAndBringsThemBack)
{
	startHealing(2);
	EXPECT_EQ(battle()->getFirstAidHealValue(healer, fallen), 50);

	ASSERT_TRUE(act(BattleAction::makeHeal(healer)));

	EXPECT_EQ(fallen->getCount(), 10);
	EXPECT_EQ(hurt->getAvailableHealth(), 91);
}

TEST_F(HealLevelActionTest, healOfBasicLevelRestoresOnlyTheTopCreature)
{
	startHealing(1);
	EXPECT_EQ(battle()->getFirstAidHealValue(healer, fallen), 0);

	ASSERT_TRUE(act(BattleAction::makeHeal(healer)));

	EXPECT_EQ(fallen->getCount(), 5);
	EXPECT_EQ(hurt->getAvailableHealth(), 100);
}
