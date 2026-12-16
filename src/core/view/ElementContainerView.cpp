#include "ElementContainerView.h"

#include "model/ElementContainer.h"  // for ElementContainer

#include "View.h"  // for ElementView

class Element;

using namespace xoj::view;

ElementContainerView::ElementContainerView(const ElementContainer* container): container(container) {}

void ElementContainerView::draw(const Context& ctx) const {
    container->forEachElement([&ctx](const Element* e) { ElementView::drawElement(e, ctx); });
}
