/*
 * HeroSpecialization.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../constants/EntityIdentifiers.h"
#include "../../texts/MetaString.h"

struct Bonus;
class CGHeroInstance;
class IGameSettings;
class JsonNode;

/// Specialization that a player picks for a hero on top of the one of the hero type,
/// an entry of the game setting "heroes.specializations"
class DLL_LINKAGE HeroSpecialization
{
	std::string id;
	const JsonNode & config;

	/// true for an entry that repeats the specialty of a hero type that no mod provides
	bool lacksCopiedHero() const;

public:
	HeroSpecialization(const std::string & id, const IGameSettings & settings);

	/// ids of all entries, in the order in which they are shown
	static std::vector<std::string> allIds(const IGameSettings & settings);

	const std::string & getID() const { return id; }
	/// hero type whose specialty the entry repeats, if it does
	std::optional<HeroTypeID> copiedHeroType() const;
	std::string getNameTextID() const;
	std::string getDescriptionTextID() const;
	/// names of everything the entry requires from the hero; empty if it requires nothing
	MetaString requirementsText() const;
	/// picture of the entry; empty for a repeated specialty, which has the picture of its hero type
	std::string getImage() const;

	bool isAvailableTo(const CGHeroInstance & hero) const;
	/// false for an entry of a creature the hero does not lead or of a missing hero type, unless he has it already
	bool isListedFor(const CGHeroInstance & hero) const;
	/// bonuses the hero receives when the specialization is picked
	std::vector<std::shared_ptr<Bonus>> bonuses(const HeroTypeID & recipient) const;
	/// daily gold of the bonuses for the hero, without conditional ones and those that raise the gold of a skill
	int dailyGold(const CGHeroInstance & hero) const;
	/// how much the computer player wants this specialization for the hero
	int aiValue(const CGHeroInstance & hero) const;
};
