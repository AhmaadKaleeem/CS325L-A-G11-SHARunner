#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QWidget>

class ContestController;
class QPainter;
struct StandingsRow;
struct SubmissionEntry;

struct ContestChartData {
    QMap<QString, int> verdictCounts;
    QMap<qulonglong, int> solvesByMinute;
    int judged = 0;
    int solves = 0;
};

ContestChartData collectContestChartData(const QList<SubmissionEntry>& submissions,
                                         const QList<StandingsRow>& standings);
QString contestVerdictKey();

class ContestCharts : public QWidget {
public:
    explicit ContestCharts(const ContestController& controller, QWidget* parent = nullptr);
    void setDark(bool dark);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void refreshData();
    void drawVerdicts(QPainter& painter, const QRect& area) const;
    void drawSolves(QPainter& painter, const QRect& area) const;

    const ContestController& controller_;
    ContestChartData data_;
    bool dirty_ = true;
    bool dark_ = false;
};
