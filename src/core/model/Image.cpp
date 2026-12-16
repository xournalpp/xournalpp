#include "Image.h"

#include <algorithm>  // for min
#include <memory>
#include <utility>  // for move, pair

#include <cairo.h>
#include <gdk/gdk.h>
#include <glib.h>

#include "model/Element.h"  // for Element, ELEMENT_IMAGE
#include "util/Rectangle.h"
#include "util/i18n.h"
#include "util/matrix/RectangleMultiply.h"
#include "util/raii/GObjectSPtr.h"
#include "util/serializing/ObjectInputStream.h"
#include "util/serializing/ObjectOutputStream.h"

namespace {

const std::shared_ptr<const std::string>& emptyPayload() {
    static const auto empty = std::make_shared<const std::string>();
    return empty;
}

}  // namespace

Image::Image(): RectangularElement(ELEMENT_IMAGE), data(emptyPayload()) {}

Image::~Image() {
    if (this->format) {
        gdk_pixbuf_format_free(this->format);
        this->format = nullptr;
    }
}

auto Image::clone() const -> ElementPtr {
    auto img = std::make_unique<Image>();
    img->copyTransformAndBoundsFrom(*this);

    {
        std::lock_guard lock(this->stateMutex);
        img->naturalSize = this->naturalSize;
        img->naturalSizeKnown = this->naturalSizeKnown;
        img->data = this->data;
        img->probeInfo = this->probeInfo;
        // Decoded surfaces and animation sessions stay lazy and independent per Image instance.
    }

    return img;
}

void Image::setImage(std::string_view data) { setImage(std::string(data)); }

void Image::setImage(std::string&& data) {
    auto sharedData = data.empty() ? emptyPayload() : std::make_shared<const std::string>(std::move(data));
    const auto probe = xoj::media::probeEncodedImage(*sharedData);

    std::lock_guard lock(this->stateMutex);
    this->staticImage.reset();
    this->animationSession.reset();
    this->hasAttemptedDecode = false;
    this->naturalSize = {};
    this->naturalSizeKnown = false;
    this->sizeCalculated.store(false, std::memory_order_release);

    if (this->format) {
        gdk_pixbuf_format_free(this->format);
        this->format = nullptr;
    }

    this->data = std::move(sharedData);
    this->probeInfo = probe;
}

void Image::setImage(GdkPixbuf* img) {
    if (!img) {
        setImage(std::string{});
        return;
    }

    auto surface = xoj::media::surfaceFromPixbuf(img);
    std::string pngBytes;
    const cairo_write_func_t writeFunc = [](void* bufferPtr, const unsigned char* bytes,
                                            unsigned int length) -> cairo_status_t {
        static_cast<std::string*>(bufferPtr)->append(reinterpret_cast<const char*>(bytes), length);
        return CAIRO_STATUS_SUCCESS;
    };
    cairo_surface_write_to_png_stream(surface.get(), writeFunc, &pngBytes);

    auto sharedData = pngBytes.empty() ? emptyPayload() : std::make_shared<const std::string>(std::move(pngBytes));
    const auto probe = xoj::media::probeEncodedImage(*sharedData);

    std::lock_guard lock(this->stateMutex);
    if (this->format) {
        gdk_pixbuf_format_free(this->format);
        this->format = nullptr;
    }
    this->animationSession.reset();
    this->staticImage = std::move(surface);
    this->hasAttemptedDecode = true;
    this->data = std::move(sharedData);
    this->probeInfo = probe;
    this->naturalSize = xoj::util::Size<double>(gdk_pixbuf_get_width(img), gdk_pixbuf_get_height(img));
    this->naturalSizeKnown = (this->naturalSize.width > 0.0 && this->naturalSize.height > 0.0);
    this->sizeCalculated.store(false, std::memory_order_release);
}

void Image::setNaturalSize(xoj::util::Size<double> size) {
    std::lock_guard lock(this->stateMutex);
    this->naturalSize = size;
    this->naturalSizeKnown = (size.width > 0.0 && size.height > 0.0);
    this->sizeCalculated.store(false, std::memory_order_release);
}

bool Image::hasNaturalSize() const {
    std::lock_guard lock(this->stateMutex);
    return this->naturalSizeKnown;
}

auto Image::renderBufferLocked(size_t maxSingleFramePixels, size_t maxAnimationBytes,
                                 gint64 startMonotonicUs) const -> std::optional<std::string> {
    if (this->staticImage) {
        return std::nullopt;
    }
    if (!this->data || this->data->empty()) {
        this->hasAttemptedDecode = true;
        return std::string(_("Failed to load image")) + "\n" + _("Image has no data");
    }

    auto decoded = xoj::media::decodeEncodedImage(this->data, this->probeInfo, maxSingleFramePixels, maxAnimationBytes,
                                                  startMonotonicUs);
    this->hasAttemptedDecode = true;

    if (decoded.error.has_value()) {
        return decoded.error;
    }

    this->staticImage = std::move(decoded.firstFrame);
    this->animationSession = std::move(decoded.animationSession);
    if (!this->naturalSizeKnown && decoded.naturalSize.width > 0.0 && decoded.naturalSize.height > 0.0) {
        this->naturalSize = decoded.naturalSize;
        this->naturalSizeKnown = true;
    }
    return std::nullopt;
}

auto Image::renderBuffer(size_t maxSingleFramePixels, size_t maxAnimationBytes) const -> std::optional<std::string> {
    std::lock_guard lock(this->stateMutex);
    return renderBufferLocked(maxSingleFramePixels, maxAnimationBytes);
}

bool Image::isDecoded() const {
    std::lock_guard lock(this->stateMutex);
    return this->staticImage != nullptr;
}

auto Image::getImage() const -> xoj::util::raii::CairoSurfaceSPtr {
    std::lock_guard lock(this->stateMutex);
    if (!this->staticImage) {
        if (auto opt = renderBufferLocked(xoj::media::DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                          xoj::media::DEFAULT_MAX_ANIMATION_BYTES);
            opt.has_value()) {
            g_warning("%s", opt->c_str());
        }
    }
    if (this->animationSession) {
        return this->animationSession->getCurrentFrame();
    }
    return this->staticImage;
}

auto Image::getStaticImage() const -> xoj::util::raii::CairoSurfaceSPtr {
    std::lock_guard lock(this->stateMutex);
    if (!this->staticImage) {
        if (auto opt = renderBufferLocked(xoj::media::DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                          xoj::media::DEFAULT_MAX_ANIMATION_BYTES);
            opt.has_value()) {
            g_warning("%s", opt->c_str());
        }
    }
    return this->staticImage;
}

bool Image::isAnimated() const {
    std::lock_guard lock(this->stateMutex);
    if (this->hasAttemptedDecode) {
        return this->animationSession != nullptr;
    }
    return this->probeInfo.isAnimated;
}

int Image::getAnimationDelay() const { return getAnimationDelayAt(g_get_monotonic_time()); }

int Image::getAnimationDelayAt(gint64 nowMonotonicUs) const {
    std::lock_guard lock(this->stateMutex);
    if (!this->probeInfo.isAnimated) {
        return -1;
    }
    if (!this->hasAttemptedDecode) {
        if (auto opt = renderBufferLocked(xoj::media::DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                          xoj::media::DEFAULT_MAX_ANIMATION_BYTES, nowMonotonicUs);
            opt.has_value()) {
            g_warning("%s", opt->c_str());
            return -1;
        }
    }
    if (!this->animationSession) {
        return -1;
    }
    return this->animationSession->getDelayMs(nowMonotonicUs);
}

auto Image::advanceAnimation() const -> std::pair<bool, int> { return advanceAnimationAt(g_get_monotonic_time()); }

auto Image::advanceAnimationAt(gint64 nowMonotonicUs) const -> std::pair<bool, int> {
    std::lock_guard lock(this->stateMutex);
    if (!this->probeInfo.isAnimated) {
        return {false, -1};
    }
    if (!this->hasAttemptedDecode) {
        if (auto opt = renderBufferLocked(xoj::media::DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                          xoj::media::DEFAULT_MAX_ANIMATION_BYTES, nowMonotonicUs);
            opt.has_value()) {
            g_warning("%s", opt->c_str());
            return {false, -1};
        }
    }
    if (!this->animationSession) {
        return {false, -1};
    }
    return this->animationSession->advance(nowMonotonicUs);
}

void Image::serialize(ObjectOutputStream& out) const {
    out.writeObject("Image");

    this->RectangularElement::serialize(out);

    out.writeImage(*this->data);

    out.endObject();
}

void Image::readSerialized(ObjectInputStream& in) {
    in.readObject("Image");

    this->RectangularElement::readSerialized(in);

    std::string bytes = in.readImage();
    auto sharedData = bytes.empty() ? emptyPayload() : std::make_shared<const std::string>(std::move(bytes));
    const auto probe = xoj::media::probeEncodedImage(*sharedData);

    {
        std::lock_guard lock(this->stateMutex);
        this->staticImage.reset();
        this->animationSession.reset();
        this->hasAttemptedDecode = false;
        if (this->format) {
            gdk_pixbuf_format_free(this->format);
            this->format = nullptr;
        }
        this->data = std::move(sharedData);
        this->probeInfo = probe;
        this->naturalSizeKnown = (this->naturalSize.width > 0.0 && this->naturalSize.height > 0.0);
        this->sizeCalculated.store(false, std::memory_order_release);
    }

    in.endObject();
    this->ensureSizeCalculated();
}

void Image::calcSize() const {
    bool needDecode = false;
    {
        std::lock_guard lock(this->stateMutex);
        needDecode = !this->naturalSizeKnown;
    }
    if (needDecode) {
        if (auto opt = renderBuffer(); opt.has_value()) {
            g_warning("%s", opt->c_str());
            return;
        }
    }
    this->snappedBounds = transformationMatrix * xoj::util::Rectangle<double>({0, 0}, naturalSize);
    this->boundingBox = this->snappedBounds;
}

bool Image::hasData() const { return this->data && !this->data->empty(); }

const unsigned char* Image::getRawData() const { return reinterpret_cast<const unsigned char*>(this->data->data()); }

size_t Image::getRawDataLength() const { return this->data->size(); }

GdkPixbufFormat* Image::getImageFormat() const {
    std::lock_guard lock(this->stateMutex);
    if (this->format) {
        return this->format;
    }

    if (!this->probeInfo.formatName.empty()) {
        GSList* formats = gdk_pixbuf_get_formats();
        const std::string targetName(this->probeInfo.formatName);
        for (GSList* l = formats; l != nullptr; l = l->next) {
            auto* fmt = static_cast<GdkPixbufFormat*>(l->data);
            if (!fmt) {
                continue;
            }
            gchar* name = gdk_pixbuf_format_get_name(fmt);
            const bool match = name && g_ascii_strcasecmp(name, targetName.c_str()) == 0;
            g_free(name);
            if (match) {
                this->format = gdk_pixbuf_format_copy(fmt);
                break;
            }
        }
        g_slist_free(formats);
        if (this->format) {
            return this->format;
        }
    }

    if (this->data && !this->data->empty()) {
        xoj::util::GObjectSPtr<GdkPixbufLoader> loader(gdk_pixbuf_loader_new(), xoj::util::adopt);
        const auto* ptr = reinterpret_cast<const guchar*>(this->data->data());
        const size_t total = this->data->size();
        size_t offset = 0;
        while (offset < total) {
            const size_t chunk = std::min<size_t>(4096, total - offset);
            if (!gdk_pixbuf_loader_write(loader.get(), ptr + offset, chunk, nullptr)) {
                break;
            }
            offset += chunk;
            if (GdkPixbufFormat* fmt = gdk_pixbuf_loader_get_format(loader.get())) {
                this->format = gdk_pixbuf_format_copy(fmt);
                break;
            }
        }
        gdk_pixbuf_loader_close(loader.get(), nullptr);
        if (!this->format) {
            if (GdkPixbufFormat* fmt = gdk_pixbuf_loader_get_format(loader.get())) {
                this->format = gdk_pixbuf_format_copy(fmt);
            }
        }
    }

    return this->format;
}
