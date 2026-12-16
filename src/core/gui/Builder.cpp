#include "Builder.h"

#include <string_view>

#include "util/StringUtils.h"

#include "GladeSearchpath.h"  // for GladeSearchpath
#include "filesystem.h"       // for path

namespace {
fs::path resolveUiFile(GladeSearchpath* gladeSearchPath, const std::string& uiFile) {
    constexpr std::string_view gladeExt = ".glade";
    if (uiFile.size() >= gladeExt.size() &&
        uiFile.compare(uiFile.size() - gladeExt.size(), gladeExt.size(), gladeExt) == 0) {
        std::string uiName = uiFile.substr(0, uiFile.size() - gladeExt.size()) + ".ui";
        if (auto uiPath = gladeSearchPath->findFile("", uiName); !uiPath.empty()) {
            return uiPath;
        }
    }
    return gladeSearchPath->findFile("", uiFile);
}
}  // namespace

Builder::Builder(GladeSearchpath* gladeSearchPath, const std::string& uiFile):
        builder(gtk_builder_new_from_file(char_cast(resolveUiFile(gladeSearchPath, uiFile).u8string().c_str())),
                xoj::util::adopt) {}
