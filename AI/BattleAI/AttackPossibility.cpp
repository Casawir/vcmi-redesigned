/*
 * AttackPossibility.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "AttackPossibility.h"
#include "../../lib/CStack.h" // TODO: remove
                              // Eventually only IBattleInfoCallback and battle::Unit should be used, 
                              // CUnitState should be private and CStack should be removed completely
#include "../../lib/bonuses/BonusParameters.h"
#include "../../lib/spells/AbilityCaster.h"
#include "../../lib/spells/CSpellHandler.h"
#include "../../lib/spells/ISpellMechanics.h"
#include "../../lib/spells/ObstacleCasterProxy.h"
#include "../../lib/battle/CObstacleInstance.h"
#include "../../lib/battle/CombatValue.h"
#include "../../lib/CCreatureHandler.h"

#include "../../lib/GameLibrary.h"

#include <vcmi/spells/Service.h>
#include <vcmi/spells/Spell.h>


uint64_t averageDmg(const DamageRange & range)
{
	return (range.min + range.max) / 2;
}

bool mayAskAboutCasts(const CBattleInfoCallback & state, const PlayerColor & owner)
{
	const auto mySide = state.battleGetMySide();
	return mySide == BattleSide::ALL_KNOWING || mySide == state.playerToSide(owner);
}

/// Spells which the attacker casts with a shot or a melee strike, each with the level the server casts it at.
/// castType is SPELL_BEFORE_ATTACK or SPELL_AFTER_ATTACK
static std::map<SpellID, int> spellsCastByAttack(const battle::Unit * attacker, BonusType castType, bool shooting)
{
	std::map<SpellID, int> schoolLevels;
	std::set<SpellID> castByThisAttack;

	// the range of a for loop does not keep a list alive which only a temporary pointer owns
	const auto casts = attacker->getBonusesOfType(castType);
	for(const auto & bonus : *casts)
	{
		int level = 0;
		int onlyFor = 0; // 1 for shots, 2 for melee, as BattleActionProcessor::attackCasting reads it
		if(bonus->parameters)
		{
			level = bonus->parameters->toVector()[0];
			onlyFor = bonus->parameters->toVector()[1];
		}
		const auto spellID = bonus->subtype.as<SpellID>();
		if(!spellID.hasValue()) // a faulty bonus of a mod, which the server logs and skips
			continue;

		// the server takes the highest level over all bonuses of the spell
		vstd::amax(schoolLevels[spellID], level);
		if(onlyFor <= 0 || onlyFor == (shooting ? 1 : 2))
			castByThisAttack.insert(spellID);
	}

	std::erase_if(schoolLevels, [&castByThisAttack](const auto & spell){ return !castByThisAttack.contains(spell.first); });
	return schoolLevels;
}

/// False for a spell of the attacker which the server would not cast at the target
static bool attackSpellMayBeCast(const spells::Mechanics & mechanics, const spells::Target & target,
	const battle::Unit * attacker, const CSpell * spell, const CBattleInfoCallback & state)
{
	// Cursed Ground: canBeCastAt tests this too, but it is not called for a unit of the other side
	if(spell->isMagical() && attacker->hasBonusOfType(BonusType::BLOCK_CREATURE_MAGIC))
		return false;

	// for the other side the units the spell passes over are still left out of getAffectedStacks
	return !mayAskAboutCasts(state, attacker->getCasterOwner()) || mechanics.canBeCastAt(target);
}

/// Percent chance that the unit does not resist the spell, counted as CStack::magicResistance does for any unit state
static int percentNotResisted(const spells::Mechanics & mechanics, const battle::Unit * unit, const CBattleInfoCallback & state)
{
	if(!mechanics.isNegativeSpell() || !mechanics.isMagicalEffect())
		return 100;

	int aura = 0;
	for(const auto * one : state.battleAdjacentUnits(unit))
		if(state.battleGetOwner(one) == state.battleGetOwner(unit))
			vstd::amax(aura, one->valOfBonuses(BonusType::SPELL_RESISTANCE_AURA));

	// the qualified call leaves out the aura which CStack adds itself
	const int own = std::clamp(unit->AFactionMember::magicResistance(), 0, 100);
	return (100 - own) * (100 - std::clamp(aura, 0, 100)) / 100;
}

/// Damage which the spells an attacker casts before his strike deal to each unit, weighted by the chance of the cast
static std::map<uint32_t, int64_t> damageOfSpellsCastBeforeAttack(
	const BattleAttackInfo & attackInfo,
	const battle::Unit * attacker,
	const CBattleInfoCallback & state)
{
	std::map<uint32_t, int64_t> damage;

	for(const auto & [spellID, level] : spellsCastByAttack(attacker, BonusType::SPELL_BEFORE_ATTACK, attackInfo.shooting))
	{
		const auto * spell = spellID.toSpell();
		if(!spell->isDamage())
			continue;

		spells::AbilityCaster caster(attacker, level);
		spells::BattleCast cast(&state, &caster, spells::Mode::PASSIVE, spell);
		const auto mechanics = spell->battleMechanics(&cast);
		const spells::Target target = {spells::Destination(attackInfo.defender)};

		if(!attackSpellMayBeCast(*mechanics, target, attacker, spell, state))
			continue;

		const int chance = std::min(100, attacker->valOfBonuses(Selector::typeSubtype(BonusType::SPELL_BEFORE_ATTACK, BonusSubtypeID(spellID))));

		// a unit summoned within the hypothetical battle is missing from this list
		for(const auto * stack : mechanics->getAffectedStacks(target))
		{
			const auto * unit = stack ? state.battleGetUnitByID(stack->unitId()) : nullptr;
			if(unit && unit->alive())
				damage[stack->unitId()] += mechanics->adjustEffectValue(unit) * chance / 100 * percentNotResisted(*mechanics, unit, state) / 100;
		}
	}

	return damage;
}

/// Expected loss of the target from the SPELL_AFTER_ATTACK spells which do no damage, on the scale of
/// calculateDamageReduce. retaliationReduce is that of the retaliation of the target without these spells
static float effectOfSpellsCastAfterAttack(
	const BattleAttackInfo & attackInfo,
	const battle::CUnitState & attackerState, // both states as the strikes leave them
	const battle::CUnitState & targetState,
	int strikes,
	float retaliationReduce,
	DamageCache & damageCache,
	const std::shared_ptr<CBattleInfoCallback> & state)
{
	const auto * attacker = attackInfo.attacker;
	const auto * target = attackInfo.defender;
	float effect = 0;

	if(strikes == 0)
		return effect;

	// the server retaliates for such a target before the first strike, so no spell of that strike prevents it
	static const auto firstStrikeSelector = Selector::typeSubtype(BonusType::FIRST_STRIKE, BonusCustomSubtype::damageTypeAll);
	const auto firstStrikeAgainstThis = Selector::typeSubtype(BonusType::FIRST_STRIKE,
		attackInfo.shooting ? BonusCustomSubtype::damageTypeRanged : BonusCustomSubtype::damageTypeMelee);
	const bool struckFirst = target->hasBonus(firstStrikeSelector.Or(firstStrikeAgainstThis)) && !target->hasBonusOfType(BonusType::NOT_ACTIVE);

	for(const auto & [spellID, level] : spellsCastByAttack(attacker, BonusType::SPELL_AFTER_ATTACK, attackInfo.shooting))
	{
		const auto * spell = spellID.toSpell();
		// a bound unit fights the attacker next to it as before, while CombatValue values a unit of speed 0 as one
		// which never reaches the enemy
		if(spell->isDamage() || spellID == SpellID::BIND)
			continue;

		const auto after = std::make_shared<HypotheticBattle>(dynamic_cast<HypotheticBattle &>(*state).env, state);
		const auto affected = after->getForUpdate(target->unitId());
		int64_t damageTaken = target->getAvailableHealth() - targetState.getAvailableHealth();
		affected->damage(damageTaken);

		spells::AbilityCaster caster(attacker, level);
		spells::BattleCast cast(after.get(), &caster, spells::Mode::PASSIVE, spell);
		const auto mechanics = spell->battleMechanics(&cast);
		const spells::Target aim = {spells::Destination(affected.get())};

		if(!attackSpellMayBeCast(*mechanics, aim, attacker, spell, *after)
			|| !vstd::contains_if(mechanics->getAffectedStacks(aim), [target](const CStack * stack){ return stack && stack->unitId() == target->unitId(); }))
			continue;

		mechanics->castEval(after->getServerCallback(), aim);

		float lost = 0;
		float spared = 0; // of the retaliation
		const bool disabled = targetState.canMove() && !affected->canMove();

		// blinded, petrified or paralyzed: the turn it would have spent on the attacker is lost
		if(disabled)
		{
			const int64_t denied = std::min(damageCache.getDamage(&targetState, attacker, state), attackerState.getAvailableHealth());
			lost = AttackPossibility::calculateDamageReduce(attacker, denied, damageCache);
		}
		else
		{
			const auto & combatValue = LIBRARY->creh->getCombatValue();
			const auto & context = damageCache.facing.at(target->unitSide());
			lost = (combatValue.getAIValue(&targetState, context) - combatValue.getAIValue(affected.get(), context))
				* CombatValue::stackScale(targetState);
		}

		if(retaliationReduce > 0 && !struckFirst)
		{
			const auto retaliationOf = [attacker](const battle::Unit * retaliating, const CBattleInfoCallback & battle) -> float
			{
				BattleAttackInfo retaliation(retaliating, attacker, 0, false);
				retaliation.retaliation = true;
				return averageDmg(battle.battleEstimateDamage(retaliation).damage);
			};
			const float without = retaliationOf(&targetState, *state);
			const float with = affected->ableToRetaliate() ? retaliationOf(affected.get(), *after) : 0;

			if(without > 0)
				spared = retaliationReduce * (1 - with / without);
		}

		float chance = std::min(100, attacker->valOfBonuses(Selector::typeSubtype(BonusType::SPELL_AFTER_ATTACK, BonusSubtypeID(spellID)))) / 100.f;
		// the server rolls the resistance of the target for harmful magical spells
		chance *= percentNotResisted(*mechanics, &targetState, *state) / 100.f;

		// Each strike casts anew. A later strike wakes a disabled unit, so only the cast of the last one costs it the turn.
		// The retaliation comes right after the first strike.
		effect += lost * (disabled ? chance : 1 - std::pow(1 - chance, strikes)) + spared * chance;
	}

	return effect;
}

std::unique_ptr<spells::Mechanics> areaShotMechanics(const battle::Unit * shooter, const CBattleInfoCallback & state)
{
	if(!shooter->hasBonusOfType(BonusType::SPELL_LIKE_ATTACK))
		return nullptr;

	// bonus and spell level as BattleActionProcessor::collectSecondaryTargets reads them
	const auto bonus = shooter->getBonus(Selector::type()(BonusType::SPELL_LIKE_ATTACK));
	if(!bonus->subtype.hasValue())
		return nullptr;

	const auto * spell = bonus->subtype.as<SpellID>().toSpell();
	spells::BattleCast cast(&state, shooter, spells::Mode::SPELL_LIKE_ATTACK, spell);
	cast.setSpellLevel(bonus->val);
	return spell->battleMechanics(&cast);
}

battle::Units unitsInAreaShot(const spells::Mechanics & mechanics, const BattleHex & aim, const CBattleInfoCallback & state)
{
	battle::Units units;

	for(const auto * stack : mechanics.getAffectedStacks({battle::Destination(aim)}))
	{
		// a unit summoned within the hypothetical battle is missing from this list
		const auto * unit = stack ? state.battleGetUnitByID(stack->unitId()) : nullptr;
		if(unit && unit->alive())
			units.push_back(unit);
	}

	// the list comes ordered by address
	std::ranges::sort(units, {}, [](const battle::Unit * unit) { return unit->unitId(); });
	return units;
}

void DamageCache::cacheDamage(const battle::Unit * attacker, const battle::Unit * defender, std::shared_ptr<CBattleInfoCallback> hb)
{
	// without backstab and flanking: retaliations never get them, and where later attacks come from is unknown.
	// AttackPossibility adds them for the hex it evaluates
	BattleAttackInfo info(attacker, defender, 0, hb->battleCanShoot(attacker, defender->getPosition()));
	info.retaliation = true;
	auto damage = averageDmg(hb->battleEstimateDamage(info).damage);

	damageCache[attacker->unitId()][defender->unitId()] = static_cast<float>(damage) / attacker->getCount();
}

void DamageCache::buildObstacleDamageCache(std::shared_ptr<HypotheticBattle> hb, BattleSide side)
{
	for(const auto & obst : hb->battleGetAllObstacles(side))
	{
		auto spellObstacle = dynamic_cast<const SpellCreatedObstacle *>(obst.get());

		if(!spellObstacle || !obst->triggersEffects())
			continue;

		auto triggerAbility = LIBRARY->spells()->getById(obst->getTrigger());
		auto triggerIsNegative = triggerAbility->isNegative() || triggerAbility->isDamage();

		if(!triggerIsNegative)
			continue;

		const bool spellCreated = spellObstacle->obstacleType == SpellCreatedObstacle::EObstacleType::SPELL_CREATED;
		// a neutral obstacle belongs to no side and is hostile to whichever unit triggers it, as on the server
		const bool neutralObstacle = spellObstacle->casterSide != BattleSide::ATTACKER && spellObstacle->casterSide != BattleSide::DEFENDER;

		std::unique_ptr<spells::BattleCast> cast = nullptr;
		std::unique_ptr<spells::ObstacleCasterProxy> caster = nullptr;
		if(spellCreated && !neutralObstacle)
		{
			// enemy hero is hidden from us, so enemy obstacles are estimated without caster bonuses
			const auto * hero = spellObstacle->casterSide == side ? hb->battleGetFightingHero(side) : nullptr;
			caster = std::make_unique<spells::ObstacleCasterProxy>(hb->getSidePlayer(spellObstacle->casterSide), hero, *spellObstacle);
			cast = std::make_unique<spells::BattleCast>(spells::BattleCast(hb.get(), caster.get(), spells::Mode::PASSIVE, obst->getTrigger().toSpell()));
		}

		auto affectedHexes = obst->getAffectedTiles();
		auto stacks = hb->battleGetUnitsIf([](const battle::Unit * u) -> bool {
			return u->alive() && !u->isTurret() && u->getPosition().isValid();
		});

		auto inner = std::make_shared<HypotheticBattle>(hb->env, hb);

		for(auto stack : stacks)
		{
			auto updated = inner->getForUpdate(stack->unitId());

			spells::Target target;
			target.push_back(spells::Destination(updated.get()));

			if(cast)
				cast->castEval(inner->getServerCallback(), target);
			else if(spellCreated && neutralObstacle)
			{
				const BattleSide casterSide = CBattleInfoEssentials::otherSide(stack->unitSide());
				spells::ObstacleCasterProxy neutralCaster(hb->getSidePlayer(casterSide), nullptr, *spellObstacle);
				spells::BattleCast neutralCast(hb.get(), &neutralCaster, spells::Mode::PASSIVE, obst->getTrigger().toSpell());
				neutralCast.castEval(inner->getServerCallback(), target);
			}

			auto damageDealt = stack->getAvailableHealth() - updated->getAvailableHealth();

			for(const auto & hex : affectedHexes)
			{
				obstacleDamage[hex][stack->unitId()] = damageDealt;
			}
		}
	}
}

void DamageCache::buildDamageCache(std::shared_ptr<HypotheticBattle> hb, BattleSide side)
{
	if(parent == nullptr)
	{
		buildObstacleDamageCache(hb, side);
	}

	// a nested cache describes the same battle, so it keeps the data its parent was built against
	if(parent)
		facing = parent->facing;
	else
		for(auto known : {BattleSide::ATTACKER, BattleSide::DEFENDER})
			facing.at(known) = CombatValueContext::against(*hb, known, !fightsForHuman);

	auto stacks = hb->battleGetUnitsIf([=](const battle::Unit * u) -> bool
		{
			return u->isValidTarget();
		});

	// only the root cache holds them, so that a nested one scores its changes against the original state
	if(parent == nullptr)
		for(auto stack : stacks)
			unitValues[stack->unitId()] = LIBRARY->creh->getCombatValue().getAIValue(stack, facing.at(stack->unitSide()));

	battle::Units ourUnits;
	battle::Units enemyUnits;

	for(auto stack : stacks)
	{
		if(stack->unitSide() == side)
			ourUnits.push_back(stack);
		else
			enemyUnits.push_back(stack);
	}

	for(auto ourUnit : ourUnits)
	{
		if(!ourUnit->alive())
			continue;

		for(auto enemyUnit : enemyUnits)
		{
			if(enemyUnit->alive())
			{
				cacheDamage(ourUnit, enemyUnit, hb);
				cacheDamage(enemyUnit, ourUnit, hb);
			}
		}
	}
}

int64_t DamageCache::getDamage(const battle::Unit * attacker, const battle::Unit * defender, std::shared_ptr<CBattleInfoCallback> hb)
{
	bool wasComputedBefore = damageCache[attacker->unitId()].count(defender->unitId());

	if (!wasComputedBefore)
		cacheDamage(attacker, defender, hb);

	return damageCache[attacker->unitId()][defender->unitId()] * attacker->getCount();
}

int64_t DamageCache::getObstacleDamage(const BattleHex & hex, const battle::Unit * defender)
{
	if(parent)
		return parent->getObstacleDamage(hex, defender);

	auto damages = obstacleDamage.find(hex);

	if(damages == obstacleDamage.end())
		return 0;

	auto damage = damages->second.find(defender->unitId());

	return damage == damages->second.end()
		? 0
		: damage->second;
}

int64_t DamageCache::getOriginalDamage(const battle::Unit * attacker, const battle::Unit * defender, std::shared_ptr<CBattleInfoCallback> hb)
{
	if(parent)
	{
		auto attackerDamageMap = parent->damageCache.find(attacker->unitId());

		if(attackerDamageMap != parent->damageCache.end())
		{
			auto targetDamage = attackerDamageMap->second.find(defender->unitId());

			if(targetDamage != attackerDamageMap->second.end())
			{
				return static_cast<int64_t>(targetDamage->second * attacker->getCount());
			}
		}
	}

	return getDamage(attacker, defender, hb);
}

float DamageCache::getOriginalValue(const battle::Unit * unit) const
{
	if(parent)
		return parent->getOriginalValue(unit);

	auto value = unitValues.find(unit->unitId());

	if(value != unitValues.end())
		return value->second;

	// unit that did not exist when the cache was built, such as one summoned by a spell
	return LIBRARY->creh->getCombatValue().getAIValue(unit, facing.at(unit->unitSide()));
}

AttackPossibility::AttackPossibility(const BattleHex & from, const BattleHex & dest, const BattleAttackInfo & attack)
	: from(from), dest(dest), attack(attack)
{
	this->attack.attackerPos = from;
	this->attack.defenderPos = dest;
}

float AttackPossibility::damageDiff() const
{
	return defenderDamageReduce - attackerDamageReduce - positionRiskReduce - opportunityDamageReduce - collateralDamageReduce
		+ shootersBlockedDmg + effectDamageReduce;
}

float AttackPossibility::damageDiff(float positiveEffectMultiplier, float negativeEffectMultiplier) const
{
	return positiveEffectMultiplier * (defenderDamageReduce + shootersBlockedDmg + effectDamageReduce)
		- negativeEffectMultiplier * (attackerDamageReduce + positionRiskReduce + opportunityDamageReduce + collateralDamageReduce);
}

float AttackPossibility::attackValue() const
{
	return damageDiff();
}

float hpFunction(uint64_t unitHealthStart, uint64_t unitHealthEnd, uint64_t maxHealth)
{
	float ratioStart = static_cast<float>(unitHealthStart) / maxHealth;
	float ratioEnd = static_cast<float>(unitHealthEnd) / maxHealth;
	float base = 0.666666f;

	// reduce from max to 0 must be 1. 
	// 10 hp from end costs bit more than 10 hp from start because our goal is to kill unit, not just hurt it
	// ********** 2 * base - ratioStart *********
	// *                                                              *
	// *        height = ratioStart - ratioEnd         *
	// *                                                                  *
	// ******************** 2 * base - ratioEnd ******
	// S = (a + b) * h / 2
	return (base * (4 - ratioStart - ratioEnd)) * (ratioStart - ratioEnd) / 2 ;
}

/// <summary>
/// How enemy damage will be reduced by this attack
/// Half bounty for kill, half for making damage equal to enemy health
/// Bounty - the killed creature average damage calculated against attacker
/// </summary>
float AttackPossibility::calculateDamageReduce(
	const battle::Unit * defender,
	uint64_t damageDealt,
	const DamageCache & damageCache)
{
	const float HEALTH_BOUNTY = 0.5;
	const float KILL_BOUNTY = 0.5;

	auto maxHealth = defender->getMaxHealth();
	auto availableHealth = defender->getFirstHPleft() + ((defender->getCount() - 1) * maxHealth);

	vstd::amin(damageDealt, availableHealth);

	auto enemiesKilled = damageDealt / maxHealth + (damageDealt % maxHealth >= defender->getFirstHPleft() ? 1 : 0);
	auto damagePerEnemy = damageCache.getOriginalValue(defender);
	auto exceedingDamage = (damageDealt % maxHealth);
	float hpValue = (damageDealt / maxHealth);
	
	if(defender->getFirstHPleft() >= exceedingDamage)
	{
		hpValue += hpFunction(defender->getFirstHPleft(), defender->getFirstHPleft() - exceedingDamage, maxHealth);
	}
	else
	{
		hpValue += hpFunction(defender->getFirstHPleft(), 0, maxHealth);
		hpValue += hpFunction(maxHealth, maxHealth + defender->getFirstHPleft() - exceedingDamage, maxHealth);
	}

	return damagePerEnemy * (enemiesKilled * KILL_BOUNTY + hpValue * HEALTH_BOUNTY);
}

int64_t AttackPossibility::evaluateBlockedShootersDmg(
	const BattleAttackInfo & attackInfo,
	BattleHex hex,
	DamageCache & damageCache,
	std::shared_ptr<CBattleInfoCallback> state)
{
	int64_t res = 0;

	if(attackInfo.shooting)
		return 0;

	std::set<uint32_t> checkedUnits;

	auto attacker = attackInfo.attacker;
	const auto & hexes = attacker->getSurroundingHexes(hex);
	for(const BattleHex & tile : hexes)
	{
		auto st = state->battleGetUnitByPos(tile, true);
		if(!st || !state->battleMatchOwner(st, attacker))
			continue;
		if(vstd::contains(checkedUnits, st->unitId()))
			continue;
		if(!state->battleCanShoot(st))
			continue;

		checkedUnits.insert(st->unitId());

		// FIXME: provide distance info for Jousting bonus
		BattleAttackInfo rangeAttackInfo(st, attacker, 0, true);
		rangeAttackInfo.defenderPos = hex;

		BattleAttackInfo meleeAttackInfo(st, attacker, 0, false);
		meleeAttackInfo.defenderPos = hex;
		meleeAttackInfo.retaliation = true; // no position bonus: the risk of standing there is counted separately

		auto rangeDmg = state->battleEstimateDamage(rangeAttackInfo);
		auto meleeDmg = state->battleEstimateDamage(meleeAttackInfo);
		// blocking a shooter denies a fraction of its combat value, scored on the same scale as a kill
		const int64_t shooterValue = damageCache.getOriginalValue(st) * CombatValue::stackScale(*st);
		const int64_t rangeDamage = averageDmg(rangeDmg.damage);
		const int64_t gain = rangeDamage - static_cast<int64_t>(averageDmg(meleeDmg.damage)) + 1;

		res += gain * shooterValue / std::max<int64_t>(1, rangeDamage);
	}

	return res;
}

/// false for a blinded or petrified enemy, unless damage from the attack has just ended that state
static bool canAttackNext(const battle::Unit & enemy, bool damaged)
{
	const auto disabled = enemy.getBonusesOfType(BonusType::NOT_ACTIVE);
	return std::ranges::all_of(*disabled, [damaged](const auto & bonus)
	{
		return damaged && (bonus->duration & BonusDuration::UNTIL_BEING_ATTACKED);
	});
}

/// Extra damage the enemies next to a unit would deal it for attacking it from behind or with allies around
static int64_t estimatePositionRisk(
	const battle::Unit & unit,
	const std::map<uint32_t, std::shared_ptr<battle::CUnitState>> & enemyStates,
	const std::shared_ptr<CBattleInfoCallback> & state)
{
	battle::Units enemies; // those still standing after the attack; war machines neither attack nor flank

	for(const auto * enemy : state->battleAdjacentUnits(&unit))
	{
		if(!state->battleMatchOwner(&unit, enemy))
			continue;

		const auto after = enemyStates.find(enemy->unitId());
		const battle::Unit * current = after == enemyStates.end() ? enemy : after->second.get();

		if(current->alive() && !current->hasBonusOfType(BonusType::SIEGE_WEAPON))
			enemies.push_back(current);
	}

	if(enemies.empty())
		return 0;

	// as in battleGetPositionBonus, which would also count the enemies killed by this attack
	const int flankingPercent = std::min<int>(
		(enemies.size() - 1) * AttackPositionBonus::FLANKING_PERCENT_PER_UNIT,
		AttackPositionBonus::FLANKING_PERCENT_MAX);
	int64_t risk = 0;

	for(const auto * enemy : enemies)
	{
		// the states also hold units the attack reaches without damaging them
		const bool damaged = enemy->getAvailableHealth() < state->battleGetUnitByID(enemy->unitId())->getAvailableHealth();
		if(!canAttackNext(*enemy, damaged))
			continue;

		BattleAttackInfo attack(enemy, &unit, 0, false);
		attack.defenderPos = unit.getPosition();
		AttackPositionBonus flanking;
		flanking.flankingPercent = flankingPercent;
		flanking.applyUnitBonuses(*enemy, unit);
		const int bonusPercent = state->battleGetPositionBonus(attack).backstabPercent + flanking.flankingPercent;

		if(bonusPercent == 0)
			continue;

		attack.retaliation = true; // damage without the bonus, in melee even for a shooter
		risk += averageDmg(state->battleEstimateDamage(attack).damage) * bonusPercent / 100;
	}

	return std::min<int64_t>(risk, unit.getAvailableHealth());
}

float AttackPossibility::riskOfStaying(
	const battle::Unit * unit,
	const DamageCache & damageCache,
	std::shared_ptr<CBattleInfoCallback> state)
{
	if(damageCache.fightsForHuman)
		return 0;

	return calculateDamageReduce(unit, estimatePositionRisk(*unit, {}, state), damageCache);
}

AttackPossibility AttackPossibility::evaluate(
	const BattleAttackInfo & attackInfo,
	BattleHex hex,
	DamageCache & damageCache,
	std::shared_ptr<CBattleInfoCallback> state)
{
	auto attacker = attackInfo.attacker;
	auto defender = attackInfo.defender;
	const std::string cachingStringBlocksRetaliation = "type_BLOCKS_RETALIATION";
	static const auto selectorBlocksRetaliation = Selector::type()(BonusType::BLOCKS_RETALIATION);
	const auto attackerSide = state->playerToSide(state->battleGetOwner(attacker));
	const bool counterAttacksBlocked = attacker->hasBonus(selectorBlocksRetaliation, cachingStringBlocksRetaliation);

	AttackPossibility bestAp(hex, BattleHex::INVALID, attackInfo);

	const auto areaShot = attackInfo.shooting && !damageCache.fightsForHuman ? areaShotMechanics(attacker, *state) : nullptr;
	// defenderPos of such a shot may name an empty hex, where no unit is aimed at
	const bool atEmptyHex = areaShot && attackInfo.defenderPos.isValid() && !defender->coversPos(attackInfo.defenderPos);

	BattleHexArray defenderHex;
	if(attackInfo.shooting)
		defenderHex.insert(atEmptyHex ? attackInfo.defenderPos : defender->getPosition());
	else
		defenderHex = state->meleeAttackHexes(attacker, defender, hex);

	// enemies left behind strike before the first step, so this happens whatever unit is attacked from the hex
	OpportunityAttacks strikes;
	if(!attackInfo.shooting && !damageCache.fightsForHuman)
		strikes = state->battleEstimateOpportunityAttacks(attacker, hex);

	const int64_t strikeDamage = std::min<int64_t>(averageDmg(strikes.damage.damage), attacker->getAvailableHealth());
	// bound or killed by a strike, the unit never gets to the hex it was to attack from
	const bool stopped = strikes.stopsMover || (!strikes.strikers.empty() && strikeDamage >= attacker->getAvailableHealth());

	std::map<uint32_t, int64_t> spellDamage;
	// the server casts only at a unit aimed at
	if(!stopped && !damageCache.fightsForHuman && !atEmptyHex)
	{
		// the cast follows the free strikes, so only the creatures they leave take part in it
		const auto caster = attacker->acquireState();
		int64_t struck = strikeDamage;
		caster->damage(struck);
		spellDamage = damageOfSpellsCastBeforeAttack(attackInfo, caster.get(), *state);
	}

	for(const BattleHex & defHex : defenderHex)
	{
		if(defHex == hex) // should be impossible but check anyway
			continue;

		AttackPossibility ap(hex, defHex, attackInfo);
		ap.attackerState = attacker->acquireState();
		ap.moveFails = stopped;
		ap.shootersBlockedDmg = bestAp.shootersBlockedDmg;

		const int totalAttacks = ap.attackerState->getTotalAttacks(attackInfo.shooting);

		if (!attackInfo.shooting && !stopped)
			ap.attackerState->setPosition(hex);

		battle::Units defenderUnits;
		battle::Units retaliatedUnits = {attacker};
		battle::Units affectedUnits;
		BattleAttackInfo mainAttack = ap.attack;

		if (attackInfo.shooting)
			defenderUnits = state->getAttackedBattleUnits(attacker, defender, defHex, true, hex, defender->getPosition());
		else
		{
			defenderUnits = state->getAttackedBattleUnits(attacker, defender, defHex, false, hex, defender->getPosition());
			retaliatedUnits = state->getAttackedBattleUnits(defender, attacker, hex, false, defender->getPosition(), hex);

			// attacker can not melle-attack itself but still can hit that place where it was before moving
			vstd::erase_if(defenderUnits, [attacker](const battle::Unit * u) -> bool { return u->unitId() == attacker->unitId(); });

			if(!vstd::contains_if(retaliatedUnits, [attacker](const battle::Unit * u) -> bool { return u->unitId() == attacker->unitId(); }))
			{
				retaliatedUnits.push_back(attacker);
			}

			if(!strikes.strikers.empty())
			{
				int64_t damage = strikeDamage; // the attack below is made with what is left after it

				ap.opportunityDamageReduce = calculateDamageReduce(attacker, damage, damageCache);
				ap.attackerState->damage(damage);

				for(const auto * striker : strikes.strikers)
					ap.opportunityStrikers.push_back(striker->unitId());
			}

			auto obstacleDamage = stopped ? 0 : damageCache.getObstacleDamage(hex, attacker);

			if(obstacleDamage > 0)
			{
				ap.attackerDamageReduce += calculateDamageReduce(attacker, obstacleDamage, damageCache);

				ap.attackerState->damage(obstacleDamage);
			}
		}

		const auto contains = [](const battle::Units & units, const battle::Unit * unit)
		{
			return vstd::contains_if(units, [unit](const battle::Unit * u) -> bool { return u->unitId() == unit->unitId(); });
		};

		// ensure the defender is also affected
		if(!atEmptyHex && !contains(defenderUnits, defender))
		{
			defenderUnits.push_back(defender);
		}

		if(areaShot)
		{
			for(const auto * unit : unitsInAreaShot(*areaShot, defHex, *state))
				if(!contains(defenderUnits, unit))
					defenderUnits.push_back(unit);
		}

		affectedUnits = defenderUnits;
		vstd::concatenate(affectedUnits, retaliatedUnits);
		// its state is read below even when a simulated spell has killed it, which leaves it out of the area
		if(atEmptyHex && !contains(affectedUnits, defender))
			affectedUnits.push_back(defender);
		for(const auto & hit : spellDamage)
		{
			if(!vstd::contains_if(affectedUnits, [&hit](const battle::Unit * u) -> bool { return u->unitId() == hit.first; }))
				affectedUnits.push_back(state->battleGetUnitByID(hit.first));
		}

#if BATTLE_TRACE_LEVEL>=1
		logAi->trace("Attacked battle units count %d, %d->%d", affectedUnits.size(), hex, defHex);
#endif

		std::map<uint32_t, std::shared_ptr<battle::CUnitState>> defenderStates;

		for(auto u : affectedUnits)
		{
			if(u->unitId() == attacker->unitId())
				continue;

			auto defenderState = u->acquireState();

			if(vstd::contains(ap.opportunityStrikers, u->unitId()))
				defenderState->afterAttack(false, true);

			ap.affectedUnits.push_back(defenderState);
			defenderStates[u->unitId()] = defenderState;
		}

		// cast once for the whole attack, before the first strike
		for(const auto & [unitId, damage] : spellDamage)
		{
			const auto * unit = state->battleGetUnitByID(unitId);
			const auto & unitState = unitId == attacker->unitId() ? ap.attackerState : defenderStates.at(unitId);
			int64_t dealt = std::min<int64_t>(damage, unitState->getAvailableHealth());
			const float reduce = calculateDamageReduce(unit, dealt, damageCache);

			if(state->battleMatchOwner(attacker, unit))
				ap.defenderDamageReduce += reduce;
			if(attackerSide == unit->unitSide())
				ap.collateralDamageReduce += reduce;

			unitState->damage(dealt);
		}
		if(!defenderStates.at(defender->unitId())->alive())
			ap.defenderDead = true;

		const float reduceBeforeStrikes = ap.attackerDamageReduce;
		int strikesMade = 0;

		for(int i = 0; i < totalAttacks; i++)
		{
			// shots at an empty hex go on although attack.defender has died
			if(stopped || !ap.attackerState->alive() || (!atEmptyHex && !defenderStates[defender->unitId()]->alive()))
				break;

			// as on the server, each shot of a multi-shot attack needs its own ammo
			if(attackInfo.shooting && !ap.attackerState->shots.canUse())
				break;

			// one attack hits all of its targets before the retaliation, which only weakens the next attack
			std::shared_ptr<battle::CUnitState> hitting;
			if(areaShot || !strikes.strikers.empty() || spellDamage.contains(attacker->unitId()))
			{
				hitting = ap.attackerState->acquireState();
				mainAttack.attacker = hitting.get();
			}

			for(auto u : defenderUnits)
			{
				// an area shot may hit the shooter itself
				auto defenderState = u->unitId() == attacker->unitId() ? ap.attackerState : defenderStates.at(u->unitId());

				int64_t damageDealt;
				float defenderDamageReduce;
				float attackerDamageReduce;

				// a unit hit besides the target takes damage by its own defence, and less from a partial sweep
				BattleAttackInfo attack = mainAttack;
				if(atEmptyHex || u->unitId() != defender->unitId())
				{
					attack.defender = u;
					attack.defenderPos = u->getPosition();
					attack.mainTarget = defender;
				}
				// the spell leaves fewer creatures to retaliate
				if(spellDamage.contains(u->unitId()))
					attack.defender = defenderState.get();

				DamageEstimation retaliation;
				auto attackDmg = state->battleEstimateDamage(attack, &retaliation);

				damageDealt = averageDmg(attackDmg.damage);
				vstd::amin(damageDealt, defenderState->getAvailableHealth());

				defenderDamageReduce = calculateDamageReduce(u, damageDealt, damageCache);

				//FIXME: use ranged retaliation
				attackerDamageReduce = 0;

				if(i == 0 && !attackInfo.shooting && u->unitId() == defender->unitId() && defenderState->ableToRetaliateAfterBeingAttacked() && !counterAttacksBlocked)
				{
					for(auto retaliated : retaliatedUnits)
					{
						if(retaliated->unitId() == attacker->unitId())
						{
							int64_t damageReceived = averageDmg(retaliation.damage);

							vstd::amin(damageReceived, ap.attackerState->getAvailableHealth());

							attackerDamageReduce = calculateDamageReduce(retaliated, damageReceived, damageCache);
							ap.attackerState->damage(damageReceived);
						}
						else
						{
							// the retaliation is that of the creatures the spell has left, against those it has left
							const battle::Unit * retaliating = spellDamage.contains(defender->unitId()) ? defenderStates.at(defender->unitId()).get() : defender;
							const battle::Unit * hit = spellDamage.contains(retaliated->unitId()) ? defenderStates.at(retaliated->unitId()).get() : retaliated;
							BattleAttackInfo collateral(retaliating, retaliated, 0, state->battleCanShoot(defender, retaliated->getPosition()));
							collateral.retaliation = true;
							auto retaliationCollateral = state->battleEstimateDamage(collateral);
							int64_t damageReceived = averageDmg(retaliationCollateral.damage);

							vstd::amin(damageReceived, hit->getAvailableHealth());

							if(defender->unitSide() == retaliated->unitSide())
								defenderDamageReduce += calculateDamageReduce(retaliated, damageReceived, damageCache);
							else
								ap.collateralDamageReduce += calculateDamageReduce(retaliated, damageReceived, damageCache);

							defenderStates.at(retaliated->unitId())->damage(damageReceived);
						}
						
					}

					// a defender that can retaliate only once the attack removes bonuses such as petrification
					// keeps them in this state, so its retaliation is counted by the exchange instead
					ap.defenderRetaliated = true;
					if(defenderState->ableToRetaliate())
						defenderState->afterAttack(false, true);
				}

				bool isEnemy = state->battleMatchOwner(attacker, u);

				// this includes enemy units as well as attacker units under enemy's mind control
				if(isEnemy)
					ap.defenderDamageReduce += defenderDamageReduce;

				// damaging attacker's units (even those under enemy's mind control) is considered friendly fire
				if(attackerSide == u->unitSide())
					ap.collateralDamageReduce += defenderDamageReduce;

				if(u->unitId() == defender->unitId()
					|| (!attackInfo.shooting && state->isMeleeAttackPossible(u, attacker, hex)))
				{
					//FIXME: handle RANGED_RETALIATION ?
					ap.attackerDamageReduce += attackerDamageReduce;
				}

				defenderState->damage(damageDealt);

				if(u->unitId() == defender->unitId())
				{
					ap.defenderDead = !defenderState->alive();
				}
			}

			// one attack uses one shot, however many units it hits
			ap.attackerState->afterAttack(attackInfo.shooting, false);
			++strikesMade;
		}

		// the server casts at a unit aimed at which is still alive
		if(!damageCache.fightsForHuman && !atEmptyHex && attacker->hasBonusOfType(BonusType::SPELL_AFTER_ATTACK)
			&& state->battleMatchOwner(attacker, defender) && defenderStates.at(defender->unitId())->alive())
		{
			ap.effectDamageReduce = effectOfSpellsCastAfterAttack(attackInfo, *ap.attackerState,
				*defenderStates.at(defender->unitId()), strikesMade, ap.attackerDamageReduce - reduceBeforeStrikes, damageCache, state);
		}

		// ending the turn flanked or with the back to an enemy makes a different hex the better choice
		if(ap.attackerState->alive() && !damageCache.fightsForHuman)
		{
			auto ending = ap.attackerState;

			// such a unit ends the turn where it started, not at the hex it strikes from
			if(!attackInfo.shooting && attacker->hasBonusOfType(BonusType::RETURN_AFTER_STRIKE))
			{
				ending = ap.attackerState->acquireState();
				ending->setPosition(attacker->getPosition());
			}

			const auto risk = estimatePositionRisk(*ending, defenderStates, state);
			ap.positionRiskReduce = calculateDamageReduce(attacker, risk, damageCache);
		}

#if BATTLE_TRACE_LEVEL>=2
		logAi->trace("BattleAI AP: %s -> %s at %d from %d, affects %d units: d:%lld a:%lld c:%lld s:%lld",
			attackInfo.attacker->unitType()->getJsonKey(),
			attackInfo.defender->unitType()->getJsonKey(),
			ap.dest.toInt(), ap.from.toInt(), (int)ap.affectedUnits.size(),
			ap.defenderDamageReduce, ap.attackerDamageReduce, ap.collateralDamageReduce, ap.shootersBlockedDmg);
#endif

		if(!bestAp.dest.isValid() || ap.attackValue() > bestAp.attackValue())
			bestAp = ap;
	}

	// check how much damage we gain from blocking enemy shooters on this hex
	if(!stopped)
	{
		bestAp.shootersBlockedDmg = evaluateBlockedShootersDmg(attackInfo, hex, damageCache, state);

		// a unit thinned by a free strike on the way, or killed by the retaliation, does not hold shooters for long
		if(!damageCache.fightsForHuman && bestAp.attackerState && (bestAp.opportunityDamageReduce > 0 || !bestAp.attackerState->alive()))
			bestAp.shootersBlockedDmg = bestAp.shootersBlockedDmg * bestAp.attackerState->getAvailableHealth()
				/ std::max<int64_t>(1, attacker->getAvailableHealth()); // a simulated spell may have killed it
	}

#if BATTLE_TRACE_LEVEL>=1
	logAi->trace("BattleAI best AP: %s -> %s at %d from %d, affects %d units: d:%lld a:%lld c:%lld s:%lld",
		attackInfo.attacker->unitType()->getJsonKey(),
		attackInfo.defender->unitType()->getJsonKey(),
		bestAp.dest.toInt(), bestAp.from.toInt(), (int)bestAp.affectedUnits.size(),
		bestAp.defenderDamageReduce, bestAp.attackerDamageReduce, bestAp.collateralDamageReduce, bestAp.shootersBlockedDmg);
#endif

	//TODO other damage related to attack (eg. fire shield and other abilities)
	return bestAp;
}
