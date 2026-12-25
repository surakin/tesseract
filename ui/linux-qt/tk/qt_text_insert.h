#pragma once

#include <QtCore/QString>
#include <QtGui/QTextCharFormat>
#include <QtGui/QTextCursor>

namespace tk::qt6
{

// Inserts `text` over the cursor's selection with no character format of its
// own. A plain insertText() takes the neighbour's, and a mention or emoticon
// pill keeps its identity there: the new text would read as another pill.
inline void insert_plain_text(QTextCursor& cursor, const QString& text)
{
    cursor.insertText(text, QTextCharFormat());
}

} // namespace tk::qt6
