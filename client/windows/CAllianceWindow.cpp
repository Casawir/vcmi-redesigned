/*
 * CAllianceWindow.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "CAllianceWindow.h"

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/Shortcut.h"
#include "../gui/WindowHandler.h"
#include "../render/Colors.h"
#include "../widgets/Buttons.h"
#include "../widgets/CComponent.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/TextControls.h"

#include "../../lib/CPlayerState.h"
#include "../../lib/GameLibrary.h"
#include "../../lib/StartInfo.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

namespace
{

constexpr int WIDTH = 560;
constexpr int ROWS_TOP = 52;
constexpr int ROW_HEIGHT = 74;
constexpr int FOOTER_HEIGHT = 52;

std::vector<PlayerColor> otherPlayersInGame()
{
	std::vector<PlayerColor> result;
	for(const auto & [color, settings] : GAME->interface()->cb->getStartInfo()->playerInfos)
		if(color != GAME->interface()->playerID && GAME->interface()->cb->getPlayerStatus(color) == EPlayerStatus::INGAME)
			result.push_back(color);
	return result;
}

bool isHuman(PlayerColor color)
{
	return GAME->interface()->cb->getPlayerSettings(color)->isControlledByHuman();
}

/// An alliance cannot be made or left by a team that has a computer player
bool hasComputerInTeam(PlayerColor color)
{
	for(const auto other : otherPlayersInGame())
		if(other != color && !isHuman(other) && GAME->interface()->cb->getPlayerRelations(color, other) == PlayerRelations::ALLIES)
			return true;
	return !isHuman(color);
}

}

CAllianceWindow::CAllianceWindow()
	: CWindowObject(BORDERED) // the base picture has a fixed height, the window does not
{
	OBJECT_CONSTRUCTION;

	const auto others = otherPlayersInGame();
	const int height = ROWS_TOP + static_cast<int>(others.size()) * ROW_HEIGHT + FOOTER_HEIGHT;

	pos = Rect(pos.x, pos.y, WIDTH, height);
	backgroundTexture = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	updateShadow();
	center();

	items.push_back(std::make_shared<CLabel>(WIDTH / 2, 24, FONT_BIG, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->translate("vcmi.alliance.title")));

	for(size_t i = 0; i < others.size(); ++i)
		addRow(others[i], ROWS_TOP + static_cast<int>(i) * ROW_HEIGHT);

	buttonClose = std::make_shared<CButton>(Point(WIDTH / 2 - 32, height - 42), AnimationPath::builtin("IOKAY"), CButton::tooltip(), [this](){ close(); }, EShortcut::GLOBAL_RETURN);
}

void CAllianceWindow::addRow(PlayerColor other, int top)
{
	auto & cb = GAME->interface()->cb;
	const PlayerColor player = GAME->interface()->playerID;
	const bool human = isHuman(other);
	const bool ally = cb->getPlayerRelations(player, other) == PlayerRelations::ALLIES;
	const bool offersUs = cb->getPlayerState(player)->allianceOffers.contains(other);
	const bool offeredByUs = !ally && cb->hasOfferedAlliance(other);

	std::string status = "vcmi.alliance.status.enemy";
	ColorRGBA statusColor = Colors::ORANGE;
	if(ally)
	{
		status = "vcmi.alliance.status.ally";
		statusColor = Colors::GREEN;
	}
	else if(offeredByUs)
	{
		status = "vcmi.alliance.status.offered";
		statusColor = Colors::YELLOW;
	}
	else if(offersUs)
	{
		status = "vcmi.alliance.status.offers";
		statusColor = Colors::YELLOW;
	}

	// the allies of an enemy are shown as flags: a list of their names does not fit the row
	std::vector<PlayerColor> alliesOfOther;
	if(!ally)
		for(const auto color : cb->getAllies(other))
			alliesOfOther.push_back(color);

	std::string name = cb->getPlayerSettings(other)->name;
	if(!human)
		name = LIBRARY->generaltexth->translate("vcmi.capitalColors", other.getNum()) + " (" + LIBRARY->generaltexth->translate("vcmi.alliance.computer") + ")";

	std::string statusText = LIBRARY->generaltexth->translate(status);
	if(!alliesOfOther.empty())
		statusText += ", " + LIBRARY->generaltexth->translate("vcmi.alliance.status.alliedWith");

	// created first, to lie below the row
	items.push_back(std::make_shared<TransparentFilledRectangle>(Rect(16, top - 3, WIDTH - 32, 70), ColorRGBA(0, 0, 0, 70), ColorRGBA(128, 100, 60)));
	items.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("CREST58"), other.getNum(), 0, 20, top));
	items.push_back(std::make_shared<CLabel>(90, top + 20, FONT_MEDIUM, ETextAlignment::CENTERLEFT, Colors::WHITE, name, 250));
	const auto statusLabel = std::make_shared<CLabel>(90, top + 44, FONT_SMALL, ETextAlignment::CENTERLEFT, statusColor, statusText, 250);
	items.push_back(statusLabel);
	int flagLeft = 90 + static_cast<int>(statusLabel->getWidth()) + 4;
	for(const auto color : alliesOfOther)
	{
		items.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("ITGFLAGS"), color.getNum(), 0, flagLeft, top + 37));
		flagLeft += items.back()->pos.w;
	}
	if(!human)
		items.push_back(std::make_shared<CLabel>(WIDTH - 28, top + 32, FONT_SMALL, ETextAlignment::CENTERRIGHT, ColorRGBA(170, 160, 140),
			LIBRARY->generaltexth->translate("vcmi.alliance.noDealWithComputer")));

	if(!human || offeredByUs || hasComputerInTeam(player) || (!ally && hasComputerInTeam(other)))
		return;

	const auto request = [this, other]()
	{
		close();
		GAME->interface()->cb->requestAlliance(other, false);
	};
	// accepting joins the two whole teams, so the player is told who that is
	const auto confirmAccept = [this, other]()
	{
		close();
		const auto & cb = GAME->interface()->cb;
		std::vector<PlayerColor> allies = {other};
		vstd::concatenate(allies, cb->getAllies(other));
		vstd::concatenate(allies, cb->getAllies(GAME->interface()->playerID));

		std::vector<std::string> names;
		std::vector<std::shared_ptr<CComponent>> flags;
		for(const auto color : allies)
		{
			names.push_back(cb->getPlayerSettings(color)->name);
			flags.push_back(std::make_shared<CComponent>(ComponentType::FLAG, color));
		}
		MetaString question;
		question.appendTextID("vcmi.alliance.offer");
		question.replaceRawString(cb->getPlayerSettings(other)->name);
		question.replaceRawString(boost::algorithm::join(names, ", "));
		GAME->interface()->showYesNoDialog(question.toString(&GAME->translator()), [other](){ GAME->interface()->cb->requestAlliance(other, false); }, nullptr, flags);
	};
	const auto confirmLeave = [this, other]()
	{
		close();
		GAME->interface()->showYesNoDialog(LIBRARY->generaltexth->translate("vcmi.alliance.confirmLeave"), [other](){ GAME->interface()->cb->requestAlliance(other, true); }, nullptr);
	};

	std::string caption = "vcmi.alliance.button.offer";
	if(ally)
		caption = "vcmi.alliance.button.leave";
	else if(offersUs)
		caption = "vcmi.alliance.button.accept";

	auto button = std::make_shared<CButton>(Point(WIDTH - 214, top + 16), AnimationPath::builtin("settingsWindow/button190"), CButton::tooltip(), nullptr);
	if(ally)
		button->addCallback(confirmLeave);
	else if(offersUs)
		button->addCallback(confirmAccept);
	else
		button->addCallback(request);
	button->setTextOverlay(LIBRARY->generaltexth->translate(caption), FONT_SMALL, Colors::YELLOW);
	items.push_back(button);
}
