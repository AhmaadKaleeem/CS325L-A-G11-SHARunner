#include "panel.hpp"
#include "problem_text.hpp"

#include <QDir>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QSet>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBlock>
#include <QVBoxLayout>

#include "sharunner/ipc.h"

using namespace std;

namespace {
const int CONTEXT = 3;  // lines shown before the differing one
const int SHOWN = 40;   // lines shown in each box

QString verdictName(int verdict) {
    static const char *const names[] = {"Accepted",           "Wrong answer",
                                        "Time limit exceeded", "Memory limit exceeded",
                                        "Runtime error",       "Compile error",
                                        "Internal error"};
    return verdict >= IPC_AC && verdict <= IPC_IE ? QString::fromLatin1(names[verdict]) : QString();
}

QPlainTextEdit *box(const char *name) {
    auto *edit = new QPlainTextEdit;
    edit->setObjectName(QString::fromLatin1(name));
    edit->setReadOnly(true);
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    return edit;
}

QWidget *titled(const QString &title, QWidget *body) {
    auto *holder = new QWidget;
    auto *layout = new QVBoxLayout(holder);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *label = new QLabel(title);
    label->setBuddy(body);
    layout->addWidget(label);
    layout->addWidget(body);
    return holder;
}

// Numbered lines; the differing one is marked with ">" and a highlight, not by colour alone.
void fill(QPlainTextEdit *edit, const Window &w, quint32 first, quint32 differs) {
    if (!w.available) {
        edit->setPlainText(QStringLiteral("(output unavailable)"));
        return;
    }
    QStringList text;
    for (int i = 0; i < w.lines.size(); ++i) {
        const quint32 n = first + quint32(i);
        text << QStringLiteral("%1 %2  %3").arg(n == differs ? u'>' : u' ').arg(n, 4).arg(w.lines[i]);
    }
    if (differs && differs >= first + quint32(w.lines.size()))
        text << QStringLiteral("> %1  (no such line)").arg(differs, 4);
    if (w.more) text << QStringLiteral("  ...");
    edit->setPlainText(text.join(u'\n'));

    QList<QTextEdit::ExtraSelection> marks;
    if (differs >= first) {
        const QTextBlock block = edit->document()->findBlockByNumber(int(differs - first));
        if (block.isValid()) {
            QTextEdit::ExtraSelection mark;
            mark.cursor = QTextCursor(block);
            mark.format.setBackground(edit->palette().highlight());
            mark.format.setForeground(edit->palette().highlightedText());
            mark.format.setProperty(QTextFormat::FullWidthSelection, true);
            marks << mark;
        }
    }
    edit->setExtraSelections(marks);
}

void clear(QPlainTextEdit *edit, const QString &why) {
    edit->setExtraSelections({});
    edit->setPlainText(why);
}
}  // namespace

ProblemsPanel::ProblemsPanel(const QString &problemsDir, QWidget *parent)
    : QWidget(parent), dir(problemsDir) {
    list = new QListWidget;
    list->setObjectName(QStringLiteral("problems"));
    list->setMaximumWidth(180);

    statement = box("statement");
    statement->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    solution = box("solution");
    solution->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    auto *reading = new QTabWidget;
    reading->addTab(statement, tr("Statement"));
    reading->addTab(solution, tr("Solution"));

    error = new QLabel;
    error->setObjectName(QStringLiteral("error"));
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    error->hide();
    status = new QLabel;
    status->setObjectName(QStringLiteral("status"));
    status->setTextFormat(Qt::PlainText);
    QFont bold = status->font();
    bold.setBold(true);
    status->setFont(bold);
    error->setFont(bold);
    detail = new QLabel;
    detail->setObjectName(QStringLiteral("detail"));
    detail->setTextFormat(Qt::PlainText);

    table = new QTableWidget(0, 3);
    table->setObjectName(QStringLiteral("tests"));
    table->setHorizontalHeaderLabels({tr("Test"), tr("Kind"), tr("Result")});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);

    input = box("input");
    expected = box("expected");
    actual = box("actual");
    auto *texts = new QSplitter;
    texts->addWidget(titled(tr("&Input"), input));
    texts->addWidget(titled(tr("&Expected Output"), expected));
    texts->addWidget(titled(tr("&Actual Output"), actual));

    auto *lower = new QSplitter(Qt::Vertical);
    lower->setChildrenCollapsible(false);
    lower->addWidget(table);
    lower->addWidget(texts);
    lower->setSizes({110, 160});

    auto *body = new QSplitter(Qt::Vertical);
    body->setChildrenCollapsible(false);
    body->setHandleWidth(7);
    body->addWidget(reading);
    body->addWidget(lower);
    body->setSizes({320, 260});
    auto *right = new QVBoxLayout;
    right->addWidget(error);
    right->addWidget(status);
    right->addWidget(body, 1);
    right->addWidget(detail);
    auto *all = new QHBoxLayout(this);
    all->addWidget(titled(tr("&Problems"), list));
    all->addLayout(right, 1);
    all->itemAt(0)->widget()->setMaximumWidth(180);

    connect(list, &QListWidget::currentRowChanged, this, [this] {
        showStatement();
        showProblem(firstFailure());
    });
    connect(table, &QTableWidget::itemSelectionChanged, this, [this] { showTest(); });
    appendProblems(loadProblems(dir));
    if (problems.isEmpty()) showProblem(-1);
}

void ProblemsPanel::appendProblems(const QList<Problem>& inventory) {
    QSet<QString> known;
    for (const auto &problem : problems) known.insert(problem.key);
    for (const auto& problem : inventory) {
        if (known.contains(problem.key)) continue;
        known.insert(problem.key);
        problems.append(problem);
        auto *item = new QListWidgetItem(problemLabel(problem.key), list);
        item->setToolTip(problem.key);
    }
    if (list->currentRow() < 0 && !problems.isEmpty()) list->setCurrentRow(0);
}

const Problem *ProblemsPanel::current() const {
    const int row = list->currentRow();
    return row >= 0 && row < problems.size() ? &problems[row] : nullptr;
}

const ProblemsPanel::Submission *ProblemsPanel::shown() const {
    const Problem *p = current();
    if (!p) return nullptr;
    const auto found = submissions.constFind(latest.value(p->key));
    return found == submissions.constEnd() ? nullptr : &*found;
}

int ProblemsPanel::firstFailure() const {
    const Submission *s = shown();
    for (int i = 0; s && i < s->tests.size(); ++i)
        if (s->tests[i].verdict >= 0 && s->tests[i].verdict != IPC_AC) return i;
    return 0;
}

void ProblemsPanel::showProblem(int pick) {
    const Problem *p = current();
    const Submission *s = shown();

    const int tests = p ? p->tests : 0;
    int running = -1;  // the first test without a result, while the verdict is open
    if (s && s->verdict < 0 && !s->cancelled)
        for (int i = 0; i < s->tests.size() && running < 0; ++i)
            if (s->tests[i].verdict < 0) running = i;

    {
        const QSignalBlocker blocker(table);
        const int previous = table->currentRow();
        table->setRowCount(tests);
        for (int i = 0; i < tests; ++i) {
            const int verdict = s && i < s->tests.size() ? s->tests[i].verdict : -1;
            QString result = verdictName(verdict);
            if (verdict < 0) {
                if (!s) result = tr("Not submitted");
                else if (s->cancelled) result = tr("Cancelled");
                else if (s->verdict >= 0) result = tr("Not run");
                else result = i == running ? tr("Running") : tr("Waiting");
            }
            table->setItem(i, 0, new QTableWidgetItem(QString::number(i + 1)));
            table->setItem(i, 1, new QTableWidgetItem(i < p->samples ? tr("Sample") : tr("Hidden")));
            table->setItem(i, 2, new QTableWidgetItem(result));
        }
        int select = pick >= 0 ? pick : previous;
        if (select < 0 || select >= tests) select = 0;
        if (tests) table->selectRow(select);
    }

    if (!s) status->setText(tr("No submission yet"));
    else if (s->cancelled) status->setText(tr("Cancelled"));
    else if (s->verdict < 0) status->setText(tr("Judging"));
    else if (s->verdict == IPC_CE) status->setText(verdictName(IPC_CE));
    else status->setText(tr("%1 (%2 of %3 tests passed)").arg(verdictName(s->verdict))
                             .arg(s->passed).arg(s->tests.size()));
    showTest();
}

void ProblemsPanel::showStatement() {
    const Problem *p = current();
    showProblemText(*statement, p ? p->statement : QString());
    const QString path = p ? QDir(dir).filePath(p->key + QStringLiteral("/solution.txt")) : QString();
    const Window notes = path.isEmpty() ? Window{} : readWindow(path, 1, 500);
    showProblemText(*solution, notes.available ? notes.lines.join(u'\n') : tr("No solution guide available."));
}

void ProblemsPanel::showTest() {
    const Problem *p = current();
    const Submission *s = shown();
    const int i = table->currentRow();
    detail->clear();
    if (!p || i < 0 || i >= p->tests) {
        for (QPlainTextEdit *edit : {input, expected, actual}) clear(edit, QString());
        return;
    }
    const Test *t = s && i < s->tests.size() ? &s->tests[i] : nullptr;
    if (i >= p->samples) {
        for (QPlainTextEdit *edit : {input, expected, actual}) clear(edit, tr("(hidden test)"));
        return;
    }
    const QString base = QDir(dir).filePath(p->key) + u'/' + QString::number(i + 1);
    const quint32 line = t ? t->line : 0;
    const quint32 first = line > CONTEXT ? line - CONTEXT : 1;
    fill(input, readWindow(base + QStringLiteral(".in"), 1, SHOWN), 1, 0);
    fill(expected, readWindow(base + QStringLiteral(".out"), first, SHOWN), first, line);
    if (t && t->verdict >= 0) fill(actual, t->actual, first, line);
    else clear(actual, tr("(no output)"));
    if (!line || !t->actual.available) return;

    // where the two marked lines part, so that the reader need not hunt for it
    const Window want = readWindow(base + QStringLiteral(".out"), line, 1);
    const int at = int(line - first);
    QString where = tr("First difference at line %1").arg(line);
    if (!want.lines.isEmpty() && at < t->actual.lines.size()) {
        const QString &a = want.lines[0], &b = t->actual.lines[at];
        int column = 0;
        while (column < a.size() && column < b.size() && a[column] == b[column]) ++column;
        if (column == a.size() && column == b.size())
            where += tr(" (check the line ending or the rest of the line)");
        else
            where += tr(", column %1").arg(column + 1);
    }
    detail->setText(where);
}

void ProblemsPanel::serviceError(const QString &message) {
    error->setText(tr("Error: %1").arg(message));
    error->show();
}

void ProblemsPanel::feedLine(const QByteArray &bytes) {
    static ipc_msg m;  // large; only the GUI thread calls this
    if (ipc_parse(IPC_CHECKER_TO_GUI, bytes.constData(), size_t(bytes.size()), &m) != IPC_OK &&
        ipc_parse(IPC_CONTEST_TO_GUI, bytes.constData(), size_t(bytes.size()), &m) != IPC_OK)
        return;
    const QString id = QString::fromLatin1(m.id);

    if (m.op == IPC_EVAL) {
        if (submissions.contains(id)) return;
        Submission s;
        s.problem = QString::fromLatin1(m.key);
        // no more rows than the folder has, whatever the line says
        int row = -1;
        for (int i = 0; i < problems.size(); ++i)
            if (problems[i].key == s.problem) row = i;
        s.tests.resize(row < 0 ? 0 : problems[row].tests);
        submissions.insert(id, s);
        error->hide();
        if (row < 0) return;
        latest.insert(s.problem, id);
        if (list->currentRow() == row) showProblem(0);
        else list->setCurrentRow(row);  // shows it
        return;
    }

    const auto found = submissions.find(id);
    if (found == submissions.end() || found->cancelled) return;
    Submission &s = *found;
    int pick = -1;  // only a newly failed test moves the selection
    if (m.op == IPC_TEST_DONE) {
        if (m.test > quint32(s.tests.size())) return;
        Test &t = s.tests[int(m.test) - 1];
        t.verdict = m.verdict;
        t.line = m.line;
        if (m.verdict != IPC_AC) pick = int(m.test) - 1;
        const Problem *p = nullptr;
        for (const Problem &candidate : problems)
            if (candidate.key == s.problem) p = &candidate;
        if (p && m.test <= quint32(p->samples)) {
            const quint32 first = m.line > CONTEXT ? m.line - CONTEXT : 1;
            t.actual = qstrcmp(m.path, "-") == 0 ? Window()
                                                 : readWindow(QString::fromLatin1(m.path), first, SHOWN);
        }
    } else if (m.op == IPC_VERDICT) {
        s.verdict = m.verdict;
        s.passed = int(m.passed);
        if (s.tests.isEmpty()) {  // no problem to show it under
            status->setText(verdictName(s.verdict));
            return;
        }
    } else if (m.op == IPC_CANCEL_ACK && (m.ack == IPC_ACK_STOPPED || m.ack == IPC_ACK_ACCEPTED)) {
        s.cancelled = true;
    } else {
        return;
    }
    const Problem *p = current();  // an older or another problem's submission is only recorded
    if (p && p->key == s.problem && latest.value(p->key) == id) showProblem(pick);
}
