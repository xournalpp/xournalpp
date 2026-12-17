#include "LayerController.h"

#include <memory>   // for __shared_ptr_access, make...
#include <mutex>    // for unique_lock
#include <utility>  // for move
#include <vector>   // for vector

#include "control/Control.h"                 // for Control
#include "control/actions/ActionDatabase.h"  // for ActionDatabase
#include "gui/MainWindow.h"                  // for MainWindow
#include "gui/XournalView.h"                 // for XournalView
#include "model/Document.h"                  // for Document
#include "model/XojPage.h"                   // for XojPage
#include "undo/InsertLayerUndoAction.h"      // for InsertLayerUndoAction
#include "undo/MergeLayerDownUndoAction.h"   // for MergeLayerDownUndoAction
#include "undo/MoveLayerUndoAction.h"        // for MoveLayerUndoAction
#include "undo/RemoveLayerUndoAction.h"      // for RemoveLayerUndoAction
#include "undo/UndoAction.h"                 // for UndoActionPtr, UndoAction
#include "undo/UndoRedoHandler.h"            // for UndoRedoHandler
#include "util/Util.h"                       // for npos
#include "util/i18n.h"                       // for FS, _F

#include "LayerCtrlListener.h"  // for LayerCtrlListener

LayerController::LayerController(Control* control): control(control), selectedPage(npos) {}

void LayerController::documentChanged(DocumentChangeType type) {
    if (type == DOCUMENT_CHANGE_CLEARED || type == DOCUMENT_CHANGE_COMPLETE) {
        fireRebuildLayerMenu();
    }
}

void LayerController::pageSelected(size_t page) {
    if (selectedPage == page) {
        return;
    }
    selectedPage = page;

    fireRebuildLayerMenu();
}

void LayerController::insertLayer(PageRef page, Layer* layer, Layer::Index layerPos) {
    xoj_assert(layer);
    bool empty = layer->getElements().empty();
    control->getDocument()->lock();
    page->insertLayer(layer, layerPos);
    auto id = empty ? npos : control->getDocument()->indexOf(page);
    control->getDocument()->unlock();
    fireRebuildLayerMenu();
    if (!empty) {
        // Rerender the page
        control->getWindow()->getXournal()->layerChanged(id);
    }
}

void LayerController::removeLayer(PageRef page, Layer* layer) {
    control->getDocument()->lock();
    bool empty = layer->getElements().empty();
    page->removeLayer(layer);
    auto id = empty ? npos : control->getDocument()->indexOf(page);
    control->getDocument()->unlock();
    fireRebuildLayerMenu();
    if (!empty) {
        // Rerender the page
        control->getWindow()->getXournal()->layerChanged(id);
    }
}

void LayerController::moveLayer(PageRef page, Layer* layer, Layer::Index newPos) {
    control->getDocument()->lock();
    page->removeLayer(layer);
    page->insertLayer(layer, newPos);
    auto id = control->getDocument()->indexOf(page);
    control->getDocument()->unlock();
    fireRebuildLayerMenu();
    // Rerender the page
    control->getWindow()->getXournal()->layerChanged(id);
}

void LayerController::mergeLayers(PageRef page, Layer* bottomLayer, Layer* topLayer) {
    control->getDocument()->lock();
    page->removeLayer(topLayer);

    for (auto&& elem: topLayer->clearNoFree()) {
        bottomLayer->addElement(std::move(elem));
    }
    auto id = control->getDocument()->indexOf(page);
    control->getDocument()->unlock();

    fireRebuildLayerMenu();
    control->getWindow()->getXournal()->layerChanged(id);  // Rerender the page
}

void LayerController::moveElementsFromLayerToFreeLayer(PageRef page, Layer* layer,
                                                       const std::vector<const Element*>& elts, Layer* freeLayer,
                                                       Layer::Index newLayerId) {
    control->getDocument()->lock();

    for (const Element* elem: elts) {
        freeLayer->addElement(layer->removeElement(elem).e);
    }

    // add the upper layer back at its old pos
    page->insertLayer(freeLayer, newLayerId);
    auto id = control->getDocument()->indexOf(page);
    control->getDocument()->unlock();

    fireRebuildLayerMenu();
    control->getWindow()->getXournal()->layerChanged(id);  // Rerender the page
}


void LayerController::addListener(LayerCtrlListener* listener) { this->listener.push_back(listener); }

void LayerController::removeListener(LayerCtrlListener* listener) { this->listener.remove(listener); }

void LayerController::updateActions() {
    auto layer = getCurrentLayerId();
    auto maxLayer = getLayerCount();

    auto* actionDB = control->getActionDatabase();

    actionDB->enableAction(Action::LAYER_DELETE, layer > 0);
    actionDB->enableAction(Action::LAYER_MERGE_DOWN, layer > 1);
    actionDB->enableAction(Action::LAYER_MOVE_UP, layer < maxLayer);
    actionDB->enableAction(Action::LAYER_MOVE_DOWN, layer > 1);
    actionDB->enableAction(Action::MOVE_SELECTION_LAYER_UP, layer < maxLayer);
    actionDB->enableAction(Action::MOVE_SELECTION_LAYER_DOWN, layer > 1);
    actionDB->enableAction(Action::LAYER_GOTO_NEXT, layer < maxLayer);
    actionDB->enableAction(Action::LAYER_GOTO_PREVIOUS, layer > 0);
    actionDB->enableAction(Action::LAYER_GOTO_TOP, layer < maxLayer);

    actionDB->setActionState(Action::LAYER_ACTIVE, layer);
}

void LayerController::fireRebuildLayerMenu() {
    for (LayerCtrlListener* l: this->listener) { l->rebuildLayerMenu(); }
    updateActions();
}

void LayerController::fireLayerVisibilityChanged() {
    for (LayerCtrlListener* l: this->listener) { l->layerVisibilityChanged(); }

    // Rerenders the page - Todo: make this another listener
    if (auto* win = control->getWindow()) {
        win->getXournal()->layerChanged(selectedPage);
    }
}

void LayerController::fireSelectedLayerChanged() {
    for (LayerCtrlListener* l: this->listener) {
        l->updateSelectedLayer();
    }
    updateActions();
}

/**
 * Show all layer on the current page
 */
void LayerController::showAllLayer() { showOrHideAllLayer(true); }

/**
 * Hide all layer on the current page
 */
void LayerController::hideAllLayer() { showOrHideAllLayer(false); }

/**
 * Show / Hide all layer on the current page
 */
void LayerController::showOrHideAllLayer(bool show) {
    {
        auto lock = std::unique_lock(*control->getDocument());
        PageRef page = getCurrentPage();
        if (!page) {
            return;
        }
        for (Layer::Index i = 1; i <= page->getLayerCount(); i++) {
            page->setLayerVisible(i, show);
        }
    }

    fireLayerVisibilityChanged();
}

void LayerController::addNewLayer(bool belowCurrentLayer) {
    control->clearSelectionEndText();

    auto lock = std::unique_lock(*control->getDocument());
    PageRef p = getCurrentPage();
    if (!p) {
        return;
    }

    auto* l = new Layer();
    xoj_assert(p->getSelectedLayerId() > 0);
    auto layerPos = belowCurrentLayer ? p->getSelectedLayerId() - 1 : p->getSelectedLayerId();
    p->insertLayer(l, layerPos);
    lock.unlock();

    control->getUndoRedoHandler()->addUndoAction(std::make_unique<InsertLayerUndoAction>(this, p, l, layerPos));

    fireRebuildLayerMenu();
    // Repaint is not needed here - the new layer is empty
}

void LayerController::deleteCurrentLayer() {
    control->clearSelectionEndText();

    auto lock = std::unique_lock(*control->getDocument());
    PageRef p = getCurrentPage();
    auto pId = selectedPage;
    if (!p) {
        return;
    }

    auto lId = p->getSelectedLayerId();
    if (lId == 0) {
        return;
    }
    Layer* l = p->getSelectedLayer();

    p->removeLayer(l);
    lock.unlock();

    MainWindow* win = control->getWindow();
    if (win) {
        win->getXournal()->layerChanged(pId);
    }

    control->getUndoRedoHandler()->addUndoAction(std::make_unique<RemoveLayerUndoAction>(this, p, l, lId - 1));

    fireRebuildLayerMenu();
}

void LayerController::moveCurrentLayer(bool up) {
    control->clearSelectionEndText();

    auto lock = std::unique_lock(*control->getDocument());
    PageRef p = getCurrentPage();
    auto pId = selectedPage;
    if (!p) {
        return;
    }

    auto lId = p->getSelectedLayerId();
    Layer* currentLayer = p->getSelectedLayer();
    if (lId == 0) {
        // Background cannot be moved
        return;
    }

    if (lId == 1 && !up) {
        // bottom layer cannot be moved down
        return;
    }

    if (lId == p->getLayerCount() && up) {
        // top layer cannot be moved up
        return;
    }

    p->removeLayer(currentLayer);

    // Layer IDs are a bit strange, because background is 0
    // so the first layer is 1, technical the first layer is still
    // index 0 in the vector... confusing...
    auto newIndex = up ? lId : lId - 2;
    p->insertLayer(currentLayer, newIndex);
    lock.unlock();

    MainWindow* win = control->getWindow();
    if (win) {
        win->getXournal()->layerChanged(pId);
    }

    control->getUndoRedoHandler()->addUndoAction(
            std::make_unique<MoveLayerUndoAction>(this, p, currentLayer, lId - 1, newIndex));

    fireRebuildLayerMenu();
}

void LayerController::mergeCurrentLayerDown() {
    control->clearSelectionEndText();

    auto lock = std::shared_lock(*control->getDocument());
    PageRef page = getCurrentPage();
    auto pageID = selectedPage;
    if (page == nullptr) {
        return;
    }

    /*
     * layerID value:
     *    ...
     *    2: layer 2
     *    1: layer 1
     *    0: background
     */
    const auto layerID = page->getSelectedLayerId();
    Layer* currentLayer = page->getSelectedLayer();
    if (layerID < 2) {
        /*
         * lowest (non-background) layer cannot be merged into background
         * and the background itself obviously also cannot be merged down
         */
        return;
    }

    /*
     * We know this cannot be the background (or even an underflow) because
     * we checked for !(layerID < 2) before.
     */
    const auto layerBelowID = layerID - 1;
    /*
     * Layer indices in the vector are off by one from the layer IDs because
     * the background is not in the vector, so layer 1 has index 0 and so on.
     */
    const Layer::Index layerBelowIndex = layerBelowID - 1;
    Layer* layerBelow = page->getLayers()[layerBelowIndex];

    UndoActionPtr undo_redo_action =
            std::make_unique<MergeLayerDownUndoAction>(this, page, currentLayer, layerID - 1, layerBelow, pageID);
    lock.unlock();
    // The mutex is locked in RW in redo()
    undo_redo_action->redo(this->control);

    control->getUndoRedoHandler()->addUndoAction(std::move(undo_redo_action));

    fireRebuildLayerMenu();
}

void LayerController::copyCurrentLayer() {
    control->clearSelectionEndText();

    auto lock = std::unique_lock(*control->getDocument());
    PageRef p = getCurrentPage();
    auto pId = selectedPage;
    if (!p) {
        return;
    }

    auto lId = p->getSelectedLayerId();
    if (lId == 0) {
        return;
    }
    Layer* l = p->getSelectedLayer();
    Layer* cloned = l->clone();

    p->insertLayer(cloned, lId);
    lock.unlock();

    MainWindow* win = control->getWindow();
    if (win) {
        win->getXournal()->layerChanged(pId);
    }

    control->getUndoRedoHandler()->addUndoAction(std::make_unique<InsertLayerUndoAction>(this, p, cloned, lId));

    fireRebuildLayerMenu();
}

auto LayerController::getCurrentPage() const -> PageRef { return control->getDocument()->getPage(selectedPage); }

auto LayerController::getCurrentPageId() const -> size_t { return selectedPage; }

void LayerController::setLayerVisible(Layer::Index layerId, bool visible) {
    {
        auto lock = std::unique_lock(*control->getDocument());
        PageRef page = getCurrentPage();
        if (!page) {
            return;
        }
        page->setLayerVisible(layerId, visible);
    }
    fireLayerVisibilityChanged();
}

/**
 * Switch to a layer
 *
 * @param hideShow	Auto hide / show other layers,
 * 					as it was before the advance layer menu
 * @param clearSelection Clear / keep current selection before switching layers.
 */
void LayerController::switchToLay(Layer::Index layerId, bool hideShow, bool clearSelection) {
    if (clearSelection) {
        control->clearSelectionEndText();
    }

    auto lock = std::shared_lock(*control->getDocument());
    PageRef p = getCurrentPage();
    if (!p) {
        return;
    }

    p->setSelectedLayerId(layerId);
    lock.unlock();
    fireSelectedLayerChanged();

    if (hideShow) {
        for (Layer::Index i = 1; i <= p->getLayerCount(); i++) { p->setLayerVisible(i, i <= layerId); }

        fireLayerVisibilityChanged();
    }
}

/**
 * @return Layer count of the current page
 */
auto LayerController::getLayerCount() const -> Layer::Index {
    PageRef page = getCurrentPage();
    if (!page) {
        return 0;
    }

    return page->getLayerCount();
}

/**
 * @return Current layer ID
 */
auto LayerController::getCurrentLayerId() const -> Layer::Index {
    PageRef page = getCurrentPage();
    if (!page) {
        return 0;
    }
    return page->getSelectedLayerId();
}

/// Make sure the document's mutex is locked when calling this
static auto getLayerNameOnPage(const PageRef& page, Layer::Index id) -> std::string {
    if (page == nullptr || id > page->getLayerCount()) {
        return "Unknown layer name";
    } else if (id == 0) {  // If is background
        return page->getBackgroundName();
    } else if (auto layer = page->getLayersView()[id - 1]; layer->hasName()) {
        return layer->getName();
    } else {
        return FS(_F("Layer {1}") % static_cast<long>(id));
    }
}

auto LayerController::getCurrentLayerName() const -> std::string {
    auto lock = std::shared_lock(*control->getDocument());
    return getLayerNameOnPage(getCurrentPage(), getCurrentLayerId());
}
auto LayerController::getLayerNameById(Layer::Index id) const -> std::string {
    auto lock = std::shared_lock(*control->getDocument());
    return getLayerNameOnPage(getCurrentPage(), id);
}

void LayerController::setCurrentLayerName(const std::string& newName) {
    auto lock = std::unique_lock(*control->getDocument());
    PageRef page = getCurrentPage();

    if (page == nullptr) {
        return;
    }

    if (getCurrentLayerId() == 0) {  // Background
        page->setBackgroundName(newName);
    } else {  // Any other layer
        page->getSelectedLayer()->setName(newName);
    }
    lock.unlock();

    fireRebuildLayerMenu();
}
