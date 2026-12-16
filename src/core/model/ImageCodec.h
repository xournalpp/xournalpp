/*
 * Xournal++
 *
 * Media format registry, container probing, and animation decoder abstraction
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>

#include "util/Size.h"
#include "util/raii/CairoWrappers.h"

namespace xoj::media {

inline constexpr size_t DEFAULT_MAX_SINGLE_FRAME_PIXELS = size_t{1} << 25;         ///< 32M pixels per frame
inline constexpr size_t DEFAULT_MAX_ANIMATION_BYTES = 64ULL * 1024ULL * 1024ULL;  ///< 64 MiB cumulative frame budget

enum class ImageFormat {
    Unknown = 0,
    Png,
    Jpeg,
    Gif,
    Webp,
    Bmp,
    Svg,
    Tiff,
    Ico,
};

struct ImageFormatSpec {
    ImageFormat format = ImageFormat::Unknown;
    std::string_view name;
    std::string_view mimeType;
    std::span<const std::string_view> mimeAliases;
    std::span<const std::string_view> extensions;
    bool supportsAnimation = false;
};

struct ImageProbeInfo {
    ImageFormat format = ImageFormat::Unknown;
    std::string_view formatName;
    std::string_view mimeType;
    bool isAnimated = false;
    uint32_t width = 0;   ///< Container header width if cheaply parsed (0 if unknown / orientation-dependent)
    uint32_t height = 0;  ///< Container header height if cheaply parsed (0 if unknown / orientation-dependent)

    constexpr bool isKnown() const { return format != ImageFormat::Unknown; }
};

/// Centralized format lookup helpers
std::optional<ImageFormatSpec> findFormatByMime(std::string_view mime);
std::optional<ImageFormatSpec> findFormatByExtension(std::string_view filenameOrExt);
std::optional<ImageFormatSpec> findFormatByName(std::string_view name);
bool isSupportedImageExtension(std::string_view filenameOrExt);

/// Priority-ordered, null-terminated MIME type literals supported for clipboard image paste.
std::span<const char* const> supportedClipboardImageMimes();

/// Lightweight zero-pixel-decode container sniffing (magic bytes, dimensions, animation flags/blocks).
ImageProbeInfo probeEncodedImage(std::string_view bytes);

/// Converts a GdkPixbuf into an ARGB32 Cairo image surface (CLI-safe).
xoj::util::raii::CairoSurfaceSPtr surfaceFromPixbuf(GdkPixbuf* pixbuf);

/// Per-instance animated playback session driven solely on a monotonic microsecond clock.
class AnimatedMediaSession {
public:
    virtual ~AnimatedMediaSession() = default;

    /// Returns milliseconds until next frame (0 if deadline has elapsed, -1 if animation ended/inactive).
    virtual int getDelayMs(gint64 nowMonotonicUs) const = 0;

    /// Advances playback to `nowMonotonicUs`. Returns {frameChanged, nextDelayMs}.
    /// When active, `nextDelayMs` is always >= 1 (never returns 0ms on `changed == false` with expired deadline).
    virtual std::pair<bool, int> advance(gint64 nowMonotonicUs) = 0;

    /// Current playback frame surface.
    virtual xoj::util::raii::CairoSurfaceSPtr getCurrentFrame() const = 0;

    /// Deterministic static first frame surface (never modified by `advance`).
    virtual xoj::util::raii::CairoSurfaceSPtr getFirstFrame() const = 0;

    virtual xoj::util::Size<double> getNaturalSize() const = 0;
};

struct DecodedImageResult {
    xoj::util::raii::CairoSurfaceSPtr firstFrame;
    xoj::util::Size<double> naturalSize{};
    std::unique_ptr<AnimatedMediaSession> animationSession;
    std::optional<std::string> error;
};

/// Decodes encoded image bytes into a deterministic static first frame plus an optional per-instance
/// animated playback session, enforcing per-frame pixel and cumulative multi-frame byte budgets.
DecodedImageResult decodeEncodedImage(const std::shared_ptr<const std::string>& encodedBytes,
                                      const ImageProbeInfo& probeInfo,
                                      size_t maxSingleFramePixels = DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                      size_t maxAnimationBytes = DEFAULT_MAX_ANIMATION_BYTES,
                                      gint64 startMonotonicUs = g_get_monotonic_time());

}  // namespace xoj::media
