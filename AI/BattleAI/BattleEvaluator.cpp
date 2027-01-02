/*
 * BattleAI.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "BattleEvaluator.h"
#include "BattleExchangeVariant.h"

#include "StackWithBonuses.h"
#include "tbb/parallel_for.h"
#include "SpellTargetsEvaluator.h"
#include "../../lib/CStopWatch.h"
#include "../../lib/gameState/InfoAboutArmy.h"
#include "../../lib/CThreadHelper.h"
#include "../../lib/StartInfo.h"
#include "../../lib/callback/IGameInfoCallback.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/callback/CBattleCallback.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/entities/building/TownFortifications.h"
#include "../../lib/spells/AbilityCaster.h"
#include "../../lib/spells/BattleSpellMechanics.h"
#include "../../lib/spells/ISpellMechanics.h"
#include "../../lib/spells/CSpellHandler.h"
#include "../../lib/battle/BattleStateInfoForRetreat.h"
#include "../../lib/battle/CObstacleInstance.h"
#include "../../lib/battle/BattleAction.h"
#include "../../lib/battle/actions/BattleActionType.h"
#include "../../lib/CRandomGenerator.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CombatValue.h"
#include "../../lib/CCreatureHandler.h"
#include "../../lib/CPlayerState.h"
#include "../../lib/entities/ResourceTypeHandler.h"
#include "../../lib/modding/IdentifierStorage.h"
#include "../../lib/modding/ModScope.h"
#include "../../lib/bonuses/BonusParameters.h"

// TODO: remove
// Eventually only IBattleInfoCallback and battle::Unit should be used,
// CUnitState should be private and CStack should be removed completely
#include "../../lib/CStack.h"

#define LOGL(text) print(text)
#define LOGFL(text, formattingEl) print(boost::str(boost::format(text) % formattingEl))

enum class SpellTypes
{
	ADVENTURE, BATTLE, OTHER
};

SpellTypes spellType(const CSpell * spell)
{
	if(!spell->isCombat() || spell->isCreatureAbility())
		return SpellTypes::OTHER;

	// the order for the arrows has no effect of its own, the spell it loads has one
	if(spell->isOffensive() || spell->hasEffects() || spell->hasBattleEffects()
		|| (spell->isHeroOrder() && spell->getHeroOrder()->imbueArrows))
		return SpellTypes::BATTLE;

	return SpellTypes::OTHER;
}

/// whether a stack which a spell kills may come back: castEval does not run rebirth
static bool mayBeReborn(const battle::Unit * unit, bool onlyIfSure)
{
	const auto rebirth = LIBRARY->identifiers()->getIdentifier(ModScope::scopeGame(), "script", std::string("rebirth"));
	const auto spent = LIBRARY->identifiers()->getIdentifier(ModScope::scopeGame(), "bonus", std::string("REBIRTH_SPENT"));
	const auto bonuses = unit->getBonusesOfType(BonusType::BATTLE_EVENT_TRIGGER, ScriptID(rebirth.value()));

	if(unit->hasBonusOfType(static_cast<BonusType>(spent.value())))
		return false;

	// the server runs the script once for each bonus, with the percentage of that bonus alone
	return std::ranges::any_of(*bonuses, [&](const auto & bonus)
	{
		if(bonus->val <= 0)
			return false;

		// "guaranteed" raises at least one creature, however small the stack
		return !onlyIfSure || unit->unitBaseAmount() * bonus->val >= 100
			|| (bonus->parameters && bonus->parameters->template toCustom<JsonNode>()["guaranteed"].Bool());
	});
}

BattleEvaluator::BattleEvaluator(
	std::shared_ptr<Environment> env,
	std::shared_ptr<CBattleCallback> cb,
	const battle::Unit * activeStack,
	PlayerColor playerID,
	BattleID battleID,
	BattleSide side,
	float strengthRatio,
	int simulationTurnsCount)
	:scoreEvaluator(cb->getBattle(battleID), env, strengthRatio, simulationTurnsCount),
	cachedAttack(), playerID(playerID), side(side), env(env),
	cb(cb), strengthRatio(strengthRatio), battleID(battleID), simulationTurnsCount(simulationTurnsCount)
{
	hb = std::make_shared<HypotheticBattle>(env.get(), cb->getBattle(battleID));
	damageCache.fightsForHuman = fightsForHuman();
	damageCache.buildDamageCache(hb, side);

	targets = std::make_unique<PotentialTargets>(activeStack, damageCache, hb);
}

BattleEvaluator::BattleEvaluator(
	std::shared_ptr<Environment> env,
	std::shared_ptr<CBattleCallback> cb,
	std::shared_ptr<HypotheticBattle> hb,
	DamageCache & damageCache,
	const battle::Unit * activeStack,
	PlayerColor playerID,
	BattleID battleID,
	BattleSide side,
	float strengthRatio,
	int simulationTurnsCount)
	:scoreEvaluator(cb->getBattle(battleID), env, strengthRatio, simulationTurnsCount),
	cachedAttack(), playerID(playerID), side(side), env(env), cb(cb), hb(hb),
	damageCache(damageCache), strengthRatio(strengthRatio), battleID(battleID), simulationTurnsCount(simulationTurnsCount)
{
	// the targets are evaluated with the cache of the caller, later turns with the copy kept here
	this->damageCache.fightsForHuman = damageCache.fightsForHuman = fightsForHuman();
	targets = std::make_unique<PotentialTargets>(activeStack, damageCache, hb);
}

std::vector<BattleHex> BattleEvaluator::getBrokenWallMoatHexes() const
{
	std::vector<BattleHex> result;

	for(EWallPart wallPart : { EWallPart::BOTTOM_WALL, EWallPart::BELOW_GATE, EWallPart::OVER_GATE, EWallPart::UPPER_WALL })
	{
		auto state = cb->getBattle(battleID)->battleGetWallState(wallPart);

		if(state != EWallState::DESTROYED)
			continue;

		auto wallHex = cb->getBattle(battleID)->wallPartToBattleHex(wallPart);
		auto moatHex = wallHex.cloneInDirection(BattleHex::LEFT);

		result.push_back(moatHex);

		moatHex = moatHex.cloneInDirection(BattleHex::LEFT);
		auto obstaclesSecondRow = cb->getBattle(battleID)->battleGetAllObstaclesOnPos(moatHex, false);

		for(auto obstacle : obstaclesSecondRow)
		{
			if(obstacle->obstacleType == CObstacleInstance::EObstacleType::MOAT)
			{
				result.push_back(moatHex);
				break;
			}
		}
	}

	return result;
}

bool BattleEvaluator::hasWorkingTowers() const
{
	return ::hasWorkingTowers(*cb->getBattle(battleID));
}

bool BattleEvaluator::wallsKeepInside(const CStack * stack) const
{
	if(stack->unitSide() != BattleSide::DEFENDER || !(hasWorkingTowers() || mustStayInsideWalls(*hb, *stack, fightsForHuman())))
		return false;

	return !hb->getUnitsIf([this](const battle::Unit * unit)
		{
			return unit->unitSide() == BattleSide::ATTACKER && !hb->battleCanShoot(unit);
		}).empty();
}

bool BattleEvaluator::fightsForHuman() const
{
	return playedByHuman(*env, playerID);
}

bool BattleEvaluator::playedByHuman(const Environment & env, PlayerColor player)
{
	const auto & players = env.game()->getStartInfo()->playerInfos;
	const auto settings = players.find(player); // neutral creatures have no entry

	return settings != players.end() && settings->second.isControlledByHuman();
}

/// Whether a damage spell the enemy hero has cast takes more from the army of the unit than its shooters take from the enemy
static bool spellsOutweighShots(const HypotheticBattle & battle, const DamageCache & cache, const battle::Unit * stack, BattleSide enemySide)
{
	// getSideHero() and not battleGetFightingHero(), which throws for the other side
	const auto * hero = battle.getSideHero(enemySide);
	if(!hero)
		return false;

	std::vector<const CSpell *> spells;
	for(const SpellID & id : battle.getUsedSpells(enemySide))
	{
		const CSpell * spell = id.toSpell();
		if(spell->isDamage() && battle.battleGetSpellCost(spell, hero) <= hero->mana)
			spells.push_back(spell);
	}

	if(spells.empty())
		return false;

	const auto owner = battle.battleGetOwner(stack);
	const auto units = battle.battleGetUnitsIf([](const battle::Unit * unit)
		{
			return unit->alive() && !unit->isTurret() && !unit->hasBonusOfType(BonusType::SIEGE_WEAPON);
		});
	float lostToSpell = 0; // one cast, on the unit of ours that loses the most
	float lostToShots = 0; // one volley of every shooter of ours

	for(const auto * unit : units)
	{
		if(battle.battleGetOwner(unit) != owner)
			continue;

		for(const auto * spell : spells)
		{
			spells::BattleCast cast(&battle, hero, spells::Mode::HERO, spell);
			const auto mechanics = spell->battleMechanics(&cast);
			if(!mechanics->isReceptive(unit))
				continue;

			// not Mechanics::adjustEffectValue(), which halves a second cast of the round: the wait lasts into later rounds
			const auto damage = spell->adjustRawDamage(hero, unit, mechanics->getEffectValue());
			lostToSpell = std::max(lostToSpell, AttackPossibility::calculateDamageReduce(unit, damage, cache));
		}

		if(!unit->canMove() || !battle.battleCanShoot(unit))
			continue;

		float bestShot = 0;
		for(const auto * enemy : units)
		{
			if(battle.battleGetOwner(enemy) == owner)
				continue;

			const auto damage = battle.battleEstimateDamage(BattleAttackInfo(unit, enemy, 0, true)).damage;
			const auto volley = (damage.min + damage.max) / 2 * unit->getTotalAttacks(true);
			bestShot = std::max(bestShot, AttackPossibility::calculateDamageReduce(enemy, volley, cache));
		}
		lostToShots += bestShot;
	}

	return lostToSpell > lostToShots;
}

bool BattleEvaluator::enemyHasToApproach(const CStack * stack) const
{
	if(fightsForHuman() || stack->canShoot() || cb->getBattle(battleID)->battleGetFortifications().wallsHealth > 0)
		return false;

	// waiting loses more to the spells of the enemy hero than it gains in shots
	if(spellsOutweighShots(*hb, damageCache, stack, CBattleInfoEssentials::otherSide(side)))
		return false;

	const auto fighters = hb->getUnitsIf([](const battle::Unit * unit)
		{
			return unit->alive() && !unit->isTurret() && !unit->hasBonusOfType(BonusType::SIEGE_WEAPON);
		});
	const auto owner = hb->battleGetOwner(stack); // differs from the side of a hypnotized unit
	bool shootingSupport = false;

	for(const auto * unit : fighters)
	{
		if(hb->battleGetOwner(unit) != owner)
		{
			if(unit->canShoot())
				return false;
		}
		else if(unit->canMove() && hb->battleCanShoot(unit)) // a blinded shooter fires nothing
		{
			shootingSupport = true;
		}
	}

	return shootingSupport;
}

bool BattleEvaluator::walksIntoSeveralEnemies(const CStack * stack, const AttackPossibility & attack, const CBattleInfoCallback & state) const
{
	// a unit that returns after the strike ends the turn on the hex it would wait on
	if(attack.attack.shooting || stack->hasBonusOfType(BonusType::RETURN_AFTER_STRIKE) || !enemyHasToApproach(stack))
		return false;

	// the unit and the enemies as they are in the state, which may follow a cast
	const auto * ours = state.battleGetUnitByID(stack->unitId());
	const auto owner = state.battleGetOwner(ours);
	const auto isEnemy = [&](const battle::Unit * unit)
	{
		return state.battleGetOwner(unit) != owner;
	};

	// a unit already in melee gains nothing by waiting, and an enemy next to an own shooter has to be attacked
	if(std::ranges::any_of(state.battleAdjacentUnits(ours), isEnemy))
		return false;

	for(const auto * unit : state.battleAdjacentUnits(attack.attack.defender))
		if(unit->canShoot() && !isEnemy(unit))
			return false;

	// a target wiped out by the attack is one attacker less
	if(attack.defenderDead)
		return false;

	const auto & attackHexes = ours->getSurroundingHexes(attack.from);
	const auto others = state.battleGetUnitsIf([&](const battle::Unit * unit)
		{
			if(!unit->alive() || !unit->canMove() || unit->hasBonusOfType(BonusType::SIEGE_WEAPON)
				|| !isEnemy(unit) || unit->unitId() == attack.attack.defender->unitId())
				return false;

			const auto reachable = state.battleGetAvailableHexes(unit, false);
			return std::ranges::any_of(attackHexes, [&](const BattleHex & hex)
				{
					return reachable.contains(hex);
				});
		});

	return others.size() >= 2;
}

float BattleEvaluator::scoreBonusEffects(const battle::Units & units, const DamageCache & cache) const
{
	float result = 0;

	for(const auto * unit : units)
	{
		const auto * before = cb->getBattle(battleID)->battleGetUnitByID(unit->unitId());

		// a unit the spell summoned or destroyed is worth what its health is worth, counted elsewhere
		if(!before || !before->alive() || !unit->alive())
			continue;

		const auto & context = cache.facing.at(unit->unitSide());
		const auto gainedPerCreature = LIBRARY->creh->getCombatValue().getAIValue(unit, context) - cache.getOriginalValue(unit);

		// stack size is taken from before the cast, so that health the spell changed is not counted twice
		const float gained = gainedPerCreature * CombatValue::stackScale(*before);
		const float forUs = unit->unitSide() == side ? gained : -gained;

		result += forUs * (forUs > 0
			? scoreEvaluator.getPositiveEffectMultiplier()
			: scoreEvaluator.getNegativeEffectMultiplier());
	}

	return result;
}

/// Whether the unit has more speed or strikes after a cast than before it, and no more attack or defense
static bool gainsOnlyForAdvancing(const battle::Unit & before, const battle::Unit & after)
{
	return (after.getMovementRange() > before.getMovementRange() || after.getTotalAttacks(false) > before.getTotalAttacks(false))
		&& after.getAttack(false) <= before.getAttack(false) && after.getDefense(false) <= before.getDefense(false);
}

/// Whether all bonuses that a simulated cast added to the unit or removed from it are bonuses of speed
static bool changesOnlySpeed(const StackWithBonuses & changes)
{
	const auto isSpeed = [](const Bonus & bonus){ return bonus.type == BonusType::STACKS_SPEED; };

	return std::ranges::all_of(changes.bonusesToAdd, isSpeed)
		&& std::ranges::all_of(changes.bonusesToUpdate, isSpeed)
		&& std::ranges::all_of(changes.bonusesToRemove, [&](const auto & bonus){ return isSpeed(*bonus); });
}

static constexpr int minTurnsToSkipRecast = 2;

/// Above this strength ratio the fight is won: no resources and no turns of units go into bonuses
static constexpr float WON_FIGHT_STRENGTH_RATIO = 4;

static bool hasLongerLastingEffect(const battle::Unit * unit, const CSpell * spell)
{
	const auto effects = unit->getBonuses(Selector::source(BonusSource::SPELL_EFFECT, BonusSourceID(spell->id)));
	return std::any_of(effects->begin(), effects->end(), [](const auto & bonus)
	{
		return (bonus->duration & BonusDuration::N_TURNS) && bonus->turnsRemain >= minTurnsToSkipRecast;
	});
}

/// Whether the changes a simulated cast recorded for the unit only refresh turns of effects it has
static bool onlyRefreshes(const CStack * unit, const StackWithBonuses & changes)
{
	// a cumulative effect is added to the unit, a countered one removed
	if(!changes.bonusesToAdd.empty() || !changes.bonusesToRemove.empty())
		return false;

	// every effect as it was cast, also those which a limiter or stacking hide or an updater copies
	const auto & held = unit->getExportedBonusList();

	return std::ranges::all_of(changes.bonusesToUpdate, [&](const Bonus & update)
	{
		const auto cast = update.sid.as<SpellWithMasteryID>();
		// those which the unit has now, also from elsewhere
		const auto visible = unit->getBonuses(Selector::source(BonusSource::SPELL_EFFECT, BonusSourceID(cast.getSpellID())));

		// as the game applies it, the cast is ignored below a higher level which reaches the unit
		if(std::any_of(visible->begin(), visible->end(), [&](const auto & effect){ return effect->sid.template as<SpellWithMasteryID>().getMastery() > cast.getMastery(); }))
			return true;

		const auto covers = [&](const std::shared_ptr<Bonus> & effect)
		{
			if(effect->source != BonusSource::SPELL_EFFECT)
				return false;

			const auto old = effect->sid.as<SpellWithMasteryID>();
			const bool sameKind = effect->type == update.type && effect->subtype == update.subtype && effect->valType == update.valType;

			if(old.getSpellID() != cast.getSpellID() || !sameKind || old.getMastery() > cast.getMastery())
				return false;
			// at the same level the game only changes the turns
			if(old.getMastery() == cast.getMastery())
				return true;

			// a lower level does the same when the values agree and the spell's config gives both levels the same effects
			const auto * spell = cast.getSpellID().toSpell();
			const auto & lower = spell->getLevelInfo(old.getMastery());
			const auto & higher = spell->getLevelInfo(cast.getMastery());
			return effect->val == update.val && effect->duration == update.duration && lower.battleEffects == higher.battleEffects
				&& lower.effects == higher.effects; // the older format
		};

		return std::any_of(held.begin(), held.end(), covers) || std::any_of(visible->begin(), visible->end(), covers);
	});
}

bool BattleEvaluator::castOnlyRefreshes(const CGHeroInstance * hero, const CSpell * spell, const battle::Target & target) const
{
	spells::BattleCast preview(cb->getBattle(battleID).get(), hero, spells::Mode::HERO, spell);
	const auto mechanics = spell->battleMechanics(&preview);
	const auto affected = mechanics->getAffectedStacks(target);
	const auto & effects = spell->getLevelInfo(mechanics->getEffectLevel()).battleEffects.Struct();

	// a heal or a teleport changes a unit without changing its bonuses
	if(affected.empty()
		|| !std::ranges::all_of(affected, [spell](const CStack * unit){ return hasLongerLastingEffect(unit, spell); })
		|| !std::ranges::all_of(effects, [](const auto & effect){ return effect.second["type"].String().ends_with("timed"); }))
		return false;

	const auto state = std::make_shared<HypotheticBattle>(env.get(), cb->getBattle(battleID));
	spells::BattleCast cast(state.get(), hero, spells::Mode::HERO, spell);
	cast.castEval(state->getServerCallback(), target);

	return std::ranges::all_of(affected, [&state](const CStack * unit)
	{
		return onlyRefreshes(unit, *state->getForUpdate(unit->unitId()));
	});
}

bool BattleEvaluator::healsOnlyATrifle(const CGHeroInstance * hero, const CSpell * spell, HypotheticBattle & state,
	const battle::Units & units, const battle::Units & bonusUnits) const
{
	spells::BattleCast preview(cb->getBattle(battleID).get(), hero, spells::Mode::HERO, spell);
	const auto mechanics = spell->battleMechanics(&preview);
	const auto & effects = spell->getLevelInfo(mechanics->getEffectLevel()).battleEffects.Struct();
	const auto isHeal = [](const auto & effect){ return effect.second["type"].String().ends_with("heal"); };
	const auto healsOrDispels = [&](const auto & effect){ return isHeal(effect) || effect.second["type"].String().ends_with("dispel"); };

	// a spell with other effects does more than give health back
	if(!std::ranges::any_of(effects, isHeal) || !std::ranges::all_of(effects, healsOrDispels))
		return false;

	// every unit adds the part it gets back of what the spell can restore to its top creature
	float restoredShare = 0;
	for(const auto * unit : units)
	{
		const auto * before = cb->getBattle(battleID)->battleGetUnitByID(unit->unitId());

		// a creature brought back is a gain of its own
		if(!before || unit->getCount() != before->getCount())
			return false;

		if(vstd::contains(bonusUnits, unit) && !state.getForUpdate(unit->unitId())->bonusesToRemove.empty())
			return false;

		const int64_t restored = unit->getAvailableHealth() - before->getAvailableHealth();
		if(restored > 0)
			restoredShare += static_cast<float>(restored) / std::min<int64_t>(unit->getMaxHealth(), mechanics->getEffectValue());
	}

	return restoredShare < 0.5f;
}

std::optional<PossibleSpellcast> BattleEvaluator::findBestCreatureSpell(const CStack * stack)
{
	if(!stack->canCast())
		return std::nullopt;

	std::vector<SpellID> spellsToCast;
	TConstBonusListPtr bl = stack->getBonusesOfType(BonusType::SPELLCASTER);

	//TODO: faerie dragon type spell should be selected by server
	SpellID creatureSpellToCast = cb->getBattle(battleID)->getRandomCastedSpell(CRandomGenerator::getDefault(), stack);

	for(const auto & bonus : *bl)
		if(!bonus->parameters && bonus->subtype.as<SpellID>().hasValue())
			spellsToCast.push_back(bonus->subtype.as<SpellID>());

	if(creatureSpellToCast.hasValue())
		spellsToCast.push_back(creatureSpellToCast);

	std::vector<PossibleSpellcast> possibleCasts;

	for(const auto spellID : spellsToCast)
	{
		const CSpell * spell = spellID.toSpell();

		if(!spell->canBeCast(cb->getBattle(battleID).get(), spells::Mode::CREATURE_ACTIVE, stack))
			continue;

		spells::BattleCast temp(cb->getBattle(battleID).get(), stack, spells::Mode::CREATURE_ACTIVE, spell);
		for(const auto & target : SpellTargetEvaluator::getViableTargets(spell->battleMechanics(&temp).get()))
		{
			// refreshing a spell that still has turns left only wastes the action
			const auto * targetUnit = !target.empty() ? cb->getBattle(battleID)->battleGetUnitByPos(target.front().hexValue, true) : nullptr;
			if(targetUnit && hasLongerLastingEffect(targetUnit, spell))
				continue;

			PossibleSpellcast ps;
			ps.dest = target;
			ps.spell = spell;
			evaluateCreatureSpellcast(stack, ps);
			possibleCasts.push_back(ps);
		}
	}

	std::sort(
		possibleCasts.begin(), possibleCasts.end(),
		[&](const PossibleSpellcast & lhs, const PossibleSpellcast & rhs)
		{
			return lhs.value > rhs.value;
		}
	);

	if(!possibleCasts.empty() && possibleCasts.front().value > 0)
		return possibleCasts.front();

	return std::nullopt;
}

bool BattleEvaluator::waitsInFirstRound(const CStack * stack) const
{
	const auto battle = cb->getBattle(battleID);

	// after good morale waited() is false again, so waiting would move the extra turn to the end of the round.
	// A unit that returns after the strike ends the turn on the hex it would wait on
	if(stack->waitedThisRound() || stack->hadMorale || battle->battleGetRound() > 1 || stack->unitSide() != BattleSide::ATTACKER
		|| battle->sideToPlayer(BattleSide::DEFENDER) != PlayerColor::NEUTRAL || battle->battleIsUnitBlocked(stack)
		|| stack->hasBonusOfType(BonusType::RETURN_AFTER_STRIKE) || !enemyHasToApproach(stack))
		return false;

	// an enemy next to an own shooter has to be attacked now
	const auto owner = battle->battleGetOwner(stack);
	return battle->battleGetStacksIf([&](const CStack * unit)
		{
			return unit->alive() && battle->battleGetOwner(unit) == owner && unit->canShoot() && battle->battleIsUnitBlocked(unit);
		}).empty();
}

BattleAction BattleEvaluator::selectStackAction(const CStack * stack)
{
	const auto action = chooseStackAction(stack);

	// A war machine's free ability takes no turn. What a script gives for it is missing from the simulation,
	// where only its price shows, so a computer player casts it as soon as the machine has a target.
	// The attack chosen above stays cached, and spells of the hero are judged against it
	if(!damageCache.fightsForHuman && !targets->possibleAttacks.empty() && stack->canCast()
		&& stack->hasBonusOfType(BonusType::SIEGE_WEAPON))
	{
		const auto abilities = stack->getBonusesOfType(BonusType::SPELLCASTER);
		for(const auto & bonus : *abilities)
		{
			const auto spellID = bonus->subtype.as<SpellID>();
			if(bonus->parameters || !spellID.hasValue())
				continue;

			const auto * spell = spellID.toSpell();
			if(spell->canCastWithoutSkip() && spell->getTargetType() == spells::AimType::NOTHING
				&& spell->canBeCast(cb->getBattle(battleID).get(), spells::Mode::CREATURE_ACTIVE, stack))
				return BattleAction::makeUnitSpell(stack, battle::Target(), spellID);
		}
	}

	const bool wipesOutTarget = action.actionType == BattleActionID::MELEE_ATTACK && cachedAttack.ap && cachedAttack.ap->defenderDead;

	if(action.actionType == BattleActionID::UNIT_SPELL || wipesOutTarget || !waitsInFirstRound(stack))
		return action;

	// spells of the hero are evaluated against this turn taken later
	cachedAttack.waited = true;
	return BattleAction::makeWait(stack);
}

BattleAction BattleEvaluator::chooseStackAction(const CStack * stack)
{
#if BATTLE_TRACE_LEVEL >= 1
	logAi->trace("Select stack action");
#endif
	//evaluate casting spell for spellcasting stack
	std::optional<PossibleSpellcast> bestSpellcast = findBestCreatureSpell(stack);

	auto moveTarget = scoreEvaluator.findMoveTowardsUnreachable(stack, *targets, damageCache, hb);
	float score = EvaluationResult::INEFFECTIVE_SCORE;
	const bool siegeDefense = !stack->canShoot() && wallsKeepInside(stack);

	if(targets->possibleAttacks.empty() && bestSpellcast.has_value() && bestSpellcast->value > moveTarget.score)
	{
		activeActionMade = true;
		return BattleAction::makeUnitSpell(stack, bestSpellcast->dest, bestSpellcast->spell->id);
	}

	if(!targets->possibleAttacks.empty())
	{
#if BATTLE_TRACE_LEVEL>=1
		logAi->trace("Evaluating attack for %s", stack->getDescription());
#endif

		auto evaluationResult = scoreEvaluator.findBestTarget(stack, *targets, damageCache, hb, siegeDefense);
		auto & bestAttack = evaluationResult.bestAttack;

		cachedAttack.ap = bestAttack;
		cachedAttack.score = evaluationResult.score;
		cachedAttack.turn = 0;
		cachedAttack.waited = evaluationResult.wait;

		// no attack is made, as when each one starts outside the walls, so no spell is scored together with one
		const bool noAttack = evaluationResult.score <= EvaluationResult::INEFFECTIVE_SCORE;
		if(noAttack)
		{
			cachedAttack = {};
			cachedAttack.refused = true;
		}

		//TODO: consider more complex spellcast evaluation, f.e. because "re-retaliation" during enemy move in same turn for melee attack etc.
		// an attack is charged for the position it ends the turn in, so casting is charged for the current one.
		// Without an attack there is no such charge to compare with
		if(bestSpellcast.has_value()
			&& (noAttack ? bestSpellcast->value > 0
				: bestSpellcast->value - AttackPossibility::riskOfStaying(stack, damageCache, hb) > bestAttack.damageDiff()))
		{
			// return because spellcast value is damage dealt and score is dps reduce
			activeActionMade = true;
			return BattleAction::makeUnitSpell(stack, bestSpellcast->dest, bestSpellcast->spell->id);
		}

		if(evaluationResult.score > score)
		{
			score = evaluationResult.score;

			logAi->debug("BattleAI: %s -> %s x %d, from %d curpos %d dist %d speed %d: +%2f -%2f = %2f",
				bestAttack.attackerState->unitType()->getJsonKey(),
				bestAttack.affectedUnits[0]->unitType()->getJsonKey(),
				bestAttack.affectedUnits[0]->getCount(),
				bestAttack.from.toInt(),
				bestAttack.attack.attacker->getPosition().toInt(),
				bestAttack.attack.chargeDistance,
				bestAttack.attack.attacker->getMovementRange(0),
				bestAttack.defenderDamageReduce,
				bestAttack.attackerDamageReduce,
				score
			);

			if (moveTarget.score <= score)
			{
				if(evaluationResult.wait)
				{
					return BattleAction::makeWait(stack);
				}
				else if(bestAttack.attack.shooting)
				{
					activeActionMade = true;
					if(bestAttack.aimsAtEmptyHex())
						return BattleAction::makeRangedAttack(stack, bestAttack.dest);
					return BattleAction::makeRangedAttack(stack, bestAttack.attack.defender);
				}
				else
				{
					if(bestAttack.collateralDamageReduce
						&& bestAttack.collateralDamageReduce >= bestAttack.defenderDamageReduce / 2
						&& score < 0)
					{
						return BattleAction::makeDefend(stack);
					}

					if(walksIntoSeveralEnemies(stack, bestAttack, *hb))
					{
						cachedAttack = {};
						cachedAttack.refused = true;
						return stack->waited() ? BattleAction::makeDefend(stack) : BattleAction::makeWait(stack);
					}

					bool isTargetOutsideFort = !hb->battleIsInsideWalls(bestAttack.from);
					if(!bestAttack.attack.shooting && isTargetOutsideFort && wallsKeepInside(stack))
					{
						logAi->trace("Evaluating exchange at %d self-defense", stack->getPosition());

						BattleAttackInfo bai(stack, stack, 0, false);
						AttackPossibility apDefend(stack->getPosition(), stack->getPosition(), bai);

						float defenseValue = scoreEvaluator.evaluateExchange(apDefend, 0, *targets, damageCache, hb);

						if((defenseValue > score && score <= 0) || (defenseValue > 2 * score && score > 0))
						{
							return BattleAction::makeDefend(stack);
						}
					}
					
					activeActionMade = true;
					return BattleActionType::makeAutomaticAttack(*cb->getBattle(battleID), *stack, bestAttack.attack.defenderPos, bestAttack.from);
				}
			}
		}
	}

	//ThreatMap threatsToUs(stack); // These lines may be useful but they are't used in the code.
	// meeting the enemy half way would give up the shots it takes while walking
	if(targets->possibleAttacks.empty() && enemyHasToApproach(stack))
	{
		cachedAttack.refused = true;
		return stack->waited() ? BattleAction::makeDefend(stack) : BattleAction::makeWait(stack);
	}

	if(moveTarget.score > score)
	{
		score = moveTarget.score;
		cachedAttack = {};
		cachedAttack.ap = moveTarget.cachedAttack;
		cachedAttack.score = score;
		cachedAttack.turn = moveTarget.turnsToReach;

		if(stack->waited())
		{
			logAi->debug(
				"Moving %s towards hex %s[%d], score: %2f",
				stack->getDescription(),
				moveTarget.cachedAttack->attack.defender->getDescription(),
				moveTarget.cachedAttack->attack.defender->getPosition(),
				moveTarget.score);

			const auto primaryTargetHexes = moveTarget.cachedAttack->attack.defender->getAttackableHexes(stack);

			return stopShortOfNeutrals(stack, strikeInsteadOfBeingStruck(stack, goTowardsNearest(stack, moveTarget.positions, *targets, primaryTargetHexes)));
		}
		else
		{
			cachedAttack.waited = true;

			return BattleAction::makeWait(stack);
		}
	}

	// an area shooter of a computer player holds a shot which would hurt its own side more
	const bool holdsItsShot = !damageCache.fightsForHuman && stack->hasBonusOfType(BonusType::SPELL_LIKE_ATTACK)
		&& cb->getBattle(battleID)->battleCanShoot(stack);

	if(score <= EvaluationResult::INEFFECTIVE_SCORE
		&& !holdsItsShot
		&& !stack->hasBonusOfType(BonusType::FLYING)
		&& stack->getMovementRange(0) != 0
		&& stack->unitSide() == BattleSide::ATTACKER
	   && cb->getBattle(battleID)->battleGetFortifications().hasMoat)
	{
		auto brokenWallMoat = getBrokenWallMoatHexes();

		if(brokenWallMoat.size())
		{
			if(stack->doubleWide() && vstd::contains(brokenWallMoat, stack->getPosition()))
			{
				// step out of the moat - but only if the engine actually allows standing there,
				// otherwise the server rejects our action and the stack stays active forever
				const auto sideStep = stack->getPosition().cloneInDirection(BattleHex::RIGHT);
				const auto availableHexes = cb->getBattle(battleID)->battleGetAvailableHexes(stack, false);

				if(availableHexes.contains(sideStep))
				{
					activeActionMade = true;
					return BattleAction::makeMove(stack, sideStep);
				}
			}
			else
			{
				activeActionMade = true;
				return goTowardsNearest(stack, brokenWallMoat, *targets, brokenWallMoat);
			}
		}
	}

	return stack->waited() ?  BattleAction::makeDefend(stack) : BattleAction::makeWait(stack);
}

uint64_t timeElapsed(std::chrono::time_point<std::chrono::steady_clock> start)
{
	auto end = std::chrono::steady_clock::now();

	return std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
}

BattleAction BattleEvaluator::moveOrAttack(
	const CStack * stack,
	const BattleHex & movementTarget,
	const PotentialTargets & potentialTargets,
	const BattleHexArray & allowedAttackOrigins)
{
	float bestAttackValue = 0.0f;
	std::optional<AttackPossibility> attackOnTheWay;

	for(const auto & target : potentialTargets.possibleAttacks)
	{
		if(!target.attack.shooting
			&& (target.from == movementTarget || allowedAttackOrigins.contains(target.from))
			&& target.attackValue() > bestAttackValue)
		{
			bestAttackValue = target.attackValue();
			attackOnTheWay = target;
		}
	}

	if(attackOnTheWay)
	{
		activeActionMade = true;
		return BattleActionType::makeAutomaticAttack(*cb->getBattle(battleID), *stack, attackOnTheWay->attack.defender->getPosition(), attackOnTheWay->from);
	}
	else
	{
		if(stack->position == movementTarget)
			return BattleAction::makeDefend(stack);
		else
			return BattleAction::makeMove(stack, movementTarget);
	}
}

BattleAction BattleEvaluator::strikeInsteadOfBeingStruck(const CStack * stack, const BattleAction & move)
{
	if(fightsForHuman() || move.actionType != BattleActionID::MOVE)
		return move;

	const auto battle = cb->getBattle(battleID);
	const auto strikes = battle->battleEstimateOpportunityAttacks(stack, move.getTarget(battle.get()).at(0).hexValue);

	if(strikes.strikers.empty())
		return move;

	// the move deals no damage this turn, so an allowed attack that costs less than the free strike is better
	const bool insideOnly = !stack->canShoot() && mustStayInsideWalls(*hb, *stack, false); // as findBestTarget does
	const auto attack = std::ranges::find_if(targets->possibleAttacks, [&](const AttackPossibility & ap)
		{
			return !ap.attack.shooting
				&& ap.opportunityDamageReduce == 0
				&& (!insideOnly || battle->battleIsInsideWalls(ap.from))
				&& (ap.from == stack->getPosition() || !scoreEvaluator.checkPositionBlocksOurStacks(*hb, stack, ap.from));
		});

	const auto & range = strikes.damage.damage;
	const int64_t strikeDamage = std::min<int64_t>((range.min + range.max) / 2, stack->getAvailableHealth());

	if(attack == targets->possibleAttacks.end()
		|| attack->damageDiff() <= -AttackPossibility::calculateDamageReduce(stack, strikeDamage, damageCache))
		return move;

	activeActionMade = true;
	return BattleActionType::makeAutomaticAttack(*battle, *stack, attack->attack.defender->getPosition(), attack->from);
}

BattleAction BattleEvaluator::stopShortOfNeutrals(const CStack * stack, const BattleAction & move) const
{
	const auto battle = cb->getBattle(battleID);

	// quick combat of a human player gets fewer tactics, and only neutrals are certain to come closer
	if(move.actionType != BattleActionID::MOVE || fightsForHuman() || stack->unitSide() != BattleSide::ATTACKER || stack->canShoot()
		|| battle->sideToPlayer(BattleSide::DEFENDER) != PlayerColor::NEUTRAL || battle->battleGetFortifications().wallsHealth > 0)
		return move;

	// the shorter walk could end in a fire wall or another obstacle that the original walk avoids
	if(std::ranges::any_of(hb->battleGetAllObstacles(), [](const auto & obstacle) { return obstacle->triggersEffects(); }))
		return move;

	const auto owner = battle->battleGetOwner(stack);
	const auto enemies = battle->battleGetStacksIf([&](const CStack * unit)
		{
			return unit->alive() && battle->battleGetOwner(unit) != owner;
		});

	// shooters keep shooting, so waiting for them gains nothing
	if(std::ranges::any_of(enemies, [](const CStack * unit) { return unit->canShoot(); }))
		return move;

	BattleHexArray enemyReach;
	for(const auto * enemy : enemies)
		if(enemy->canMove())
			enemyReach.insert(battle->battleGetAvailableHexes(enemy, false));

	const auto isReached = [&](const BattleHex & position)
	{
		return std::ranges::any_of(stack->getSurroundingHexes(position), [&](const BattleHex & hex) { return enemyReach.contains(hex); });
	};
	const auto destination = move.getTarget(battle.get()).at(0).hexValue;

	if(!isReached(destination) || isReached(stack->getPosition()))
		return move;

	auto best = stack->getPosition();
	for(const auto & hex : battle->battleGetAvailableHexes(stack, false))
		if(BattleHex::getDistance(hex, destination) < BattleHex::getDistance(best, destination) && !isReached(hex))
			best = hex;

	return best == stack->getPosition() ? BattleAction::makeDefend(stack) : BattleAction::makeMove(stack, best);
}

BattleAction BattleEvaluator::goTowardsNearest(
	const CStack * stack,
	const BattleHexArray & movementTargets,
	const PotentialTargets & potentialTargets,
	const BattleHexArray & finalDestinationHexes)
{
	auto reachability = cb->getBattle(battleID)->getReachability(stack);
	auto avHexes = cb->getBattle(battleID)->battleGetAvailableHexes(reachability, stack, false);

	if (mustStayInsideWalls(*hb, *stack, fightsForHuman()))
	{
		avHexes.eraseIf([&](const BattleHex & hex)
		{
			return !cb->getBattle(battleID)->battleIsInsideWalls(hex);
		});
	}

	if(avHexes.empty() || movementTargets.empty()) //we are blocked or dest is blocked
	{
		return BattleAction::makeDefend(stack);
	}

	BattleHexArray sortedMovementTargets = movementTargets;

	sortedMovementTargets.sort([&reachability](const BattleHex & h1, const BattleHex & h2) -> bool
		{
			return reachability.distances[h1.toInt()] < reachability.distances[h2.toInt()];
		});

	BattleHex nearestMovementTarget = sortedMovementTargets.front();

	if(reachability.distances[nearestMovementTarget.toInt()] > GameConstants::BFIELD_SIZE)
	{
		logAi->trace("No reachable hexes.");
		return BattleAction::makeDefend(stack);
	}

	auto moveOrAttackTowards = [&](const BattleHex & movementDestination) -> BattleAction
	{
		BattleHexArray allowedAttackOrigins;
		const auto movementRange = stack->getMovementRange(0);

		if(movementRange == 0)
			return moveOrAttack(stack, movementDestination, potentialTargets);

		ReachabilityInfo::TDistances remainingDistances;
		remainingDistances.fill(ReachabilityInfo::INFINITE_DIST);

		// The closest final destination may change after taking a useful target on the way.
		for(const auto & finalDestinationHex : finalDestinationHexes)
		{
			if(!reachability.isReachable(finalDestinationHex))
				continue;

			BattleHexArray knownAccessible = stack->getHexes();
			knownAccessible.insert(battle::Unit::getHexes(
				finalDestinationHex,
				stack->doubleWide(),
				stack->unitSide()));

			ReachabilityInfo::Parameters targetParams(stack, finalDestinationHex);
			targetParams.knownAccessible = &knownAccessible;
			auto targetReachability = cb->getBattle(battleID)->getReachability(targetParams);

			for(size_t i = 0; i < remainingDistances.size(); ++i)
				remainingDistances[i] = std::min(remainingDistances[i], targetReachability.distances[i]);
		}

		const auto movementDistance = remainingDistances[movementDestination.toInt()];
		const auto turnsAfterMovement = (movementDistance + movementRange - 1) / movementRange;

		for(const auto & target : potentialTargets.possibleAttacks)
		{
			if(target.attack.shooting
				|| !avHexes.contains(target.from)
				|| remainingDistances[target.from.toInt()] == ReachabilityInfo::INFINITE_DIST
				|| scoreEvaluator.checkPositionBlocksOurStacks(*hb, stack, target.from))
				continue;

			const auto distanceAfterAttack = remainingDistances[target.from.toInt()];
			const auto turnsAfterAttack = (distanceAfterAttack + movementRange - 1) / movementRange;

			// The attack origin must not delay arrival at the final destination.
			if(turnsAfterAttack <= turnsAfterMovement)
			{
				allowedAttackOrigins.insert(target.from);
			}
		}

		return moveOrAttack(stack, movementDestination, potentialTargets, allowedAttackOrigins);
	};

	// this turn
	for(const auto & hex : sortedMovementTargets)
	{
		if(avHexes.contains(hex))
		{
			return moveOrAttackTowards(hex);
		}

		if(stack->coversPos(hex))
		{
			logAi->warn("Warning: already standing on neighbouring hex!");
			//We shouldn't even be here...
			return BattleAction::makeDefend(stack);
		}
	}

	// not this turn
	scoreEvaluator.updateReachabilityMap(hb);

	if(stack->hasBonusOfType(BonusType::FLYING))
	{
		BattleHexArray obstacleHexes;

		const auto & obstacles = hb->battleGetAllObstacles();

		for (const auto & obst : obstacles) 
		{
			if(obst->triggersEffects())
			{
				auto triggerAbility =  LIBRARY->spells()->getById(obst->getTrigger());
				auto triggerIsNegative = triggerAbility->isNegative() || triggerAbility->isDamage();

				if(triggerIsNegative)
					obstacleHexes.insert(obst->getAffectedTiles());
			}
		}
		// Flying stack doesn't go hex by hex, so we can't backtrack using predecessors.
		// We just check all available hexes and pick the one closest to the target.
		auto nearestAvailableHex = vstd::minElementByFun(avHexes, [this, &nearestMovementTarget, &stack, &obstacleHexes](const BattleHex & hex) -> int
		{
			const int NEGATIVE_OBSTACLE_PENALTY = 100; // avoid landing on negative obstacle (moat, fire wall, etc)
			const int BLOCKED_STACK_PENALTY = 100; // avoid landing on moat

			auto distance = BattleHex::getDistance(nearestMovementTarget, hex);

			if(obstacleHexes.contains(hex))
				distance += NEGATIVE_OBSTACLE_PENALTY;

			return scoreEvaluator.checkPositionBlocksOurStacks(*hb, stack, hex) ? BLOCKED_STACK_PENALTY + distance : distance;
		});

		return moveOrAttackTowards(*nearestAvailableHex);
	}
	else
	{
		BattleHex currentDest = nearestMovementTarget;

		while(true)
		{
			if(!currentDest.isValid())
			{
				return BattleAction::makeDefend(stack);
			}

			if(avHexes.contains(currentDest)
				&& !scoreEvaluator.checkPositionBlocksOurStacks(*hb, stack, currentDest))
			{
				return moveOrAttackTowards(currentDest);
			}

			currentDest = reachability.predecessors[currentDest.toInt()];
		}
	}
	
	logAi->error("We should either detect that hexes are unreachable or make a move!");
	return BattleAction::makeDefend(stack);
}

static constexpr std::array<EWallPart, 5> passableWallParts = {
	EWallPart::BOTTOM_WALL, EWallPart::BELOW_GATE, EWallPart::OVER_GATE, EWallPart::UPPER_WALL, EWallPart::GATE
};

/// Whether any of wall parts that block the way into town is in a different state in the two battles
static bool wallsChanged(const CBattleInfoCallback & before, const CBattleInfoCallback & after)
{
	return std::ranges::any_of(passableWallParts, [&](EWallPart part){ return before.battleGetWallState(part) != after.battleGetWallState(part); });
}

bool BattleEvaluator::wallsBreached(const CBattleInfoCallback & battle)
{
	return std::ranges::any_of(passableWallParts, [&](EWallPart part){ return battle.battleGetWallState(part) == EWallState::DESTROYED; });
}

float BattleEvaluator::breachValue() const
{
	const auto battle = cb->getBattle(battleID);

	if(side != BattleSide::ATTACKER || battle->getAttackableWallParts().empty() || wallsBreached(*battle))
		return 0;

	auto context = LIBRARY->creh->getCombatValue().averageBattle();
	context.expiringByAttack = !damageCache.fightsForHuman;

	uint64_t ourArmy = 0;
	uint64_t walkers = 0;
	float enemyArmy = 0;

	for(const auto * unit : battle->battleGetUnitsIf([](const battle::Unit * u){ return u->alive() && !u->hasBonusOfType(BonusType::SIEGE_WEAPON); }))
	{
		if(unit->unitSide() != side)
		{
			enemyArmy += AttackPossibility::calculateDamageReduce(unit, unit->getAvailableHealth(), damageCache);
			continue;
		}

		const auto value = unit->estimateCombatValue(context);
		ourArmy += value;
		if(!unit->isShooter() && !unit->hasBonusOfType(BonusType::FLYING))
			walkers += value;
	}

	return ourArmy == 0 ? 0 : enemyArmy * walkers / ourArmy;
}

bool BattleEvaluator::canCastSpell()
{
	auto hero = cb->getBattle(battleID)->battleGetMyHero();
	if(!hero)
		return false;

	const auto problem = cb->getBattle(battleID)->battleCanCastSpell(hero, spells::Mode::HERO);
	// orders are of no magic level, so a block of all magic does not stop them
	return problem == ESpellCastProblem::OK || (problem == ESpellCastProblem::MAGIC_IS_BLOCKED && hero->canGiveOrders());
}

bool BattleEvaluator::maySpendResources(const CGHeroInstance * hero, const CSpell * spell) const
{
	const ResourceSet & price = hero->getSpellResourceCost(spell);
	if(!price.nonZero())
		return true;

	// quick combat and auto-fight do not spend the resources of a human player, and a won fight needs no help
	if(fightsForHuman() || strengthRatio > WON_FIGHT_STRENGTH_RATIO)
		return false;

	const auto battle = cb->getBattle(battleID);
	if(battle->sideToPlayer(battle->otherSide(side)) != PlayerColor::NEUTRAL)
		return true;

	// against neutrals the resources for the town come first
	static constexpr int COMMON_RESERVE = 10;
	static constexpr int RARE_RESERVE = 5;
	const ResourceSet & stock = env->game()->getPlayerState(playerID)->resources;
	for(const auto & resource : LIBRARY->resourceTypeHandler->getAllObjects())
	{
		const int reserve = resource == GameResID::WOOD || resource == GameResID::ORE ? COMMON_RESERVE : RARE_RESERVE;
		if(price[resource] && stock[resource] - price[resource] < reserve)
			return false;
	}
	return true;
}

bool BattleEvaluator::attemptCastingSpell(const CStack * activeStack)
{
	auto hero = cb->getBattle(battleID)->battleGetMyHero();
	if(!hero)
		return false;

	LOGL("Casting spells sounds like fun. Let's see...");
	//Get all spells we can cast
	std::vector<const CSpell*> possibleSpells;

	for (auto const & s : LIBRARY->spellh->getObjects())
		if (s->canBeCast(cb->getBattle(battleID).get(), spells::Mode::HERO, hero) && maySpendResources(hero, s))
			possibleSpells.push_back(s);

	LOGFL("I can cast %d spells.", possibleSpells.size());

	// quick combat and auto-fight of a human player give no orders, the hero strike included, and counter no spell
	const bool forHuman = fightsForHuman();

	vstd::erase_if(possibleSpells, [forHuman](const CSpell *s)
	{
		return spellType(s) != SpellTypes::BATTLE || (forHuman && s->isHeroOrder());
	});

	LOGFL("I know how %d of them works.", possibleSpells.size());

	//Get viable spell-target pairs
	std::vector<PossibleSpellcast> possibleCasts;
	for(auto spell : possibleSpells)
	{
		if(spell->isHeroOrder() && spell->getHeroOrder()->imbueArrows)
		{
			addArrowCasts(possibleCasts, spell, hero);
			continue;
		}

		spells::BattleCast temp(cb->getBattle(battleID).get(), hero, spells::Mode::HERO, spell);

		for(const auto & target : SpellTargetEvaluator::getViableTargets(spell->battleMechanics(&temp).get()))
		{
			// the simulation rates the turns a recast adds as a gain, even when the battle will end before them
			if(!damageCache.fightsForHuman && !spell->isDamage() && castOnlyRefreshes(hero, spell, target))
				continue;

			PossibleSpellcast ps;
			ps.dest = target;
			ps.spell = spell;
			possibleCasts.push_back(ps);
		}
	}
	LOGFL("Found %d spell-target combinations.", possibleCasts.size());
	using ValueMap = PossibleSpellcast::ValueMap;

	auto evaluateQueue = [&](ValueMap & values, const std::vector<battle::Units> & queue, std::shared_ptr<HypotheticBattle> state, size_t minTurnSpan, bool * enemyHadTurnOut) -> bool
	{
		bool firstRound = true;
		bool enemyHadTurn = false;
		size_t ourTurnSpan = 0;

		bool stop = false;

		for(auto & round : queue)
		{
			if(!firstRound)
				state->nextRound();
			for(auto unit : round)
			{
				if(!vstd::contains(values, unit->unitId()))
					values[unit->unitId()] = 0;

				if(!unit->alive())
					continue;

				if(state->battleGetOwner(unit) != playerID)
				{
					enemyHadTurn = true;

					if(!firstRound || state->battleCastSpells(unit->unitSide()) == 0)
					{
						//enemy could counter our spell at this point
						//anyway, we do not know what enemy will do
						//just stop evaluation
						stop = true;
						break;
					}
				}
				else if(!enemyHadTurn)
				{
					ourTurnSpan++;
				}

				state->nextTurn(unit->unitId(), BattleUnitTurnReason::TURN_QUEUE);

				PotentialTargets potentialTargets(unit, damageCache, state);

				if(!potentialTargets.possibleAttacks.empty())
				{
					AttackPossibility attackPossibility = potentialTargets.bestAction();

					auto stackWithBonuses = state->getForUpdate(unit->unitId());
					*stackWithBonuses = *attackPossibility.attackerState;

					if(attackPossibility.defenderDamageReduce > 0)
					{
						stackWithBonuses->removeUnitBonus(Bonus::UntilAttack);
						stackWithBonuses->removeUnitBonus(Bonus::UntilOwnAttack);
					}
					if(attackPossibility.attackerDamageReduce > 0 || attackPossibility.opportunityDamageReduce > 0)
						stackWithBonuses->removeUnitBonus(Bonus::UntilBeingAttacked);

					for(auto affected : attackPossibility.affectedUnits)
					{
						stackWithBonuses = state->getForUpdate(affected->unitId());
						*stackWithBonuses = *affected;

						if(attackPossibility.defenderDamageReduce > 0)
							stackWithBonuses->removeUnitBonus(Bonus::UntilBeingAttacked);
						if(attackPossibility.attackerDamageReduce > 0 && attackPossibility.attack.defender->unitId() == affected->unitId())
							stackWithBonuses->removeUnitBonus(Bonus::UntilAttack);
					}

					// those among the affected units have spent the retaliation in the state copied above
					for(const auto unitId : attackPossibility.opportunityStrikers)
					{
						const bool copied = std::ranges::any_of(attackPossibility.affectedUnits,
							[unitId](const auto & affected) { return affected->unitId() == unitId; });

						if(!copied && state->getForUpdate(unitId)->ableToRetaliate())
							state->getForUpdate(unitId)->afterAttack(false, true);
					}
				}

				auto bav = potentialTargets.bestActionValue();

				//best action is from effective owner`s point if view, we need to convert to our point if view
				if(state->battleGetOwner(unit) != playerID)
					bav = -bav;
				values[unit->unitId()] += bav;
			}

			firstRound = false;

			if(stop)
				break;
		}

		if(enemyHadTurnOut)
			*enemyHadTurnOut = enemyHadTurn;

		return ourTurnSpan >= minTurnSpan;
	};

	ValueMap valueOfStack;
	ValueMap healthOfStack;

	TStacks all = cb->getBattle(battleID)->battleGetAllStacks(false);

	size_t ourRemainingTurns = 0;

	for(auto unit : all)
	{
		healthOfStack[unit->unitId()] = unit->getAvailableHealth();
		valueOfStack[unit->unitId()] = 0;

		if(cb->getBattle(battleID)->battleGetOwner(unit) == playerID && unit->canMove() && !unit->moved())
			ourRemainingTurns++;
	}

	LOGFL("I have %d turns left in this round", ourRemainingTurns);

	const bool castNow = ourRemainingTurns <= 1;
	const float breachScore = breachValue();

	if(castNow)
		print("I should try to cast a spell now");
	else
		print("I could wait better moment to cast a spell");

	auto amount = all.size();

	std::vector<battle::Units> turnOrder;

	cb->getBattle(battleID)->battleGetTurnOrder(turnOrder, amount, 2); //no more than 1 turn after current, each unit at least once

	{
		bool enemyHadTurn = false;

		auto state = std::make_shared<HypotheticBattle>(env.get(), cb->getBattle(battleID));

		evaluateQueue(valueOfStack, turnOrder, state, 0, &enemyHadTurn);

		if(!enemyHadTurn)
		{
			auto battleIsFinishedOpt = state->battleIsFinished();

			if(battleIsFinishedOpt)
			{
				print("No need to cast a spell. Battle will finish soon.");
				return false;
			}
		}
	}

	// an order uses up mana, zeal or its one use, so it too waits for the check above
	if(!forHuman && tryCounterspell(hero))
		return true;
	if(possibleCasts.empty())
		return false;

	// whether the unit has no attack, or refuses its best one as chooseStackAction() does
	const auto staysInPlace = [&](const CStack * unit, DamageCache & cache, const std::shared_ptr<HypotheticBattle> & state)
	{
		PotentialTargets unitTargets(unit, cache, state);

		if(unitTargets.possibleAttacks.empty())
			return true;

		BattleExchangeEvaluator evaluator(state, env, strengthRatio, simulationTurnsCount);
		return walksIntoSeveralEnemies(unit, evaluator.findBestTarget(unit, unitTargets, cache, state).bestAttack, *state);
	};

	// units of ours that stay in place and let the enemy come
	std::set<uint32_t> standing;
	for(const auto * unit : all)
		if(unit->alive() && cb->getBattle(battleID)->battleGetOwner(unit) == playerID && enemyHasToApproach(unit)
			&& staysInPlace(unit, damageCache, hb))
			standing.insert(unit->unitId());

	// such a unit attacks only from inside the walls
	const bool keptInside = !activeStack->canShoot() && wallsKeepInside(activeStack);

	CStopWatch timer;

	// the attack chosen for the unit, made in the state that a cast leaves behind
	const auto scoreCachedAttack = [&](const std::shared_ptr<HypotheticBattle> & state, DamageCache & cache) -> float
	{
		auto updatedAttacker = state->getForUpdate(cachedAttack.ap->attack.attacker->unitId());
		auto updatedDefender = state->getForUpdate(cachedAttack.ap->attack.defender->unitId());
		auto updatedBai = BattleAttackInfo(
			updatedAttacker.get(),
			updatedDefender.get(),
			cachedAttack.ap->attack.chargeDistance,
			cachedAttack.ap->attack.shooting);
		if(cachedAttack.ap->aimsAtEmptyHex())
			updatedBai.defenderPos = cachedAttack.ap->dest;

		auto updatedAttack = AttackPossibility::evaluate(updatedBai, cachedAttack.ap->from, cache, state);

		BattleExchangeEvaluator innerEvaluator(scoreEvaluator);

		// the exchange would credit a unit that can not get there with attacks in the following turns
		return updatedAttack.moveFails
			? updatedAttack.damageDiff(innerEvaluator.getPositiveEffectMultiplier(), innerEvaluator.getNegativeEffectMultiplier())
			: innerEvaluator.evaluateExchange(updatedAttack, cachedAttack.turn, *targets, cache, state);
	};

#if BATTLE_TRACE_LEVEL >= 1
	tbb::blocked_range<size_t> r(0, possibleCasts.size());
#else
	tbb::parallel_for(tbb::blocked_range<size_t>(0, possibleCasts.size()), [&](const tbb::blocked_range<size_t> & r)
		{
#endif
			for(auto i = r.begin(); i != r.end(); i++)
			{
				auto & ps = possibleCasts[i];

#if BATTLE_TRACE_LEVEL >= 1
				if(ps.dest.empty())
					logAi->trace("Evaluating %s", ps.spell->getNameTranslated());
				else
				{
					auto psFirst = ps.dest.front();
					auto strWhere = psFirst.unitValue ? psFirst.unitValue->getDescription() : std::to_string(psFirst.hexValue.toInt());

					logAi->trace("Evaluating %s at %s", ps.spell->getNameTranslated(), strWhere);
				}
#endif

				auto state = std::make_shared<HypotheticBattle>(env.get(), cb->getBattle(battleID));

				if(ps.imbuedSpell.hasValue())
				{
					evaluateArrows(*state, hero, ps.imbuedSpell);
				}
				else
				{
					spells::BattleCast cast(state.get(), hero, spells::Mode::HERO, ps.spell);
					cast.castEval(state->getServerCallback(), ps.dest);
				}

				auto allUnits = state->battleGetUnitsIf([](const battle::Unit * u) -> bool { return u->isValidTarget(true); });

				// a shooter of ours with an enemy to shoot at fires from where it stands and does not use more speed.
				// Speed sets the turn order too: that is given up here, so that no mana goes into it
				const auto gainsOnlyUnusedSpeed = [&](const battle::Unit * unit)
				{
					const auto * original = cb->getBattle(battleID)->battleGetUnitByID(unit->unitId());
					return original && unit->getMovementRange() > original->getMovementRange() && state->battleGetOwner(unit) == playerID
						&& changesOnlySpeed(*state->getForUpdate(unit->unitId()))
						// out of a limited shooting range the unit has to walk
						&& std::ranges::any_of(allUnits, [&](const battle::Unit * target)
						{
							// an area shot may aim at empty hexes, then battleCanShoot() accepts any hex in range
							return target->isValidTarget() && !target->isInvincible() && state->battleMatchOwner(unit, target)
								&& state->battleCanShoot(unit, target->getPosition());
						});
				};

				auto needFullEval = vstd::contains_if(allUnits, [&](const battle::Unit * u) -> bool
					{
						auto original = cb->getBattle(battleID)->battleGetUnitByID(u->unitId());
						return  !original || (u->getMovementRange() != original->getMovementRange() && !gainsOnlyUnusedSpeed(u));
					});

				DamageCache safeCopy = damageCache;
				DamageCache innerCache(&safeCopy);

				innerCache.buildDamageCache(state, side);

				if(cachedAttack.ap && cachedAttack.waited)
				{
					state->makeWait(activeStack);
				}

				float stackActionScore = 0;
				float damageToHostilesScore = 0;
				float damageToFriendliesScore = 0;
				// speed and strikes add nothing to a unit that stays in place, unless after the cast it attacks
				auto bonusUnits = allUnits;
				vstd::erase_if(bonusUnits, [&](const battle::Unit * unit)
					{
						if(gainsOnlyUnusedSpeed(unit))
							return true;

						if(!standing.contains(unit->unitId()))
							return false;

						const auto * before = cb->getBattle(battleID)->battleGetStackByID(unit->unitId());
						return gainsOnlyForAdvancing(*before, *unit) && staysInPlace(before, innerCache, state);
					});
				float bonusEffectsScore = scoreBonusEffects(bonusUnits, innerCache);

				if(cachedAttack.refused)
				{
					// the refused march or attack is no gain of the cast, an attack that the cast makes possible is
					stackActionScore = EvaluationResult::INEFFECTIVE_SCORE;

					PotentialTargets innerTargets(activeStack, innerCache, state);

					if(!innerTargets.possibleAttacks.empty())
					{
						BattleExchangeEvaluator innerEvaluator(state, env, strengthRatio, simulationTurnsCount);
						const auto best = innerEvaluator.findBestTarget(activeStack, innerTargets, innerCache, state, keptInside);

						if(!walksIntoSeveralEnemies(activeStack, best.bestAttack, *state))
							stackActionScore = best.score;
					}
				}
				else if(needFullEval || !cachedAttack.ap)
				{
#if BATTLE_TRACE_LEVEL >= 1
					logAi->trace("Full evaluation is started due to stack speed affected.");
#endif

					PotentialTargets innerTargets(activeStack, innerCache, state);
					BattleExchangeEvaluator innerEvaluator(state, env, strengthRatio, simulationTurnsCount);

					innerEvaluator.updateReachabilityMap(state);

					auto moveTarget = innerEvaluator.findMoveTowardsUnreachable(activeStack, innerTargets, innerCache, state);

					if(!innerTargets.possibleAttacks.empty())
					{
						auto newStackAction = innerEvaluator.findBestTarget(activeStack, innerTargets, innerCache, state, keptInside);

						stackActionScore = std::max(moveTarget.score, newStackAction.score);
					}
					else
					{
						stackActionScore = moveTarget.score;
					}
				}
				else
				{
					stackActionScore = scoreCachedAttack(state, innerCache);
				}
				for(const auto & unit : allUnits)
				{
					if(!unit->isValidTarget(true))
						continue;

					auto newHealth = unit->getAvailableHealth();
					auto oldHealth = vstd::find_or(healthOfStack, unit->unitId(), 0); // old health value may not exist for newly summoned units

					if(oldHealth != newHealth)
					{
						auto damage = std::abs(oldHealth - newHealth);
						auto originalDefender = cb->getBattle(battleID)->battleGetUnitByID(unit->unitId());
						const battle::Unit * valuationUnit = newHealth > oldHealth || !originalDefender || !originalDefender->alive()
							? unit
							: originalDefender;

						auto dpsReduce = AttackPossibility::calculateDamageReduce(
							valuationUnit,
							damage,
							innerCache);

						auto ourUnit = unit->unitSide() == side ? 1 : -1;
						auto goodEffect = newHealth > oldHealth ? 1 : -1;

						if(ourUnit * goodEffect == 1)
						{
							auto isMagical = state->getForUpdate(unit->unitId())->summoned
								|| unit->isClone()
								|| unit->isGhost();

							// healing a conjured unit of ours buys nothing, it leaves when the battle ends
							if(ourUnit == 1 && isMagical)
								continue;

							damageToHostilesScore += dpsReduce * scoreEvaluator.getPositiveEffectMultiplier();
						}
						else
						{
							// discourage AI making collateral damage with spells. The weaker side values its own losses
							// less to trade more, but for a computer player not for less than the enemy's
							float lossWeight = 4 * scoreEvaluator.getNegativeEffectMultiplier();
							if(!forHuman)
								vstd::amax(lossWeight, scoreEvaluator.getPositiveEffectMultiplier());
							damageToFriendliesScore -= dpsReduce * lossWeight;
						}

#if BATTLE_TRACE_LEVEL >= 1
						// Ensure ps.dest is not empty before accessing the first element
						if (!ps.dest.empty()) 
						{
							logAi->trace(
								"Spell %s to %d affects %s (%d), dps: %2f oldHealth: %d newHealth: %d",
								ps.spell->getNameTranslated(),
								ps.dest.at(0).hexValue.toInt(),  // Safe to access .at(0) now
								unit->creatureId().toCreature()->getNameSingularTranslated(),
								unit->getCount(),
								dpsReduce,
								oldHealth,
								newHealth);
						}
						else 
						{
							// Handle the case where ps.dest is empty
							logAi->trace(
								"Spell %s has no destination, affects %s (%d), dps: %2f oldHealth: %d newHealth: %d",
								ps.spell->getNameTranslated(),
								unit->creatureId().toCreature()->getNameSingularTranslated(),
								unit->getCount(),
								dpsReduce,
								oldHealth,
								newHealth);
						}
#endif
					}
				}

				if (vstd::isAlmostEqual(stackActionScore, static_cast<float>(EvaluationResult::INEFFECTIVE_SCORE)))
				{
					ps.value = damageToFriendliesScore + damageToHostilesScore + bonusEffectsScore;
				}
				else
				{
					ps.value = stackActionScore + damageToFriendliesScore + damageToHostilesScore + bonusEffectsScore;
				}

				// simulation is too short to see walking units getting through, so value the breach itself
				if(breachScore > 0 && wallsChanged(*cb->getBattle(battleID), *state))
				{
					ps.value += breachScore;
					breachCastFound = true;
				}

				// a cast which leaves only the enemy with troops loses the battle, whatever it kills.
				// Count on the enemy being reborn, and on our own rebirth only when it is certain
				for(const auto * unit : allUnits)
				{
					const auto * before = cb->getBattle(battleID)->battleGetUnitByID(unit->unitId());

					if(unit->alive() || !before || !before->alive() || !mayBeReborn(unit, unit->unitSide() == side))
						continue;

					auto reborn = state->getForUpdate(unit->unitId());

					// clones, summons and disintegrated stacks are removed when they die
					if(reborn->ghostPending)
						continue;

					int64_t health = reborn->getMaxHealth();
					reborn->heal(health, EHealLevel::RESURRECT, EHealPower::PERMANENT);
				}

				if(!forHuman && state->battleIsFinished() == CBattleInfoEssentials::otherSide(side))
					ps.value = std::numeric_limits<float>::lowest();

				if(!ps.imbuedSpell.hasValue() && healsOnlyATrifle(hero, ps.spell, *state, allUnits, bonusUnits))
					ps.value = std::numeric_limits<float>::lowest();

#if BATTLE_TRACE_LEVEL >= 1
				logAi->trace("Total score for %s: %2f (action: %2f, friedly damage: %2f, hostile damage: %2f, bonuses: %2f)", ps.spell->getJsonKey(), ps.value, stackActionScore, damageToFriendliesScore, damageToHostilesScore, bonusEffectsScore);
#endif
			}
#if BATTLE_TRACE_LEVEL == 0
		});
#endif

	LOGFL("Evaluation took %d ms", timer.getDiff());

	float baselineScore = cachedAttack.score;

	// casts are scored with the turn taken after the wait, so what they have to beat is scored the same way
	if(cachedAttack.ap && cachedAttack.waited)
	{
		auto state = std::make_shared<HypotheticBattle>(env.get(), cb->getBattle(battleID));
		DamageCache safeCopy = damageCache;
		DamageCache innerCache(&safeCopy);
		innerCache.buildDamageCache(state, side);
		state->makeWait(activeStack);
		baselineScore = scoreCachedAttack(state, innerCache);
	}

	if(vstd::isAlmostEqual(baselineScore, EvaluationResult::INEFFECTIVE_SCORE))
		baselineScore = 0;

	// resources do not come back like mana: a cast paid with them has to gain more, the dearer the more
	static constexpr float PRICE_THAT_HALVES_A_GAIN = 2000;
	for(auto & cast : possibleCasts)
	{
		const auto worth = hero->getSpellResourceCost(cast.spell).marketValue();
		if(worth && cast.value > baselineScore)
			cast.value = baselineScore + (cast.value - baselineScore) / (1 + worth / PRICE_THAT_HALVES_A_GAIN);
	}

	// of equally good casts the cheaper one, and any mana before any resources
	const auto priceOf = [&](const CSpell * spell)
	{
		return std::make_pair(hero->getSpellResourceCost(spell).marketValue(), cb->getBattle(battleID)->battleGetSpellCost(spell, hero));
	};

	auto castToPerform = *std::ranges::max_element(possibleCasts,
		[&](const PossibleSpellcast & left, const PossibleSpellcast & right) -> bool
		{
			if(left.value < right.value)
				return true;
			if(right.value < left.value)
				return false;
			return priceOf(left.spell) > priceOf(right.spell);
		});

	const auto worthCasting = [baselineScore](const PossibleSpellcast & cast)
	{
		return cast.value > baselineScore && !vstd::isAlmostEqual(cast.value, baselineScore);
	};

	// an armed counterspell takes the next spell of the hero, whatever it is, and orders can not be countered.
	// Throwing the cheapest spell into it costs the order of this round and frees the spells for later ones,
	// so that is done when there is no order worth casting or the best spell is worth over twice as much
	const auto battle = cb->getBattle(battleID);
	if(!forHuman && battle->battleGetMageState(battle->otherSide(side)).counterspellReady)
	{
		const PossibleSpellcast * bait = nullptr;
		const PossibleSpellcast * order = nullptr;
		float spellValue = baselineScore;
		for(const auto & cast : possibleCasts)
		{
			if(cast.spell->isHeroOrder())
			{
				if(worthCasting(cast) && (!order || cast.value > order->value))
					order = &cast;
			}
			else
			{
				spellValue = std::max(spellValue, cast.value);
				if(!bait || priceOf(cast.spell) < priceOf(bait->spell))
					bait = &cast;
			}
		}
		// mana and resources go into a counterspell only if they then still pay for a spell worth casting
		const auto paysForAnother = [&](const PossibleSpellcast & cast)
		{
			const ResourceSet total = hero->getSpellResourceCost(bait->spell) + hero->getSpellResourceCost(cast.spell);
			const int mana = battle->battleGetSpellCost(bait->spell, hero) + battle->battleGetSpellCost(cast.spell, hero);
			// a neutral hero has no player state, and no spell paid in resources passes canBeCast for it
			return !cast.spell->isHeroOrder() && worthCasting(cast) && mana <= hero->mana
				&& (!total.nonZero() || env->game()->getPlayerState(playerID)->resources.canAfford(total));
		};
		if(bait)
		{
			// only spells the hero pays for after the bait weigh against an order
			spellValue = baselineScore;
			for(const auto & cast : possibleCasts)
				if(paysForAnother(cast))
					spellValue = std::max(spellValue, cast.value);
			if(spellValue <= baselineScore)
				bait = nullptr;
		}

		const PossibleSpellcast * chosen = bait;
		if(order && (!bait || spellValue - baselineScore <= 2 * (order->value - baselineScore)))
			chosen = order;
		// any other spell would be stopped
		if(!chosen)
			return false;

		logAi->debug("%s casts %s against an armed counterspell", hero->getNameTextID(), chosen->spell->getJsonKey());
		makeHeroCast(*chosen);
		return true;
	}

	// the arrows go on putting their spell on new targets after the simulated rounds,
	// so they are loaded unless another spell or order gains over twice as much
	const PossibleSpellcast * arrows = nullptr;
	float otherValue = baselineScore;
	for(const auto & cast : possibleCasts)
	{
		if(cast.imbuedSpell.hasValue())
		{
			if(worthCasting(cast) && (!arrows || cast.value > arrows->value))
				arrows = &cast;
		}
		else
		{
			otherValue = std::max(otherValue, cast.value);
		}
	}
	if(arrows && otherValue - baselineScore <= 2 * (arrows->value - baselineScore))
	{
		logAi->debug("%s puts %s on the arrows", hero->getNameTextID(), arrows->imbuedSpell.toSpell()->getJsonKey());
		makeHeroCast(*arrows);
		return true;
	}

	if(worthCasting(castToPerform))
	{
		// debug rather than trace, so that a cast the server refuses can be matched to the spell in reported logs
		logAi->debug("%s will cast %s (value %f)", hero->getNameTextID(), castToPerform.spell->getJsonKey(), castToPerform.value);
		makeHeroCast(castToPerform);

		return true;
	}

	LOGFL("Best spell is %s. But it is actually useless (value %d).", castToPerform.spell->getNameTranslated() % castToPerform.value);

	return false;
}

bool BattleEvaluator::tryCounterspell(const CGHeroInstance * hero)
{
	const auto battle = cb->getBattle(battleID);
	const CSpell * counterspell = nullptr;
	for(const auto & spell : LIBRARY->spellh->getObjects())
		if(spell->isHeroOrder() && spell->getHeroOrder()->counterspell && spell->canBeCast(battle.get(), spells::Mode::HERO, hero))
			counterspell = spell;
	if(!counterspell)
		return false;

	// only an enemy with a hero can cast
	if(!battle->battleGetHeroInfo(battle->otherSide(side)).details)
		return false;

	// it costs nothing, waits for the spell and takes no cast of the round, so it is prepared at once.
	// The mana of the enemy hero does not show whether a spell will come, as some spells cost resources

	logAi->debug("%s prepares a counterspell", hero->getNameTextID());
	cb->battleMakeSpellAction(battleID, BattleAction::makeHeroSpell(side, spells::Target(1), counterspell->id));
	activeActionMade = true;
	counterspellPrepared = true;
	return true;
}

void BattleEvaluator::addArrowCasts(std::vector<PossibleSpellcast> & casts, const CSpell * order, const CGHeroInstance * hero) const
{
	const auto battle = cb->getBattle(battleID);
	if(battle->battleGetMageState(side).imbuedSpell.hasValue())
		return;

	int64_t shooterHealth = 0;
	int64_t armyHealth = 0;
	// a hypnotized unit shoots for the side that controls it
	for(const auto * unit : battle->battleGetUnitsIf([this, &battle](const battle::Unit * unit){ return unit->alive() && battle->battleGetOwner(unit) == playerID; }))
	{
		armyHealth += unit->getAvailableHealth();
		if(unit->canShoot() && !unit->isCatapult())
			shooterHealth += unit->getAvailableHealth();
	}
	// the order takes the spell of the round, which is worth more to an army with few shooters
	if(shooterHealth * 2 < armyHealth)
		return;

	for(const SpellID loaded : battle->battleGetImbuableSpells(hero))
	{
		PossibleSpellcast ps;
		ps.spell = order;
		ps.dest = spells::Target(1);
		ps.imbuedSpell = loaded;
		casts.push_back(ps);
	}
}

void BattleEvaluator::evaluateArrows(HypotheticBattle & state, const CGHeroInstance * hero, SpellID imbuedSpell) const
{
	const auto shooters = state.battleGetUnitsIf([this, &state](const battle::Unit * unit){ return unit->alive() && state.battleGetOwner(unit) == playerID && unit->canShoot() && !unit->isCatapult(); });
	if(shooters.empty())
		return;

	auto victims = state.battleGetUnitsIf([this, &state](const battle::Unit * unit){ return unit->isValidTarget() && state.battleGetOwner(unit) != playerID; });
	std::ranges::sort(victims, std::greater<>(), [](const battle::Unit * unit)
		{
			return static_cast<int64_t>(unit->getCount()) * unit->unitType()->getAIValue();
		});

	const CSpell * spell = imbuedSpell.toSpell();
	const int32_t level = std::min<int32_t>(hero->getSpellSchoolLevel(spell), MasteryLevel::ADVANCED);
	spells::AbilityCaster caster(shooters.front(), level);
	// every shot puts the spell on one unit, and the exchange is simulated for two rounds
	size_t shotsLeft = 2 * shooters.size();

	for(const auto * victim : victims)
	{
		if(shotsLeft == 0)
			break;

		spells::BattleCast parameters(&state, &caster, spells::Mode::PASSIVE, spell);
		parameters.setSpellLevel(level);
		spells::Target target;
		target.emplace_back(victim);

		if(spell->battleMechanics(&parameters)->canBeCastAt(target))
		{
			parameters.castEval(state.getServerCallback(), target);
			--shotsLeft;
		}
	}
}

void BattleEvaluator::makeHeroCast(const PossibleSpellcast & cast)
{
	BattleAction action = BattleAction::makeHeroSpell(side, cast.dest, cast.spell->id);
	if(cast.imbuedSpell.hasValue())
		action.subtype = BonusSubtypeID(cast.imbuedSpell);
	cb->battleMakeSpellAction(battleID, action);
	activeActionMade = true;
}

void BattleEvaluator::evaluateCreatureSpellcast(const CStack * stack, PossibleSpellcast & ps)
{
	HypotheticBattle state(env.get(), cb->getBattle(battleID));

	spells::BattleCast cast(&state, stack, spells::Mode::CREATURE_ACTIVE, ps.spell);
	cast.castEval(state.getServerCallback(), ps.dest);

	int64_t creatureGain = 0; // from creatures killed, healed or summoned
	int64_t bonusGain = 0; // from bonuses which units gain or lose

	for(const auto * after : state.battleGetUnitsIf([](const battle::Unit * u) -> bool { return u->isValidTarget(true); }))
	{
		const auto & context = damageCache.facing.at(after->unitSide());
		const auto * before = cb->getBattle(battleID)->battleGetUnitByID(after->unitId());

		// a unit that the spell summoned had no value before it, and is worth everything it brings
		const int64_t valueBefore = before ? before->estimateCombatValue(context) : 0;
		const int64_t value = after->estimateCombatValue(context);
		// rounded as estimateCombatValue() rounds, so that a cast which only changes bonuses gains no creatures
		const int64_t withoutNewBonuses = before
			? std::llround(damageCache.getOriginalValue(after) * CombatValue::stackScale(*after))
			: value;
		const int sign = after->unitSide() == side ? 1 : -1;

		if(sign * (value - valueBefore) < 0)
		{
			ps.value = -1;
			return; //do not harm own units at all
		}

		creatureGain += sign * (withoutNewBonuses - valueBefore);
		bonusGain += sign * (value - withoutNewBonuses);
	}

	// A lopsided battle ends before a bonus pays back the turn spent on it, a won one before it pays back anything.
	// Quick combat and auto-fight of a human player count bonuses in full, as before
	float bonusWeight = 1;
	if(!damageCache.fightsForHuman)
		bonusWeight = strengthRatio > WON_FIGHT_STRENGTH_RATIO ? 0 : std::min(strengthRatio, 1 / strengthRatio);

	ps.value = creatureGain + bonusGain * bonusWeight;
}

void BattleEvaluator::print(const std::string & text) const
{
	logAi->trace("%s Battle AI[%p]: %s", playerID.toString(), this, text);
}
