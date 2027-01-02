/*
 * FightOracle.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "../../StdInc.h"
#include "FightOracle.h"
#include "FightOracleData.h"

#include "../../../../lib/CCreatureHandler.h"
#include "../../../../lib/GameLibrary.h"
#include "../../../../lib/entities/faction/CFaction.h"
#include "../../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../../lib/mapObjects/army/CCommanderInstance.h"
#include "../../../../lib/mapObjects/army/CStackBasicDescriptor.h"

#include <boost/container/small_vector.hpp>

namespace NK2AI
{

namespace
{

/// Inputs of the trees, in the order the model was fitted with
enum Feature
{
	LOG_RATIO_HERO,
	FOE_FACTOR,
	LOG_RATIO,
	SHOOT_FIRST,
	LOG_LANCHESTER,
	LOG_VALUE_GUARD,
	SPELL_DAMAGE,
	SKILL_EARTH_MAGIC,
	COUNT_GUARD,
	COMMANDER,
	LOG_DPS_RATIO,
	SHOT_AT_FIRST,
	SPEED_ARMY,
	ARMY_TWO_HEX_ATTACK_BREATH,
	FASTER_GUARD,
	ARMY_UNDEAD,
	UNIT_VALUE_ARMY,
	SHOOTER_GUARD,
	MANA,
	UNIT_VALUE_GUARD,
	UNIT_HP_GUARD,
	ATTACK,
	FASTER_ARMY,
	ARMY_SPELL_DAMAGE_REDUCTION,
	SPEED_GUARD,
	MAX_SPEED_ARMY,
	SHOOTER_ARMY,
	ARMY_SPELL_LIKE_ATTACK,
	ARMY_NO_MELEE_PENALTY,
	COUNT_ARMY,
	LOG_HP_RATIO,
	LOG_VALUE_ARMY,
	UNIT_HP_ARMY,
	TERRAIN,
	ARMY_MECHANICAL,
	SKILL_WISDOM,
	ARMY_NO_DISTANCE_PENALTY,
	ATTACK_ARMY,
	MAX_SPEED_GUARD,
	SHOOT_DPS_ARMY,
	NATIVE_ARMY,
	ARMY_SPELLCASTER,
	GUARD_SPELLCASTER,
	DEFENSE_GUARD,
	TOP_STACK_ARMY,
	FLYER_ARMY,
	SKILL_TACTICS,
	DEFENSE_ARMY,
	END
};

static_assert(END == FightOracle::FEATURE_COUNT && END == FightData::FEATURES, "every input the trees read needs a value");

constexpr bool treesReadKnownFeatures()
{
	for(const auto & tree : FightData::FEATURE)
		for(const auto feature : tree)
			if(feature >= FightData::FEATURES)
				return false;
	return true;
}

static_assert(treesReadKnownFeatures(), "predict() indexes the inputs with the features of the trees unchecked");

struct Ability
{
	Feature feature;
	BonusType type;
};

constexpr std::array ABILITIES
{
	Ability{ARMY_TWO_HEX_ATTACK_BREATH, BonusType::TWO_HEX_ATTACK_BREATH},
	Ability{ARMY_UNDEAD, BonusType::UNDEAD},
	Ability{ARMY_SPELL_DAMAGE_REDUCTION, BonusType::SPELL_DAMAGE_REDUCTION},
	Ability{ARMY_NO_MELEE_PENALTY, BonusType::NO_MELEE_PENALTY},
	Ability{ARMY_NO_DISTANCE_PENALTY, BonusType::NO_DISTANCE_PENALTY},
	Ability{ARMY_SPELL_LIKE_ATTACK, BonusType::SPELL_LIKE_ATTACK},
	Ability{ARMY_MECHANICAL, BonusType::MECHANICAL},
	Ability{ARMY_SPELLCASTER, BonusType::SPELLCASTER}
};

/// Terrain the model counts as native for a faction, by the faction identifier without its scope
int nativeTerrain(const std::string & faction)
{
	static const std::map<std::string, int> terrains =
	{
		{"castle", ETerrainId::GRASS},
		{"rampart", ETerrainId::GRASS},
		{"tower", ETerrainId::SNOW},
		{"inferno", ETerrainId::LAVA},
		{"necropolis", ETerrainId::DIRT},
		{"dungeon", ETerrainId::SUBTERRANEAN},
		{"stronghold", ETerrainId::ROUGH},
		{"fortress", ETerrainId::SWAMP},
		{"conflux", ETerrainId::GRASS}
	};
	const auto found = terrains.find(faction.substr(faction.find(':') + 1));
	return found == terrains.end() ? -1 : found->second;
}

/// The stat as the creature config states it, the input of the model. getBaseAttack() and the like also add
/// abilities which change the stat only under a condition, e.g. while defending
int configuredStat(const CCreature & creature, BonusType type, BonusSubtypeID subtype = {})
{
	for(const auto & bonus : creature.getExportedBonusList())
		if(bonus->type == type && bonus->subtype == subtype && bonus->source == BonusSource::CREATURE_ABILITY && bonus->valType == BonusValueType::BASE_NUMBER)
			return bonus->val;
	return 0;
}

double damageMultiplier(double attack, double defense)
{
	const double difference = attack - defense;
	return difference >= 0 ? 1 + std::min(.05 * difference, 3.0) : 1 - std::min(-.025 * difference, .7);
}

}

struct FightOracle::Side
{
	struct Stack
	{
		const Creature * creature;
		int count;

		int64_t value() const
		{
			return static_cast<int64_t>(creature->value) * count;
		}
	};

	boost::container::small_vector<Stack, GameConstants::ARMY_SIZE> stacks;
	float foeFactor = 0; ///< of the first stack of the largest value
	double value = 1;
	double hitPoints = 1;

	/// share of the army value in stacks the predicate holds for
	template<typename Predicate>
	double share(const Predicate & predicate) const
	{
		int64_t sum = 0;
		for(const auto & stack : stacks)
			if(predicate(*stack.creature))
				sum += stack.value();
		return sum / value;
	}

	/// mean over the stacks, weighted by their value
	template<typename Property>
	double average(const Property & property) const
	{
		double sum = 0;
		for(const auto & stack : stacks)
			sum += static_cast<double>(property(*stack.creature)) * stack.creature->value * stack.count;
		return sum / value;
	}

	int maxSpeed() const
	{
		int result = 0;
		for(const auto & stack : stacks)
			result = std::max(result, stack.creature->speed);
		return result;
	}

	int count() const
	{
		int result = 0;
		for(const auto & stack : stacks)
			result += stack.count;
		return result;
	}
};

int FightHero::strongestSpellDamage(const std::set<SpellID> & spells, int spellPower, int mana)
{
	struct DamageSpell
	{
		SpellID::Type spell;
		int base;
		int perPower;
		int cost;
	};
	// without school mastery, from SPTRAITS.TXT: the model was fitted with these numbers
	static constexpr std::array DAMAGE_SPELLS
	{
		DamageSpell{SpellID::MAGIC_ARROW, 10, 10, 5},
		DamageSpell{SpellID::ICE_BOLT, 10, 20, 8},
		DamageSpell{SpellID::LIGHTNING_BOLT, 10, 25, 10},
		DamageSpell{SpellID::FIREBALL, 15, 10, 15},
		DamageSpell{SpellID::FROST_RING, 15, 10, 12},
		DamageSpell{SpellID::CHAIN_LIGHTNING, 25, 40, 24},
		DamageSpell{SpellID::METEOR_SHOWER, 25, 25, 16},
		DamageSpell{SpellID::IMPLOSION, 100, 75, 30},
		DamageSpell{SpellID::INFERNO, 20, 10, 16},
		DamageSpell{SpellID::ARMAGEDDON, 30, 50, 24}
	};

	int result = 0;
	for(const auto & damage : DAMAGE_SPELLS)
		if(mana >= damage.cost && spells.count(damage.spell))
			result = std::max(result, damage.base + damage.perPower * spellPower);
	return result;
}

FightHero FightHero::read(const CGHeroInstance & hero)
{
	FightHero result;
	result.attack = hero.getPrimSkillLevel(PrimarySkill::ATTACK);
	result.defense = hero.getPrimSkillLevel(PrimarySkill::DEFENSE);
	result.spellPower = hero.getPrimSkillLevel(PrimarySkill::SPELL_POWER);
	result.mana = hero.mana;
	result.offence = hero.getSecSkillLevel(SecondarySkill::OFFENCE);
	result.archery = hero.getSecSkillLevel(SecondarySkill::ARCHERY);
	result.armorer = hero.getSecSkillLevel(SecondarySkill::ARMORER);
	result.earthMagic = hero.getSecSkillLevel(SecondarySkill::EARTH_MAGIC);
	result.wisdom = hero.getSecSkillLevel(SecondarySkill::WISDOM);
	result.tactics = hero.getSecSkillLevel(SecondarySkill::TACTICS);
	result.spellDamage = strongestSpellDamage(hero.getSpellsInSpellbook(), result.spellPower, result.mana);

	if(const auto * commander = hero.getCommander(); commander && commander->alive)
		result.commanderLevel = commander->level;

	return result;
}

FightOracle::FightOracle()
{
	std::map<std::string_view, float> foes;
	for(const auto & foe : FightData::FOES)
		foes.emplace(foe.creature, foe.factor);

	creatures.resize(LIBRARY->creh->size());

	for(const auto * type : LIBRARY->creh->getObjects())
	{
		if(!type)
			continue;

		auto & creature = creatures.at(type->getIndex());
		creature.value = type->getAIValue();
		creature.hitPoints = std::max(1, configuredStat(*type, BonusType::STACK_HEALTH));
		creature.attack = configuredStat(*type, BonusType::PRIMARY_SKILL, BonusSubtypeID(PrimarySkill::ATTACK));
		creature.defense = configuredStat(*type, BonusType::PRIMARY_SKILL, BonusSubtypeID(PrimarySkill::DEFENSE));
		creature.damage = (configuredStat(*type, BonusType::CREATURE_DAMAGE, BonusCustomSubtype::creatureDamageMin)
			+ configuredStat(*type, BonusType::CREATURE_DAMAGE, BonusCustomSubtype::creatureDamageMax)) / 2.0;
		creature.speed = configuredStat(*type, BonusType::STACKS_SPEED);
		creature.nativeTerrain = nativeTerrain(type->getFactionID().toEntity(LIBRARY)->getJsonKey());

		if(const auto foe = foes.find(type->getJsonKey()); foe != foes.end())
			creature.foeFactor = foe->second;

		creature.shooter = configuredStat(*type, BonusType::SHOTS) != 0;

		// only what the creature config lists: stack experience and hero bonuses are not inputs of the model
		for(const auto & bonus : type->getExportedBonusList())
		{
			if(bonus->source != BonusSource::CREATURE_ABILITY)
				continue;

			creature.shooter = creature.shooter || bonus->type == BonusType::SHOOTER;
			creature.flyer = creature.flyer || bonus->type == BonusType::FLYING;
			creature.doubleStrike = creature.doubleStrike || bonus->type == BonusType::ADDITIONAL_ATTACK;

			for(size_t i = 0; i < ABILITIES.size(); ++i)
				if(bonus->type == ABILITIES[i].type)
					creature.abilities |= 1u << i;
		}
	}
}

FightOracle::Side FightOracle::readSide(const CCreatureSet & army, const CStackBasicDescriptor * ally) const
{
	Side side;
	int64_t value = 0;
	int64_t hitPoints = 0;
	int64_t strongestValue = -1;

	const auto addStack = [&](CreatureID creature, int count)
	{
		const Side::Stack stack{&creatures.at(creature.getNum()), count};
		side.stacks.push_back(stack);
		value += stack.value();
		hitPoints += static_cast<int64_t>(stack.creature->hitPoints) * stack.count;

		if(stack.value() > strongestValue)
		{
			strongestValue = stack.value();
			side.foeFactor = stack.creature->foeFactor;
		}
	};

	for(const auto & [slot, instance] : army.Slots())
		addStack(instance->getCreatureID(), instance->getCount());

	if(ally)
		addStack(ally->getId(), ally->getCount());

	side.value = std::max<int64_t>(1, value);
	side.hitPoints = std::max<int64_t>(1, hitPoints);
	return side;
}

FightOracle::Features FightOracle::computeFeatures(const FightHero & hero, const Side & army, const Side & guard, TerrainId terrain)
{
	// the values have to match the ones the trees were fitted with bit for bit, so keep the order of the operations
	static constexpr std::array OFFENCE_BONUS{0.0, .1, .2, .3};
	static constexpr std::array ARCHERY_BONUS{0.0, .1, .25, .5};
	static constexpr std::array ARMORER_BONUS{0.0, .05, .1, .15};
	const double offence = OFFENCE_BONUS[std::min(3, hero.offence)];
	const double archery = ARCHERY_BONUS[std::min(3, hero.archery)];
	const double armorer = ARMORER_BONUS[std::min(3, hero.armorer)];

	const auto speed = [](const Creature & c) { return c.speed; };
	const auto attack = [](const Creature & c) { return c.attack; };
	const auto defense = [](const Creature & c) { return c.defense; };
	const auto unitValue = [](const Creature & c) { return c.value; };
	const auto unitHitPoints = [](const Creature & c) { return c.hitPoints; };
	const auto shooter = [](const Creature & c) { return c.shooter; };

	const double armyDefense = army.average(defense);
	const double guardDefense = guard.average(defense);

	double armyDamage = 0;
	double armyShooting = 0;
	for(const auto & [creature, count] : army.stacks)
	{
		const double multiplier = damageMultiplier(creature->attack + hero.attack, guardDefense);
		const double damage = count * creature->damage * multiplier * (1 + (creature->shooter ? archery : offence)) * (creature->doubleStrike ? 2 : 1);
		armyDamage += damage;
		if(creature->shooter)
			armyShooting += damage;
	}

	double guardDamage = 0;
	double guardShooting = 0;
	for(const auto & [creature, count] : guard.stacks)
	{
		const double multiplier = damageMultiplier(creature->attack, armyDefense + hero.defense);
		const double damage = count * creature->damage * multiplier * (1 - armorer) * (creature->doubleStrike ? 2 : 1);
		guardDamage += damage;
		if(creature->shooter)
			guardShooting += damage;
	}

	armyDamage = std::max(1e-3, armyDamage);
	guardDamage = std::max(1e-3, guardDamage);

	const double lanchester = (guard.hitPoints * guardDamage) / (army.hitPoints * armyDamage);
	const double ratio = guard.value / army.value;
	const double heroStrength = std::sqrt((1 + .05 * hero.attack) * (1 + .05 * hero.defense));
	const int armyFastest = army.maxSpeed();
	const int guardFastest = guard.maxSpeed();
	const double armyRounds = std::ceil(14 / std::max(1.0, army.average(speed)));
	const double guardRounds = std::ceil(14 / std::max(1.0, guard.average(speed)));

	int64_t topStack = 0;
	for(const auto & stack : army.stacks)
		topStack = std::max(topStack, stack.value());

	Features x{};
	const auto set = [&x](Feature feature, double value)
	{
		x[feature] = static_cast<float>(value);
	};

	set(LOG_RATIO_HERO, std::log(std::max(1e-6, ratio / heroStrength)));
	set(FOE_FACTOR, guard.foeFactor);
	set(LOG_RATIO, std::log(std::max(1e-6, ratio)));
	set(SHOOT_FIRST, std::min(3.0, armyShooting * guardRounds / guard.hitPoints));
	set(LOG_LANCHESTER, std::log(std::max(1e-6, lanchester)));
	set(LOG_VALUE_GUARD, std::log(guard.value));
	set(SPELL_DAMAGE, hero.spellDamage / guard.hitPoints);
	set(SKILL_EARTH_MAGIC, hero.earthMagic);
	set(COUNT_GUARD, std::log(guard.count()));
	set(COMMANDER, hero.commanderLevel);
	set(LOG_DPS_RATIO, std::log(guardDamage / armyDamage));
	set(SHOT_AT_FIRST, std::min(3.0, guardShooting * armyRounds / army.hitPoints));
	set(FASTER_GUARD, guard.share([armyFastest](const Creature & c) { return c.speed > armyFastest; }));
	set(SPEED_ARMY, army.average(speed));
	set(UNIT_VALUE_ARMY, std::log(std::max(1.0, army.average(unitValue))));
	set(UNIT_HP_GUARD, std::log(std::max(1.0, guard.average(unitHitPoints))));
	set(MANA, hero.mana);
	set(ATTACK, hero.attack);
	set(COUNT_ARMY, std::log(army.count()));
	set(FASTER_ARMY, army.share([guardFastest](const Creature & c) { return c.speed > guardFastest; }));
	set(MAX_SPEED_ARMY, armyFastest);
	set(UNIT_VALUE_GUARD, std::log(std::max(1.0, guard.average(unitValue))));
	set(SPEED_GUARD, guard.average(speed));
	set(LOG_HP_RATIO, std::log(guard.hitPoints / army.hitPoints));
	set(SHOOTER_GUARD, guard.share(shooter));
	set(TERRAIN, terrain.getNum());
	set(SHOOTER_ARMY, army.share(shooter));
	set(UNIT_HP_ARMY, std::log(std::max(1.0, army.average(unitHitPoints))));
	set(LOG_VALUE_ARMY, std::log(army.value));
	set(SKILL_WISDOM, hero.wisdom);
	set(ATTACK_ARMY, army.average(attack));
	set(SHOOT_DPS_ARMY, armyShooting / armyDamage);
	set(MAX_SPEED_GUARD, guardFastest);
	set(TOP_STACK_ARMY, topStack / army.value);
	set(FLYER_ARMY, army.share([](const Creature & c) { return c.flyer; }));
	set(NATIVE_ARMY, army.share([terrain](const Creature & c) { return c.nativeTerrain == terrain.getNum(); }));
	set(DEFENSE_GUARD, guardDefense);
	set(DEFENSE_ARMY, armyDefense);
	set(SKILL_TACTICS, hero.tactics);

	for(size_t i = 0; i < ABILITIES.size(); ++i)
	{
		const auto has = [i](const Creature & c) { return (c.abilities & (1u << i)) != 0; };
		set(ABILITIES[i].feature, army.share(has));
		// the only ability the model also reads of the guard
		if(ABILITIES[i].type == BonusType::SPELLCASTER)
			set(GUARD_SPELLCASTER, guard.share(has));
	}

	return x;
}

double FightOracle::predict(const Features & features)
{
	double sum = FightData::BASELINE;
	for(int tree = 0; tree < FightData::TREES; ++tree)
	{
		size_t node = 0;
		for(int depth = 0; depth < 4; ++depth)
			node = 2 * node + 1 + (features[FightData::FEATURE[tree][node]] > FightData::THRESHOLD[tree][node]);
		sum += FightData::LEAF[tree][node - 15];
	}
	return std::min(1.0, std::exp(sum));
}

std::optional<double> FightOracle::lossShare(const FightHero & hero, const CCreatureSet & army, const CCreatureSet & guard, TerrainId terrain, const CStackBasicDescriptor * ally) const
{
	const auto armySide = readSide(army, ally);
	const auto guardSide = readSide(guard);

	if(guardSide.value > MAX_GUARD_RATIO * armySide.value)
		return std::nullopt;

	return predict(computeFeatures(hero, armySide, guardSide, terrain));
}

}
