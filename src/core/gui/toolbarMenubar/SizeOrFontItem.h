/*
 * Xournal++
 *
 * The tool-size buttons, swapped in place for a font control while the Text tool is active or a text is edited
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>  // for unique_ptr
#include <string>  // for string
#include <vector>  // for vector

#include <gio/gio.h>  // for GAction

#include "control/actions/ActionRef.h"
#include "gui/toolbarMenubar/AbstractToolItem.h"

class ActionDatabase;

namespace xoj::font {
/// Steps the size of the font held by `fontAction` (Action::FONT) to the next common size up or down.
void stepSize(GAction* fontAction, int direction);
/// A text box is being edited (also from Smart Select, which stays the active tool): show the font control.
void setTextEditing(bool editing);
}  // namespace xoj::font

class SizeOrFontItem: public AbstractToolItem {
public:
    /// sizes: the tool-size buttons, in order. font: the font button shown with the Text tool.
    SizeOrFontItem(std::string id, ActionDatabase& db, std::vector<std::unique_ptr<AbstractToolItem>> sizes,
                   std::unique_ptr<AbstractToolItem> font);
    ~SizeOrFontItem() override;

    std::string getToolDisplayName() const override;
    GtkWidget* getNewToolIcon() const override;
    xoj::util::WidgetSPtr createItem(bool horizontal) override;

private:
    std::vector<std::unique_ptr<AbstractToolItem>> sizes;
    std::unique_ptr<AbstractToolItem> font;
    ActionRef selectTool;
    ActionRef fontAction;
};
