#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include "model/Layer.h"
#include "model/Stroke.h"
#include "plugin/LayerElementsWithSelection.h"

namespace {

TEST(LayerElementsWithSelectionTest, InsertsSelectionElementsAtTheirInsertionPositions) {
    Layer layer;
    auto layerElement1 = std::make_unique<Stroke>();
    auto layerElement2 = std::make_unique<Stroke>();
    const Element* layerElement1Ptr = layerElement1.get();
    const Element* layerElement2Ptr = layerElement2.get();
    layer.addElement(std::move(layerElement1));
    layer.addElement(std::move(layerElement2));

    InsertionOrder selectionInsertionOrder;
    selectionInsertionOrder.emplace_back(std::make_unique<Stroke>(), 0);
    selectionInsertionOrder.emplace_back(std::make_unique<Stroke>(), 2);
    const Element* selectionElement1Ptr = selectionInsertionOrder[0].e.get();
    const Element* selectionElement2Ptr = selectionInsertionOrder[1].e.get();

    const auto elements = xoj::plugin::layerElementsWithSelection(&layer, selectionInsertionOrder);

    ASSERT_EQ(elements.size(), 4U);
    EXPECT_EQ(elements[0], selectionElement1Ptr);
    EXPECT_EQ(elements[1], layerElement1Ptr);
    EXPECT_EQ(elements[2], selectionElement2Ptr);
    EXPECT_EQ(elements[3], layerElement2Ptr);
}

TEST(LayerElementsWithSelectionTest, KeepsSelectionOwnershipAndLayerContentsUnchanged) {
    Layer layer;
    layer.addElement(std::make_unique<Stroke>());

    InsertionOrder selectionInsertionOrder;
    selectionInsertionOrder.emplace_back(std::make_unique<Stroke>(), 0);
    const auto* selectionElement = selectionInsertionOrder[0].e.get();

    const auto elements = xoj::plugin::layerElementsWithSelection(&layer, selectionInsertionOrder);

    ASSERT_EQ(elements.size(), 2U);
    EXPECT_EQ(elements[0], selectionElement);
    EXPECT_EQ(layer.getElementsView().size(), 1U);
    ASSERT_EQ(selectionInsertionOrder.size(), 1U);
    EXPECT_EQ(selectionInsertionOrder[0].e.get(), selectionElement);
}

TEST(LayerElementsWithSelectionTest, AppendsFloatingAndOutOfRangeSelectionElements) {
    Layer layer;
    auto layerElement = std::make_unique<Stroke>();
    const Element* layerElementPtr = layerElement.get();
    layer.addElement(std::move(layerElement));

    InsertionOrder selectionInsertionOrder;
    selectionInsertionOrder.emplace_back(std::make_unique<Stroke>(), Element::InvalidIndex);
    selectionInsertionOrder.emplace_back(std::make_unique<Stroke>(), 42);
    const Element* floatingElementPtr = selectionInsertionOrder[0].e.get();
    const Element* outOfRangeElementPtr = selectionInsertionOrder[1].e.get();

    const auto elements = xoj::plugin::layerElementsWithSelection(&layer, selectionInsertionOrder);

    ASSERT_EQ(elements.size(), 3U);
    EXPECT_EQ(elements[0], layerElementPtr);
    EXPECT_EQ(elements[1], floatingElementPtr);
    EXPECT_EQ(elements[2], outOfRangeElementPtr);
}

}  // namespace
