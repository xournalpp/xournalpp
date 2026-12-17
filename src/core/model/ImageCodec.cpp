#include "ImageCodec.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>

#include <gdk/gdk.h>

#include "util/Assert.h"
#include "util/i18n.h"
#include "util/raii/GObjectSPtr.h"
#include "util/safe_casts.h"

namespace xoj::media {

namespace {

constexpr std::array<std::string_view, 1> PNG_ALIASES{"image/apng"};
constexpr std::array<std::string_view, 1> PNG_EXTS{".png"};

constexpr std::array<std::string_view, 1> JPEG_ALIASES{"image/jpg"};
constexpr std::array<std::string_view, 3> JPEG_EXTS{".jpg", ".jpeg", ".jpe"};

constexpr std::array<std::string_view, 1> GIF_EXTS{".gif"};
constexpr std::array<std::string_view, 1> WEBP_EXTS{".webp"};

constexpr std::array<std::string_view, 2> BMP_ALIASES{"image/x-bmp", "image/x-ms-bmp"};
constexpr std::array<std::string_view, 1> BMP_EXTS{".bmp"};

constexpr std::array<std::string_view, 1> SVG_ALIASES{"image/svg"};
constexpr std::array<std::string_view, 2> SVG_EXTS{".svg", ".svgz"};

constexpr std::array<std::string_view, 2> TIFF_EXTS{".tif", ".tiff"};

constexpr std::array<std::string_view, 1> ICO_ALIASES{"image/vnd.microsoft.icon"};
constexpr std::array<std::string_view, 1> ICO_EXTS{".ico"};

constexpr std::array<ImageFormatSpec, 8> FORMAT_SPECS{{
        {ImageFormat::Png, "png", "image/png", PNG_ALIASES, PNG_EXTS, true},
        {ImageFormat::Jpeg, "jpeg", "image/jpeg", JPEG_ALIASES, JPEG_EXTS, false},
        {ImageFormat::Gif, "gif", "image/gif", {}, GIF_EXTS, true},
        {ImageFormat::Webp, "webp", "image/webp", {}, WEBP_EXTS, true},
        {ImageFormat::Bmp, "bmp", "image/bmp", BMP_ALIASES, BMP_EXTS, false},
        {ImageFormat::Svg, "svg", "image/svg+xml", SVG_ALIASES, SVG_EXTS, false},
        {ImageFormat::Tiff, "tiff", "image/tiff", {}, TIFF_EXTS, false},
        {ImageFormat::Ico, "ico", "image/x-icon", ICO_ALIASES, ICO_EXTS, false},
}};

constexpr std::array<const char*, 14> CLIPBOARD_MIMES{
        "image/gif",      "image/apng",
        "image/webp",     "image/png",
        "image/jpeg",     "image/jpg",
        "image/svg+xml",  "image/svg",
        "image/bmp",      "image/x-bmp",
        "image/x-ms-bmp", "image/tiff",
        "image/x-icon",   "image/vnd.microsoft.icon",
};

constexpr bool asciiEqualsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) {
            return false;
        }
    }
    return true;
}

constexpr bool asciiStartsWithIgnoreCase(std::string_view hay, std::string_view needle) {
    return hay.size() >= needle.size() && asciiEqualsIgnoreCase(hay.substr(0, needle.size()), needle);
}

constexpr uint16_t readLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

constexpr uint32_t readLE24(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16);
}

constexpr uint32_t readLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

constexpr uint32_t readBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

bool skipGifSubBlocks(std::string_view bytes, size_t& offset) {
    constexpr size_t MAX_SUB_BLOCKS = 1U << 20;
    for (size_t i = 0; i < MAX_SUB_BLOCKS && offset < bytes.size(); ++i) {
        const auto blockSize = static_cast<uint8_t>(bytes[offset++]);
        if (blockSize == 0) {
            return true;
        }
        if (static_cast<size_t>(blockSize) > bytes.size() - offset) {
            return false;
        }
        offset += blockSize;
    }
    return false;
}

std::pair<gint, gint> clampDimensionsToPixelCap(gint width, gint height, size_t maxPixels) {
    if (width <= 0 || height <= 0) {
        return {width, height};
    }
    const uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixels <= maxPixels) {
        return {width, height};
    }
    const double ratio = static_cast<double>(width) / static_cast<double>(height);
    const gint maxHeight = std::max<gint>(1, floor_cast<gint>(std::sqrt(static_cast<double>(maxPixels) / ratio)));
    const gint maxWidth = std::max<gint>(1, floor_cast<gint>(maxHeight * ratio));
    return {maxWidth, maxHeight};
}

struct GifFrameInspection {
    uint32_t logicalWidth = 0;
    uint32_t logicalHeight = 0;
    size_t frameCount = 0;
    size_t firstFrameEndOffset = 0;
    bool budgetExceeded = false;
};

GifFrameInspection inspectGifContainer(std::string_view bytes, size_t maxFramesToCount,
                                       size_t maxSingleFramePixels = DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                       size_t maxAnimationBytes = std::numeric_limits<size_t>::max()) {
    GifFrameInspection res;
    if (bytes.size() < 13) {
        return res;
    }

    const auto* u = reinterpret_cast<const uint8_t*>(bytes.data());
    res.logicalWidth = readLE16(u + 6);
    res.logicalHeight = readLE16(u + 8);

    const uint8_t packed = u[10];
    size_t offset = 13;
    if ((packed & 0x80U) != 0) {
        const size_t gctSize = size_t{3} * (size_t{1} << ((packed & 0x07U) + 1U));
        if (gctSize > bytes.size() - offset) {
            return res;
        }
        offset += gctSize;
    }

    uint32_t maxCanvasW = res.logicalWidth;
    uint32_t maxCanvasH = res.logicalHeight;
    size_t cumulativeFrameBytes = 0;

    constexpr size_t MAX_BLOCKS = 65536;
    for (size_t block = 0; block < MAX_BLOCKS && offset < bytes.size(); ++block) {
        const uint8_t introducer = u[offset++];
        if (introducer == 0x3BU) {  // Trailer
            break;
        }
        if (introducer == 0x2CU) {  // Image Descriptor
            if (bytes.size() - offset < 9) {
                break;
            }
            const uint16_t frameW = readLE16(u + offset + 4);
            const uint16_t frameH = readLE16(u + offset + 6);
            const uint8_t imgPacked = u[offset + 8];
            offset += 9;
            if ((imgPacked & 0x80U) != 0) {
                const size_t lctSize = size_t{3} * (size_t{1} << ((imgPacked & 0x07U) + 1U));
                if (lctSize > bytes.size() - offset) {
                    break;
                }
                offset += lctSize;
            }
            if (offset >= bytes.size()) {
                break;
            }
            ++offset;  // LZW minimum code size
            const bool completeSubBlocks = skipGifSubBlocks(bytes, offset);
            ++res.frameCount;
            if (res.frameCount == 1 && completeSubBlocks) {
                res.firstFrameEndOffset = offset;
            }

            // Account for both the individual frame descriptor size and the maximum canvas dimensions
            // (a crafted GIF with 0x0 or 1x1 LSD and large 0x2C frame descriptors cannot bypass the cap).
            maxCanvasW = std::max<uint32_t>(maxCanvasW, frameW);
            maxCanvasH = std::max<uint32_t>(maxCanvasH, frameH);
            const auto [effFrameW, effFrameH] = clampDimensionsToPixelCap(
                    static_cast<gint>(frameW), static_cast<gint>(frameH), maxSingleFramePixels);
            const size_t frameBytes = (effFrameW > 0 && effFrameH > 0) ?
                                              static_cast<size_t>(effFrameW) * static_cast<size_t>(effFrameH) * 4ULL :
                                              0ULL;
            if (frameBytes > maxAnimationBytes - cumulativeFrameBytes) {
                cumulativeFrameBytes = maxAnimationBytes;
                if (res.frameCount > 1) {
                    res.budgetExceeded = true;
                }
            } else {
                cumulativeFrameBytes += frameBytes;
            }

            const auto [effCanvasW, effCanvasH] = clampDimensionsToPixelCap(
                    static_cast<gint>(maxCanvasW), static_cast<gint>(maxCanvasH), maxSingleFramePixels);
            const size_t canvasFrameBytes =
                    (effCanvasW > 0 && effCanvasH > 0) ?
                            static_cast<size_t>(effCanvasW) * static_cast<size_t>(effCanvasH) * 4ULL :
                            0ULL;
            if (res.frameCount > 1 && canvasFrameBytes > 0 && res.frameCount > maxAnimationBytes / canvasFrameBytes) {
                res.budgetExceeded = true;
            }

            if (!completeSubBlocks || res.budgetExceeded || res.frameCount >= maxFramesToCount) {
                break;
            }
        } else if (introducer == 0x21U) {  // Extension block
            if (offset >= bytes.size()) {
                break;
            }
            ++offset;  // Extension label
            if (!skipGifSubBlocks(bytes, offset)) {
                break;
            }
        } else {
            // Unknown/corrupt block marker
            break;
        }
    }

    return res;
}

ImageProbeInfo probePng(std::string_view bytes) {
    ImageProbeInfo info;
    const auto spec = findFormatByName("png");
    info.format = spec->format;
    info.formatName = spec->name;
    info.mimeType = spec->mimeType;

    const auto* u = reinterpret_cast<const uint8_t*>(bytes.data());
    size_t offset = 8;
    constexpr size_t MAX_CHUNKS = 1024;
    for (size_t chunkIdx = 0; chunkIdx < MAX_CHUNKS && bytes.size() - offset >= 12; ++chunkIdx) {
        const uint32_t length = readBE32(u + offset);
        const std::string_view chunkType(bytes.data() + offset + 4, 4);
        offset += 8;
        if (static_cast<size_t>(length) > bytes.size() - offset) {
            break;
        }
        const uint8_t* payload = u + offset;
        if (chunkType == "IHDR" && length >= 8) {
            info.width = readBE32(payload);
            info.height = readBE32(payload + 4);
        } else if (chunkType == "acTL" && length >= 8) {
            const uint32_t numFrames = readBE32(payload);
            if (numFrames > 1) {
                info.isAnimated = true;
                info.mimeType = "image/apng";
            }
        } else if (chunkType == "IDAT" || chunkType == "IEND") {
            break;
        }

        if (bytes.size() - offset < 4 || bytes.size() - offset - 4 < static_cast<size_t>(length)) {
            break;
        }
        offset += static_cast<size_t>(length) + 4;  // payload + CRC
    }
    return info;
}

ImageProbeInfo probeWebp(std::string_view bytes) {
    ImageProbeInfo info;
    const auto spec = findFormatByName("webp");
    info.format = spec->format;
    info.formatName = spec->name;
    info.mimeType = spec->mimeType;

    const auto* u = reinterpret_cast<const uint8_t*>(bytes.data());
    size_t offset = 12;
    constexpr size_t MAX_CHUNKS = 256;
    for (size_t chunkIdx = 0; chunkIdx < MAX_CHUNKS && bytes.size() - offset >= 8; ++chunkIdx) {
        const std::string_view fourcc(bytes.data() + offset, 4);
        const uint32_t chunkSize = readLE32(u + offset + 4);
        offset += 8;
        if (static_cast<size_t>(chunkSize) > bytes.size() - offset) {
            break;
        }
        const uint8_t* payload = u + offset;
        if (fourcc == "VP8X" && chunkSize >= 10) {
            if ((payload[0] & 0x02U) != 0) {
                info.isAnimated = true;
            }
            info.width = 1U + readLE24(payload + 4);
            info.height = 1U + readLE24(payload + 7);
        } else if (fourcc == "ANIM") {
            info.isAnimated = true;
        } else if (fourcc == "VP8 " && info.width == 0 && chunkSize >= 10 && payload[3] == 0x9DU &&
                   payload[4] == 0x01U && payload[5] == 0x2AU) {
            info.width = readLE16(payload + 6) & 0x3FFFU;
            info.height = readLE16(payload + 8) & 0x3FFFU;
        } else if (fourcc == "VP8L" && info.width == 0 && chunkSize >= 5 && payload[0] == 0x2FU) {
            const uint32_t bits = readLE32(payload + 1);
            info.width = (bits & 0x3FFFU) + 1U;
            info.height = ((bits >> 14) & 0x3FFFU) + 1U;
        }

        if (info.isAnimated && info.width > 0 && info.height > 0) {
            break;
        }

        const size_t paddedSize = static_cast<size_t>(chunkSize) + (chunkSize & 1U);
        if (paddedSize > bytes.size() - offset) {
            break;
        }
        offset += paddedSize;
    }
    return info;
}

ImageProbeInfo probeSvg(std::string_view bytes) {
    size_t pos = 0;
    if (bytes.size() >= 3 && static_cast<uint8_t>(bytes[0]) == 0xEFU && static_cast<uint8_t>(bytes[1]) == 0xBBU &&
        static_cast<uint8_t>(bytes[2]) == 0xBFU) {
        pos = 3;
    }
    while (pos < bytes.size() && std::isspace(static_cast<unsigned char>(bytes[pos]))) {
        ++pos;
    }
    const std::string_view head = bytes.substr(pos, std::min<size_t>(bytes.size() - pos, 4096));
    if (asciiStartsWithIgnoreCase(head, "<svg")) {
        const auto spec = findFormatByName("svg");
        return {spec->format, spec->name, spec->mimeType, false, 0, 0};
    }
    if (asciiStartsWithIgnoreCase(head, "<?xml") || asciiStartsWithIgnoreCase(head, "<!doctype svg")) {
        for (size_t i = 0; i + 4 <= head.size(); ++i) {
            if (asciiStartsWithIgnoreCase(head.substr(i), "<svg")) {
                const auto spec = findFormatByName("svg");
                return {spec->format, spec->name, spec->mimeType, false, 0, 0};
            }
        }
    }
    return {};
}

class GdkPixbufAnimationSession final: public AnimatedMediaSession {
public:
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GdkPixbufAnimationSession(xoj::util::GObjectSPtr<GdkPixbufAnimation> anim,
                              xoj::util::GObjectSPtr<GdkPixbufAnimationIter> iter,
                              xoj::util::raii::CairoSurfaceSPtr firstFrame, xoj::util::Size<double> naturalSize,
                              gint64 startMonotonicUs):
            animation(std::move(anim)),
            iter(std::move(iter)),
            firstFrame(std::move(firstFrame)),
            currentFrame(this->firstFrame),
            naturalSize(naturalSize),
            startMonotonicUs(startMonotonicUs) {
        if (this->iter) {
            this->lastDelayMs = gdk_pixbuf_animation_iter_get_delay_time(this->iter.get());
            if (this->lastDelayMs >= 0) {
                const int initialDelay = std::max(this->lastDelayMs, 1);
                this->deadlineUs = this->startMonotonicUs + static_cast<gint64>(initialDelay) * 1000LL;
            }
        }
    }

    int getDelayMs(gint64 nowMonotonicUs) const override {
        if (!this->iter || this->lastDelayMs < 0) {
            return -1;
        }
        if (this->deadlineUs <= nowMonotonicUs) {
            return 0;
        }
        const gint64 remainingUs = this->deadlineUs - nowMonotonicUs;
        return static_cast<int>((remainingUs + 999) / 1000);
    }

    std::pair<bool, int> advance(gint64 nowMonotonicUs) override {
        if (!this->iter || this->lastDelayMs < 0) {
            return {false, -1};
        }

        const gint64 clampedNowUs = std::max(nowMonotonicUs, this->startMonotonicUs);
        if (this->deadlineUs > clampedNowUs) {
            const gint64 remainingUs = this->deadlineUs - clampedNowUs;
            return {false, std::max(1, static_cast<int>((remainingUs + 999) / 1000))};
        }

        const gint64 elapsedUs = clampedNowUs - this->startMonotonicUs;
        GTimeVal tv{};
        tv.tv_sec = static_cast<glong>(1 + elapsedUs / 1'000'000);
        tv.tv_usec = static_cast<glong>(elapsedUs % 1'000'000);

        const bool changed = gdk_pixbuf_animation_iter_advance(this->iter.get(), &tv);
        const int delay = gdk_pixbuf_animation_iter_get_delay_time(this->iter.get());
        this->lastDelayMs = delay;

        if (changed) {
            if (GdkPixbuf* pixbuf = gdk_pixbuf_animation_iter_get_pixbuf(this->iter.get())) {
                this->currentFrame = surfaceFromPixbuf(pixbuf);
            }
            if (delay < 0) {
                this->deadlineUs = 0;
                return {true, -1};
            }
            const int nextDelayMs = std::max(delay, 1);
            this->deadlineUs = clampedNowUs + static_cast<gint64>(nextDelayMs) * 1000LL;
            return {true, nextDelayMs};
        }

        if (delay < 0) {
            this->deadlineUs = 0;
            return {false, -1};
        }

        // Never return 0ms when changed == false and the deadline has already elapsed.
        const int retryDelayMs = std::max(delay, 1);
        this->deadlineUs = clampedNowUs + static_cast<gint64>(retryDelayMs) * 1000LL;
        return {false, retryDelayMs};
    }
    G_GNUC_END_IGNORE_DEPRECATIONS

    xoj::util::raii::CairoSurfaceSPtr getCurrentFrame() const override { return this->currentFrame; }
    xoj::util::raii::CairoSurfaceSPtr getFirstFrame() const override { return this->firstFrame; }
    xoj::util::Size<double> getNaturalSize() const override { return this->naturalSize; }

private:
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    xoj::util::GObjectSPtr<GdkPixbufAnimation> animation;
    xoj::util::GObjectSPtr<GdkPixbufAnimationIter> iter;
    G_GNUC_END_IGNORE_DEPRECATIONS
    xoj::util::raii::CairoSurfaceSPtr firstFrame;
    xoj::util::raii::CairoSurfaceSPtr currentFrame;
    xoj::util::Size<double> naturalSize{};
    gint64 startMonotonicUs = 0;
    gint64 deadlineUs = 0;
    int lastDelayMs = -1;
};

struct LoaderBudgetState {
    size_t maxSingleFramePixels = DEFAULT_MAX_SINGLE_FRAME_PIXELS;
    size_t maxAnimationBytes = DEFAULT_MAX_ANIMATION_BYTES;
    size_t decodedFrames = 0;
    size_t cumulativeBytes = 0;
    bool budgetExceeded = false;
};

void onSizePrepared(GdkPixbufLoader* self, gint width, gint height, gpointer userData) {
    auto* st = static_cast<LoaderBudgetState*>(userData);
    if (width <= 0 || height <= 0) {
        g_warning("ImageCodec: non-positive width/height (%d x %d)", width, height);
        return;
    }
    const auto [cappedW, cappedH] = clampDimensionsToPixelCap(width, height, st->maxSingleFramePixels);
    if (cappedW != width || cappedH != height) {
        g_warning("Trying to open an image too big %d x %d. Resizing it to %d x %d", width, height, cappedW, cappedH);
        gdk_pixbuf_loader_set_size(self, cappedW, cappedH);
    }
}

void onAreaPrepared(GdkPixbufLoader* self, gpointer userData) {
    auto* st = static_cast<LoaderBudgetState*>(userData);
    GdkPixbuf* pb = gdk_pixbuf_loader_get_pixbuf(self);
    if (!pb) {
        return;
    }
    const int w = gdk_pixbuf_get_width(pb);
    const int h = gdk_pixbuf_get_height(pb);
    if (w <= 0 || h <= 0) {
        return;
    }
    const size_t frameBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4ULL;
    ++st->decodedFrames;
    st->cumulativeBytes += frameBytes;
    if (st->decodedFrames > 1 && st->cumulativeBytes > st->maxAnimationBytes) {
        st->budgetExceeded = true;
    }
}

DecodedImageResult runPixbufLoader(std::string_view streamBytes, size_t maxSingleFramePixels, size_t maxAnimationBytes,
                                   gint64 startMonotonicUs, bool allowAnimation) {
    DecodedImageResult result;
    LoaderBudgetState budget{maxSingleFramePixels, maxAnimationBytes};

    xoj::util::GObjectSPtr<GdkPixbufLoader> loader(gdk_pixbuf_loader_new(), xoj::util::adopt);
    g_signal_connect(loader.get(), "size-prepared", G_CALLBACK(onSizePrepared), &budget);
    g_signal_connect(loader.get(), "area-prepared", G_CALLBACK(onAreaPrepared), &budget);

    constexpr size_t CHUNK_SIZE = 64ULL * 1024ULL;
    size_t offset = 0;
    GError* err = nullptr;
    while (offset < streamBytes.size()) {
        const size_t n = std::min(CHUNK_SIZE, streamBytes.size() - offset);
        if (!gdk_pixbuf_loader_write(loader.get(), reinterpret_cast<const guchar*>(streamBytes.data() + offset), n,
                                     &err)) {
            if (budget.budgetExceeded && gdk_pixbuf_loader_get_pixbuf(loader.get()) != nullptr) {
                g_clear_error(&err);
                break;
            }
            std::string msg = std::string(_("Failed to load image")) + "\n" + _("Error: ") +
                              (err ? err->message : _("Unrecoverable error"));
            g_clear_error(&err);
            result.error = std::move(msg);
            return result;
        }
        offset += n;
        if (budget.budgetExceeded) {
            break;
        }
    }

    if (!gdk_pixbuf_loader_close(loader.get(), &err)) {
        if (budget.budgetExceeded && gdk_pixbuf_loader_get_pixbuf(loader.get()) != nullptr) {
            g_clear_error(&err);
        } else {
            std::string msg = std::string(_("Failed to close image stream")) + "\n" + _("Error: ") +
                              (err ? err->message : _("Unrecoverable error"));
            g_clear_error(&err);
            result.error = std::move(msg);
            return result;
        }
    }

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GdkPixbufAnimation* loadedAnimation = gdk_pixbuf_loader_get_animation(loader.get());
    if (allowAnimation && !budget.budgetExceeded && loadedAnimation &&
        !gdk_pixbuf_animation_is_static_image(loadedAnimation)) {
        const int animW = gdk_pixbuf_animation_get_width(loadedAnimation);
        const int animH = gdk_pixbuf_animation_get_height(loadedAnimation);
        const size_t perFrameBytes =
                (animW > 0 && animH > 0) ? static_cast<size_t>(animW) * static_cast<size_t>(animH) * 4ULL : 0;

        if (perFrameBytes > 0 && perFrameBytes * 2ULL > maxAnimationBytes) {
            // Even a 2-frame animation exceeds the cumulative budget; degrade to static first frame.
            GdkPixbuf* staticPb = gdk_pixbuf_animation_get_static_image(loadedAnimation);
            if (!staticPb) {
                staticPb = gdk_pixbuf_loader_get_pixbuf(loader.get());
            }
            if (!staticPb) {
                result.error = std::string(_("Failed to load image")) + "\n" + _("Image contains no frames");
                return result;
            }
            xoj::util::GObjectSPtr<GdkPixbuf> oriented(gdk_pixbuf_apply_embedded_orientation(staticPb),
                                                       xoj::util::adopt);
            result.naturalSize = xoj::util::Size<double>(gdk_pixbuf_get_width(oriented.get()),
                                                         gdk_pixbuf_get_height(oriented.get()));
            result.firstFrame = surfaceFromPixbuf(oriented.get());
            return result;
        }

        xoj::util::GObjectSPtr<GdkPixbufAnimation> anim(loadedAnimation, xoj::util::ref);
        GTimeVal startTv{1, 0};
        xoj::util::GObjectSPtr<GdkPixbufAnimationIter> iter(gdk_pixbuf_animation_get_iter(anim.get(), &startTv),
                                                            xoj::util::adopt);
        GdkPixbuf* frame0 = iter ? gdk_pixbuf_animation_iter_get_pixbuf(iter.get()) : nullptr;
        if (!frame0) {
            frame0 = gdk_pixbuf_animation_get_static_image(anim.get());
        }
        if (!frame0) {
            result.error = std::string(_("Failed to load image")) + "\n" + _("Image contains no frames");
            return result;
        }

        result.naturalSize = xoj::util::Size<double>(animW > 0 ? animW : gdk_pixbuf_get_width(frame0),
                                                     animH > 0 ? animH : gdk_pixbuf_get_height(frame0));
        result.firstFrame = surfaceFromPixbuf(frame0);
        if (iter) {
            result.animationSession = std::make_unique<GdkPixbufAnimationSession>(
                    std::move(anim), std::move(iter), result.firstFrame, result.naturalSize, startMonotonicUs);
        }
        return result;
    }

    GdkPixbuf* tmp = gdk_pixbuf_loader_get_pixbuf(loader.get());
    if (!tmp && loadedAnimation) {
        tmp = gdk_pixbuf_animation_get_static_image(loadedAnimation);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS

    if (!tmp) {
        result.error = std::string(_("Failed to load image")) + "\n" + _("Image contains no frames");
        return result;
    }

    xoj::util::GObjectSPtr<GdkPixbuf> pixbuf(gdk_pixbuf_apply_embedded_orientation(tmp), xoj::util::adopt);
    result.naturalSize =
            xoj::util::Size<double>(gdk_pixbuf_get_width(pixbuf.get()), gdk_pixbuf_get_height(pixbuf.get()));
    result.firstFrame = surfaceFromPixbuf(pixbuf.get());
    return result;
}

}  // namespace

std::optional<ImageFormatSpec> findFormatByMime(std::string_view mime) {
    if (const auto semi = mime.find(';'); semi != std::string_view::npos) {
        mime = mime.substr(0, semi);
    }
    while (!mime.empty() && std::isspace(static_cast<unsigned char>(mime.front()))) {
        mime.remove_prefix(1);
    }
    while (!mime.empty() && std::isspace(static_cast<unsigned char>(mime.back()))) {
        mime.remove_suffix(1);
    }
    for (const auto& spec: FORMAT_SPECS) {
        if (asciiEqualsIgnoreCase(spec.mimeType, mime)) {
            return spec;
        }
        for (const auto alias: spec.mimeAliases) {
            if (asciiEqualsIgnoreCase(alias, mime)) {
                return spec;
            }
        }
    }
    return std::nullopt;
}

std::optional<ImageFormatSpec> findFormatByExtension(std::string_view filenameOrExt) {
    if (filenameOrExt.empty()) {
        return std::nullopt;
    }
    const size_t dotPos = filenameOrExt.rfind('.');
    std::string_view ext = (dotPos != std::string_view::npos) ? filenameOrExt.substr(dotPos) : filenameOrExt;
    for (const auto& spec: FORMAT_SPECS) {
        for (const auto candidate: spec.extensions) {
            if (asciiEqualsIgnoreCase(candidate, ext)) {
                return spec;
            }
        }
    }
    return std::nullopt;
}

std::optional<ImageFormatSpec> findFormatByName(std::string_view name) {
    for (const auto& spec: FORMAT_SPECS) {
        if (asciiEqualsIgnoreCase(spec.name, name)) {
            return spec;
        }
    }
    return std::nullopt;
}

bool isSupportedImageExtension(std::string_view filenameOrExt) {
    return findFormatByExtension(filenameOrExt).has_value();
}

std::span<const char* const> supportedClipboardImageMimes() { return CLIPBOARD_MIMES; }

ImageProbeInfo probeEncodedImage(std::string_view bytes) {
    if (bytes.empty()) {
        return {};
    }

    // PNG / APNG
    if (bytes.size() >= 8 && std::memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) == 0) {
        return probePng(bytes);
    }

    // GIF87a / GIF89a
    if (bytes.size() >= 6 && (bytes.starts_with("GIF87a") || bytes.starts_with("GIF89a"))) {
        const auto spec = findFormatByName("gif");
        const GifFrameInspection gif = inspectGifContainer(bytes, 2);
        return {spec->format, spec->name, spec->mimeType, gif.frameCount >= 2, gif.logicalWidth, gif.logicalHeight};
    }

    // JPEG
    if (bytes.size() >= 3 && static_cast<uint8_t>(bytes[0]) == 0xFFU && static_cast<uint8_t>(bytes[1]) == 0xD8U &&
        static_cast<uint8_t>(bytes[2]) == 0xFFU) {
        const auto spec = findFormatByName("jpeg");
        return {spec->format, spec->name, spec->mimeType, false, 0, 0};
    }

    // WebP (RIFF....WEBP)
    if (bytes.size() >= 12 && bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WEBP") {
        return probeWebp(bytes);
    }

    // BMP
    if (bytes.size() >= 26 && bytes[0] == 'B' && bytes[1] == 'M') {
        const auto spec = findFormatByName("bmp");
        const auto* u = reinterpret_cast<const uint8_t*>(bytes.data());
        uint32_t w = 0;
        uint32_t h = 0;
        const uint32_t dibSize = readLE32(u + 14);
        if (dibSize >= 40) {
            const int32_t rawW = static_cast<int32_t>(readLE32(u + 18));
            const int32_t rawH = static_cast<int32_t>(readLE32(u + 22));
            if (rawW > 0 && rawH != 0) {
                w = static_cast<uint32_t>(rawW);
                h = static_cast<uint32_t>(rawH < 0 ? -static_cast<int64_t>(rawH) : static_cast<int64_t>(rawH));
            }
        }
        return {spec->format, spec->name, spec->mimeType, false, w, h};
    }

    // TIFF
    if (bytes.size() >= 4 && (bytes.starts_with("II\x2A\x00") || bytes.starts_with("MM\x00\x2A"))) {
        const auto spec = findFormatByName("tiff");
        return {spec->format, spec->name, spec->mimeType, false, 0, 0};
    }

    // ICO
    if (bytes.size() >= 6 && std::memcmp(bytes.data(), "\x00\x00\x01\x00", 4) == 0) {
        const auto spec = findFormatByName("ico");
        return {spec->format, spec->name, spec->mimeType, false, 0, 0};
    }

    // SVG
    if (auto svg = probeSvg(bytes); svg.isKnown()) {
        return svg;
    }

    return {};
}

xoj::util::raii::CairoSurfaceSPtr surfaceFromPixbuf(GdkPixbuf* pixbuf) {
    xoj_assert(pixbuf != nullptr);
    xoj::util::raii::CairoSurfaceSPtr res(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, gdk_pixbuf_get_width(pixbuf),
                                                                     gdk_pixbuf_get_height(pixbuf)),
                                          xoj::util::adopt);
    xoj_assert(res);

    // Paint the pixbuf onto the surface manually instead of using gdk_cairo_surface_create_from_pixbuf
    // since the latter does not work in CLI mode.
    cairo_t* cr = cairo_create(res.get());
    gdk_cairo_set_source_pixbuf(cr, pixbuf, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    return res;
}

DecodedImageResult decodeEncodedImage(const std::shared_ptr<const std::string>& encodedBytes,
                                      const ImageProbeInfo& probeInfo, size_t maxSingleFramePixels,
                                      size_t maxAnimationBytes, gint64 startMonotonicUs) {
    if (!encodedBytes || encodedBytes->empty()) {
        DecodedImageResult res;
        res.error = std::string(_("Failed to load image")) + "\n" + _("Image has no data");
        return res;
    }

    const std::string_view bytes(*encodedBytes);

    // Pre-decode cumulative frame budget check for GIF containers so crafted multi-frame GIFs never
    // trigger unbounded GdkPixbufAnimation frame allocation (even with 0x0 or 1x1 logical screens).
    if (probeInfo.format == ImageFormat::Gif && probeInfo.isAnimated) {
        constexpr size_t MAX_INSPECT_FRAMES = 65536;
        const GifFrameInspection gif =
                inspectGifContainer(bytes, MAX_INSPECT_FRAMES, maxSingleFramePixels, maxAnimationBytes);
        if (gif.frameCount > 1 && gif.budgetExceeded) {
            g_warning("Animated GIF frame budget exceeded (%zu+ frames > %zu bytes); "
                      "degrading to static first frame",
                      gif.frameCount, maxAnimationBytes);
            if (gif.firstFrameEndOffset > 0 && gif.firstFrameEndOffset <= bytes.size()) {
                std::string firstFrameGif;
                firstFrameGif.reserve(gif.firstFrameEndOffset + 1);
                firstFrameGif.append(bytes.substr(0, gif.firstFrameEndOffset));
                firstFrameGif.push_back('\x3B');
                return runPixbufLoader(firstFrameGif, maxSingleFramePixels, maxAnimationBytes, startMonotonicUs, false);
            }
            return runPixbufLoader(bytes, maxSingleFramePixels, maxAnimationBytes, startMonotonicUs, false);
        }
    }

    return runPixbufLoader(bytes, maxSingleFramePixels, maxAnimationBytes, startMonotonicUs, true);
}

}  // namespace xoj::media
