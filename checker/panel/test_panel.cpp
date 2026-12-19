// The panel fed Checker lines, read back through its widgets (AT-04, AT-05, DEC-16).
#include <QtTest>

#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QTextBlock>

#include <sys/stat.h>
#include <unistd.h>

#include "panel.hpp"

using namespace std;

namespace {
const char *const ID = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
const char *const REQ = "dddddddddddddddddddddddddddddddd";

void write(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}
}  // namespace

class PanelTest : public QObject {
    Q_OBJECT

    QTemporaryDir problems;
    const QString run = QStringLiteral("/tmp/sharunner/run/") + ID;
    ProblemsPanel *panel = nullptr;

    QString text(const char *name) {
        if (auto *edit = panel->findChild<QPlainTextEdit *>(name)) return edit->toPlainText();
        auto *label = panel->findChild<QLabel *>(name);
        return label ? label->text() : QStringLiteral("no widget");
    }
    QString result(int row) {
        return panel->findChild<QTableWidget *>("tests")->item(row, 2)->text();
    }
    void select(int row) { panel->findChild<QTableWidget *>("tests")->selectRow(row); }
    void feed(const QString &line) { panel->feedLine(line.toLatin1()); }
    QString event(const QString &op, const QString &rest) { return op + u'|' + ID + u'|' + rest; }
    QString output(int test) { return run + QStringLiteral("/test-%1.out").arg(test); }

private slots:
    void initTestCase() {
        const QDir dir(problems.path());
        QVERIFY(dir.mkpath("sum") && dir.mkpath("other"));
        write(dir.filePath("sum/statement.txt"), "**Add** <b>two</b> numbers.\n");
        write(dir.filePath("sum/solution.txt"), "Read the numbers and print their sum.\n");
        write(dir.filePath("sum/samples"), "2\n");
        for (int i = 1; i <= 3; ++i) {
            write(dir.filePath(QStringLiteral("sum/%1.in").arg(i)), "input " + QByteArray::number(i) + "\n");
            write(dir.filePath(QStringLiteral("sum/%1.out").arg(i)), "one\ntwo\nthree\n");
        }
        write(dir.filePath("other/1.in"), "x\n");
        write(dir.filePath("other/1.out"), "y\n");
        QVERIFY(QDir().mkpath(run));
    }
    void cleanupTestCase() {
        QDir(run).removeRecursively();
        // only if empty: the service test refuses to start while /tmp/sharunner exists
        QDir().rmdir("/tmp/sharunner/run");
        QDir().rmdir("/tmp/sharunner");
    }

    void init() {
        for (int i = 1; i <= 3; ++i) QFile::remove(output(i));  // left by an earlier case
        panel = new ProblemsPanel(problems.path());
        panel->findChild<QListWidget *>("problems")->setCurrentRow(1);  // "sum"
    }
    void cleanup() { delete panel; }

    void beforeASubmission() {
        QCOMPARE(panel->findChild<QListWidget *>("problems")->currentItem()->text(), "Sum");
        QCOMPARE(text("status"), "No submission yet");
        QCOMPARE(text("statement"), "Add <b>two</b> numbers.");  // literal, not markup
        auto *statement = panel->findChild<QPlainTextEdit *>("statement");
        QVERIFY(statement->document()->find("Add").charFormat().fontWeight() == QFont::Bold);
        QCOMPARE(text("solution"), "Read the numbers and print their sum.");
        QCOMPARE(result(0), "Not submitted");
        QVERIFY(text("expected").contains("three"));
        select(2);
        QCOMPARE(text("expected"), "(hidden test)");
        QCOMPARE(text("input"), "(hidden test)");
    }

    void sampleWrongAnswerShowsBothSides() {
        feed(event("EVAL", "sum|3"));
        QCOMPARE(result(0), "Running");
        QCOMPARE(result(1), "Waiting");
        write(output(1), "one\n<i>2</i>\nthree\n");
        feed(event("TEST", "1|WA|2|" + output(1)));
        QVERIFY(QFile::remove(output(1)));  // RELEASE may delete it at once
        feed(event("VERDICT", "WA|0/3"));

        QCOMPARE(text("status"), "Wrong answer (0 of 3 tests passed)");
        QCOMPARE(result(0), "Wrong answer");
        QCOMPARE(result(1), "Not run");
        QCOMPARE(text("detail"), "First difference at line 2, column 1");
        QVERIFY(text("expected").contains(">    2  two"));
        QVERIFY(text("actual").contains(">    2  <i>2</i>"));
    }

    void missingLineAndLateDifference() {
        QByteArray big;
        for (int i = 0; i < 5000; ++i) big += "same line of output\n";
        feed(event("EVAL", "sum|3"));
        write(output(1), big + "different\n");
        feed(event("TEST", "1|WA|5001|" + output(1)));
        QVERIFY(text("actual").contains("> 5001  different"));
        QVERIFY(text("expected").contains("> 5001  (no such line)"));
    }

    void hiddenTestShowsNothing() {
        write(output(3), "secret echo of the hidden input\n");
        feed(event("EVAL", "sum|3"));
        feed(event("TEST", "3|WA|1|" + output(3)));  // even a wrong line must not reveal it
        select(2);
        QCOMPARE(result(2), "Wrong answer");
        QCOMPARE(text("actual"), "(hidden test)");
        QCOMPARE(text("expected"), "(hidden test)");
        QCOMPARE(text("detail"), "");
    }

    void linksAndPipesAreNotFollowed() {
        write(run + "/real", "hidden data\n");
        QVERIFY(QFile::link(run + "/real", output(2)));
        feed(event("EVAL", "sum|3"));
        feed(event("TEST", "2|WA|1|" + output(2)));
        QCOMPARE(text("actual"), "(output unavailable)");
        QVERIFY(QFile::remove(output(2)));
        QCOMPARE(mkfifo(QFile::encodeName(output(1)).constData(), 0600), 0);
        feed(event("TEST", "1|WA|1|" + output(1)));  // must not block
        select(0);
        QCOMPARE(text("actual"), "(output unavailable)");
        QVERIFY(QFile::remove(output(1)));
    }

    void runnerFailureIsVisible() {  // AT-05
        feed(event("EVAL", "sum|3"));
        feed(event("TEST", "1|IE|0|-"));
        feed(event("VERDICT", "IE|0/3"));
        panel->serviceError("Runner stopped");
        QCOMPARE(text("status"), "Internal error (0 of 3 tests passed)");
        QCOMPARE(text("error"), "Error: Runner stopped");
        QVERIFY(!panel->findChild<QLabel *>("error")->isHidden());
    }

    void cancelMarksTheRestCancelled() {
        feed(event("EVAL", "sum|3"));
        feed(event("TEST", "1|AC|0|-"));
        feed(event("CANCEL_ACK", QString(REQ) + "|STOPPED"));
        feed(event("TEST", "2|WA|1|-"));  // already on its way when the user cancelled
        feed(event("VERDICT", "WA|1/3"));
        QCOMPARE(text("status"), "Cancelled");
        QCOMPARE(result(0), "Accepted");
        QCOMPARE(result(1), "Cancelled");
        QCOMPARE(result(2), "Cancelled");
    }

    void strangeLinesAreIgnored() {
        feed("garbage");
        feed(event("TEST", "1|AC|0|-"));  // unknown id
        feed(event("EVAL", "sum|4000000000"));
        QCOMPARE(panel->findChild<QTableWidget *>("tests")->rowCount(), 3);
        feed(event("TEST", "9|AC|0|-"));
        QCOMPARE(result(0), "Running");
    }

    void compileErrorReplacesEarlierResults() {
        feed(event("EVAL", "sum|3"));
        for (int i = 1; i <= 3; ++i) feed(event("TEST", QString::number(i) + "|AC|0|-"));
        feed(event("VERDICT", "AC|3/3"));
        const QString next = QString(32, u'b');
        feed("EVAL|" + next + "|sum|3");
        feed("VERDICT|" + next + "|CE|0/0");
        QCOMPARE(text("status"), "Compile error");
        QCOMPARE(result(0), "Not run");
    }

    void programOutputCannotShiftTheMarkedLine() {
        feed(event("EVAL", "sum|3"));
        write(output(1), "one\rstill one\xe2\x80\xa9\nbad\n");
        feed(event("TEST", "1|WA|2|" + output(1)));
        auto *edit = panel->findChild<QPlainTextEdit *>("actual");
        QCOMPARE(edit->document()->blockCount(), 2);
        QCOMPARE(edit->extraSelections().size(), 1);
        QVERIFY(edit->extraSelections()[0].cursor.block().text().endsWith("bad"));
    }

    void differenceFarAlongALineIsShown() {
        const QByteArray same(600, 'x');
        write(problems.path() + "/sum/1.out", same + "1\n");
        write(output(1), same + "2\n");
        feed(event("EVAL", "sum|3"));
        feed(event("TEST", "1|WA|1|" + output(1)));
        QVERIFY(text("actual").endsWith("x2"));
        QCOMPARE(text("detail"), "First difference at line 1, column 601");
        write(problems.path() + "/sum/1.out", "one\ntwo\nthree\n");
    }

    void linesThatLookAlikeAreExplained() {
        write(output(1), "one\ntwo\nthree");
        feed(event("EVAL", "sum|3"));
        feed(event("TEST", "1|WA|3|" + output(1)));
        QVERIFY(text("detail").contains("line ending"));
    }

    void otherEventsKeepTheSelectedTest() {
        feed(event("EVAL", "sum|3"));
        feed(event("TEST", "1|AC|0|-"));
        feed(event("TEST", "2|AC|0|-"));
        feed(event("TEST", "3|WA|0|-"));
        select(0);
        feed(event("VERDICT", "WA|2/3"));
        const QString other = QString(32, u'c');
        feed("EVAL|" + other + "|-|0");
        QCOMPARE(panel->findChild<QTableWidget *>("tests")->currentRow(), 0);
    }

    void compileErrorWithoutProblem() {
        feed(event("EVAL", "-|0"));
        feed(event("VERDICT", "CE|0/0"));
        QCOMPARE(text("status"), "Compile error");
    }
};

QTEST_MAIN(PanelTest)
#include "test_panel.moc"
