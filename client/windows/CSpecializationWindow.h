/*
 * CSpecializationWindow.h, part of VCMI engine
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

class CButton;
class CFilledTexture;
class CGHeroInstance;
class CPlayerInterface;
class CTextBox;
class TransparentFilledRectangle;

/// Shows every specialization a hero can have, with those he has and those whose requirements he meets.
/// When the server asks for one, the player picks it here.
class CSpecializationWindow : public CWindowObject
{
	std::shared_ptr<CFilledTexture> backgroundTexture;
	std::vector<std::shared_ptr<CIntObject>> items;
	std::shared_ptr<TransparentFilledRectangle> selectionFrame;
	std::shared_ptr<CTextBox> description;
	std::shared_ptr<CIntObject> descriptionIcon; ///< picture of the clicked specialization
	Point descriptionIconPosition;
	std::shared_ptr<CButton> ok;

	const CGHeroInstance * hero;
	CPlayerInterface * owner; ///< interface that was asked; in hotseat it may not be the current one
	std::vector<std::string> options; ///< empty when the window only shows the list
	QuestionID questionID;
	int selected = -1; ///< position in options

	void addEntry(const std::string & id, const Rect & cell);
	std::string descriptionOf(const std::string & id) const;
	/// Null for a specialization without a picture
	std::shared_ptr<CIntObject> makePicture(const std::string & id, const Point & position) const;
	void submit();

public:
	/// Window that only shows the list
	explicit CSpecializationWindow(const CGHeroInstance * hero);
	CSpecializationWindow(CPlayerInterface * owner, const CGHeroInstance * hero, const std::vector<std::string> & options, QuestionID questionID);

	void close() override;
};
