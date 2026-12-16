#include "model/Element.h"   // for Element, ELEMENT_IMAGE, ELEMENT_STROKE
#include "model/Image.h"     // for Image
#include "model/Link.h"      // for Link
#include "model/Stroke.h"    // for Stroke
#include "model/TexImage.h"  // for TexImage
#include "model/Text.h"      // for Text
#include "util/Assert.h"     // for xoj_assert

#include "ImageView.h"     // for ImageView
#include "LinkView.h"      // for LinkView
#include "StrokeView.h"    // for StrokeView
#include "TexImageView.h"  // for TexImageView
#include "TextView.h"      // for TextView
#include "View.h"          // for ElementView, view

using namespace xoj::view;

void ElementView::drawElement(const Element* e, const Context& ctx) {
    if (!e) {
        return;
    }
    switch (e->getType()) {
        case ELEMENT_STROKE:
            StrokeView(static_cast<const Stroke*>(e)).draw(ctx);
            break;
        case ELEMENT_TEXT:
            TextView(static_cast<const Text*>(e)).draw(ctx);
            break;
        case ELEMENT_IMAGE:
            ImageView(static_cast<const Image*>(e)).draw(ctx);
            break;
        case ELEMENT_TEXIMAGE:
            TexImageView(static_cast<const TexImage*>(e)).draw(ctx);
            break;
        case ELEMENT_LINK:
            LinkView(static_cast<const Link*>(e)).draw(ctx);
            break;
        default:
            xoj_assert_message(false, "ElementView::drawElement: Unknown element type!");
            break;
    }
}
