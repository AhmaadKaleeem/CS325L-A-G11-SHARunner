#include "gui/runcode/syntax_highlighter.hpp"

#include "gui/runcode/theme.hpp"

using namespace std;

namespace {

const char* const kKeywords[] = {"if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue",
    "return", "goto", "sizeof", "typedef", "struct", "union", "enum", "static", "const", "extern", "volatile",
    "inline", "class", "public", "private", "protected", "namespace", "using", "template", "typename", "new",
    "delete", "try", "catch", "throw", "virtual", "override", "operator", "auto", "constexpr", "nullptr", "true", "false"};
const char* const kTypes[] = {"int", "long", "short", "char", "float", "double", "void", "unsigned", "signed", "bool",
    "size_t", "string", "vector", "map", "set", "int64_t", "uint64_t", "int32_t", "uint32_t"};
const char* const kPython[] = {"def", "class", "if", "elif", "else", "for", "while", "in", "not", "and", "or", "is",
    "return", "import", "from", "as", "pass", "break", "continue", "try", "except", "finally", "raise", "with",
    "lambda", "yield", "None", "True", "False", "global", "nonlocal", "del", "assert"};

QString words(const char* const* list, size_t count) {
    QStringList parts;
    for (size_t i = 0; i < count; ++i) parts << QString::fromLatin1(list[i]);
    return QStringLiteral("\\b(?:") + parts.join('|') + QStringLiteral(")\\b");
}

QTextCharFormat styled(bool dark, const char* kind, bool italic = false) {
    QTextCharFormat f;
    f.setForeground(theme::syntax(dark, kind));
    f.setFontItalic(italic);
    return f;
}

}  // namespace

SyntaxHighlighter::SyntaxHighlighter(QTextDocument* document) : QSyntaxHighlighter(document) { rebuild(); }

void SyntaxHighlighter::setLanguage(const QString& language) {
    language_ = language;
    rebuild();
}

void SyntaxHighlighter::setDark(bool dark) {
    dark_ = dark;
    rebuild();
}

void SyntaxHighlighter::rebuild() {
    rules_.clear();
    const bool python = language_ == QLatin1String("python");
    comment_ = styled(dark_, "comment", true);
    string_ = styled(dark_, "string");
    if (python) {
        rules_.append({QRegularExpression(words(kPython, size(kPython))), styled(dark_, "keyword")});
        blockStart_ = QRegularExpression(QStringLiteral("\"\"\"|'''"));
        blockEnd_ = blockStart_;
    } else {
        rules_.append({QRegularExpression(words(kKeywords, size(kKeywords))), styled(dark_, "keyword")});
        rules_.append({QRegularExpression(words(kTypes, size(kTypes))), styled(dark_, "type")});
        rules_.append({QRegularExpression(QStringLiteral("^\\s*#\\s*\\w+")), styled(dark_, "preproc")});
        blockStart_ = QRegularExpression(QStringLiteral("/\\*"));
        blockEnd_ = QRegularExpression(QStringLiteral("\\*/"));
    }
    rules_.append({QRegularExpression(QStringLiteral("\\b\\d+(?:\\.\\d+)?\\b")), styled(dark_, "number")});
    rules_.append({QRegularExpression(QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\"|'(?:[^'\\\\]|\\\\.)*'")), string_});
    rules_.append({QRegularExpression(python ? QStringLiteral("#[^\n]*") : QStringLiteral("//[^\n]*")), comment_});
    rehighlight();
}

void SyntaxHighlighter::highlightBlock(const QString& text) {
    for (const Rule& rule : std::as_const(rules_)) {
        auto matches = rule.pattern.globalMatch(text);
        while (matches.hasNext()) {
            const auto m = matches.next();
            setFormat(m.capturedStart(), m.capturedLength(), rule.format);
        }
    }
    // Block state 1: inside a multi-line comment or triple-quoted string.
    setCurrentBlockState(0);
    qsizetype start = previousBlockState() == 1 ? 0 : text.indexOf(blockStart_);
    while (start >= 0) {
        const auto end = blockEnd_.match(text, previousBlockState() == 1 && start == 0 ? 0 : start + 1);
        qsizetype length;
        if (!end.hasMatch()) {
            setCurrentBlockState(1);
            length = text.size() - start;
        } else {
            length = end.capturedEnd() - start;
        }
        setFormat(start, length, language_ == QLatin1String("python") ? string_ : comment_);
        start = text.indexOf(blockStart_, start + length);
    }
}
