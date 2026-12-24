/*
 * CAllianceWindow.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "CWindowObject.h"

#include "../../lib/constants/EntityIdentifiers.h"

class CAnimImage;
class CButton;
class CFilledTexture;
class CLabel;

/// Lists the other players still in the game, whether each is an ally or an enemy,
/// and lets the current player offer, accept or break an alliance with the human ones
class CAllianceWindow : public CWindowObject
{
	std::shared_ptr<CFilledTexture> backgroundTexture;
	std::vector<std::shared_ptr<CIntObject>> items;
	std::shared_ptr<CButton> buttonClose;

	void addRow(PlayerColor other, int top);

public:
	CAllianceWindow();
};
