/*
 * Xournal++
 *
 * Handles different page background types
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <optional>
#include <string>       // for string
#include <string_view>  // for string_view
#include <vector>       // for vector

#include <glib.h>  // for GKeyFile

#include "model/PageType.h"  // for PageTypeFormat, PageType
#include "model/PaperSize.h"

#include "filesystem.h"  // for path

class PageTypeInfo {
public:
    PageType page;
    std::string name;
};

class GladeSearchpath;
class Settings;

class PageTypeHandler {
public:
    PageTypeHandler(GladeSearchpath* gladeSearchPath, const Settings& settings);
    virtual ~PageTypeHandler();

public:
    const std::vector<std::unique_ptr<PageTypeInfo>>& getPageTypes() const;
    const std::vector<std::unique_ptr<PageTypeInfo>>& getSpecialPageTypes() const;
    static PageTypeFormat getPageTypeFormatForString(std::string_view format);
    static std::string getStringForPageTypeFormat(const PageTypeFormat& format);
    const PageTypeInfo* getInfoOn(const PageType& pt) const;

    /**
     * @brief (Un)set the page type for newly created pages
     * @param pageType The new page type.
     *      Passing std::nullopt will unset the page type.
     *      If the page type is not set, newly created pages will have the same type as the current page.
     */
    void setPageTypeForNewPages(const std::optional<PageType>& pageType);
    auto getPageTypeForNewPages() const -> const std::optional<PageType>&;
    /**
     * @brief (Un)set the paper size for newly created pages
     * @param paperSize The new paper size.
     *      Passing std::nullopt will unset the paper size.
     *      If the page size is not set, newly created pages will have the same format as the current page.
     */
    void setPaperSizeForNewPages(const std::optional<PaperSize>& paperSize);
    auto getPaperSizeForNewPages() const -> const std::optional<PaperSize>&;


private:
    bool parseIni(fs::path const& filepath);
    void loadFormat(GKeyFile* config, const char* group);

private:
    std::vector<std::unique_ptr<PageTypeInfo>> types;
    std::vector<std::unique_ptr<PageTypeInfo>> specialTypes;

    std::optional<PageType> pageTypeForNewPages;
    std::optional<PaperSize> paperSizeForNewPages;
};
