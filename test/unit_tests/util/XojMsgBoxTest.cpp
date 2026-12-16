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

#include <gtest/gtest.h>

#include "util/XojMsgBox.h"

using Trust = XojMsgBox::UriTrust;

TEST(UtilXojMsgBox, safeSchemes) {
    EXPECT_EQ(Trust::SAFE, XojMsgBox::classifyURI("https://xournalpp.github.io/community/help/"));
    EXPECT_EQ(Trust::SAFE, XojMsgBox::classifyURI("http://example.org"));
    EXPECT_EQ(Trust::SAFE, XojMsgBox::classifyURI("mailto:someone@example.org"));
    EXPECT_EQ(Trust::SAFE, XojMsgBox::classifyURI("HTTPS://EXAMPLE.ORG"));
}

TEST(UtilXojMsgBox, unsafeSchemes) {
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("file:///etc/passwd"));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("smb://host/share"));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("ftp://host/file"));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("javascript:alert(1)"));
}

TEST(UtilXojMsgBox, schemelessOrMalformed) {
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI(""));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("relative/path.pdf"));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("C:\\Windows\\System32\\calc.exe"));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("/usr/bin/xterm"));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("httpx://example.org"));
    EXPECT_EQ(Trust::NEEDS_CONFIRMATION, XojMsgBox::classifyURI("www.example.org"));
}
