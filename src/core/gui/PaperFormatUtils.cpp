#include "PaperFormatUtils.h"

#include <cstdio>

#include "util/GListView.h"
#include "util/StringUtils.h"
#include "util/raii/GObjectSPtr.h"

using xoj::util::GtkPaperSizeUPtr;

void PaperFormatUtils::loadDefaultPaperSizes(PaperFormatMenuOptionVector& paperSizes) {
    GList* default_sizes = gtk_paper_size_get_paper_sizes(false);
    for (auto& s: GListView<GtkPaperSize>(default_sizes)) {
        std::string name = gtk_paper_size_get_name(&s);
        if (name == GTK_PAPER_NAME_A3 || name == GTK_PAPER_NAME_A4 || name == GTK_PAPER_NAME_A5 ||
            name == GTK_PAPER_NAME_LETTER || name == GTK_PAPER_NAME_LEGAL) {
            paperSizes.emplace_back(GtkPaperSizeUPtr(&s));
        } else {
            gtk_paper_size_free(&s);
        }
    }
    g_list_free(default_sizes);

    // Name format: ftp://ftp.pwg.org/pub/pwg/candidates/cs-pwgmsn10-20020226-5101.1.pdf
    paperSizes.emplace_back(GtkPaperSizeUPtr(gtk_paper_size_new("custom_16x9_320x180mm")));
    paperSizes.emplace_back(GtkPaperSizeUPtr(gtk_paper_size_new("custom_4x3_320x240mm")));
}

xoj::util::GObjectSPtr<GListModel> PaperFormatUtils::createPaperFormatModel(
        const PaperFormatMenuOptionVector& menuOptions) {
    xoj::util::GObjectSPtr<GtkStringList> store(gtk_string_list_new(nullptr), xoj::util::adopt);

    for (const auto& menuOption: menuOptions) {
        if (std::holds_alternative<GtkPaperSizeUPtr>(menuOption)) {
            const auto& size = std::get<GtkPaperSizeUPtr>(menuOption);

            std::string displayName = gtk_paper_size_get_display_name(size.get());
            if (StringUtils::startsWith(displayName, "custom_")) {
                displayName = displayName.substr(7);
            }
            gtk_string_list_append(store.get(), displayName.c_str());
        } else {
            // Special non-GtkPaperSize option
            const std::string& displayName = std::get<std::string>(menuOption);
            gtk_string_list_append(store.get(), displayName.c_str());
        }
    }

    return xoj::util::GObjectSPtr<GListModel>(G_LIST_MODEL(store.get()), xoj::util::ref);
}

void PaperFormatUtils::fillPaperFormatDropDown(const PaperFormatMenuOptionVector& menuOptions,
                                               GtkDropDown* paperFormatDropDown) {
    auto model = createPaperFormatModel(menuOptions);
    gtk_drop_down_set_model(paperFormatDropDown, model.get());
}

std::string PaperFormatUtils::formatDimension(double v) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.2f", v);
    std::string str = buffer;
    while (!str.empty() && str.back() == '0' && str.find_first_of(".,") != std::string::npos) {
        str.pop_back();
    }
    if (!str.empty() && (str.back() == '.' || str.back() == ',')) {
        str.pop_back();
    }
    return str;
}
