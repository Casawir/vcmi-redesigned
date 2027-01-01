/*
 * CHero.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CCreatureHandler.h"
#include "CHero.h"

#include "../../GameLibrary.h"
#include "../../bonuses/Bonus.h"
#include "../../bonuses/Limiters.h"
#include "../../texts/CGeneralTextHandler.h"
#include "../../texts/TextOperations.h"

/// Creature limiters inside the limiter, leaving out negated ones
static void collectCreatureLimiters(const ILimiter * limiter, std::vector<const CCreatureTypeLimiter *> & result)
{
	if(const auto * creature = dynamic_cast<const CCreatureTypeLimiter *>(limiter))
	{
		result.push_back(creature);
	}
	else if(const auto * aggregate = dynamic_cast<const AggregateLimiter *>(limiter); aggregate && !dynamic_cast<const NoneOfLimiter *>(limiter))
	{
		for(const auto & entry : aggregate->limiters)
			collectCreatureLimiters(entry.get(), result);
	}
}

/// Units of the specialty, empty if no limiter accepts more units than an H3 description names
static std::set<CreatureID> unitsToList(const BonusList & specialty)
{
	std::vector<const CCreatureTypeLimiter *> limiters;
	for(const auto & bonus : specialty)
		// the limiters of SPECIAL_UPGRADE accept creatures which the hero can only convert
		if(bonus->type != BonusType::SPECIAL_UPGRADE)
			collectCreatureLimiters(bonus->limiter.get(), limiters);

	std::set<CreatureID> result;
	bool hasUnnamed = false;
	for(const auto * limiter : limiters)
	{
		// not set if the creature is from a mod which is not loaded
		if(!limiter->creatureID.hasValue())
			continue;

		std::set<CreatureID> units = {limiter->creatureID};
		bool isUpgrade = false;
		for(const auto * creature : LIBRARY->creh->getObjects())
		{
			if(!creature)
				continue;
			if(limiter->includeUpgrades && creature->isUpgradeOf(limiter->creatureID))
				units.insert(creature->getId());
			if(limiter->creatureID.toCreature()->isUpgradeOf(creature->getId()))
				isUpgrade = true;
		}

		// an H3 description names a creature and its upgrade, or only the creature if it is an upgrade itself
		hasUnnamed = hasUnnamed || units.size() > (isUpgrade ? 1 : 2);
		result.insert(units.begin(), units.end());
	}
	return hasUnnamed ? result : std::set<CreatureID>();
}

static bool isNamedIn(const std::string & text, const CreatureID & unit)
{
	const std::string name = unit.toCreature()->getNamePluralTranslated();
	// the text writes names in lower case and icontains folds only ASCII letters, so the first letter is left out
	const size_t skipped = name.empty() ? 0 : std::min(name.size(), TextOperations::getUnicodeCharacterSize(name.front()));
	return boost::algorithm::icontains(text, name.substr(skipped));
}

CHero::CHero() = default;
CHero::~CHero() = default;

int32_t CHero::getIndex() const
{
	return ID.getNum();
}

int32_t CHero::getIconIndex() const
{
	return imageIndex;
}

std::string CHero::getJsonKey() const
{
	return modScope + ':' + identifier;
}

std::string CHero::getModScope() const
{
	return modScope;
}

HeroTypeID CHero::getId() const
{
	return ID;
}

const CHeroClass * CHero::getHeroClass() const
{
	return heroClass;
}

std::string CHero::getNameTranslated() const
{
	return LIBRARY->generaltexth->translate(getNameTextID());
}

std::string CHero::getBiographyTranslated() const
{
	return LIBRARY->generaltexth->translate(getBiographyTextID());
}

std::string CHero::getSpecialtyNameTranslated() const
{
	return LIBRARY->generaltexth->translate(getSpecialtyNameTextID());
}

std::string CHero::getSpecialtyDescriptionTranslated() const
{
	std::string result = LIBRARY->generaltexth->translate(getSpecialtyDescriptionTextID());

	const auto units = unitsToList(specialty);
	if(std::ranges::all_of(units, [&result](const CreatureID & unit){ return isNamedIn(result, unit); }))
		return result;

	std::string separator = "\n\n" + LIBRARY->generaltexth->translate("vcmi.specialization.appliesTo") + " ";
	for(const auto & unit : units)
	{
		result += separator + unit.toCreature()->getNamePluralTranslated();
		separator = ", ";
	}
	return result;
}

std::string CHero::getSpecialtyTooltipTranslated() const
{
	return LIBRARY->generaltexth->translate(getSpecialtyTooltipTextID());
}

std::string CHero::getNameTextID() const
{
	return TextIdentifier("hero", modScope, identifier, "name").get();
}

std::string CHero::getBiographyTextID() const
{
	return TextIdentifier("hero", modScope, identifier, "biography").get();
}

std::string CHero::getSpecialtyNameTextID() const
{
	return TextIdentifier("hero", modScope, identifier, "specialty", "name").get();
}

std::string CHero::getSpecialtyDescriptionTextID() const
{
	return TextIdentifier("hero", modScope, identifier, "specialty", "description").get();
}

std::string CHero::getSpecialtyTooltipTextID() const
{
	return TextIdentifier("hero", modScope, identifier, "specialty", "tooltip").get();
}

std::string CHero::getSpecialtyBonusTextID(const std::string & bonusID) const
{
	return TextIdentifier("hero", modScope, identifier, "specialty", "bonus", bonusID).get();
}

CreatureID CHero::defaultCreature() const
{
	for (const auto	& unit : initialArmy)
	{
		if(!unit.creature.hasValue())
			continue;

		if (unit.creature.toCreature()->warMachine != ArtifactID::NONE)
			continue;

		return unit.creature;
	}

	throw std::runtime_error("Hero " + getJsonKey() + " has no valid army stack!");
}

std::set<SpellID> CHero::getPreviewSpells() const
{
	std::set<SpellID> result = spells;
	for(const auto & bonus : specialty)
		if(bonus->type == BonusType::SPELL)
			result.insert(bonus->subtype.as<SpellID>());
	return result;
}

void CHero::registerIcons(const IconRegistar & cb) const
{
	cb(getIconIndex(), 0, "UN32", iconSpecSmall);
	cb(getIconIndex(), 0, "UN44", iconSpecLarge);
	cb(getIconIndex(), 0, "PORTRAITSLARGE", portraitLarge);
	cb(getIconIndex(), 0, "PORTRAITSSMALL", portraitSmall);
}
