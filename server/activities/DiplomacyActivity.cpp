/*
 * DiplomacyActivity.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "DiplomacyActivity.h"

#include "ActivityProcessor.h"

#include "../CGameHandler.h"
#include "../processors/PlayerMessageProcessor.h"
#include "../processors/TurnOrderProcessor.h"

#include "../../lib/CPlayerState.h"
#include "../../lib/StartInfo.h"
#include "../../lib/callback/CGameInfoCallback.h"
#include "../../lib/gameState/CGameState.h"

namespace
{

const std::string & playerName(CGameHandler & gh, PlayerColor player)
{
	return gh.gameInfo().getPlayerSettings(player)->name;
}

void tell(CGameHandler & gh, PlayerColor player, const std::string & textID, std::optional<PlayerColor> about = std::nullopt)
{
	InfoWindow window;
	window.player = player;
	window.text.appendTextID(textID);
	if(about)
	{
		window.text.replaceRawString(playerName(gh, *about));
		window.components.emplace_back(ComponentType::FLAG, *about);
	}
	gh.sendAndApply(window);
}

void announce(CGameHandler & gh, const std::string & textID, PlayerColor first, std::optional<PlayerColor> second = std::nullopt)
{
	auto text = MetaString::createFromTextID(textID);
	text.replaceRawString(playerName(gh, first));
	if(second)
		text.replaceRawString(playerName(gh, *second));
	gh.playerMessages->broadcastSystemMessage(text);
}

void send(CGameHandler & gh, ChangeAlliance::EAction action, PlayerColor player, PlayerColor other)
{
	ChangeAlliance pack;
	pack.action = action;
	pack.player = player;
	pack.other = other;
	gh.sendAndApply(pack);
}

void accept(CGameHandler & gh, PlayerColor player, PlayerColor proposer)
{
	send(gh, ChangeAlliance::EAction::ACCEPT, player, proposer);
	announce(gh, "vcmi.alliance.formed", player, proposer);
	// with no enemy left the new allies have won
	gh.checkVictoryLossConditionsForAll();
}

}

DiplomacyActivity::DiplomacyActivity(CGameHandler * owner, PlayerColor player, PlayerColor proposer)
	: DialogActivity(owner, TYPE), proposer(proposer)
{
	addPlayer(player);
}

bool DiplomacyActivity::request(CGameHandler & gh, PlayerColor player, PlayerColor other, bool leave)
{
	const auto * state = gh.gameInfo().tryGetPlayerState(player);
	const auto * target = gh.gameInfo().tryGetPlayerState(other);
	if(player == other || !state || !state->isHuman() || state->status != EPlayerStatus::INGAME)
		return false;
	if(!target || !target->isHuman() || target->status != EPlayerStatus::INGAME)
		return false;

	if(!gh.turnOrder->isPlayerMakingTurn(player) || gh.activities->topActivity(player))
	{
		tell(gh, player, "vcmi.alliance.notNow");
		return true;
	}

	const bool allies = gh.gameState().getPlayerRelations(player, other) == PlayerRelations::ALLIES;
	if(leave != allies)
	{
		tell(gh, player, "vcmi.alliance.changed");
	}
	else if(leave)
	{
		if(!gh.gameState().canLeaveAlliance(player))
		{
			tell(gh, player, "vcmi.alliance.cannotBreak");
			return true;
		}
		send(gh, ChangeAlliance::EAction::BREAK, player, other);
		announce(gh, "vcmi.alliance.broken", player);
		gh.checkVictoryLossConditionsForAll();
	}
	else if(!gh.gameState().canFormAlliance(player, other))
	{
		tell(gh, player, "vcmi.alliance.impossible", other);
	}
	else if(state->allianceOffers.contains(other))
	{
		accept(gh, player, other);
	}
	else
	{
		send(gh, ChangeAlliance::EAction::OFFER, player, other);
		tell(gh, player, "vcmi.alliance.offerSent", other);
	}
	return true;
}

void DiplomacyActivity::announceBroken(CGameHandler & gh, PlayerColor player)
{
	const auto broken = gh.gameState().players.at(player).brokenAlliances;
	for(const auto other : broken)
	{
		tell(gh, player, "vcmi.alliance.wasBroken", other);
		send(gh, ChangeAlliance::EAction::NOTICE_SEEN, player, other);
	}
}

bool DiplomacyActivity::askOffer(CGameHandler & gh, PlayerColor player)
{
	const auto offers = gh.gameState().players.at(player).allianceOffers;
	for(const auto proposer : offers)
	{
		if(!gh.gameState().canFormAlliance(proposer, player))
		{
			send(gh, ChangeAlliance::EAction::DECLINE, player, proposer);
			continue;
		}

		BlockingDialog dialog(true, false);
		dialog.player = player;
		dialog.text.appendTextID("vcmi.alliance.offer");
		dialog.text.replaceRawString(playerName(gh, proposer));
		dialog.components.emplace_back(ComponentType::FLAG, proposer);
		auto activity = std::make_shared<DiplomacyActivity>(&gh, player, proposer);
		gh.activities->addActivity(activity);
		dialog.questionID = activity->askQuestion();
		gh.sendAndApply(dialog);
		return true;
	}
	return false;
}

bool DiplomacyActivity::acceptsAnswer(int32_t reply) const
{
	return reply == 0 || reply == 1;
}

void DiplomacyActivity::onRemoval()
{
	const PlayerColor player = getPlayers().front();

	if(!answer)
		return;

	if(*answer == 1 && gh->gameState().canFormAlliance(proposer, player))
	{
		accept(*gh, player, proposer);
	}
	else
	{
		send(*gh, ChangeAlliance::EAction::DECLINE, player, proposer);
		announce(*gh, "vcmi.alliance.declined", player, proposer);
	}
}
