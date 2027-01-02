/*
* HeroManager.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/

#include "../StdInc.h"

#include "../../../lib/CPlayerState.h"
#include "../../../lib/CSkillHandler.h"
#include "../../../lib/entities/hero/CHeroClass.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/IGameSettings.h"
#include "../../../lib/mapObjects/MapObjects.h"
#include "../../../lib/mapping/TerrainTile.h"
#include "../../../lib/spells/ISpellMechanics.h"
#include "../../../lib/spells/adventure/TownPortalEffect.h"
#include "../../../lib/spells/CSpell.h"
#include "../Engine/Nullkiller.h"

namespace NK2AI
{

namespace
{
constexpr int LAST_DAY_WITH_A_MAIN_HERO_PER_TOWN = 21;
constexpr uint64_t SECOND_FIGHTER_ARMY = 20000;
constexpr float SECOND_FIGHTER_DELIVERY_SHARE = 0.02f;
}

float evaluateMainHeroRoleScore(float heroProfileScore, uint64_t heroTotalStrength, uint64_t strongestHeroTotalStrength)
{
	if(strongestHeroTotalStrength == 0)
		return heroProfileScore;

	const float armyShare = heroTotalStrength / static_cast<float>(strongestHeroTotalStrength);
	return heroProfileScore + 50.0f * armyShare;
}

const SecondarySkillEvaluator HeroManager::mainSkillsEvaluator = SecondarySkillEvaluator(
	{
		std::make_shared<SecondarySkillScoreMap>(
			std::map<SecondarySkill, float>
			{
				{SecondarySkill::DIPLOMACY, 2},
				{SecondarySkill::LOGISTICS, 2},
				{SecondarySkill::EARTH_MAGIC, 2},
				{SecondarySkill::ARMORER, 2},
				{SecondarySkill::OFFENCE, 2},
				{SecondarySkill::AIR_MAGIC, 1},
				{SecondarySkill::WISDOM, 1},
				{SecondarySkill::LEADERSHIP, 1},
				{SecondarySkill::INTELLIGENCE, 1},
				{SecondarySkill::RESISTANCE, 1},
				{SecondarySkill::MYSTICISM, -1},
				{SecondarySkill::SORCERY, -1},
				{SecondarySkill::ESTATES, -1},
				{SecondarySkill::FIRST_AID, -1},
				{SecondarySkill::LEARNING, -1},
				{SecondarySkill::SCHOLAR, -1},
				{SecondarySkill::EAGLE_EYE, -1},
				{SecondarySkill::NAVIGATION, -1}
			}),
		std::make_shared<ExistingSkillRule>(),
		std::make_shared<WisdomRule>(),
		std::make_shared<AtLeastOneMagicRule>(),
		std::make_shared<LevelUpGrantingSkillRule>()
	});

const SecondarySkillEvaluator HeroManager::scoutSkillsEvaluator = SecondarySkillEvaluator(
	{
		std::make_shared<SecondarySkillScoreMap>(
			std::map<SecondarySkill, float>
			{
				{SecondarySkill::LOGISTICS, 2},
				{SecondarySkill::ESTATES, 2},
				{SecondarySkill::PATHFINDING, 1},
				{SecondarySkill::SCHOLAR, 1}
			}),
		std::make_shared<ExistingSkillRule>(),
		std::make_shared<LevelUpGrantingSkillRule>(),
		std::make_shared<UnpaidEstatesRule>()
	});

// the hero who fights the big battles; unlisted skills count as middling, except the rune skills of the mods
const SecondarySkillEvaluator HeroManager::fighterLevelUpEvaluator = SecondarySkillEvaluator(
	{
		std::make_shared<SecondarySkillScoreMap>(
			std::map<SecondarySkill, float>
			{
				{SecondarySkill::EARTH_MAGIC, 10},
				{SecondarySkill::NECROMANCY, 10},
				{SecondarySkill::LOGISTICS, 9},
				{SecondarySkill::OFFENCE, 9},
				{SecondarySkill::DIPLOMACY, 8.5f},
				{SecondarySkill::ARMORER, 8},
				{SecondarySkill::WISDOM, 8},
				{SecondarySkill::AIR_MAGIC, 7},
				{SecondarySkill::ARCHERY, 6},
				{SecondarySkill::TACTICS, 6},
				{SecondarySkill::LEADERSHIP, 4},
				{SecondarySkill::LUCK, 3},
				{SecondarySkill::FIRE_MAGIC, 3},
				{SecondarySkill::WATER_MAGIC, 3},
				{SecondarySkill::INTELLIGENCE, 3},
				{SecondarySkill::BALLISTICS, 2},
				{SecondarySkill::SORCERY, 2},
				{SecondarySkill::PATHFINDING, 2},
				{SecondarySkill::ARTILLERY, 1},
				{SecondarySkill::SCOUTING, 1},
				{SecondarySkill::ESTATES, 0},
				{SecondarySkill::EAGLE_EYE, 0},
				{SecondarySkill::SCHOLAR, 0},
				{SecondarySkill::LEARNING, 0},
				{SecondarySkill::FIRST_AID, 0},
				{SecondarySkill::NAVIGATION, 0},
				{SecondarySkill::MYSTICISM, 0}
			},
			4),
		std::make_shared<FirstAidRule>(),
		std::make_shared<RuneSkillRule>()
	});

// scouts, couriers and heroes sitting in a town
const SecondarySkillEvaluator HeroManager::supportLevelUpEvaluator = SecondarySkillEvaluator(
	{
		std::make_shared<SecondarySkillScoreMap>(
			std::map<SecondarySkill, float>
			{
				{SecondarySkill::LOGISTICS, 9},
				{SecondarySkill::ESTATES, 9},
				{SecondarySkill::PATHFINDING, 7},
				{SecondarySkill::DIPLOMACY, 6},
				{SecondarySkill::NECROMANCY, 6},
				{SecondarySkill::SCOUTING, 4},
				{SecondarySkill::SCHOLAR, 4},
				{SecondarySkill::EARTH_MAGIC, 3},
				{SecondarySkill::WISDOM, 3},
				{SecondarySkill::OFFENCE, 2},
				{SecondarySkill::ARMORER, 2},
				{SecondarySkill::ARCHERY, 2},
				{SecondarySkill::LEADERSHIP, 2},
				{SecondarySkill::LUCK, 2},
				{SecondarySkill::TACTICS, 1}
			}),
		std::make_shared<EstatesSecondRule>()
	});

float HeroManager::evaluateSecSkill(SecondarySkill skill, const CGHeroInstance * hero) const
{
	auto role = getHeroRoleOrDefaultInefficient(hero);

	if(role == HeroRole::MAIN)
		return mainSkillsEvaluator.evaluateSecSkill(hero, skill);

	return scoutSkillsEvaluator.evaluateSecSkill(hero, skill);
}

float HeroManager::evaluateSpeciality(const CGHeroInstance * hero) const
{
	auto heroSpecial = Selector::source(BonusSource::HERO_SPECIAL, BonusSourceID(hero->getHeroTypeID()));
	auto secondarySkillBonus = Selector::targetSource(BonusSource::SECONDARY_SKILL);
	auto specialSecondarySkillBonuses = hero->getBonuses(heroSpecial.And(secondarySkillBonus), "HeroManager::evaluateSpeciality");
	auto secondarySkillBonuses = hero->getBonusesFrom(BonusSource::SECONDARY_SKILL);
	float specialityScore = 0.0f;

	for(auto bonus : *secondarySkillBonuses)
	{
		SecondarySkill bonusSkill = bonus->sid.as<SecondarySkill>();

		auto hasBonus = !!specialSecondarySkillBonuses->getFirst(
			Selector::typeSubtype(bonus->type, bonus->subtype)
			.And(Selector::targetSource(BonusSource::SECONDARY_SKILL, BonusSourceID(bonusSkill))));

		if(hasBonus)
		{
			float bonusScore = mainSkillsEvaluator.evaluateSecSkill(hero, bonusSkill);

			if(bonusScore > 0)
				specialityScore += bonusScore * bonusScore * bonusScore;
		}
	}

	return specialityScore;
}

float HeroManager::evaluateFightingStrength(const CGHeroInstance * hero) const
{
	// TODO: Mircea: Shouldn't we count bonuses from artifacts when generating the fighting strength? That could make a huge difference
	return evaluateSpeciality(hero) + mainSkillsEvaluator.evaluateSecSkills(hero) + hero->getBasePrimarySkillValue(PrimarySkill::ATTACK)
		 + hero->getBasePrimarySkillValue(PrimarySkill::DEFENSE) + hero->getBasePrimarySkillValue(PrimarySkill::SPELL_POWER)
		 + hero->getBasePrimarySkillValue(PrimarySkill::KNOWLEDGE);
}

void HeroManager::update()
{
	logAi->trace("Start analysing our heroes");

	HeroMap<float> scores;
	auto myHeroes = cc->getHeroesInfo();
	uint64_t strongestHeroTotalStrength = 0;

	for(auto & hero : myHeroes)
		vstd::amax(strongestHeroTotalStrength, getHeroFightingStrength(hero, hero));

	for(auto & hero : myHeroes)
	{
		scores[hero] = evaluateMainHeroRoleScore(evaluateFightingStrength(hero), getHeroFightingStrength(hero, hero), strongestHeroTotalStrength);
		knownFightingStrength[hero->id] = getNormalizedHeroStrength(hero);
	}

	auto scoreSort = [&](const CGHeroInstance * h1, const CGHeroInstance * h2) -> bool
	{
		return scores.at(h1) > scores.at(h2);
	};

	// one main hero per town in the first weeks; later a single one, so that the army is not spread over several
	int globalMainCount = cc->getCalendar().getCurrentDay() > LAST_DAY_WITH_A_MAIN_HERO_PER_TOWN ? 1 : static_cast<int>(cc->getTownsInfo().size());

	// TODO: Mircea: Should spread them on map min 1 per town, avoiding all within the same town and the other towns just with dummy scouts
	logAi->trace("HeroManager::update Max number of main heroes (globalMainCount) is %d", globalMainCount);

	std::sort(myHeroes.begin(), myHeroes.end(), scoreSort);
	heroToRoleMap.clear();

	for(const auto hero : myHeroes)
	{
		HeroPtr heroPtr(hero, aiNk->cc.get());
		HeroRole role;
		if(hero->patrol.patrolling)
		{
			// Patrolling seems to be a special feature on some maps
			role = MAIN;
		}
		else
		{
			role = globalMainCount-- > 0 ? MAIN : SCOUT;
		}

		heroToRoleMap[heroPtr] = role;
		logAi->trace("HeroManager::update Hero %s has role %s", heroPtr.nameOrDefault(), role == MAIN ? "main" : "scout");
	}

	secondFighters.clear();

	// a player without a town may have no main hero, and then no army is left over for a second fighter
	const bool hasMainHero = std::ranges::any_of(myHeroes, [this](const CGHeroInstance * hero)
	{
		return getHeroRoleOrDefaultInefficient(hero) == HeroRole::MAIN;
	});

	if(!hasMainHero)
		return;

	for(const auto * hero : myHeroes)
	{
		if(getHeroRoleOrDefaultInefficient(hero) == HeroRole::MAIN || hero->getArmyStrength() < SECOND_FIGHTER_ARMY)
			continue;

		const bool stranded = std::ranges::all_of(myHeroes, [this, hero](const CGHeroInstance * main)
		{
			if(getHeroRoleOrDefaultInefficient(main) != HeroRole::MAIN)
				return true;

			const auto gain = aiNk->armyManager->howManyReinforcementsCanGet(
				main, main, hero, cc->getTile(main->visitablePos())->getTerrainID());
			return gain < SECOND_FIGHTER_DELIVERY_SHARE * main->estimateCombatValue();
		});

		if(stranded)
		{
			logAi->debug("Hero %s fights neutrals with the army no main hero needs", hero->getNameTextID());
			secondFighters.insert(hero->id);
		}
	}
}

HeroRole HeroManager::getHeroRoleOrDefaultInefficient(const  CGHeroInstance * hero) const
{
	return getHeroRoleOrDefault(HeroPtr(hero, aiNk->cc.get()));
}

// TODO: Mircea: Do we need this map on HeroPtr or is enough just on hero?
HeroRole HeroManager::getHeroRoleOrDefault(const HeroPtr & heroPtr) const
{
	if(heroToRoleMap.find(heroPtr) != heroToRoleMap.end())
		return heroToRoleMap.at(heroPtr);
	return HeroRole::SCOUT;
}

// every skill the hero could be offered is on offer, so one passed over now is offered again
static bool offersEverySkill(const CGHeroInstance * hero, const std::vector<SecondarySkill> & offered)
{
	for(int i = 0; i < LIBRARY->skillh->size(); i++)
	{
		const SecondarySkill skill(i);
		const auto level = hero->getSecSkillLevel(skill);
		const bool possible = level == MasteryLevel::NONE ? hero->canLearnSkillOnLevelUp(skill) : level < MasteryLevel::EXPERT;

		if(possible && !vstd::contains(offered, skill))
			return false;
	}

	return true;
}

static bool isUnpaidEstates(const CGHeroInstance * hero, SecondarySkill skill)
{
	return skill == SecondarySkill::ESTATES && hero->skillGold() < hero->skillGoldThreshold();
}

// the table's value of an offered skill, corrected for what this hero is and already has
static float scoreLevelUp(const CGHeroInstance * hero, SecondarySkill skill, float score, bool wholeList)
{
	// below every other offer, also when the hero already owns the skill
	if(isUnpaidEstates(hero, skill))
		return -10;

	constexpr float worthASlot = 6;
	const bool isMagic = skill == SecondarySkill::WISDOM || skill == SecondarySkill::AIR_MAGIC || skill == SecondarySkill::EARTH_MAGIC;

	if(isMagic && hero->getHeroClass()->affinity == CHeroClass::MAGIC)
		score += 2;

	const auto specialty = Selector::source(BonusSource::HERO_SPECIAL, BonusSourceID(hero->getHeroTypeID()));

	if(hero->hasBonus(specialty.And(Selector::targetSource(BonusSource::SECONDARY_SKILL, BonusSourceID(skill)))))
		score += 4;

	// raising an owned skill beats learning a useless one, and with the whole list on offer nothing is lost
	// by waiting with a new one, so a started skill is finished before the next of the same worth
	if(hero->getSecSkillLevel(skill) != MasteryLevel::NONE)
		return std::max(score, 1.0f) + (wholeList ? 0.5f : 0.0f);

	if(wholeList)
		return score;

	// a new skill takes a slot for good: from a few random ones, a strong one is a chance not to miss
	return score >= worthASlot ? score + 3 : score - 2;
}

bool HeroManager::isFighter(const HeroPtr & heroPtr) const
{
	const auto * hero = heroPtr.getUnverified();
	// the hero with the biggest army fights even while sitting in a town, other heroes sitting there do not
	const bool biggestArmy = std::ranges::none_of(cc->getHeroesInfo(), [hero](const CGHeroInstance * other)
	{
		return other->getArmyStrength() > hero->getArmyStrength();
	});
	return biggestArmy || (getHeroRoleOrDefault(heroPtr) == MAIN && !hero->isGarrisoned());
}

std::optional<PrimarySkill> HeroManager::selectPrimarySkill(const HeroPtr & heroPtr) const
{
	if(!isFighter(heroPtr))
		return std::nullopt;

	const auto * hero = heroPtr.getUnverified();
	// a might hero needs his army to hit hard and last, a magic hero needs strong spells and the mana for them
	// Yog of the campaign is a wizard who has given up magic
	const bool magic = hero->getHeroClass()->affinity == CHeroClass::MAGIC && !hero->isCampaignYog();
	const PrimarySkill first = magic ? PrimarySkill::SPELL_POWER : PrimarySkill::ATTACK;
	const PrimarySkill second = magic ? PrimarySkill::KNOWLEDGE : PrimarySkill::DEFENSE;

	return hero->getBasePrimarySkillValue(second) < hero->getBasePrimarySkillValue(first) ? second : first;
}

int HeroManager::selectBestSkillIndex(const HeroPtr & heroPtr, const std::vector<SecondarySkill> & skills) const
{
	const auto * hero = heroPtr.getUnverified();
	const bool fighter = isFighter(heroPtr);
	const auto & evaluator = fighter ? fighterLevelUpEvaluator : supportLevelUpEvaluator;
	const bool wholeList = offersEverySkill(hero, skills);
	int result = 0;
	std::pair<bool, float> resultScore(false, -100);

	for(int i = 0; i < skills.size(); i++)
	{
		auto score = scoreLevelUp(hero, skills[i], evaluator.evaluateSecSkill(hero, skills[i]), wholeList);
		// added last: the minimum of an owned skill must not swallow the extra level
		LevelUpGrantingSkillRule().evaluateScore(hero, skills[i], score);
		// a fighter who can still gain levels takes a skill that grants one before any other offered skill
		const bool first = fighter && hero->canGainExperience() && skills[i].hasValue() && skills[i].toSkill()->grantsLevelUp();
		if(std::pair(first, score) > resultScore)
		{
			resultScore = {first, score};
			result = i;
		}

		logAi->trace(
			"Hero %s is offered to learn %d with score %f",
			heroPtr.nameOrDefault(),
			skills[i].toEnum(),
			score);
	}

	return result;
}

float HeroManager::evaluateHero(const CGHeroInstance * hero) const
{
	return evaluateFightingStrength(hero);
}

bool HeroManager::shouldTakeArmyFrom(const CGHeroInstance * hero, const CGHeroInstance * other) const
{
	return shouldTakeArmy(
		getHeroRoleOrDefaultInefficient(hero), evaluateHero(hero), getHeroRoleOrDefaultInefficient(other), evaluateHero(other));
}

bool HeroManager::shouldTakeArmy(HeroRole role, float score, HeroRole otherRole, float otherScore)
{
	return role == HeroRole::MAIN && (otherRole != HeroRole::MAIN || score > otherScore);
}

bool HeroManager::heroCapReached(bool includeGarrisoned) const
{
	int heroCount = cc->getHeroCount(aiNk->playerID, includeGarrisoned);
	int maxAllowed = aiNk->settings->getMaxRoamingHeroes();
	if (aiNk->settings->getMaxRoamingHeroesPerTown() > 0)
	{
		maxAllowed += cc->howManyTowns() * aiNk->settings->getMaxRoamingHeroesPerTown();
	}

	return heroCount >= maxAllowed
		|| heroCount >= cc->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP)
		|| heroCount >= cc->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_TOTAL_CAP);
}

float HeroManager::getFightingStrengthCached(const CGHeroInstance * hero) const
{
	auto cached = knownFightingStrength.find(hero->id);

	//FIXME: fallback to hero->getFightingStrength() is VERY slow on higher difficulties (no object graph? map reveal?)
	return cached != knownFightingStrength.end() ? normalizeHeroStrength(cached->second) : getNormalizedHeroStrength(hero);
}

float HeroManager::getMagicStrength(const CGHeroInstance * hero) const
{
	auto manaLimit = hero->manaLimit();
	auto spellPower = hero->getPrimSkillLevel(PrimarySkill::SPELL_POWER);

	auto score = 0.0f;

	// FIXME: this will not cover spells give by scrolls / tomes. Intended?
	for(auto spellId : hero->getSpellsInSpellbook())
	{
		auto spell = spellId.toSpell();

		if (!spell->isAdventure())
			continue;

		auto schoolLevel = hero->getSpellSchoolLevel(spell);
		auto townPortalEffect = spell->getAdventureMechanics().getEffectAs<TownPortalEffect>(hero);

		score += (spell->getLevel() + 1) * (schoolLevel + 1) * 0.05f;

		if (spell->getAdventureMechanics().givesBonus(hero, BonusType::FLYING_MOVEMENT))
			score += 0.3;

		if(townPortalEffect != nullptr && schoolLevel != 0)
			score += 0.6f;
	}

	vstd::amin(score, 1);

	score *= std::min(1.0f, spellPower / 10.0f);

	vstd::amin(score, 1);

	score *= std::min(1.0f, manaLimit / 100.0f);

	return std::min(score, 1.0f);
}

bool HeroManager::canRecruitHero(const CGTownInstance * town) const
{
	if(!town)
		town = findTownWithTavern();

	if(!town || !townHasFreeTavern(town))
		return false;

	if(cc->getResourceAmount(EGameResID::GOLD) < GameConstants::HERO_GOLD_COST)
		return false;

	if(heroCapReached())
		return false;

	if(!cc->getAvailableHeroes(town).size())
		return false;

	return true;
}

bool HeroManager::needsCarrier() const
{
	static constexpr uint64_t armyWorthCarrying = 20000;
	const auto towns = cc->getTownsInfo();

	if(towns.size() < 2 || cc->getHeroCount(aiNk->playerID, true) != 1 || heroCapReached())
		return false;

	uint64_t waiting = 0;
	for(const auto * town : towns)
		waiting += town->getArmyStrength();

	return waiting >= armyWorthCarrying && std::ranges::any_of(towns, [this](const CGTownInstance * town)
		{
			return townHasFreeTavern(town) && !cc->getAvailableHeroes(town).empty();
		});
}

int64_t HeroManager::carrierGoldReserve() const
{
	return needsCarrier() ? GameConstants::HERO_GOLD_COST : 0;
}

const CGTownInstance * HeroManager::findTownWithTavern() const
{
	for(const CGTownInstance * t : cc->getTownsInfo())
		if(townHasFreeTavern(t))
			return t;

	return nullptr;
}

const CGHeroInstance * HeroManager::findHeroWithGrail() const
{
	for(const CGHeroInstance * h : cc->getHeroesInfo())
	{
		if(h->hasArt(ArtifactID::GRAIL))
			return h;
	}
	return nullptr;
}

const CGHeroInstance * HeroManager::findWeakHeroToDismiss(uint64_t armyLimit, const CGTownInstance* townToSpare) const
{
	const CGHeroInstance * weakestHero = nullptr;
	auto myHeroes = aiNk->cc->getHeroesInfo();

	for(auto existingHero : myHeroes)
	{
		if(aiNk->getHeroLockedReason(existingHero) == HeroLockedReason::DEFENCE
			|| existingHero->estimateCombatValue() >armyLimit
			|| getHeroRoleOrDefaultInefficient(existingHero) == HeroRole::MAIN
			|| existingHero->movementPointsRemaining()
			|| (townToSpare != nullptr && existingHero->getVisitedTown() == townToSpare)
			|| existingHero->artifactsWorn.size() > (existingHero->hasSpellbook() ? 2 : 1))
		{
			continue;
		}

		if(!weakestHero || weakestHero->getHeroStrength() > existingHero->getHeroStrength())
		{
			weakestHero = existingHero;
		}
	}

	return weakestHero;
}

SecondarySkillScoreMap::SecondarySkillScoreMap(std::map<SecondarySkill, float> scoreMap, float unlistedScore)
	:scoreMap(scoreMap), unlistedScore(unlistedScore)
{
}

void SecondarySkillScoreMap::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	auto it = scoreMap.find(skill);
	score = it != scoreMap.end() ? it->second : unlistedScore;
}

void ExistingSkillRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	int upgradesLeft = 0;

	for(auto & heroSkill : hero->secSkills)
	{
		if(heroSkill.first == skill)
			return;

		upgradesLeft += MasteryLevel::EXPERT - heroSkill.second;
	}

	if(score >= 2 || (score >= 1 && upgradesLeft <= 1))
		score += 1.5;
}

void WisdomRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	if(skill != SecondarySkill::WISDOM)
		return;

	auto wisdomLevel = hero->getSecSkillLevel(SecondarySkill::WISDOM);

	if(hero->level > 10 && wisdomLevel == MasteryLevel::NONE)
		score += 1.5;
}

const std::vector<SecondarySkill> AtLeastOneMagicRule::magicSchools = {
	SecondarySkill::AIR_MAGIC,
	SecondarySkill::EARTH_MAGIC,
	SecondarySkill::FIRE_MAGIC,
	SecondarySkill::WATER_MAGIC
};

void AtLeastOneMagicRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	if(!vstd::contains(magicSchools, skill))
		return;
	
	bool heroHasAnyMagic = vstd::contains_if(magicSchools, [&](SecondarySkill skill) -> bool
	{
		return hero->getSecSkillLevel(skill) > MasteryLevel::NONE;
	});

	if(!heroHasAnyMagic)
		score += 1;
}

void FirstAidRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	if(skill != SecondarySkill::FIRST_AID)
		return;

	const auto * player = hero->cb->tryGetPlayerState(hero->getOwner());
	// AIGateway::buyWarMachines buys the tent on a visit, unless another war machine holds its slot
	const bool canBuyTent = player && !hero->getReplacedWarMachine(ArtifactID::FIRST_AID_TENT).hasValue()
		&& std::ranges::any_of(player->getTowns(), [](const CGTownInstance * town)
		{
			return town->isWarMachineAvailable(ArtifactID::FIRST_AID_TENT);
		});

	// with the tent worth a little more than Air Magic and less than Armorer
	score = canBuyTent || hero->hasArt(ArtifactID::FIRST_AID_TENT, true) ? 7.5f : 0.0f;
}

void RuneSkillRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	if(!skill.hasValue())
		return;

	const std::string key = skill.toSkill()->getJsonKey();

	// Runes are free in battle, the rune spells of Runelore cost resources
	if(key.ends_with(":runes"))
		score = 9;
	else if(key.ends_with(":runelore"))
	{
		const bool hasRunes = std::ranges::any_of(hero->secSkills, [](const auto & owned)
		{
			return owned.first.hasValue() && owned.first.toSkill()->getJsonKey().ends_with(":runes");
		});

		// with every skill on offer an owned one is raised before a new one of the same worth,
		// so the first level must outscore the owned skills
		score = hasRunes && hero->getSecSkillLevel(skill) == MasteryLevel::NONE ? 11 : 8;
	}
}

void EstatesSecondRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	// helpers rarely level up, so the second starting pick is often the only chance for Estates
	if(skill == SecondarySkill::ESTATES && !hero->secSkills.empty() && hero->getSecSkillLevel(skill) == MasteryLevel::NONE)
		score += 1;
}

void UnpaidEstatesRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	if(isUnpaidEstates(hero, skill))
		score = 0;
}

void LevelUpGrantingSkillRule::evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const
{
	if(skill.hasValue() && skill.toSkill()->grantsLevelUp())
		score += 1;
}

SecondarySkillEvaluator::SecondarySkillEvaluator(std::vector<std::shared_ptr<ISecondarySkillRule>> evaluationRules)
	: evaluationRules(evaluationRules)
{
}

float SecondarySkillEvaluator::evaluateSecSkills(const CGHeroInstance * hero) const
{
	float totalScore = 0;

	for(auto skill : hero->secSkills)
	{
		totalScore += skill.second * evaluateSecSkill(hero, skill.first);
	}

	return totalScore;
}

float SecondarySkillEvaluator::evaluateSecSkill(const CGHeroInstance * hero, SecondarySkill skill) const
{
	float score = 0;

	for(auto rule : evaluationRules)
		rule->evaluateScore(hero, skill, score);

	return score;
}

}
