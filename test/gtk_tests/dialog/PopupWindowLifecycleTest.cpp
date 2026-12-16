/*
 * Xournal++
 *
 * GTK integration tests for PopupWindowWrapper and GtkWindowUPtr lifecycle safety.
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include "util/PopupWindowWrapper.h"
#include "util/raii/GtkWindowUPtr.h"

#include "GtkTest.h"

namespace {

struct TestPopupDialog {
    xoj::util::GtkWindowUPtr window;
    int* destroyCount = nullptr;
    bool closeRequested = false;

    TestPopupDialog(int* destroyCount, bool destroyWithParent):
            window(GTK_WINDOW(gtk_window_new())), destroyCount(destroyCount) {
        gtk_window_set_destroy_with_parent(window.get(), destroyWithParent);
        g_signal_connect(window.get(), "close-request", G_CALLBACK(+[](GtkWindow*, gpointer data) -> gboolean {
                             static_cast<TestPopupDialog*>(data)->closeRequested = true;
                             return false;
                         }),
                         this);
    }

    ~TestPopupDialog() {
        if (destroyCount) {
            ++(*destroyCount);
        }
    }

    GtkWindow* getWindow() const { return window.get(); }
};

struct TestNativePopupDialog {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    xoj::util::GtkNativeDialogUPtr dialog;
    int* destroyCount = nullptr;

    explicit TestNativePopupDialog(int* destroyCount):
            dialog(GTK_NATIVE_DIALOG(gtk_file_chooser_native_new("Test", nullptr, GTK_FILE_CHOOSER_ACTION_OPEN,
                                                                 "OK", "Cancel"))),
            destroyCount(destroyCount) {}

    ~TestNativePopupDialog() {
        if (destroyCount) {
            ++(*destroyCount);
        }
    }

    GtkNativeDialog* getNativeDialog() const { return dialog.get(); }
#pragma GCC diagnostic pop
};

}  // namespace

class PopupWindowLifecycleTest: public GtkTest {
    void runTest(GtkApplication* app) override {
        // 1. destroy-with-parent must delete C++ dialog once when parent window is destroyed (no leak, no double-free)
        {
            GtkWindow* parent = GTK_WINDOW(gtk_application_window_new(app));
            int destroyCount = 0;
            {
                xoj::popup::PopupWindowWrapper<TestPopupDialog> popup(&destroyCount, true);
                popup.show(parent);
                EXPECT_EQ(destroyCount, 0);
            }
            EXPECT_EQ(destroyCount, 0);

            gtk_window_destroy(parent);
            while (g_main_context_iteration(nullptr, FALSE)) {}
            EXPECT_EQ(destroyCount, 1);
        }

        // 2. Normal user close ("close-request" -> GTK destroy) runs close-request handler and deletes once
        {
            GtkWindow* parent = GTK_WINDOW(gtk_application_window_new(app));
            int destroyCount = 0;
            GtkWindow* childWin = nullptr;
            bool closeRequested = false;
            {
                xoj::popup::PopupWindowWrapper<TestPopupDialog> popup(&destroyCount, true);
                childWin = popup.getPopup()->getWindow();
                g_signal_connect(childWin, "close-request",
                                 G_CALLBACK(+[](GtkWindow*, gpointer flag) -> gboolean {
                                     *static_cast<bool*>(flag) = true;
                                     return false;
                                 }),
                                 &closeRequested);
                popup.show(parent);
            }
            gtk_window_close(childWin);
            while (g_main_context_iteration(nullptr, FALSE)) {}
            EXPECT_TRUE(closeRequested);
            EXPECT_EQ(destroyCount, 1);

            gtk_window_destroy(parent);
            while (g_main_context_iteration(nullptr, FALSE)) {}
            EXPECT_EQ(destroyCount, 1);
        }

        // 3. GtkWindowUPtr tracks external gtk_window_destroy() cleanly without double-destroy
        {
            GtkWindow* raw = GTK_WINDOW(gtk_window_new());
            xoj::util::GtkWindowUPtr winPtr(raw);
            EXPECT_EQ(winPtr.get(), raw);
            EXPECT_TRUE(static_cast<bool>(winPtr));

            gtk_window_destroy(raw);
            EXPECT_EQ(winPtr.get(), nullptr);
            EXPECT_FALSE(static_cast<bool>(winPtr));
            winPtr.reset();  // Must be a safe no-op
        }

        // 4. PopupWindowWrapper::showNative() else-branch frees wrapper on GtkNativeDialog "response"
        {
            GtkWindow* parent = GTK_WINDOW(gtk_application_window_new(app));
            int destroyCount = 0;
            GtkNativeDialog* native = nullptr;
            {
                xoj::popup::PopupWindowWrapper<TestNativePopupDialog> popup(&destroyCount);
                native = popup.getPopup()->getNativeDialog();
                popup.showNative(parent);
                EXPECT_EQ(destroyCount, 0);
            }
            g_signal_emit_by_name(native, "response", GTK_RESPONSE_CANCEL);
            while (g_main_context_iteration(nullptr, FALSE)) {}
            EXPECT_EQ(destroyCount, 1);

            gtk_window_destroy(parent);
            while (g_main_context_iteration(nullptr, FALSE)) {}
        }
    }
};

TEST_F(PopupWindowLifecycleTest, destroyWithParentAndExternalDestroyDoNotLeakOrDoubleFree) {}
