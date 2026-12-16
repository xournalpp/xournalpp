/*
 * Xournal++
 *
 * Phase C1 unit tests for serialization, preview extractor, and utility safety fixes
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <config-test.h>
#include <glib.h>
#include <gtest/gtest.h>
#include <zip.h>

#include "util/CircularBuffer.h"
#include "util/OutputStream.h"
#include "util/PathUtil.h"
#include "util/PlaceholderString.h"
#include "util/Range.h"
#include "util/Rectangle.h"
#include "util/SaveNameUtils.h"
#include "util/StringUtils.h"
#include "util/Util.h"
#include "util/XojPreviewExtractor.h"
#include "util/i18n.h"
#include "util/move_only_function.h"
#include "util/raii/AliveFlag.h"
#include "util/serializing/BinObjectEncoding.h"
#include "util/serializing/HexObjectEncoding.h"
#include "util/serializing/InputStreamException.h"
#include "util/serializing/ObjectInputStream.h"
#include "util/serializing/ObjectOutputStream.h"
#include "util/serializing/Serializable.h"

#include "filesystem.h"

namespace {

std::string makeHeaderBytes() {
    ObjectOutputStream out(new BinObjectEncoding);
    GString* gs = out.stealData();
    std::string res(gs->str, gs->len);
    g_string_free(gs, TRUE);
    return res;
}

template <typename T>
void appendRaw(std::string& dst, const T& val) {
    dst.append(reinterpret_cast<const char*>(&val), sizeof(T));
}

}  // namespace

TEST(PhaseC1UtilSafety, hexObjectEncodingZeroOneOddEvenAndMultiCall) {
    HexObjectEncoding enc;
    const uint8_t dummy = 0xAB;
    enc.addData(&dummy, 0);
    enc.addData(nullptr, 5);
    EXPECT_EQ(enc.data->len, 0U);
    EXPECT_STREQ(enc.data->str, "");

    const uint8_t oneByte = 0x0f;
    enc.addData(&oneByte, 1);
    EXPECT_EQ(std::string_view(enc.data->str, enc.data->len), "0f");
    EXPECT_EQ(enc.data->str[enc.data->len], '\0');

    const uint8_t threeBytes[] = {0x00, 0x9a, 0xff};
    enc.addData(threeBytes, sizeof(threeBytes));
    EXPECT_EQ(std::string_view(enc.data->str, enc.data->len), "0f009aff");
    EXPECT_EQ(enc.data->str[enc.data->len], '\0');

    const uint8_t fourBytes[] = {0x12, 0x34, 0xbc, 0xde};
    enc.addData(fourBytes, sizeof(fourBytes));
    EXPECT_EQ(std::string_view(enc.data->str, enc.data->len), "0f009aff1234bcde");
    EXPECT_EQ(enc.data->str[enc.data->len], '\0');
}

TEST(PhaseC1UtilSafety, objectEncodingDestructorAndStealData) {
    {
        BinObjectEncoding bin;
        bin.addStr("hello");
        const uint32_t v = 0x12345678U;
        bin.addData(&v, sizeof(v));
        // Destroy without calling stealData() -> must free GString without crashing/leaking
    }
    {
        HexObjectEncoding hex;
        const uint8_t bytes[] = {0xde, 0xad, 0xbe, 0xef};
        hex.addData(bytes, sizeof(bytes));
    }

    BinObjectEncoding stolen;
    stolen.addStr("abc");
    GString* raw = stolen.stealData();
    ASSERT_NE(raw, nullptr);
    EXPECT_EQ(stolen.data, nullptr);
    // Calling addStr/addData after stealData() must not dereference null
    stolen.addStr("ignored");
    stolen.addData("ignored", 7);
    g_string_free(raw, TRUE);
}

TEST(PhaseC1UtilSafety, objectInputStreamRemainingBytesTruncationAndOverflow) {
    // 1. Remaining-bytes truncation check for readData()
    {
        ObjectOutputStream out(new BinObjectEncoding);
        out.writeString("padding-to-inflate-total-buffer-size-well-above-data");
        std::vector<uint32_t> vec{10, 20, 30, 40};
        out.writeData(vec);
        GString* gs = out.stealData();
        std::string bytes(gs->str, gs->len);
        g_string_free(gs, TRUE);

        // Truncate 4 bytes from the end: remaining (12) < len*width (16), even though total size > 16!
        bytes.resize(bytes.size() - 4);

        ObjectInputStream in;
        ASSERT_TRUE(in.read(bytes.data(), bytes.size()));
        EXPECT_EQ(in.readString(), "padding-to-inflate-total-buffer-size-well-above-data");
        std::vector<uint32_t> decoded;
        EXPECT_THROW(in.readData(decoded), InputStreamException);
    }

    // 2. len * width integer overflow check
    {
        std::string bytes = makeHeaderBytes();
        bytes += "_b";
        const size_t hugeLen = (std::numeric_limits<size_t>::max() / sizeof(uint32_t)) + 1;
        const size_t width = sizeof(uint32_t);
        appendRaw(bytes, hugeLen);
        appendRaw(bytes, width);
        bytes.append(16, '\0');

        ObjectInputStream in;
        ASSERT_TRUE(in.read(bytes.data(), bytes.size()));
        std::vector<uint32_t> decoded;
        EXPECT_THROW(in.readData(decoded), InputStreamException);
    }

    // 3. len == 0 clears existing vector contents
    {
        ObjectOutputStream out(new BinObjectEncoding);
        std::vector<int> emptyVec;
        out.writeData(emptyVec);
        GString* gs = out.stealData();
        std::string bytes(gs->str, gs->len);
        g_string_free(gs, TRUE);

        ObjectInputStream in;
        ASSERT_TRUE(in.read(bytes.data(), bytes.size()));
        std::vector<int> decoded{1, 2, 3};
        in.readData(decoded);
        EXPECT_TRUE(decoded.empty());
    }

    // 4. Unformatted checkType() must not skip leading whitespace
    {
        std::string bytes = makeHeaderBytes();
        bytes += " _i";
        const int val = 42;
        appendRaw(bytes, val);

        ObjectInputStream in;
        ASSERT_TRUE(in.read(bytes.data(), bytes.size()));
        EXPECT_THROW(in.readInt(), InputStreamException);
    }

    // 5. Truncated readString() and readImage()
    {
        std::string bytes = makeHeaderBytes();
        bytes += "_s";
        const size_t fakeLen = 100;
        appendRaw(bytes, fakeLen);
        bytes += "short";

        ObjectInputStream in;
        ASSERT_TRUE(in.read(bytes.data(), bytes.size()));
        EXPECT_THROW(in.readString(), InputStreamException);
    }
    {
        std::string bytes = makeHeaderBytes();
        bytes += "_m";
        const size_t fakeLen = 100;
        appendRaw(bytes, fakeLen);
        bytes += "short";

        ObjectInputStream in;
        ASSERT_TRUE(in.read(bytes.data(), bytes.size()));
        EXPECT_THROW(in.readImage(), InputStreamException);
    }
}

TEST(PhaseC1UtilSafety, previewExtractorRepeatCallsAndMalformedTagsAndZip) {
    XojPreviewExtractor extractor;

    // Repeated readFile calls must replace previous buffer and clear on failure
    ASSERT_EQ(extractor.readFile(GET_TESTFILE(u8"packaged_xopp/testPreview.xopp")), PREVIEW_RESULT_IMAGE_READ);
    gsize len1 = 0;
    unsigned char* d1 = extractor.getData(len1);
    ASSERT_NE(d1, nullptr);
    EXPECT_EQ(std::string(reinterpret_cast<char*>(d1), len1), "CppUnitTestString \n");

    ASSERT_EQ(extractor.readFile(GET_TESTFILE(u8"preview-test.xoj")), PREVIEW_RESULT_IMAGE_READ);
    gsize len2 = 0;
    unsigned char* d2 = extractor.getData(len2);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(std::string(reinterpret_cast<char*>(d2), len2), "CppUnitTestString");

    EXPECT_EQ(extractor.readFile(GET_TESTFILE(u8"THIS FILE DOES NOT EXIST.xoj")), PREVIEW_RESULT_COULD_NOT_OPEN_FILE);
    gsize len3 = 999;
    EXPECT_EQ(extractor.getData(len3), nullptr);
    EXPECT_EQ(len3, 0U);

    // Malformed preview tags & invalid arguments
    std::string badOrder = "</preview><preview>SGVsbG8=</preview>";
    EXPECT_EQ(extractor.readPreview(badOrder.data(), static_cast<int>(badOrder.size())),
              PREVIEW_RESULT_ERROR_READING_PREVIEW);
    EXPECT_EQ(extractor.readPreview(nullptr, 10), PREVIEW_RESULT_ERROR_READING_PREVIEW);
    EXPECT_EQ(extractor.readPreview(badOrder.data(), 0), PREVIEW_RESULT_ERROR_READING_PREVIEW);

    std::string validTag = "<preview>SGVsbG8=</preview>";
    EXPECT_EQ(extractor.readPreview(validTag.data(), static_cast<int>(validTag.size())), PREVIEW_RESULT_IMAGE_READ);
    gsize len4 = 0;
    unsigned char* d4 = extractor.getData(len4);
    ASSERT_NE(d4, nullptr);
    EXPECT_EQ(std::string(reinterpret_cast<char*>(d4), len4), "Hello");

    // Multi-chunk / empty thumbnail entry inside zip archive
    const fs::path tmpDir = Util::getTmpDirSubfolder();
    fs::create_directories(tmpDir);
    const fs::path emptyThumbZip = tmpDir / "empty_thumb.xopp";
    {
        int err = 0;
        zip_t* za = zip_open(char_cast(emptyThumbZip.u8string().c_str()), ZIP_CREATE | ZIP_TRUNCATE, &err);
        ASSERT_NE(za, nullptr);
        zip_source_t* src = zip_source_buffer(za, "", 0, 0);
        ASSERT_NE(src, nullptr);
        ASSERT_GE(zip_file_add(za, "thumbnails/thumbnail.png", src, ZIP_FL_OVERWRITE), 0);
        ASSERT_EQ(zip_close(za), 0);
    }
    EXPECT_EQ(extractor.readFile(emptyThumbZip), PREVIEW_RESULT_ERROR_READING_PREVIEW);
    fs::remove(emptyThumbZip);
}

TEST(PhaseC1UtilSafety, circularBufferBackReturnsOldest) {
    CircularBuffer<int> cb(3);
    cb.push_front(1);
    cb.push_front(2);
    cb.push_front(3);
    EXPECT_EQ(cb.front(), 3);
    EXPECT_EQ(cb.back(), 1);

    cb.push_front(4);
    EXPECT_EQ(cb.front(), 4);
    EXPECT_EQ(cb.back(), 2);

    cb.push_front(5);
    EXPECT_EQ(cb.front(), 5);
    EXPECT_EQ(cb.back(), 3);

    CircularBuffer<int> single(1);
    single.push_front(42);
    EXPECT_EQ(single.front(), 42);
    EXPECT_EQ(single.back(), 42);
}

TEST(PhaseC1UtilSafety, moveOnlyFunctionNonVoidAndNullptr) {
    xoj::util::move_only_function<int(int)> emptyFn(nullptr);
    EXPECT_FALSE(static_cast<bool>(emptyFn));
    EXPECT_THROW(emptyFn(1), std::bad_function_call);

    auto ptr = std::make_unique<int>(10);
    xoj::util::move_only_function<int(int)> addFn([p = std::move(ptr)](int x) { return *p + x; });
    EXPECT_TRUE(static_cast<bool>(addFn));
    EXPECT_EQ(addFn(5), 15);

    auto movedFn = std::move(addFn);
    EXPECT_FALSE(static_cast<bool>(addFn));
    EXPECT_TRUE(static_cast<bool>(movedFn));
    EXPECT_EQ(movedFn(7), 17);

    movedFn = nullptr;
    EXPECT_FALSE(static_cast<bool>(movedFn));

    // void return type wrapping non-void callable
    int observed = 0;
    xoj::util::move_only_function<void(int)> voidFn([&observed](int x) -> int {
        observed = x * 2;
        return observed;
    });
    voidFn(6);
    EXPECT_EQ(observed, 12);
}

TEST(PhaseC1UtilSafety, rangeEmptyStateNoInfCorruption) {
    Range empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_FALSE(empty.isValid());
    EXPECT_DOUBLE_EQ(empty.getWidth(), 0.0);
    EXPECT_DOUBLE_EQ(empty.getHeight(), 0.0);

    empty.addPadding(10.0);
    EXPECT_TRUE(empty.empty());
    EXPECT_DOUBLE_EQ(empty.getWidth(), 0.0);
    EXPECT_DOUBLE_EQ(empty.getHeight(), 0.0);

    empty.translate(100.0, -50.0);
    EXPECT_TRUE(empty.empty());
    EXPECT_DOUBLE_EQ(empty.getWidth(), 0.0);
    EXPECT_DOUBLE_EQ(empty.getHeight(), 0.0);

    EXPECT_FALSE(empty.contains(xoj::util::Rectangle<double>{0.0, 0.0, 1.0, 1.0}));

    Range valid(0.0, 0.0, 10.0, 10.0);
    EXPECT_TRUE(valid.contains(xoj::util::Rectangle<double>{1.0, 1.0, 5.0, 5.0}));
    EXPECT_FALSE(valid.contains(xoj::util::Rectangle<double>{1.0, 1.0, -2.0, 5.0}));
}

TEST(PhaseC1UtilSafety, gzOutputStreamZeroLenAndInvalidFile) {
    const fs::path tmpDir = Util::getTmpDirSubfolder();
    fs::create_directories(tmpDir);
    const fs::path goodPath = tmpDir / "phase_c1_zero_write.gz";
    {
        GzOutputStream out(goodPath);
        EXPECT_TRUE(out.getLastError().empty());
        out.write("", 0);
        static_cast<OutputStream&>(out).write(std::string_view{});
        static_cast<OutputStream&>(out).write("hello");
        out.close();
        EXPECT_TRUE(out.getLastError().empty());
    }
    fs::remove(goodPath);

    const fs::path badPath = tmpDir / "nonexistent_subdir_c1" / "out.gz";
    {
        GzOutputStream badOut(badPath);
        EXPECT_FALSE(badOut.getLastError().empty());
        badOut.write("data", 4);
        badOut.write("", 0);
        badOut.close();
    }
}

TEST(PhaseC1UtilSafety, saveNameMarkupEscapePlaceholderAndAliveFlag) {
    // Empty u8string_view (data() == nullptr) and non-NUL-terminated substring
    EXPECT_EQ(SaveNameUtils::parseFilenameFromWildcardString(std::u8string_view{}, u8"a.pdf", u8"b.xopp"), u8"");
    const std::u8string backing = u8"%{name}_suffix";
    const std::u8string_view slice(backing.data(), 7);  // "%{name}" without NUL at slice[7]
    EXPECT_EQ(SaveNameUtils::parseFilenameFromWildcardString(slice, u8"doc.pdf", u8""), u8"doc");

    // Empty markup_escape
    EXPECT_EQ(StringUtils::markup_escape(std::string_view{}), "");
    EXPECT_EQ(StringUtils::markup_escape("<a&b>"), "&lt;a&amp;b&gt;");

    // PlaceholderString char overload
    EXPECT_EQ(FS(FORMAT_STR("char='{1}', int={2}") % 'Z' % 42), "char='Z', int=42");

    // Util::execInUiThread compiles cleanly with lvalue functor
    auto lvalueCb = []() {};
    Util::execInUiThread(lvalueCb);
    while (g_main_context_iteration(nullptr, FALSE)) {}

    // AliveFlag / AliveToken lifecycle
    xoj::util::AliveFlag flag;
    auto token1 = flag.token();
    EXPECT_TRUE(flag.isAlive());
    EXPECT_TRUE(token1.isAlive());
    EXPECT_TRUE(static_cast<bool>(token1));

    flag.reset();
    EXPECT_FALSE(token1.isAlive());
    auto token2 = flag.token();
    EXPECT_TRUE(token2.isAlive());
    flag.invalidate();
    EXPECT_FALSE(flag.isAlive());
    EXPECT_FALSE(token2.isAlive());
}
