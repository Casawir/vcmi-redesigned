/*
 * BattleEvaluatorTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../server/battles/BattleTestFixture.h"

#include "AI/BattleAI/BattleAI.h"
#include "AI/BattleAI/BattleEvaluator.h"
#include "AI/BattleAI/BattleExchangeVariant.h"
#include "lib/GameLibrary.h"
#include "lib/GameSettings.h"
#include "lib/bonuses/BonusParameters.h"
#include "lib/bonuses/Limiters.h"
#include "lib/modding/IdentifierStorage.h"
#include "lib/modding/ModScope.h"
#include "lib/CPlayerState.h"
#include "lib/ObstacleHandler.h"
#include "lib/StartInfo.h"
#include "lib/gameState/CGameState.h"
#include "lib/battle/BattleAction.h"
#include "lib/battle/BattleStateInfoForRetreat.h"
#include "lib/battle/CObstacleInstance.h"
#include "lib/battle/CombatValue.h"
#include "lib/battle/CPlayerBattleCallback.h"
#include "lib/battle/UnitTurnStatus.h"
#include "lib/callback/CBattleCallback.h"
#include "lib/callback/IClient.h"
#include "lib/entities/building/TownFortifications.h"
#include "lib/mapObjects/CGHeroInstance.h"
#include "lib/mapObjects/CGTownInstance.h"
#include "lib/spells/CSpellHandler.h"
#include "lib/networkPacks/PacksForServer.h"
#include "server/CGameHandler.h"

namespace test
{
/// Records the actions BattleAI sends to the server
class ActionRecordingClient : public IClient
{
public:
	std::vector<BattleAction> actions;

	std::optional<BattleAction> makeSurrenderRetreatDecision(PlayerColor, const BattleID &, const BattleStateInfoForRetreat &) override
	{
		return std::nullopt;
	}

	int sendRequest(const CPackForServer & request, PlayerColor, bool) override
	{
		if(const auto * action = dynamic_cast<const MakeAction *>(&request))
			actions.push_back(action->ba);
		return static_cast<int>(actions.size());
	}
};

class BattleEvaluatorTest : public BattleTestFixture
{
public:
	void SetUp() override
	{
		BattleTestFixture::SetUp();
		startGame();
		startBattle();
		battle()->stacks.clear();
		useComputerPlayers();
	}

	/// The fixture starts with human players, these tests cover the tactics of computer players
	void useComputerPlayers()
	{
		for(auto & [color, settings] : gameState()->getStartInfo()->playerInfos)
			settings.connectedPlayerIDs.clear();
	}

	/// Makes the owner of the hero a human player, for whom BattleAI fights in quick combat and auto-fight
	void playedByHuman(const CGHeroInstance * hero)
	{
		gameState()->getStartInfo()->playerInfos[hero->getOwner()].connectedPlayerIDs.insert(PlayerConnectionID(1));
	}

	/// Snapshots the battle as BattleAI of the defending player sees it
	void evaluateAsDefender()
	{
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
		damageCache.buildDamageCache(hypotheticalBattle, BattleSide::DEFENDER);
	}

	BattleAction moveTowards(
		const CStack * stack,
		const BattleHexArray & movementTargets,
		const BattleHexArray & finalDestinationHexes)
	{
		evaluateAsDefender();
		PotentialTargets targets(stack, damageCache, hypotheticalBattle);
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, stack,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

		return evaluator.goTowardsNearest(stack, movementTargets, targets, finalDestinationHexes);
	}

	BattleAction moveTowards(const CStack * stack, const CStack * target)
	{
		auto primaryTargetHexes = target->getAttackableHexes(stack);
		return moveTowards(stack, primaryTargetHexes, primaryTargetHexes);
	}

	AttackPossibility evaluateMelee(const CStack * attacker, const CStack * defender, BattleHex from)
	{
		evaluateAsDefender();
		return AttackPossibility::evaluate(BattleAttackInfo(attacker, defender, 0, false), from, damageCache, hypotheticalBattle);
	}

	void addObstacle()
	{
		const auto * obstacleInfo = LIBRARY->obstacles()->getByName("core:12");
		ASSERT_NE(obstacleInfo, nullptr);

		auto obstacle = std::make_shared<CObstacleInstance>();
		obstacle->ID = obstacleInfo->obstacle.getNum(); // ObDtS03: dead tree and rocks
		obstacle->pos = BattleHex(9, 6);
		battle()->obstacles.push_back(obstacle);
	}

	std::shared_ptr<CBattleCallback> callback;
	std::shared_ptr<HypotheticBattle> hypotheticalBattle;
	DamageCache damageCache;
};

TEST_F(BattleEvaluatorTest, ASweptNeighbourIsDamagedByItsOwnDefence)
{
	const auto * hydras = addStack(BattleSide::DEFENDER, creatureByName("core:hydra"), BattleHex(8, 5), 20);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 500);
	const auto * golems = addStack(BattleSide::ATTACKER, creatureByName("core:diamondGolem"), BattleHex(10, 5), 200);

	const auto attack = evaluateMelee(hydras, pikemen, hydras->getPosition());

	const auto expected = hypotheticalBattle->battleEstimateDamage(BattleAttackInfo(hydras, golems, 0, false)).damage;
	const auto swept = std::ranges::find_if(attack.affectedUnits, [golems](const auto & unit) { return unit->unitId() == golems->unitId(); });
	ASSERT_NE(swept, attack.affectedUnits.end());
	EXPECT_EQ(golems->getAvailableHealth() - (*swept)->getAvailableHealth(), (expected.min + expected.max) / 2);
}

TEST_F(BattleEvaluatorTest, ASpellCastBeforeTheStrikeCountsForEveryUnitItHurts)
{
	// Death Ripple passes over the skeletons and hurts the living of both sides
	auto * skeletons = addStack(BattleSide::DEFENDER, creatureByName("core:skeleton"), BattleHex(8, 5), 50);
	const auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 9), 20);
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 100);
	const auto * farAway = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 1), 100);

	const auto plain = evaluateMelee(skeletons, target, skeletons->getPosition());

	skeletons->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_BEFORE_ATTACK,
		BonusSource::CREATURE_ABILITY, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::DEATH_RIPPLE))));
	skeletons->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CREATURE_SPELL_POWER,
		BonusSource::CREATURE_ABILITY, 100, BonusSourceID()));
	const auto attack = evaluateMelee(skeletons, target, skeletons->getPosition());

	const auto healthAfter = [&](const CStack * stack) -> int64_t
	{
		const auto found = std::ranges::find_if(attack.affectedUnits, [stack](const auto & unit) { return unit->unitId() == stack->unitId(); });
		return found == attack.affectedUnits.end() ? stack->getAvailableHealth() : (*found)->getAvailableHealth();
	};

	EXPECT_LT(healthAfter(farAway), farAway->getAvailableHealth());
	EXPECT_LT(healthAfter(elves), elves->getAvailableHealth());
	EXPECT_GT(attack.defenderDamageReduce, plain.defenderDamageReduce);
	EXPECT_GT(attack.collateralDamageReduce, plain.collateralDamageReduce);
	// fewer pikemen are left to retaliate
	EXPECT_LT(attack.attackerDamageReduce, plain.attackerDamageReduce);
}

TEST_F(BattleEvaluatorTest, ASpellCastBeforeTheStrikeIsCountedOnlyForAComputerPlayer)
{
	// Lightning Bolt cannot hit the warded pikemen, the armoured ones take less damage from the strike itself
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);
	auto * warded = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 200);
	auto * armoured = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(9, 5), 200);
	warded->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_SCHOOL_IMMUNITY,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID(), BonusSubtypeID(SpellSchool::AIR)));
	armoured->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::PRIMARY_SKILL,
		BonusSource::CREATURE_ABILITY, 10, BonusSourceID(), BonusSubtypeID(PrimarySkill::DEFENSE)));
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_BEFORE_ATTACK,
		BonusSource::CREATURE_ABILITY, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::LIGHTNING_BOLT))));
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CREATURE_SPELL_POWER,
		BonusSource::CREATURE_ABILITY, 100, BonusSourceID()));
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BLOCKS_RETALIATION,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));
	battle()->activeStack = ours->unitId();

	const auto attackedHex = [&]() -> BattleHex
	{
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, ours, defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

		const auto action = evaluator.selectStackAction(ours);

		EXPECT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
		return action.target.at(1).hexValue;
	};

	EXPECT_EQ(attackedHex(), armoured->getPosition());

	gameState()->getStartInfo()->playerInfos[defenderSideHero->getOwner()].connectedPlayerIDs.insert(PlayerConnectionID(1));
	EXPECT_EQ(attackedHex(), warded->getPosition());
}

class BattleEvaluatorSpellBeforeStrikeTest : public BattleEvaluatorTest
{
public:
	static void castsBeforeStrike(CStack * stack, BonusSubtypeID spell)
	{
		stack->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_BEFORE_ATTACK,
			BonusSource::CREATURE_ABILITY, 100, BonusSourceID(), spell));
		stack->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CREATURE_SPELL_POWER,
			BonusSource::CREATURE_ABILITY, 100, BonusSourceID()));
	}
};

TEST_F(BattleEvaluatorSpellBeforeStrikeTest, ABonusWithoutASpellIsSkipped)
{
	auto * skeletons = addStack(BattleSide::DEFENDER, creatureByName("core:skeleton"), BattleHex(8, 5), 50);
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 100);
	castsBeforeStrike(skeletons, BonusSubtypeID());

	EXPECT_NO_THROW(evaluateMelee(skeletons, target, skeletons->getPosition()));
}

TEST_F(BattleEvaluatorSpellBeforeStrikeTest, AnAllyTheSpellKillsIsNotLostAgainToTheRetaliation)
{
	// the breath of the dragons also reaches the pikemen behind the skeletons
	auto * skeletons = addStack(BattleSide::DEFENDER, creatureByName("core:skeleton"), BattleHex(8, 5), 50);
	const auto * pikemen = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(9, 5), 10);
	const auto * dragons = addStack(BattleSide::ATTACKER, creatureByName("core:greenDragon"), BattleHex(7, 5), 20);
	castsBeforeStrike(skeletons, BonusSubtypeID(SpellID(SpellID::DEATH_RIPPLE)));

	const auto attack = evaluateMelee(skeletons, dragons, skeletons->getPosition());

	EXPECT_LE(attack.collateralDamageReduce, AttackPossibility::calculateDamageReduce(pikemen, pikemen->getAvailableHealth(), damageCache) * 1.001f);
}

TEST_F(BattleEvaluatorSpellBeforeStrikeTest, OnlyTheCreaturesTheOwnSpellLeavesStrike)
{
	auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);
	const auto * skeletons = addStack(BattleSide::ATTACKER, creatureByName("core:skeleton"), BattleHex(7, 5), 500);
	swordsmen->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BLOCKS_RETALIATION,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));
	castsBeforeStrike(swordsmen, BonusSubtypeID(SpellID(SpellID::DEATH_RIPPLE)));

	const auto attack = evaluateMelee(swordsmen, skeletons, swordsmen->getPosition());

	ASSERT_LT(attack.attackerState->getCount(), swordsmen->getCount());
	const auto ofTheLeft = hypotheticalBattle->battleEstimateDamage(BattleAttackInfo(attack.attackerState.get(), skeletons, 0, false)).damage;
	EXPECT_EQ(skeletons->getAvailableHealth() - attack.affectedUnits.at(0)->getAvailableHealth(), (ofTheLeft.min + ofTheLeft.max) / 2);
}

TEST_F(BattleEvaluatorSpellBeforeStrikeTest, AnEnemyWhichCastsBeforeItsStrikeIsEvaluated)
{
	// in the callback of the defending player battleCanCastSpell throws for a unit of the attacker
	auto * skeletons = addStack(BattleSide::ATTACKER, creatureByName("core:skeleton"), BattleHex(8, 5), 50);
	const auto * pikemen = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(7, 5), 100);
	castsBeforeStrike(skeletons, BonusSubtypeID(SpellID(SpellID::DEATH_RIPPLE)));

	AttackPossibility attack(BattleHex(), BattleHex(), BattleAttackInfo(skeletons, pikemen, 0, false));
	ASSERT_NO_THROW(attack = evaluateMelee(skeletons, pikemen, skeletons->getPosition()));

	const auto found = std::ranges::find_if(attack.affectedUnits, [pikemen](const auto & unit) { return unit->unitId() == pikemen->unitId(); });
	ASSERT_NE(found, attack.affectedUnits.end());
	const auto strike = hypotheticalBattle->battleEstimateDamage(BattleAttackInfo(skeletons, pikemen, 0, false)).damage;
	// the spell takes its share besides the strike
	EXPECT_GT(pikemen->getAvailableHealth() - (*found)->getAvailableHealth(), (strike.min + strike.max) / 2);

	// as on Cursed Ground
	skeletons->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BLOCK_CREATURE_MAGIC,
		BonusSource::TERRAIN_OVERLAY, 0, BonusSourceID()));
	ASSERT_NO_THROW(attack = evaluateMelee(skeletons, pikemen, skeletons->getPosition()));
	EXPECT_EQ(pikemen->getAvailableHealth() - attack.affectedUnits.at(0)->getAvailableHealth(), (strike.min + strike.max) / 2);
}

class BattleEvaluatorResourceSpellTest : public BattleEvaluatorTest
{
public:
	/// whether a hero with nothing but a resource spell casts it in a fight of this strength ratio
	bool castsWithStrengthRatio(float strengthRatio)
	{
		const SpellID spell = spellByName("vcmi-test:testResourceSpell");
		teachSpell(defenderSideHero, spell);
		defenderSideHero->mana = 0;
		auto & stock = gameState()->players.at(defenderSideHero->getOwner()).resources;
		stock[GameResID::WOOD] = 20;
		stock[GameResID::CRYSTAL] = 10;
		auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
		battle()->activeStack = elves->unitId();

		ActionRecordingClient client;
		evaluateAsDefender();
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, strengthRatio, 2);
		evaluator.selectStackAction(elves);

		const bool cast = evaluator.attemptCastingSpell(elves);
		return cast && client.actions.size() == 1 && client.actions[0].spell == spell;
	}
};

TEST_F(BattleEvaluatorResourceSpellTest, HeroPaysResourcesForASpellInAnEvenFight)
{
	EXPECT_TRUE(castsWithStrengthRatio(1.0f));
}

TEST_F(BattleEvaluatorResourceSpellTest, HeroKeepsTheResourcesWhenTheFightIsWon)
{
	EXPECT_FALSE(castsWithStrengthRatio(5.0f));
}

class BattleEvaluatorCollateralTest : public BattleEvaluatorTest
{
public:
	/// whether a much weaker hero casts Armageddon, which also hits his two stacks of elves
	bool castsArmageddon(int pikemanStacks, int elvesPerStack = 100)
	{
		const SpellID spell(SpellID::ARMAGEDDON);
		teachSpell(defenderSideHero, spell);
		defenderSideHero->mana = 1000;
		auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), elvesPerStack);
		addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 7), elvesPerStack);
		for(int i = 0; i < pikemanStacks; ++i)
			addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 2 + i), 500);
		battle()->activeStack = elves->unitId();

		ActionRecordingClient client;
		evaluateAsDefender();
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 0.1f, 2);
		evaluator.selectStackAction(elves);

		const bool cast = evaluator.attemptCastingSpell(elves);
		return cast && client.actions.size() == 1 && client.actions[0].spell == spell;
	}
};

TEST_F(BattleEvaluatorCollateralTest, AWeakerHeroDoesNotCastWhatCostsHimMoreThanTheEnemy)
{
	EXPECT_FALSE(castsArmageddon(1));
}

TEST_F(BattleEvaluatorCollateralTest, AWeakerHeroCastsWhatCostsTheEnemyMore)
{
	EXPECT_TRUE(castsArmageddon(7));
}

TEST_F(BattleEvaluatorCollateralTest, AHeroDoesNotCastWhatKillsHisWholeArmyWhileTheEnemySurvives)
{
	// seven stacks of pikemen lose more than ten elves are worth, but the elves are all he has
	EXPECT_FALSE(castsArmageddon(7, 5));
}

TEST_F(BattleEvaluatorCollateralTest, AComputerStillWeighsItsLossesFullyAgainstQuickCombatOfAHuman)
{
	playedByHuman(attackerSideHero);
	EXPECT_FALSE(castsArmageddon(1));
}

TEST_F(BattleEvaluatorCollateralTest, AComputerStillKeepsItsLastTroopsAgainstQuickCombatOfAHuman)
{
	playedByHuman(attackerSideHero);
	EXPECT_FALSE(castsArmageddon(7, 5));
}

TEST_F(BattleEvaluatorCollateralTest, QuickCombatOfAHumanCountsItsLossesByTheStrengthRatioAlone)
{
	playedByHuman(defenderSideHero);
	EXPECT_TRUE(castsArmageddon(1));
}

TEST_F(BattleEvaluatorCollateralTest, QuickCombatOfAHumanMayCastWhatKillsItsLastTroops)
{
	playedByHuman(defenderSideHero);
	EXPECT_TRUE(castsArmageddon(7, 5));
}

class BattleEvaluatorRebirthTest : public BattleEvaluatorTest
{
public:
	static void giveRebirth(CStack * stack, int percentage, bool guaranteed)
	{
		const auto script = LIBRARY->identifiers()->getIdentifier(ModScope::scopeGame(), "script", std::string("rebirth"));
		auto rebirth = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BATTLE_EVENT_TRIGGER, BonusSource::OTHER,
			percentage, BonusSourceID(), BonusSubtypeID(ScriptID(script.value())));
		JsonNode parameters;
		parameters["guaranteed"].Bool() = guaranteed;
		rebirth->parameters = std::make_shared<BonusParameters>(parameters);
		stack->addNewBonus(rebirth);
	}

	/// whether a hero casts Death Ripple, which kills the living of both sides, while his unit is active
	bool castsDeathRipple(const CStack * own, int spellPower)
	{
		const SpellID spell(SpellID::DEATH_RIPPLE);
		teachSpell(defenderSideHero, spell);
		defenderSideHero->mana = 1000;
		defenderSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, spellPower, ChangeValueMode::ABSOLUTE);
		battle()->activeStack = own->unitId();

		ActionRecordingClient client;
		evaluateAsDefender();
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, own,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 0.1f, 2);
		evaluator.selectStackAction(own);

		const bool cast = evaluator.attemptCastingSpell(own);
		return cast && client.actions.size() == 1 && client.actions[0].spell == spell;
	}
};

TEST_F(BattleEvaluatorRebirthTest, AHeroDoesNotTradeHisLastUnitsForPhoenixesWhichMayBeReborn)
{
	const auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 5), 5);
	// a fifth of two phoenixes is reborn now and then
	addStack(BattleSide::ATTACKER, creatureByName("core:phoenix"), BattleHex(2, 5), 2);
	EXPECT_FALSE(castsDeathRipple(elves, 99));
}

TEST_F(BattleEvaluatorRebirthTest, AHeroDoesNotCountOnASummonedPhoenixBeingReborn)
{
	auto * phoenixes = addStack(BattleSide::DEFENDER, creatureByName("core:phoenix"), BattleHex(14, 5), 5);
	phoenixes->summoned = true;
	injure(phoenixes, 600);
	const auto * elf = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 1);
	for(int i = 0; i < 5; ++i)
		addStack(BattleSide::ATTACKER, creatureByName("core:cavalier"), BattleHex(2, 1 + 2 * i), 100);
	EXPECT_FALSE(castsDeathRipple(elf, 99));
}

TEST_F(BattleEvaluatorRebirthTest, AHeroCountsOnAStackOfHisWhichIsGuaranteedToBeReborn)
{
	auto * griffin = addStack(BattleSide::DEFENDER, creatureByName("core:griffin"), BattleHex(14, 5), 1);
	// a fifth of one griffin, but at least one creature returns
	giveRebirth(griffin, 20, true);
	for(int i = 0; i < 5; ++i)
		addStack(BattleSide::ATTACKER, creatureByName("core:cavalier"), BattleHex(2, 1 + 2 * i), 100);
	EXPECT_TRUE(castsDeathRipple(griffin, 99));
}

TEST_F(BattleEvaluatorRebirthTest, AHeroDoesNotAddUpTwoWeakRebirthsIntoACertainOne)
{
	// a tenth of five griffins twice over: each roll alone may raise none
	auto * griffins = addStack(BattleSide::DEFENDER, creatureByName("core:griffin"), BattleHex(14, 5), 5);
	giveRebirth(griffins, 10, false);
	giveRebirth(griffins, 10, false);
	for(int i = 0; i < 5; ++i)
		addStack(BattleSide::ATTACKER, creatureByName("core:cavalier"), BattleHex(2, 1 + 2 * i), 100);
	EXPECT_FALSE(castsDeathRipple(griffins, 99));
}

TEST_F(BattleEvaluatorRebirthTest, AHeroCountsOnHisOwnPhoenixBeingReborn)
{
	// one of five phoenixes is certain to be reborn
	const auto * phoenixes = addStack(BattleSide::DEFENDER, creatureByName("core:phoenix"), BattleHex(14, 5), 5);
	injure(phoenixes, 600);
	for(int i = 0; i < 5; ++i)
		addStack(BattleSide::ATTACKER, creatureByName("core:cavalier"), BattleHex(2, 1 + 2 * i), 100);
	EXPECT_TRUE(castsDeathRipple(phoenixes, 99));
}

class BattleEvaluatorOrdersTest : public BattleEvaluatorTest
{
public:
	void SetUp() override
	{
		overrideSettingBeforeInit(EGameSettings::COMBAT_HERO_ORDERS, true);
		BattleEvaluatorTest::SetUp();
	}

	/// a might hero without a spellbook defends with 30 elves, the evaluator acts for them
	void expectStrike()
	{
		defenderSideHero->setPrimarySkill(PrimarySkill::ATTACK, 5, ChangeValueMode::ABSOLUTE);
		auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
		battle()->activeStack = elves->unitId();

		ActionRecordingClient client;
		evaluateAsDefender();
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		evaluator.selectStackAction(elves);

		ASSERT_TRUE(evaluator.canCastSpell());
		ASSERT_TRUE(evaluator.attemptCastingSpell(elves));
		ASSERT_EQ(client.actions.size(), 1);
		EXPECT_EQ(client.actions[0].spell, spellByName("core:heroStrike"));
	}
};

TEST_F(BattleEvaluatorOrdersTest, OnlyTheComputerGivesOrdersWhenAHumanUsesQuickCombatAgainstIt)
{
	attackerSideHero->setPrimarySkill(PrimarySkill::ATTACK, 5, ChangeValueMode::ABSOLUTE);
	defenderSideHero->setPrimarySkill(PrimarySkill::ATTACK, 5, ChangeValueMode::ABSOLUTE);
	const auto * attackers = addStack(BattleSide::ATTACKER, creatureByName("core:woodElf"), BattleHex(1, 5), 30);
	const auto * defenders = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);

	const auto heroActions = [&](const CStack * active, const CGHeroInstance * hero)
	{
		battle()->activeStack = active->unitId();
		ActionRecordingClient client;
		callback = std::make_shared<CBattleCallback>(hero->getOwner(), &client);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, active, hero->getOwner(), BattleID(0), active->unitSide(), 1.0f, 2);
		evaluator.selectStackAction(active);
		evaluator.attemptCastingSpell(active);
		return client.actions;
	};
	const auto strikes = [this](const std::vector<BattleAction> & actions)
	{
		return actions.size() == 1 && actions[0].spell == spellByName("core:heroStrike");
	};

	ASSERT_TRUE(strikes(heroActions(attackers, attackerSideHero)));

	playedByHuman(attackerSideHero);
	EXPECT_TRUE(heroActions(attackers, attackerSideHero).empty());
	EXPECT_TRUE(strikes(heroActions(defenders, defenderSideHero)));
}

TEST_F(BattleEvaluatorOrdersTest, HeroPutsACurseOnTheArrowsOfTheShooters)
{
	teachSpell(defenderSideHero, SpellID::CURSE);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::IMBUED_ARROWS,
		BonusSource::OTHER, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::CURSE))));
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);

	ASSERT_TRUE(evaluator.attemptCastingSpell(elves));
	ASSERT_EQ(client.actions.size(), 1);
	EXPECT_EQ(client.actions[0].spell, spellByName("core:imbueArrows"));
	EXPECT_EQ(client.actions[0].subtype, BonusSubtypeID(SpellID(SpellID::CURSE)));
}

TEST_F(BattleEvaluatorOrdersTest, HeroCastsAStrongSpellBeforeLoadingTheArrows)
{
	teachSpell(defenderSideHero, SpellID::CURSE);
	teachSpell(defenderSideHero, SpellID::LIGHTNING_BOLT);
	defenderSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, 20, ChangeValueMode::ABSOLUTE);
	defenderSideHero->mana = 100;
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::IMBUED_ARROWS,
		BonusSource::OTHER, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::CURSE))));
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	// a curse takes little off the damage of unicorns, a lightning bolt kills several of them
	addStack(BattleSide::ATTACKER, creatureByName("core:unicorn"), BattleHex(1, 5), 10);
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);

	ASSERT_TRUE(evaluator.attemptCastingSpell(elves));
	ASSERT_EQ(client.actions.size(), 1);
	EXPECT_EQ(client.actions[0].spell, SpellID(SpellID::LIGHTNING_BOLT));
}

TEST_F(BattleEvaluatorOrdersTest, HeroStrikesBeforeLoadingArrowsWorthFarLess)
{
	teachSpell(defenderSideHero, SpellID::CURSE);
	defenderSideHero->setPrimarySkill(PrimarySkill::ATTACK, 40, ChangeValueMode::ABSOLUTE);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::IMBUED_ARROWS,
		BonusSource::OTHER, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::CURSE))));
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);

	ASSERT_TRUE(evaluator.attemptCastingSpell(elves));
	ASSERT_EQ(client.actions.size(), 1);
	EXPECT_EQ(client.actions[0].spell, spellByName("core:heroStrike"));
}

TEST_F(BattleEvaluatorOrdersTest, QuickCombatOfAHumanPreparesNoCounterspell)
{
	playedByHuman(attackerSideHero);
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::COUNTERSPELL, BonusSource::OTHER, 1, BonusSourceID()));
	defenderSideHero->mana = 100;
	auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 50);
	beginCombat();

	ActionRecordingClient client;
	auto battleCallback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
	battleCallback->onBattleStarted(battle());
	CBattleAI battleAI;
	battleAI.initBattleInterface(gameHandler, battleCallback);
	battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

	ASSERT_EQ(battle()->activeStack, pikemen->unitId());
	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 1u);
	ASSERT_EQ(client.actions.back().actionType, BattleActionID::HERO_SPELL);
	EXPECT_EQ(client.actions.back().spell, SpellID(SpellID::MAGIC_ARROW));
}

/// the strike of a caster is worth far less than the spells an armed counterspell holds back
TEST_F(BattleEvaluatorOrdersTest, CheapestSpellGoesIntoAnArmedCounterspell)
{
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	teachSpell(attackerSideHero, SpellID::LIGHTNING_BOLT);
	attackerSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, 20, ChangeValueMode::ABSOLUTE);
	attackerSideHero->mana = 100;
	auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 500);
	beginCombat();
	battle()->getSide(BattleSide::DEFENDER).mage.counterspellReady = true;

	ActionRecordingClient client;
	auto battleCallback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
	battleCallback->onBattleStarted(battle());
	CBattleAI battleAI;
	battleAI.initBattleInterface(gameHandler, battleCallback);
	battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

	ASSERT_EQ(battle()->activeStack, pikemen->unitId());
	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 1u);
	ASSERT_EQ(client.actions.back().actionType, BattleActionID::HERO_SPELL);
	EXPECT_EQ(client.actions.back().spell, SpellID(SpellID::MAGIC_ARROW));
}

TEST_F(BattleEvaluatorOrdersTest, QuickCombatOfAHumanDoesNotBaitAnArmedCounterspell)
{
	playedByHuman(attackerSideHero);
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	teachSpell(attackerSideHero, SpellID::LIGHTNING_BOLT);
	attackerSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, 20, ChangeValueMode::ABSOLUTE);
	attackerSideHero->mana = 100;
	auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 500);
	beginCombat();
	battle()->getSide(BattleSide::DEFENDER).mage.counterspellReady = true;

	ActionRecordingClient client;
	auto battleCallback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
	battleCallback->onBattleStarted(battle());
	CBattleAI battleAI;
	battleAI.initBattleInterface(gameHandler, battleCallback);
	battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

	ASSERT_EQ(battle()->activeStack, pikemen->unitId());
	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 1u);
	ASSERT_EQ(client.actions.back().actionType, BattleActionID::HERO_SPELL);
	EXPECT_EQ(client.actions.back().spell, SpellID(SpellID::LIGHTNING_BOLT));
}

TEST_F(BattleEvaluatorOrdersTest, ANeutralHeroFeedsAnArmedCounterspell)
{
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	teachSpell(attackerSideHero, SpellID::LIGHTNING_BOLT);
	attackerSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, 20, ChangeValueMode::ABSOLUTE);
	attackerSideHero->mana = 100;
	auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 500);
	beginCombat();
	battle()->getSide(BattleSide::DEFENDER).mage.counterspellReady = true;
	// a hero of an unplayable colour fights for the neutral player, which has no player state
	attackerSideHero->tempOwner = PlayerColor::NEUTRAL;
	battle()->getSide(BattleSide::ATTACKER).color = PlayerColor::NEUTRAL;

	ActionRecordingClient client;
	auto battleCallback = std::make_shared<CBattleCallback>(PlayerColor::NEUTRAL, &client);
	battleCallback->onBattleStarted(battle());
	CBattleAI battleAI;
	battleAI.initBattleInterface(gameHandler, battleCallback);
	battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

	ASSERT_EQ(battle()->activeStack, pikemen->unitId());
	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 1u);
	ASSERT_EQ(client.actions.back().actionType, BattleActionID::HERO_SPELL);
	EXPECT_EQ(client.actions.back().spell, SpellID(SpellID::MAGIC_ARROW));
}

class BattleEvaluatorResourceBaitTest : public BattleEvaluatorOrdersTest
{
public:
	/// what a hero with two resource spells and this stock does first against an armed counterspell
	BattleAction actAgainstArmedCounterspell(int wood, int crystal)
	{
		teachSpell(attackerSideHero, spellByName("vcmi-test:testResourceSpell"));
		teachSpell(attackerSideHero, spellByName("vcmi-test:testResourceSpellDear"));
		attackerSideHero->mana = 0;
		auto & stock = gameState()->players.at(attackerSideHero->getOwner()).resources;
		stock[GameResID::WOOD] = wood;
		stock[GameResID::CRYSTAL] = crystal;
		auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 100);
		addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 100);
		beginCombat();
		battle()->getSide(BattleSide::DEFENDER).mage.counterspellReady = true;

		ActionRecordingClient client;
		auto battleCallback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
		battleCallback->onBattleStarted(battle());
		CBattleAI battleAI;
		battleAI.initBattleInterface(gameHandler, battleCallback);
		battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

		EXPECT_EQ(battle()->activeStack, pikemen->unitId());
		battleAI.activeStack(BattleID(0), pikemen);
		return client.actions.at(0);
	}
};

TEST_F(BattleEvaluatorResourceBaitTest, TheCheaperResourceSpellGoesIntoAnArmedCounterspell)
{
	const auto action = actAgainstArmedCounterspell(20, 20);

	ASSERT_EQ(action.actionType, BattleActionID::HERO_SPELL);
	EXPECT_EQ(action.spell, spellByName("vcmi-test:testResourceSpell"));
}

TEST_F(BattleEvaluatorResourceBaitTest, ASpellNoLongerPaidForAfterTheBaitDoesNotOutweighAnOrder)
{
	// after the cheaper spell 4 crystals are left, one too few for the dear one.
	// The strike is worth over half of the cheaper spell and under half of the dear one
	attackerSideHero->setPrimarySkill(PrimarySkill::ATTACK, 3, ChangeValueMode::ABSOLUTE);
	const auto action = actAgainstArmedCounterspell(4, 5);

	ASSERT_EQ(action.actionType, BattleActionID::HERO_SPELL);
	EXPECT_EQ(action.spell, spellByName("core:heroStrike"));
}

TEST_F(BattleEvaluatorResourceBaitTest, TheLastResourcesAreNotThrownIntoAnArmedCounterspell)
{
	// enough for one cast of the cheaper spell and nothing after it
	const auto action = actAgainstArmedCounterspell(2, 1);

	// an order may still be given, since it can not be countered
	const SpellID rune = spellByName("vcmi-test:testResourceSpell");
	EXPECT_FALSE(action.actionType == BattleActionID::HERO_SPELL && action.spell == rune);
}

TEST_F(BattleEvaluatorOrdersTest, AStrikeWorthCastingGoesBeforeTheSpellForTheCounterspell)
{
	teachSpell(defenderSideHero, SpellID::MAGIC_ARROW);
	attackerSideHero->mana = 0;
	battle()->getSide(BattleSide::ATTACKER).mage.counterspellReady = true;
	expectStrike();
}

TEST_F(BattleEvaluatorOrdersTest, HeroLoadsNoArrowsForAnArmyWithFewShooters)
{
	teachSpell(defenderSideHero, SpellID::CURSE);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::IMBUED_ARROWS,
		BonusSource::OTHER, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::CURSE))));
	// about a third of the health of the army shoots
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(15, 3), 90);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);
	evaluator.attemptCastingSpell(elves);

	for(const auto & action : client.actions)
		EXPECT_NE(action.spell, spellByName("core:imbueArrows"));
}

TEST_F(BattleEvaluatorOrdersTest, HeroPreparesACounterspellBeforeAnySpellOfItsOwn)
{
	teachSpell(defenderSideHero, SpellID::MAGIC_ARROW);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::COUNTERSPELL,
		BonusSource::OTHER, 1, BonusSourceID()));
	attackerSideHero->mana = 100;
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);

	ASSERT_TRUE(evaluator.attemptCastingSpell(elves));
	ASSERT_EQ(client.actions.size(), 1);
	EXPECT_EQ(client.actions[0].spell, spellByName("core:counterspell"));
}

TEST_F(BattleEvaluatorOrdersTest, HeroKeepsTheManaWhenTheBattleIsAboutToEnd)
{
	teachSpell(defenderSideHero, SpellID::CURSE);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::IMBUED_ARROWS,
		BonusSource::OTHER, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::CURSE))));
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 300);
	auto * peasant = addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(1, 5), 1);
	// the battle counts as ending only while no enemy is in the turn order, so the last one is blinded
	peasant->addNewBonus(std::make_shared<Bonus>(BonusDuration::UNTIL_BEING_ATTACKED, BonusType::NOT_ACTIVE, BonusSource::OTHER, 0, BonusSourceID()));
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);

	EXPECT_FALSE(evaluator.attemptCastingSpell(elves));
	EXPECT_TRUE(client.actions.empty());
}

TEST_F(BattleEvaluatorOrdersTest, HeroWithoutSpellbookStrikes)
{
	expectStrike();
}

TEST_F(BattleEvaluatorOrdersTest, HeroStrikesWhileAllMagicIsBlocked)
{
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BLOCK_ALL_MAGIC,
		BonusSource::OTHER, 1, BonusSourceID()));
	expectStrike();
}

TEST_F(BattleEvaluatorOrdersTest, HeroLoadsTheArrowsOfAHypnotizedShooter)
{
	teachSpell(defenderSideHero, SpellID::CURSE);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::IMBUED_ARROWS,
		BonusSource::OTHER, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::CURSE))));
	// the only shooter under control of the defender belongs to the army of the attacker
	auto * elves = addStack(BattleSide::ATTACKER, creatureByName("core:woodElf"), BattleHex(14, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(15, 3), 5);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
	hypnotize(elves);
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);

	ASSERT_TRUE(evaluator.attemptCastingSpell(elves));
	ASSERT_EQ(client.actions.size(), 1);
	EXPECT_EQ(client.actions[0].spell, spellByName("core:imbueArrows"));
}

TEST_F(BattleEvaluatorTest, HypnotizedUnitGoesForItsFormerAllies)
{
	auto * elf = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:griffin"), BattleHex(9, 5), 5);
	auto * behemoth = addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(10, 5), 3);
	hypnotize(behemoth);

	// BattleAI of the attacking player controls the hypnotized behemoth
	callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, behemoth,
		attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);

	BattleAction action = evaluator.selectStackAction(behemoth);

	ASSERT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
	EXPECT_EQ(action.target[1].hexValue, elf->getPosition());
}

TEST_F(BattleEvaluatorTest, DoesNotChargeWhereSeveralWalkingEnemiesCanReach)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(12, 5), 100);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 200);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(6, 3), 200);
	const auto * third = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(6, 7), 200);

	const auto action = [&]()
	{
		evaluateAsDefender();
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, swordsmen,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		return evaluator.selectStackAction(swordsmen);
	};

	EXPECT_EQ(action().actionType, BattleActionID::WAIT);

	// with one enemy besides the target the attack is still made
	std::erase_if(battle()->stacks, [third](const auto & stack) { return stack->unitId() == third->unitId(); });
	EXPECT_EQ(action().actionType, BattleActionID::MELEE_ATTACK);

	// a war machine next to the hex of the strike does not walk anywhere
	addStack(BattleSide::ATTACKER, creatureByName("core:ballista"), BattleHex(8, 4), 1);
	EXPECT_EQ(action().actionType, BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorTest, ChargesAmongSeveralEnemiesToWipeOutTheTarget)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(12, 5), 100);
	for(BattleHex hex : {BattleHex(7, 5), BattleHex(6, 3), BattleHex(6, 7)})
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), hex, 1);

	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, swordsmen,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(swordsmen).actionType, BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorTest, ReturningUnitStrikesWhereSeveralWalkingEnemiesCanReach)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 1), 30);
	const auto * harpies = addStack(BattleSide::DEFENDER, creatureByName("core:harpyHag"), BattleHex(14, 5), 100);
	for(BattleHex hex : {BattleHex(8, 5), BattleHex(7, 3), BattleHex(7, 7)})
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), hex, 200);

	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, harpies,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(harpies).actionType, BattleActionID::MELEE_ATTACK_AND_RETURN);
}

TEST_F(BattleEvaluatorTest, TwoHexUnitCountsTheEnemiesThatReachItsRearHex)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 0), 30);
	const auto * cavaliers = addStack(BattleSide::DEFENDER, creatureByName("core:cavalier"), BattleHex(13, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 100); // too many to wipe out
	// of these two one reaches only the rear hex of the strike
	for(BattleHex hex : {BattleHex(5, 0), BattleHex(13, 3)})
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), hex, 20);

	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, cavaliers,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(cavaliers).actionType, BattleActionID::WAIT);
}

TEST_F(BattleEvaluatorTest, AUnitWhichNeedsTwoRoundsToArriveJoinsTheExchangeInTheSecond)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(13, 5), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(12, 5), 100);
	// more than one walk and less than two from the hexes next to the pikemen
	const auto * golems = addStack(BattleSide::ATTACKER, creatureByName("core:stoneGolem"), BattleHex(3, 5), 50);

	const auto strike = evaluateMelee(swordsmen, pikemen, swordsmen->getPosition());
	PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	const auto hasGolems = [&](int turn)
	{
		return std::ranges::any_of(exchange.units.at(turn), [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); });
	};
	EXPECT_FALSE(hasGolems(0));
	EXPECT_TRUE(hasGolems(1));
}

TEST_F(BattleEvaluatorTest, ATwoHexUnitWhichArrivesWithItsRearHexJoinsTheFirstRound)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(6, 5), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(5, 5), 100);
	// one walk takes their rear hex next to the swordsmen, but not their head
	const auto * cavaliers = addStack(BattleSide::ATTACKER, creatureByName("core:cavalier"), BattleHex(15, 5), 30);

	const auto strike = evaluateMelee(swordsmen, pikemen, swordsmen->getPosition());
	PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	EXPECT_TRUE(std::ranges::any_of(exchange.units.at(0), [&](const battle::Unit * unit) { return unit->unitId() == cavaliers->unitId(); }));
}

TEST_F(BattleEvaluatorTest, ATwoHexUnitWhichArrivesWithItsRearHexNextToAShooterJoinsTheFirstRound)
{
	const auto * marksmen = addStack(BattleSide::DEFENDER, creatureByName("core:marksman"), BattleHex(6, 5), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 1), 100);
	// one walk takes their rear hex next to the marksmen, but not their head
	const auto * cavaliers = addStack(BattleSide::ATTACKER, creatureByName("core:cavalier"), BattleHex(15, 5), 30);

	evaluateAsDefender();
	const auto shot = AttackPossibility::evaluate(
		BattleAttackInfo(marksmen, pikemen, 0, true), marksmen->getPosition(), damageCache, hypotheticalBattle);
	PotentialTargets targets(marksmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(shot, 0, targets, hypotheticalBattle);

	EXPECT_TRUE(std::ranges::any_of(exchange.units.at(0), [&](const battle::Unit * unit) { return unit->unitId() == cavaliers->unitId(); }));
}

TEST_F(BattleEvaluatorTest, AnEnemyWhichOnlyGetsToTheGuardOfAShooterWaitsForTheSecondRound)
{
	const auto * marksmen = addStack(BattleSide::DEFENDER, creatureByName("core:marksman"), BattleHex(15, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 1), 100);
	// one walk takes them next to the swordsmen, but not next to the marksmen
	const auto * golems = addStack(BattleSide::ATTACKER, creatureByName("core:stoneGolem"), BattleHex(8, 5), 50);

	evaluateAsDefender();
	const auto shot = AttackPossibility::evaluate(
		BattleAttackInfo(marksmen, pikemen, 0, true), marksmen->getPosition(), damageCache, hypotheticalBattle);
	PotentialTargets targets(marksmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(shot, 0, targets, hypotheticalBattle);

	const auto isTheGolems = [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); };
	EXPECT_TRUE(std::ranges::none_of(exchange.units.at(0), isTheGolems));
	EXPECT_TRUE(std::ranges::any_of(exchange.units.at(1), isTheGolems));
}

TEST_F(BattleEvaluatorTest, AnEnemyWhichGetsNextToTheHexTheStrikeEndsOnStaysInTheExchange)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(9, 1), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(8, 5), 100);
	// one walk gets them next to the hex the swordsmen strike from, but not next to the pikemen
	const auto * golems = addStack(BattleSide::ATTACKER, creatureByName("core:stoneGolem"), BattleHex(15, 5), 50);

	const auto strike = evaluateMelee(swordsmen, pikemen, BattleHex(9, 5));
	PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	EXPECT_TRUE(std::ranges::any_of(exchange.units.at(0), [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); }));
}

TEST_F(BattleEvaluatorTest, OurUnitWhichOnlyGetsNextToAGuardOfTheTargetWaitsForTheSecondRound)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(13, 5), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(12, 5), 100);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(11, 5), 100);
	// one walk takes them next to the guard behind the target, but not next to the target
	const auto * golems = addStack(BattleSide::DEFENDER, creatureByName("core:stoneGolem"), BattleHex(5, 5), 50);

	const auto strike = evaluateMelee(swordsmen, pikemen, swordsmen->getPosition());
	PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	const auto isTheGolems = [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); };
	EXPECT_TRUE(std::ranges::none_of(exchange.units.at(0), isTheGolems));
	EXPECT_TRUE(std::ranges::any_of(exchange.units.at(1), isTheGolems));
}

TEST_F(BattleEvaluatorTest, AnEnemyWhichOnlyGetsToTheFarSideOfTheTargetStaysOut)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(13, 5), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(12, 5), 100);
	// one walk takes them next to the pikemen, but not next to the swordsmen
	const auto * golems = addStack(BattleSide::ATTACKER, creatureByName("core:stoneGolem"), BattleHex(6, 5), 50);

	const auto strike = evaluateMelee(swordsmen, pikemen, swordsmen->getPosition());
	PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	const auto isTheGolems = [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); };
	EXPECT_TRUE(std::ranges::none_of(exchange.units.at(0), isTheGolems));
}

TEST_F(BattleEvaluatorTest, AnEnemyWhichStaysForOurOtherUnitDoesNotStrikeTheAttacker)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(13, 5), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(12, 5), 100);
	const auto * peasant = addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(12, 4), 1);
	// the turn order starts with the active stack, so the strike comes before the golems move
	battle()->activeStack = swordsmen->unitId();

	const auto evaluate = [&]()
	{
		const auto strike = evaluateMelee(swordsmen, pikemen, swordsmen->getPosition());
		PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
		// one simulated round, in which the golems cannot get next to the swordsmen
		BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 1);
		evaluator.updateReachabilityMap(hypotheticalBattle);
		return evaluator.evaluateExchange(strike, 0, targets, damageCache, hypotheticalBattle);
	};

	const float withoutGolems = evaluate();
	addStack(BattleSide::ATTACKER, creatureByName("core:stoneGolem"), BattleHex(6, 5), 50);
	const float withGolems = evaluate();

	// they can strike the peasant, so at most its value is lost to them
	const float peasantValue = AttackPossibility::calculateDamageReduce(peasant, peasant->getAvailableHealth(), damageCache);
	EXPECT_GE(withGolems, withoutGolems - peasantValue);
}

TEST_F(BattleEvaluatorTest, AnEnemyWhichOnlyGetsNextToTheHexTheAttackerLeavesStaysOut)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 9), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(10, 3), 20);
	// one walk takes them next to the hex the swordsmen stand on, but not next to the one they strike from
	const auto * golems = addStack(BattleSide::ATTACKER, creatureByName("core:stoneGolem"), BattleHex(3, 9), 50);
	battle()->activeStack = swordsmen->unitId();

	const auto strike = evaluateMelee(swordsmen, pikemen, BattleHex(10, 4));
	PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	const auto isTheGolems = [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); };
	EXPECT_TRUE(std::ranges::none_of(exchange.units.at(0), isTheGolems));
}

TEST_F(BattleEvaluatorTest, OurUnitWhoseOnlyHexBesideTheTargetTheAttackerTakesStaysOut)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(5, 3), 30);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 0), 200);
	// the corner leaves three hexes beside the target: the strike takes one, war machines hold the other two
	addStack(BattleSide::ATTACKER, creatureByName("core:firstAidTent"), BattleHex(2, 1), 1);
	addStack(BattleSide::ATTACKER, creatureByName("core:firstAidTent"), BattleHex(1, 1), 1);
	const auto * golems = addStack(BattleSide::DEFENDER, creatureByName("core:stoneGolem"), BattleHex(5, 1), 50);
	battle()->activeStack = swordsmen->unitId();

	const auto strike = evaluateMelee(swordsmen, pikemen, BattleHex(2, 0));
	PotentialTargets targets(swordsmen, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	const auto isTheGolems = [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); };
	EXPECT_TRUE(std::ranges::none_of(exchange.units.at(0), isTheGolems));
	EXPECT_TRUE(std::ranges::none_of(exchange.units.at(1), isTheGolems));
}

TEST_F(BattleEvaluatorTest, OurUnitCanUseTheStrikeHexOfAnAttackerWhichReturns)
{
	const auto * harpies = addStack(BattleSide::DEFENDER, creatureByName("core:harpy"), BattleHex(5, 3), 60);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 0), 200);
	// war machines hold the two other hexes beside the target
	addStack(BattleSide::ATTACKER, creatureByName("core:firstAidTent"), BattleHex(2, 1), 1);
	addStack(BattleSide::ATTACKER, creatureByName("core:firstAidTent"), BattleHex(1, 1), 1);
	const auto * golems = addStack(BattleSide::DEFENDER, creatureByName("core:stoneGolem"), BattleHex(5, 1), 50);
	battle()->activeStack = harpies->unitId();

	const auto strike = evaluateMelee(harpies, pikemen, BattleHex(2, 0));
	PotentialTargets targets(harpies, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	EXPECT_TRUE(std::ranges::any_of(exchange.units.at(0), [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); }));
}

TEST_F(BattleEvaluatorTest, AnEnemyWhichOnlyGetsNextToTheStrikeHexOfAnAttackerWhichReturnsStaysOut)
{
	const auto * harpies = addStack(BattleSide::DEFENDER, creatureByName("core:harpy"), BattleHex(15, 5), 60);
	const auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(9, 5), 20);
	// one walk takes them next to the hex the harpies strike from, but not next to the one they return to
	const auto * golems = addStack(BattleSide::ATTACKER, creatureByName("core:stoneGolem"), BattleHex(6, 5), 50);
	battle()->activeStack = harpies->unitId();

	const auto strike = evaluateMelee(harpies, pikemen, BattleHex(10, 5));
	PotentialTargets targets(harpies, damageCache, hypotheticalBattle);
	BattleExchangeEvaluator evaluator(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	evaluator.updateReachabilityMap(hypotheticalBattle);
	const auto exchange = evaluator.getExchangeUnits(strike, 0, targets, hypotheticalBattle);

	EXPECT_TRUE(std::ranges::none_of(exchange.units.at(0), [&](const battle::Unit * unit) { return unit->unitId() == golems->unitId(); }));
}

/// gremlins of the attacker facing distant defenders, evaluated by the attacker's BattleAI
class BattleEvaluatorNeutralsTest : public BattleEvaluatorTest
{
public:
	BattleEvaluator makeEvaluator(const std::string & enemy, PlayerColor enemyColor)
	{
		battle()->getSide(BattleSide::DEFENDER).color = enemyColor;
		gremlins = addStack(BattleSide::ATTACKER, creatureByName("core:gremlin"), BattleHex(5, 5), 100);
		enemies = addStack(BattleSide::DEFENDER, creatureByName(enemy), BattleHex(15, 5), 5);
		battle()->activeStack = gremlins->unitId();

		callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
		damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);

		return BattleEvaluator(gameHandler, callback, hypotheticalBattle, damageCache, gremlins,
			attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);
	}

	BattleHex targetOf(const BattleAction & move)
	{
		return move.getTarget(callback->getBattle(BattleID(0)).get()).at(0).hexValue;
	}

	/// where stopShortOfNeutrals sends a walk to the destination
	BattleHex walkTarget(const std::string & enemy, PlayerColor enemyColor)
	{
		auto evaluator = makeEvaluator(enemy, enemyColor);
		return targetOf(evaluator.stopShortOfNeutrals(gremlins, BattleAction::makeMove(gremlins, destination)));
	}

	void expectOutOfEnemyReach(const BattleHex & position)
	{
		const auto reach = callback->getBattle(BattleID(0))->battleGetAvailableHexes(enemies, false);

		for(const auto & hex : gremlins->getSurroundingHexes(position))
			EXPECT_FALSE(reach.contains(hex));
	}

	const BattleHex destination{9, 5};
	CStack * gremlins = nullptr;
	CStack * enemies = nullptr;
};

TEST_F(BattleEvaluatorNeutralsTest, StopsShortOfNeutralsThatHaveToWalk)
{
	// minotaurs walk 6 hexes, so from column 15 they reach the hexes next to the destination
	const auto target = walkTarget("core:minotaur", PlayerColor::NEUTRAL);

	EXPECT_GT(target.getX(), 5);
	expectOutOfEnemyReach(target);
}

TEST_F(BattleEvaluatorNeutralsTest, ShooterDoesNotWaitWhileEnemyShootersFire)
{
	battle()->getSide(BattleSide::DEFENDER).color = PlayerColor::NEUTRAL;
	auto * lichs = addStack(BattleSide::ATTACKER, creatureByName("core:lich"), BattleHex(2, 5), 3);
	addStack(BattleSide::ATTACKER, creatureByName("core:marksman"), BattleHex(2, 1), 14);
	addStack(BattleSide::ATTACKER, creatureByName("core:orc"), BattleHex(2, 3), 13);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 7), 21);
	addStack(BattleSide::DEFENDER, creatureByName("core:marksman"), BattleHex(14, 1), 12);
	addStack(BattleSide::DEFENDER, creatureByName("core:mage"), BattleHex(14, 3), 4);
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:grandElf"), BattleHex(14, 5), 6);
	addStack(BattleSide::DEFENDER, creatureByName("core:orc"), BattleHex(14, 7), 11);
	beginCombat();
	ASSERT_EQ(battle()->activeStack, elves->unitId());
	ASSERT_TRUE(act(BattleAction::makeRangedAttack(elves, lichs)));
	battle()->activeStack = lichs->unitId();

	callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, lichs,
		attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(lichs).actionType, BattleActionID::RANGED_ATTACK);

	// quick combat of a human player may still wait for a better shot
	playedByHuman(attackerSideHero);
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	BattleEvaluator ofHuman(gameHandler, callback, hypotheticalBattle, damageCache, lichs,
		attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);
	EXPECT_EQ(ofHuman.selectStackAction(lichs).actionType, BattleActionID::WAIT);
}

TEST_F(BattleEvaluatorNeutralsTest, ShooterWaitsForWalkersWhileTheEnemyShooterIsBlinded)
{
	battle()->getSide(BattleSide::DEFENDER).color = PlayerColor::NEUTRAL;
	auto * archers = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 5), 20);
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:grandElf"), BattleHex(14, 1), 6);
	// out of the distance penalty after one walk
	addStack(BattleSide::DEFENDER, creatureByName("core:walkingDead"), BattleHex(14, 5), 20);
	elves->addNewBonus(std::make_shared<Bonus>(BonusDuration::UNTIL_BEING_ATTACKED, BonusType::NOT_ACTIVE, BonusSource::OTHER, 0, BonusSourceID()));
	battle()->activeStack = archers->unitId();

	callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, archers,
		attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(archers).actionType, BattleActionID::WAIT);
}

TEST_F(BattleEvaluatorNeutralsTest, WalkersWaitForNeutralsInTheFirstRoundUnlessBlocked)
{
	battle()->getSide(BattleSide::DEFENDER).color = PlayerColor::NEUTRAL;
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 1), 20);
	// stays free to shoot when the other archers are blocked
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 9), 20);
	auto * swordsmen = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	// too many to wipe out in one strike
	addStack(BattleSide::DEFENDER, creatureByName("core:walkingDead"), BattleHex(11, 5), 100);

	const auto action = [&]
	{
		battle()->activeStack = swordsmen->unitId();
		callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
		damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, swordsmen,
			attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);
		return evaluator.selectStackAction(swordsmen).actionType;
	};

	EXPECT_EQ(action(), BattleActionID::WAIT);

	// the extra turn from morale is taken at once
	swordsmen->hadMorale = true;
	EXPECT_EQ(action(), BattleActionID::MELEE_ATTACK);
	swordsmen->hadMorale = false;

	const auto * atShooter = addStack(BattleSide::DEFENDER, creatureByName("core:walkingDead"), BattleHex(3, 1), 100);
	EXPECT_NE(action(), BattleActionID::WAIT);
	std::erase_if(battle()->stacks, [atShooter](const auto & stack) { return stack->unitId() == atShooter->unitId(); });

	addStack(BattleSide::DEFENDER, creatureByName("core:walkingDead"), BattleHex(8, 5), 5);
	EXPECT_EQ(action(), BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorNeutralsTest, WalkersWipeOutAStackInTheFirstRoundInsteadOfWaiting)
{
	battle()->getSide(BattleSide::DEFENDER).color = PlayerColor::NEUTRAL;
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 1), 20);
	auto * swordsmen = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 100);
	addStack(BattleSide::DEFENDER, creatureByName("core:walkingDead"), BattleHex(11, 5), 1);
	battle()->activeStack = swordsmen->unitId();

	callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, swordsmen,
		attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(swordsmen).actionType, BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorNeutralsTest, ReturningUnitDoesNotWaitInTheFirstRound)
{
	battle()->getSide(BattleSide::DEFENDER).color = PlayerColor::NEUTRAL;
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 1), 20);
	auto * harpies = addStack(BattleSide::ATTACKER, creatureByName("core:harpyHag"), BattleHex(7, 5), 20);
	addStack(BattleSide::DEFENDER, creatureByName("core:walkingDead"), BattleHex(11, 5), 100);
	battle()->activeStack = harpies->unitId();

	callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, harpies,
		attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(harpies).actionType, BattleActionID::MELEE_ATTACK_AND_RETURN);
}

TEST_F(BattleEvaluatorNeutralsTest, WaitedUnitApproachesNeutralsOnlyUpToTheirReach)
{
	auto evaluator = makeEvaluator("core:minotaur", PlayerColor::NEUTRAL);
	ASSERT_TRUE(act(BattleAction::makeWait(gremlins)));
	battle()->activeStack = gremlins->unitId();
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	const auto action = evaluator.selectStackAction(gremlins);

	ASSERT_EQ(action.actionType, BattleActionID::MOVE);
	expectOutOfEnemyReach(targetOf(action));
}

TEST_F(BattleEvaluatorNeutralsTest, WalksUpToNeutralShooters)
{
	EXPECT_EQ(walkTarget("core:orc", PlayerColor::NEUTRAL), destination);
}

TEST_F(BattleEvaluatorNeutralsTest, WalksUpToAPlayer)
{
	EXPECT_EQ(walkTarget("core:minotaur", PlayerColor(1)), destination);
}

TEST_F(BattleEvaluatorNeutralsTest, KeepsTheWalkWithFireOnTheField)
{
	auto fire = std::make_shared<SpellCreatedObstacle>();
	fire->pos = BattleHex(2, 1);
	fire->customSize.insert(fire->pos);
	fire->passable = true;
	fire->turnsRemaining = 2;
	fire->casterSide = BattleSide::ATTACKER;
	fire->trigger = SpellID(SpellID::decode("core:fireWallTrigger"));
	battle()->obstacles.push_back(fire);

	EXPECT_EQ(walkTarget("core:minotaur", PlayerColor::NEUTRAL), destination);
}

TEST_F(BattleEvaluatorTest, AttacksSuitableTargetOnWayToMovementWaypoint)
{
	auto * elf = addStack(BattleSide::ATTACKER, creatureByName("core:woodElf"), BattleHex(1, 8), 30);
	auto * griffin = addStack(BattleSide::ATTACKER, creatureByName("core:griffin"), BattleHex(7, 4), 1);
	auto * behemoth = addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(14, 5), 3);

	addObstacle();

	BattleHex movementWaypoint(9, 7);
	BattleHexArray movementWaypoints{movementWaypoint};
	auto reachability = battle()->getReachability(behemoth);
	ASSERT_EQ(reachability.distances[movementWaypoint.toInt()], behemoth->getMovementRange(0));
	auto action = moveTowards(behemoth, movementWaypoints, elf->getAttackableHexes(behemoth));

	ASSERT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
	ASSERT_EQ(action.target.size(), 2);
	EXPECT_EQ(action.target[1].hexValue, griffin->getPosition());
}

TEST_F(BattleEvaluatorTest, SkipsTargetIfAttackWouldDelayPrimaryTarget)
{
	auto * elf = addStack(BattleSide::ATTACKER, creatureByName("core:woodElf"), BattleHex(2, 7), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:griffin"), BattleHex(13, 1), 1);
	auto * behemoth = addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(13, 5), 3);

	auto action = moveTowards(behemoth, elf);

	EXPECT_EQ(action.actionType, BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorTest, SkipsUnprofitableTargetWithoutDelayingPrimaryTarget)
{
	auto * elf = addStack(BattleSide::ATTACKER, creatureByName("core:woodElf"), BattleHex(1, 8), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(7, 4), 20);
	auto * behemoth = addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(14, 5), 3);

	addObstacle();

	BattleHexArray movementWaypoints{BattleHex(9, 7)};
	auto action = moveTowards(behemoth, movementWaypoints, elf->getAttackableHexes(behemoth));

	EXPECT_EQ(action.actionType, BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorTest, EnemyOnlyAreaAttackDoesNotDamageAnAlly)
{
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(7, 5), 100);
	const auto * hydra = addStack(BattleSide::DEFENDER, creatureByName("core:hydra"), BattleHex(8, 5), 10);
	const auto * ally = addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(8, 4), 100);

	auto attack = evaluateMelee(hydra, enemy, hydra->getPosition());
	EXPECT_GT(attack.defenderDamageReduce, 0);
	EXPECT_EQ(attack.collateralDamageReduce, 0);
	EXPECT_FALSE(vstd::contains_if(attack.affectedUnits, [ally](const auto & unit)
	{
		return unit->unitId() == ally->unitId();
	}));
}

TEST_F(BattleEvaluatorTest, DragonBreathStillDamagesAnAllyBehindTheTarget)
{
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(7, 5), 100);
	addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(6, 5), 100);
	const auto * dragon = addStack(BattleSide::DEFENDER, creatureByName("core:blackDragon"), BattleHex(8, 5), 3);

	auto attack = evaluateMelee(dragon, enemy, dragon->getPosition());
	EXPECT_GT(attack.collateralDamageReduce, 0);
}

TEST_F(BattleEvaluatorTest, DoubleAttackReceivesOnlyOneRetaliation)
{
	const auto * griffins = addStack(BattleSide::ATTACKER, creatureByName("core:royalGriffin"), BattleHex(8, 5), 50);
	const auto * crusaders = addStack(BattleSide::DEFENDER, creatureByName("core:crusader"), BattleHex(9, 5), 20);
	ASSERT_EQ(crusaders->getTotalAttacks(false), 2);
	ASSERT_TRUE(griffins->hasBonusOfType(BonusType::UNLIMITED_RETALIATIONS));

	DamageEstimation retaliation;
	battle()->battleEstimateDamage(BattleAttackInfo(crusaders, griffins, 0, false), &retaliation);
	const int64_t retaliationDamage = (retaliation.damage.min + retaliation.damage.max) / 2;
	ASSERT_GT(retaliationDamage, 0);

	auto attack = evaluateMelee(crusaders, griffins, crusaders->getPosition());

	EXPECT_EQ(attack.attackerState->getAvailableHealth(), crusaders->getAvailableHealth() - retaliationDamage);
}

TEST_F(BattleEvaluatorTest, AttacksFightingCreaturesInsteadOfAmmoCart)
{
	addStack(BattleSide::ATTACKER, creatureByName("core:ammoCart"), BattleHex(9, 5), 1);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);

	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, ours,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	BattleAction action = evaluator.selectStackAction(ours);

	ASSERT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
	EXPECT_EQ(action.target[1].hexValue, enemy->getPosition());
}

TEST_F(BattleEvaluatorTest, AttacksFightingCreaturesInsteadOfBallista)
{
	addStack(BattleSide::ATTACKER, creatureByName("core:ballista"), BattleHex(7, 5), 1);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);

	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, ours,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	BattleAction action = evaluator.selectStackAction(ours);

	ASSERT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
	EXPECT_EQ(action.target[1].hexValue, enemy->getPosition());
}

TEST_F(BattleEvaluatorTest, EndingTheTurnWithAnEnemyBehindCostsMore)
{
	// a unit of the defending side faces left, so its back is on the right
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);
	EXPECT_EQ(evaluateMelee(ours, enemy, ours->getPosition()).positionRiskReduce, 0);

	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 20);
	damageCache = DamageCache();

	const auto flanked = evaluateMelee(ours, enemy, ours->getPosition());
	EXPECT_GT(flanked.positionRiskReduce, 0);
	EXPECT_LT(flanked.attackValue(), flanked.defenderDamageReduce - flanked.attackerDamageReduce);
}

TEST_F(BattleEvaluatorTest, RiskFollowsTheFlankingBonusesOfBothSides)
{
	// a unit of the defending side faces left, so both enemies stand in front of it and only flank
	const BattleHex center(8, 5);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	auto * second = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), center.cloneInDirection(BattleHex::TOP_LEFT), 20);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), center, 10);
	const float plain = evaluateMelee(ours, enemy, center).positionRiskReduce;
	ASSERT_GT(plain, 0);

	for(const auto * unit : {enemy, static_cast<const CStack *>(second)})
		const_cast<CStack *>(unit)->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT,
			BonusType::FLANKING_DAMAGE_PERCENTAGE, BonusSource::OTHER, 100, BonusSourceID()));
	damageCache = DamageCache();
	EXPECT_GT(evaluateMelee(ours, enemy, center).positionRiskReduce, plain);

	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::FLANKING_IMMUNITY, BonusSource::OTHER, 1, BonusSourceID()));
	damageCache = DamageCache();
	EXPECT_EQ(evaluateMelee(ours, enemy, center).positionRiskReduce, 0);
}

TEST_F(BattleEvaluatorTest, UnitThatCannotActIsNoRiskUnlessTheAttackWakesIt)
{
	const BattleHex center(8, 5);
	auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	auto * second = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), center.cloneInDirection(BattleHex::TOP_LEFT), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), center, 10);
	const float bothAwake = evaluateMelee(ours, enemy, center).positionRiskReduce;

	const auto blind = std::make_shared<Bonus>(BonusDuration::UNTIL_BEING_ATTACKED, BonusType::NOT_ACTIVE, BonusSource::OTHER, 0, BonusSourceID());
	second->addNewBonus(blind);
	damageCache = DamageCache();
	const float otherBlinded = evaluateMelee(ours, enemy, center).positionRiskReduce;
	EXPECT_LT(otherBlinded, bothAwake);

	second->removeBonus(blind);
	enemy->addNewBonus(blind);
	damageCache = DamageCache();
	EXPECT_GT(evaluateMelee(ours, enemy, center).positionRiskReduce, otherBlinded);
}

TEST_F(BattleEvaluatorTest, BlindedEnemyThatTheExchangeOnlyReachesIsNoRisk)
{
	// the dragon has already retaliated, so its breath does not wake the unit behind ours
	const BattleHex center(8, 5);
	auto * dragon = addStack(BattleSide::ATTACKER, creatureByName("core:blackDragon"), BattleHex(7, 5), 1);
	dragon->counterAttacks.use();
	auto * behind = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), center, 10);
	const auto riskWith = [&](const std::shared_ptr<Bonus> & bonus)
	{
		behind->addNewBonus(bonus);
		damageCache = DamageCache();
		const float risk = evaluateMelee(ours, dragon, center).positionRiskReduce;
		behind->removeBonus(bonus);
		return risk;
	};

	const float blinded = riskWith(std::make_shared<Bonus>(BonusDuration::UNTIL_BEING_ATTACKED, BonusType::NOT_ACTIVE, BonusSource::OTHER, 0, BonusSourceID()));
	const float petrified = riskWith(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::NOT_ACTIVE, BonusSource::OTHER, 0, BonusSourceID()));

	EXPECT_GT(petrified, 0);
	EXPECT_EQ(blinded, petrified);
}

TEST_F(BattleEvaluatorTest, EnemyKilledByTheAttackNoLongerFlanks)
{
	const BattleHex center(8, 5);
	const auto * victim = addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(7, 5), 1);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), center.cloneInDirection(BattleHex::TOP_LEFT), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), center, 30);

	const auto attack = evaluateMelee(ours, victim, center);

	ASSERT_TRUE(attack.defenderDead);
	EXPECT_EQ(attack.positionRiskReduce, 0);
}

TEST_F(BattleEvaluatorTest, WarMachineBehindIsNoRisk)
{
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:ballista"), BattleHex(9, 5), 1);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);

	EXPECT_EQ(evaluateMelee(ours, enemy, ours->getPosition()).positionRiskReduce, 0);
}

TEST_F(BattleEvaluatorTest, ReturningUnitRisksOnlyTheHexItEndsOn)
{
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 20);
	const auto * harpies = addStack(BattleSide::DEFENDER, creatureByName("core:harpy"), BattleHex(12, 5), 30);

	EXPECT_EQ(evaluateMelee(harpies, enemy, BattleHex(8, 5)).positionRiskReduce, 0);
}

TEST_F(BattleEvaluatorTest, RiskOfTheHexDoesNotLookLikeARetaliation)
{
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:vampireLord"), BattleHex(8, 5), 10);
	ASSERT_TRUE(ours->hasBonusOfType(BonusType::BLOCKS_RETALIATION));

	const auto attack = evaluateMelee(ours, enemy, ours->getPosition());

	EXPECT_EQ(attack.attackerDamageReduce, 0);
	EXPECT_GT(attack.positionRiskReduce, 0);
}

TEST_F(BattleEvaluatorTest, AdjacentShooterThreatensOnlyWithItsMeleeDamage)
{
	const BattleHex strikeFrom(8, 5);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(9, 5), 50);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 100);
	// the value of a creature depends on the board, so the risks are compared as a share of it
	const float blockedAlready = evaluateMelee(ours, enemy, strikeFrom).positionRiskReduce / damageCache.getOriginalValue(ours);

	// away from the archers they could shoot before this move, but not once the unit stands next to them
	ours->setPosition(BattleHex(12, 8));
	damageCache = DamageCache();

	const auto fromAfar = evaluateMelee(ours, enemy, strikeFrom).positionRiskReduce;

	EXPECT_NEAR(fromAfar / damageCache.getOriginalValue(ours), blockedAlready, 0.001);
}

TEST_F(BattleEvaluatorTest, BlockingAShooterIsWorthTheSameFromEitherSide)
{
	const BattleHex strikeFrom(8, 5);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), strikeFrom.cloneInDirection(BattleHex::TOP_LEFT), 20);
	auto * archers = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(7, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 30);
	const auto inFront = evaluateMelee(ours, enemy, strikeFrom).shootersBlockedDmg;
	ASSERT_GT(inFront, 0);

	archers->setPosition(BattleHex(9, 5));
	damageCache = DamageCache();

	EXPECT_EQ(evaluateMelee(ours, enemy, strikeFrom).shootersBlockedDmg, inFront);
}

TEST_F(BattleEvaluatorTest, LeavingAnEnemyBehindCostsItsFreeStrike)
{
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 30);
	const BattleHex strikeFrom(6, 5);
	const auto free = evaluateMelee(ours, target, strikeFrom);
	ASSERT_EQ(free.opportunityDamageReduce, 0);

	const auto * guard = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(11, 5), 20);
	damageCache = DamageCache();

	const auto attack = evaluateMelee(ours, target, strikeFrom);

	EXPECT_GT(attack.opportunityDamageReduce, 0);
	EXPECT_EQ(attack.opportunityStrikers, std::vector<uint32_t>{guard->unitId()});
	EXPECT_LT(attack.attackerState->getAvailableHealth(), free.attackerState->getAvailableHealth());
	ASSERT_FALSE(attack.affectedUnits.empty());
	ASSERT_FALSE(free.affectedUnits.empty());
	EXPECT_GT(attack.affectedUnits[0]->getAvailableHealth(), free.affectedUnits[0]->getAvailableHealth())
		<< "the attack is weaker after the free strike";
}

TEST_F(BattleEvaluatorTest, FreeStrikeUsesUpTheRetaliationInTheExchange)
{
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 30);
	const auto * guard = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(11, 5), 20);
	const auto attack = evaluateMelee(ours, target, BattleHex(6, 5));
	ASSERT_TRUE(hypotheticalBattle->getForUpdate(guard->unitId())->ableToRetaliate());

	BattleExchangeVariant exchange;
	exchange.trackAttack(attack, hypotheticalBattle, damageCache);

	EXPECT_FALSE(hypotheticalBattle->getForUpdate(guard->unitId())->ableToRetaliate());
}

TEST_F(BattleEvaluatorTest, BindingStrikeLeavesNoAttack)
{
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 100);
	addStack(BattleSide::ATTACKER, creatureByName("core:dendroidGuard"), BattleHex(11, 5), 1);

	const auto attack = evaluateMelee(ours, target, BattleHex(6, 5));

	EXPECT_GT(attack.opportunityDamageReduce, 0);
	EXPECT_EQ(attack.defenderDamageReduce, 0);
	EXPECT_EQ(attack.attackerState->getPosition(), ours->getPosition());
}

TEST_F(BattleEvaluatorTest, MoveStoppedByTheStrikeIsNoCandidate)
{
	const auto * far = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(5, 5), 50);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 100);
	const auto * dendroid = addStack(BattleSide::ATTACKER, creatureByName("core:dendroidGuard"), BattleHex(11, 5), 20);
	evaluateAsDefender();

	PotentialTargets targets(ours, damageCache, hypotheticalBattle);

	ASSERT_FALSE(targets.possibleAttacks.empty());
	for(const auto & attack : targets.possibleAttacks)
		EXPECT_EQ(attack.attack.defender->unitId(), dendroid->unitId());
	ASSERT_EQ(targets.unreachableEnemies.size(), 1);
	EXPECT_EQ(targets.unreachableEnemies.front()->unitId(), far->unitId());

	BattleExchangeEvaluator exchange(callback->getBattle(BattleID(0)), gameHandler, 1.0f, 2);
	EXPECT_TRUE(exchange.findMoveTowardsUnreachable(ours, targets, damageCache, hypotheticalBattle).positions.empty());
}

TEST_F(BattleEvaluatorTest, UnitKilledByTheFreeStrikeBlocksNoShooter)
{
	const BattleHex strikeFrom(6, 5);
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), strikeFrom.cloneInDirection(BattleHex::TOP_RIGHT), 100);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(10, 5), 400);
	ASSERT_GT(evaluateMelee(ours, target, strikeFrom).shootersBlockedDmg, 0);

	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(11, 5), 100);
	damageCache = DamageCache();

	const auto attack = evaluateMelee(ours, target, strikeFrom);

	EXPECT_FALSE(attack.attackerState->alive());
	EXPECT_EQ(attack.shootersBlockedDmg, 0);
}

TEST_F(BattleEvaluatorTest, UnitKilledByTheRetaliationBlocksNoShooter)
{
	const BattleHex strikeFrom(6, 5);
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), strikeFrom.cloneInDirection(BattleHex::TOP_RIGHT), 100);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(10, 5), 1);

	const auto attack = evaluateMelee(ours, target, strikeFrom);

	EXPECT_FALSE(attack.attackerState->alive());
	EXPECT_EQ(attack.shootersBlockedDmg, 0);
}

TEST_F(BattleEvaluatorTest, AttackerKilledBySimulatedSpellBlocksNoShooter)
{
	const BattleHex strikeFrom(6, 5);
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), strikeFrom.cloneInDirection(BattleHex::TOP_RIGHT), 100);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 10);
	evaluateAsDefender();

	// as BattleEvaluator leaves the unit after simulating a spell that kills it
	auto unit = hypotheticalBattle->getForUpdate(ours->unitId());
	int64_t damage = unit->getAvailableHealth();
	unit->damage(damage);

	const auto attack = AttackPossibility::evaluate(BattleAttackInfo(unit.get(), target, 0, false), strikeFrom, damageCache, hypotheticalBattle);

	EXPECT_EQ(attack.shootersBlockedDmg, 0);
}

TEST_F(BattleEvaluatorTest, HitsItsBlockerRatherThanWalkAwayIntoItsStrike)
{
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:dwarf"), BattleHex(161), 4);
	const auto * blocker = addStack(BattleSide::ATTACKER, creatureByName("core:goblin"), BattleHex(160), 18);
	addStack(BattleSide::ATTACKER, creatureByName("core:griffin"), BattleHex(93), 43);
	addStack(BattleSide::ATTACKER, creatureByName("core:harpy"), BattleHex(184), 15);
	// a unit that has not waited would wait instead of moving
	ours->setTurnStatus(battle::UnitTurnStatus::WAITING);
	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, ours,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	const auto action = evaluator.selectStackAction(ours);

	ASSERT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
	EXPECT_EQ(action.getTarget(callback->getBattle(BattleID(0)).get()).back().hexValue, blocker->getPosition());
}

TEST_F(BattleEvaluatorTest, OnlyQuickCombatOfAHumanWalksPastItsBlocker)
{
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:dwarf"), BattleHex(161), 4);
	const auto * blocker = addStack(BattleSide::ATTACKER, creatureByName("core:goblin"), BattleHex(160), 18);
	addStack(BattleSide::ATTACKER, creatureByName("core:griffin"), BattleHex(93), 43);
	addStack(BattleSide::ATTACKER, creatureByName("core:harpy"), BattleHex(184), 15);
	// a unit that has not waited would wait instead of moving
	ours->setTurnStatus(battle::UnitTurnStatus::WAITING);
	battle()->activeStack = ours->unitId();

	const auto hitsTheBlocker = [&]
	{
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, ours, defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		const auto action = evaluator.selectStackAction(ours);

		return action.actionType == BattleActionID::MELEE_ATTACK
			&& action.getTarget(callback->getBattle(BattleID(0)).get()).back().hexValue == blocker->getPosition();
	};

	playedByHuman(attackerSideHero);
	EXPECT_TRUE(hitsTheBlocker());

	playedByHuman(defenderSideHero);
	EXPECT_FALSE(hitsTheBlocker());
}

TEST_F(BattleEvaluatorTest, QuickCombatOfAHumanScoresAnAttackWithoutStrikesAndTheRiskOfTheHex)
{
	const auto scored = [&](const CStack * ours, const CStack * enemy, BattleHex from)
	{
		damageCache = DamageCache();
		evaluateAsDefender();
		// the constructor marks the cache it is given
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, ours,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		return AttackPossibility::evaluate(BattleAttackInfo(ours, enemy, 0, false), from, damageCache, hypotheticalBattle);
	};

	playedByHuman(attackerSideHero);

	for(const bool forHuman : {false, true})
	{
		if(forHuman)
			playedByHuman(defenderSideHero);

		// the guard next to our unit strikes it as it leaves
		battle()->stacks.clear();
		const auto * far = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
		const auto * leaving = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 30);
		addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(11, 5), 20);
		EXPECT_EQ(scored(leaving, far, BattleHex(6, 5)).opportunityDamageReduce == 0, forHuman);

		// our unit ends the turn between two enemies
		battle()->stacks.clear();
		const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 20);
		const auto * flanked = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);
		addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 20);
		EXPECT_EQ(scored(flanked, enemy, flanked->getPosition()).positionRiskReduce == 0, forHuman);
		EXPECT_EQ(AttackPossibility::riskOfStaying(flanked, damageCache, hypotheticalBattle) == 0, forHuman);

		// the retaliation kills our unit next to the archers
		battle()->stacks.clear();
		const BattleHex strikeFrom(6, 5);
		const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
		addStack(BattleSide::ATTACKER, creatureByName("core:archer"), strikeFrom.cloneInDirection(BattleHex::TOP_RIGHT), 100);
		const auto * doomed = addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(10, 5), 1);
		EXPECT_EQ(scored(doomed, target, strikeFrom).shootersBlockedDmg > 0, forHuman);
	}
}

/// What a waited Behemoth does with the enemy far out of its reach
class BattleEvaluatorApproachTest : public BattleEvaluatorTest
{
public:
	BattleActionID actionOfWaitedBehemoth(const std::shared_ptr<Bonus> & ability = nullptr)
	{
		auto * behemoth = addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(14, 5), 3);
		if(ability)
			behemoth->addNewBonus(std::make_shared<Bonus>(*ability));
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 20);
		behemoth->setTurnStatus(battle::UnitTurnStatus::WAITING);
		evaluateAsDefender();
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, behemoth,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

		return evaluator.selectStackAction(behemoth).actionType;
	}

	/// The hero of the enemy can cast the spell again and has cast it once
	void enemyHeroHasCast(SpellID spell, int spellPower)
	{
		attackerSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, spellPower, ChangeValueMode::ABSOLUTE);
		attackerSideHero->mana = 100;
		battle()->getSide(BattleSide::ATTACKER).usedSpellsHistory.push_back(spell);
		battle()->getSide(BattleSide::ATTACKER).mage.damageCastThisRound = spell.toSpell()->isDamage();
	}
};

TEST_F(BattleEvaluatorApproachTest, HoldsWhileItsSideShootsAnEnemyThatCannot)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 30);

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::DEFEND);
}

TEST_F(BattleEvaluatorApproachTest, AdvancesWithoutShootersOfItsOwn)
{
	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorApproachTest, AdvancesOnAnEnemyThatShoots)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(1, 8), 20);

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorApproachTest, AdvancesWhileItsShooterCannotAct)
{
	auto * elf = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 30);
	elf->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::NOT_ACTIVE, BonusSource::OTHER, 0, BonusSourceID()));

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorApproachTest, AdvancesWhileItsShooterFiresForTheEnemy)
{
	hypnotize(addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 30));

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorApproachTest, AdvancesWhenTheEnemySpellTakesMoreThanItsShotsDo)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 1);
	enemyHeroHasCast(SpellID::ICE_BOLT, 20);

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorApproachTest, HoldsWhenItsShotsTakeMoreThanTheEnemySpell)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 30);
	enemyHeroHasCast(SpellID::ICE_BOLT, 1);

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::DEFEND);
}

TEST_F(BattleEvaluatorApproachTest, CountsTheSpellInFullRightAfterItsCast)
{
	// at half strength, as a second cast of this round would be, the shots of the elves take more
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 20);
	enemyHeroHasCast(SpellID::ICE_BOLT, 1);

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::MOVE);
}

TEST_F(BattleEvaluatorApproachTest, HoldsWhenItsArmyIsImmuneToTheEnemySpell)
{
	auto * elf = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 1);
	enemyHeroHasCast(SpellID::ICE_BOLT, 20);
	const auto immunity = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_IMMUNITY,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::ICE_BOLT)));
	elf->addNewBonus(immunity);

	// the Behemoth can still be hit, so both have to be immune
	EXPECT_EQ(actionOfWaitedBehemoth(immunity), BattleActionID::DEFEND);
}

TEST_F(BattleEvaluatorApproachTest, HoldsWhenItsArmyTakesNoDamageFromTheEnemySpell)
{
	auto * elf = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 1);
	enemyHeroHasCast(SpellID::ICE_BOLT, 20);
	const auto protection = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_DAMAGE_REDUCTION,
		BonusSource::CREATURE_ABILITY, 100, BonusSourceID(), BonusSubtypeID(SpellSchool::ANY));
	elf->addNewBonus(protection);

	EXPECT_EQ(actionOfWaitedBehemoth(protection), BattleActionID::DEFEND);
}

TEST_F(BattleEvaluatorApproachTest, HoldsWhileTheEnemyHeroHasCastNoDamageSpell)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(14, 8), 1);
	enemyHeroHasCast(SpellID::SLOW, 20);

	EXPECT_EQ(actionOfWaitedBehemoth(), BattleActionID::DEFEND);
}

TEST_F(BattleEvaluatorTest, ShootingProvokesNoFreeStrike)
{
	const auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(5, 5), 20);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(10, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(11, 5), 20);

	evaluateAsDefender();
	const auto shot = AttackPossibility::evaluate(BattleAttackInfo(ours, target, 0, true), BattleHex(8, 5), damageCache, hypotheticalBattle);

	EXPECT_EQ(shot.opportunityDamageReduce, 0);
}

TEST_F(BattleEvaluatorTest, CachedDamageCarriesNoPositionBonus)
{
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);
	const auto * behind = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 20);

	BattleAttackInfo plain(behind, ours, 0, false);
	plain.retaliation = true;
	const auto estimate = battle()->battleEstimateDamage(plain).damage;
	ASSERT_LT(estimate.min, battle()->battleEstimateDamage(BattleAttackInfo(behind, ours, 0, false)).damage.min);

	evaluateAsDefender();

	EXPECT_NEAR(damageCache.getDamage(behind, ours, hypotheticalBattle), (estimate.min + estimate.max) / 2, 1);
}

/// Drives the whole hero-spell decision of BattleAI and reports what it chose to cast. Spells are
/// the one part of the AI that is blind to plain damage numbers, so a scenario grants exactly one
/// spell and asks whether the AI found it worth casting at all.
class BattleEvaluatorSpellTest : public BattleEvaluatorTest
{
public:
	/// Captures the decision instead of sending it to a server, which tests do not run
	class DecisionRecorder : public CBattleCallback
	{
	public:
		using CBattleCallback::CBattleCallback;

		std::optional<BattleAction> spellAction;

		void battleMakeSpellAction(const BattleID &, const BattleAction & action) override
		{
			spellAction = action;
		}
	};

	/// Lets our hero - the one defending - cast the given spell, and nothing else
	void teachDefender(SpellID spell, int spellPower = 10)
	{
		giveArtifact(defenderSideHero, ArtifactID::SPELLBOOK, ArtifactPosition::SPELLBOOK);
		defenderSideHero->addSpellToSpellbook(spell);
		defenderSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, spellPower, ChangeValueMode::ABSOLUTE);
		defenderSideHero->setPrimarySkill(PrimarySkill::KNOWLEDGE, spellPower, ChangeValueMode::ABSOLUTE);
		defenderSideHero->mana = 9999;
	}

	/// Runs one turn of our stack exactly as BattleAI would: pick the best action first, so that a
	/// spell is only cast when it beats what the stack could do on its own, then offer the spell
	bool canBreachWalls = false;

	std::optional<BattleAction> decideSpell(const CStack * activeStack)
	{
		const auto side = activeStack->unitSide();
		const auto owner = (side == BattleSide::DEFENDER ? defenderSideHero : attackerSideHero)->getOwner();
		auto recorder = std::make_shared<DecisionRecorder>(owner, nullptr);
		recorder->onBattleStarted(battle());

		BattleEvaluator evaluator(gameHandler, recorder, activeStack, owner, BattleID(0), side, 1.0f, 2);

		evaluator.selectStackAction(activeStack);
		evaluator.attemptCastingSpell(activeStack);
		canBreachWalls = evaluator.canBreachWalls();

		return recorder->spellAction;
	}

	/// The unit a recorded spell action was aimed at
	const CStack * targetOf(const BattleAction & action) const
	{
		if(action.target.empty())
			return nullptr;

		return battle()->battleGetStackByPos(action.target.front().hexValue, true);
	}
};

/// A siege with a hero in the town, who casts for the defenders
class BattleEvaluatorDefendedSiegeTest : public BattleEvaluatorSpellTest
{
public:
	void SetUp() override
	{
		BattleTestFixture::SetUp();
		startGame();

		// BattleStart moves the defending hero's bonus node from townAndVis to the town, so the hero has to be in the town
		const auto * town = findFirst<CGTownInstance>();
		ChangeObjPos toTown;
		toTown.objid = defenderSideHero->id;
		toTown.nPos = town->visitablePos();
		toTown.initiator = defenderSideHero->getOwner();
		gameHandler->sendAndApply(toTown);

		SetHeroesInTown inGarrison;
		inGarrison.tid = town->id;
		inGarrison.garrison = defenderSideHero->id;
		gameHandler->sendAndApply(inGarrison);

		setupBattle({attackerSideHero, defenderSideHero}, {attackerSideHero, defenderSideHero}, town, ETerrainId::SAND);
		battle()->stacks.clear();
		useComputerPlayers();
	}
};

// attacking the pikemen from outside the walls scores high, but the unit does not make that attack
TEST_F(BattleEvaluatorDefendedSiegeTest, AKeptDefenderCastsNothingUselessForAnAttackItDoesNotMake)
{
	teachDefender(SpellID(spellByName("core:protectAir")));
	auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(12, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 100);
	battle()->activeStack = swordsmen->unitId();

	EXPECT_FALSE(decideSpell(swordsmen).has_value());

	// the hero does cast here
	defenderSideHero->addSpellToSpellbook(SpellID(SpellID::MAGIC_ARROW));
	const auto arrow = decideSpell(swordsmen);
	ASSERT_TRUE(arrow.has_value());
	EXPECT_EQ(arrow->spell, SpellID(SpellID::MAGIC_ARROW));
}

// the risk of the hex counts against a cast only when the unit has an attack to make instead
TEST_F(BattleEvaluatorDefendedSiegeTest, AKeptCasterWithNoAttackCastsAlsoNextToAStrongEnemy)
{
	battle()->setWallState(EWallPart::KEEP, EWallState::INTACT);
	auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(6, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 1000);
	swordsmen->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELLCASTER, BonusSource::OTHER, 0,
		BonusSourceID(), BonusSubtypeID(SpellID(SpellID::MAGIC_ARROW))));
	swordsmen->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CASTS, BonusSource::OTHER, 1, BonusSourceID()));
	swordsmen->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CREATURE_SPELL_POWER, BonusSource::OTHER, 20, BonusSourceID()));
	battle()->activeStack = swordsmen->unitId();
	evaluateAsDefender();

	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, swordsmen,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(swordsmen).actionType, BattleActionID::UNIT_SPELL);
}

TEST_F(BattleEvaluatorSpellTest, SlowsTheEnemyItIsAlreadyStandingNextTo)
{
	teachDefender(SpellID::SLOW);

	// adjacent, so that attacking is a live option and the spell has to be worth more than it.
	// A fast enemy has the most to lose from being slowed, and loses no health by it
	auto * cavalier = addStack(BattleSide::ATTACKER, creatureByName("core:cavalier"), BattleHex(7, 5), 20);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);

	auto action = decideSpell(ours);

	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::SLOW));
	EXPECT_EQ(targetOf(*action), cavalier);
}

TEST_F(BattleEvaluatorSpellTest, HastensOwnUnitAlthoughItAddsNoDamage)
{
	teachDefender(SpellID::HASTE);

	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	// slow enough that the walk across the field costs it a real share of the battle
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:zombie"), BattleHex(15, 5), 40);

	auto action = decideSpell(ours);

	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::HASTE));
	EXPECT_EQ(targetOf(*action), ours);
}

TEST_F(BattleEvaluatorSpellTest, SlowsTheEnemyThatIsWorthMore)
{
	teachDefender(SpellID::SLOW);

	auto * angels = addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(1, 3), 10);
	addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(1, 7), 10);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 5), 30);

	auto action = decideSpell(ours);

	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(targetOf(*action), angels);
}

TEST_F(BattleEvaluatorSpellTest, PrefersRestoringManyCreaturesToDamageSpell)
{
	teachDefender(SpellID::RESURRECTION);
	defenderSideHero->setSecSkillLevel(SecondarySkill::EARTH_MAGIC, 2, ChangeValueMode::ABSOLUTE);
	defenderSideHero->addSpellToSpellbook(SpellID(SpellID::MAGIC_ARROW));

	addStack(BattleSide::ATTACKER, creatureByName("core:griffin"), BattleHex(7, 5), 15);
	const auto * active = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 40);
	auto * wounded = addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(14, 5), 300);
	// a single survivor must not cap the value of restoring the rest, or Magic Arrow would look better
	int64_t damage = wounded->getAvailableHealth() - wounded->getMaxHealth();
	wounded->damage(damage);
	ASSERT_EQ(wounded->getCount(), 1);

	auto action = decideSpell(active);

	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::RESURRECTION));
	EXPECT_EQ(targetOf(*action), wounded);
}

TEST_F(BattleEvaluatorSpellTest, DeclinesUselessSpellWhenStackCannotAct)
{
	teachDefender(SpellID::PROTECTION_FROM_AIR);

	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 5), 30);
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BIND_EFFECT, BonusSource::OTHER, 0, BonusSourceID()));
	ASSERT_EQ(ours->getMovementRange(), 0);

	auto action = decideSpell(ours);

	EXPECT_FALSE(action.has_value());
}

TEST_F(BattleEvaluatorSpellTest, PrefersCheaperSpellForAnEquivalentFinishingKill)
{
	teachDefender(SpellID::IMPLOSION, 18);
	defenderSideHero->addSpellToSpellbook(SpellID(SpellID::FIREBALL));
	defenderSideHero->setSecSkillLevel(SecondarySkill::FIRE_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	defenderSideHero->setSecSkillLevel(SecondarySkill::EARTH_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	addStack(BattleSide::ATTACKER, creatureByName("core:zealot"), BattleHex(1, 2), 3);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:devil"), BattleHex(6, 2), 1);
	int64_t damage = ours->getAvailableHealth() - 39;
	ours->damage(damage);

	auto action = decideSpell(ours);
	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::FIREBALL));
}

/// A waited Behemoth of ours holds back for the pikemen, as our elves shoot them. Haste is all the hero knows
class BattleEvaluatorHeldUnitTest : public BattleEvaluatorSpellTest
{
public:
	std::optional<BattleAction> decideWithBehemothAt(BattleHex position)
	{
		teachDefender(SpellID::HASTE);
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 20);
		auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 9), 30);
		elves->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_IMMUNITY,
			BonusSource::OTHER, 1, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::HASTE))));
		behemoth = addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), position, 3);
		behemoth->setTurnStatus(battle::UnitTurnStatus::WAITING);

		return decideSpell(behemoth);
	}

	CStack * behemoth = nullptr;
};

TEST_F(BattleEvaluatorHeldUnitTest, IsNotHastened)
{
	EXPECT_FALSE(decideWithBehemothAt(BattleHex(14, 5)).has_value());

	playedByHuman(defenderSideHero);
	EXPECT_TRUE(decideSpell(behemoth).has_value());
}

// speed 6 is one walk short of the pikemen, haste makes it an attack of this turn
TEST_F(BattleEvaluatorHeldUnitTest, IsHastenedIntoReachOfTheEnemy)
{
	const auto action = decideWithBehemothAt(BattleHex(10, 5));

	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(targetOf(*action), behemoth);
}

/// Two more walking enemies reach the hex of the strike, so our swordsmen wait. Haste is all the hero knows
class BattleEvaluatorRefusedChargeTest : public BattleEvaluatorSpellTest
{
public:
	std::optional<BattleAction> decide(int position, bool elvesActive, SpellID known = SpellID::HASTE)
	{
		teachDefender(known);
		auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 9), 30);
		elves->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELL_IMMUNITY,
			BonusSource::OTHER, 1, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::HASTE))));
		const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(position, 5), 100);
		for(BattleHex hex : {BattleHex(7, 5), BattleHex(6, 3), BattleHex(6, 7)})
			addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), hex, 200);

		return decideSpell(elvesActive ? elves : swordsmen);
	}
};

TEST_F(BattleEvaluatorRefusedChargeTest, DoesNotHastenTheUnitWhichRefuses)
{
	EXPECT_FALSE(decide(12, false).has_value());
}

// from here the pikemen are out of reach until the unit is hastened, and then the charge is still refused
TEST_F(BattleEvaluatorRefusedChargeTest, DoesNotHastenIntoAChargeWhichWouldBeRefused)
{
	EXPECT_FALSE(decide(14, false).has_value());
}

TEST_F(BattleEvaluatorRefusedChargeTest, DoesNotHastenItWhileAnotherUnitIsActive)
{
	EXPECT_FALSE(decide(12, true).has_value());
}

// with one of the two other stacks blinded the charge is made, blinding its target would leave the unit waiting
TEST_F(BattleEvaluatorRefusedChargeTest, BlindsAnEnemyWhichKeepsTheUnitFromCharging)
{
	const auto action = decide(12, false, SpellID::BLIND);

	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::BLIND));
	const BattleHex blinded = action->target.at(0).hexValue;
	EXPECT_TRUE(blinded == BattleHex(6, 3) || blinded == BattleHex(6, 7)) << blinded.toInt();
}

/// Attacker of a town whose catapult is already gone
class BattleEvaluatorSiegeTest : public BattleEvaluatorSpellTest
{
public:
	void SetUp() override
	{
		BattleTestFixture::SetUp();
		startGame();
		startSiege();
		battle()->stacks.clear();
		useComputerPlayers();
		teachSpell(attackerSideHero, SpellID::EARTHQUAKE);
	}

	BattleAction actionOfDefender(const CStack * stack)
	{
		battle()->activeStack = stack->unitId();
		evaluateAsDefender();
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, stack,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		return evaluator.selectStackAction(stack);
	}
};

TEST_F(BattleEvaluatorSiegeTest, BreachesIntactWallsForWalkingUnits)
{
	auto * ours = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(3, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(14, 5), 20);

	auto action = decideSpell(ours);
	EXPECT_TRUE(canBreachWalls);
	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::EARTHQUAKE));
}

TEST_F(BattleEvaluatorSiegeTest, IgnoresWallsThatAlreadyHaveBreach)
{
	auto * ours = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(3, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(14, 5), 20);
	battle()->setWallState(EWallPart::BOTTOM_WALL, EWallState::DESTROYED);

	auto action = decideSpell(ours);
	EXPECT_FALSE(canBreachWalls);
	EXPECT_FALSE(action.has_value() && action->spell == SpellID(SpellID::EARTHQUAKE));
}

TEST_F(BattleEvaluatorSiegeTest, CannotBreachWallsUnderSpellLevelLimit)
{
	auto * ours = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(3, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(14, 5), 20);
	// Recanter's Cloak forbids Earthquake, a level 3 spell
	attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::BLOCK_MAGIC_ABOVE, BonusSource::OTHER, 2, BonusSourceID()));

	decideSpell(ours);
	EXPECT_FALSE(canBreachWalls);
}

TEST_F(BattleEvaluatorTest, HitsItsBlockerRatherThanDieLeavingIt)
{
	// ten die almost to the last one on the way to the archers, thirty would lose more than they take from the pikemen
	for(const auto & [farCreature, count] : {std::pair{"core:archer", 10}, std::pair{"core:pikeman", 30}})
	{
		battle()->stacks.clear();
		damageCache = DamageCache();
		addStack(BattleSide::ATTACKER, creatureByName(farCreature), BattleHex(5, 5), 40);
		const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), count);
		const auto * guard = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(11, 5), 40);
		evaluateAsDefender();

		PotentialTargets targets(ours, damageCache, hypotheticalBattle);

		ASSERT_FALSE(targets.possibleAttacks.empty());
		for(const auto & attack : targets.possibleAttacks)
			EXPECT_EQ(attack.attack.defender->unitId(), guard->unitId()) << count << " swordsmen";
	}
}

TEST_F(BattleEvaluatorTest, LeavesItsBlockerWhenThatPaysDespiteTheFreeStrike)
{
	const auto * far = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(5, 5), 100);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 100);
	const auto * guard = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(11, 5), 1);
	evaluateAsDefender();

	PotentialTargets targets(ours, damageCache, hypotheticalBattle);

	ASSERT_FALSE(targets.possibleAttacks.empty());
	EXPECT_EQ(targets.bestAction().attack.defender->unitId(), far->unitId());
	EXPECT_EQ(targets.bestAction().opportunityStrikers, std::vector<uint32_t>{guard->unitId()});
}

TEST_F(BattleEvaluatorSiegeTest, AttackFromOutsideTheWallsDoesNotReplaceTheOnesFromInside)
{
	// the fort of the fixture has no tower of its own
	battle()->setWallState(EWallPart::KEEP, EWallState::INTACT);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(9, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(8, 5), 100);
	const auto * inside = addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(13, 5), 1);
	evaluateAsDefender();

	PotentialTargets targets(ours, damageCache, hypotheticalBattle);

	EXPECT_TRUE(vstd::contains_if(targets.possibleAttacks, [&](const AttackPossibility & ap)
	{
		return ap.attack.defender->unitId() == inside->unitId() && ap.opportunityDamageReduce > 0
			&& hypotheticalBattle->battleIsInsideWalls(ap.from);
	}));
}

TEST_F(BattleEvaluatorSiegeTest, HitsFromWhereItIsFreeToWhenNoTowerHoldsItInside)
{
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(76), 31);
	addStack(BattleSide::ATTACKER, creatureByName("core:harpy"), BattleHex(75), 24);
	addStack(BattleSide::ATTACKER, creatureByName("core:zealot"), BattleHex(73), 36);
	evaluateAsDefender();

	PotentialTargets targets(ours, damageCache, hypotheticalBattle);

	const auto provokes = [](const AttackPossibility & ap) { return ap.opportunityDamageReduce > 0; };
	const auto free = std::ranges::find_if_not(targets.possibleAttacks, provokes);
	ASSERT_NE(free, targets.possibleAttacks.end());
	ASSERT_FALSE(hypotheticalBattle->battleIsInsideWalls(free->from));
	for(const auto & attack : targets.possibleAttacks)
		EXPECT_TRUE(!provokes(attack) || attack.damageDiff() > free->damageDiff()) << "from " << attack.from.toInt();
}

TEST_F(BattleEvaluatorSiegeTest, BlockedShooterMayHitItsBlockerOutsideTheWalls)
{
	battle()->setWallState(EWallPart::KEEP, EWallState::INTACT);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:monk"), BattleHex(145), 8);
	addStack(BattleSide::ATTACKER, creatureByName("core:harpy"), BattleHex(163), 27);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(175), 8);
	addStack(BattleSide::ATTACKER, creatureByName("core:goblin"), BattleHex(78), 44);
	addStack(BattleSide::DEFENDER, creatureByName("core:goblin"), BattleHex(98), 72);
	evaluateAsDefender();

	PotentialTargets targets(ours, damageCache, hypotheticalBattle);

	const auto provokes = [](const AttackPossibility & ap) { return ap.opportunityDamageReduce > 0; };
	const auto free = std::ranges::find_if_not(targets.possibleAttacks, provokes);
	ASSERT_NE(free, targets.possibleAttacks.end());
	ASSERT_FALSE(hypotheticalBattle->battleIsInsideWalls(free->from));
	for(const auto & attack : targets.possibleAttacks)
		EXPECT_TRUE(!provokes(attack) || attack.damageDiff() > free->damageDiff()) << "from " << attack.from.toInt();
}

TEST_F(BattleEvaluatorSiegeTest, BlockedShooterHitsItsBlockerInsteadOfWithdrawingIntoItsStrike)
{
	battle()->setWallState(EWallPart::KEEP, EWallState::INTACT);
	battle()->setWallState(EWallPart::BELOW_GATE, EWallState::DESTROYED);
	battle()->setWallState(EWallPart::OVER_GATE, EWallState::DESTROYED);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:monk"), BattleHex(144), 49);
	const auto * blocker = addStack(BattleSide::ATTACKER, creatureByName("core:dwarf"), BattleHex(145), 46);
	addStack(BattleSide::ATTACKER, creatureByName("core:goblin"), BattleHex(175), 45);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(47), 60);
	// a unit that has not waited would wait instead of moving
	ours->setTurnStatus(battle::UnitTurnStatus::WAITING);
	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, ours,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	const auto action = evaluator.selectStackAction(ours);

	ASSERT_EQ(action.actionType, BattleActionID::MELEE_ATTACK);
	EXPECT_EQ(action.getTarget(callback->getBattle(BattleID(0)).get()).back().hexValue, blocker->getPosition());
}

TEST_F(BattleEvaluatorSiegeTest, ComputerDefendersDoNotLeaveStandingWallsToStrike)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(12, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 100);

	EXPECT_EQ(actionOfDefender(swordsmen).actionType, BattleActionID::WAIT);

	// no walls left to hold
	const auto setWalls = [this](EWallState state)
	{
		for(auto part : {EWallPart::BOTTOM_WALL, EWallPart::BELOW_GATE, EWallPart::OVER_GATE, EWallPart::UPPER_WALL, EWallPart::GATE})
			battle()->setWallState(part, state);
	};
	setWalls(EWallState::DESTROYED);
	EXPECT_EQ(actionOfDefender(swordsmen).actionType, BattleActionID::MELEE_ATTACK);
	setWalls(EWallState::INTACT);

	// quick combat of a human player charges out of a fort without towers
	playedByHuman(defenderSideHero);
	EXPECT_EQ(actionOfDefender(swordsmen).actionType, BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorSiegeTest, ComputerDefendersWalkOutOfAFortOnlyAgainstShooters)
{
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(2, 5), 100);
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(1, 1), 20);
	ASSERT_TRUE(act(BattleAction::makeWait(swordsmen)));

	const auto endsInsideWalls = [&]
	{
		const auto action = actionOfDefender(swordsmen);
		EXPECT_EQ(action.actionType, BattleActionID::MOVE);
		return battle()->battleIsInsideWalls(action.getTarget(battle()).at(0).hexValue);
	};

	EXPECT_TRUE(endsInsideWalls());

	// the walking units are now little more than half of the army
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(1, 9), 30);
	EXPECT_FALSE(endsInsideWalls());

	// blocked shooters still do not have to walk in
	addStack(BattleSide::DEFENDER, creatureByName("core:griffin"), BattleHex(2, 1), 20);
	addStack(BattleSide::DEFENDER, creatureByName("core:griffin"), BattleHex(2, 9), 20);
	EXPECT_FALSE(endsInsideWalls());
}

TEST_F(BattleEvaluatorTest, CastsASecondSpellBeforeTheSameUnit)
{
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, BonusSource::OTHER, 1, BonusSourceID()));
	auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 50);
	beginCombat();

	ActionRecordingClient client;
	auto battleCallback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
	battleCallback->onBattleStarted(battle());
	CBattleAI battleAI;
	battleAI.initBattleInterface(gameHandler, battleCallback);
	battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

	for(int i = 0; i < 2; ++i)
	{
		ASSERT_EQ(battle()->activeStack, pikemen->unitId());
		battleAI.activeStack(BattleID(0), pikemen);
		ASSERT_EQ(client.actions.size(), i + 1u);
		ASSERT_EQ(client.actions.back().actionType, BattleActionID::HERO_SPELL) << "cast " << i + 1;
		ASSERT_TRUE(act(client.actions.back()));
	}

	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 3u);
	EXPECT_NE(client.actions.back().actionType, BattleActionID::HERO_SPELL);
}

TEST_F(BattleEvaluatorTest, ChargesForAHumanPlayerWhereSeveralWalkingEnemiesCanReach)
{
	gameState()->getStartInfo()->playerInfos[defenderSideHero->getOwner()].connectedPlayerIDs.insert(PlayerConnectionID(1));
	addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	const auto * swordsmen = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(12, 5), 100);
	for(BattleHex hex : {BattleHex(7, 5), BattleHex(6, 3), BattleHex(6, 7)})
		addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), hex, 200);

	evaluateAsDefender();
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, swordsmen,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(swordsmen).actionType, BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorTest, CastsOneSpellBeforeAUnitForAHumanPlayer)
{
	gameState()->getStartInfo()->playerInfos[attackerSideHero->getOwner()].connectedPlayerIDs.insert(PlayerConnectionID(1));
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	attackerSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::HERO_SPELL_CASTS_PER_COMBAT_TURN, BonusSource::OTHER, 1, BonusSourceID()));
	auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 50);
	beginCombat();

	ActionRecordingClient client;
	auto battleCallback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
	battleCallback->onBattleStarted(battle());
	CBattleAI battleAI;
	battleAI.initBattleInterface(gameHandler, battleCallback);
	battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

	ASSERT_EQ(battle()->activeStack, pikemen->unitId());
	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 1u);
	ASSERT_EQ(client.actions.back().actionType, BattleActionID::HERO_SPELL);
	ASSERT_TRUE(act(client.actions.back()));

	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 2u);
	EXPECT_NE(client.actions.back().actionType, BattleActionID::HERO_SPELL);
}

TEST_F(BattleEvaluatorOrdersTest, TheLastManaIsNotThrownIntoAnArmedCounterspell)
{
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	attackerSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, 20, ChangeValueMode::ABSOLUTE);
	auto * pikemen = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 5), 500);
	beginCombat();
	// enough for one arrow and nothing after it
	attackerSideHero->mana = battle()->battleGetSpellCost(SpellID(SpellID::MAGIC_ARROW).toSpell(), attackerSideHero);
	battle()->getSide(BattleSide::DEFENDER).mage.counterspellReady = true;

	ActionRecordingClient client;
	auto battleCallback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
	battleCallback->onBattleStarted(battle());
	CBattleAI battleAI;
	battleAI.initBattleInterface(gameHandler, battleCallback);
	battleAI.battleStart(BattleID(0), nullptr, nullptr, int3(), attackerSideHero, defenderSideHero, BattleSide::ATTACKER, false);

	ASSERT_EQ(battle()->activeStack, pikemen->unitId());
	battleAI.activeStack(BattleID(0), pikemen);
	ASSERT_EQ(client.actions.size(), 1u);
	const auto & action = client.actions.back();
	EXPECT_FALSE(action.actionType == BattleActionID::HERO_SPELL && action.spell == SpellID(SpellID::MAGIC_ARROW));
}

TEST_F(BattleEvaluatorOrdersTest, HeroLoadsNoArrowsForACatapult)
{
	teachSpell(defenderSideHero, SpellID::CURSE);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::IMBUED_ARROWS,
		BonusSource::OTHER, 100, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::CURSE))));
	// the catapult shoots at walls only, so nothing in this army puts arrows into an enemy
	addStack(BattleSide::DEFENDER, creatureByName("core:catapult"), BattleHex(15, 3), 1);
	auto * pikemen = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(15, 5), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 50);
	battle()->activeStack = pikemen->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, pikemen,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(pikemen);
	evaluator.attemptCastingSpell(pikemen);

	for(const auto & action : client.actions)
		EXPECT_NE(action.spell, spellByName("core:imbueArrows"));
}

TEST_F(BattleEvaluatorOrdersTest, HeroPreparesACounterspellAgainstAHeroWithoutMana)
{
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::COUNTERSPELL,
		BonusSource::OTHER, 1, BonusSourceID()));
	teachSpell(defenderSideHero, SpellID::MAGIC_ARROW);
	// the spells of the enemy may cost resources, so its mana says nothing
	attackerSideHero->mana = 0;
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(1, 5), 50);
	battle()->activeStack = elves->unitId();

	ActionRecordingClient client;
	evaluateAsDefender();
	callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, elves,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	evaluator.selectStackAction(elves);

	ASSERT_TRUE(evaluator.attemptCastingSpell(elves));
	ASSERT_EQ(client.actions.size(), 1);
	EXPECT_EQ(client.actions[0].spell, spellByName("core:counterspell"));
}

TEST_F(BattleEvaluatorTest, ASpellIsComparedWithTheAttackOfTheTurnItWouldHelp)
{
	// an arrow adds less than attacking at once would gain over attacking after the wait
	teachSpell(attackerSideHero, SpellID::MAGIC_ARROW);
	attackerSideHero->setPrimarySkill(PrimarySkill::SPELL_POWER, 1, ChangeValueMode::ABSOLUTE);
	attackerSideHero->mana = 100;
	battle()->getSide(BattleSide::DEFENDER).color = PlayerColor::NEUTRAL;
	addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(2, 1), 20);
	auto * swordsmen = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(7, 5), 12);
	addStack(BattleSide::DEFENDER, creatureByName("core:dreadKnight"), BattleHex(12, 5), 2);
	battle()->activeStack = swordsmen->unitId();

	ActionRecordingClient client;
	callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), &client);
	callback->onBattleStarted(battle());
	hypotheticalBattle = std::make_shared<HypotheticBattle>(gameHandler.get(), callback->getBattle(BattleID(0)));
	damageCache.buildDamageCache(hypotheticalBattle, BattleSide::ATTACKER);
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, swordsmen,
		attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);
	ASSERT_EQ(evaluator.selectStackAction(swordsmen).actionType, BattleActionID::WAIT);

	EXPECT_TRUE(evaluator.attemptCastingSpell(swordsmen));
}

TEST_F(BattleEvaluatorTest, CreatureCastsOnlyWhenItGainsMoreThanStayingWhereItIsCosts)
{
	// a unit of the defending side faces left, so the enemy on its right is behind it until it turns to attack
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(8, 5), 30);
	const auto * behind = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(9, 5), 100);
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::STACKS_SPEED, BonusSource::OTHER, -100, BonusSourceID()));
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELLCASTER, BonusSource::OTHER, 0,
		BonusSourceID(), BonusSubtypeID(SpellID(SpellID::MAGIC_ARROW))));
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CASTS, BonusSource::OTHER, 1, BonusSourceID()));
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CREATURE_SPELL_POWER, BonusSource::OTHER, 52, BonusSourceID()));

	const auto attack = evaluateMelee(ours, behind, ours->getPosition());
	BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, ours,
		defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	const auto spell = evaluator.findBestCreatureSpell(ours);
	// the arrow is worth more than the attack, but not once the enemy behind is counted against staying
	ASSERT_TRUE(spell.has_value());
	ASSERT_GT(spell->value, attack.damageDiff());
	ASSERT_LT(spell->value - AttackPossibility::riskOfStaying(ours, damageCache, hypotheticalBattle), attack.damageDiff());

	EXPECT_EQ(evaluator.selectStackAction(ours).actionType, BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorTest, RetaliationOfOneTargetDoesNotWeakenTheHitOnTheNext)
{
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(10, 5), 100);
	ours->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::ATTACKS_ALL_ADJACENT, BonusSource::OTHER, 0, BonusSourceID()));
	// strikes our unit as it leaves
	addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(11, 5), 5);
	auto * target = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(6, 5), 300);
	const auto * beside = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 4), 300);

	const auto healthLeftBeside = [&]
	{
		damageCache = DamageCache();
		const auto attack = evaluateMelee(ours, target, BattleHex(7, 5));
		EXPECT_GT(attack.opportunityDamageReduce, 0);
		for(const auto & unit : attack.affectedUnits)
			if(unit->unitId() == beside->unitId())
				return unit->getAvailableHealth();
		ADD_FAILURE() << "the unit beside the target was not hit";
		return int64_t(0);
	};

	// one attack hits both, so both are hit before the target strikes back
	const auto withRetaliation = healthLeftBeside();
	target->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::NO_RETALIATION, BonusSource::OTHER, 0, BonusSourceID()));
	EXPECT_EQ(healthLeftBeside(), withRetaliation);
}

/// Area shooters of the defender, with the HotA rule which lets them aim at empty hexes
class BattleEvaluatorAreaShotTest : public BattleEvaluatorSpellTest
{
public:
	static void allowEmptyHexShots(bool allowed)
	{
		// the rule reads the settings of the library, which a map can not override
		auto & settings = const_cast<GameSettings &>(*LIBRARY->settingsHandler);
		settings.addOverride(EGameSettings::COMBAT_AREA_SHOT_CAN_TARGET_EMPTY_HEX, JsonNode(allowed));
	}

	void SetUp() override
	{
		BattleEvaluatorSpellTest::SetUp();
		allowedBefore = LIBRARY->engineSettings()->getBoolean(EGameSettings::COMBAT_AREA_SHOT_CAN_TARGET_EMPTY_HEX);
		allowEmptyHexShots(true);
	}

	void TearDown() override
	{
		allowEmptyHexShots(allowedBefore);
		BattleEvaluatorSpellTest::TearDown();
	}

	BattleAction actionOf(CStack * shooter)
	{
		// a unit which has waited does not wait for a better shot
		shooter->setTurnStatus(battle::UnitTurnStatus::WAITING);
		battle()->activeStack = shooter->unitId();
		callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, shooter, defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		return evaluator.selectStackAction(shooter);
	}

	/// The stack takes no turns, so the exchange gets no attacks from it
	static void petrify(CStack * stack)
	{
		stack->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::NOT_ACTIVE,
			BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));
	}

	/// Target hex of the ranged attack chosen for the shooter
	BattleHex aimOf(CStack * shooter)
	{
		const auto action = actionOf(shooter);
		EXPECT_EQ(action.actionType, BattleActionID::RANGED_ATTACK);
		return action.target.empty() ? BattleHex() : action.target.front().hexValue;
	}

	bool allowedBefore = false;
};

TEST_F(BattleEvaluatorAreaShotTest, CountsTheUnitsOfItsOwnWhichTheCloudHurts)
{
	allowEmptyHexShots(false);
	auto * lichs = addStack(BattleSide::DEFENDER, creatureByName("core:lich"), BattleHex(14, 5), 10);
	// if the own pikemen were not counted, the exchange would rate the stack next to them higher
	const auto * clear = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 3), 100);
	const auto * besideOurs = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 7), 100);
	petrify(addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(8, 7), 100));
	// the cloud passes over the undead
	auto * undead = addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(8, 3), 100);
	petrify(undead);
	undead->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::UNDEAD,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID()));

	EXPECT_EQ(aimOf(lichs), clear->getPosition());

	evaluateAsDefender();
	const auto shot = AttackPossibility::evaluate(BattleAttackInfo(lichs, clear, 0, true), BattleHex(), damageCache, hypotheticalBattle);
	EXPECT_EQ(shot.collateralDamageReduce, 0);
	EXPECT_FALSE(vstd::contains_if(shot.affectedUnits, [undead](const auto & unit) { return unit->unitId() == undead->unitId(); }));

	playedByHuman(defenderSideHero);
	EXPECT_EQ(aimOf(lichs), besideOurs->getPosition());
}

TEST_F(BattleEvaluatorAreaShotTest, AimsAtAnEmptyHexWhichReachesTwoEnemies)
{
	auto * lichs = addStack(BattleSide::DEFENDER, creatureByName("core:lich"), BattleHex(14, 5), 10);
	const auto * left = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(6, 5), 100);
	const auto * right = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(8, 5), 100);

	playedByHuman(defenderSideHero);
	EXPECT_NE(battle()->battleGetUnitByPos(aimOf(lichs), true), nullptr);

	useComputerPlayers();
	const auto action = actionOf(lichs);
	ASSERT_EQ(action.actionType, BattleActionID::RANGED_ATTACK);
	EXPECT_EQ(battle()->battleGetUnitByPos(action.target.at(0).hexValue, true), nullptr);

	const auto leftHealth = left->getAvailableHealth();
	const auto rightHealth = right->getAvailableHealth();
	ASSERT_TRUE(act(action));
	EXPECT_LT(left->getAvailableHealth(), leftHealth);
	EXPECT_LT(right->getAvailableHealth(), rightHealth);
}

TEST_F(BattleEvaluatorAreaShotTest, AimsBesideTheEnemyToSpareItsOwnUnit)
{
	auto * lichs = addStack(BattleSide::DEFENDER, creatureByName("core:lich"), BattleHex(14, 5), 10);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 100);
	const auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:crusader"), BattleHex(8, 5), 100);

	const auto action = actionOf(lichs);
	ASSERT_EQ(action.actionType, BattleActionID::RANGED_ATTACK);

	const auto enemyHealth = enemy->getAvailableHealth();
	const auto ourHealth = ours->getAvailableHealth();
	ASSERT_TRUE(act(action));
	EXPECT_LT(enemy->getAvailableHealth(), enemyHealth);
	EXPECT_EQ(ours->getAvailableHealth(), ourHealth);
}

TEST_F(BattleEvaluatorAreaShotTest, DoesNotFireACloudWhichHurtsItsOwnArmyMore)
{
	allowEmptyHexShots(false);
	auto * lichs = addStack(BattleSide::DEFENDER, creatureByName("core:lich"), BattleHex(14, 5), 10);
	addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(7, 5), 1000);
	petrify(addStack(BattleSide::DEFENDER, creatureByName("core:archangel"), BattleHex(8, 5), 20));
	for(const BattleHex hex : {BattleHex(6, 5), BattleHex(7, 4), BattleHex(7, 6)})
		petrify(addStack(BattleSide::DEFENDER, creatureByName("core:crusader"), hex, 100));

	EXPECT_EQ(actionOf(lichs).actionType, BattleActionID::DEFEND);

	playedByHuman(defenderSideHero);
	EXPECT_EQ(actionOf(lichs).actionType, BattleActionID::RANGED_ATTACK);
}

TEST_F(BattleEvaluatorAreaShotTest, CountsTheShooterWhichStandsInItsOwnFireball)
{
	auto * magogs = addStack(BattleSide::DEFENDER, creatureByName("core:magog"), BattleHex(9, 5), 10);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 100);

	evaluateAsDefender();
	BattleAttackInfo betweenBoth(magogs, enemy, 0, true);
	betweenBoth.defenderPos = BattleHex(8, 5);
	const auto shot = AttackPossibility::evaluate(betweenBoth, BattleHex(), damageCache, hypotheticalBattle);

	EXPECT_GT(shot.defenderDamageReduce, 0);
	EXPECT_GT(shot.collateralDamageReduce, 0);
	EXPECT_LT(shot.attackerState->getAvailableHealth(), magogs->getAvailableHealth());

	const auto health = magogs->getAvailableHealth();
	ASSERT_TRUE(act(BattleAction::makeRangedAttack(magogs, betweenBoth.defenderPos)));
	EXPECT_LT(magogs->getAvailableHealth(), health);
}

TEST_F(BattleEvaluatorAreaShotTest, HeroSpellIsScoredAgainstTheSameShotAtAnEmptyHex)
{
	teachDefender(SpellID::MAGIC_ARROW, 1);
	auto * lichs = addStack(BattleSide::DEFENDER, creatureByName("core:lich"), BattleHex(14, 5), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(6, 5), 100);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(8, 5), 100);
	// without a planned wait the casts are compared with the score of the chosen shot, not with a recomputed one
	lichs->setTurnStatus(battle::UnitTurnStatus::WAITING);
	battle()->activeStack = lichs->unitId();

	EXPECT_TRUE(decideSpell(lichs).has_value());
}

// the computer predicts the turns of the other side, whose units its callback may not ask about casting
TEST_F(BattleEvaluatorAreaShotTest, ACloudOfTheOtherSideIsEvaluated)
{
	auto * lichs = addStack(BattleSide::ATTACKER, creatureByName("core:lich"), BattleHex(2, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(6, 5), 100);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(8, 5), 100);
	evaluateAsDefender();

	std::optional<PotentialTargets> targets;
	ASSERT_NO_THROW(targets.emplace(lichs, damageCache, hypotheticalBattle));
	EXPECT_TRUE(vstd::contains_if(targets->possibleAttacks, [](const AttackPossibility & ap) { return ap.aimsAtEmptyHex(); }));
}

// a hypnotized shooter casts as a unit of the other side, about which its owner may not ask
TEST_F(BattleEvaluatorAreaShotTest, AHypnotizedShooterOfItsOwnIsEvaluated)
{
	auto * magogs = addStack(BattleSide::DEFENDER, creatureByName("core:magog"), BattleHex(14, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(6, 5), 100);
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(8, 5), 100);
	hypnotize(magogs);
	evaluateAsDefender();

	std::optional<PotentialTargets> targets;
	ASSERT_NO_THROW(targets.emplace(magogs, damageCache, hypotheticalBattle));
}

TEST_F(BattleEvaluatorAreaShotTest, TheSecondShotComesFromThoseLeftByTheFirst)
{
	auto * magogs = addStack(BattleSide::DEFENDER, creatureByName("core:magog"), BattleHex(9, 5), 100);
	const auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 1000);
	evaluateAsDefender();
	BattleAttackInfo betweenBoth(magogs, enemy, 0, true);
	betweenBoth.defenderPos = BattleHex(8, 5);
	const auto enemyLoss = [&]()
	{
		const auto shot = AttackPossibility::evaluate(betweenBoth, BattleHex(), damageCache, hypotheticalBattle);
		for(const auto & unit : shot.affectedUnits)
			if(unit->unitId() == enemy->unitId())
				return enemy->getAvailableHealth() - unit->getAvailableHealth();
		return int64_t(0);
	};

	const auto oneShot = enemyLoss();
	magogs->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::ADDITIONAL_ATTACK, BonusSource::OTHER, 1, BonusSourceID()));
	const auto twoShots = enemyLoss();

	EXPECT_GT(twoShots, oneShot);
	EXPECT_LT(twoShots, 2 * oneShot);
}

// without a shot it wants to fire, a shooter does not set out for the breach as a unit on foot would
TEST_F(BattleEvaluatorSiegeTest, AreaShooterWhichHoldsItsShotStaysWhereItIs)
{
	const_cast<CGTownInstance *>(battle()->getDefendedTown())->addBuilding(BuildingID::CITADEL);
	battle()->setWallState(EWallPart::BOTTOM_WALL, EWallState::DESTROYED);
	auto * lichs = addStack(BattleSide::ATTACKER, creatureByName("core:lich"), BattleHex(1, 5), 10);
	addStack(BattleSide::DEFENDER, creatureByName("core:peasant"), BattleHex(6, 5), 1000);
	for(const BattleHex hex : {BattleHex(5, 5), BattleHex(6, 4), BattleHex(6, 6)})
		BattleEvaluatorAreaShotTest::petrify(addStack(BattleSide::ATTACKER, creatureByName("core:crusader"), hex, 300));
	lichs->setTurnStatus(battle::UnitTurnStatus::WAITING);
	battle()->activeStack = lichs->unitId();
	ASSERT_TRUE(battle()->battleGetFortifications().hasMoat);

	auto callback = std::make_shared<CBattleCallback>(attackerSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, lichs, attackerSideHero->getOwner(), BattleID(0), BattleSide::ATTACKER, 1.0f, 2);

	EXPECT_EQ(evaluator.selectStackAction(lichs).actionType, BattleActionID::DEFEND);
}

// what such an ability gives may come from a script, which the simulation does not run
TEST_F(BattleEvaluatorSpellTest, AWarMachineUsesItsFreeAbilityBeforeItShoots)
{
	const SpellID ability = spellByName("vcmi-test:testFreeSelfAbility");
	auto * ballista = addStack(BattleSide::DEFENDER, creatureByName("core:ballista"), BattleHex(14, 5), 1);
	ballista->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELLCASTER,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID(), BonusSubtypeID(ability)));
	ballista->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CASTS,
		BonusSource::CREATURE_ABILITY, 1, BonusSourceID()));
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(3, 5), 100);
	// a unit which has waited does not wait for a better shot
	ballista->setTurnStatus(battle::UnitTurnStatus::WAITING);
	battle()->activeStack = ballista->unitId();

	const auto decide = [&]()
	{
		auto callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, ballista, defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		return evaluator.selectStackAction(ballista);
	};

	const auto first = decide();
	ASSERT_EQ(first.actionType, BattleActionID::UNIT_SPELL);
	EXPECT_EQ(first.spell, ability);
	// the server leaves the machine active after the cast, with one cast less
	ballista->casts.use();
	EXPECT_EQ(decide().actionType, BattleActionID::RANGED_ATTACK);
}

TEST_F(BattleEvaluatorSpellTest, AHumanPlayersWarMachineKeepsItsFreeAbility)
{
	auto * ballista = addStack(BattleSide::DEFENDER, creatureByName("core:ballista"), BattleHex(14, 5), 1);
	ballista->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELLCASTER,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID(), BonusSubtypeID(SpellID(spellByName("vcmi-test:testFreeSelfAbility")))));
	ballista->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CASTS,
		BonusSource::CREATURE_ABILITY, 1, BonusSourceID()));
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(3, 5), 100);
	// a unit which has waited does not wait for a better shot
	ballista->setTurnStatus(battle::UnitTurnStatus::WAITING);
	battle()->activeStack = ballista->unitId();
	playedByHuman(defenderSideHero);

	auto callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());
	BattleEvaluator evaluator(gameHandler, callback, ballista, defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
	EXPECT_EQ(evaluator.selectStackAction(ballista).actionType, BattleActionID::RANGED_ATTACK);
}

// the hero's spells are still judged against the shot which follows the ability
TEST_F(BattleEvaluatorSpellTest, TheFreeAbilityDoesNotMakeAUselessSpellWorthCasting)
{
	teachDefender(SpellID(spellByName("core:protectAir")));
	auto * ballista = addStack(BattleSide::DEFENDER, creatureByName("core:ballista"), BattleHex(14, 5), 1);
	ballista->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELLCASTER,
		BonusSource::CREATURE_ABILITY, 0, BonusSourceID(), BonusSubtypeID(SpellID(spellByName("vcmi-test:testFreeSelfAbility")))));
	ballista->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CASTS,
		BonusSource::CREATURE_ABILITY, 1, BonusSourceID()));
	addStack(BattleSide::DEFENDER, creatureByName("core:pikeman"), BattleHex(14, 8), 30);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(3, 5), 100);
	ballista->setTurnStatus(battle::UnitTurnStatus::WAITING);
	battle()->activeStack = ballista->unitId();

	EXPECT_FALSE(decideSpell(ballista).has_value());
}

// casting it again only refreshes its turns, which costs mana and the cast of the round
TEST_F(BattleEvaluatorSpellTest, DoesNotCastAShieldWhichStillHasTurnsLeft)
{
	teachDefender(SpellID::SHIELD);
	addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(13, 5), 10);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 100);

	const auto first = decideSpell(ours);
	ASSERT_TRUE(first.has_value());
	ASSERT_EQ(first->spell, SpellID(SpellID::SHIELD));

	auto shield = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::GENERAL_DAMAGE_REDUCTION,
		BonusSource::SPELL_EFFECT, 15, BonusSourceID(SpellID(SpellID::SHIELD)), BonusCustomSubtype::damageTypeMelee);
	shield->turnsRemain = 6;
	ours->addNewBonus(shield);
	EXPECT_FALSE(decideSpell(ours).has_value());

	playedByHuman(defenderSideHero);
	EXPECT_TRUE(decideSpell(ours).has_value());
}

// Haste removes Slow, so casting it again does more than refresh its turns
TEST_F(BattleEvaluatorSpellTest, CastsAgainASpellWhichRemovesAnEnemyEffect)
{
	teachDefender(SpellID::HASTE);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:zombie"), BattleHex(15, 5), 40);

	auto haste = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED,
		BonusSource::SPELL_EFFECT, 3, BonusSourceID(SpellID(SpellID::HASTE)));
	haste->turnsRemain = 10;
	ours->addNewBonus(haste);
	EXPECT_FALSE(decideSpell(ours).has_value());

	auto slow = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED,
		BonusSource::SPELL_EFFECT, -5, BonusSourceID(SpellID(SpellID::SLOW)));
	slow->turnsRemain = 10;
	ours->addNewBonus(slow);
	const auto action = decideSpell(ours);
	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::HASTE));
}

// a shooter fires from where it stands, so the speed which Cure gives back is of no use to it
TEST_F(BattleEvaluatorSpellTest, DoesNotCureShootersOnlyToGiveThemSpeedBack)
{
	teachDefender(SpellID::CURE);
	auto * enemy = addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 3), 30);
	auto * moreElves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 7), 30);

	auto slow = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED,
		BonusSource::SPELL_EFFECT, -25, BonusSourceID(SpellID(SpellID::SLOW)));
	slow->valType = BonusValueType::PERCENT_TO_ALL;
	slow->turnsRemain = 3;
	elves->addNewBonus(slow);
	moreElves->addNewBonus(std::make_shared<Bonus>(*slow));
	ASSERT_LT(elves->getMovementRange(), moreElves->unitType()->getMovementRange());

	EXPECT_FALSE(decideSpell(elves).has_value());

	playedByHuman(defenderSideHero);
	EXPECT_FALSE(decideSpell(elves).has_value());
	useComputerPlayers();

	// out of its range a shooter has to walk, so there the speed counts
	auto range = std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::LIMITED_SHOOTING_RANGE,
		BonusSource::CREATURE_ABILITY, 10, BonusSourceID());
	elves->addNewBonus(range);
	EXPECT_TRUE(decideSpell(elves).has_value());
	elves->removeBonus(range);

	// near the enemy the exchange scored for a change of speed differs from the baseline
	enemy->position = BattleHex(10, 5);
	EXPECT_FALSE(decideSpell(elves).has_value());

	// Cure also removes Curse, which lowers the damage of the shots
	auto curse = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::ALWAYS_MINIMUM_DAMAGE,
		BonusSource::SPELL_EFFECT, 0, BonusSourceID(SpellID(SpellID::CURSE)));
	curse->turnsRemain = 3;
	elves->addNewBonus(curse);

	const auto action = decideSpell(elves);
	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::CURE));
	EXPECT_EQ(targetOf(*action), elves);
}

// 1 point of health saves no creature, and the mana does not come back during the battle
TEST_F(BattleEvaluatorSpellTest, CuresAWoundOnlyWhenItIsWorthTheMana)
{
	teachDefender(SpellID::CURE);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 5), 30);
	int64_t scratch = 1;
	ours->damage(scratch);

	EXPECT_FALSE(decideSpell(ours).has_value());

	playedByHuman(defenderSideHero);
	EXPECT_FALSE(decideSpell(ours).has_value());
	useComputerPlayers();

	// half of the health of a creature
	int64_t wound = ours->getMaxHealth() / 2;
	ours->damage(wound);

	const auto action = decideSpell(ours);
	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::CURE));
}

// a shooter does not use the speed which Cure gives back, so there only the health counts
TEST_F(BattleEvaluatorSpellTest, DoesNotCureATrifleWhichComesWithUnusedSpeed)
{
	teachDefender(SpellID::CURE);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * elves = addStack(BattleSide::DEFENDER, creatureByName("core:woodElf"), BattleHex(15, 3), 30);

	auto slow = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED,
		BonusSource::SPELL_EFFECT, -25, BonusSourceID(SpellID(SpellID::SLOW)));
	slow->valType = BonusValueType::PERCENT_TO_ALL;
	slow->turnsRemain = 3;
	elves->addNewBonus(slow);
	int64_t scratch = 1;
	elves->damage(scratch);

	EXPECT_FALSE(decideSpell(elves).has_value());

	playedByHuman(defenderSideHero);
	EXPECT_FALSE(decideSpell(elves).has_value());
}

// mass Cure is worth it when it restores a little to many stacks
TEST_F(BattleEvaluatorSpellTest, CuresSmallWoundsOfSeveralStacksAtOnce)
{
	teachDefender(SpellID::CURE);
	defenderSideHero->setSecSkillLevel(SecondarySkill::WATER_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 3), 30);
	auto * second = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 5), 30);
	auto * third = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 7), 30);

	const auto wound = [](CStack * stack)
	{
		int64_t damage = stack->getMaxHealth() * 2 / 7;
		stack->damage(damage);
	};

	wound(ours);
	EXPECT_FALSE(decideSpell(ours).has_value());

	wound(second);
	wound(third);
	const auto action = decideSpell(ours);
	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::CURE));
}

TEST_F(BattleEvaluatorSpellTest, CastsAStrongerVersionOfASpellWhichStillLasts)
{
	teachDefender(SpellID::HASTE);
	defenderSideHero->setSecSkillLevel(SecondarySkill::AIR_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:zombie"), BattleHex(15, 5), 40);

	// as a creature casts it, at the lowest level
	auto haste = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED, BonusSource::SPELL_EFFECT, 1,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, SpellID(SpellID::HASTE))));
	haste->turnsRemain = 10;
	ours->addNewBonus(haste);

	const auto action = decideSpell(ours);
	ASSERT_TRUE(action.has_value());
	EXPECT_EQ(action->spell, SpellID(SpellID::HASTE));
}

// Slow does the same at no skill and at basic Earth Magic
TEST_F(BattleEvaluatorSpellTest, DoesNotCastAHigherLevelWhichDoesTheSame)
{
	teachDefender(SpellID::SLOW);
	defenderSideHero->setSecSkillLevel(SecondarySkill::EARTH_MAGIC, 1, ChangeValueMode::ABSOLUTE);
	auto * angels = addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(1, 3), 10);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 5), 30);
	ASSERT_TRUE(decideSpell(ours).has_value());

	auto slow = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED, BonusSource::SPELL_EFFECT, -25,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, SpellID(SpellID::SLOW))));
	slow->valType = BonusValueType::PERCENT_TO_ALL;
	slow->turnsRemain = 10;
	angels->addNewBonus(slow);

	EXPECT_FALSE(decideSpell(ours).has_value());

	// one which the first attack would end is replaced by the level cast now
	angels->removeBonus(slow);
	auto ending = std::make_shared<Bonus>(*slow);
	ending->duration = BonusDuration::N_TURNS | BonusDuration::UNTIL_BEING_ATTACKED;
	angels->addNewBonus(ending);
	EXPECT_TRUE(decideSpell(ours).has_value());
}

// after a mass cast, a part which reaches the whole battle is held by one unit alone
TEST_F(BattleEvaluatorSpellTest, DoesNotRefreshAnEffectWhichAUnitGetsFromAbove)
{
	teachDefender(SpellID::SHIELD);
	addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(13, 5), 10);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 100);
	ASSERT_TRUE(decideSpell(ours).has_value());

	auto shield = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::GENERAL_DAMAGE_REDUCTION, BonusSource::SPELL_EFFECT, 15,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, SpellID(SpellID::SHIELD))), BonusCustomSubtype::damageTypeMelee);
	shield->turnsRemain = 6;
	defenderSideHero->addNewBonus(shield);

	EXPECT_FALSE(decideSpell(ours).has_value());

	// the same from a higher level than the one cast now
	defenderSideHero->removeBonus(shield);
	auto advanced = std::make_shared<Bonus>(*shield);
	advanced->sid = BonusSourceID(SpellWithMasteryID(MasteryLevel::ADVANCED, SpellID(SpellID::SHIELD)));
	advanced->val = 30;
	defenderSideHero->addNewBonus(advanced);

	EXPECT_FALSE(decideSpell(ours).has_value());
}

// the levels of Slayer give the same value and differ in the units it works on
TEST_F(BattleEvaluatorSpellTest, CastsAHigherLevelWhichWorksOnMoreUnits)
{
	teachDefender(SpellID::SLAYER);
	defenderSideHero->setSecSkillLevel(SecondarySkill::FIRE_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	addStack(BattleSide::ATTACKER, creatureByName("core:titan"), BattleHex(13, 5), 10);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 100);
	ASSERT_TRUE(decideSpell(ours).has_value());

	auto slayer = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::SLAYER, BonusSource::SPELL_EFFECT, 8,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, SpellID(SpellID::SLAYER))));
	slayer->parameters = std::make_shared<BonusParameters>(0);
	slayer->turnsRemain = 10;
	ours->addNewBonus(slayer);

	EXPECT_TRUE(decideSpell(ours).has_value());
}

// in the older config format a level lists its effects outside battleEffects. Here only the expert level differs
TEST_F(BattleEvaluatorSpellTest, CastsAHigherLevelOfASpellInTheOlderFormat)
{
	const SpellID spell = spellByName("vcmi-test:testLegacySlayer");
	teachDefender(spell);
	defenderSideHero->setSecSkillLevel(SecondarySkill::FIRE_MAGIC, 1, ChangeValueMode::ABSOLUTE);
	addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(13, 5), 10);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 100);
	ASSERT_TRUE(decideSpell(ours).has_value());

	auto slayer = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::SLAYER, BonusSource::SPELL_EFFECT, 8,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, spell)));
	slayer->parameters = std::make_shared<BonusParameters>(2);
	slayer->turnsRemain = 10;
	ours->addNewBonus(slayer);

	EXPECT_FALSE(decideSpell(ours).has_value());

	defenderSideHero->setSecSkillLevel(SecondarySkill::FIRE_MAGIC, 3, ChangeValueMode::ABSOLUTE);
	EXPECT_TRUE(decideSpell(ours).has_value());
}

// the game ignores a lower level only below a higher one which reaches the unit
TEST_F(BattleEvaluatorSpellTest, CastsASpellWhoseHigherLevelALimiterHides)
{
	teachDefender(SpellID::PRAYER);
	defenderSideHero->setSecSkillLevel(SecondarySkill::WATER_MAGIC, 1, ChangeValueMode::ABSOLUTE);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 5), 40);

	auto speed = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED, BonusSource::SPELL_EFFECT, 2,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, SpellID(SpellID::PRAYER))));
	speed->turnsRemain = 10;
	ours->addNewBonus(speed);
	auto hidden = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::PRIMARY_SKILL, BonusSource::SPELL_EFFECT, 4,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::ADVANCED, SpellID(SpellID::PRAYER))), BonusSubtypeID(PrimarySkill::ATTACK));
	hidden->limiter = std::make_shared<HasAnotherBonusLimiter>(BonusType::SHOOTER);
	hidden->turnsRemain = 10;
	ours->addNewBonus(hidden);

	EXPECT_TRUE(decideSpell(ours).has_value());
}

// the specialty lowers attack further only on units of low tier, so on an angel the recast changes nothing
TEST_F(BattleEvaluatorSpellTest, ASpecialistDoesNotCastASpellWhichHisSpecialtyDoesNotStrengthen)
{
	teachDefender(SpellID::WEAKNESS);
	defenderSideHero->setSecSkillLevel(SecondarySkill::WATER_MAGIC, 1, ChangeValueMode::ABSOLUTE);
	defenderSideHero->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPECIAL_PECULIAR_ENCHANT,
		BonusSource::HERO_SPECIAL, 0, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::WEAKNESS))));
	auto * angels = addStack(BattleSide::ATTACKER, creatureByName("core:angel"), BattleHex(1, 3), 10);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(15, 5), 30);
	ASSERT_TRUE(decideSpell(ours).has_value());

	auto weakness = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::PRIMARY_SKILL, BonusSource::SPELL_EFFECT, -3,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, SpellID(SpellID::WEAKNESS))), BonusSubtypeID(PrimarySkill::ATTACK));
	weakness->turnsRemain = 10;
	angels->addNewBonus(weakness);

	EXPECT_FALSE(decideSpell(ours).has_value());
}

TEST_F(BattleEvaluatorSpellTest, CastsAgainASpellWhoseEffectAddsUp)
{
	teachDefender(spellByName("vcmi-test:testStackingHaste"));
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:zombie"), BattleHex(15, 5), 40);

	auto haste = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED, BonusSource::SPELL_EFFECT, 3,
		BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, spellByName("vcmi-test:testStackingHaste"))));
	haste->turnsRemain = 10;
	ours->addNewBonus(haste);

	EXPECT_TRUE(decideSpell(ours).has_value());
}

TEST_F(BattleEvaluatorSpellTest, DoesNotRefreshASpellPartOfWhichALimiterHides)
{
	const SpellID spell = spellByName("vcmi-test:testShooterHaste");
	teachDefender(spell);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 30);
	auto * ours = addStack(BattleSide::DEFENDER, creatureByName("core:zombie"), BattleHex(15, 5), 40);
	ASSERT_TRUE(decideSpell(ours).has_value());

	const BonusSourceID source(SpellWithMasteryID(MasteryLevel::NONE, spell));
	auto speed = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::STACKS_SPEED, BonusSource::SPELL_EFFECT, 3, source);
	auto shooters = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::BLOCKS_RANGED_RETALIATION,
		BonusSource::SPELL_EFFECT, 0, source);
	shooters->limiter = std::make_shared<HasAnotherBonusLimiter>(BonusType::SHOOTER);
	// hidden too, but of another spell, which the cast does not add again
	auto other = std::make_shared<Bonus>(*shooters);
	other->sid = BonusSourceID(SpellWithMasteryID(MasteryLevel::NONE, SpellID(SpellID::BLOODLUST)));
	for(const auto & bonus : {speed, shooters, other})
	{
		bonus->turnsRemain = 10;
		ours->addNewBonus(bonus);
	}

	EXPECT_FALSE(decideSpell(ours).has_value());
}

TEST_F(BattleEvaluatorSpellTest, AComputerCastsAMassBloodlustOverItsOwnShooters)
{
	const auto bloodlust = spellByName("core:bloodlust");
	auto * caster = addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 1), 1);
	grantSpell(caster, BonusType::SPELLCASTER, bloodlust, 3);
	// ends before the battle does, so the valuation discounts the melee attack it adds
	caster->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CREATURE_ENCHANT_POWER,
		BonusSource::OTHER, 3, BonusSourceID()));
	addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 3), 50);
	addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(14, 5), 100);
	// too far to be attacked this turn
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 50);
	battle()->activeStack = caster->unitId();

	const auto decide = [&]()
	{
		auto callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
		callback->onBattleStarted(battle());
		BattleEvaluator evaluator(gameHandler, callback, caster, defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, 1.0f, 2);
		return evaluator.selectStackAction(caster);
	};

	const auto action = decide();
	ASSERT_EQ(action.actionType, BattleActionID::UNIT_SPELL);
	EXPECT_EQ(action.spell, bloodlust);

	playedByHuman(defenderSideHero);
	EXPECT_NE(decide().actionType, BattleActionID::UNIT_SPELL);
}

// the value behind a computer player's retreat: the bonus adds to melee only, so it takes nothing from shooting
TEST_F(BattleEvaluatorSpellTest, ABloodlustDoesNotLowerTheStrengthOfOwnShooters)
{
	auto * archers = addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(14, 5), 100);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 50);

	BattleStateInfoForRetreat retreat;
	retreat.ourStacks = {archers};
	const auto before = retreat.getOurStrength();

	auto bloodlust = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::PRIMARY_SKILL, BonusSource::SPELL_EFFECT, 6,
		BonusSourceID(SpellID(SpellID::BLOODLUST)), BonusSubtypeID(PrimarySkill::ATTACK));
	bloodlust->effectRange = BonusLimitEffect::ONLY_MELEE_FIGHT;
	bloodlust->turnsRemain = 1;
	archers->addNewBonus(bloodlust);

	EXPECT_GE(retreat.getOurStrength(), before);
}

// the enemy's archers are as large a part of its army with a melee bonus as without one
TEST_F(BattleEvaluatorSpellTest, ABloodlustDoesNotShrinkTheShareOfEnemyShooters)
{
	addStack(BattleSide::DEFENDER, creatureByName("core:swordsman"), BattleHex(14, 5), 50);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 3), 20);
	auto * archers = addStack(BattleSide::ATTACKER, creatureByName("core:archer"), BattleHex(1, 7), 20);

	const auto meleeShare = [&]()
	{
		return CombatValueContext::against(*battle(), BattleSide::DEFENDER, true).meleeShare;
	};
	const auto before = meleeShare();

	auto bloodlust = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::PRIMARY_SKILL, BonusSource::SPELL_EFFECT, 6,
		BonusSourceID(SpellID(SpellID::BLOODLUST)), BonusSubtypeID(PrimarySkill::ATTACK));
	bloodlust->effectRange = BonusLimitEffect::ONLY_MELEE_FIGHT;
	bloodlust->turnsRemain = 1;
	archers->addNewBonus(bloodlust);

	EXPECT_NEAR(meleeShare(), before, 1e-9);
}

// the ratio by which a computer player weighs its own losses against those of the enemy
TEST_F(BattleEvaluatorSpellTest, ABloodlustDoesNotLowerTheStrengthRatioOfOwnShooters)
{
	auto * archers = addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(14, 5), 100);
	addStack(BattleSide::ATTACKER, creatureByName("core:swordsman"), BattleHex(1, 5), 50);
	auto callback = std::make_shared<CBattleCallback>(defenderSideHero->getOwner(), nullptr);
	callback->onBattleStarted(battle());

	const auto ratio = [&]()
	{
		return CBattleAI::getStrengthRatio(callback->getBattle(BattleID(0)), BattleSide::DEFENDER, true);
	};
	const auto before = ratio();

	auto bloodlust = std::make_shared<Bonus>(BonusDuration::N_TURNS, BonusType::PRIMARY_SKILL, BonusSource::SPELL_EFFECT, 6,
		BonusSourceID(SpellID(SpellID::BLOODLUST)), BonusSubtypeID(PrimarySkill::ATTACK));
	bloodlust->effectRange = BonusLimitEffect::ONLY_MELEE_FIGHT;
	bloodlust->turnsRemain = 1;
	archers->addNewBonus(bloodlust);

	EXPECT_GE(ratio(), before);
}

class BattleEvaluatorCreatureCastTest : public BattleEvaluatorTest
{
public:
	/// The action of the defending caster, with the strength ratio of the battle as BattleAI computes it
	BattleAction actionOf(const CStack * caster)
	{
		battle()->activeStack = caster->unitId();
		evaluateAsDefender();
		const float ratio = CBattleAI::getStrengthRatio(callback->getBattle(BattleID(0)), BattleSide::DEFENDER, true);
		BattleEvaluator evaluator(gameHandler, callback, hypotheticalBattle, damageCache, caster,
			defenderSideHero->getOwner(), BattleID(0), BattleSide::DEFENDER, ratio, 2);

		return evaluator.selectStackAction(caster);
	}

	/// Archers which cast Bloodlust as an Ogre Mage does
	CStack * addCastingArchers(int count)
	{
		auto * archers = addStack(BattleSide::DEFENDER, creatureByName("core:archer"), BattleHex(15, 5), count);
		archers->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::SPELLCASTER,
			BonusSource::CREATURE_ABILITY, 2, BonusSourceID(), BonusSubtypeID(SpellID(SpellID::BLOODLUST))));
		archers->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CASTS,
			BonusSource::CREATURE_ABILITY, 3, BonusSourceID()));
		archers->addNewBonus(std::make_shared<Bonus>(BonusDuration::PERMANENT, BonusType::CREATURE_ENCHANT_POWER,
			BonusSource::CREATURE_ABILITY, 6, BonusSourceID()));

		return archers;
	}
};

TEST_F(BattleEvaluatorCreatureCastTest, AShooterShootsTheRemnantsInsteadOfCastingBloodlust)
{
	const auto * archers = addCastingArchers(24);
	addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(12, 3), 26);
	addStack(BattleSide::ATTACKER, creatureByName("core:cyclop"), BattleHex(1, 5), 2);

	EXPECT_EQ(actionOf(archers).actionType, BattleActionID::RANGED_ATTACK);
}

TEST_F(BattleEvaluatorCreatureCastTest, ACasterStrikesTheRemnantsInsteadOfCastingBloodlust)
{
	const auto * ogres = addStack(BattleSide::DEFENDER, creatureByName("core:ogreMage"), BattleHex(8, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(12, 3), 26);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 10);

	EXPECT_EQ(actionOf(ogres).actionType, BattleActionID::MELEE_ATTACK);
}

// three to one: the bonus counts for less than a third, and the strike is worth more
TEST_F(BattleEvaluatorCreatureCastTest, ACasterWellAheadStrikesInsteadOfCastingBloodlust)
{
	const auto * ogres = addStack(BattleSide::DEFENDER, creatureByName("core:ogreMage"), BattleHex(8, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(12, 3), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 25);
	addStack(BattleSide::ATTACKER, creatureByName("core:behemoth"), BattleHex(1, 1), 7);

	EXPECT_EQ(actionOf(ogres).actionType, BattleActionID::MELEE_ATTACK);
}

TEST_F(BattleEvaluatorCreatureCastTest, ACasterFarBehindSpendsNoTurnOnBloodlust)
{
	const auto * ogres = addStack(BattleSide::DEFENDER, creatureByName("core:ogreMage"), BattleHex(8, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(12, 3), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 10);
	addStack(BattleSide::ATTACKER, creatureByName("core:behemoth"), BattleHex(1, 1), 300);

	EXPECT_NE(actionOf(ogres).actionType, BattleActionID::UNIT_SPELL);
}

// the health of a wounded stack does not divide into whole creatures, which must not leave the cast a value
TEST_F(BattleEvaluatorCreatureCastTest, ACasterInAWonFightCastsNoBloodlustOnAWoundedStack)
{
	const auto * ogres = addStack(BattleSide::DEFENDER, creatureByName("core:ogreMage"), BattleHex(15, 5), 5);
	auto * behemoths = addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(12, 3), 60);
	addStack(BattleSide::ATTACKER, creatureByName("core:peasant"), BattleHex(1, 5), 1);
	int64_t damage = 130;
	behemoths->damage(damage);

	EXPECT_NE(actionOf(ogres).actionType, BattleActionID::UNIT_SPELL);
}

TEST_F(BattleEvaluatorCreatureCastTest, ACasterStillCastsBloodlustInAnEvenFight)
{
	const auto * ogres = addStack(BattleSide::DEFENDER, creatureByName("core:ogreMage"), BattleHex(15, 5), 20);
	addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(15, 3), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:behemoth"), BattleHex(1, 3), 20);
	addStack(BattleSide::ATTACKER, creatureByName("core:ogreMage"), BattleHex(1, 5), 20);

	EXPECT_EQ(actionOf(ogres).actionType, BattleActionID::UNIT_SPELL);
}

TEST_F(BattleEvaluatorCreatureCastTest, QuickCombatOfAHumanCastsBloodlustAsBefore)
{
	playedByHuman(defenderSideHero);
	const auto * ogres = addStack(BattleSide::DEFENDER, creatureByName("core:ogreMage"), BattleHex(8, 5), 30);
	addStack(BattleSide::DEFENDER, creatureByName("core:behemoth"), BattleHex(12, 3), 26);
	addStack(BattleSide::ATTACKER, creatureByName("core:pikeman"), BattleHex(7, 5), 10);

	EXPECT_EQ(actionOf(ogres).actionType, BattleActionID::UNIT_SPELL);
}
}
