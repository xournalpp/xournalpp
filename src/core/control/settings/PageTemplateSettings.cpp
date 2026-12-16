#include "PageTemplateSettings.h"

#include <charconv>     // for from_chars
#include <cmath>        // for isfinite
#include <sstream>      // for basic_istream, strings...
#include <string_view>  // for string_view

#include <glib.h>  // for g_warning

#include "control/pagetype/PageTypeHandler.h"  // for PageTypeHandler

using std::string;
using std::stringstream;

PageTemplateSettings::PageTemplateSettings():
        copyLastPageSettings(true),
        copyLastPageSize(false),
        pageWidth(595.275591),
        pageHeight(841.889764),
        backgroundColor(Colors::white) {
    backgroundType.format = PageTypeFormat::Lined;
}

PageTemplateSettings::~PageTemplateSettings() = default;

auto PageTemplateSettings::isCopyLastPageSettings() const -> bool { return this->copyLastPageSettings; }

void PageTemplateSettings::setCopyLastPageSettings(bool copyLastPageSettings) {
    this->copyLastPageSettings = copyLastPageSettings;
}

auto PageTemplateSettings::isCopyLastPageSize() const -> bool { return this->copyLastPageSize; }

void PageTemplateSettings::setCopyLastPageSize(bool copyLastPageSize) { this->copyLastPageSize = copyLastPageSize; }

auto PageTemplateSettings::getPageWidth() const -> double { return this->pageWidth; }

void PageTemplateSettings::setPageWidth(double pageWidth) { this->pageWidth = pageWidth; }

auto PageTemplateSettings::getPageHeight() const -> double { return this->pageHeight; }

void PageTemplateSettings::setPageHeight(double pageHeight) { this->pageHeight = pageHeight; }

auto PageTemplateSettings::getBackgroundColor() const -> Color { return this->backgroundColor; }

void PageTemplateSettings::setBackgroundColor(Color backgroundColor) { this->backgroundColor = backgroundColor; }

auto PageTemplateSettings::getBackgroundType() const -> PageType { return backgroundType; }

auto PageTemplateSettings::getPageInsertType() const -> std::optional<PageType> {
    if (copyLastPageSettings) {
        return std::nullopt;
    }

    return backgroundType;
}

void PageTemplateSettings::setBackgroundType(const PageType& backgroundType) { this->backgroundType = backgroundType; }

/**
 * Parse a template string
 *
 * @return true if valid
 */
auto PageTemplateSettings::parse(const std::string& tpl) -> bool {
    stringstream ss(tpl);
    string line;

    if (!std::getline(ss, line, '\n')) {
        return false;
    }

    if (line != "xoj/template") {
        return false;
    }

    while (std::getline(ss, line, '\n')) {
        size_t pos = line.find('=');
        if (pos == string::npos) {
            continue;
        }

        string key = line.substr(0, pos);
        string value = line.substr(pos + 1);

        if (key == "copyLastPageSettings") {
            copyLastPageSettings = value == "true";
        } else if (key == "copyLastPageSize") {
            copyLastPageSize = value == "true";
        } else if (key == "size") {
            pos = value.find('x');
            if (pos != string::npos) {
                const auto wStr = std::string_view(value).substr(0, pos);
                const auto hStr = std::string_view(value).substr(pos + 1);
                double w = 0.0;
                double h = 0.0;
                const auto [wPtr, wEc] = std::from_chars(wStr.data(), wStr.data() + wStr.size(), w);
                const auto [hPtr, hEc] = std::from_chars(hStr.data(), hStr.data() + hStr.size(), h);
                if (wEc == std::errc{} && wPtr == wStr.data() + wStr.size() && std::isfinite(w) && w > 0.0 &&
                    hEc == std::errc{} && hPtr == hStr.data() + hStr.size() && std::isfinite(h) && h > 0.0) {
                    pageWidth = w;
                    pageHeight = h;
                } else {
                    g_warning("PageTemplateSettings::parse: Invalid size value \"%s\"", value.c_str());
                }
            } else {
                g_warning("PageTemplateSettings::parse: Missing 'x' in size value \"%s\"", value.c_str());
            }
        } else if (key == "backgroundColor") {
            if (value.size() >= 2 && value[0] == '#') {
                uint32_t col = 0;
                const auto hexStr = std::string_view(value).substr(1);
                const auto [ptr, ec] = std::from_chars(hexStr.data(), hexStr.data() + hexStr.size(), col, 16);
                if (ec == std::errc{} && ptr == hexStr.data() + hexStr.size()) {
                    backgroundColor = Color(col);
                } else {
                    g_warning("PageTemplateSettings::parse: Invalid backgroundColor value \"%s\"", value.c_str());
                }
            } else {
                g_warning("PageTemplateSettings::parse: Invalid backgroundColor value \"%s\"", value.c_str());
            }
        } else if (key == "backgroundType") {
            this->backgroundType.format = PageTypeHandler::getPageTypeFormatForString(value);
        } else if (key == "backgroundTypeConfig") {
            this->backgroundType.config = value;
        }
    }

    return true;
}

/**
 * Convert to a parsable string
 */
auto PageTemplateSettings::toString() const -> string {
    string str = "xoj/template\n";

    str += string("copyLastPageSize=") + (copyLastPageSize ? "true" : "false") + "\n";
    str += string("copyLastPageSettings=") + (copyLastPageSettings ? "true" : "false") + "\n";
    str += string("size=") + std::to_string(pageWidth) + "x" + std::to_string(pageHeight) + "\n";
    str += string("backgroundType=") + PageTypeHandler::getStringForPageTypeFormat(backgroundType.format) + "\n";

    if (!backgroundType.config.empty()) {
        str += string("backgroundTypeConfig=") + backgroundType.config + "\n";
    }

    str += string("backgroundColor=") + Util::rgb_to_hex_string(this->backgroundColor) + "\n";

    return str;
}
