/*
 * Xournal++
 *
 * Abstract interface for usage by the file parsers to be implemented by classes
 * constructing a Document.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "model/BackgroundOrientation.h"
#include "model/XojPage.h"
#include "util/Color.h"

#include "filesystem.h"

class LineStyle;
class PageType;
class Point;
class StrokeCapStyle;
class StrokeTool;
class TextAlignment;

namespace xoj::util {
struct Matrix;
template <typename T>
struct Size;
}  // namespace xoj::util

class DocumentBuilderInterface {
public:
    DocumentBuilderInterface() = default;
    virtual ~DocumentBuilderInterface() = default;

    virtual void addDocument(std::u8string creator, int fileVersion) = 0;
    virtual void finalizeDocument() = 0;
    virtual void addPage(double width, double height) = 0;
    virtual void finalizePage() = 0;
    virtual void addAudioAttachment(const fs::path& filename) = 0;
    virtual void setBgName(const std::string& name) = 0;
    virtual void setBgOrient(BackgroundOrientation bgorient) = 0;
    virtual void setBgSolid(const PageType& bg, Color color) = 0;
    virtual void setBgPixmap(bool attach, const fs::path& filename) = 0;
    virtual void setBgPixmapCloned(size_t pageNr) = 0;
    virtual void setBgPdf(size_t pageno) = 0;
    virtual void loadBgPdf(bool attach, const fs::path& filename) = 0;
    virtual void addLayer(const std::optional<std::string_view>& name) = 0;
    virtual void finalizeLayer() = 0;
    virtual void addStroke(StrokeTool tool, Color color, double width, int fill, StrokeCapStyle capStyle,
                           const LineStyle& lineStyle, fs::path filename, size_t timestamp) = 0;
    virtual void setStrokePoints(std::vector<Point> pointVector, bool hasPressure) = 0;
    virtual void finalizeStroke() = 0;
    virtual void addText(std::string font, double size, xoj::util::Matrix matrix, Color color,
                         std::optional<double> wrap, std::optional<TextAlignment> align, bool justify,
                         fs::path filename, size_t timestamp) = 0;
    virtual void setTextContents(std::string contents) = 0;
    virtual void finalizeText() = 0;
    virtual void addImageLegacy(double left, double top, double right, double bottom,
                                std::optional<xoj::util::Size<double>> size) = 0;
    virtual void addImage(xoj::util::Matrix matrix) = 0;
    virtual void setImageData(std::string data) = 0;
    virtual void setImageAttachment(const fs::path& filename) = 0;
    virtual void finalizeImage() = 0;
    virtual void addTexImageLegacy(double left, double top, double right, double bottom, std::string text,
                                   std::optional<xoj::util::Size<double>> size) = 0;
    virtual void addTexImage(xoj::util::Matrix matrix, std::string text) = 0;
    virtual void setTexImageData(std::string data) = 0;
    virtual void setTexImageAttachment(const fs::path& filename) = 0;
    virtual void finalizeTexImage() = 0;
    virtual void addLink(TextAlignment align, std::string font, double size, xoj::util::Matrix matrix, Color color,
                         std::string url) = 0;
    virtual void setLinkContent(std::string contents) = 0;
    virtual void finalizeLink() = 0;

    /**
     * Store an error for retrieval through `getErrorMessages()` and print it
     * to the console as a warning.
     */
    virtual void logError(const std::string& error) = 0;
};
