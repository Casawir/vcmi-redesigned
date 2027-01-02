/*
 * FightOracle.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../../../../lib/constants/EntityIdentifiers.h"

class CCreatureSet;
class CStackBasicDescriptor;
class CGHeroInstance;

namespace NK2AI
{

/// Hero state read by the fight model
struct FightHero
{
	int attack = 0;
	int defense = 0;
	int spellPower = 0;
	int mana = 0;
	int offence = 0; ///< secondary skill levels
	int archery = 0;
	int armorer = 0;
	int earthMagic = 0;
	int wisdom = 0;
	int tactics = 0;
	int spellDamage = 0; ///< damage of the strongest damage spell the hero has the mana for
	int commanderLevel = 0; ///< 0 without a living commander

	static FightHero read(const CGHeroInstance & hero);
	static int strongestSpellDamage(const std::set<SpellID> & spells, int spellPower, int mana);
};

/// Share of the army's AI value lost against neutral creatures, from a model fitted on recorded fights
class FightOracle
{
public:
	static constexpr int FEATURE_COUNT = 48;
	/// Guard AI value over army AI value; stronger guards were hardly recorded
	static constexpr double MAX_GUARD_RATIO = 0.65;

	using Features = std::array<float, FEATURE_COUNT>;

	/// Reads the creature stats of the loaded game library
	FightOracle();

	static double predict(const Features & features);
	/// nullopt when the guard is stronger than MAX_GUARD_RATIO of the army. An ally is a further stack of the army
	std::optional<double> lossShare(const FightHero & hero, const CCreatureSet & army, const CCreatureSet & guard, TerrainId terrain, const CStackBasicDescriptor * ally = nullptr) const;

private:
	struct Creature
	{
		int value = 0;
		int hitPoints = 1;
		int attack = 0;
		int defense = 0;
		int speed = 0;
		int nativeTerrain = -1; ///< -1 for factions the model has no native terrain for
		double damage = 0;
		float foeFactor = 0;
		uint32_t abilities = 0; ///< bits of the abilities the model reads
		bool shooter = false;
		bool flyer = false;
		bool doubleStrike = false;
	};

	struct Side;

	Side readSide(const CCreatureSet & army, const CStackBasicDescriptor * ally = nullptr) const;
	static Features computeFeatures(const FightHero & hero, const Side & army, const Side & guard, TerrainId terrain);

	std::vector<Creature> creatures; ///< indexed by CreatureID
};

}
