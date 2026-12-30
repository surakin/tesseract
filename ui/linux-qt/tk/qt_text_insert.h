#pragma once

#include <tesseract/mentions.h>

#include <QtCore/QString>
#include <QtGui/QTextBlock>
#include <QtGui/QTextCharFormat>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>
#include <QtGui/QTextFragment>

#include <string>
#include <vector>

namespace tk::qt6
{

// Custom char-format properties tagging an inline mention pill image so the
// composer can recover {user_id, display_name, is_room} from the document.
enum PillProp
{
    PropMentionUserId = QTextFormat::UserProperty + 1,
    PropMentionDisplay,
    PropMentionIsRoom,
    PropEmoticonShortcode,
    PropEmoticonUrl,
};

// Inserts `text` over the cursor's selection with no character format of its
// own. A plain insertText() takes the neighbour's, and a mention or emoticon
// pill keeps its identity there: the new text would read as another pill.
inline void insert_plain_text(QTextCursor& cursor, const QString& text)
{
    cursor.insertText(text, QTextCharFormat());
}

// The composer's content as typed text and pills, in order.
inline std::vector<tesseract::MentionSeg> composer_segments(const QTextDocument& doc)
{
    std::vector<tesseract::MentionSeg> segs;
    QString run;
    auto flush_text = [&]()
    {
        if (!run.isEmpty())
        {
            tesseract::MentionSeg s;
            s.kind = tesseract::MentionSeg::Kind::Text;
            // QTextEdit holds Shift+Enter as U+2028 LINE SEPARATOR, and
            // markdown_to_html's line splitter only knows '\n'.
            s.text = run.replace(QChar(0x2028), QLatin1Char('\n')).toStdString();
            segs.push_back(std::move(s));
            run.clear();
        }
    };
    bool first_block = true;
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next())
    {
        if (!first_block)
        {
            run += QLatin1Char('\n');
        }
        first_block = false;
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
        {
            QTextFragment frag = it.fragment();
            if (!frag.isValid())
            {
                continue;
            }
            const QTextCharFormat cf = frag.charFormat();
            const bool mention = cf.hasProperty(PropMentionDisplay);
            const bool emoticon = !mention && cf.hasProperty(PropEmoticonShortcode);
            // Text typed or pasted against a pill can carry its format, and
            // identical pills merge into one fragment: only the object
            // characters are pills.
            for (const QChar ch : frag.text())
            {
                if (ch == QChar::ObjectReplacementCharacter && (mention || emoticon))
                {
                    flush_text();
                    tesseract::MentionSeg s;
                    if (mention)
                    {
                        s.kind = tesseract::MentionSeg::Kind::Mention;
                        s.user_id = cf.property(PropMentionUserId).toString().toStdString();
                        s.display_name = cf.property(PropMentionDisplay).toString().toStdString();
                        s.is_room = cf.property(PropMentionIsRoom).toBool();
                    }
                    else
                    {
                        s.kind = tesseract::MentionSeg::Kind::Emoticon;
                        s.shortcode = cf.property(PropEmoticonShortcode).toString().toStdString();
                        s.mxc_url = cf.property(PropEmoticonUrl).toString().toStdString();
                    }
                    segs.push_back(std::move(s));
                }
                else
                {
                    run += ch;
                }
            }
        }
    }
    flush_text();
    return segs;
}

} // namespace tk::qt6
