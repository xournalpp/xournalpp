/*
 * Xournal++
 *
 * Toolbar definitions model
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <string>
#include <vector>

#include <glib.h>

#include "filesystem.h"

class ToolbarData;
struct Palette;

class ToolbarModel {
public:
    /// The layout used when none is selected or the selected one does not exist (any more)
    static constexpr const char* DEFAULT_ID = "Keyboard";

    ToolbarModel();
    virtual ~ToolbarModel();

private:
    ToolbarModel(const ToolbarModel& other);
    void operator=(const ToolbarModel& other);

public:
    const std::vector<std::unique_ptr<ToolbarData>>& getToolbars() const;
    /// The layout with this id, or the default layout, or nullptr if there is none at all
    ToolbarData* findOrDefault(const std::string& id) const;
    bool parse(fs::path const& filepath, bool predefined, const Palette& colorPalette);

private:
    bool existsId(const std::string& id) const;
    void parseGroup(GKeyFile* config, const char* group, bool predefined, const Palette& colorPalette);

private:
    std::vector<std::unique_ptr<ToolbarData>> toolbars;
};
