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
