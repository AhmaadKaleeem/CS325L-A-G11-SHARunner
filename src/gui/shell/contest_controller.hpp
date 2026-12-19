#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

#include "gui/shell/supervisor_link.hpp"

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

    explicit ContestController(SupervisorLink& supervisor, QObject* parent = nullptr);

    void setCheckerSink(CheckerSink sink) { checkerSink_ = std::move(sink); }

    bool submitCode(const QString& team, const QString& problem,
                    const QString& lang, const QString& sourceText);
    bool submitFile(const QString& team, const QString& problem,
                    const QString& lang, const QString& filePath);
    void cancelSubmission(const QString& id);

    bool isReady() const { return ready_; }
    const QList<StandingsRow>& standings() const { return standings_; }
    const QList<SubmissionEntry>& submissions() const { return submissions_; }

signals:
    void readyChanged(bool ready);
    void standingsChanged();
    void submissionsChanged();
    void timerChanged(qulonglong elapsedMs, qulonglong durationMs);
    void statusMessage(const QString& message);

private:
    void onServiceLine(ServiceRole role, const QByteArray& line);
    void onServiceDown(ServiceRole role, const QString& reason);
    void handleContestLine(const QString& text);
    void handleCheckerLine(const QByteArray& line);
    void handleRunnerLine(const QString& text);
    SubmissionEntry* findSubmission(const QString& id);

    SupervisorLink& supervisor_;
    CheckerSink checkerSink_;
    bool ready_ = false;
    QList<StandingsRow> standings_;
    QList<StandingsRow> pendingStandings_;
    QList<SubmissionEntry> submissions_;
    int nextFileSeq_ = 1;
};
