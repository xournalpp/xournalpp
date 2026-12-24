#include "control/xojfile/XmlParser.h"

#include <algorithm>    // for all_of
#include <cctype>       // for isspace
#include <cstddef>      // for size_t
#include <ranges>       // for all_of, reverse_view
#include <stdexcept>    // for domain_error
#include <string>       // for stod, string
#include <string_view>  // for string_view
#include <utility>      // for move
#include <vector>       // for vector

#include <glib.h>        // for GMarkupParseContext, g_warning...
#include <glibconfig.h>  // for gsize

#include "control/pagetype/PageTypeHandler.h"          // for PageTypeHandler
#include "control/xojfile/DocumentBuilderInterface.h"  // for DocumentBuilderInterface
#include "control/xojfile/XmlAttrs.h"                  // for XmlAttrs
#include "control/xojfile/XmlParserHelper.h"           // for getAttrib...
#include "control/xojfile/XmlTags.h"                   // for XmlTags
#include "model/BackgroundOrientation.h"               // for BackgroundOrientation
#include "model/PageType.h"                            // for PageType
#include "model/Point.h"                               // for Point
#include "model/Stroke.h"                              // for StrokeTool, StrokeCapStyle
#include "model/TextAlignment.h"                       // for TextAlignment
#include "util/Assert.h"                               // for xoj_assert
#include "util/Color.h"                                // for Color
#include "util/EnumIndexedArray.h"                     // for EnumIndexedArray
#include "util/Matrix.h"                               // for Matrix
#include "util/Size.h"                                 // for Size
#include "util/StringUtils.h"                          // for ellipsize
#include "util/i18n.h"                                 // for FS, _F, _
#include "util/utf8_view.h"                            // for xoj::util::utf8

#include "filesystem.h"  // for path


static constexpr auto& TAG_NAMES = xoj::xml_tags::NAMES;
using TagType = xoj::xml_tags::Type;


static auto isAllWhitespace(std::string_view string) -> bool {
    return std::ranges::all_of(string, [](unsigned char ch) -> bool { return std::isspace(ch); });
}

/**
 * Attempt parsing a double and print parsing error warnings
 *
 * Skips any leading whitespace, and reads a double from a string. When the end
 * of the string is reached before a value was parsed, the function returns
 * false. If a parsing error occured, the function prints an error message and
 * returns false.
 *
 * When available, we use std::from_chars, because it is about 10x faster than
 * streams and about 5x faster than g_ascii_strtod.
 *
 * @param it    Pointer to the beginning of the string, modified to point to the
 *              first unparsed character
 * @param end   Pointer to one character past the end of the string
 * @param value Output parameter for the parsed value
 * @return True if parsing was successful, false if no text is left in string or
 *         an error occured
 */
static auto parseDouble(const char*& it, const char* end, double& value) -> bool {
    // Skip any leading whitespace
    while (it != end && (*it == ' ' || *it == '\n')) {
        ++it;
    }

    // Return false if reached end of string
    if (it == end) {
        return false;
    }

    try {
        value = XmlParserHelper::parseNumeric<double>(it, end);
        return true;
    } catch (const std::domain_error& e) {
        g_warning("XML parser: Error parsing a double:\n"
                  "\"%s\"\n"
                  "Remaining string: \"%s\"",
                  e.what(), StringUtils::ellipsize(std::string_view{it, end}).c_str());
        return false;
    }
}

static auto getMatrix(const XmlParserHelper::AttributeMap& attributeMap) -> std::optional<xoj::util::Matrix> {
    const auto sv = XmlParserHelper::getAttrib<std::string_view>(xoj::xml_attrs::MATRIX_STR, attributeMap);
    if (!sv) {
        return std::nullopt;
    }
    auto it = sv->data();
    auto end = sv->data() + sv->size();

    xoj::util::Matrix m;
    bool success = parseDouble(it, end, m.xx) && parseDouble(it, end, m.yx) && parseDouble(it, end, m.xy) &&
                   parseDouble(it, end, m.yy) && parseDouble(it, end, m.shift.x) && parseDouble(it, end, m.shift.y);
    return success ? std::make_optional(m) : std::nullopt;
}

static auto getNaturalSize(const XmlParserHelper::AttributeMap& attributeMap)
        -> std::optional<xoj::util::Size<double>> {
    const auto sv = XmlParserHelper::getAttrib<std::string_view>(xoj::xml_attrs::NATURAL_SIZE_STR, attributeMap);
    if (!sv) {
        return std::nullopt;
    }
    auto it = sv->data();
    auto end = sv->data() + sv->size();

    xoj::util::Size<double> s;
    bool success = parseDouble(it, end, s.width) && parseDouble(it, end, s.height);
    return success ? std::make_optional(s) : std::nullopt;
}

void XmlParser::parserStartElement(GMarkupParseContext* context, const gchar* elementName, const gchar** attributeNames,
                                   const gchar** attributeValues, gpointer userdata, GError** error) {
    auto self = static_cast<XmlParser*>(userdata);
    xoj_assert(self);

    const auto tagType = self->getTagType(elementName | xoj::util::utf8);

    // Check for unknown tags
    if (tagType == TagType::UNKNOWN) {
        if (!self->lastValidTag) {
            if (!self->hierarchy.empty()) {
                self->builder.logError(
                        FS(_F("Ignoring unexpected {1} tag inside unrecognized document structure") % elementName));
            }
            // If the hierarchy is empty, we will attempt parsing it anyways
        } else {
            self->builder.logError(
                    FS(_F("Ignoring unexpected {1} tag under {2}") % elementName % TAG_NAMES[*self->lastValidTag]));
        }
    }

    // Call parsing function
    if (parsingTable[tagType].start) {
        const auto attributes = XmlParserHelper::AttributeMap{attributeNames, attributeValues};
        (self->*parsingTable[tagType].start)(attributes);
    }

    self->hierarchy.push_back(tagType);
    if (tagType != TagType::UNKNOWN) {
        self->lastValidTag = tagType;
    }
}

void XmlParser::parserEndElement(GMarkupParseContext* context, const gchar* elementName, gpointer userdata,
                                 GError** error) {
    auto self = static_cast<XmlParser*>(userdata);
    xoj_assert(self);

    // GMarkup should have already risen an error if there was an error in the document structure.
    xoj_assert(!self->hierarchy.empty());
    xoj_assert(TAG_NAMES[self->hierarchy.back()] == xoj::util::utf8(elementName) ||
               self->hierarchy.back() == TagType::UNKNOWN);
    self->closeTopTag();
}

void XmlParser::parserText(GMarkupParseContext* context, const gchar* text, gsize textLen, gpointer userdata,
                           GError** error) {
    auto self = static_cast<XmlParser*>(userdata);
    xoj_assert(self);

    const auto textSV = std::string_view{text, textLen};

    // GMarkup should have risen an error for text at document root
    xoj_assert(!self->hierarchy.empty());
    const auto tagType = self->hierarchy.back();

    if (self->parsingTable[tagType].text) {
        // Text may come in separated chunks only if it contains comments or other
        // special instances starting with '<', which we do not expect. This means
        // we always get the whole text in a single callback.
        // There is no hard guarantee for this, but it has long been the status-quo.
        // See also https://gitlab.gnome.org/GNOME/glib/issues/3772
        (self->*parsingTable[tagType].text)(textSV);
    } else if (tagType != TagType::TITLE && tagType != TagType::PREVIEW && tagType != TagType::UNKNOWN &&
               !isAllWhitespace(textSV)) {
        self->builder.logError(
                FS(_F("Unexpected text in {1} node: \"{2}\"") % TAG_NAMES[tagType] % StringUtils::ellipsize(textSV)));
    }
}


XmlParser::XmlParser(DocumentBuilderInterface& builder): builder(builder) {}

void XmlParser::closeOpenNodes() {
    while (!this->hierarchy.empty()) {
        closeTopTag();
    }
}


void XmlParser::parseUnknownTag(const XmlParserHelper::AttributeMap& attributeMap) {
    if (this->hierarchy.empty()) {
        // Unknown tag at document root. Assume it's another application (like Xournal++ or MrWriter) that has
        // its own tag name, but a similar structure. Attempt parsing anyways.
        this->builder.addDocument(u8"Unknown", 1);
        g_warning("XML parser: Attempting to parse unknown document type");
    }
}

void XmlParser::parseXournalTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto optCreator = XmlParserHelper::getAttrib<c_string_utf8_view>(xoj::xml_attrs::CREATOR_STR, attributeMap);
    std::u8string creator;
    if (optCreator) {
        creator = optCreator->str();
    } else {
        // Compatibility: the creator attribute exists since 7017b71. Before that, only a version string was written
        const auto optVersion = XmlParserHelper::getAttrib<string_utf8_view>(xoj::xml_attrs::VERSION_STR, attributeMap);
        if (optVersion) {
            creator = u8"Xournal ";
            creator.append(optVersion->begin(), optVersion->end());
        } else {
            creator = u8"Unknown";
        }
    }

    const auto fileVersion =
            XmlParserHelper::getAttribMandatory<int>(xoj::xml_attrs::FILEVERSION_STR, attributeMap, 1,
                                                     /*do not warn: attribute does not exist in zip files*/ false);

    this->builder.addDocument(std::move(creator), fileVersion);
}

void XmlParser::parseMrWriterTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto optVersion = XmlParserHelper::getAttrib<string_utf8_view>(xoj::xml_attrs::VERSION_STR, attributeMap);
    std::u8string creator;
    if (optVersion) {
        creator = u8"MrWriter ";
        creator.append(optVersion->begin(), optVersion->end());
    } else {
        creator = u8"Unknown";
    }

    this->builder.addDocument(std::move(creator), 1);
}

void XmlParser::parsePageTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto width = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::WIDTH_STR, attributeMap);
    const auto height = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::HEIGHT_STR, attributeMap);

    this->builder.addPage(width, height);
}

void XmlParser::parseAudioTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto filename =
            XmlParserHelper::getAttribMandatory<fs::path>(xoj::xml_attrs::AUDIO_FILENAME_STR, attributeMap);

    this->builder.addAudioAttachment(filename);
}

void XmlParser::parseBackgroundTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto name = XmlParserHelper::getAttrib<std::string_view>(xoj::xml_attrs::NAME_STR, attributeMap);
    using xoj::xml_attrs::BackgroundType;
    const auto optType = XmlParserHelper::getAttrib<BackgroundType>(xoj::xml_attrs::TYPE_STR, attributeMap);

    int bgorient = XmlParserHelper::getAttribMandatory<int>(xoj::xml_attrs::BACKGROUND_ORIENTATION_STR, attributeMap, 0,
                                                            false);

    if (bgorient < 0 || bgorient > 3) {
        bgorient = 0;
    }
    if (bgorient) {
        this->builder.setBgOrient(static_cast<BackgroundOrientation>(bgorient));
    }
    if (name) {
        this->builder.setBgName(std::string{*name});
    }
    if (optType) {
        switch (*optType) {
            case BackgroundType::SOLID:
                parseBgSolid(attributeMap);
                break;
            case BackgroundType::PIXMAP:
                parseBgPixmap(attributeMap);
                break;
            case BackgroundType::PDF:
                parseBgPdf(attributeMap);
                break;
            default:
                xoj_assert_message(false, "All background types must be covered");
        }
    } else {
        // It's not possible to assume a default type as other attributes have to be set in function of this. Not
        // setting a background will leave the default-constructed one.
        this->builder.logError(_(R"(Attribute "type" not found in background tag. Ignoring tag)"));
    }
}

void XmlParser::parseBgSolid(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto optStyle = XmlParserHelper::getAttrib<std::string_view>(xoj::xml_attrs::STYLE_STR, attributeMap);
    const auto config =
            XmlParserHelper::getAttribMandatory<std::string_view>(xoj::xml_attrs::CONFIG_STR, attributeMap, "", false);
    PageType bg;
    if (optStyle) {
        bg.format = PageTypeHandler::getPageTypeFormatForString(*optStyle);
    }
    bg.config = config;

    const auto color = XmlParserHelper::getAttribColorMandatory(attributeMap, Colors::white, true);

    this->builder.setBgSolid(bg, color);
}

void XmlParser::parseBgPixmap(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto domain = XmlParserHelper::getAttribMandatory<xoj::xml_attrs::Domain>(
            xoj::xml_attrs::DOMAIN_STR, attributeMap, xoj::xml_attrs::Domain::ABSOLUTE);

    if (domain != xoj::xml_attrs::Domain::CLONE) {
        const auto filename = XmlParserHelper::getAttribMandatory<fs::path>(xoj::xml_attrs::FILENAME_STR, attributeMap);
        this->builder.setBgPixmap(domain == xoj::xml_attrs::Domain::ATTACH, filename);
    } else {
        // In case of a cloned background image, filename contains the page
        // number from which the image is cloned.
        const auto pageNr = XmlParserHelper::getAttribMandatory<size_t>(xoj::xml_attrs::FILENAME_STR, attributeMap);
        this->builder.setBgPixmapCloned(pageNr);
    }
}

void XmlParser::parseBgPdf(const XmlParserHelper::AttributeMap& attributeMap) {
    if (!this->pdfFilenameParsed) {
        auto domain = XmlParserHelper::getAttribMandatory<xoj::xml_attrs::Domain>(
                xoj::xml_attrs::DOMAIN_STR, attributeMap, xoj::xml_attrs::Domain::ABSOLUTE);
        if (domain == xoj::xml_attrs::Domain::CLONE) {
            this->builder.logError(_(R"(Domain "clone" is invalid for PDF backgrounds. Using "absolute" instead)"));
            domain = xoj::xml_attrs::Domain::ABSOLUTE;
        }

        const auto filename = XmlParserHelper::getAttribMandatory<fs::path>(xoj::xml_attrs::FILENAME_STR, attributeMap);

        if (!filename.empty()) {
            this->pdfFilenameParsed = true;
            this->builder.loadBgPdf(domain == xoj::xml_attrs::Domain::ATTACH, filename);
        } else {
            this->builder.logError(_("PDF background filename is empty"));
        }
    }

    const auto pageno =
            XmlParserHelper::getAttribMandatory<size_t>(xoj::xml_attrs::PAGE_NUMBER_STR, attributeMap, 1) - 1;

    this->builder.setBgPdf(pageno);
}

void XmlParser::parseLayerTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto name = XmlParserHelper::getAttrib<std::string_view>(xoj::xml_attrs::NAME_STR, attributeMap);

    this->builder.addLayer(name);
}

void XmlParser::parseTimestampTag(const XmlParserHelper::AttributeMap& attributeMap) {
    // Compatibility: timestamps for audio elements are stored in the attributes since 6b43baf

    if (!this->tempFilename.empty()) {
        this->builder.logError(FS(_F("Discarding unused audio timestamp element. Filename: {1}") %
                                  char_cast(this->tempFilename.u8string())));
    }

    this->tempFilename =
            XmlParserHelper::getAttribMandatory<fs::path>(xoj::xml_attrs::AUDIO_FILENAME_STR, attributeMap);
    this->tempTimestamp = XmlParserHelper::getAttribMandatory<size_t>(xoj::xml_attrs::TIMESTAMP_STR, attributeMap);
}

void XmlParser::parseStrokeTag(const XmlParserHelper::AttributeMap& attributeMap) {
    // tool
    const auto tool =
            XmlParserHelper::getAttribMandatory<StrokeTool>(xoj::xml_attrs::TOOL_STR, attributeMap, StrokeTool::PEN);
    // color
    const auto color = XmlParserHelper::getAttribColorMandatory(attributeMap, Colors::black);

    // width
    auto widthSV = XmlParserHelper::getAttribMandatory<std::string_view>(xoj::xml_attrs::WIDTH_STR, attributeMap, "1");
    auto it = widthSV.data();
    auto end = widthSV.data() + widthSV.size();
    double width{};
    parseDouble(it, end, width);  // First number in the width attribute is the global width

    // pressures
    const auto pressureSV = XmlParserHelper::getAttrib<std::string_view>(xoj::xml_attrs::PRESSURES_STR, attributeMap);
    if (pressureSV) {
        // MrWriter writes pressures in a separate field
        it = pressureSV->data();
        end = pressureSV->data() + pressureSV->size();
    }
    // Xournal and Xournal++ use the width field. `it` and `end` pointers are already in place.

    double pressure{};
    while (parseDouble(it, end, pressure)) {
        this->pressureBuffer.emplace_back(pressure);
    }

    // fill
    const auto fill = XmlParserHelper::getAttribMandatory<int>(xoj::xml_attrs::FILL_STR, attributeMap, -1, false);

    // cap style
    const auto capStyle = XmlParserHelper::getAttribMandatory<StrokeCapStyle>(
            xoj::xml_attrs::CAPSTYLE_STR, attributeMap, StrokeCapStyle::ROUND, false);

    // line style
    const auto lineStyle =
            XmlParserHelper::getAttribMandatory<LineStyle>(xoj::xml_attrs::STYLE_STR, attributeMap, {}, false);

    // audio filename and timestamp
    const auto optFilename = XmlParserHelper::getAttrib<fs::path>(xoj::xml_attrs::AUDIO_FILENAME_STR, attributeMap);
    if (optFilename && !optFilename->empty()) {
        if (!this->tempFilename.empty()) {
            g_warning("XML parser: Discarding audio timestamp element, because stroke tag contains \"fn\" attribute");
        }
        this->tempFilename = *optFilename;
        this->tempTimestamp =
                XmlParserHelper::getAttribMandatory<size_t>(xoj::xml_attrs::TIMESTAMP_STR, attributeMap, 0UL);
    }

    // forward data to builder
    this->builder.addStroke(tool, color, width, fill, capStyle, lineStyle, std::move(this->tempFilename),
                            this->tempTimestamp);

    // Reset timestamp, filename was already moved from
    this->tempTimestamp = 0;
}

void XmlParser::parseStrokeText(std::string_view text) {
    std::vector<Point> pointVector;
    pointVector.reserve(this->pressureBuffer.size() + 1);  // The last point has no pressure value

    auto it = text.data();
    const auto end = text.data() + text.size();
    auto pit = pressureBuffer.begin();
    double x{}, y{};
    while (parseDouble(it, end, x)) {
        if (!parseDouble(it, end, y)) {
            this->builder.logError(_("Found stroke that contains an odd number of valid coordinates. "
                                     "Discarding the last value"));
            break;
        }
        const auto p = (pit != pressureBuffer.end()) ? *pit++ : Point::NO_PRESSURE;
        pointVector.emplace_back(x, y, p);
    }

    // Check for strokes with the wrong number of coordinates or pressure points
    // An empty pressure buffer is valid: all points have NO_PRESSURE
    if (this->pressureBuffer.size() + 1 < pointVector.size() && !this->pressureBuffer.empty()) {
        this->builder.logError(FS(_F("Found stroke with more coordinates than pressure points: {1}, expected {2}. "
                                     "Shrinking stroke to match pressure point count") %
                                  pointVector.size() % (this->pressureBuffer.size() + 1)));
        pointVector.resize(this->pressureBuffer.size() + 1);
    }
    if (this->pressureBuffer.size() >= pointVector.size() && !pointVector.empty()) {
        this->builder.logError(FS(_F("Found stroke with too many pressure points: {1}, expected {2}. "
                                     "Discarding remaining pressure points") %
                                  this->pressureBuffer.size() % (pointVector.size() - 1)));
        pointVector.back().z = Point::NO_PRESSURE;  // The last point should have no pressure
    }

    this->builder.setStrokePoints(std::move(pointVector), !this->pressureBuffer.empty());
    this->pressureBuffer.clear();
}

void XmlParser::parseTextTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto font =
            XmlParserHelper::getAttribMandatory<std::string_view>(xoj::xml_attrs::FONT_STR, attributeMap, "Sans");
    const auto size = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::SIZE_STR, attributeMap, 12);
    const auto color = XmlParserHelper::getAttribColorMandatory(attributeMap, Colors::black);
    const auto wrap = XmlParserHelper::getAttrib<double>(xoj::xml_attrs::WRAP_STR, attributeMap);
    const auto align = XmlParserHelper::getAttrib<TextAlignment>(xoj::xml_attrs::ALIGN_STR, attributeMap);
    const bool justify =
            XmlParserHelper::getAttribMandatory<bool>(xoj::xml_attrs::JUSTIFY_STR, attributeMap, false, false);

    // audio filename and timestamp
    const auto optFilename = XmlParserHelper::getAttrib<fs::path>(xoj::xml_attrs::AUDIO_FILENAME_STR, attributeMap);
    if (optFilename && !optFilename->empty()) {
        if (!this->tempFilename.empty()) {
            g_warning("XML parser: Discarding audio timestamp element, because text tag contains \"fn\" attribute");
        }
        this->tempFilename = *optFilename;
        this->tempTimestamp =
                XmlParserHelper::getAttribMandatory<size_t>(xoj::xml_attrs::TIMESTAMP_STR, attributeMap, 0UL);
    }

    auto matrix = getMatrix(attributeMap);

    if (!matrix) {
        // Legacy code - to open file version <= 4
        const auto x = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::X_COORD_STR, attributeMap);
        const auto y = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::Y_COORD_STR, attributeMap);
        matrix = xoj::util::Matrix::TRANSLATION(x, y);
    }

    this->builder.addText(std::string{font}, size, matrix.value(), color, wrap, align, justify, std::move(tempFilename),
                          tempTimestamp);

    this->tempTimestamp = 0;
}

void XmlParser::parseTextText(std::string_view text) { this->builder.setTextContents(std::string{text}); }

void XmlParser::parseImageTag(const XmlParserHelper::AttributeMap& attributeMap) {
    if (const auto matrix = getMatrix(attributeMap); matrix) {
        // File format version >= 5. Single attribute with the transformation matrix
        this->builder.addImage(matrix.value());
        return;
    }

    // Legacy code - to open file version <= 4
    const auto left = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::LEFT_POS_STR, attributeMap);
    const auto top = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::TOP_POS_STR, attributeMap);
    const auto right = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::RIGHT_POS_STR, attributeMap);
    const auto bottom = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::BOTTOM_POS_STR, attributeMap);

    auto size = getNaturalSize(attributeMap);

    this->builder.addImageLegacy(left, top, right, bottom, size);
}

void XmlParser::parseImageText(std::string_view text) {
    if (!isAllWhitespace(text)) {
        std::string imageData = XmlParserHelper::decodeBase64(text);
        this->builder.setImageData(std::move(imageData));
    }
}

void XmlParser::parseTexImageTag(const XmlParserHelper::AttributeMap& attributeMap) {
    auto text = XmlParserHelper::getAttribMandatory<std::string_view>(xoj::xml_attrs::TEXT_STR, attributeMap);

    if (const auto matrix = getMatrix(attributeMap); matrix) {
        // File format version >= 5. Single attribute with the transformation matrix
        this->builder.addTexImage(matrix.value(), std::string(text));
        return;
    }

    // Legacy code - to open file version <= 4
    const auto left = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::LEFT_POS_STR, attributeMap);
    const auto top = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::TOP_POS_STR, attributeMap);
    const auto right = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::RIGHT_POS_STR, attributeMap);
    const auto bottom = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::BOTTOM_POS_STR, attributeMap);

    auto size = getNaturalSize(attributeMap);
    this->builder.addTexImageLegacy(left, top, right, bottom, std::string{text}, size);
}

void XmlParser::parseTexImageText(std::string_view text) {
    if (!isAllWhitespace(text)) {
        std::string imageData = XmlParserHelper::decodeBase64(text);
        this->builder.setTexImageData(std::move(imageData));
    }
}

void XmlParser::parseLinkTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto align = XmlParserHelper::getAttribMandatory<TextAlignment>(xoj::xml_attrs::ALIGN_STR, attributeMap,
                                                                          TextAlignment::LEFT);
    const auto font =
            XmlParserHelper::getAttribMandatory<std::string_view>(xoj::xml_attrs::FONT_STR, attributeMap, "Sans");
    const auto size = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::SIZE_STR, attributeMap, 12);
    const auto color = XmlParserHelper::getAttribColorMandatory(attributeMap, Colors::black);

    auto url = XmlParserHelper::getAttribMandatory<std::string_view>(xoj::xml_attrs::URL_STR, attributeMap);

    auto matrix = getMatrix(attributeMap);

    if (!matrix) {
        // Legacy code - to open file version <= 4
        const auto x = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::X_COORD_STR, attributeMap);
        const auto y = XmlParserHelper::getAttribMandatory<double>(xoj::xml_attrs::Y_COORD_STR, attributeMap);
        matrix = xoj::util::Matrix::TRANSLATION(x, y);
    }

    this->builder.addLink(align, std::string{font}, size, matrix.value(), color, std::string{url});
}

void XmlParser::parseLinkText(std::string_view text) { this->builder.setLinkContent(std::string{text}); }

void XmlParser::parseAttachmentTag(const XmlParserHelper::AttributeMap& attributeMap) {
    const auto path = XmlParserHelper::getAttribMandatory<fs::path>(xoj::xml_attrs::PATH_STR, attributeMap);

    xoj_assert(this->lastValidTag);
    switch (*this->lastValidTag) {
        case TagType::IMAGE:
            this->builder.setImageAttachment(path);
            break;
        case TagType::TEXIMAGE:
            this->builder.setTexImageAttachment(path);
            break;
        default:
            this->builder.logError(FS(_F("Ignoring attachment tag under {1}") % TAG_NAMES[*this->lastValidTag]));
            break;
    }
}

auto XmlParser::getTagType(c_string_utf8_view name) const -> TagType {
    if (this->hierarchy.empty()) {
        // Parser is at top level
        if (TAG_NAMES[TagType::XOURNAL] == name)
            return TagType::XOURNAL;
        if (TAG_NAMES[TagType::MRWRITER] == name)
            return TagType::MRWRITER;
    } else if (!this->lastValidTag) {
        // Hierarchy contains only unknown tags. Allow parsing of document contents.
        if (TAG_NAMES[TagType::TITLE] == name)
            return TagType::TITLE;
        if (TAG_NAMES[TagType::PREVIEW] == name)
            return TagType::PREVIEW;
        if (TAG_NAMES[TagType::PAGE] == name)
            return TagType::PAGE;
        if (TAG_NAMES[TagType::AUDIO] == name)
            return TagType::AUDIO;
    } else {
        switch (*this->lastValidTag) {
            case TagType::XOURNAL:
            case TagType::MRWRITER:
                if (TAG_NAMES[TagType::TITLE] == name)
                    return TagType::TITLE;
                if (TAG_NAMES[TagType::PREVIEW] == name)
                    return TagType::PREVIEW;
                if (TAG_NAMES[TagType::PAGE] == name)
                    return TagType::PAGE;
                if (TAG_NAMES[TagType::AUDIO] == name)
                    return TagType::AUDIO;
                break;
            case TagType::PAGE:
                if (TAG_NAMES[TagType::BACKGROUND] == name)
                    return TagType::BACKGROUND;
                if (TAG_NAMES[TagType::LAYER] == name)
                    return TagType::LAYER;
                break;
            case TagType::LAYER:
                if (TAG_NAMES[TagType::TIMESTAMP] == name)
                    return TagType::TIMESTAMP;
                if (TAG_NAMES[TagType::STROKE] == name)
                    return TagType::STROKE;
                if (TAG_NAMES[TagType::TEXT] == name)
                    return TagType::TEXT;
                if (TAG_NAMES[TagType::IMAGE] == name)
                    return TagType::IMAGE;
                if (TAG_NAMES[TagType::TEXIMAGE] == name)
                    return TagType::TEXIMAGE;
                if (TAG_NAMES[TagType::LINK] == name)
                    return TagType::LINK;
                break;
            case TagType::IMAGE:
            case TagType::TEXIMAGE:
                if (TAG_NAMES[TagType::ATTACHMENT] == name)
                    return TagType::ATTACHMENT;
                break;
            case TagType::UNKNOWN:
                xoj_assert_message(false, "TagType::UNKNOWN is not a valid tag");
            default:
                // We are opening a new tag under a tag that normally doesn't have
                // children (e.g. preview, stroke, text...). Either the previous
                // tag has not been closed or the file format is different. In any
                // case, we cannot parse it properly.
                return TagType::UNKNOWN;
        }
    }

    // Tag name could not be matched with an expected type
    return TagType::UNKNOWN;
}

void XmlParser::closeTopTag() {
    xoj_assert(!this->hierarchy.empty());
    const auto tagType = this->hierarchy.back();

    // Check for unknown tags
    if (tagType == TagType::UNKNOWN && this->hierarchy.size() == 1) {
        // We are closing an unknown top level node. Assume it's the end of the document.
        this->builder.finalizeDocument();
    }

    // Call parsing function
    if (parsingTable[tagType].end) {
        (this->builder.*parsingTable[tagType].end)();
    }

    this->hierarchy.pop_back();

    // Track last valid tag
    this->lastValidTag.reset();  // Default for empty hierarchy or no valid tag found
    for (const auto tag: std::ranges::reverse_view(this->hierarchy)) {
        if (tag != TagType::UNKNOWN) {
            this->lastValidTag = tag;
            break;
        }
    }
}
