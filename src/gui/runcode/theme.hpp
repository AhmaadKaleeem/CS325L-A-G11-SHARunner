#pragma once
#include <QColor>
#include <QHash>
#include <QObject>
#include <QString>

class QApplication;

// Colours of the Run Code panel. Light and dark come from the golden-ratio palette in docs/run-code-panel.md.
namespace theme {

QHash<QString, QString> tokens(bool dark);
// The application style sheet with every {{token}} replaced. No placeholder is left.
QString stylesheet(bool dark);
QColor color(bool dark, const char* token);
void pill(bool dark, const QString& tone, QColor* bg, QColor* fg);
// Syntax colours: keyword, type, string, number, comment, preproc.
QColor syntax(bool dark, const char* kind);
// WCAG contrast ratio of two colours.
double contrast(const QColor& a, const QColor& b);

}  // namespace theme

// Applies the theme to the application. Auto follows the system colour scheme.
class Theme : public QObject {
    Q_OBJECT
public:
    enum class Mode { Auto, Light, Dark };
    explicit Theme(QApplication& app);

    bool dark() const { return dark_; }
    Mode mode() const { return mode_; }
    void setMode(Mode mode);

signals:
    void changed(bool dark);

private:
    void apply();

    QApplication& app_;
    Mode mode_ = Mode::Auto;
    bool dark_ = false;
};
