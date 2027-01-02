/*
* StayAtTownBehavior.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#include "StdInc.h"
#include "StayAtTownBehavior.h"
#include "../AIGateway.h"
#include "../AIUtility.h"
#include "../Goals/StayAtTown.h"
#include "../Goals/Composition.h"
#include "../Goals/ExecuteHeroChain.h"
#include "lib/mapObjects/MapObjects.h" //for victory conditions
#include "../Engine/Nullkiller.h"

namespace NK2AI
{

using namespace Goals;

std::string StayAtTownBehavior::toString() const
{
	return "StayAtTownBehavior";
}

Goals::TGoalVec StayAtTownBehavior::decompose(const Nullkiller * aiNk) const
{
	Goals::TGoalVec tasks;
	auto towns = aiNk->cc->getTownsInfo();

	if(!towns.size())
		return tasks;

	std::vector<AIPath> paths;
	const RewardEvaluator evaluator(aiNk);

	for(auto town : towns)
	{
		aiNk->pathfinder->calculatePathInfo(paths, town->visitablePos());

		for(auto & path : paths)
		{
			const auto * hero = path.targetHero;

			if(town->getVisitingHero() && town->getVisitingHero() != hero)
				continue;

			if(path.getFirstBlockedAction() || path.exchangeCount > 1 || aiNk->arePathHeroesLocked(path)
				|| !isSafeToVisit(hero, path.heroArmy, path.getTotalDanger(), aiNk->settings->getSafeAttackRatio(), path.allyValue))
			{
				continue;
			}

			// a day started in the town refills the mana, so for that the hero stays for the rest of the turn
			const bool refill = hero->mana * 2 < hero->manaLimit()
				&& town->hasBuilt(BuildingID::MAGES_GUILD_1)
				&& aiNk->heroManager->getHeroRoleOrDefaultInefficient(hero) == HeroRole::MAIN
				&& evaluator.getManaRecoveryArmyReward(hero) > 0;

			if(refill)
			{
				Composition stayAtTown;

				stayAtTown.addNextSequence({
						sptr(ExecuteHeroChain(path, town)),
						sptr(StayAtTown(town, path))
					});

				tasks.push_back(sptr(stayAtTown));
			}
			// spells are learned on entering the town, so the hero is not held there afterwards
			else if(hero->getVisitedTown() != town && evaluator.getSpellLearningArmyReward(hero, town))
			{
				tasks.push_back(sptr(ExecuteHeroChain(path, town)));
			}
		}
	}

	return tasks;
}

}
