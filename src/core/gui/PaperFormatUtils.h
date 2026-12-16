/*
 * Xournal++
 *
 * Paper format utilities
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <string>
#include <variant>
#include <vector>

#include <gtk/gtk.h>

#include "util/raii/GObjectSPtr.h"
#include "util/raii/GtkPaperSizeUPtr.h"

namespace PaperFormatUtils {
/**
 * @brief A vector of menu options, either being a GtkPaperSize or the displayed name of the option.
 * @details The variant facilitates adding options which can't be expressed as a GtkPaperSize (e.g. a custom option
 *      or a copy current page format option)
 */
using PaperFormatMenuOptionVector = std::vector<std::variant<std::string, xoj::util::GtkPaperSizeUPtr>>;

/**
 * @brief Loads the default PaperSizes into the passed vector
 * @param menuOptions The vector containing the menu options
 */
void loadDefaultPaperSizes(PaperFormatMenuOptionVector& menuOptions);

/**
 * @brief Creates a GListModel (GtkStringList) for the given paper format options
 */
xoj::util::GObjectSPtr<GListModel> createPaperFormatModel(const PaperFormatMenuOptionVector& menuOptions);

/**
 * @brief Adds the entries passed as vector of GtkPaperSize entries and/or special entries to the given dropdown
 * @param menuOptions The vector of menu options
 * @param paperFormatDropDown A pointer to the dropdown which should be configured as a paper format dropdown
 */
void fillPaperFormatDropDown(const PaperFormatMenuOptionVector& menuOptions, GtkDropDown* paperFormatDropDown);

/**
 * @brief Formats a numeric page dimension dropping insignificant trailing zeros ("210.00" -> "210", "21.50" -> "21.5")
 */
std::string formatDimension(double v);
}  // namespace PaperFormatUtils
