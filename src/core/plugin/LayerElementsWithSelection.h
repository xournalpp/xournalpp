/*
 * Xournal++
 *
 * Helpers for reading layer elements while a selection is active
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */
#pragma once

#include <algorithm>
#include <vector>

#include "model/ElementInsertionPosition.h"
#include "model/Layer.h"

namespace xoj::plugin {

/**
 * Returns the elements of a layer as they would be ordered if the selection were inserted back into it.
 * The selection keeps ownership of its elements.
 */
inline auto layerElementsWithSelection(const Layer* layer, const InsertionOrder& selectionInsertionOrder)
        -> std::vector<const Element*> {
    auto elements = layer->getElementsView().clone();
    for (const auto& [element, position]: selectionInsertionOrder) {
        const auto insertionPosition = std::max<Element::Index>(position, 0);
        if (position == Element::InvalidIndex || static_cast<size_t>(insertionPosition) >= elements.size()) {
            elements.push_back(element.get());
        } else {
            elements.insert(elements.begin() + insertionPosition, element.get());
        }
    }
    return elements;
}

}  // namespace xoj::plugin
