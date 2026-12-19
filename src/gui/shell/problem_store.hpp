#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace problem_store {

struct TestCase {
    QByteArray input;
    QByteArray output;
};

struct Draft {
    QString key;
    QString title;
    QString statement;
    QList<TestCase> tests;
    int samples = 0;
    QString constraints;
    QString solution;
};

bool validKey(const QString& key);
// Return an error message if the problem cannot be saved.
QString create(const QString& directory, const Draft& draft);

}
