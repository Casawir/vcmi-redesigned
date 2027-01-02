/*
 * HeroSpecialization.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "HeroSpecialization.h"

#include "CHero.h"
#include "CHeroClass.h"

#include "../../CSkillHandler.h"

#include "../../CCreatureHandler.h"
#include "../../GameLibrary.h"
#include "../../IGameSettings.h"
#include "../../bonuses/Bonus.h"
#include "../../bonuses/BonusList.h"
#include "../../bonuses/Updaters.h"
#include "../../constants/StringConstants.h"
#include "../../json/JsonBonus.h"
#include "../../json/JsonNode.h"
#include "../../mapObjects/CGHeroInstance.h"
#include "../../mapObjects/army/CStackInstance.h"
#include "../../modding/IdentifierStorage.h"
#include "../../modding/ModScope.h"
#include "../../modding/IdentifierResolver.h"

static bool isOfCreature(const CStackInstance & stack, const CreatureID & creature)
{
	return stack.getCreatureID() == creature || stack.getCreature()->isUpgradeOf(creature);
}

/// Part of the army strength, in percent, held by the stacks the predicate accepts
template<typename Predicate>
static int armyShare(const CGHeroInstance & hero, const Predicate & predicate)
{
	int64_t total = 0;
	int64_t accepted = 0;
	for(const auto & slot : hero.Slots())
	{
		const int64_t strength = static_cast<int64_t>(slot.second->getCreature()->getAIValue()) * slot.second->getCount();
		total += strength;
		if(predicate(*slot.second))
			accepted += strength;
	}
	return total > 0 ? static_cast<int>(accepted * 100 / total) : 0;
}

/// Specialty of a hero type without the fields that differ between two types with the same specialty
static std::vector<std::string> specialtyKey(const HeroTypeID & type)
{
	std::vector<std::string> result;
	for(const auto & bonus : type.toHeroType()->specialty)
	{
		JsonNode node = bonus->toJsonNode();
		node.Struct().erase("sourceType");
		node.Struct().erase("sourceID");
		node.Struct().erase("description");
		result.push_back(node.toCompactString());
	}
	std::ranges::sort(result);
	return result;
}

static std::optional<CreatureID> creatureFromJson(const JsonNode & node)
{
	const auto index = LIBRARY->identifiers()->getIdentifier("creature", node);
	return index ? std::optional(CreatureID(*index)) : std::nullopt;
}

/// Counterpart of meets(), which decides whether the hero has all of it
static void describe(const JsonNode & requirement, MetaString & text)
{
	bool first = true;
	const auto next = [&]()
	{
		if(!first)
			text.appendTextID("vcmi.specialization.and");
		first = false;
	};

	if(!requirement["level"].isNull())
	{
		next();
		text.appendTextID("vcmi.specialization.heroLevel");
		text.appendRawString(" " + std::to_string(requirement["level"].Integer()));
	}

	for(const auto & [name, level] : requirement["skills"].Struct())
	{
		const auto skill = LIBRARY->identifiers()->getIdentifier(level.getModScope(), "secondarySkill", name);
		if(!skill)
			continue;
		next();
		text.appendTextID(SecondarySkill(*skill).toEntity(LIBRARY)->getNameTextID());
		text.appendRawString(" - ");
		text.appendTextID("vcmi.specialization.level", level.Integer());
	}

	for(const auto & [name, level] : requirement["primary"].Struct())
	{
		const auto position = vstd::find_pos(NPrimarySkill::names, name);
		if(position < 0)
			continue;
		next();
		text.appendTextID("core.priskill", position);
		text.appendRawString(" " + std::to_string(level.Integer()));
	}

	if(!requirement["creature"].isNull())
	{
		if(const auto creature = creatureFromJson(requirement["creature"]))
		{
			next();
			text.appendTextID(creature->toCreature()->getNamePluralTextID());
			text.appendTextID("vcmi.specialization.inArmy");
		}
	}

	if(!requirement["anyOf"].Vector().empty())
	{
		// next to other parts the alternatives are kept apart from them by brackets
		const bool brackets = !first && requirement["anyOf"].Vector().size() > 1;
		next();
		if(brackets)
			text.appendRawString("(");
		bool firstAlternative = true;
		for(const auto & alternative : requirement["anyOf"].Vector())
		{
			if(!firstAlternative)
				text.appendTextID("vcmi.specialization.or");
			firstAlternative = false;
			describe(alternative, text);
		}
		if(brackets)
			text.appendRawString(")");
	}
}

static bool meets(const JsonNode & requirement, const CGHeroInstance & hero)
{
	if(static_cast<int64_t>(hero.level) < requirement["level"].Integer())
		return false;

	for(const auto & [name, level] : requirement["skills"].Struct())
	{
		const auto skill = LIBRARY->identifiers()->getIdentifier(level.getModScope(), "secondarySkill", name);
		if(!skill || hero.getSecSkillLevel(SecondarySkill(*skill)) < level.Integer())
			return false;
	}

	for(const auto & [name, level] : requirement["primary"].Struct())
	{
		const auto position = vstd::find_pos(NPrimarySkill::names, name);
		if(position < 0)
		{
			logMod->error("Hero specialization requires unknown primary skill '%s'", name);
			return false;
		}
		if(hero.getPrimSkillLevel(PrimarySkill(position)) < level.Integer())
			return false;
	}

	if(!requirement["creature"].isNull())
	{
		const auto creature = creatureFromJson(requirement["creature"]);
		// not armyShare(), which rounds a small stack of a large army down to nothing
		if(!creature || std::ranges::none_of(hero.Slots(), [&](const auto & slot){ return isOfCreature(*slot.second, *creature); }))
			return false;
	}

	const auto & alternatives = requirement["anyOf"].Vector();
	return alternatives.empty()
		|| std::any_of(alternatives.begin(), alternatives.end(), [&](const JsonNode & entry){ return meets(entry, hero); });
}

HeroSpecialization::HeroSpecialization(const std::string & id, const IGameSettings & settings)
	: id(id)
	, config(settings.getValue(EGameSettings::HEROES_SPECIALIZATIONS)[id])
{
}

std::vector<std::string> HeroSpecialization::allIds(const IGameSettings & settings)
{
	std::vector<std::string> result;
	for(const auto & entry : settings.getValue(EGameSettings::HEROES_SPECIALIZATIONS).Struct())
		if(!entry.second.isNull())
			result.push_back(entry.first);

	// entries of one kind stay next to each other, whatever their ids are
	const auto order = [&settings](const std::string & id)
	{
		return settings.getValue(EGameSettings::HEROES_SPECIALIZATIONS)[id]["order"].Integer();
	};
	std::stable_sort(result.begin(), result.end(), [&order](const std::string & a, const std::string & b){ return order(a) < order(b); });
	return result;
}

std::optional<HeroTypeID> HeroSpecialization::copiedHeroType() const
{
	if(config["hero"].isNull())
		return std::nullopt;

	const auto index = LIBRARY->identifiers()->getIdentifier("hero", config["hero"]);
	return index ? std::optional(HeroTypeID(*index)) : std::nullopt;
}

std::string HeroSpecialization::getNameTextID() const
{
	if(const auto source = copiedHeroType())
		return source->toHeroType()->getSpecialtyNameTextID();
	return "vcmi.specialization." + id + ".name";
}

std::string HeroSpecialization::getDescriptionTextID() const
{
	if(const auto source = copiedHeroType())
		return source->toHeroType()->getSpecialtyDescriptionTextID();
	return "vcmi.specialization." + id + ".description";
}

MetaString HeroSpecialization::requirementsText() const
{
	MetaString result;
	describe(config["requires"], result);
	return result;
}

std::string HeroSpecialization::getImage() const
{
	return config["image"].String();
}

bool HeroSpecialization::lacksCopiedHero() const
{
	return !config["hero"].isNull() && !copiedHeroType();
}

bool HeroSpecialization::isAvailableTo(const CGHeroInstance & hero) const
{
	// such an entry has nothing to give
	if(lacksCopiedHero())
		return false;

	const auto source = copiedHeroType();
	// a second copy of the hero's own specialty would add up with it
	if(source && specialtyKey(*source) == specialtyKey(hero.getHeroTypeID()))
		return false;
	return meets(config["requires"], hero);
}

bool HeroSpecialization::isListedFor(const CGHeroInstance & hero) const
{
	if(vstd::contains(hero.specializations, id))
		return true;
	return !lacksCopiedHero() && (config["requires"]["creature"].isNull() || isAvailableTo(hero));
}

std::vector<std::shared_ptr<Bonus>> HeroSpecialization::bonuses(const HeroTypeID & recipient) const
{
	std::vector<std::shared_ptr<Bonus>> result;

	if(const auto source = copiedHeroType())
	{
		for(const auto & bonus : source->toHeroType()->specialty)
			result.push_back(std::make_shared<Bonus>(*bonus));
	}
	else
	{
		InstantIdentifierResolver resolver(*LIBRARY->identifiers());
		for(const auto & entry : config["bonuses"].Struct())
		{
			if(auto bonus = JsonUtils::parseBonus(entry.second, resolver))
			{
				// naming the source of a hero specialty bonus looks up the hero type
				bonus->sid = BonusSourceID(recipient);
				result.push_back(bonus);
			}
			else
				logMod->error("Hero specialization '%s' has an invalid bonus '%s'", id, entry.first);
		}
	}

	for(const auto & bonus : result)
	{
		bonus->source = BonusSource::HERO_SPECIAL;
		bonus->duration = BonusDuration::PERMANENT;
		// other types are described by the text of the bonus type, as in the specialties of hero types
		if(bonus->description.empty() && (bonus->type == BonusType::LUCK || bonus->type == BonusType::MORALE))
		{
			bonus->description.appendTextID(getNameTextID());
			bonus->description.appendRawString(" %+d");
		}
	}
	return result;
}

static bool givesGold(const Bonus & bonus)
{
	return bonus.type == BonusType::GENERATE_RESOURCE && bonus.subtype == BonusSubtypeID(GameResID(EGameResID::GOLD));
}

// a skill specialty adds nothing by itself, its gold counts with that of the skill
static bool raisesSkillBonus(const Bonus & bonus)
{
	return bonus.valType == BonusValueType::PERCENT_TO_TARGET_TYPE && bonus.targetSourceType == BonusSource::SECONDARY_SKILL;
}

int HeroSpecialization::dailyGold(const CGHeroInstance & hero) const
{
	BonusList gold;
	for(const auto & bonus : bonuses(hero.getHeroTypeID()))
	{
		// a limiter is checked only by the bonus system, so conditional gold is left out instead of counted while inactive
		if(givesGold(*bonus) && !raisesSkillBonus(*bonus) && !bonus->limiter)
			gold.push_back(bonus->updater ? bonus->updater->createUpdatedBonus(bonus, hero) : bonus);
	}
	return gold.totalValue();
}

int HeroSpecialization::aiValue(const CGHeroInstance & hero) const
{
	const JsonNode & value = config["aiValue"];
	int result = static_cast<int>(value[hero.getHeroClass()->isMagicHero() ? "magic" : "might"].Integer());

	if(value["scaleByShooters"].Bool())
		result = result * armyShare(hero, [](const CStackInstance & stack){ return stack.hasBonusOfType(BonusType::SHOOTER); }) / 100;

	// a lookup of a missing name would be logged as an error of the mod
	if(const JsonNode & required = config["requires"]["creature"]; !required.isNull())
		if(const auto creature = creatureFromJson(required))
			result = result * armyShare(hero, [&](const CStackInstance & stack){ return isOfCreature(stack, *creature); }) / 100;

	// gold that the limit on skill gold would not pay is of no use
	if(const int gold = dailyGold(hero); gold > 0)
	{
		const int current = hero.skillGold();
		const int threshold = hero.skillGoldThreshold();
		result = result * (std::max(current + gold, threshold) - std::max(current, threshold)) / gold;
	}
	else if(hero.skillGold() < hero.skillGoldThreshold()
		&& std::ranges::any_of(bonuses(hero.getHeroTypeID()), [](const auto & bonus){ return givesGold(*bonus) && raisesSkillBonus(*bonus); }))
	{
		result = 0;
	}

	return result;
}
