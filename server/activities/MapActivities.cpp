/*
 * MapActivities.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "MapActivities.h"
#include "../../lib/networkPacks/PacksForClient.h"

#include "ActivityProcessor.h"
#include "../CGameHandler.h"
#include "../TurnTimerHandler.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/IGameSettings.h"
#include "../../lib/callback/IGameInfoCallback.h"
#include "../../lib/gameState/CGameState.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/mapObjects/CGTownInstance.h"
#include "../../lib/mapObjects/MiscObjects.h"
#include "../../lib/networkPacks/PacksForServer.h"

TimerPauseActivity::TimerPauseActivity(CGameHandler * owner, PlayerColor player):
	Activity(owner, TYPE)
{
	addPlayer(player);
}

bool TimerPauseActivity::blocksPack(const CPackForServer * pack) const
{
	if(dynamic_cast<const SaveGame *>(pack) != nullptr)
		return false;

	return blockAllButReply(pack);
}

void TimerPauseActivity::onAdded()
{
	gh->turnTimerHandler->setTimerEnabled(getPlayers().front(), false);
}

void TimerPauseActivity::onRemoval()
{
	gh->turnTimerHandler->setTimerEnabled(getPlayers().front(), true);
}

bool TimerPauseActivity::endsByPlayerAnswer() const
{
	return true;
}

void GarrisonDialogActivity::notifyObjectAboutRemoval(const IObjectInterface * visitedObject, const CGHeroInstance * visitingHero, const JsonNode & visitState) const
{
	visitedObject->garrisonDialogClosed(*gh, visitingHero, visitState);
}

GarrisonDialogActivity::GarrisonDialogActivity(CGameHandler * owner, PlayerColor initiator, const CArmedInstance * up, const CArmedInstance * down):
	DialogActivity(owner, TYPE),
	initiator(initiator)
{
	exchangingArmies[0] = up;
	exchangingArmies[1] = down;
	addPlayer(initiator);
}

void GarrisonDialogActivity::addPartner(PlayerColor partner)
{
	addPlayer(partner);
}

bool GarrisonDialogActivity::acceptsAnswerFrom(PlayerColor player) const
{
	return player == initiator;
}

void GarrisonDialogActivity::onAdded()
{
	// The partner can not leave the exchange, so it must not cost them their turn time
	for(const auto & player : getPlayers())
	{
		if(player == initiator)
			continue;

		partnerTimerWasEnabled = gh->turnTimerHandler->isTimerEnabled(player);
		gh->turnTimerHandler->setTimerEnabled(player, false);
	}
}

void GarrisonDialogActivity::onRemoval()
{
	// An artifact still held by the partner when the initiator closed the window goes back
	// to its hero; the partner's own request to do so would arrive once trading is over
	for(const auto * army : exchangingArmies)
	{
		const auto * hero = dynamic_cast<const CGHeroInstance *>(army);
		if(hero && hero->getArt(ArtifactPosition::TRANSITION_POS))
			gh->moveArtifact(hero->getOwner(), ArtifactLocation(hero->id, ArtifactPosition::TRANSITION_POS), ArtifactLocation(hero->id, ArtifactPosition::FIRST_AVAILABLE));
	}

	for(const auto & player : getPlayers())
		if(player != initiator)
			gh->turnTimerHandler->setTimerEnabled(player, partnerTimerWasEnabled);

	// Closes the window of the partner
	gh->sendQuestionResolved(getActiveQuestionID());
}

bool GarrisonDialogActivity::blocksPack(const CPackForServer * pack) const
{
	std::set<ObjectInstanceID> ourIds;
	ourIds.insert(this->exchangingArmies[0]->id);
	ourIds.insert(this->exchangingArmies[1]->id);

	if(auto stacks = dynamic_cast<const ArrangeStacks*>(pack))
		return !vstd::contains(ourIds, stacks->id1) || !vstd::contains(ourIds, stacks->id2);

	if(auto stacks = dynamic_cast<const BulkSplitStack*>(pack))
		return !vstd::contains(ourIds, stacks->srcOwner);

	if(auto stacks = dynamic_cast<const BulkMergeStacks*>(pack))
		return !vstd::contains(ourIds, stacks->srcOwner);

	if(auto stacks = dynamic_cast<const BulkSplitAndRebalanceStack*>(pack))
		return !vstd::contains(ourIds, stacks->srcOwner);

	if(auto stacks = dynamic_cast<const BulkMoveArmy*>(pack))
		return !vstd::contains(ourIds, stacks->srcArmy) || !vstd::contains(ourIds, stacks->destArmy);

	if(auto arts = dynamic_cast<const ExchangeArtifacts*>(pack))
	{
		auto id1 = arts->src.artHolder;
		if(id1.hasValue() && !vstd::contains(ourIds, id1))
			return true;

		auto id2 = arts->dst.artHolder;
		if(id2.hasValue() && !vstd::contains(ourIds, id2))
			return true;

		return false;
	}
	if(auto dismiss = dynamic_cast<const DisbandCreature*>(pack))
		return !vstd::contains(ourIds, dismiss->id);

	if(auto arts = dynamic_cast<const BulkExchangeArtifacts*>(pack))
		return !vstd::contains(ourIds, arts->srcHero) || !vstd::contains(ourIds, arts->dstHero);

	if(auto arts = dynamic_cast<const ManageBackpackArtifacts*>(pack))
		return !vstd::contains(ourIds, arts->artHolder);

	if(auto art = dynamic_cast<const EraseArtifactByClient*>(pack))
	{
		auto id = art->al.artHolder;
		if(id.hasValue())
			return !vstd::contains(ourIds, id);
	}

	if(auto dismiss = dynamic_cast<const AssembleArtifacts*>(pack))
		return !vstd::contains(ourIds, dismiss->heroID);

	if(auto upgrade = dynamic_cast<const UpgradeCreature*>(pack))
		return !vstd::contains(ourIds, upgrade->id);

	if(auto formation = dynamic_cast<const SetFormation*>(pack))
		return !vstd::contains(ourIds, formation->hid);

	if(auto tactics = dynamic_cast<const SetTactics*>(pack))
		return !vstd::contains(ourIds, tactics->hid);

	return DialogActivity::blocksPack(pack);
}

void BlockingDialogActivity::notifyObjectAboutRemoval(const IObjectInterface * visitedObject, const CGHeroInstance * visitingHero, const JsonNode & visitState) const
{
	assert(answer);

	visitedObject->blockingDialogAnswered(*gh, visitingHero, *answer, visitState);
}

BlockingDialogActivity::BlockingDialogActivity(CGameHandler * owner, const BlockingDialog & bd):
	DialogActivity(owner, TYPE)
{
	this->bd = bd;
	addPlayer(bd.player);
}

bool BlockingDialogActivity::acceptsAnswer(int32_t answer) const
{
	// A selection answers with the 1-based index of a component, anything else with yes or no
	const int32_t maxAnswer = bd.selection() ? static_cast<int32_t>(bd.components.size()) : 1;
	return answer >= 0 && answer <= maxAnswer;
}

OpenWindowActivity::OpenWindowActivity(CGameHandler * owner, const CGHeroInstance * hero, EOpenWindowMode mode)
	: DialogActivity(owner, TYPE), mode(mode)
{
	addPlayer(hero->getOwner());
}

bool OpenWindowActivity::blocksPack(const CPackForServer * pack) const
{
	if (mode == EOpenWindowMode::RECRUITMENT_FIRST || mode == EOpenWindowMode::RECRUITMENT_ALL)
	{
		if(dynamic_cast<const RecruitCreatures*>(pack) != nullptr)
			return false;

		// If hero has no free slots, he might get some stacks merged automatically
		if(dynamic_cast<const ArrangeStacks*>(pack) != nullptr)
			return false;
	}

	if (mode == EOpenWindowMode::TAVERN_WINDOW)
	{
		if(dynamic_cast<const HireHero*>(pack) != nullptr)
			return false;
	}

	if (mode == EOpenWindowMode::UNIVERSITY_WINDOW)
	{
		if(dynamic_cast<const TradeOnMarketplace*>(pack) != nullptr)
			return false;
	}

	if (mode == EOpenWindowMode::MARKET_WINDOW)
	{
		if(dynamic_cast<const ExchangeArtifacts*>(pack) != nullptr)
			return false;

		if(dynamic_cast<const BulkExchangeArtifacts*>(pack) != nullptr)
			return false;

		if(dynamic_cast<const ManageBackpackArtifacts*>(pack) != nullptr)
			return false;

		if(dynamic_cast<const AssembleArtifacts*>(pack))
			return false;

		if(dynamic_cast<const EraseArtifactByClient*>(pack))
			return false;

		if(dynamic_cast<const TradeOnMarketplace*>(pack) != nullptr)
			return false;
	}

	return DialogActivity::blocksPack(pack);
}

void TeleportDialogActivity::notifyObjectAboutRemoval(const IObjectInterface * visitedObject, const CGHeroInstance * visitingHero, const JsonNode & visitState) const
{
	auto obj = dynamic_cast<const CGTeleport*>(visitedObject);
	if(!obj)
		throw std::runtime_error("Teleport dialog answered to an object that is not a teleport");

	obj->teleportDialogAnswered(*gh, visitingHero, *answer, td.exits);
}

TeleportDialogActivity::TeleportDialogActivity(CGameHandler * owner, const TeleportDialog & dialog) :
	DialogActivity(owner, TYPE)
{
	td = dialog;
	addPlayer(gh->gameInfo().getHero(dialog.hero)->getOwner());
}

LevelUpRoutine::LevelUpRoutine(CGameHandler * owner, const CGHeroInstance * hero, bool afterExperience, ObjectInstanceID townToVisit)
	: Activity(owner, TYPE), hero(hero->id), afterExperience(afterExperience), townToVisit(townToVisit)
{
	addPlayer(hero->tempOwner);
}

bool LevelUpRoutine::blocksPack(const CPackForServer * pack) const
{
	return blockAllButReply(pack);
}

StepResult LevelUpRoutine::advance()
{
	const auto * levellingHero = gh->gameInfo().getHero(hero);
	if(!levellingHero)
		throw std::runtime_error("Hero disappeared during level-up");

	const auto * commander = levellingHero->getCommander();
	const bool heroLevels = levellingHero->canGainExperience() && levellingHero->gainsLevel();
	const bool commanderLevels = commander && commander->gainsLevel();

	if(levellingHero->startingSkillPicks > 0)
	{
		owner->addActivity(std::make_shared<HeroLevelUpPrompt>(gh, levellingHero, gh->startingSkillChoice(levellingHero)));
		return StepResult::Continue;
	}

	if(!heroLevels && levellingHero->pendingSpecializations() > 0)
	{
		auto options = levellingHero->specializationsToChooseFrom();
		if(!options.empty())
		{
			owner->addActivity(std::make_shared<HeroSpecializationPrompt>(gh, levellingHero, std::move(options)));
			return StepResult::Continue;
		}
	}

	if(!heroLevels && !commanderLevels)
	{
		if(!townToVisit.hasValue())
			return StepResult::Done;

		const auto * town = gh->gameInfo().getTown(std::exchange(townToVisit, ObjectInstanceID()));
		// the hero may have been moved off the town meanwhile
		if(town && town->visitablePos() == levellingHero->visitablePos() && gh->getVisitingHero(town) == nullptr)
			gh->objectVisited(town, levellingHero);
		return StepResult::Continue;
	}

	// Hero levels first, in the order in which the game applies them
	if(heroLevels)
	{
		owner->addActivity(std::make_shared<HeroLevelUpPrompt>(gh, levellingHero, gh->rollHeroLevelUp(levellingHero)));
		return StepResult::Continue;
	}

	owner->addActivity(std::make_shared<CommanderLevelUpPrompt>(gh, levellingHero, gh->rollCommanderLevelUp(commander)));
	return StepResult::Continue;
}

void LevelUpRoutine::notifyObjectAboutRemoval(const IObjectInterface * visitedObject, const CGHeroInstance * visitingHero, const JsonNode & visitState) const
{
	if(afterExperience)
		visitedObject->experienceApplied(*gh, visitingHero, visitState);
}

HeroLevelUpPrompt::HeroLevelUpPrompt(CGameHandler * owner, const CGHeroInstance * hero, const HeroLevelUp & rolled)
	: DialogActivity(owner, TYPE), hero(hero->id), levelUp(rolled)
{
	addPlayer(hero->tempOwner);
}

bool HeroLevelUpPrompt::acceptsAnswer(int32_t answer) const
{
	return answer >= 0 && answer < skillChoices() * primaryChoices();
}

int HeroLevelUpPrompt::skillChoices() const
{
	// With no skill to learn the window is closed with a single choice
	return std::max<int>(1, levelUp.skills.size());
}

int HeroLevelUpPrompt::primaryChoices() const
{
	// 0 keeps the rolled primary skill, further values name the one picked instead
	// a starting skill comes with no primary one
	const bool canChoose = levelUp.primskill != PrimarySkill::NONE && gh->gameInfo().getSettings().getBoolean(EGameSettings::HEROES_LEVELUP_CHOOSE_PRIMARY_SKILL);
	return canChoose ? GameConstants::PRIMARY_SKILLS + 1 : 1;
}

void HeroLevelUpPrompt::onAdded()
{
	// a rolled skill is on the hero while the window shows it, a skill the player picks waits for the answer
	if(levelUp.primskill != PrimarySkill::NONE && primaryChoices() == 1)
		gh->changePrimSkill(gh->gameInfo().getHero(hero), levelUp.primskill, 1, ChangeValueMode::RELATIVE);

	levelUp.questionID = askQuestion();
	gh->sendAndApply(levelUp);
}

void HeroLevelUpPrompt::onRemoval()
{
	// The client keeps its window open until the question it was given is reported resolved,
	// and expects that before the next one of the chain arrives.
	gh->sendQuestionResolved(getActiveQuestionID());

	const auto * levellingHero = gh->gameInfo().getHero(hero);
	if(!levellingHero)
		throw std::runtime_error("Hero disappeared during level-up");

	if(levelUp.primskill == PrimarySkill::NONE)
		gh->setObjPropertyValue(hero, ObjProperty::HERO_STARTING_SKILL_PICKED, 0);

	if(primaryChoices() > 1)
	{
		const int primaryChoice = *answer / skillChoices();
		const PrimarySkill gained = primaryChoice > 0 ? PrimarySkill(primaryChoice - 1) : levelUp.primskill;
		gh->changePrimSkill(levellingHero, gained, 1, ChangeValueMode::RELATIVE);
	}

	// A hero who knows every skill he can learn is offered none
	if(levelUp.skills.empty())
		return;

	const auto skill = levelUp.skills.at(*answer % skillChoices());
	logGlobal->trace("%s gains skill %d", levellingHero->getNameTextID(), skill.getNum());
	gh->applyHeroLevelUp(levellingHero, skill);
}

HeroSpecializationPrompt::HeroSpecializationPrompt(CGameHandler * owner, const CGHeroInstance * hero, std::vector<std::string> options)
	: DialogActivity(owner, TYPE), hero(hero->id)
{
	choice.player = hero->tempOwner;
	choice.heroId = hero->id;
	choice.options = std::move(options);
	addPlayer(hero->tempOwner);
}

bool HeroSpecializationPrompt::acceptsAnswer(int32_t answer) const
{
	return answer >= 0 && answer < static_cast<int32_t>(choice.options.size());
}

void HeroSpecializationPrompt::onAdded()
{
	choice.questionID = askQuestion();
	gh->sendAndApply(choice);
}

void HeroSpecializationPrompt::onRemoval()
{
	gh->sendQuestionResolved(getActiveQuestionID());

	HeroSpecializationGained gained;
	gained.heroId = hero;
	gained.specialization = choice.options.at(*answer);
	gh->sendAndApply(gained);
}

CommanderLevelUpPrompt::CommanderLevelUpPrompt(CGameHandler * owner, const CGHeroInstance * hero, const CommanderLevelUp & rolled)
	: DialogActivity(owner, TYPE), hero(hero->id), levelUp(rolled)
{
	addPlayer(hero->tempOwner);
}

bool CommanderLevelUpPrompt::acceptsAnswer(int32_t answer) const
{
	// With no skill to learn the window is closed with 0
	return answer >= 0 && (levelUp.skills.empty() ? answer == 0 : answer < static_cast<int32_t>(levelUp.skills.size()));
}

void CommanderLevelUpPrompt::onAdded()
{
	levelUp.questionID = askQuestion();
	gh->sendAndApply(levelUp);
}

void CommanderLevelUpPrompt::onRemoval()
{
	gh->sendQuestionResolved(getActiveQuestionID());

	const auto * levellingHero = gh->gameInfo().getHero(hero);
	if(!levellingHero || !levellingHero->getCommander())
		throw std::runtime_error("Hero or commander disappeared during level-up");

	// A commander with every skill maxed out is offered none
	if(levelUp.skills.empty())
		return;

	logGlobal->trace("Commander of %s gains skill %d", levellingHero->getNameTextID(), *answer);
	gh->applyCommanderLevelUp(levellingHero->getCommander(), levelUp.skills.at(*answer));
}

HeroMovementActivity::HeroMovementActivity(CGameHandler * owner, const TryMoveHero & Tmh, const CGHeroInstance * Hero, bool VisitDestAfterVictory):
	Activity(owner, TYPE), tmh(Tmh), visitDestAfterVictory(VisitDestAfterVictory), hero(Hero->id)
{
	addPlayer(Hero->tempOwner);
}

void HeroMovementActivity::onChildCompleted(const ActivityPtr & child)
{
	const auto * movingHero = gh->gameInfo().getHero(hero);

	// A hero that lost the guard battle is no longer on the map, and one that changed
	// owner is no longer ours, so there is no visit to finish.
	if(visitDestAfterVictory && movingHero && movingHero->tempOwner == getPlayers().front())
	{
		logGlobal->trace("Hero %s after victory over guard finishes visit to %s", movingHero->getNameTextID(), tmh.end.toString());
		//finish movement
		visitDestAfterVictory = false;
		gh->visitObjectOnTile(*gh->gameInfo().getTile(movingHero->convertToVisitablePos(tmh.end)), movingHero);
	}

	finish();
}

void HeroMovementActivity::onRemoval()
{
	PlayerBlocked pb;
	pb.player = getPlayers().front();
	pb.reason = PlayerBlocked::ONGOING_MOVEMENT;
	pb.startOrEnd = PlayerBlocked::BLOCKADE_ENDED;
	gh->sendAndApply(pb);
}

void HeroMovementActivity::onAdded()
{
	PlayerBlocked pb;
	pb.player = getPlayers().front();
	pb.reason = PlayerBlocked::ONGOING_MOVEMENT;
	pb.startOrEnd = PlayerBlocked::BLOCKADE_STARTED;
	gh->sendAndApply(pb);
}
