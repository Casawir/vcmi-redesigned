/*
 * HeroOrdersPanel.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "../gui/CIntObject.h"

class CFilledTexture;
class TransparentFilledRectangle;
class LRClickableArea;
class CHoverableArea;
class CPicture;
class CLabel;
class GraphicalPrimitiveCanvas;
class BattleInterface;

/// Zeal of the hero and a button for every order the hero can give
class HeroOrdersPanel : public CIntObject
{
	std::shared_ptr<CFilledTexture> background;
	std::shared_ptr<TransparentFilledRectangle> frame;
	std::vector<std::shared_ptr<CLabel>> labels;
	std::vector<std::shared_ptr<CPicture>> icons;
	std::vector<std::shared_ptr<GraphicalPrimitiveCanvas>> bevels;
	std::vector<std::shared_ptr<TransparentFilledRectangle>> cornerBoxes; ///< behind the cost and the loaded spell
	std::vector<std::shared_ptr<TransparentFilledRectangle>> armedFrames; ///< around an order whose spell waits to be used
	std::vector<std::shared_ptr<CHoverableArea>> hovers;
	std::vector<std::shared_ptr<LRClickableArea>> buttons;

	BattleInterface & owner;
	std::optional<bool> builtAsColumn;

public:
	static constexpr int COLUMN_WIDTH = 60;

	explicit HeroOrdersPanel(BattleInterface & owner);

	/// Builds the panel for the hero of the current player, as a column or as a row. An empty panel has no size
	void create(bool column);
	/// False until the panel is built, and when it was built in the other layout
	bool isBuiltAs(bool column) const;

	void show(Canvas & to) override;
};
