/*
 * CSpecializationWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CSpecializationWindow.h"

#include "InfoWindows.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../widgets/Buttons.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/TextControls.h"

#include "../../lib/ConditionalWait.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/entities/hero/CHero.h"
#include "../../lib/entities/hero/HeroSpecialization.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/texts/CGeneralTextHandler.h"

static constexpr int CELL_WIDTH = 96;
static constexpr int CELL_HEIGHT = 80;
static constexpr int ICON_SIZE = 44;
static constexpr int MARGIN = 14;
static constexpr int GRID_TOP = 56;
static constexpr int DESCRIPTION_HEIGHT = 112;
static constexpr int FOOTER_HEIGHT = 50;

CSpecializationWindow::CSpecializationWindow(const CGHeroInstance * hero)
	: CSpecializationWindow(nullptr, hero, {}, QuestionID())
{
}

CSpecializationWindow::CSpecializationWindow(CPlayerInterface * owner, const CGHeroInstance * hero, const std::vector<std::string> & options, QuestionID questionID)
	: CWindowObject(PLAYER_COLORED | BORDERED, ImagePath::builtin("DIBOXBCK"))
	, hero(hero)
	, owner(owner)
	, options(options)
	, questionID(questionID)
{
	OBJECT_CONSTRUCTION;

	// the interface drops input while a question waits with no window marked as open
	if(owner)
		owner->showingDialog->setBusy();

	auto ids = HeroSpecialization::allIds(hero->cb->getSettings());
	vstd::erase_if(ids, [hero](const std::string & id){ return !HeroSpecialization(id, hero->cb->getSettings()).isListedFor(*hero); });
	// a long list gets another column, so that the window still fits into the smallest resolution
	const int columns = ids.size() > 28 ? 8 : 7;
	const int rows = (static_cast<int>(ids.size()) + columns - 1) / columns;
	const int width = columns * CELL_WIDTH + 2 * MARGIN;
	const int gridBottom = GRID_TOP + rows * CELL_HEIGHT;

	pos = Rect(pos.x, pos.y, width, gridBottom + DESCRIPTION_HEIGHT + FOOTER_HEIGHT);
	backgroundTexture = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	updateShadow();
	center();

	const std::string title = LIBRARY->generaltexth->translate(owner ? "vcmi.specialization.choose" : "vcmi.specialization.list");
	items.push_back(std::make_shared<CLabel>(width / 2, 20, FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, title));
	items.push_back(std::make_shared<CLabel>(width / 2, 42, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE, GAME->translator().translate(hero->getNameTextID())));

	for(size_t i = 0; i < ids.size(); ++i)
		addEntry(ids[i], Rect(MARGIN + static_cast<int>(i) % columns * CELL_WIDTH, GRID_TOP + static_cast<int>(i) / columns * CELL_HEIGHT, CELL_WIDTH, CELL_HEIGHT));

	items.push_back(std::make_shared<TransparentFilledRectangle>(Rect(MARGIN, gridBottom, width - 2 * MARGIN, DESCRIPTION_HEIGHT - 8), ColorRGBA(0, 0, 0, 90), Colors::METALLIC_GOLD));
	// the picture of the clicked specialization stands left of its description
	descriptionIconPosition = Point(MARGIN + 10, gridBottom + (DESCRIPTION_HEIGHT - 8 - ICON_SIZE) / 2);
	description = std::make_shared<CTextBox>(LIBRARY->generaltexth->translate("vcmi.specialization.hint"),
		Rect(MARGIN + ICON_SIZE + 18, gridBottom + 4, width - 2 * MARGIN - ICON_SIZE - 26, DESCRIPTION_HEIGHT - 16), 0, FONT_SMALL, ETextAlignment::CENTER, Colors::WHITE);

	ok = std::make_shared<CButton>(Point(width / 2 - 32, pos.h - 42), AnimationPath::builtin("IOKAY"), CButton::tooltip(), [this](){ submit(); }, EShortcut::GLOBAL_ACCEPT);
	ok->block(owner != nullptr);
}

std::shared_ptr<CIntObject> CSpecializationWindow::makePicture(const std::string & id, const Point & position) const
{
	const HeroSpecialization specialization(id, hero->cb->getSettings());
	if(const auto source = specialization.copiedHeroType())
		return std::make_shared<CAnimImage>(AnimationPath::builtin("UN44"), source->toHeroType()->imageIndex, 0, position.x, position.y);
	if(!specialization.getImage().empty())
		return std::make_shared<CPicture>(ImagePath::builtin(specialization.getImage()), position.x, position.y);
	return nullptr;
}

std::string CSpecializationWindow::descriptionOf(const std::string & id) const
{
	const HeroSpecialization specialization(id, hero->cb->getSettings());
	std::string text = "{" + LIBRARY->generaltexth->translate(specialization.getNameTextID()) + "}\n"
		+ LIBRARY->generaltexth->translate(specialization.getDescriptionTextID());

	const MetaString requirements = specialization.requirementsText();
	if(!requirements.empty())
		text += "\n" + LIBRARY->generaltexth->translate("vcmi.specialization.requires") + " " + requirements.toString(&GAME->translator());

	if(vstd::contains(hero->specializations, id))
		text += "\n" + LIBRARY->generaltexth->translate("vcmi.specialization.taken");
	else if(owner && !vstd::contains(options, id))
		text += "\n" + LIBRARY->generaltexth->translate("vcmi.specialization.locked");
	return text;
}

void CSpecializationWindow::addEntry(const std::string & id, const Rect & cell)
{
	const HeroSpecialization specialization(id, hero->cb->getSettings());
	const Point icon(cell.x + (cell.w - ICON_SIZE) / 2, cell.y + 2);
	const bool taken = vstd::contains(hero->specializations, id);
	const bool offered = vstd::contains(options, id);
	// without a question, what the hero can still gain later is shown as bright as the rest
	const bool dimmed = !taken && (owner ? !offered : !specialization.isAvailableTo(*hero));

	if(auto picture = makePicture(id, icon))
		items.push_back(picture);

	if(dimmed)
		items.push_back(std::make_shared<TransparentFilledRectangle>(Rect(icon, Point(ICON_SIZE, ICON_SIZE)), ColorRGBA(0, 0, 0, 120)));
	if(taken)
		items.push_back(std::make_shared<TransparentFilledRectangle>(Rect(icon - Point(2, 2), Point(ICON_SIZE + 4, ICON_SIZE + 4)), ColorRGBA(0, 0, 0, 0), Colors::GREEN, 2));

	// the font of the description below, a name of two words takes a second line
	items.push_back(std::make_shared<CMultiLineLabel>(Rect(cell.x + 1, cell.y + ICON_SIZE + 4, cell.w - 2, cell.h - ICON_SIZE - 4),
		FONT_SMALL, ETextAlignment::TOPCENTER, dimmed ? ColorRGBA(196, 196, 196) : Colors::WHITE, LIBRARY->generaltexth->translate(specialization.getNameTextID())));

	const auto onClick = [this, id, offered, icon]()
	{
		OBJECT_CONSTRUCTION;
		description->setText(descriptionOf(id));
		descriptionIcon = makePicture(id, descriptionIconPosition);
		if(!offered)
		{
			// the tick must not take another specialization than the one described below
			selected = -1;
			selectionFrame.reset();
			ok->block(owner != nullptr);
			redraw();
			return;
		}

		selected = static_cast<int>(vstd::find_pos(options, id));
		selectionFrame = std::make_shared<TransparentFilledRectangle>(
			Rect(icon - Point(3, 3), Point(ICON_SIZE + 6, ICON_SIZE + 6)), ColorRGBA(0, 0, 0, 0), Colors::BRIGHT_YELLOW, 3);
		ok->block(false);
		redraw();
	};
	const auto onPopup = [this, id]()
	{
		CRClickPopup::createAndPush(descriptionOf(id));
	};
	items.push_back(std::make_shared<LRClickableArea>(cell, onClick, onPopup));
}

void CSpecializationWindow::submit()
{
	if(owner)
	{
		if(selected < 0)
			return;
		owner->cb->selectionMade(selected, questionID);
		owner->showingDialog->setFree();
		owner = nullptr;
	}
	close();
}

void CSpecializationWindow::close()
{
	// a question stays open until it is answered
	if(owner)
		return;
	CWindowObject::close();
}
