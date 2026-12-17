#include "util/XojPreviewExtractor.h"

#include <array>    // for array
#include <cstring>  // for strlen, strncmp
#include <limits>   // for numeric_limits
#include <memory>   // for unique_ptr
#include <string>   // for allocator, string
#include <utility>  // for move

#include <glib.h>     // for g_free, g_base64_decode, gsize
#include <zip.h>      // for zip_close, zip_fclose, zip_stat_t, zip_fopen
#include <zipconf.h>  // for zip_int64_t, zip_uint64_t
#include <zlib.h>     // for gzclose, gzread, gzFile

#include "util/GzUtil.h"       // for GzUtil
#include "util/PathUtil.h"     // for hasXournalFileExt
#include "util/StringUtils.h"  // for char_cast
#include "util/safe_casts.h"   // for as_signed

#include "filesystem.h"  // for path

const char* TAG_PREVIEW_NAME = "preview";
const size_t TAG_PREVIEW_NAME_LEN = strlen(TAG_PREVIEW_NAME);
const char* TAG_PAGE_NAME = "page";
const size_t TAG_PAGE_NAME_LEN = strlen(TAG_PAGE_NAME);
const char* TAG_PREVIEW_END_NAME = "/preview";
const size_t TAG_PREVIEW_END_NAME_LEN = strlen(TAG_PREVIEW_END_NAME);
// max png size is: (1.02*(3*128+1)*128)+68 approx 50334
// see https://stackoverflow.com/a/22507715/2907484
// max base64-overhead is ceil(50334/3)*4 = 67112
// see https://stackoverflow.com/a/4715480/2907484
// round it up a bit
constexpr auto BUF_SIZE = 68000;
// Reject corrupted or maliciously huge zip thumbnail entries (32 MiB cap)
constexpr zip_uint64_t MAX_PREVIEW_BYTES = 32ULL * 1024 * 1024;

XojPreviewExtractor::XojPreviewExtractor() = default;

XojPreviewExtractor::~XojPreviewExtractor() = default;

/**
 * @return The preview data, should be a binary PNG
 */
auto XojPreviewExtractor::getData(gsize& dataLen) -> unsigned char* {
    dataLen = this->data.size();
    return this->data.empty() ? nullptr : this->data.data();
}

/**
 * Try to read the preview from byte buffer
 * @param buffer Buffer
 * @param len Buffer len
 * @return If an image was read, or the error
 */
auto XojPreviewExtractor::readPreview(char* buffer, int len) -> PreviewExtractResult {
    this->data.clear();
    if (!buffer || len <= 0) {
        return PREVIEW_RESULT_ERROR_READING_PREVIEW;
    }

    bool inTag = false;
    int startTag = 0;
    int startPreview = -1;
    int endPreview = -1;
    int pageStart = -1;
    for (int i = 0; i < len; i++) {
        if (inTag) {
            if (buffer[i] == '>') {
                inTag = false;
                int tagLen = i - startTag;
                if (tagLen == as_signed(TAG_PREVIEW_NAME_LEN) &&
                    strncmp(TAG_PREVIEW_NAME, buffer + startTag, TAG_PREVIEW_NAME_LEN) == 0) {
                    startPreview = i + 1;
                }
                if (tagLen == as_signed(TAG_PREVIEW_END_NAME_LEN) &&
                    strncmp(TAG_PREVIEW_END_NAME, buffer + startTag, TAG_PREVIEW_END_NAME_LEN) == 0) {
                    endPreview = i - static_cast<int>(TAG_PREVIEW_END_NAME_LEN) - 1;
                    break;
                }
                if (tagLen >= as_signed(TAG_PAGE_NAME_LEN) &&
                    strncmp(TAG_PAGE_NAME, buffer + startTag, TAG_PAGE_NAME_LEN) == 0) {
                    pageStart = i;
                    break;
                }
            }
            continue;
        }

        if (buffer[i] == '<') {
            inTag = true;
            startTag = i + 1;
            continue;
        }
    }

    if (startPreview != -1 && endPreview != -1) {
        if (endPreview < startPreview || endPreview >= len) {
            return PREVIEW_RESULT_ERROR_READING_PREVIEW;
        }
        std::string encoded(buffer + startPreview, static_cast<size_t>(endPreview - startPreview));
        gsize decodedLen = 0;
        std::unique_ptr<guchar, decltype(&g_free)> decoded(g_base64_decode(encoded.c_str(), &decodedLen), g_free);
        if (!decoded) {
            return PREVIEW_RESULT_ERROR_READING_PREVIEW;
        }
        this->data.assign(decoded.get(), decoded.get() + decodedLen);
        return PREVIEW_RESULT_IMAGE_READ;
    }

    if (pageStart != -1) {
        return PREVIEW_RESULT_NO_PREVIEW;
    }

    return PREVIEW_RESULT_ERROR_READING_PREVIEW;
}

/**
 * Try to read the preview from file
 * @param file .xoj File
 * @return true if a preview was read, false if not
 */
auto XojPreviewExtractor::readFile(const fs::path& file) -> PreviewExtractResult {
    this->data.clear();

    // check file extensions
    if (!Util::hasXournalFileExt(file)) {
        return PREVIEW_RESULT_BAD_FILE_EXTENSION;
    }
    // read the new file format
    int zipError = 0;
    std::unique_ptr<zip_t, decltype(&zip_close)> zipFp(
            zip_open(char_cast(file.u8string().c_str()), ZIP_RDONLY, &zipError), zip_close);

    if (!zipFp && zipError == ZIP_ER_NOZIP) {
        gzFile fp = GzUtil::openPath(file, "r");
        if (!fp) {
            return PREVIEW_RESULT_COULD_NOT_OPEN_FILE;
        }

        // The <preview> Tag is within the first 179 Bytes

        std::array<char, BUF_SIZE> buffer{};
        int readLen = gzread(fp, buffer.data(), BUF_SIZE);

        PreviewExtractResult result = readPreview(buffer.data(), readLen);

        gzclose(fp);
        return result;
    }
    if (!zipFp) {
        return PREVIEW_RESULT_COULD_NOT_OPEN_FILE;
    }

    zip_stat_t thumbStat{};
    int statStatus = zip_stat(zipFp.get(), "thumbnails/thumbnail.png", 0, &thumbStat);
    if (statStatus != 0) {
        return PREVIEW_RESULT_NO_PREVIEW;
    }

    if (!(thumbStat.valid & ZIP_STAT_SIZE) || thumbStat.size == 0 || thumbStat.size > MAX_PREVIEW_BYTES ||
        thumbStat.size > std::numeric_limits<size_t>::max()) {
        return PREVIEW_RESULT_ERROR_READING_PREVIEW;
    }

    std::unique_ptr<zip_file_t, decltype(&zip_fclose)> thumb(zip_fopen(zipFp.get(), "thumbnails/thumbnail.png", 0),
                                                             zip_fclose);
    if (!thumb) {
        return PREVIEW_RESULT_ERROR_READING_PREVIEW;
    }

    const auto targetLen = static_cast<size_t>(thumbStat.size);
    std::vector<unsigned char> buf(targetLen);
    size_t readBytes = 0;
    while (readBytes < targetLen) {
        const zip_int64_t read = zip_fread(thumb.get(), buf.data() + readBytes, targetLen - readBytes);
        if (read <= 0) {
            return PREVIEW_RESULT_ERROR_READING_PREVIEW;
        }
        readBytes += static_cast<size_t>(read);
    }

    this->data = std::move(buf);
    return PREVIEW_RESULT_IMAGE_READ;
}
