/*
 * PotentialTargets.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "PotentialTargets.h"
#include "../../lib/CStack.h"//todo: remove
#include "../../lib/battle/actions/AutomaticActions.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/spells/ISpellMechanics.h"

static bool isStanding(const CBattleInfoCallback & battle, EWallPart part)
{
	const auto state = battle.battleGetWallState(part);
	return state != EWallState::NONE && state != EWallState::DESTROYED;
}

bool hasWorkingTowers(const CBattleInfoCallback & battle)
{
	return isStanding(battle, EWallPart::KEEP) || isStanding(battle, EWallPart::UPPER_TOWER) || isStanding(battle, EWallPart::BOTTOM_TOWER);
}

bool mustStayInsideWalls(const CBattleInfoCallback & battle, const battle::Unit & unit, bool forHuman)
{
	if(unit.unitSide() != BattleSide::DEFENDER)
		return false;

	const auto walks = [&battle](const battle::Unit * other)
	{
		return other->unitSide() == BattleSide::ATTACKER && !battle.battleCanShoot(other);
	};

	if(hasWorkingTowers(battle))
		return !battle.battleGetUnitsIf(walks).empty();

	const bool wallsLeft = std::ranges::any_of(std::array{EWallPart::BOTTOM_WALL, EWallPart::BELOW_GATE, EWallPart::OVER_GATE,
		EWallPart::UPPER_WALL, EWallPart::GATE}, [&battle](EWallPart part){ return isStanding(battle, part); });

	if(forHuman || !wallsLeft || !battle.battleIsInsideWalls(unit.getPosition()))
		return false;

	// without towers the walls are worth holding only against an army which mostly has to walk in:
	// a smaller walking part can be held back while the shooters outside shoot the defenders down
	int64_t walking = 0;
	int64_t total = 0;
	for(const auto * other : battle.battleGetUnitsIf([](const battle::Unit * u)
		{
			return u->alive() && u->unitSide() == BattleSide::ATTACKER && !u->hasBonusOfType(BonusType::SIEGE_WEAPON);
		}))
	{
		const int64_t worth = static_cast<int64_t>(other->getCount()) * other->unitType()->getAIValue();
		total += worth;
		// a blocked shooter is not one which has to walk in
		if(!other->canShoot())
			walking += worth;
	}

	return walking > 0 && walking * 3 >= total * 2;
}

/// An ammo cart spares the shots of the units of its owner. It matters only while one of them has too few shots for a
/// whole battle without it
static bool ammoCartMatters(const CBattleInfoCallback & battle, const battle::Unit & cart)
{
	// the length of an average battle, as CombatValue assumes it
	static constexpr int battleRounds = 8;

	return !battle.battleGetUnitsIf([&](const battle::Unit * unit)
		{
			return unit->alive() && battle.battleMatchOwner(&cart, unit, true) && unit->hasBonusOfType(BonusType::SHOOTER)
				&& unit->acquireState()->shots.available() < battleRounds * static_cast<int>(unit->getTotalAttacks(true));
		}).empty();
}

/// The shot of an area shooter at the hex without a unit where it gains the most, if it gains anything
static std::optional<AttackPossibility> bestShotAtEmptyHex(
	const battle::Unit * attacker,
	DamageCache & damageCache,
	const std::shared_ptr<HypotheticBattle> & state)
{
	const auto mechanics = areaShotMechanics(attacker, *state);

	// Damage and immunity of a unit do not depend on the hex shot at, so each unit is computed once
	// and the hexes are ranked by sums. Only the best one gets a full evaluation.
	std::map<BattleHex, std::vector<std::pair<const battle::Unit *, float>>> reached;
	std::set<uint32_t> affectable;

	for(const auto * unit : state->battleGetUnitsIf([](const battle::Unit * u) { return u->isValidTarget(); }))
	{
		float gain = 0;
		bool checked = false;

		for(const auto & unitHex : unit->getHexes())
		{
			// distance is the same both ways, so these are also the hexes from which a shot reaches the unit
			const auto aims = mechanics->rangeInHexes(unitHex);
			if(aims.empty())
				continue;

			if(!checked)
			{
				if(!affectable.contains(unit->unitId()))
					for(const auto * hit : unitsInAreaShot(*mechanics, aims.front(), *state))
						affectable.insert(hit->unitId());
				if(!affectable.contains(unit->unitId()))
					break; // immune

				const auto damage = averageDmg(state->battleEstimateDamage(BattleAttackInfo(attacker, unit, 0, true)).damage);
				gain = AttackPossibility::calculateDamageReduce(unit, damage, damageCache);
				if(!state->battleMatchOwner(attacker, unit))
					gain = -gain;
				checked = true;
			}

			for(const auto & aim : aims)
			{
				auto & hits = reached[aim];
				if(hits.empty() || hits.back().first != unit) // both hexes of a wide unit may be in range
					hits.emplace_back(unit, gain);
			}
		}
	}

	float bestGain = 0;
	BattleHex bestAim;
	const battle::Unit * target = nullptr;

	for(const auto & [aim, hits] : reached)
	{
		float gain = 0;
		const battle::Unit * enemy = nullptr;
		for(const auto & [unit, unitGain] : hits)
		{
			gain += unitGain;
			if(!enemy && unitGain > 0)
				enemy = unit;
		}

		if(!enemy || gain <= bestGain || state->battleGetUnitByPos(aim, true) || !state->battleCanShoot(attacker, aim))
			continue;

		bestGain = gain;
		bestAim = aim;
		target = enemy;
	}

	if(!target)
		return std::nullopt;

	// the server refuses a shot at an empty hex at which the spell can not be cast
	if(mayAskAboutCasts(*state, attacker->getCasterOwner()) && !mechanics->canBeCastAt({battle::Destination(bestAim)}))
		return std::nullopt;

	BattleAttackInfo info(attacker, target, 0, true);
	info.defenderPos = bestAim;
	return AttackPossibility::evaluate(info, BattleHex::INVALID, damageCache, state);
}

PotentialTargets::PotentialTargets(
	const battle::Unit * attacker,
	DamageCache & damageCache,
	std::shared_ptr<HypotheticBattle> state)
{
	auto attackerInfo = state->battleGetUnitByID(attacker->unitId());
	auto reachability = state->getReachability(attackerInfo);
	auto avHexes = state->battleGetAvailableHexes(reachability, attackerInfo, false);

	//FIXME: this should part of battleGetAvailableHexes
	bool isBerserk = attackerInfo->hasBonusOfType(BonusType::ATTACKS_NEAREST_CREATURE);
	// the unit that a berserk attacker attacks, and the hex it attacks from, or nullptr if it attacks no unit
	const battle::Unit * berserkTarget = nullptr;
	BattleHex berserkAttackFrom = BattleHex::INVALID;
	bool berserkShoots = false;

	if(isBerserk)
	{
		const BattleAction forcedAction = AutomaticActions::chooseBerserkAction(*state, *attackerInfo);
		const bool melee = forcedAction.actionType == BattleActionID::MELEE_ATTACK
			|| forcedAction.actionType == BattleActionID::MELEE_ATTACK_AND_RETURN
			|| forcedAction.actionType == BattleActionID::LONG_WEAPON_ATTACK;
		berserkShoots = forcedAction.actionType == BattleActionID::RANGED_ATTACK;

		if(melee || berserkShoots)
		{
			const battle::Target target = forcedAction.getTarget(state.get());
			const battle::Destination & attacked = target.back();
			berserkTarget = attacked.unitValue ? attacked.unitValue : state->battleGetUnitByPos(attacked.hexValue, true);
			if(melee)
				berserkAttackFrom = target.front().hexValue;
		}
	}

	auto aliveUnits = state->battleGetUnitsIf([=](const battle::Unit * unit)
	{
		return unit->isValidTarget() && !unit->isInvincible() && unit->unitId() != attackerInfo->unitId();
	});

	// only for computer players. Neither shot at nor walked to: destroying it changes nothing
	if(!damageCache.fightsForHuman && !isBerserk)
	{
		vstd::erase_if(aliveUnits, [&state](const battle::Unit * unit)
		{
			return unit->isAmmoCart() && !ammoCartMatters(*state, *unit);
		});
	}

	for(auto defender : aliveUnits)
	{
		if(!isBerserk && !state->battleMatchOwner(attackerInfo, defender))
			continue;

		auto GenerateAttackInfo = [&](bool shooting, const BattleHex & hex) -> AttackPossibility
		{
			int distance = hex.isValid() ? reachability.distances[hex.toInt()] : 0;
			auto bai = BattleAttackInfo(attackerInfo, defender, distance, shooting);

			return AttackPossibility::evaluate(bai, hex, damageCache, state);
		};

		if(isBerserk)
		{
			if (berserkTarget && defender->unitId() == berserkTarget->unitId())
			{
				possibleAttacks.push_back(GenerateAttackInfo(berserkShoots, berserkAttackFrom));
			}
			else
			{
				unreachableEnemies.push_back(defender);
			}
		}
		else if(state->battleCanShoot(attackerInfo, defender->getPosition()))
		{
			possibleAttacks.push_back(GenerateAttackInfo(true, BattleHex::INVALID));
		}
		else
		{
			// a blocked war machine, e.g. Ballista, can neither shoot nor fight in melee
			for(const BattleHex & hex : avHexes)
			{
				if(!attackerInfo->isMeleeAttacker() || !state->isMeleeAttackPossible(attackerInfo, defender, hex))
					continue;

				auto bai = GenerateAttackInfo(false, hex);
				// such a move would be simulated as if the unit could attack in the following turns
				if(!bai.affectedUnits.empty() && !bai.moveFails)
					possibleAttacks.push_back(bai);
			}

			if(!vstd::contains_if(possibleAttacks, [=](const AttackPossibility & pa) { return pa.attack.defender->unitId() == defender->unitId(); }))
				unreachableEnemies.push_back(defender);
		}
	}

	// only for computer players. A berserk unit gets a forced action
	if(!damageCache.fightsForHuman && !isBerserk && attackerInfo->hasBonusOfType(BonusType::SPELL_LIKE_ATTACK))
	{
		// shots which damage the own side more than the enemy are not made
		std::erase_if(possibleAttacks, [](const AttackPossibility & ap)
		{
			return ap.attack.shooting && ap.collateralDamageReduce > ap.defenderDamageReduce;
		});

		if(state->battleCanTargetEmptyHex(attackerInfo) && state->battleCanShoot(attackerInfo))
		{
			// added only if better than every attack on a unit, so the exchange has at most one more to evaluate
			if(auto shot = bestShotAtEmptyHex(attackerInfo, damageCache, state))
			{
				const auto beats = [&shot](const AttackPossibility & other)
				{
					return shot->damageDiff() > other.damageDiff() && !vstd::isAlmostEqual(shot->damageDiff(), other.damageDiff());
				};

				if(std::ranges::all_of(possibleAttacks, beats))
					possibleAttacks.push_back(std::move(*shot));
			}
		}
	}

	std::ranges::sort(possibleAttacks, [](const AttackPossibility & lhs, const AttackPossibility & rhs) -> bool
	{
		return lhs.damageDiff() > rhs.damageDiff();
	});

	// an attack the unit is not allowed to make cannot stand in for the others
	const bool insideOnly = !attackerInfo->canShoot() && mustStayInsideWalls(*state, *attackerInfo, damageCache.fightsForHuman); // as findBestTarget does
	const auto allowed = [&](const AttackPossibility & ap)
	{
		return !insideOnly || ap.attack.shooting || state->battleIsInsideWalls(ap.from);
	};

	// While the unit attacked lives, every own unit of the simulated exchange attacks it, after its death each picks
	// its best target. So the exchange can rate destroying a war machine at once above hitting a creature stack, and
	// such an attack stays only if its own trade beats the best one against creatures. An ammo cart which is still a
	// target stays: its value does not include the shots it spares
	if(!damageCache.fightsForHuman && !isBerserk)
	{
		const auto onWarMachine = [](const AttackPossibility & ap) { return ap.attack.defender->hasBonusOfType(BonusType::SIEGE_WEAPON); };
		const auto bestOnCreatures = std::ranges::find_if(possibleAttacks, [&](const AttackPossibility & ap)
		{
			return !onWarMachine(ap) && allowed(ap);
		});

		if(bestOnCreatures != possibleAttacks.end())
		{
			possibleAttacks.erase(std::remove_if(bestOnCreatures, possibleAttacks.end(), [&](const AttackPossibility & ap)
			{
				return onWarMachine(ap) && !ap.attack.defender->isAmmoCart();
			}), possibleAttacks.end());
		}
	}

	// An exchange simulated over the next turns can rate a move higher than hitting the blocker even when the free
	// strike costs more than the move gains. So a provoking attack stays only if its own trade beats the best one
	// that provokes no strike.
	const auto provokes = [](const AttackPossibility & ap) { return ap.opportunityDamageReduce > 0; };
	const auto bestWithoutStrike = std::ranges::find_if(possibleAttacks, [&](const AttackPossibility & ap)
	{
		return !provokes(ap) && allowed(ap);
	});

	if(bestWithoutStrike != possibleAttacks.end())
		possibleAttacks.erase(std::remove_if(bestWithoutStrike, possibleAttacks.end(), provokes), possibleAttacks.end());
}

int64_t PotentialTargets::bestActionValue() const
{
	if(possibleAttacks.empty())
		return 0;

	return bestAction().attackValue();
}

const AttackPossibility & PotentialTargets::bestAction() const
{
	if(possibleAttacks.empty())
		throw std::runtime_error("No best action, since we don't have any actions");

	return possibleAttacks.front();
}
