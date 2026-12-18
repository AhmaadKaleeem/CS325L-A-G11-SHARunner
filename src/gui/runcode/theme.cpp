#include "gui/runcode/theme.hpp"

#include <QApplication>
#include <QGuiApplication>
#include <QPalette>
#include <QSettings>
#include <QStyleHints>

#include <cmath>

using namespace std;

namespace theme {
namespace {

const char* const kTemplate = R"qss(
* { font-size: 13px; }
QWidget { background: {{bg}}; color: {{text}}; }
QToolTip { background: {{surface}}; color: {{text}}; border: 1px solid {{border}}; }
#toolbar, #panelHeader, #errorsHeader { background: {{surface}}; }
#toolbar { border-bottom: 1px solid {{divider}}; }
QLabel { background: transparent; }
QLabel#caption, QLabel#metricName { color: {{text_muted}}; font-size: 12px; }
QLabel#heading { font-size: 15px; font-weight: 600; }
QLabel#metricValue { font-family: monospace; }
QLabel#notice { color: {{text_muted}}; }
QPlainTextEdit { background: {{editor_bg}}; color: {{text}}; border: 1px solid {{border}}; border-radius: 4px;
                 selection-background-color: {{selection}}; selection-color: {{selection_text}};
                 font-family: monospace; padding: 4px; }
QPlainTextEdit:focus, QComboBox:focus, QPushButton:focus, QLineEdit:focus { border: 2px solid {{focus_ring}}; }
QPlainTextEdit[readOnly="true"] { background: {{editor_bg}}; }
QLineEdit { background: {{editor_bg}}; color: {{text}}; border: 1px solid {{border}}; border-radius: 4px;
            padding: 2px 8px; min-height: 22px; selection-background-color: {{selection}}; selection-color: {{selection_text}}; }
QComboBox { background: {{editor_bg}}; border: 1px solid {{border}}; border-radius: 4px; padding: 2px 8px; min-height: 22px; }
QComboBox QAbstractItemView { background: {{editor_bg}}; selection-background-color: {{selection}}; selection-color: {{selection_text}}; }
QPushButton { background: {{surface}}; border: 1px solid {{border}}; border-radius: 4px; padding: 2px 14px; min-height: 22px; }
QPushButton:disabled { color: {{text_muted}}; background: {{bg}}; border-color: {{divider}}; }
QPushButton#run { background: {{primary}}; color: {{primary_text}}; border: 1px solid {{primary_border}}; font-weight: 600; }
QPushButton#run:disabled { background: {{surface}}; color: {{text_muted}}; border-color: {{divider}}; }
QPushButton#cancel { background: {{danger}}; color: {{danger_text}}; border: 1px solid {{danger}}; font-weight: 600; }
QPushButton#cancel:disabled { background: {{bg}}; color: {{text_muted}}; border-color: {{divider}}; }
QTableWidget { background: {{editor_bg}}; alternate-background-color: {{bg}}; color: {{text}};
               gridline-color: {{divider}}; border: 1px solid {{border}}; border-radius: 4px;
               selection-background-color: {{selection}}; selection-color: {{selection_text}}; }
QHeaderView::section { background: {{surface}}; color: {{text}}; border: 0; border-bottom: 1px solid {{divider}};
                       border-right: 1px solid {{divider}}; padding: 4px 8px; font-size: 12px; font-weight: 600; }
QTabWidget::pane { border-top: 1px solid {{divider}}; background: {{bg}}; }
QTabBar::tab { background: {{surface}}; color: {{text_muted}}; padding: 6px 14px; border: 0;
               border-right: 1px solid {{divider}}; font-weight: 600; }
QTabBar::tab:selected { background: {{bg}}; color: {{text}}; border-bottom: 2px solid {{primary_border}}; }
QSplitter::handle { background: {{divider}}; }
QLabel#statusPill { border-radius: 10px; padding: 1px 10px; min-height: 18px; font-weight: 600; }
QLabel#lineNumbers { background: {{editor_bg}}; color: {{text_muted}}; font-family: monospace; font-size: 12px; }
)qss";

struct Pill { const char* tone; const char* lightBg; const char* lightFg; const char* darkBg; const char* darkFg; };
const Pill kPills[] = {
    {"ready", "#5C5E55", "#FAFCF3", "#C9CFBA", "#1D240C"},
    {"running", "#5E1F5E", "#FAFCF3", "#F150F2", "#240C24"},
    {"finished", "#4D5E1F", "#FAFCF3", "#C8F752", "#1D240C"},
    {"compile_error", "#5E391F", "#FAFCF3", "#F79552", "#24160C"},
    {"runtime_error", "#5E1F3D", "#FAFCF3", "#F7529F", "#240C17"},
    {"limit", "#1F4F5E", "#FAFCF3", "#52CFF7", "#0C1E24"},
};

double luminance(const QColor& c) {
    const auto channel = [](double v) { return v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * channel(c.redF()) + 0.7152 * channel(c.greenF()) + 0.0722 * channel(c.blueF());
}

}  // namespace

QHash<QString, QString> tokens(bool dark) {
    QHash<QString, QString> t;
    const auto set = [&](const char* name, const char* light, const char* night) {
        t.insert(QString::fromLatin1(name), QString::fromLatin1(dark ? night : light));
    };
    set("bg", "#F0F7DF", "#151611");
    set("surface", "#E5F7B8", "#22241B");
    set("editor_bg", "#FAFCF3", "#0D0E0A");
    set("text", "#1D240C", "#F0F7DF");
    set("text_muted", "#4D5E1F", "#8E9972");
    set("border", "#6C7557", "#6C7557");
    set("divider", "#C0CF9A", "#363A2B");
    set("focus_ring", "#953196", "#F150F2");
    set("selection", "#F7B8F7", "#5E1F5E");
    set("selection_text", "#1D240C", "#F0F7DF");
    set("primary", "#C8F752", "#C8F752");
    set("primary_text", "#1D240C", "#1D240C");
    set("primary_border", "#4D5E1F", "#C8F752");
    set("danger", "#5E1F3D", "#F7529F");
    set("danger_text", "#FAFCF3", "#240C17");
    set("outline_text", "#4D5E1F", "#8E9972");
    return t;
}

QColor color(bool dark, const char* token) { return QColor(tokens(dark).value(QString::fromLatin1(token))); }

QColor syntax(bool dark, const char* kind) {
    // Hues come from the golden-angle walk from 77 degrees: 247, 24.5, 194.5, 332.
    const QString name = QString::fromLatin1(kind);
    if (name == QLatin1String("comment")) return color(dark, "text_muted");
    double hue = 247;
    if (name == QLatin1String("string")) hue = 24.5;
    else if (name == QLatin1String("number")) hue = 194.5;
    else if (name == QLatin1String("type")) hue = 332;
    else if (name == QLatin1String("preproc")) hue = 77;
    return dark ? QColor::fromHsvF(hue / 360, 0.38, 0.97) : QColor::fromHsvF(hue / 360, 0.70, 0.46);
}

QString stylesheet(bool dark) {
    QString sheet = QString::fromLatin1(kTemplate);
    const auto t = tokens(dark);
    for (auto it = t.cbegin(); it != t.cend(); ++it) sheet.replace("{{" + it.key() + "}}", it.value());
    for (const Pill& p : kPills)
        sheet += QStringLiteral("QLabel#statusPill[tone=\"%1\"] { background: %2; color: %3; }\n")
                     .arg(QLatin1String(p.tone), QLatin1String(dark ? p.darkBg : p.lightBg),
                          QLatin1String(dark ? p.darkFg : p.lightFg));
    sheet += QStringLiteral("QLabel#statusPill[tone=\"outline\"] { background: transparent; color: %1; border: 1px solid %2; }\n")
                 .arg(t.value("outline_text"), t.value("border"));
    return sheet;
}

double contrast(const QColor& a, const QColor& b) {
    double hi = luminance(a), lo = luminance(b);
    if (hi < lo) swap(hi, lo);
    return (hi + 0.05) / (lo + 0.05);
}

}  // namespace theme

Theme::Theme(QApplication& app) : QObject(&app), app_(app) {
    const int saved = QSettings().value("runcode/theme", 0).toInt();
    mode_ = saved == 1 ? Mode::Light : saved == 2 ? Mode::Dark : Mode::Auto;
    connect(app.styleHints(), &QStyleHints::colorSchemeChanged, this, [this] { if (mode_ == Mode::Auto) apply(); });
    apply();
}

void Theme::setMode(Mode mode) {
    mode_ = mode;
    QSettings().setValue("runcode/theme", mode == Mode::Light ? 1 : mode == Mode::Dark ? 2 : 0);
    apply();
}

void Theme::apply() {
    dark_ = mode_ == Mode::Dark ||
            (mode_ == Mode::Auto && app_.styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    // A matching palette keeps native dialogs and scroll bars readable.
    QPalette palette;
    const auto set = [&](QPalette::ColorRole role, const char* token) { palette.setColor(role, theme::color(dark_, token)); };
    set(QPalette::Window, "bg");
    set(QPalette::WindowText, "text");
    set(QPalette::Base, "editor_bg");
    set(QPalette::AlternateBase, "surface");
    set(QPalette::Text, "text");
    set(QPalette::Button, "surface");
    set(QPalette::ButtonText, "text");
    set(QPalette::Highlight, "selection");
    set(QPalette::HighlightedText, "selection_text");
    app_.setStyle("Fusion");
    app_.setPalette(palette);
    app_.setStyleSheet(theme::stylesheet(dark_));
    emit changed(dark_);
}
