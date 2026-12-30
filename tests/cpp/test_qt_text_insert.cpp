#include <catch2/catch_test_macros.hpp>

#include "tk/qt_text_insert.h"
#include "tk_test_surface.h"

#include <QtGui/QTextDocument>
#include <QtGui/QTextFragment>

TEST_CASE("text inserted next to a pill doesn't become part of it", "[composer][format][qt]")
{
    auto surface = TestSurface::create(10, 10); // QGuiApplication
    constexpr int kPill = QTextFormat::UserProperty + 1;
    QTextDocument doc;
    QTextCursor cur(&doc);
    QTextCharFormat pill;
    pill.setProperty(kPill, true);
    cur.insertText(QStringLiteral("P"), pill);

    // Before the pill, then after it.
    cur.setPosition(0);
    tk::qt6::insert_plain_text(cur, QStringLiteral("**"));
    cur.movePosition(QTextCursor::End);
    tk::qt6::insert_plain_text(cur, QStringLiteral("**"));

    CHECK(doc.toPlainText() == QStringLiteral("**P**"));
    int tagged = 0;
    for (auto it = doc.begin().begin(); !it.atEnd(); ++it)
    {
        if (it.fragment().charFormat().hasProperty(kPill))
        {
            tagged += static_cast<int>(it.fragment().length());
        }
    }
    CHECK(tagged == 1);
}

TEST_CASE("text that took on a pill's format is still sent as text", "[composer][mention][qt]")
{
    auto surface = TestSurface::create(10, 10); // QGuiApplication
    QTextDocument doc;
    QTextCursor cur(&doc);
    QTextImageFormat pill;
    pill.setName(QStringLiteral("pill"));
    pill.setProperty(tk::qt6::PropMentionUserId, QStringLiteral("@a:x"));
    pill.setProperty(tk::qt6::PropMentionDisplay, QStringLiteral("Alice"));
    cur.insertImage(pill);
    // Typing or pasting against the pill inherits its format.
    cur.insertText(QStringLiteral(" hi"), pill);
    cur.setPosition(0);
    cur.insertText(QStringLiteral("yo "), pill);
    // Two identical pills side by side merge into one fragment.
    cur.movePosition(QTextCursor::End);
    cur.insertImage(pill);
    cur.insertImage(pill);

    using Kind = tesseract::MentionSeg::Kind;
    const auto segs = tk::qt6::composer_segments(doc);
    REQUIRE(segs.size() == 5);
    CHECK(segs[0].text == "yo ");
    CHECK(segs[1].kind == Kind::Mention);
    CHECK(segs[2].text == " hi");
    CHECK(segs[3].kind == Kind::Mention);
    CHECK(segs[4].kind == Kind::Mention);
    CHECK(segs[4].user_id == "@a:x");
}
