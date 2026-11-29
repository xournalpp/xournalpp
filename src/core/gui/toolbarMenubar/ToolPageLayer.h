/*
 * Xournal++
 *
 * Part of the customizable toolbars
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>  // for string
#include <vector>  // for vector

#include <gtk/gtk.h>                // for GtkWidget, GtkToolItem

#include "control/layer/LayerCtrlListener.h"  // for LayerCtrlListener
#include "model/Layer.h"                      // for Layer, Layer::Index
#include "util/raii/GObjectSPtr.h"            // for WidgetSPtr

#include "AbstractToolItem.h"  // for AbstractToolItem

class MainControl;
class IconNameHelper;
class LayerController;

class ToolPageLayer: public AbstractToolItem {
public:
    ToolPageLayer(std::string id, MainControl* ctrl, IconNameHelper iconNameHelper);
    ~ToolPageLayer() override;

public:
    std::string getToolDisplayName() const override;
    xoj::util::WidgetSPtr createItem(bool horizontal) override;

    GtkWidget* getNewToolIcon() const override;

    void updateLayerName(std::string_view name);  ///< Dispatches the name of the current layer to the instances

private:
    class Instance;
    void removeInstance(Instance* instance);
    LayerController* getCurrentLayerController() const;  ///< may return nullptr

    MainControl* ctrl = nullptr;
    std::string iconName;

    std::vector<Instance*> instances;
};
