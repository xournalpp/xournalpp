#include "SidebarIndexPage.h"

#include <utility>
#include <vector>

#include <gio/gio.h>      // for GListStore, GListModel
#include <glib-object.h>  // for G_DEFINE_TYPE, g_object_unref
#include <pango/pango.h>  // for pango_attr_list_insert

#include "control/Control.h"        // for Control
#include "control/ScrollHandler.h"  // for ScrollHandler
#include "model/Document.h"         // for Document
#include "model/LinkDestination.h"  // for TocEntry, LinkDestination
#include "util/i18n.h"              // for _
#include "util/raii/PangoSPtr.h"    // for PangoAttrListSPtr

namespace {

struct TocNodeData {
    std::string title;
    std::string pageNumber;
    LinkDestination dest;
    bool expand = false;
};

struct _XojTocNode {
    GObject parent_instance;
    TocNodeData* data;
    GListStore* children;
};

struct _XojTocNodeClass {
    GObjectClass parent_class;
};

using XojTocNode = _XojTocNode;
using XojTocNodeClass = _XojTocNodeClass;

G_DEFINE_TYPE(XojTocNode, xoj_toc_node, G_TYPE_OBJECT)

void xoj_toc_node_finalize(GObject* object) {
    auto* self = reinterpret_cast<XojTocNode*>(object);
    delete self->data;
    self->data = nullptr;
    g_clear_object(&self->children);
    G_OBJECT_CLASS(xoj_toc_node_parent_class)->finalize(object);
}

void xoj_toc_node_init(XojTocNode* self) {
    self->data = nullptr;
    self->children = nullptr;
}

void xoj_toc_node_class_init(XojTocNodeClass* klass) {
    GObjectClass* objectClass = G_OBJECT_CLASS(klass);
    objectClass->finalize = xoj_toc_node_finalize;
}

auto buildStore(const std::vector<TocEntry>& entries, int& totalCount) -> GListStore* {
    GListStore* store = g_list_store_new(xoj_toc_node_get_type());
    for (const auto& entry: entries) {
        auto* node = static_cast<XojTocNode*>(g_object_new(xoj_toc_node_get_type(), nullptr));
        node->data = new TocNodeData{entry.title, entry.pageNumber, entry.dest, entry.dest.getExpand()};
        totalCount++;
        if (!entry.children.empty()) {
            node->children = buildStore(entry.children, totalCount);
        }
        g_list_store_append(store, node);
        g_object_unref(node);
    }
    return store;
}

auto createChildModel(gpointer item, gpointer /*userData*/) -> GListModel* {
    auto* node = reinterpret_cast<XojTocNode*>(item);
    if (node && node->children && g_list_model_get_n_items(G_LIST_MODEL(node->children)) > 0) {
        return G_LIST_MODEL(g_object_ref(node->children));
    }
    return nullptr;
}

void setupListItemCb(GtkSignalListItemFactory* /*factory*/, GtkListItem* listItem, gpointer /*userData*/) {
    GtkWidget* expander = gtk_tree_expander_new();
    GtkWidget* rowBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);

    GtkWidget* titleLabel = gtk_label_new(nullptr);
    gtk_label_set_ellipsize(GTK_LABEL(titleLabel), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(titleLabel), 0.0f);
    gtk_widget_set_hexpand(titleLabel, true);

    GtkWidget* pageLabel = gtk_label_new(nullptr);
    gtk_widget_add_css_class(pageLabel, "dim-label");
    xoj::util::PangoAttrListSPtr attrs(pango_attr_list_new(), xoj::util::adopt);
    pango_attr_list_insert(attrs.get(), pango_attr_style_new(PANGO_STYLE_ITALIC));
    gtk_label_set_attributes(GTK_LABEL(pageLabel), attrs.get());

    gtk_box_append(GTK_BOX(rowBox), titleLabel);
    gtk_box_append(GTK_BOX(rowBox), pageLabel);

    gtk_tree_expander_set_child(GTK_TREE_EXPANDER(expander), rowBox);
    gtk_list_item_set_child(listItem, expander);
}

void bindListItemCb(GtkSignalListItemFactory* /*factory*/, GtkListItem* listItem, gpointer /*userData*/) {
    auto* row = GTK_TREE_LIST_ROW(gtk_list_item_get_item(listItem));
    auto* expander = GTK_TREE_EXPANDER(gtk_list_item_get_child(listItem));
    gtk_tree_expander_set_list_row(expander, row);

    GtkWidget* rowBox = gtk_tree_expander_get_child(expander);
    GtkWidget* titleLabel = gtk_widget_get_first_child(rowBox);
    GtkWidget* pageLabel = gtk_widget_get_next_sibling(titleLabel);

    auto* node = reinterpret_cast<XojTocNode*>(gtk_tree_list_row_get_item(row));
    if (node && node->data) {
        gtk_label_set_text(GTK_LABEL(titleLabel), node->data->title.c_str());
        gtk_label_set_text(GTK_LABEL(pageLabel), node->data->pageNumber.c_str());
    } else {
        gtk_label_set_text(GTK_LABEL(titleLabel), "");
        gtk_label_set_text(GTK_LABEL(pageLabel), "");
    }
    g_clear_object(&node);
}

void unbindListItemCb(GtkSignalListItemFactory* /*factory*/, GtkListItem* listItem, gpointer /*userData*/) {
    auto* expander = GTK_TREE_EXPANDER(gtk_list_item_get_child(listItem));
    gtk_tree_expander_set_list_row(expander, nullptr);
}

}  // namespace

SidebarIndexPage::SidebarIndexPage(Control* control):
        AbstractSidebarPage(control), iconNameHelper(control->getSettings()) {
    GtkListItemFactory* factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(setupListItemCb), nullptr);
    g_signal_connect(factory, "bind", G_CALLBACK(bindListItemCb), nullptr);
    g_signal_connect(factory, "unbind", G_CALLBACK(unbindListItemCb), nullptr);

    this->listViewBookmarks.reset(gtk_list_view_new(nullptr, factory), xoj::util::adopt);
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(this->listViewBookmarks.get()), FALSE);
    gtk_widget_add_css_class(this->listViewBookmarks.get(), "navigation-sidebar");

    this->scrollBookmarks.reset(gtk_scrolled_window_new(), xoj::util::adopt);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(this->scrollBookmarks.get()), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(this->scrollBookmarks.get()), this->listViewBookmarks.get());

    registerListener(control);
}

SidebarIndexPage::~SidebarIndexPage() { clearModel(); }

void SidebarIndexPage::clearModel() {
    if (this->selectionModel && this->selectHandler != 0) {
        g_signal_handler_disconnect(this->selectionModel.get(), this->selectHandler);
        this->selectHandler = 0;
    }
    if (this->listViewBookmarks) {
        gtk_list_view_set_model(GTK_LIST_VIEW(this->listViewBookmarks.get()), nullptr);
    }
    this->selectionModel.reset();
    this->treeModel.reset();
    this->hasContents = false;
}

void SidebarIndexPage::enableSidebar() {}

void SidebarIndexPage::disableSidebar() {
    // Nothing to do at the moment
}

void SidebarIndexPage::onSelectionChanged(GObject* selection, GParamSpec* /*pspec*/, SidebarIndexPage* sidebar) {
    auto* row = GTK_TREE_LIST_ROW(gtk_single_selection_get_selected_item(GTK_SINGLE_SELECTION(selection)));
    if (!row) {
        return;
    }

    auto* node = reinterpret_cast<XojTocNode*>(gtk_tree_list_row_get_item(row));
    if (node && node->data) {
        sidebar->control->getScrollHandler()->scrollToLinkDest(node->data->dest);
    }
    g_clear_object(&node);
}

auto SidebarIndexPage::getName() -> std::string { return _("Contents"); }

auto SidebarIndexPage::getIconName() -> std::string { return this->iconNameHelper.iconName("sidebar-index"); }

auto SidebarIndexPage::hasData() -> bool { return this->hasContents; }

auto SidebarIndexPage::getWidget() -> GtkWidget* { return this->scrollBookmarks.get(); }

void SidebarIndexPage::selectPageNr(size_t /*page*/, size_t pdfPage) {
    if (!this->treeModel || !this->selectionModel) {
        return;
    }

    // Check if a bookmark for this PDF page is already selected
    if (auto* currentRow = GTK_TREE_LIST_ROW(gtk_single_selection_get_selected_item(this->selectionModel.get()))) {
        auto* node = reinterpret_cast<XojTocNode*>(gtk_tree_list_row_get_item(currentRow));
        const bool alreadySelected = node && node->data && node->data->dest.getPdfPage() == pdfPage;
        g_clear_object(&node);
        if (alreadySelected) {
            return;
        }
    }

    const guint nItems = g_list_model_get_n_items(G_LIST_MODEL(this->treeModel.get()));
    for (guint i = 0; i < nItems; ++i) {
        GtkTreeListRow* row = gtk_tree_list_model_get_row(this->treeModel.get(), i);
        if (!row) {
            continue;
        }
        auto* node = reinterpret_cast<XojTocNode*>(gtk_tree_list_row_get_item(row));
        const bool matches = node && node->data && node->data->dest.getPdfPage() == pdfPage;
        g_clear_object(&node);
        g_object_unref(row);

        if (matches) {
            if (this->selectHandler != 0) {
                g_signal_handler_block(this->selectionModel.get(), this->selectHandler);
            }
            gtk_single_selection_set_selected(this->selectionModel.get(), i);
            if (this->selectHandler != 0) {
                g_signal_handler_unblock(this->selectionModel.get(), this->selectHandler);
            }
            return;
        }
    }
}

void SidebarIndexPage::documentChanged(DocumentChangeType type) {
    if (type == DOCUMENT_CHANGE_CLEARED) {
        clearModel();
    } else if (type == DOCUMENT_CHANGE_PDF_BOOKMARKS || type == DOCUMENT_CHANGE_COMPLETE) {
        clearModel();

        Document* doc = this->control->getDocument();
        int totalCount = 0;
        GListStore* rootStore = nullptr;

        doc->lock_shared();
        const auto& contents = doc->getContents();
        if (!contents.empty()) {
            rootStore = buildStore(contents, totalCount);
        }
        doc->unlock_shared();

        if (!rootStore || totalCount == 0) {
            g_clear_object(&rootStore);
            this->hasContents = false;
            return;
        }

        // gtk_tree_list_model_new takes ownership of rootStore
        this->treeModel.reset(
                gtk_tree_list_model_new(G_LIST_MODEL(rootStore), FALSE, FALSE, createChildModel, nullptr, nullptr),
                xoj::util::adopt);

        // Expand entries marked as open by the PDF outline
        for (guint pos = 0; pos < g_list_model_get_n_items(G_LIST_MODEL(this->treeModel.get())); ++pos) {
            GtkTreeListRow* row = gtk_tree_list_model_get_row(this->treeModel.get(), pos);
            if (!row) {
                continue;
            }
            auto* node = reinterpret_cast<XojTocNode*>(gtk_tree_list_row_get_item(row));
            if (node && node->data && node->data->expand && gtk_tree_list_row_is_expandable(row)) {
                gtk_tree_list_row_set_expanded(row, TRUE);
            }
            g_clear_object(&node);
            g_object_unref(row);
        }

        // gtk_single_selection_new takes ownership of its model argument, so ref treeModel
        this->selectionModel.reset(gtk_single_selection_new(G_LIST_MODEL(g_object_ref(this->treeModel.get()))),
                                   xoj::util::adopt);
        gtk_single_selection_set_autoselect(this->selectionModel.get(), FALSE);
        gtk_single_selection_set_can_unselect(this->selectionModel.get(), TRUE);

        this->selectHandler = g_signal_connect(this->selectionModel.get(), "notify::selected-item",
                                               G_CALLBACK(onSelectionChanged), this);

        gtk_list_view_set_model(GTK_LIST_VIEW(this->listViewBookmarks.get()),
                                GTK_SELECTION_MODEL(this->selectionModel.get()));

        this->hasContents = true;
    }
}

void SidebarIndexPage::layout() {}
