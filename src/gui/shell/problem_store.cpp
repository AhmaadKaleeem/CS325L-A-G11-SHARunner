#include "gui/shell/problem_store.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>

using namespace std;

namespace problem_store {
namespace {

bool writeFile(const QString& path, const QByteArray& data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
           file.write(data) == data.size() && file.flush();
}

}

bool validKey(const QString& key) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_-][A-Za-z0-9._-]{0,63}\\z"));
    return pattern.match(key).hasMatch();
}

QString create(const QString& directory, const Draft& draft) {
    if (!validKey(draft.key)) return QStringLiteral("Enter a valid problem key.");
    if (draft.title.trimmed().isEmpty() || draft.title.contains('\n') || draft.title.contains('\r') ||
        draft.statement.trimmed().isEmpty())
        return QStringLiteral("Enter a title and statement.");
    if (draft.tests.isEmpty() || draft.samples < 0 || draft.samples > draft.tests.size())
        return QStringLiteral("Add tests and check the sample count.");
    const QDir root(directory);
    if (directory.isEmpty() || !root.exists()) return QStringLiteral("Open an existing problems directory.");
    const QString target = root.absoluteFilePath(draft.key);
    if (QFileInfo::exists(target)) return QStringLiteral("This problem key already exists.");

    // Publish the complete directory in one operation.
    QTemporaryDir pending(root.absoluteFilePath(QStringLiteral(".problem-XXXXXX")));
    if (!pending.isValid()) return QStringLiteral("Cannot create a problem in this directory.");
    QString statement = draft.title.trimmed() + "\n\n" + draft.statement.trimmed() + '\n';
    if (!draft.constraints.trimmed().isEmpty())
        statement += QStringLiteral("\n**Constraints**\n") + draft.constraints.trimmed() + '\n';
    for (int i = 0; i < draft.samples; ++i) {
        const auto& sample = draft.tests.at(i);
        statement += QStringLiteral("\n**Example %1**\nInput\n%2\nOutput\n%3\n")
                         .arg(i + 1).arg(QString::fromUtf8(sample.input), QString::fromUtf8(sample.output));
    }
    if (!writeFile(pending.filePath("statement.txt"), statement.toUtf8()) ||
        !writeFile(pending.filePath("samples"), QByteArray::number(draft.samples) + '\n'))
        return QStringLiteral("Cannot save the problem statement or samples.");
    if (!draft.solution.trimmed().isEmpty() &&
        !writeFile(pending.filePath("solution.txt"), draft.solution.trimmed().toUtf8() + '\n'))
        return QStringLiteral("Cannot save the solution guide.");
    for (int i = 0; i < draft.tests.size(); ++i) {
        const QString number = QString::number(i + 1);
        if (!writeFile(pending.filePath(number + ".in"), draft.tests[i].input) ||
            !writeFile(pending.filePath(number + ".out"), draft.tests[i].output))
            return QStringLiteral("Cannot save test %1.").arg(number);
    }
    if (::renameat2(AT_FDCWD, QFile::encodeName(pending.path()).constData(),
                    AT_FDCWD, QFile::encodeName(target).constData(), RENAME_NOREPLACE) != 0) {
        if (errno == EEXIST) return QStringLiteral("This problem key already exists.");
        return QStringLiteral("Cannot publish the problem.");
    }
    pending.setAutoRemove(false);
    return {};
}

}
