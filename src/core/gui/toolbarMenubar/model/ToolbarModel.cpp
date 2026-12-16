#include "ToolbarModel.h"

#include <algorithm>  // for any_of
#include <cstddef>  // for size_t

#include "util/StringUtils.h"
#include "util/i18n.h"  // for FS, _F

#include "ToolbarData.h"  // for ToolbarData
#include "filesystem.h"   // for path

ToolbarModel::ToolbarModel() = default;
ToolbarModel::~ToolbarModel() = default;

auto ToolbarModel::getToolbars() const -> const std::vector<std::unique_ptr<ToolbarData>>& { return this->toolbars; }

void ToolbarModel::parseGroup(GKeyFile* config, const char* group, bool predefined, const Palette& colorPalette) {
    auto data = std::make_unique<ToolbarData>(predefined);

    data->name = (predefined ? "predef_" : "custom_");
    data->id = group;

    data->load(config, group, colorPalette);

    // A custom group may already use the newly shipped layout's identifier.
    if (!predefined && data->getId() == DEFAULT_ID && existsId(data->getId())) {
        const std::string base = std::string(DEFAULT_ID) + " (Custom)";
        std::string id = base;
        for (int suffix = 2; g_key_file_has_group(config, id.c_str()) || existsId(id); ++suffix) {
            id = base + " " + std::to_string(suffix);
        }
        data->setId(std::move(id));
        data->setName(FS(_F("{1} (Custom)") % data->getName()));
    }

    this->toolbars.emplace_back(std::move(data));
}

auto ToolbarModel::parse(fs::path const& filepath, bool predefined, const Palette& colorPalette) -> bool {
    GKeyFile* config = g_key_file_new();
    g_key_file_set_list_separator(config, ',');
    if (!g_key_file_load_from_file(config, char_cast(filepath.u8string().c_str()), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_free(config);
        return false;
    }

    gsize length = 0;
    gchar** groups = g_key_file_get_groups(config, &length);

    for (gsize i = 0; i < length; i++) {
        parseGroup(config, groups[i], predefined, colorPalette);
    }

    g_strfreev(groups);
    g_key_file_free(config);
    return true;
}

auto ToolbarModel::existsId(const std::string& id) const -> bool {
    return std::any_of(toolbars.begin(), toolbars.end(), [&id](const auto& d) { return d->getId() == id; });
}

auto ToolbarModel::findOrDefault(const std::string& id) const -> ToolbarData* {
    for (const char* wanted: {id.c_str(), DEFAULT_ID}) {
        auto it = std::find_if(toolbars.begin(), toolbars.end(), [&](const auto& d) { return d->getId() == wanted; });
        if (it != toolbars.end()) {
            return it->get();
        }
    }
    return nullptr;
}
