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
#include "events/InputHandler.h"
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
#include "../../lib/spells/Problem.h"
#include "../../lib/texts/CGeneralTextHandler.h"
#include "../../lib/texts/MetaString.h"

static constexpr int ICON = 44;
static constexpr int STEP = ICON + 4;
static constexpr int ZEAL_WIDTH = 60;
static constexpr int ZEAL_HEIGHT = 44;

/// Edge around a button icon: raised for an order that can be given, sunk for one that can not
static std::shared_ptr<GraphicalPrimitiveCanvas> makeBevel(const Rect & area, bool raised)
{
	const ColorRGBA light = raised ? ColorRGBA(172, 140, 92) : ColorRGBA(110, 84, 52);
	const ColorRGBA dark(24, 12, 5);
	const Rect outer = area.resize(1);
	auto bevel = std::make_shared<GraphicalPrimitiveCanvas>(outer);
	for(int i = 0; i < 2; ++i)
	{
		const Point topLeft(i, i);
		const Point bottomRight(outer.w - 1 - i, outer.h - 1 - i);
		const Point topRight(bottomRight.x, topLeft.y);
		const Point bottomLeft(topLeft.x, bottomRight.y);
		bevel->addLine(topLeft, topRight, raised ? light : dark);
		bevel->addLine(topLeft, bottomLeft, raised ? light : dark);
		bevel->addLine(topRight, bottomRight, raised ? dark : light);
		bevel->addLine(bottomLeft, bottomRight, raised ? dark : light);
	}
	return bevel;
}

/// Button of one order. While the mouse button is held on it, its picture sinks; releasing gives the order, as with CButton.
/// A button whose click would be refused does not sink.
class HeroOrderButton : public CIntObject
{
	std::function<bool()> accepts;
	std::function<void()> onClick;
	std::function<void()> onPopup;
	std::shared_ptr<CPicture> icon;
	std::shared_ptr<TransparentFilledRectangle> shade;
	std::shared_ptr<GraphicalPrimitiveCanvas> bevel;
	bool raised;

	void setDown(bool down)
	{
		OBJECT_CONSTRUCTION;
		icon->moveTo(pos.topLeft() + (down ? Point(1, 1) : Point()));
		if(down)
			shade = std::make_shared<TransparentFilledRectangle>(Rect(Point(), pos.dimensions()), ColorRGBA(0, 0, 0, 70));
		else
			shade.reset();
		bevel = makeBevel(Rect(Point(), pos.dimensions()), raised && !down);
		parent->redraw();
	}

public:
	HeroOrderButton(const Rect & area, const std::shared_ptr<IImage> & image, bool raised, std::function<bool()> accepts, std::function<void()> onClick, std::function<void()> onPopup)
		: CIntObject(LCLICK | SHOW_POPUP)
		, accepts(std::move(accepts))
		, onClick(std::move(onClick))
		, onPopup(std::move(onPopup))
		, raised(raised)
	{
		OBJECT_CONSTRUCTION;
		pos = area + pos.topLeft();
		icon = std::make_shared<CPicture>(image, Point());
		bevel = makeBevel(Rect(Point(), pos.dimensions()), raised);
	}

	void clickPressed(const Point & cursorPosition) override
	{
		if(accepts())
			setDown(true);
	}

	void clickReleased(const Point & cursorPosition) override
	{
		// only a press that sank the button gives the order, and only while the click is still accepted
		if(!shade)
			return;
		setDown(false);
		if(!accepts())
			return;
		ENGINE->input().hapticFeedback();
		// giving the order can rebuild the panel, which destroys this button
		const auto action = onClick;
		action();
	}

	void clickCancel(const Point & cursorPosition) override
	{
		if(shade)
			setDown(false);
	}

	void onTouchPress(bool on) override
	{
		// touch only shows the pressed picture here, the order is given when the finger is lifted, as with CButton
		if(on)
			clickPressed(ENGINE->getCursorPosition());
		else
			clickCancel(ENGINE->getCursorPosition());
	}

	void showPopupWindow(const Point & cursorPosition) override
	{
		onPopup();
	}
};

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
		item.replaceNumber(battle->battleGetImbuedSpellCost(id.toSpell(), hero));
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
	cornerBoxes.clear();
	armedFrames.clear();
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

		const bool armed = spell->getHeroOrder()->counterspell && owner.getBattle()->battleGetMageState(side).counterspellReady;
		const bool imbues = spell->getHeroOrder()->imbueArrows;
		const SpellID loaded = imbues ? owner.getBattle()->battleGetMageState(side).imbuedSpell : SpellID(SpellID::NONE);
		const bool waiting = armed || loaded.hasValue();
		spells::detail::ProblemImpl problem;
		const bool castable = spell->canBeCast(problem, owner.getBattle().get(), spells::Mode::HERO, hero);
		// a waiting spell is not spent, so its order is not dimmed even when it can not be given again
		const bool ready = waiting || castable;
		// the spellbook picture, as the effect picture of an order is smaller
		auto image = ENGINE->renderHandler().loadImage(AnimationPath::builtin("spells"), id.num, 0, EImageBlitMode::COLORKEY);
		if(!ready)
		{
			image->setColorMultiplier(ColorRGBA(110, 110, 110));
			image->setAlpha(190);
		}
		const auto accepts = [this, id, hero]()
		{
			return owner.makingTurn() && !owner.actionsController->heroSpellcastingModeActive() && id.toSpell()->canBeCast(owner.getBattle().get(), spells::Mode::HERO, hero);
		};
		const auto onClick = [this, id, hero, imbues]()
		{
			if(imbues)
				chooseArrowSpell(owner, id, hero);
			else
				owner.castThisSpell(id);
		};
		// the description of the order, with the reason when it can not be given
		std::vector<std::string> refusal;
		// loaded arrows are not dimmed, but still need the reason why a click does nothing; an armed counterspell
		// is refused as used up, which reads as if it was gone
		if(!castable && !armed)
			problem.getAll(refusal);
		const std::string reason = refusal.empty() ? std::string() : refusal.front();
		const auto onPopup = [spell, reason]()
		{
			const std::string description = spell->getDescriptionTranslated(0);
			CRClickPopup::createAndPush(reason.empty() ? description : description + "\n\n" + reason);
		};
		buttons.push_back(std::make_shared<HeroOrderButton>(area, image, castable && !armed, accepts, onClick, onPopup));
		if(waiting)
			armedFrames.push_back(std::make_shared<TransparentFilledRectangle>(area.resize(1), ColorRGBA(0, 0, 0, 0), ColorRGBA(255, 230, 90, 255), 2));
		if(loaded.hasValue())
		{
			const Rect box(area.x, area.y + ICON - 20, 26, 20);
			cornerBoxes.push_back(std::make_shared<TransparentFilledRectangle>(box, ColorRGBA(16, 8, 3), ColorRGBA(140, 112, 66)));
			auto spellImage = ENGINE->renderHandler().loadImage(AnimationPath::builtin("spellint"), loaded.num + 1, 0, EImageBlitMode::COLORKEY);
			spellImage->scaleTo(Point(box.w - 2, box.h - 2), EScalingAlgorithm::BILINEAR);
			icons.push_back(std::make_shared<CPicture>(spellImage, box.topLeft() + Point(1, 1)));
		}

		if(spell->getCost(0) > 0)
		{
			const Rect box(area.x + ICON - 13, area.y + ICON - 14, 13, 14);
			cornerBoxes.push_back(std::make_shared<TransparentFilledRectangle>(box, ColorRGBA(16, 8, 3), ColorRGBA(140, 112, 66)));
			labels.push_back(std::make_shared<CLabel>(box.center().x, box.center().y, FONT_SMALL, ETextAlignment::CENTER,
				ready ? Colors::WHITE : ColorRGBA(130, 120, 105), std::to_string(spell->getCost(0))));
		}

		auto hover = std::make_shared<CHoverableArea>();
		hover->pos = area + pos.topLeft();
		hover->hoverText = spell->getNameTranslated();
		if(loaded.hasValue())
			hover->hoverText += " (" + loaded.toSpell()->getNameTranslated() + ")";
		if(const int limit = spell->getHeroOrder()->usesPerBattle)
		{
			MetaString left = MetaString::createFromTextID("vcmi.battleWindow.heroOrders.usesLeft");
			left.replaceNumber(limit - vstd::find_or(owner.getBattle()->battleGetMageState(side).orderUses, id, 0));
			hover->hoverText += " (" + left.toString(&GAME->translator()) + ")";
		}
		if(armed)
			hover->hoverText += " (" + LIBRARY->generaltexth->translate("vcmi.battleWindow.heroOrders.armed") + ")";
		if(!reason.empty())
			hover->hoverText += " - " + reason;
		hover->addUsedEvents(HOVER);
		hovers.push_back(hover);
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
