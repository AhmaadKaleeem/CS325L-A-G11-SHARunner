#include "files.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace std;

namespace {
const qint64 CAP = 16 << 20;  // the comparator's limit (sha_compare.c)
const int LINE_CAP = 4096;    // bytes of one line that are shown

// Program output is untrusted: nothing in it may start a new line in the display.
QString visible(const QByteArray &bytes) {
    QString text = QString::fromUtf8(bytes);
    for (QChar &c : text) {
        const ushort u = c.unicode();
        if (u < 0x20 && u != '\t') c = QChar(0x2400 + u);  // the control picture for it
        else if (u == 0x7f || u == 0x85 || u == 0x2028 || u == 0x2029 || u == 0xfdd0 || u == 0xfdd1)
            c = QChar(0xfffd);
    }
    return text;
}
}

Window readWindow(const QString &path, quint32 first, int count) {
    Window out;
    const int fd = open(QFile::encodeName(path).constData(),
                        O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return out;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return out;
    }
    out.available = true;

    char buf[65536];
    QByteArray line;
    quint32 number = 1;
    qint64 total = 0;
    bool pending = false, cut = false;
    const auto take = [&] {
        if (number >= first && out.lines.size() < count)
            out.lines << visible(line) + (cut ? QStringLiteral(" ...") : QString());
        line.clear();
        pending = cut = false;
        ++number;
    };
    while (total < CAP && !out.more) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n <= 0) break;
        total += n;
        for (ssize_t i = 0; i < n; ++i) {
            if (out.lines.size() == count) {
                out.more = true;
                break;
            }
            if (buf[i] == '\n') {
                take();
                continue;
            }
            pending = true;
            if (number < first) continue;
            if (line.size() < LINE_CAP) line += buf[i];
            else cut = true;
        }
    }
    if (pending && !out.more) take();
    if (total >= CAP) out.more = true;
    close(fd);
    return out;
}

QString problemLabel(QString key) {
    bool wordStart = true;
    for (auto &character : key) {
        if (character == QLatin1Char('-') || character == QLatin1Char('_')) {
            character = QLatin1Char(' ');
            wordStart = true;
            continue;
        }
        if (wordStart) character = character.toUpper();
        wordStart = false;
    }
    return key;
}

QList<Problem> loadProblems(const QString &dir) {
    QList<Problem> problems;
    const QDir root(dir);
    for (const QString &key : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QDir folder(root.filePath(key));
        Problem p;
        p.key = key;
        p.tests = int(folder.entryList({QStringLiteral("*.in")}, QDir::Files).size());
        const Window statement = readWindow(folder.filePath(QStringLiteral("statement.txt")), 1, 500);
        p.statement = statement.lines.join(u'\n');
        const Window samples = readWindow(folder.filePath(QStringLiteral("samples")), 1, 1);
        p.samples = qBound(0, samples.lines.value(0).trimmed().toInt(), p.tests);
        problems << p;
    }
    return problems;
}
