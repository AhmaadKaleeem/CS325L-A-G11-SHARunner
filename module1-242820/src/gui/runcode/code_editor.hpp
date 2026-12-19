#pragma once
#include <QPlainTextEdit>

// A source editor: line numbers, current-line highlight, four-space tabs, no wrapping.
class CodeEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit CodeEditor(QWidget* parent = nullptr);

    int gutterWidth() const;
    void setDark(bool dark);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateGutterWidth();
    void paintGutter(QPaintEvent* event);
    void highlightCurrentLine();

    class Gutter;
    Gutter* gutter_;
    bool dark_ = false;
};
