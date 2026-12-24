// The panel on its own: sharunner-panel-demo <problems-dir> [recorded-lines [screenshot.png]]
#include <QApplication>
#include <QFile>

#include "panel.hpp"

using namespace std;

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 2) {
        qWarning("usage: %s <problems-dir> [recorded-lines [screenshot.png]]", argv[0]);
        return 2;
    }
    ProblemsPanel panel(args[1]);
    panel.resize(900, 600);
    if (args.size() > 2) {
        QFile recorded(args[2]);
        if (!recorded.open(QIODevice::ReadOnly)) return 1;
        while (!recorded.atEnd()) panel.feedLine(recorded.readLine().trimmed());
    }
    panel.show();
    if (args.size() > 3) {
        app.processEvents();
        return panel.grab().save(args[3]) ? 0 : 1;
    }
    return app.exec();
}
