/*
 * Xournal++
 *
 * Xournal util functions
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstdlib>      // size_t
#include <functional>   // for function
#include <limits>       // for numeric_limits
#include <string>       // for string
#include <type_traits>  // for decay_t, is_convertible_v
#include <typeinfo>     // for typeid
#include <utility>
#include <vector>       // for vector

#include <cairo.h>  // for cairo_t, cairo_set_dash
#include <glib.h>   // for G_PRIORITY_DEFAULT_IDLE, gboolean, gchar, gint

#include "util/Stacktrace.h"
#include "util/glib_casts.h"

#include "Point.h"

class OutputStream;

namespace Util {

#if defined(_MSC_VER)
using PID = uint32_t;  // DWORD
#else
using PID = int32_t;  // pid
#endif

auto getPid() -> PID;

/**
 * Wrap the system call to redirect errors to a dialog
 */
void systemWithMessage(const char* command);

using ErrorDialogHandler = void (*)(const std::string& msg);
void setErrorDialogHandler(ErrorDialogHandler handler);
void showErrorDialog(const std::string& msg);

/**
 * Check if currently running in a Flatpak sandbox
 */
bool isFlatpakInstallation();

/**
 * Execute the callback in the UI Thread.
 *
 * Make sure the container class is not deleted before the UI stuff is finished!
 */
template <typename Fun>
void execInUiThread(Fun&& callback, gint priority = G_PRIORITY_DEFAULT_IDLE) {
    using Decayed = std::decay_t<Fun>;
    if constexpr (std::is_convertible_v<Decayed, GSourceFunc>) {
        g_idle_add_full(priority, static_cast<GSourceFunc>(callback), nullptr, nullptr);
    } else {
        constexpr auto fn = +[](gpointer functor) -> int {
            auto* fun = static_cast<Decayed*>(functor);
            (*fun)();
            return G_SOURCE_REMOVE;
        };
        g_idle_add_full(priority, fn, new Decayed(std::forward<Fun>(callback)), &xoj::util::destroy_cb<Decayed>);
    }
}

inline void cairo_set_dash_from_vector(cairo_t* cr, const std::vector<double>& dashes, double offset) {
    cairo_set_dash(cr, dashes.data(), static_cast<int>(dashes.size()), offset);
}

/**
 * Format coordinates to use 8 digits of precision https://m.xkcd.com/2170/
 * This function directly writes to the given OutputStream.
 */
extern void writeCoordinateString(OutputStream* out, double xVal, double yVal);

constexpr const gchar* PRECISION_FORMAT_STRING = "%.8g";

constexpr const auto DPI_NORMALIZATION_FACTOR = 72.0;

/**
 * Get the demangled name string of type T
 */
template <typename T>
std::string demangledTypeName() {
    return Stacktrace::demangle(typeid(T).name());
}

}  // namespace Util

constexpr auto npos = std::numeric_limits<size_t>::max();
