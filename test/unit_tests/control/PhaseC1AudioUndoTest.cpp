/*
 * Xournal++
 *
 * Phase C1 unit tests for AudioQueue concurrency/abort safety, Document::clearDocument locking,
 * and Undo action locking / correctness fixes.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numeric>
#include <thread>
#include <vector>

#include <config-test.h>
#include <gtest/gtest.h>

#include "audio/AudioQueue.h"
#include "control/Control.h"
#include "gui/GladeSearchpath.h"
#include "model/Document.h"
#include "model/DocumentHandler.h"
#include "model/Layer.h"
#include "model/PageRef.h"
#include "model/Point.h"
#include "model/Stroke.h"
#include "model/XojPage.h"
#include "undo/GroupUndoAction.h"
#include "undo/MoveSelectionToLayerUndoAction.h"
#include "undo/MoveUndoAction.h"
#include "undo/PageSizeChangeUndoAction.h"
#include "undo/ScaleUndoAction.h"
#include "undo/UndoAction.h"
#include "undo/UndoRedoHandler.h"

#include "filesystem.h"

namespace {

std::unique_ptr<Control> makeHeadlessControl() {
    GladeSearchpath paths;
    paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
    paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");
    return std::make_unique<Control>(nullptr, &paths);
}

class RecordingUndoAction: public UndoAction {
public:
    RecordingUndoAction(int id, std::vector<int>& log, bool undoResult = true):
            UndoAction("RecordingUndoAction"), id(id), log(log), undoResult(undoResult) {}

    bool undo(Control*) override {
        log.push_back(id);
        this->undone = true;
        return undoResult;
    }

    bool redo(Control*) override {
        log.push_back(id);
        this->undone = false;
        return true;
    }

    std::string getText() override { return "Recording"; }

private:
    int id;
    std::vector<int>& log;
    bool undoResult;
};

class DummyUndoAction: public UndoAction {
public:
    DummyUndoAction(): UndoAction("DummyUndoAction") {}
    bool undo(Control*) override {
        this->undone = true;
        return true;
    }
    bool redo(Control*) override {
        this->undone = false;
        return true;
    }
    std::string getText() override { return "Dummy"; }
};

class TestableMoveSelectionToLayerUndoAction: public MoveSelectionToLayerUndoAction {
public:
    using MoveSelectionToLayerUndoAction::MoveSelectionToLayerUndoAction;
    bool getUndone() const { return this->undone; }
};

class TestPage: public XojPage {
public:
    using XojPage::insertLayer;
    using XojPage::XojPage;
};

}  // namespace

TEST(PhaseC1AudioUndo, audioQueueInitialNanAndConcurrentFifoStress) {
    AudioQueue<float> queue;
    auto [initRate, initChannels] = queue.getAudioAttributes();
    EXPECT_TRUE(std::isnan(initRate));
    EXPECT_EQ(initChannels, 0);

    queue.setAudioAttributes(44100.0, 2);

    constexpr size_t chunkSize = 128;
    constexpr size_t totalSamples = chunkSize * 160;
    constexpr size_t maxQueued = 1024;

    std::vector<float> consumed;
    consumed.reserve(totalSamples);

    std::thread producer([&] {
        std::vector<float> chunk(chunkSize);
        for (size_t base = 0; base < totalSamples; base += chunkSize) {
            for (size_t i = 0; i < chunkSize; ++i) {
                chunk[i] = static_cast<float>(base + i);
            }
            ASSERT_TRUE(queue.waitUntilBelow(maxQueued));
            queue.emplace(chunk.begin(), chunk.end());
        }
        queue.signalEndOfStream();
    });

    std::thread consumer([&] {
        std::vector<float> out;
        while (queue.waitAndPop(out, 64, 256, [] { return false; })) {
            consumed.insert(consumed.end(), out.begin(), out.end());
        }
    });

    producer.join();
    consumer.join();

    ASSERT_EQ(consumed.size(), totalSamples);
    for (size_t i = 0; i < totalSamples; ++i) {
        ASSERT_FLOAT_EQ(consumed[i], static_cast<float>(i));
    }
}

TEST(PhaseC1AudioUndo, audioQueueRapidAbortNeverDeadlocks) {
    AudioQueue<float> queue;
    for (int iter = 0; iter < 50; ++iter) {
        queue.reset();
        queue.setAudioAttributes(48000.0, 2);

        // Fill queue past capacity so producer blocks immediately in waitUntilBelow
        std::vector<float> fill(2048, 1.0f);
        queue.emplace(fill.begin(), fill.end());

        std::atomic<bool> stop{false};
        std::atomic<bool> enteredWait{false};
        std::thread producer([&] {
            enteredWait.store(true);
            queue.waitUntilBelow(512, [&] { return stop.load(); });
        });

        while (!enteredWait.load()) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

        stop.store(true);
        queue.wakeAll();
        queue.signalEndOfStream();
        producer.join();
    }
}

TEST(PhaseC1AudioUndo, documentClearDocumentLockOwnership) {
    DocumentHandler handler;
    Document doc(&handler);
    doc.addPage(std::make_shared<XojPage>(100.0, 100.0));
    ASSERT_EQ(doc.getPageCount(), 1U);

    // Case 1: Thread A holds lock_shared while main thread calls clearDocument(false) unlocked.
    // Previously this called unlock() on an unowned std::shared_mutex (UB).
    std::atomic<bool> sharedAcquired{false};
    std::atomic<bool> clearFinished{false};
    std::thread reader([&] {
        doc.lock_shared();
        sharedAcquired.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        EXPECT_FALSE(clearFinished.load());
        doc.unlock_shared();
    });

    while (!sharedAcquired.load()) {
        std::this_thread::yield();
    }
    doc.clearDocument(false);
    clearFinished.store(true);
    reader.join();
    EXPECT_EQ(doc.getPageCount(), 0U);

    // Case 2: Caller holds exclusive lock -> clearDocument(false) preserves exclusive lock on return.
    doc.addPage(std::make_shared<XojPage>(100.0, 100.0));
    doc.lock();
    doc.clearDocument(false);
    EXPECT_EQ(doc.getPageCount(), 0U);
    EXPECT_FALSE(doc.try_lock());  // Must still be exclusively locked by caller
    doc.unlock();
    EXPECT_TRUE(doc.try_lock());
    doc.unlock();
}

TEST(PhaseC1AudioUndo, pageSizeChangeUndoReleasesLockOnMissingPage) {
    auto control = makeHeadlessControl();
    Document* doc = control->getDocument();
    auto orphanPage = std::make_shared<XojPage>(200.0, 300.0);

    PageSizeChangeUndoAction action(orphanPage, 400.0, 500.0);
    EXPECT_FALSE(action.undo(control.get()));

    // Document lock must not be leaked on pageNr == npos early return
    ASSERT_TRUE(doc->try_lock());
    doc->unlock();
}

TEST(PhaseC1AudioUndo, groupUndoActionReversesWithoutShortCircuit) {
    auto control = makeHeadlessControl();
    std::vector<int> order;

    GroupUndoAction group;
    group.addAction(std::make_unique<RecordingUndoAction>(1, order, true));
    group.addAction(std::make_unique<RecordingUndoAction>(2, order, false));
    group.addAction(std::make_unique<RecordingUndoAction>(3, order, true));

    EXPECT_FALSE(group.undo(control.get()));
    EXPECT_EQ(order, (std::vector<int>{3, 2, 1}));

    order.clear();
    EXPECT_TRUE(group.redo(control.get()));
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
}

TEST(PhaseC1AudioUndo, moveUndoActionSamePageCrossLayer) {
    auto control = makeHeadlessControl();
    Document* doc = control->getDocument();

    auto page = std::make_shared<TestPage>(500.0, 500.0);
    auto* layer0 = page->getSelectedLayer();
    auto* layer1 = new Layer();
    page->insertLayer(layer1, 1);
    doc->lock();
    doc->addPage(page);
    doc->unlock();

    auto stroke = std::make_unique<Stroke>();
    stroke->addPoint(Point(10.0, 10.0));
    stroke->addPoint(Point(20.0, 20.0));
    Element* rawStroke = stroke.get();

    // Simulate element having been moved from layer0 to layer1 on the same page
    layer1->addElement(std::move(stroke));
    MoveUndoAction moveAction(layer0, page, {rawStroke}, 5.0, 7.0, layer1, page);

    ASSERT_TRUE(moveAction.undo(control.get()));
    EXPECT_EQ(layer1->getElements().size(), 0U);
    ASSERT_EQ(layer0->getElements().size(), 1U);
    EXPECT_EQ(layer0->getElements()[0].get(), rawStroke);

    ASSERT_TRUE(moveAction.redo(control.get()));
    EXPECT_EQ(layer0->getElements().size(), 0U);
    ASSERT_EQ(layer1->getElements().size(), 1U);
    EXPECT_EQ(layer1->getElements()[0].get(), rawStroke);
}

TEST(PhaseC1AudioUndo, scaleUndoActionZeroScaleGuard) {
    auto control = makeHeadlessControl();
    auto page = std::make_shared<XojPage>(500.0, 500.0);
    auto* layer = page->getSelectedLayer();

    auto stroke = std::make_unique<Stroke>();
    stroke->addPoint(Point(10.0, 20.0));
    stroke->addPoint(Point(30.0, 40.0));
    Element* rawStroke = stroke.get();
    layer->addElement(std::move(stroke));

    std::vector<Element*> elems{rawStroke};
    ScaleUndoAction action(page, &elems, 0.0, 0.0, 0.0, 0.0, 0.0, false);

    EXPECT_TRUE(action.undo(control.get()));
    EXPECT_TRUE(action.redo(control.get()));
    auto bbox = rawStroke->getBoundingBox();
    EXPECT_TRUE(std::isfinite(bbox.x));
    EXPECT_TRUE(std::isfinite(bbox.y));
    EXPECT_TRUE(std::isfinite(bbox.width));
    EXPECT_TRUE(std::isfinite(bbox.height));
}

TEST(PhaseC1AudioUndo, moveSelectionToLayerUndoneFlagAndUndoRedoAbaSafety) {
    auto control = makeHeadlessControl();
    auto page = std::make_shared<TestPage>(500.0, 500.0);
    auto* oldLayer = page->getSelectedLayer();
    auto* newLayer = new Layer();
    page->insertLayer(newLayer, 1);

    auto stroke = std::make_unique<Stroke>();
    stroke->addPoint(Point(1.0, 1.0));
    stroke->addPoint(Point(2.0, 2.0));
    Element* rawStroke = stroke.get();
    newLayer->addElement(std::move(stroke));

    TestableMoveSelectionToLayerUndoAction action(page, nullptr, oldLayer, 0, 1);
    action.addElement(newLayer, rawStroke, 0);
    EXPECT_FALSE(action.getText().empty());

    EXPECT_TRUE(action.undo(control.get()));
    EXPECT_TRUE(action.getUndone());
    EXPECT_EQ(oldLayer->getElements().size(), 1U);

    EXPECT_TRUE(action.redo(control.get()));
    EXPECT_FALSE(action.getUndone());
    EXPECT_EQ(newLayer->getElements().size(), 1U);

    // UndoRedoHandler ABA & circular overflow safety
    UndoRedoHandler undoRedo(nullptr);
    EXPECT_FALSE(undoRedo.isChanged());

    undoRedo.addUndoAction(std::make_unique<DummyUndoAction>());
    undoRedo.documentSaved();
    EXPECT_FALSE(undoRedo.isChanged());

    undoRedo.undo();
    EXPECT_TRUE(undoRedo.isChanged());
    // Replace undone branch with a new action (even if heap allocator reuses address)
    undoRedo.addUndoAction(std::make_unique<DummyUndoAction>());
    EXPECT_TRUE(undoRedo.isChanged());

    // Overflow past 128 actions so saved state is evicted
    undoRedo.documentSaved();
    EXPECT_FALSE(undoRedo.isChanged());
    for (int i = 0; i < 140; ++i) {
        undoRedo.addUndoAction(std::make_unique<DummyUndoAction>());
    }
    EXPECT_TRUE(undoRedo.isChanged());
    while (undoRedo.canUndo()) {
        undoRedo.undo();
    }
    EXPECT_TRUE(undoRedo.isChanged());
}
