#include "gui/shell/contest_controller.hpp"

#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QStringList>

using namespace std;

namespace {

QString mintReq32() {
    QString out;
    out.reserve(32);
    auto* rng = QRandomGenerator::global();
    for (int i = 0; i < 4; ++i) {
        out += QStringLiteral("%1").arg(rng->generate(), 8, 16, QLatin1Char('0'));
    }
    return out;
}

}  // namespace

ContestController::ContestController(SupervisorLink& supervisor, QObject* parent)
    : QObject(parent), supervisor_(supervisor) {
    connect(&supervisor_, &SupervisorLink::allReady, this, [this]() {
        ready_ = true;
        emit readyChanged(true);
        emit statusMessage(QStringLiteral("Contest active"));
    });
    connect(&supervisor_, &SupervisorLink::serviceLine, this, &ContestController::onServiceLine);
    connect(&supervisor_, &SupervisorLink::serviceDown, this, &ContestController::onServiceDown);
    connect(&supervisor_, &SupervisorLink::shutdownFinished, this, [this](bool clean) {
        ready_ = false;
        emit readyChanged(false);
        emit statusMessage(clean ? QStringLiteral("Stopped cleanly")
                                 : QStringLiteral("Stopped (incomplete cleanup)"));
    });
}

bool ContestController::submitCode(const QString& team, const QString& problem,
                                   const QString& lang, const QString& sourceText) {
    if (!ready_ || supervisor_.isShuttingDown()) return false;
    const QString root = supervisor_.sessionRoot();
    if (root.isEmpty()) return false;
    QDir().mkpath(root + QStringLiteral("/inbox"));
    const QString path = QStringLiteral("%1/inbox/sub_%2.src").arg(root).arg(nextFileSeq_++);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(sourceText.toUtf8());
    f.close();
    return submitFile(team, problem, lang, path);
}

bool ContestController::submitFile(const QString& team, const QString& problem,
                                   const QString& lang, const QString& filePath) {
    if (!ready_ || supervisor_.isShuttingDown()) return false;
    if (team.isEmpty() || problem.isEmpty() || lang.isEmpty() || filePath.isEmpty()) return false;
    supervisor_.sendTo(ServiceRole::Contest,
                       QStringLiteral("SUBMIT|%1|%2|%3|%4").arg(team, problem, lang, filePath));
    return true;
}

void ContestController::cancelSubmission(const QString& id) {
    if (id.isEmpty() || supervisor_.isShuttingDown()) return;
    const QString req = mintReq32();
    supervisor_.sendTo(ServiceRole::Contest, QStringLiteral("CANCEL|%1|%2").arg(id, req));
}

SubmissionEntry* ContestController::findSubmission(const QString& id) {
    for (auto& s : submissions_) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

void ContestController::onServiceLine(ServiceRole role, const QByteArray& line) {
    switch (role) {
    case ServiceRole::Contest:
        handleContestLine(QString::fromUtf8(line));
        break;
    case ServiceRole::Checker:
        handleCheckerLine(line);
        break;
    case ServiceRole::Runner:
        handleRunnerLine(QString::fromUtf8(line));
        break;
    }
}

void ContestController::handleCheckerLine(const QByteArray& line) {
    // Contract: ProblemsPanel::feedLine must return before relaying RELEASE to Runner.
    if (checkerSink_) {
        checkerSink_(line);
    }
    const QString text = QString::fromUtf8(line);
    if (text.startsWith(QLatin1String("RELEASE|"))) {
        const QString id = text.mid(8);
        if (!id.isEmpty()) {
            supervisor_.sendTo(ServiceRole::Runner, QStringLiteral("RELEASE|%1").arg(id));
        }
    }
}

void ContestController::handleRunnerLine(const QString& text) {
    if (!text.startsWith(QLatin1String("CLEANUP|"))) return;
    const QStringList parts = text.split(QLatin1Char('|'));
    if (parts.size() < 6) return;
    SubmissionEntry* s = findSubmission(parts[1]);
    if (!s) return;
    const QString& phase = parts[3];
    if (phase == QLatin1String("TERMINATING")) {
        s->cleanup = QStringLiteral("Terminating");
    } else if (phase == QLatin1String("CLEANED")) {
        s->cleanup = QStringLiteral("Cleaned (%1 reaped)").arg(parts[4]);
    } else if (phase == QLatin1String("FAILED")) {
        s->cleanup = QStringLiteral("Cleanup failed (%1 left)").arg(parts[5]);
    }
    emit submissionsChanged();
}

void ContestController::handleContestLine(const QString& text) {
    const QStringList parts = text.split(QLatin1Char('|'));
    if (parts.isEmpty()) return;
    const QString& op = parts[0];

    if (op == QLatin1String("SUB_STATUS") && parts.size() >= 8) {
        SubmissionEntry* existing = findSubmission(parts[1]);
        if (existing) {
            existing->state = parts[5];
            existing->verdict = parts[6];
            existing->ratio = parts[7];
        } else {
            SubmissionEntry entry;
            entry.id = parts[1];
            entry.team = parts[2];
            entry.problem = parts[3];
            entry.lang = parts[4];
            entry.state = parts[5];
            entry.verdict = parts[6];
            entry.ratio = parts[7];
            submissions_.prepend(std::move(entry));
        }
        emit submissionsChanged();
        return;
    }

    if (op == QLatin1String("CANCEL_ACK") && parts.size() >= 4) {
        const QString& id = parts[1];
        const QString& req = parts[2];
        const QString& ack = parts[3];
        if (ack == QLatin1String("ACCEPTED")) {
            supervisor_.sendTo(ServiceRole::Checker, QStringLiteral("CANCEL|%1|%2").arg(id, req));
            supervisor_.sendTo(ServiceRole::Runner, QStringLiteral("CANCEL|%1|%2").arg(id, req));
            if (auto* s = findSubmission(id)) {
                s->cleanup = QStringLiteral("Terminating");
                emit submissionsChanged();
            }
        } else if (ack == QLatin1String("TOO_LATE")) {
            emit statusMessage(QStringLiteral("Cancel %1: too late").arg(id.left(8)));
        } else if (ack == QLatin1String("UNKNOWN")) {
            emit statusMessage(QStringLiteral("Cancel %1: unknown id").arg(id.left(8)));
        }
        return;
    }

    if (op == QLatin1String("SCORE_ROW") && parts.size() >= 7) {
        StandingsRow row;
        row.rank = parts[1].toInt();
        row.team = parts[2];
        row.solved = parts[3].toInt();
        row.penaltyMin = parts[4].toULongLong();
        row.lastAcMs = parts[5].toULongLong();
        row.problemsSummary = parts[6];
        pendingStandings_.append(std::move(row));
        return;
    }

    if (op == QLatin1String("SCORE_END")) {
        standings_ = std::move(pendingStandings_);
        pendingStandings_.clear();
        emit standingsChanged();
        return;
    }

    if (op == QLatin1String("CONTEST_TIME") && parts.size() >= 3) {
        emit timerChanged(parts[1].toULongLong(), parts[2].toULongLong());
    }
}

void ContestController::onServiceDown(ServiceRole role, const QString& reason) {
    ready_ = false;
    emit readyChanged(false);
    QString who;
    switch (role) {
    case ServiceRole::Runner:
        who = QStringLiteral("Runner");
        break;
    case ServiceRole::Checker:
        who = QStringLiteral("Checker");
        for (auto& s : submissions_) {
            if (s.state == QLatin1String("Queued") || s.state == QLatin1String("Running")) {
                s.state = QLatin1String("Interrupted");
            }
        }
        emit submissionsChanged();
        break;
    case ServiceRole::Contest:
        who = QStringLiteral("Contest");
        for (auto& s : submissions_) {
            if (s.state == QLatin1String("Queued") || s.state == QLatin1String("Running")) {
                s.state = QLatin1String("Interrupted");
            }
        }
        emit submissionsChanged();
        break;
    }
    emit statusMessage(QStringLiteral("%1 down (%2)").arg(who, reason));
}
