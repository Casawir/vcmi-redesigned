/*
 * SideInBattle.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../GameConstants.h"
#include "../ResourceSet.h"
#include "../callback/GameCallbackHolder.h"

class CGHeroInstance;
class CGTownInstance;
class CArmedInstance;

/// Charges of an artifact worn by hero at start of battle, used to undo charges spent in a cancelled battle
struct DLL_LINKAGE InitialArtifactCharges
{
	ArtifactInstanceID artifactID;
	ArtifactPosition position;
	uint16_t charges = 0;

	template <typename Handler> void serialize(Handler &h)
	{
		h & artifactID;
		h & position;
		h & charges;
	}
};

/// State of a side that specializations and orders read
struct DLL_LINKAGE MageState
{
	bool focused = true; ///< the hero cast no spell yet, or none in an earlier round and none since
	bool castThisRound = false;
	bool counterspellReady = false; ///< the next spell of the enemy hero is stopped
	bool counterspellUsed = false;
	SpellID imbuedSpell; ///< spell that the arrows of the shooters carry
	bool damageCastThisRound = false; ///< the next damage spell of the hero this round does half
	std::map<SpellID, int32_t> orderUses; ///< times each order with a limit was given
	bool openingDamageSpell = false; ///< a bonus of the hero cast a damage spell at the start of battle, kept until the first round ends

	template <typename Handler> void serialize(Handler & h)
	{
		h & focused;
		h & castThisRound;
		h & counterspellReady;
		h & counterspellUsed;
		h & imbuedSpell;
		if(h.hasFeature(Handler::Version::ORDER_USE_LIMIT))
			h & orderUses;
		if(h.hasFeature(Handler::Version::ROUND_DAMAGE_SPELL))
			h & damageCastThisRound;
		if(h.hasFeature(Handler::Version::OPENING_DAMAGE_SPELL))
			h & openingDamageSpell;
	}
};

struct DLL_LINKAGE SideInBattle : public GameCallbackHolder
{
	using GameCallbackHolder::GameCallbackHolder;

	PlayerColor color = PlayerColor::CANNOT_DETERMINE;
	ObjectInstanceID heroID; //may be empty if army is not commanded by hero
	ObjectInstanceID armyObjectID; //adv. map object with army that participates in battle; may be same as hero

	uint32_t castSpellsCount = 0; //how many spells each side has been cast this turn
	std::vector<SpellID> usedSpellsHistory; //every time hero casts spell, it's inserted here -> eagle eye skill
	std::map<CreatureID, int32_t> enchanterCooldowns; ///< rounds that each kind of enchanter still waits
	int32_t zeal = 0; //pays for hero orders
	MageState mage;
	int32_t initialMana = 0;
	int32_t additionalMana = 0;
	std::vector<InitialArtifactCharges> initialArtifactCharges;
	ResourceSet spentResources; ///< paid for spells by the hero, returned if the battle is replayed

	void init(const CGHeroInstance * Hero, const CArmedInstance * Army, const CGTownInstance * town);
	const CArmedInstance * getArmy() const;
	const CGHeroInstance * getHero() const;

	template <typename Handler> void serialize(Handler &h)
	{
		h & color;
		h & heroID;
		h & armyObjectID;
		h & castSpellsCount;
		h & usedSpellsHistory;
		if(h.hasFeature(Handler::Version::ENCHANTER_COOLDOWN_PER_CREATURE))
			h & enchanterCooldowns;
		else
		{
			int32_t sharedEnchanterCooldown = 0;
			h & sharedEnchanterCooldown;
		}
		h & initialMana;
		h & additionalMana;
		if(h.version >= Handler::Version::HERO_ORDERS)
			h & zeal;
		if(h.version >= Handler::Version::MAGE_SPECIALIZATIONS)
			h & mage;
		if (h.hasFeature(Handler::Version::BATTLE_RESTORE_ARTIFACT_CHARGES))
			h & initialArtifactCharges;
		if(h.hasFeature(Handler::Version::SPELL_RESOURCE_COST))
			h & spentResources;
	}
};
