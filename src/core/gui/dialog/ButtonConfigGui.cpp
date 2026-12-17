#include "ButtonConfigGui.h"

#include <memory>   // for allocator, allocator_trai...
#include <utility>  // for pair

#include <adwaita.h>
#include <gdk/gdk.h>      // for GdkRGBA
#include <gio/gio.h>      // for GListStore
#include <glib-object.h>  // for G_DECLARE_FINAL_TYPE

#include "control/DeviceListHelper.h"       // for InputDevice, getDeviceList
#include "control/settings/ButtonConfig.h"  // for ButtonConfig
#include "control/settings/Settings.h"      // for Settings
#include "gui/Builder.h"
#include "util/Color.h"  // for GdkRGBA_to_argb, rgb_to_G...
#include "util/i18n.h"   // for _
#include "util/raii/GObjectSPtr.h"

class GladeSearchpath;

constexpr auto UI_FILE = "settingsButtonConfig.ui";
constexpr auto UI_WIDGET_NAME = "mainRow";

namespace {

#define XOJ_TYPE_TOOL_ITEM (xoj_tool_item_get_type())
G_DECLARE_FINAL_TYPE(XojToolItem, xoj_tool_item, XOJ, TOOL_ITEM, GObject)

struct _XojToolItem {
    GObject parent_instance;
    gchar* iconName;
    gchar* label;
    ToolType action;
};

G_DEFINE_FINAL_TYPE(XojToolItem, xoj_tool_item, G_TYPE_OBJECT)

static void xoj_tool_item_finalize(GObject* obj) {
    auto* self = XOJ_TOOL_ITEM(obj);
    g_free(self->iconName);
    g_free(self->label);
    G_OBJECT_CLASS(xoj_tool_item_parent_class)->finalize(obj);
}

static void xoj_tool_item_class_init(XojToolItemClass* klass) {
    G_OBJECT_CLASS(klass)->finalize = xoj_tool_item_finalize;
}

static void xoj_tool_item_init(XojToolItem* self) {
    self->iconName = nullptr;
    self->label = nullptr;
    self->action = TOOL_NONE;
}

static xoj::util::GObjectSPtr<XojToolItem> xoj_tool_item_new(const char* iconName, const char* label, ToolType action) {
    auto* item = XOJ_TOOL_ITEM(g_object_new(XOJ_TYPE_TOOL_ITEM, nullptr));
    item->iconName = g_strdup(iconName);
    item->label = g_strdup(label);
    item->action = action;
    return xoj::util::GObjectSPtr<XojToolItem>(item, xoj::util::adopt);
}

static void setupToolListItem(GtkSignalListItemFactory*, GtkListItem* listItem, gpointer) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* icon = gtk_image_new();
    GtkWidget* label = gtk_label_new(nullptr);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_box_append(GTK_BOX(box), icon);
    gtk_box_append(GTK_BOX(box), label);
    gtk_list_item_set_child(listItem, box);
}

static void bindToolListItem(GtkSignalListItemFactory*, GtkListItem* listItem, gpointer) {
    auto* item = XOJ_TOOL_ITEM(gtk_list_item_get_item(listItem));
    GtkWidget* box = gtk_list_item_get_child(listItem);
    GtkWidget* icon = gtk_widget_get_first_child(box);
    GtkWidget* label = gtk_widget_get_next_sibling(icon);
    gtk_image_set_from_icon_name(GTK_IMAGE(icon), item->iconName);
    gtk_label_set_text(GTK_LABEL(label), item->label);
}

}  // namespace

ButtonConfigGui::ToolSizeIndexMap ButtonConfigGui::toolSizeIndexMap = {{0, TOOL_SIZE_NONE},  {1, TOOL_SIZE_VERY_FINE},
                                                                       {2, TOOL_SIZE_FINE},  {3, TOOL_SIZE_MEDIUM},
                                                                       {4, TOOL_SIZE_THICK}, {5, TOOL_SIZE_VERY_THICK}};

std::string ButtonConfigGui::toolSizeToLabel(ToolSize size) {
    switch (size) {
        case TOOL_SIZE_NONE:
            return _("Thickness - don't change");
        case TOOL_SIZE_VERY_FINE:
            return _("Very thin");
        case TOOL_SIZE_FINE:
            return _("Thin");
        case TOOL_SIZE_MEDIUM:
            return _("Medium");
        case TOOL_SIZE_THICK:
            return _("Thick");
        case TOOL_SIZE_VERY_THICK:
            return _("Very thick");
        default:
            return "";
    }
}

ButtonConfigGui::ButtonConfigGui(GladeSearchpath* gladeSearchPath, GtkWidget* group, Settings* settings,
                                 unsigned int button, bool withDevice, const char* title):
        settings(settings), button(button), withDevice(withDevice), iconNameHelper(settings) {
    Builder builder(gladeSearchPath, UI_FILE);

    this->cbDevice = builder.get("cbDevice");
    this->cbDisableDrawing = builder.get("cbDisableDrawing");
    this->imgTool = builder.get("imgTool");
    this->mainRow = builder.get(UI_WIDGET_NAME);

    if (withDevice) {
        xoj::util::GObjectSPtr<GtkStringList> devModel(gtk_string_list_new(nullptr), xoj::util::adopt);
        gtk_string_list_append(devModel.get(), _("No device"));

        this->deviceList = DeviceListHelper::getDeviceList(this->settings, true);
        for (InputDevice const& dev: this->deviceList) {
            std::string txt = dev.getName() + " (" + dev.getType() + ")";
            gtk_string_list_append(devModel.get(), txt.c_str());
        }
        adw_combo_row_set_model(ADW_COMBO_ROW(this->cbDevice), G_LIST_MODEL(devModel.get()));
    }

    xoj::util::GObjectSPtr<GListStore> typeModel(g_list_store_new(XOJ_TYPE_TOOL_ITEM), xoj::util::adopt);

    auto addTypeCB = [&](const char* icon, const char* name, ToolType action) {
        auto item = xoj_tool_item_new(iconNameHelper.iconName(icon).c_str(), name, action);
        g_list_store_append(typeModel.get(), item.get());
    };

    addTypeCB("transparent", _("Tool - don't change"), TOOL_NONE);
    addTypeCB("tool-pencil", _("Pen"), TOOL_PEN);
    addTypeCB("tool-eraser", _("Eraser"), TOOL_ERASER);
    addTypeCB("tool-highlighter", _("Highlighter"), TOOL_HIGHLIGHTER);
    addTypeCB("tool-text", _("Text"), TOOL_TEXT);
    addTypeCB("tool-image", _("Insert image"), TOOL_IMAGE);
    addTypeCB("laser-pointer", _("Laser Pointer - Pen"), TOOL_LASER_POINTER_PEN);
    addTypeCB("laser-pointer", _("Laser Pointer - Highlighter"), TOOL_LASER_POINTER_HIGHLIGHTER);
    addTypeCB("vertical-space", _("Vertical space"), TOOL_VERTICAL_SPACE);
    addTypeCB("select-lasso", _("Select region"), TOOL_SELECT_REGION);
    addTypeCB("select-rect", _("Select rectangle"), TOOL_SELECT_RECT);
    addTypeCB("select-multilayer-lasso", _("Select multi layer region"), TOOL_SELECT_MULTILAYER_REGION);
    addTypeCB("select-multilayer-rect", _("Select multi layer rect"), TOOL_SELECT_MULTILAYER_RECT);
    addTypeCB("hand", _("Hand"), TOOL_HAND);
    addTypeCB("select-pdf-text-ht", _("Select Text from pdf"), TOOL_SELECT_PDF_TEXT_LINEAR);
    addTypeCB("select-pdf-text-area", _("Select Area Text from pdf"), TOOL_SELECT_PDF_TEXT_RECT);
    addTypeCB("combo-selection", _("Smart Select"), TOOL_SMART_SELECT);

    this->cbTool = builder.get("cbTool");
    xoj::util::GObjectSPtr<GtkListItemFactory> factory(gtk_signal_list_item_factory_new(), xoj::util::adopt);
    g_signal_connect(factory.get(), "setup", G_CALLBACK(setupToolListItem), nullptr);
    g_signal_connect(factory.get(), "bind", G_CALLBACK(bindToolListItem), nullptr);
    adw_combo_row_set_factory(ADW_COMBO_ROW(this->cbTool), factory.get());
    adw_combo_row_set_model(ADW_COMBO_ROW(this->cbTool), G_LIST_MODEL(typeModel.get()));
    g_signal_connect(cbTool, "notify::selected", G_CALLBACK(&cbSelectCallback), this);

    this->cbThickness = builder.get("cbThickness");
    {
        xoj::util::GObjectSPtr<GtkStringList> thicknessModel(gtk_string_list_new(nullptr), xoj::util::adopt);
        for (auto const& size: toolSizeIndexMap) {
            gtk_string_list_append(thicknessModel.get(), toolSizeToLabel(size.second).c_str());
        }
        adw_combo_row_set_model(ADW_COMBO_ROW(cbThickness), G_LIST_MODEL(thicknessModel.get()));
    }
    adw_combo_row_set_selected(ADW_COMBO_ROW(cbThickness), 0);

    this->colorButton = builder.get("colorButton");

    this->cbColor = builder.get("cbColor");
    {
        xoj::util::GObjectSPtr<GtkStringList> colorModel(gtk_string_list_new(nullptr), xoj::util::adopt);
        // 0: don't change
        gtk_string_list_append(colorModel.get(), _("Color - don't change"));
        // 1: custom color
        gtk_string_list_append(colorModel.get(), _("Custom color"));
        adw_combo_row_set_model(ADW_COMBO_ROW(this->cbColor), G_LIST_MODEL(colorModel.get()));
    }
    adw_combo_row_set_selected(ADW_COMBO_ROW(this->cbColor), 0);
    g_signal_connect(cbColor, "notify::selected", G_CALLBACK(&cbColorCallback), this);

    this->cbDrawingType = builder.get("cbDrawingType");
    {
        xoj::util::GObjectSPtr<GtkStringList> drawingModel(gtk_string_list_new(nullptr), xoj::util::adopt);
        // DRAWING_TYPE_DONT_CHANGE
        gtk_string_list_append(drawingModel.get(), _("Drawing Type - don't change"));
        // DRAWING_TYPE_DEFAULT
        gtk_string_list_append(drawingModel.get(), _("Normal drawing"));
        // DRAWING_TYPE_RULER
        gtk_string_list_append(drawingModel.get(), _("Draw Line"));
        // DRAWING_TYPE_RECTANGLE
        gtk_string_list_append(drawingModel.get(), _("Draw Rectangle"));
        // DRAWING_TYPE_ELLIPSE
        gtk_string_list_append(drawingModel.get(), _("Draw Ellipse"));
        // DRAWING_TYPE_ARROW
        gtk_string_list_append(drawingModel.get(), _("Draw Arrow"));
        // DRAWING_TYPE_DOUBLE_ARROW
        gtk_string_list_append(drawingModel.get(), _("Draw Double Arrow"));
        // DRAWING_TYPE_COORDINATE_SYSTEM
        gtk_string_list_append(drawingModel.get(), _("Draw Coordinate System"));
        // DRAWING_TYPE_STROKE_RECOGNIZER
        gtk_string_list_append(drawingModel.get(), _("Shape Recognizer"));
        // DRAWING_TYPE_SPLINE
        gtk_string_list_append(drawingModel.get(), _("Draw Spline"));
        adw_combo_row_set_model(ADW_COMBO_ROW(this->cbDrawingType), G_LIST_MODEL(drawingModel.get()));
    }

    // Values in .ui file!
    this->cbEraserType = builder.get("cbEraserType");

    // Possible values are defined in the .ui file
    this->cbStrokeType = builder.get("cbStrokeType");

    // Layout: single configurations (default tool, touch) list their rows directly in the group. Buttons are
    // collapsed in an expander row whose subtitle summarizes the chosen tool.
    auto* prefGroup = ADW_PREFERENCES_GROUP(group);
    const bool inlineRows = title == nullptr;
    GtkWidget* rows[] = {cbDevice, cbDisableDrawing, cbTool,       cbThickness,
                         cbColor,  cbDrawingType,    cbEraserType, cbStrokeType};
    if (inlineRows) {
        for (GtkWidget* row: rows) {
            if (!withDevice && (row == cbDevice || row == cbDisableDrawing)) {
                continue;
            }
            adw_preferences_group_add(prefGroup, row);
        }
        this->mainRow = nullptr;  // not part of the layout; destroyed together with the builder
        this->imgTool = nullptr;
    } else {
        auto* expander = ADW_EXPANDER_ROW(mainRow);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(mainRow), title);
        for (GtkWidget* row: rows) {
            if (!withDevice && (row == cbDevice || row == cbDisableDrawing)) {
                continue;
            }
            adw_expander_row_add_row(expander, row);
        }
        adw_preferences_group_add(prefGroup, mainRow);
    }

    if (!withDevice) {  // Not added to the layout: destroyed together with the builder
        this->cbDevice = nullptr;
        this->cbDisableDrawing = nullptr;
    }

    loadSettings();
}

void ButtonConfigGui::loadSettings() {
    ButtonConfig* cfg = settings->getButtonConfig(button);

    GListModel* model = adw_combo_row_get_model(ADW_COMBO_ROW(cbTool));
    guint nItems = model ? g_list_model_get_n_items(model) : 0;

    adw_combo_row_set_selected(ADW_COMBO_ROW(cbTool), 0);
    for (guint i = 0; i < nItems; ++i) {
        xoj::util::GObjectSPtr<XojToolItem> item(XOJ_TOOL_ITEM(g_list_model_get_item(model, i)), xoj::util::adopt);
        if (item->action == cfg->action) {
            adw_combo_row_set_selected(ADW_COMBO_ROW(cbTool), i);
            break;
        }
    }

    // select thickness in dropdown
    adw_combo_row_set_selected(ADW_COMBO_ROW(cbThickness), 0);
    for (auto const& size: toolSizeIndexMap) {
        if (size.second == cfg->size) {
            adw_combo_row_set_selected(ADW_COMBO_ROW(cbThickness), static_cast<guint>(size.first));
        }
    }

    GdkRGBA color = Util::rgb_to_GdkRGBA(cfg->color.value_or(Colors::black));
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(colorButton), &color);

    adw_combo_row_set_selected(ADW_COMBO_ROW(cbColor), cfg->color.has_value() ? 1 : 0);

    adw_combo_row_set_selected(ADW_COMBO_ROW(this->cbDrawingType), static_cast<guint>(cfg->drawingType));

    if (cfg->eraserMode == ERASER_TYPE_DEFAULT) {
        adw_combo_row_set_selected(ADW_COMBO_ROW(cbEraserType), 1);
    } else if (cfg->eraserMode == ERASER_TYPE_WHITEOUT) {
        adw_combo_row_set_selected(ADW_COMBO_ROW(cbEraserType), 2);
    } else if (cfg->eraserMode == ERASER_TYPE_DELETE_STROKE) {
        adw_combo_row_set_selected(ADW_COMBO_ROW(cbEraserType), 3);
    } else {
        adw_combo_row_set_selected(ADW_COMBO_ROW(cbEraserType), 0);
    }

    adw_combo_row_set_selected(ADW_COMBO_ROW(cbStrokeType), static_cast<guint>(cfg->strokeType));

    if (withDevice) {
        adw_combo_row_set_selected(ADW_COMBO_ROW(cbDevice), 0);

        guint i = 1;
        for (InputDevice const& dev: this->deviceList) {
            if (cfg->device == dev.getName()) {
                adw_combo_row_set_selected(ADW_COMBO_ROW(cbDevice), i);
                break;
            }

            ++i;
        }

        adw_switch_row_set_active(ADW_SWITCH_ROW(cbDisableDrawing), cfg->disableDrawing);
    }

    enableDisableTools();
}

void ButtonConfigGui::saveSettings() {
    auto* item = XOJ_TOOL_ITEM(adw_combo_row_get_selected_item(ADW_COMBO_ROW(cbTool)));
    ToolType action = item ? item->action : TOOL_NONE;

    ButtonConfig* cfg = settings->getButtonConfig(button);
    cfg->action = action;

    int thickness = static_cast<int>(adw_combo_row_get_selected(ADW_COMBO_ROW(cbThickness)));
    if (toolSizeIndexMap.count(thickness) == 0) {
        cfg->size = TOOL_SIZE_NONE;
    } else {
        cfg->size = toolSizeIndexMap[thickness];
    }

    if (adw_combo_row_get_selected(ADW_COMBO_ROW(cbColor)) != 1) {
        cfg->color = std::nullopt;
    } else {
        const GdkRGBA* color = gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(colorButton));
        cfg->color = color ? Util::GdkRGBA_to_argb(*color) : Colors::black;
    }

    cfg->drawingType = static_cast<DrawingType>(adw_combo_row_get_selected(ADW_COMBO_ROW(this->cbDrawingType)));

    guint eraserMode = adw_combo_row_get_selected(ADW_COMBO_ROW(this->cbEraserType));

    if (eraserMode == 1) {
        cfg->eraserMode = ERASER_TYPE_DEFAULT;
    } else if (eraserMode == 2) {
        cfg->eraserMode = ERASER_TYPE_WHITEOUT;
    } else if (eraserMode == 3) {
        cfg->eraserMode = ERASER_TYPE_DELETE_STROKE;
    } else {
        cfg->eraserMode = ERASER_TYPE_NONE;
    }

    cfg->strokeType = static_cast<StrokeType>(adw_combo_row_get_selected(ADW_COMBO_ROW(this->cbStrokeType)));

    if (this->withDevice) {
        guint selectedDev = adw_combo_row_get_selected(ADW_COMBO_ROW(cbDevice));
        cfg->device = (selectedDev == 0 || selectedDev == GTK_INVALID_LIST_POSITION ||
                       selectedDev - 1 >= this->deviceList.size()) ?
                              "" :
                              this->deviceList[selectedDev - 1].getName();
        cfg->disableDrawing = adw_switch_row_get_active(ADW_SWITCH_ROW(cbDisableDrawing));
    }

    settings->customSettingsChanged();
}

void ButtonConfigGui::cbSelectCallback(GObject*, GParamSpec*, ButtonConfigGui* gui) { gui->enableDisableTools(); }

void ButtonConfigGui::cbColorCallback(GObject*, GParamSpec*, ButtonConfigGui* gui) { gui->enableDisableTools(); }

void ButtonConfigGui::enableDisableTools() {
    auto* item = XOJ_TOOL_ITEM(adw_combo_row_get_selected_item(ADW_COMBO_ROW(cbTool)));
    if (!item) {
        return;
    }
    ToolType action = item->action;

    gtk_widget_set_visible(cbThickness, action != TOOL_NONE && xoj::tool::hasCapability(action, TOOL_CAP_SIZE));
    bool hasColor = action != TOOL_NONE && xoj::tool::hasCapability(action, TOOL_CAP_COLOR);
    gtk_widget_set_visible(cbColor, hasColor);
    gtk_widget_set_visible(colorButton, adw_combo_row_get_selected(ADW_COMBO_ROW(cbColor)) == 1);
    gtk_widget_set_visible(cbDrawingType, action != TOOL_NONE && xoj::tool::hasCapability(action, TOOL_CAP_RECTANGLE));
    gtk_widget_set_visible(cbEraserType, action == TOOL_ERASER);
    gtk_widget_set_visible(cbStrokeType, action == TOOL_PEN);

    // Summarize the choice in the collapsed expander row
    if (mainRow) {
        adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(mainRow), item->label);
        // TOOL_NONE has a transparent icon: the titles of all rows stay aligned
        gtk_image_set_from_icon_name(GTK_IMAGE(imgTool), item->iconName);
    }
}
