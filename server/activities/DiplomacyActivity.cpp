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

DiplomacyActivity::DiplomacyActivity(CGameHandler * owner, PlayerColor player, std::vector<PlayerColor> choices, bool isOffer)
	: DialogActivity(owner, TYPE), choices(std::move(choices)), isOffer(isOffer)
{
	addPlayer(player);
}

void DiplomacyActivity::ask(CGameHandler & gh, BlockingDialog & dialog, std::vector<PlayerColor> choices, bool isOffer)
{
	auto activity = std::make_shared<DiplomacyActivity>(&gh, dialog.player, std::move(choices), isOffer);
	gh.activities->addActivity(activity);
	dialog.questionID = activity->askQuestion();
	gh.sendAndApply(dialog);
}

void DiplomacyActivity::openMenu(CGameHandler & gh, PlayerColor player)
{
	const auto * state = gh.gameInfo().tryGetPlayerState(player);
	if(!state || !state->isHuman() || state->status != EPlayerStatus::INGAME)
		return;

	if(!gh.turnOrder->isPlayerMakingTurn(player) || gh.activities->topActivity(player))
	{
		tell(gh, player, "vcmi.alliance.notNow");
		return;
	}

	BlockingDialog dialog(false, true);
	dialog.flags |= BlockingDialog::ALLOW_CANCEL;
	dialog.player = player;
	dialog.text.appendTextID("vcmi.alliance.menu");

	std::vector<PlayerColor> others;
	for(const auto & [color, other] : gh.gameState().players)
	{
		if(color == player || !color.isValidPlayer() || !other.human || other.status != EPlayerStatus::INGAME)
			continue;

		std::string status = "vcmi.alliance.status.enemy";
		if(gh.gameState().getPlayerRelations(player, color) == PlayerRelations::ALLIES)
			status = "vcmi.alliance.status.ally";
		else if(other.allianceOffers.contains(player))
			status = "vcmi.alliance.status.offered";
		else if(state->allianceOffers.contains(color))
			status = "vcmi.alliance.status.offers";

		dialog.text.appendRawString("\n" + playerName(gh, color) + ": ");
		dialog.text.appendTextID(status);
		dialog.components.emplace_back(ComponentType::FLAG, color);
		others.push_back(color);
	}

	if(others.empty())
		tell(gh, player, "vcmi.alliance.nobody");
	else
		ask(gh, dialog, std::move(others), false);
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
		ask(gh, dialog, {proposer}, true);
		return true;
	}
	return false;
}

bool DiplomacyActivity::acceptsAnswer(int32_t reply) const
{
	// an offer is answered with yes or no, a menu with the 1-based index of a player or 0 to cancel
	const int32_t maxAnswer = isOffer ? 1 : static_cast<int32_t>(choices.size());
	return reply >= 0 && reply <= maxAnswer;
}

void DiplomacyActivity::onRemoval()
{
	const PlayerColor player = getPlayers().front();

	if(!answer)
		return;

	if(isOffer)
	{
		const PlayerColor proposer = choices.front();
		if(*answer == 1 && gh->gameState().canFormAlliance(proposer, player))
		{
			accept(*gh, player, proposer);
		}
		else
		{
			send(*gh, ChangeAlliance::EAction::DECLINE, player, proposer);
			announce(*gh, "vcmi.alliance.declined", player, proposer);
		}
		return;
	}

	if(*answer == 0)
		return;

	const PlayerColor other = choices.at(*answer - 1);
	if(gh->gameState().getPlayerRelations(player, other) == PlayerRelations::ALLIES)
	{
		if(!gh->gameState().canLeaveAlliance(player))
		{
			tell(*gh, player, "vcmi.alliance.cannotBreak");
			return;
		}
		send(*gh, ChangeAlliance::EAction::BREAK, player, other);
		announce(*gh, "vcmi.alliance.broken", player);
		gh->checkVictoryLossConditionsForAll();
	}
	else if(!gh->gameState().canFormAlliance(player, other))
	{
		tell(*gh, player, "vcmi.alliance.impossible", other);
	}
	else if(gh->gameState().players.at(player).allianceOffers.contains(other))
	{
		accept(*gh, player, other);
	}
	else
	{
		send(*gh, ChangeAlliance::EAction::OFFER, player, other);
		tell(*gh, player, "vcmi.alliance.offerSent", other);
	}
}
