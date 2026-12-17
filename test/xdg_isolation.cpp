/*
 * Xournal++
 *
 * This file is part of the Xournal UnitTests
 *
 * Redirects the XDG base directories of the test process into a throw-away directory before anything else runs.
 * Tests create real Controls, which load and save settings.xml; running a test binary directly (as CI does) must never
 * touch the developer's own ~/.config, ~/.local/share or ~/.cache. This complements the environment that ctest sets.
 * TMPDIR gets a private directory too, so tests that write fixed file names to the temp directory (e.g. the save/reload
 * round trips in LoadHandlerTest) cannot race against each other when ctest runs them in parallel.
 *
 * @license GNU GPLv2 or later
 */

#include <cstdlib>
#include <filesystem>
#include <system_error>

#include <glib.h>

namespace {

std::filesystem::path& isolatedRoot() {
    static std::filesystem::path root;
    return root;
}

void removeIsolatedRoot() {
    std::error_code ec;
    if (!isolatedRoot().empty()) {
        std::filesystem::remove_all(isolatedRoot(), ec);
    }
}

// Priority 101: run before the constructors of other translation units and libraries that might query the user
// directories (GLib caches them on first use).
__attribute__((constructor(101))) void isolateXdgDirectories() {
    gchar* root = g_dir_make_tmp("xournalpp-test-xdg-XXXXXX", nullptr);
    if (root == nullptr) {
        return;  // Keep the environment (e.g. set by ctest) rather than failing before main()
    }
    isolatedRoot() = root;

    const struct {
        const char* var;
        const char* sub;
    } dirs[] = {
            {"XDG_CONFIG_HOME", "config"}, {"XDG_DATA_HOME", "data"}, {"XDG_CACHE_HOME", "cache"}, {"TMPDIR", "tmp"}};
    for (const auto& d: dirs) {
        gchar* path = g_build_filename(root, d.sub, nullptr);
        g_mkdir_with_parents(path, 0700);
        g_setenv(d.var, path, TRUE);
        g_free(path);
    }
    g_free(root);

    std::atexit(removeIsolatedRoot);
}

}  // namespace
