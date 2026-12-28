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

/// Asks a player at the start of their turn whether they accept an alliance offered by another one.
/// Also handles the alliance requests that players send from the alliance window.
class DiplomacyActivity final : public DialogActivity
{
public:
	static constexpr ActivityType TYPE = ActivityType::Diplomacy;

	/// Leaves the alliance shared with other, or offers other an alliance and accepts theirs if made.
	/// Returns false if the request cannot come from the alliance window of the player
	static bool request(CGameHandler & gh, PlayerColor player, PlayerColor other, bool leave);

	/// Asks the player about one of the offers made to them, returns false if there is none
	static bool askOffer(CGameHandler & gh, PlayerColor player);

	/// Former ally that the hero would attack by visiting the object on the day their alliance ended
	static std::optional<PlayerColor> findFormerAlly(const CGameHandler & gh, const CGHeroInstance & attacker, const CGObjectInstance & target);

	/// Tells the player that the former ally cannot be attacked before the next day
	static void refuseAttack(CGameHandler & gh, PlayerColor player, PlayerColor formerAlly);

	/// Tells the player who ended their alliance since their last turn
	static void announceBroken(CGameHandler & gh, PlayerColor player);

	/// Tells the player how alliance offers were answered since their last turn
	static void announceAnswers(CGameHandler & gh, PlayerColor player);

	DiplomacyActivity(CGameHandler * owner, PlayerColor player, PlayerColor proposer);

	bool acceptsAnswer(int32_t reply) const override;
	void onRemoval() override;

private:
	const PlayerColor proposer;
};
