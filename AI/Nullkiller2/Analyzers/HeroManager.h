/*
* HeroManager.h, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/

#pragma once

#include "../AIUtility.h"

#include "../../../lib/GameConstants.h"
#include "../../../lib/GameLibrary.h"

namespace NK2AI
{

float evaluateMainHeroRoleScore(float heroProfileScore, uint64_t heroTotalStrength, uint64_t strongestHeroTotalStrength);

class DLL_EXPORT ISecondarySkillRule
{
public:
	virtual ~ISecondarySkillRule() = default;
	virtual void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const = 0;
};

class DLL_EXPORT SecondarySkillEvaluator
{
private:
	std::vector<std::shared_ptr<ISecondarySkillRule>> evaluationRules;

public:
	SecondarySkillEvaluator(std::vector<std::shared_ptr<ISecondarySkillRule>> evaluationRules);
	float evaluateSecSkills(const CGHeroInstance * hero) const;
	float evaluateSecSkill(const CGHeroInstance * hero, SecondarySkill skill) const;
};

class DLL_EXPORT HeroManager
{
private:
	static const SecondarySkillEvaluator mainSkillsEvaluator;
	static const SecondarySkillEvaluator scoutSkillsEvaluator;
	// what a hero picks on level-up; the two evaluators above rate heroes and map objects
	static const SecondarySkillEvaluator fighterLevelUpEvaluator;
	static const SecondarySkillEvaluator supportLevelUpEvaluator;

	CCallback * cc; //this is enough, but we downcast from CCallback
	const Nullkiller * aiNk;
	std::map<HeroPtr, HeroRole> heroToRoleMap; // can get out of sync with cc->getHeroesInfo() and include lost heroes
	std::map<ObjectInstanceID, float> knownFightingStrength;
	std::set<ObjectInstanceID> secondFighters;

public:
	HeroManager(CCallback * cc, const Nullkiller * aiNk) : cc(cc), aiNk(aiNk) {}
	HeroRole getHeroRoleOrDefaultInefficient(const CGHeroInstance * hero) const;
	HeroRole getHeroRoleOrDefault(const HeroPtr & heroPtr) const;
	int selectBestSkillIndex(const HeroPtr & heroPtr, const std::vector<SecondarySkill> & skills) const;
	/// Whether the hero picks skills as a fighter: the one with the biggest army, or a main one outside a garrison
	bool isFighter(const HeroPtr & heroPtr) const;
	/// Primary skill to take instead of the rolled one, none to keep the roll
	std::optional<PrimarySkill> selectPrimarySkill(const HeroPtr & heroPtr) const;
	/// Whether a scout holds a large army which no main hero would gain much from, so he fights neutrals with it
	bool isSecondFighter(const CGHeroInstance * hero) const { return secondFighters.contains(hero->id); }
	void update();
	float evaluateSecSkill(SecondarySkill skill, const CGHeroInstance * hero) const;
	float evaluateHero(const CGHeroInstance * hero) const;
	/// Whether the army of another own hero belongs to this one: a main hero over a scout or over a weaker main hero
	bool shouldTakeArmyFrom(const CGHeroInstance * hero, const CGHeroInstance * other) const;
	/// shouldTakeArmyFrom on already known roles and scores, for the pathfinder
	static bool shouldTakeArmy(HeroRole role, float score, HeroRole otherRole, float otherScore);
	bool canRecruitHero(const CGTownInstance * t = nullptr) const;
	bool heroCapReached(bool includeGarrisoned = true) const;
	/// Whether there are several towns, one hero, a large army in their garrisons and a hero to hire as its carrier
	bool needsCarrier() const;
	/// Gold that planning and town creature purchases leave unspent for hiring the carrier
	int64_t carrierGoldReserve() const;
	const CGHeroInstance * findHeroWithGrail() const;
	const CGHeroInstance * findWeakHeroToDismiss(uint64_t armyLimit, const CGTownInstance * townToSpare = nullptr) const;
	float getMagicStrength(const CGHeroInstance * hero) const;
	float getFightingStrengthCached(const CGHeroInstance * hero) const;

private:
	float evaluateFightingStrength(const CGHeroInstance * hero) const;
	float evaluateSpeciality(const CGHeroInstance * hero) const;
	const CGTownInstance * findTownWithTavern() const;
};

// basic skill scores. skills missing from the map score `unlistedScore`
class DLL_EXPORT SecondarySkillScoreMap : public ISecondarySkillRule
{
private:
	std::map<SecondarySkill, float> scoreMap;
	float unlistedScore;

public:
	SecondarySkillScoreMap(std::map<SecondarySkill, float> scoreMap, float unlistedScore = 0);
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// Controls when to upgrade existing skills and when get new
class ExistingSkillRule : public ISecondarySkillRule
{
public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// Allows to get wisdom at 12 lvl
class WisdomRule : public ISecondarySkillRule
{
public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// Dynamically controls scores for magic skills
class AtLeastOneMagicRule : public ISecondarySkillRule
{
private:
	static const std::vector<SecondarySkill> magicSchools;

public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// The skills of the rune towns come from mods and have no fixed ID, so they are matched by name
class RuneSkillRule : public ISecondarySkillRule
{
public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// First Aid does nothing without a First Aid Tent
class FirstAidRule : public ISecondarySkillRule
{
public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// A helper takes Estates before raising its first skill, unless that one is its specialty
class EstatesSecondRule : public ISecondarySkillRule
{
public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// Estates is worth nothing to a hero whose gold from it the limit on skill gold would not pay
class UnpaidEstatesRule : public ISecondarySkillRule
{
public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

// Skills that grant a level-up when gained are worth an extra level
class LevelUpGrantingSkillRule : public ISecondarySkillRule
{
public:
	void evaluateScore(const CGHeroInstance * hero, SecondarySkill skill, float & score) const override;
};

}
