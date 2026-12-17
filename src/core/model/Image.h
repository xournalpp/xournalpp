/*
 * Xournal++
 *
 * An Image on the document
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>      // for size_t
#include <memory>       // for shared_ptr, unique_ptr
#include <mutex>        // for mutex
#include <optional>     // for optional
#include <string>       // for string
#include <string_view>  // for string_view
#include <utility>      // for pair

#include <gdk-pixbuf/gdk-pixbuf.h>  // for GdkPixbufFormat, GdkPixbuf
#include <glib.h>                   // for gint64

#include "model/ImageCodec.h"
#include "util/raii/CairoWrappers.h"

#include "RectangularElement.h"

class ObjectInputStream;
class ObjectOutputStream;


class Image: public RectangularElement {
public:
    Image();
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    Image(Image&&) = delete;
    Image& operator=(Image&&) = delete;
    virtual ~Image();

public:
    /// Set the image data by copying the data from the provided string_view.
    void setImage(std::string_view data);

    /// Set the image data by moving the data.
    void setImage(std::string&& data);

    /// Set the image data by copying the data from the provided pixbuf.
    ///
    /// \deprecated Pass the raw image data instead.
    [[deprecated]] void setImage(GdkPixbuf* img);

    /// Set known natural pixel dimensions from document metadata without decoding pixels.
    void setNaturalSize(xoj::util::Size<double> size);
    bool hasNaturalSize() const;

    /// The image is rendered lazily by default; call this method to render it.
    /// Returns std::nullopt on success, an error message on failure.
    std::optional<std::string> renderBuffer(size_t maxSingleFramePixels = xoj::media::DEFAULT_MAX_SINGLE_FRAME_PIXELS,
                                            size_t maxAnimationBytes = xoj::media::DEFAULT_MAX_ANIMATION_BYTES) const;

    /// Returns true if a decoded pixel surface is currently cached.
    bool isDecoded() const;

    /// Returns a reference to the current rendered image surface (advances with animation playback).
    xoj::util::raii::CairoSurfaceSPtr getImage() const;

    /// Returns a deterministic reference to frame 0 / static image surface (never modified by playback).
    xoj::util::raii::CairoSurfaceSPtr getStaticImage() const;

    bool isAnimated() const;
    int getAnimationDelay() const;
    int getAnimationDelayAt(gint64 nowMonotonicUs) const;
    std::pair<bool, int> advanceAnimation() const;
    std::pair<bool, int> advanceAnimationAt(gint64 nowMonotonicUs) const;

    auto clone() const -> ElementPtr override;

    bool hasData() const;

    /// Return a pointer to the raw data. Immutable for the lifetime of the shared payload.
    const unsigned char* getRawData() const;

    /// Return the length of the raw data.
    size_t getRawDataLength() const;

    /// Returns the raw data.
    inline const std::string& getBinaryData() const { return *data; }

    /// Returns a shared handle to the immutable encoded bytes (zero-copy sharing with clones/SaveHandler).
    inline const std::shared_ptr<const std::string>& getSharedData() const { return data; }

    const xoj::media::ImageProbeInfo& getProbeInfo() const { return probeInfo; }
    std::string_view getImageFormatName() const { return probeInfo.formatName; }
    std::string_view getMimeType() const { return probeInfo.mimeType; }

    [[maybe_unused]] GdkPixbufFormat* getImageFormat() const;

public:
    // Serialize interface
    void serialize(ObjectOutputStream& out) const override;
    void readSerialized(ObjectInputStream& in) override;

private:
    void calcSize() const override;
    std::optional<std::string> renderBufferLocked(size_t maxSingleFramePixels, size_t maxAnimationBytes,
                                                  gint64 startMonotonicUs = g_get_monotonic_time()) const;

private:
    mutable std::mutex stateMutex;

    /// Deterministic static / first-frame surface.
    mutable xoj::util::raii::CairoSurfaceSPtr staticImage;

    /// Per-instance animated playback session (never shared across clones).
    mutable std::unique_ptr<xoj::media::AnimatedMediaSession> animationSession;

    mutable bool hasAttemptedDecode = false;
    mutable bool naturalSizeKnown = false;

    /// Lazily resolved GdkPixbufFormat cache for legacy callers.
    mutable GdkPixbufFormat* format = nullptr;

    xoj::media::ImageProbeInfo probeInfo{};
    std::shared_ptr<const std::string> data;
};
