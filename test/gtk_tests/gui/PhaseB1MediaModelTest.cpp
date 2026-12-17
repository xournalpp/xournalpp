#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <adwaita.h>
#include <config-test.h>
#include <gio/gio.h>
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "control/ClipboardHandler.h"
#include "control/Control.h"
#include "control/jobs/XournalScheduler.h"
#include "control/settings/Settings.h"
#include "control/tools/EditSelection.h"
#include "control/zoom/ZoomControl.h"
#include "gui/GladeSearchpath.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "model/Document.h"
#include "model/Image.h"
#include "model/ImageCodec.h"
#include "model/PageRef.h"
#include "model/XojPage.h"
#include "util/PathUtil.h"
#include "util/raii/GObjectSPtr.h"
#include "util/serializing/ObjectInputStream.h"

#include "filesystem.h"

namespace {

int drainMainContext(int maxIterations = 200) {
    int count = 0;
    while (count < maxIterations && g_main_context_iteration(nullptr, false)) {
        ++count;
    }
    return count;
}

template <typename Pred>
bool waitForMainLoopCondition(Pred&& pred, int timeoutMs = 2000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        drainMainContext(50);
        if (pred()) {
            return true;
        }
        g_usleep(5'000);
    }
    drainMainContext(50);
    return pred();
}

std::string makeMinimalAnimatedGif() {
    auto make4PxBlock = [](uint8_t c) {
        const uint32_t bits =
                4U | (static_cast<uint32_t>(c) << 3U) | (static_cast<uint32_t>(c) << 6U) | (6U << 9U) | (5U << 12U);
        std::string blk;
        blk.push_back(0x02);
        blk.push_back(0x02);
        blk.push_back(static_cast<char>(bits & 0xFFU));
        blk.push_back(static_cast<char>((bits >> 8U) & 0xFFU));
        blk.push_back(0x00);
        return blk;
    };

    using namespace std::string_view_literals;
    std::string gif;
    gif += "GIF89a"sv;
    gif += "\x02\x00\x02\x00"sv;
    gif.push_back(static_cast<char>(0x80));
    gif.push_back(0x00);
    gif.push_back(0x00);
    gif += "\xFF\x00\x00\x00\x00\xFF"sv;
    gif += "\x21\xFF\x0BNETSCAPE2.0\x03\x01\x00\x00\x00"sv;
    for (uint8_t f = 0; f < 2; ++f) {
        gif += "\x21\xF9\x04\x00\x0A\x00\x00\x00"sv;
        gif += "\x2C\x00\x00\x00\x00\x02\x00\x02\x00\x00"sv;
        gif += make4PxBlock(f);
    }
    gif.push_back(0x3B);
    return gif;
}

class RecordingClipboardListener final: public ClipboardListener {
public:
    void clipboardCutCopyEnabled(bool enabled) override { cutCopyEnabled = enabled; }
    void clipboardPasteEnabled(bool enabled) override { pasteEnabled = enabled; }
    void clipboardPasteText(std::string text) override { texts.push_back(std::move(text)); }
    void clipboardPasteImage(GdkPixbuf* /*img*/) override { ++pixbufCalls; }
    void clipboardPasteImageData(std::string data) override { imageDataPayloads.push_back(std::move(data)); }
    void clipboardPasteXournal(ObjectInputStream& /*in*/) override { ++xournalCalls; }
    void deleteSelection() override { ++deleteCalls; }

    bool cutCopyEnabled = false;
    bool pasteEnabled = false;
    std::vector<std::string> texts;
    std::vector<std::string> imageDataPayloads;
    int pixbufCalls = 0;
    int xournalCalls = 0;
    int deleteCalls = 0;
};

class PhaseB1ClipboardTest: public ::testing::Test {
protected:
    void SetUp() override {
        if (!gtk_init_check()) {
            GTEST_SKIP() << "Requires a GTK display";
        }
        adw_init();
        display = gdk_display_get_default();
        if (!display) {
            GTEST_SKIP() << "Requires a default GdkDisplay";
        }
        clipboard = GDK_CLIPBOARD(g_object_new(GDK_TYPE_CLIPBOARD, "display", display, nullptr));
        ASSERT_NE(clipboard, nullptr);
    }

    void TearDown() override {
        if (clipboard) {
            gdk_clipboard_set_content(clipboard, nullptr);
            g_object_unref(clipboard);
            clipboard = nullptr;
            drainMainContext();
        }
    }

    GdkDisplay* display = nullptr;
    GdkClipboard* clipboard = nullptr;
};

TEST_F(PhaseB1ClipboardTest, uriOnlyImagePasteWorksWithoutTextureAndPreservesBytes) {
    const std::string gifBytes = makeMinimalAnimatedGif();
    const fs::path gifPath = Util::getTmpDirSubfolder() / "phaseb1-uri-paste.gif";
    {
        std::ofstream out(gifPath, std::ios::binary);
        out.write(gifBytes.data(), static_cast<std::streamsize>(gifBytes.size()));
    }
    ASSERT_TRUE(fs::exists(gifPath));

    GFile* gfile = g_file_new_for_path(gifPath.c_str());
    GdkFileList* fileList = gdk_file_list_new_from_array(&gfile, 1);
    xoj::util::GObjectSPtr<GdkContentProvider> provider(gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, fileList),
                                                        xoj::util::adopt);
    g_boxed_free(GDK_TYPE_FILE_LIST, fileList);
    g_object_unref(gfile);

    ASSERT_TRUE(gdk_clipboard_set_content(clipboard, provider.get()));
    drainMainContext();

    auto listener = std::make_unique<RecordingClipboardListener>();
    auto handler = std::make_unique<ClipboardHandler>(listener.get(), clipboard);

    EXPECT_TRUE(listener->pasteEnabled) << "URI-only clipboard without GDK_TYPE_TEXTURE must enable paste";

    ASSERT_TRUE(handler->paste());
    ASSERT_TRUE(waitForMainLoopCondition([&]() { return !listener->imageDataPayloads.empty(); }));
    EXPECT_EQ(listener->imageDataPayloads.front(), gifBytes);
    EXPECT_EQ(listener->pixbufCalls, 0);

    handler.reset();
    listener.reset();
    fs::remove(gifPath);
}

TEST_F(PhaseB1ClipboardTest, texturePasteAvoidsDoublePngEncodeByPassingEncodedBytesDirectly) {
    static constexpr uint8_t rgba[4 * 4 * 4] = {
            255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
            255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
            255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
    };
    GBytes* texBytes = g_bytes_new(rgba, sizeof(rgba));
    xoj::util::GObjectSPtr<GdkTexture> texture(gdk_memory_texture_new(4, 4, GDK_MEMORY_R8G8B8A8, texBytes, 4 * 4),
                                               xoj::util::adopt);
    g_bytes_unref(texBytes);
    xoj::util::GObjectSPtr<GdkContentProvider> provider(gdk_content_provider_new_typed(GDK_TYPE_TEXTURE, texture.get()),
                                                        xoj::util::adopt);

    ASSERT_TRUE(gdk_clipboard_set_content(clipboard, provider.get()));
    drainMainContext();

    auto listener = std::make_unique<RecordingClipboardListener>();
    auto handler = std::make_unique<ClipboardHandler>(listener.get(), clipboard);
    ASSERT_TRUE(listener->pasteEnabled);

    ASSERT_TRUE(handler->paste());
    ASSERT_TRUE(waitForMainLoopCondition([&]() { return !listener->imageDataPayloads.empty(); }));
    EXPECT_EQ(listener->pixbufCalls, 0) << "Texture paste should route directly via clipboardPasteImageData";
    const auto probe = xoj::media::probeEncodedImage(listener->imageDataPayloads.front());
    EXPECT_EQ(probe.format, xoj::media::ImageFormat::Png)
            << "formatName=" << probe.formatName << " mime=" << probe.mimeType
            << " size=" << listener->imageDataPayloads.front().size()
            << " head=" << listener->imageDataPayloads.front().substr(0, 16);
    EXPECT_EQ(probe.width, 4U);
    EXPECT_EQ(probe.height, 4U);
}

TEST_F(PhaseB1ClipboardTest, destroyingHandlerDuringPendingAsyncPasteIsUafSafe) {
    const std::string gifBytes = makeMinimalAnimatedGif();
    const fs::path gifPath = Util::getTmpDirSubfolder() / "phaseb1-uaf-teardown.gif";
    {
        std::ofstream out(gifPath, std::ios::binary);
        out.write(gifBytes.data(), static_cast<std::streamsize>(gifBytes.size()));
    }

    // 1. URI file read teardown
    {
        GFile* gfile = g_file_new_for_path(gifPath.c_str());
        GdkFileList* fileList = gdk_file_list_new_from_array(&gfile, 1);
        xoj::util::GObjectSPtr<GdkContentProvider> provider(
                gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, fileList), xoj::util::adopt);
        g_boxed_free(GDK_TYPE_FILE_LIST, fileList);
        g_object_unref(gfile);

        ASSERT_TRUE(gdk_clipboard_set_content(clipboard, provider.get()));
        drainMainContext();

        auto listener = std::make_unique<RecordingClipboardListener>();
        auto handler = std::make_unique<ClipboardHandler>(listener.get(), clipboard);
        ASSERT_TRUE(handler->paste());
        // Destroy handler and listener immediately before async callbacks run
        handler.reset();
        listener.reset();
        waitForMainLoopCondition([]() { return false; }, 100);
    }

    // 2. Encoded MIME stream teardown
    {
        GBytes* raw = g_bytes_new(gifBytes.data(), gifBytes.size());
        xoj::util::GObjectSPtr<GdkContentProvider> provider(gdk_content_provider_new_for_bytes("image/gif", raw),
                                                            xoj::util::adopt);
        g_bytes_unref(raw);
        ASSERT_TRUE(gdk_clipboard_set_content(clipboard, provider.get()));
        drainMainContext();

        auto listener = std::make_unique<RecordingClipboardListener>();
        auto handler = std::make_unique<ClipboardHandler>(listener.get(), clipboard);
        ASSERT_TRUE(handler->paste());
        handler.reset();
        listener.reset();
        waitForMainLoopCondition([]() { return false; }, 100);
    }

    // 3. Texture read teardown
    {
        static constexpr uint8_t px[4] = {255, 0, 0, 255};
        GBytes* texBytes = g_bytes_new(px, sizeof(px));
        xoj::util::GObjectSPtr<GdkTexture> texture(gdk_memory_texture_new(1, 1, GDK_MEMORY_R8G8B8A8, texBytes, 4),
                                                   xoj::util::adopt);
        g_bytes_unref(texBytes);
        xoj::util::GObjectSPtr<GdkContentProvider> provider(
                gdk_content_provider_new_typed(GDK_TYPE_TEXTURE, texture.get()), xoj::util::adopt);
        ASSERT_TRUE(gdk_clipboard_set_content(clipboard, provider.get()));
        drainMainContext();

        auto listener = std::make_unique<RecordingClipboardListener>();
        auto handler = std::make_unique<ClipboardHandler>(listener.get(), clipboard);
        ASSERT_TRUE(handler->paste());
        handler.reset();
        listener.reset();
        waitForMainLoopCondition([]() { return false; }, 100);
    }

    fs::remove(gifPath);
}

TEST_F(PhaseB1ClipboardTest, copySingleAnimatedImagePreservesNativeMimeAndFallbackTexture) {
    GladeSearchpath paths;
    paths.addSearchDirectory(fs::path(PROJECT_BINARY_DIR) / "ui");
    paths.addSearchDirectory(fs::path(PROJECT_SOURCE_DIR) / "ui");

    static int appCounter = 0;
    const std::string appId = "com.github.xournalpp.PhaseB1ClipboardTest.t" + std::to_string(++appCounter);
    GtkApplication* app = gtk_application_new(appId.c_str(), G_APPLICATION_NON_UNIQUE);
    GError* regErr = nullptr;
    ASSERT_TRUE(g_application_register(G_APPLICATION(app), nullptr, &regErr))
            << (regErr ? regErr->message : "unknown error");

    auto control = std::make_unique<Control>(G_APPLICATION(app), &paths);
    control->getSettings()->setAutosaveEnabled(false);
    auto window = std::make_unique<MainWindow>(&paths, control.get(), app);
    control->initWindow(window.get(), true);
    window->populate(&paths);
    control->openFileWithoutSavingTheCurrentDocument({}, false, -1, [](bool) {});
    window->show(nullptr);
    drainMainContext();
    control->getZoomControl()->setZoom(1.0);
    control->getScheduler()->start();

    PageRef page = control->getCurrentPage();
    ASSERT_TRUE(page);
    auto* xournal = window->getXournal();
    auto* pageView = xournal->getViewFor(0);
    ASSERT_NE(pageView, nullptr);

    const std::string gifBytes = makeMinimalAnimatedGif();
    auto img = std::make_unique<Image>();
    img->setImage(gifBytes);
    img->setTransformation(xoj::util::Matrix::SCALING(10.0, 10.0));
    auto sel = SelectionFactory::createFromFloatingElement(control.get(), page, page->getSelectedLayer(), pageView,
                                                           std::move(img));

    auto listener = std::make_unique<RecordingClipboardListener>();
    GdkClipboard* winClip = this->clipboard;
    auto handler = std::make_unique<ClipboardHandler>(listener.get(), winClip);
    handler->setSelection(sel.get());
    ASSERT_TRUE(handler->copy());
    drainMainContext();

    GdkContentFormats* formats = gdk_clipboard_get_formats(winClip);
    EXPECT_TRUE(gdk_content_formats_contain_mime_type(formats, "application/xournal"));
    EXPECT_TRUE(gdk_content_formats_contain_mime_type(formats, "image/gif"));
    EXPECT_TRUE(gdk_content_formats_contain_mime_type(formats, "image/png"));
    EXPECT_TRUE(gdk_content_formats_contain_gtype(formats, GDK_TYPE_TEXTURE));

    // Read back image/gif asynchronously (writing happens on the same main loop)
    struct ReadResult {
        bool done = false;
        std::string bytes;
    } readRes;

    const char* mimes[] = {"image/gif", nullptr};
    gdk_clipboard_read_async(
            winClip, mimes, G_PRIORITY_DEFAULT, nullptr,
            +[](GObject* src, GAsyncResult* res, gpointer userData) {
                auto* out = static_cast<ReadResult*>(userData);
                GError* err = nullptr;
                const char* outMime = nullptr;
                GInputStream* stream = gdk_clipboard_read_finish(GDK_CLIPBOARD(src), res, &outMime, &err);
                g_clear_error(&err);
                if (!stream) {
                    out->done = true;
                    return;
                }
                struct Pump {
                    ReadResult* out;
                    GInputStream* stream;
                    static void onChunk(GObject* s, GAsyncResult* r, gpointer data) {
                        auto* p = static_cast<Pump*>(data);
                        GError* e = nullptr;
                        GBytes* b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(s), r, &e);
                        g_clear_error(&e);
                        if (!b || g_bytes_get_size(b) == 0) {
                            if (b) {
                                g_bytes_unref(b);
                            }
                            g_object_unref(p->stream);
                            p->out->done = true;
                            delete p;
                            return;
                        }
                        gsize len = 0;
                        const void* ptr = g_bytes_get_data(b, &len);
                        p->out->bytes.append(static_cast<const char*>(ptr), len);
                        g_bytes_unref(b);
                        g_input_stream_read_bytes_async(p->stream, 4096, G_PRIORITY_DEFAULT, nullptr, onChunk, p);
                    }
                };
                auto* pump = new Pump{out, stream};
                g_input_stream_read_bytes_async(stream, 4096, G_PRIORITY_DEFAULT, nullptr, Pump::onChunk, pump);
            },
            &readRes);

    ASSERT_TRUE(waitForMainLoopCondition([&]() { return readRes.done; }));
    EXPECT_EQ(readRes.bytes, gifBytes);

    handler.reset();
    sel.reset();
    control->clearSelection();
    control->getScheduler()->stop();
    drainMainContext();
    window.reset();
    drainMainContext();
    control.reset();
    g_object_unref(app);
    drainMainContext();
}

}  // namespace
