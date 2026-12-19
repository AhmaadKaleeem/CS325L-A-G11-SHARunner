#pragma once
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QVector>

// Colours C, C++ and Python source. Rules are per language. Multi-line comments and
// Python triple quotes use the block state.
class SyntaxHighlighter : public QSyntaxHighlighter {
    Q_OBJECT
public:
    explicit SyntaxHighlighter(QTextDocument* document);

    void setLanguage(const QString& language);  // c, cpp or python
    void setDark(bool dark);

protected:
    void highlightBlock(const QString& text) override;

private:
    struct Rule { QRegularExpression pattern; QTextCharFormat format; };
    void rebuild();

    QString language_ = QStringLiteral("cpp");
    bool dark_ = false;
    QVector<Rule> rules_;
    QTextCharFormat comment_, string_;
    QRegularExpression blockStart_, blockEnd_;
};
