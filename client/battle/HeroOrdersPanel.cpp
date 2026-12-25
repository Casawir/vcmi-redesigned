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

#include "../CPlayerInterface.h"
#include "../GameEngine.h"
#include "../GameInstance.h"
#include "../gui/WindowHandler.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "../widgets/GraphicalPrimitiveCanvas.h"
#include "../widgets/Images.h"
#include "../widgets/MiscWidgets.h"
#include "../widgets/TextControls.h"
#include "../windows/GUIClasses.h"
#include "../windows/InfoWindows.h"

#include "../../lib/GameLibrary.h"
#include "../../lib/battle/BattleAction.h"
#include "../../lib/battle/CPlayerBattleCallback.h"
#include "../../lib/callback/CCallback.h"
#include "../../lib/mapObjects/CGHeroInstance.h"
#include "../../lib/spells/CSpell.h"
#include "../../lib/spells/CSpellHandler.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

static constexpr int ICON = 44;
static constexpr int STEP = ICON + 4;
static constexpr int ZEAL_WIDTH = 60;
static constexpr int ZEAL_HEIGHT = 44;

/// Window that lists the spells the arrows can carry. The chosen one is sent as the order of the hero
static void chooseArrowSpell(BattleInterface & owner, SpellID order, const CGHeroInstance * hero)
{
	const auto battle = owner.getBattle();
	const std::vector<SpellID> loadable = battle->battleGetImbuableSpells(hero);

	std::vector<std::string> items;
	std::vector<std::shared_ptr<IImage>> images;
	for(const SpellID & id : loadable)
	{
		MetaString item;
		item.appendTextID("vcmi.battleWindow.heroOrders.imbue.item");
		item.replaceName(id);
		item.replaceNumber(battle->battleGetSpellCost(id.toSpell(), hero));
		items.push_back(item.toString(&GAME->translator()));

		auto image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("spellint"), id.num + 1, 0, EImageBlitMode::COLORKEY);
		image->scaleTo(Point(30, 23), EScalingAlgorithm::BILINEAR);
		images.push_back(image);
	}

	std::string description = LIBRARY->generaltexth->translate("vcmi.battleWindow.heroOrders.imbue.choose");
	const SpellID loaded = battle->battleGetMageState(battle->battleGetMySide()).imbuedSpell;
	if(loaded.hasValue())
	{
		MetaString current;
		current.appendTextID("vcmi.battleWindow.heroOrders.imbue.loaded");
		current.replaceName(loaded);
		description = current.toString(&GAME->translator());
	}

	// the window can outlive the battle interface, so it keeps the player and the battle instead
	const auto send = [player = owner.curInt, battleID = owner.getBattleID(), side = battle->battleGetMySide(), order, loadable](int index)
	{
		if(!player->battleInt || player->battleInt->getBattleID() != battleID || !player->battleInt->makingTurn())
			return;

		BattleAction action = BattleAction::makeHeroSpell(side, spells::Target(1), order);
		action.subtype = BonusSubtypeID(loadable.at(index));
		player->cb->battleMakeSpellAction(battleID, action);
	};

	auto icon = std::make_shared<CAnimImage>(AnimationPath::builtin("spellint"), order.num + 1, 0);
	ENGINE->windows().createAndPushWindow<CObjectListWindow>(items, icon, order.toSpell()->getNameTranslated(), description, send, 0, images);
}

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

		const bool imbues = spell->getHeroOrder()->imbueArrows;
		auto hover = std::make_shared<CHoverableArea>();
		hover->pos = area + pos.topLeft();
		hover->hoverText = spell->getNameTranslated();
		if(const SpellID loaded = owner.getBattle()->battleGetMageState(side).imbuedSpell; imbues && loaded.hasValue())
			hover->hoverText += " (" + loaded.toSpell()->getNameTranslated() + ")";
		hover->addUsedEvents(HOVER);
		hovers.push_back(hover);

		const auto onClick = [this, id, hero, imbues]()
		{
			if(!owner.makingTurn() || owner.actionsController->heroSpellcastingModeActive() || !id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero))
				return;

			if(imbues)
				chooseArrowSpell(owner, id, hero);
			else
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
