/*
 * DiplomacyActivity.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "Activity.h"
#include "../../lib/networkPacks/PacksForClient.h"

/// Questions about alliances between human players: the list a player opens on its turn
/// and the offer another player answers at the start of its own turn
class DiplomacyActivity final : public DialogActivity
{
public:
	static constexpr ActivityType TYPE = ActivityType::Diplomacy;

	/// Lets the player pick whom to offer an alliance, or whose alliance to leave
	static void openMenu(CGameHandler & gh, PlayerColor player);
	/// Tells the player about alliances broken since its last turn
	static void announceBroken(CGameHandler & gh, PlayerColor player);
	/// Asks the player about one offer that can still be accepted. Returns false if there is none
	static bool askOffer(CGameHandler & gh, PlayerColor player);

	DiplomacyActivity(CGameHandler * owner, PlayerColor player, std::vector<PlayerColor> choices, bool isOffer);

	bool acceptsAnswer(int32_t reply) const override;
	void onRemoval() override;

private:
	static void ask(CGameHandler & gh, BlockingDialog & dialog, std::vector<PlayerColor> choices, bool isOffer);

	std::vector<PlayerColor> choices; ///< listed players of a menu, the offering player of an offer
	bool isOffer;
};
