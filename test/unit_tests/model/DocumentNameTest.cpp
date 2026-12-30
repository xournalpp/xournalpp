/*
 * Xournal++
 *
 * This file is part of the Xournal UnitTests
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include <filesystem>

#include <config-test.h>
#include <gtest/gtest.h>

#include "model/Document.h"
#include "model/DocumentHandler.h"
#include "util/StringUtils.h"

TEST(DocumentName, testUTF8) {
    DocumentHandler dh;
    Document doc(&dh);
    fs::path p;
    bool failed = false;
    auto trything = [&](Document::DocumentType t) {
        try {
            p = doc.createSaveFilename(t, u8"%% %Y %EY %B %A", u8"%{name} %Y %EY %B %A", true);
            std::cout << "Resulting path: " << char_cast(p.u8string()) << std::endl;
            if (!g_utf8_validate(char_cast(p.u8string().c_str()), -1, nullptr)) {
                failed = true;
                std::cout << "This path yields an invalid UTF8 string" << std::endl;
            }
        } catch (const std::exception& e) {
            failed = true;
            std::cout << e.what() << std::endl;
        }
    };
    trything(Document::PDF);
    trything(Document::XOPP);
    doc.setFilepath(fs::path(u8"ùèçüûin/ë€ds测试q.xopp"));
    trything(Document::PDF);
    trything(Document::XOPP);
    if (failed) {
        FAIL();
    }
}

TEST(DocumentName, remembersPdfExportForCurrentDocument) {
    DocumentHandler handler;
    Document doc(&handler);
    doc.setFilepath("notes/lecture.xopp");
    doc.setPdfAttributes("slides/source.pdf", false);
    const auto suggest = [&](bool pdf) { return doc.suggestExportPath("default", u8"Untitled", u8"Lecture", pdf); };

    EXPECT_EQ(suggest(true), fs::path("notes/Lecture"));
    doc.setLastPdfExportPath(doc.getPdfFilepath());
    EXPECT_EQ(suggest(true), fs::path("notes/Lecture"));

    doc.setLastPdfExportPath("submissions/Week 1.pdf");
    EXPECT_EQ(suggest(true), fs::path("submissions/Week 1.pdf"));
    EXPECT_EQ(suggest(false), fs::path("notes/Lecture"));
    EXPECT_EQ(doc.getFilepath(), fs::path("notes/lecture.xopp"));
    EXPECT_EQ(doc.getPdfFilepath(), fs::path("slides/source.pdf"));

    doc.setLastPdfExportPath("revised/Final.pdf");
    EXPECT_EQ(suggest(true), fs::path("revised/Final.pdf"));
    doc.clearDocument();
    EXPECT_EQ(suggest(true), fs::path("default/Untitled"));
}
