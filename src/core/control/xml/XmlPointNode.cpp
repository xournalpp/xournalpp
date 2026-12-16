#include "XmlPointNode.h"

#include <algorithm>  // for min
#include <array>      // for array
#include <charconv>   // for to_chars, chars_format
#include <string>     // for string
#include <utility>    // for move

#include <glib.h>  // for g_ascii_formatd, G_ASCII_DTOSTR_BUF_SIZE

#include "util/OutputStream.h"  // for OutputStream
#include "util/StringUtils.h"   // for StaticStringView
#include "util/Util.h"          // for PRECISION_FORMAT_STRING

XmlPointNode::XmlPointNode(StringUtils::StaticStringView tag): XmlNode(tag) {}

void XmlPointNode::setPoints(std::vector<Point> pts) { this->points = std::move(pts); }

void XmlPointNode::writeOut(OutputStream* out) {
    /** Write stroke and its attributes */
    out->write("<");
    out->write(tag);
    writeAttributes(out);

    out->write(">");

    if (!points.empty()) {
        constexpr size_t FLUSH_THRESHOLD = 16384;
        std::string buffer;
        buffer.reserve(std::min<size_t>(points.size() * 24, FLUSH_THRESHOLD + 128));

        auto appendCoord = [&buffer](double val) {
            std::array<char, G_ASCII_DTOSTR_BUF_SIZE> coordBuf{};
            auto [ptr, ec] = std::to_chars(coordBuf.data(), coordBuf.data() + coordBuf.size(), val,
                                           std::chars_format::general, 8);
            if (ec == std::errc{}) {
                buffer.append(coordBuf.data(), static_cast<size_t>(ptr - coordBuf.data()));
            } else {
                g_ascii_formatd(coordBuf.data(), G_ASCII_DTOSTR_BUF_SIZE, Util::PRECISION_FORMAT_STRING, val);
                buffer.append(coordBuf.data());
            }
        };

        auto pointIter = points.begin();
        appendCoord(pointIter->x);
        buffer.push_back(' ');
        appendCoord(pointIter->y);
        ++pointIter;

        for (; pointIter != points.end(); ++pointIter) {
            buffer.push_back(' ');
            appendCoord(pointIter->x);
            buffer.push_back(' ');
            appendCoord(pointIter->y);

            if (buffer.size() >= FLUSH_THRESHOLD) {
                out->write(buffer.data(), buffer.size());
                buffer.clear();
            }
        }

        if (!buffer.empty()) {
            out->write(buffer.data(), buffer.size());
        }
    }

    out->write("</");
    out->write(tag);
    out->write(">\n");
}
