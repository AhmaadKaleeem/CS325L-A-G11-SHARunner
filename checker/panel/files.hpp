// Bounded reading of problem files and of untrusted program output.
#pragma once

#include <QString>
#include <QStringList>

struct Window {
    bool available = false;  // false: missing, a link, or not a regular file
    QStringList lines;       // lines `first`..`first + count - 1` that exist, long ones cut
    bool more = false;       // the file goes on after them
};

// Never follows a link or blocks on a FIFO, and reads no further than the comparator does.
Window readWindow(const QString &path, quint32 first, int count);

struct Problem {
    QString key;
    QString statement;
    int tests = 0;
    int samples = 0;  // tests 1..samples may be shown
};

// The problem folders under `dir`, in name order. Layout as the Checker accepts it.
QList<Problem> loadProblems(const QString &dir);

QString problemLabel(QString key);
