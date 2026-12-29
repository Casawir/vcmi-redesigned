/*
 * BattleEvaluator.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once
#include "../../lib/battle/ReachabilityInfo.h"
#include "PossibleSpellcast.h"
#include "PotentialTargets.h"
#include "BattleExchangeVariant.h"

class CSpell;
class CBattleCallback;
class BattleAction;

struct CachedAttack
{
	std::optional<AttackPossibility> ap;
	float score = EvaluationResult::INEFFECTIVE_SCORE;
	uint8_t turn = 255;
	bool waited = false;
	bool refused = false; ///< the unit stays in place instead of making the attack or march found for it
};

class DLL_EXPORT BattleEvaluator
{
	std::unique_ptr<PotentialTargets> targets;
	std::shared_ptr<HypotheticBattle> hb;
	BattleExchangeEvaluator scoreEvaluator;
	std::shared_ptr<CBattleCallback> cb;
	std::shared_ptr<Environment> env;
	bool activeActionMade = false;
	bool counterspellPrepared = false;
	std::atomic<bool> breachCastFound = false;
	CachedAttack cachedAttack;
	PlayerColor playerID;
	BattleID battleID;
	BattleSide side;
	DamageCache damageCache;
	float strengthRatio;
	int simulationTurnsCount;

public:
	BattleAction selectStackAction(const CStack * stack);
	bool attemptCastingSpell(const CStack * stack);
	bool canCastSpell();
	/// Whether the hero may pay the resource price of the spell now; true for a spell that costs mana
	bool maySpendResources(const CGHeroInstance * hero, const CSpell * spell) const;
	/// whether attemptCastingSpell prepared a counterspell, which takes no cast of the round
	bool preparedCounterspell() const { return counterspellPrepared; }
	std::optional<PossibleSpellcast> findBestCreatureSpell(const CStack * stack);
	BattleAction goTowardsNearest(
		const CStack * stack,
		const BattleHexArray & movementTargets,
		const PotentialTargets & potentialTargets,
		const BattleHexArray & finalDestinationHexes);
	/// Replaces a move that provokes free strikes with an attack that provokes none and costs less than them
	BattleAction strikeInsteadOfBeingStruck(const CStack * stack, const BattleAction & move);
	/// Shortens a walk that ends within reach of neutrals without shooters, so that they come into reach first
	BattleAction stopShortOfNeutrals(const CStack * stack, const BattleAction & move) const;
	/// The best action of the unit before waitsInFirstRound is applied
	BattleAction chooseStackAction(const CStack * stack);
	std::vector<BattleHex> getBrokenWallMoatHexes() const;
	bool hasWorkingTowers() const;
	/// Whether towers or standing walls keep a melee unit of the defenders inside while the attacker has walking units
	bool wallsKeepInside(const CStack * stack) const;
	/// Whether this AI fights for a human player (quick combat, auto-fight), which gets fewer tactics
	bool fightsForHuman() const;
	/// Whether BattleAI of this player fights for a human, in quick combat or auto-fight
	static bool playedByHuman(const Environment & env, PlayerColor player);
	/// Whether the enemy has to walk up to shooters of this side, so a melee unit gains by waiting for it.
	/// False when a damage spell the enemy hero has cast takes more from this army than its shooters take
	/// from the enemy. Always false for a human player, so that quick combat stays weaker than a computer player
	bool enemyHasToApproach(const CStack * stack) const;
	/// Whether a melee unit holds back its turn in the first round, so that neutrals walk up before it moves
	bool waitsInFirstRound(const CStack * stack) const;
	/// Whether an attack leaves the hex of a waiting melee unit for one that several walking enemies can reach
	bool walksIntoSeveralEnemies(const CStack * stack, const AttackPossibility & attack, const CBattleInfoCallback & state) const;
	/// Whether town walls or gate already have a passage for attacking units
	static bool wallsBreached(const CBattleInfoCallback & battle);
	/// Value of the first damage to unbreached walls, as share of enemy army that our walking units could reach
	float breachValue() const;
	/// Whether last attemptCastingSpell found a cast that opens walls our walking units need opened
	bool canBreachWalls() const { return breachCastFound; }
	/// prepares a counterspell against the hero of the enemy
	bool tryCounterspell(const CGHeroInstance * hero);
	/// Adds a candidate for every spell the order can put on the arrows, if none is there yet and the shooters are a fair part of the army
	void addArrowCasts(std::vector<PossibleSpellcast> & casts, const CSpell * order, const CGHeroInstance * hero) const;
	/// Casts the spell of the arrows on the enemy units the shooters can hit in the simulated rounds
	void evaluateArrows(HypotheticBattle & state, const CGHeroInstance * hero, SpellID imbuedSpell) const;
	void makeHeroCast(const PossibleSpellcast & cast);
	void evaluateCreatureSpellcast(const CStack * stack, PossibleSpellcast & ps);
	/// Value that bonuses of a simulated cast add to our army and take away from the enemy. Health that
	/// the same cast changed is scored separately, so only what the bonuses are worth is counted here
	float scoreBonusEffects(const battle::Units & units, const DamageCache & cache) const;
	/// Whether casting the spell at the target would change nothing but the turns of effects its units already have
	bool castOnlyRefreshes(const CGHeroInstance * hero, const CSpell * spell, const battle::Target & target) const;
	/// Whether a simulated cast gave nothing but a few points of health back, too few to spend mana on.
	/// A removed spell is a gain only on the units whose bonuses count
	bool healsOnlyATrifle(const CGHeroInstance * hero, const CSpell * spell, HypotheticBattle & state,
		const battle::Units & units, const battle::Units & bonusUnits) const;
	void print(const std::string & text) const;
	BattleAction moveOrAttack(
		const CStack * stack,
		const BattleHex & movementTarget,
		const PotentialTargets & potentialTargets,
		const BattleHexArray & allowedAttackOrigins = {});

	BattleEvaluator(
		std::shared_ptr<Environment> env,
		std::shared_ptr<CBattleCallback> cb,
		const battle::Unit * activeStack,
		PlayerColor playerID,
		BattleID battleID,
		BattleSide side,
		float strengthRatio,
		int simulationTurnsCount);

	BattleEvaluator(
		std::shared_ptr<Environment> env,
		std::shared_ptr<CBattleCallback> cb,
		std::shared_ptr<HypotheticBattle> hb,
		DamageCache & damageCache,
		const battle::Unit * activeStack,
		PlayerColor playerID,
		BattleID battleID,
		BattleSide side,
		float strengthRatio,
		int simulationTurnsCount);
};
