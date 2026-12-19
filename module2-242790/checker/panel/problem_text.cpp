#include "problem_text.hpp"

#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTextCursor>

using namespace std;

void showProblemText(QPlainTextEdit &view, const QString &text) {
    static const QRegularExpression bold(QStringLiteral(R"(\*\*(.+?)\*\*)"));
    view.clear();
    QTextCursor cursor(view.document());
    cursor.beginEditBlock();
    const QTextCharFormat regular;
    QTextCharFormat strong;
    strong.setFontWeight(QFont::Bold);
    qsizetype next = 0;
    auto matches = bold.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        cursor.insertText(text.mid(next, match.capturedStart() - next), regular);
        cursor.insertText(match.captured(1), strong);
        next = match.capturedEnd();
    }
    cursor.insertText(text.mid(next), regular);
    cursor.endEditBlock();
    cursor.movePosition(QTextCursor::Start);
    view.setTextCursor(cursor);
}
