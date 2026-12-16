/*
 * Xournal++
 *
 * Testable helper utilities for xournalpp-thumbnailer
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GPL
 */

#pragma once

#include <cstddef>
#include <cstring>
#include <string_view>
#include <vector>

#include <cairo.h>
#include <glib.h>

#include "util/PathUtil.h"

#include "filesystem.h"

namespace xoj::thumbnailer {

/**
 * Append `<dir>/icons` for every non-empty entry in a search-path list (e.g. XDG_DATA_DIRS),
 * including the final segment when there is no trailing path separator.
 */
inline void appendXdgIconDirs(std::vector<fs::path>& outDirs, const char* datadirs) {
    if (!datadirs) {
        return;
    }
    const std::string_view dds = datadirs;
    size_t lastp = 0;
    while (lastp <= dds.size()) {
        const size_t p = dds.find(G_SEARCHPATH_SEPARATOR, lastp);
        const std::string_view segment =
                (p == std::string_view::npos) ? dds.substr(lastp) : dds.substr(lastp, p - lastp);
        if (!segment.empty()) {
            auto file = Util::GFilename::assumeOwnerhip(g_strndup(segment.data(), segment.size()));
            if (auto path = file.toPath(); path && !path->empty()) {
                outDirs.emplace_back(*path / "icons");
            }
        }
        if (p == std::string_view::npos) {
            break;
        }
        lastp = p + 1;
    }
}

struct ReadClosure {
    unsigned int pos = 0;
    const unsigned char* data = nullptr;
    gsize maxLen = 0;
};

/**
 * Overflow-safe cairo_read_func_t implementation for reading PNG bytes from memory.
 */
inline cairo_status_t readFromPngClosure(void* closurePtr, unsigned char* data, unsigned int length) {
    auto* closure = static_cast<ReadClosure*>(closurePtr);
    if (!closure) {
        return CAIRO_STATUS_READ_ERROR;
    }
    const gsize pos = static_cast<gsize>(closure->pos);
    const gsize len = static_cast<gsize>(length);
    if (pos > closure->maxLen || len > closure->maxLen - pos) {
        return CAIRO_STATUS_READ_ERROR;
    }
    if (len > 0) {
        if (!closure->data || !data) {
            return CAIRO_STATUS_READ_ERROR;
        }
        std::memcpy(data, closure->data + pos, len);
        closure->pos += length;
    }
    return CAIRO_STATUS_SUCCESS;
}

}  // namespace xoj::thumbnailer
