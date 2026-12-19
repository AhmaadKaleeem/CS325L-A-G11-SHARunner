#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>

#include "gui/shell/supervisor_link.hpp"
#include "gui/shell/problem_store.hpp"
#include "files.hpp"

struct StandingsRow {
    int rank = 0;
    QString team;
    int solved = 0;
    qulonglong penaltyMin = 0;
    qulonglong lastAcMs = 0;
    QString problemsSummary;
};

struct SubmissionEntry {
    QString id;
    QString team;
    QString problem;
    QString lang;
    QString state;
    QString verdict;
    QString ratio;
    QString cleanup;
};

// Coordinates Contest, Checker, and Runner messages for the Contest & Scoreboard panel.
class ContestController : public QObject {
    Q_OBJECT
public:
    using CheckerSink = std::function<void(const QByteArray&)>;

    explicit ContestController(SupervisorLink& supervisor, QString problemsDir = {},
                               qint64 durationMs = 3600000, QObject* parent = nullptr);

    void setCheckerSink(CheckerSink sink) { checkerSink_ = std::move(sink); }

    bool submitCode(const QString& team, const QString& problem,
                    const QString& lang, const QString& sourceText);
    bool submitFile(const QString& team, const QString& problem,
                    const QString& lang, const QString& filePath);
    void cancelSubmission(const QString& id);
    bool setDurationMs(qint64 ms);
    void reloadProblems();
    QString createProblem(const problem_store::Draft& draft);
    static bool validTeam(const QString& name);

    bool isReady() const { return ready_; }
    bool hasTime() const { return hasTime_; }
    bool ended() const { return hasTime_ && elapsedMs_ >= durationMs_; }
    qint64 elapsedMs() const { return elapsedMs_; }
    qint64 durationMs() const { return durationMs_; }
    const QString& problemsDir() const { return problemsDir_; }
    const QList<Problem>& problems() const { return problems_; }
    const QList<StandingsRow>& standings() const { return standings_; }
    const QList<SubmissionEntry>& submissions() const { return submissions_; }

signals:
    void readyChanged(bool ready);
    void standingsChanged();
    void problemsChanged();
    void submissionsChanged(int row = -1);
    void timerChanged(qulonglong elapsedMs, qulonglong durationMs);
    void statusMessage(const QString& message);

private:
    void onServiceLine(ServiceRole role, const QByteArray& line);
    void onServiceDown(ServiceRole role, const QString& reason);
    void handleContestLine(const QString& text);
    void handleCheckerLine(const QByteArray& line);
    void handleRunnerLine(const QString& text);
    int submissionRow(const QString& id) const;

    SupervisorLink& supervisor_;
    CheckerSink checkerSink_;
    bool ready_ = false;
    bool hasTime_ = false;
    qint64 elapsedMs_ = 0;
    qint64 durationMs_;
    QString problemsDir_;
    QList<Problem> problems_;
    QList<StandingsRow> standings_;
    QList<StandingsRow> pendingStandings_;
    QList<SubmissionEntry> submissions_;
    QSet<QString> earlyEvaluations_;
    int nextFileSeq_ = 1;
};
