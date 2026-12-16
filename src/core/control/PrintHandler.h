/*
 * Xournal++
 *
 * Prints a document
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>     // for size_t
#include <functional>  // for function
#include <memory>      // for unique_ptr

#include <gtk/gtk.h>  // for GtkWindow, GtkPrintSettings

#include "filesystem.h"  // for path

class Document;

namespace PrintHandler {
class PrintSession {
public:
    virtual ~PrintSession() = default;
    virtual void cancel() = 0;
    [[nodiscard]] virtual bool isActive() const = 0;
};

std::unique_ptr<PrintSession> print(Document* doc, size_t currentPage, GtkWindow* parent,
                                    std::function<void()> onFinished = {});

bool savePrintSettingsAtomically(GtkPrintSettings* settings, const fs::path& targetPath);
}  // namespace PrintHandler
