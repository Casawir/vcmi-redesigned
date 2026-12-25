/*
 * HeroOrdersPanel.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "HeroOrdersPanel.h"

#include "BattleActionsController.h"
#include "BattleFieldController.h"
#include "BattleInterface.h"

#include "../GameEngine.h"
#include "../gui/WindowHandler.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/TextControls.h"
#include "../windows/InfoWindows.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/spells/CSpell.h"
#include "../../lib/spells/CSpellHandler.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

static constexpr int ICON = 44;
static constexpr int STEP = ICON + 4;
static constexpr int ZEAL_WIDTH = 60;
static constexpr int ZEAL_HEIGHT = 44;

HeroOrdersPanel::HeroOrdersPanel(BattleInterface & owner)
	: CIntObject(0)
	, owner(owner)
{
}

void HeroOrdersPanel::create(bool column)
{
	OBJECT_CONSTRUCTION;

	builtAsColumn = column;
	buttons.clear();
	hovers.clear();
	shades.clear();
	icons.clear();
	labels.clear();
	frame.reset();
	background.reset();
	pos.w = 0;
	pos.h = 0;

	const auto * hero = owner.getBattle()->battleGetMyHero();
	if(!hero || !hero->canGiveOrders())
		return;

	std::vector<const CSpell *> orders;
	for(const auto & spell : LIBRARY->spellh->getObjects())
		if(spell->isHeroOrder() && hero->canCastThisSpell(spell))
			orders.push_back(spell);

	if(orders.empty())
		return;

	const int count = static_cast<int>(orders.size());
	pos.w = column ? COLUMN_WIDTH : ZEAL_WIDTH + count * STEP;
	pos.h = column ? ZEAL_HEIGHT + count * STEP : ICON + 4;
	background = std::make_shared<CFilledTexture>(ImagePath::builtin("DIBOXBCK"), Rect(0, 0, pos.w, pos.h));
	frame = std::make_shared<TransparentFilledRectangle>(Rect(0, 0, pos.w, pos.h), ColorRGBA(0, 0, 0, 0), ColorRGBA(241, 216, 120, 255));

	const auto side = owner.getBattle()->battleGetMySide();
	labels.push_back(std::make_shared<CLabel>(ZEAL_WIDTH / 2, 14, FONT_SMALL, ETextAlignment::CENTER, Colors::YELLOW, LIBRARY->generaltexth->translate("vcmi.battleWindow.heroOrders.zeal")));
	labels.push_back(std::make_shared<CLabel>(ZEAL_WIDTH / 2, 33, FONT_BIG, ETextAlignment::CENTER, Colors::WHITE, std::to_string(owner.getBattle()->battleGetZeal(side))));

	for(int i = 0; i < count; i++)
	{
		const CSpell * spell = orders[i];
		const SpellID id = spell->getId();
		const Rect area = column
			? Rect((COLUMN_WIDTH - ICON) / 2, ZEAL_HEIGHT + i * STEP, ICON, ICON)
			: Rect(ZEAL_WIDTH + i * STEP, 2, ICON, ICON);

		icons.push_back(std::make_shared<CAnimImage>(AnimationPath::builtin("spellint"), id.num + 1, 0, area.x, area.y));

		if(spell->getCost(0) > 0)
			labels.push_back(std::make_shared<CLabel>(area.x + ICON - 2, area.y + ICON - 2, FONT_SMALL, ETextAlignment::BOTTOMRIGHT, Colors::WHITE, std::to_string(spell->getCost(0))));

		if(!spell->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero))
			shades.push_back(std::make_shared<TransparentFilledRectangle>(area, ColorRGBA(0, 0, 0, 160)));

		auto hover = std::make_shared<CHoverableArea>();
		hover->pos = area + pos.topLeft();
		hover->hoverText = spell->getNameTranslated();
		hover->addUsedEvents(HOVER);
		hovers.push_back(hover);

		const auto onClick = [this, id, hero]()
		{
			if(owner.makingTurn() && !owner.actionsController->heroSpellcastingModeActive() && id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero))
				owner.castThisSpell(id);
		};
		const auto onPopup = [spell]()
		{
			CRClickPopup::createAndPush(spell->getDescriptionTranslated(0));
		};
		buttons.push_back(std::make_shared<LRClickableArea>(area, onClick, onPopup));
	}
}

bool HeroOrdersPanel::isBuiltAs(bool column) const
{
	return builtAsColumn == column;
}

void HeroOrdersPanel::show(Canvas & to)
{
	// the battlefield repaints its area every frame and the panel lies on top of it
	if(owner.fieldController && pos.w > 0 && pos.intersectionTest(owner.fieldController->pos))
		showAll(to);
	CIntObject::show(to);
}
