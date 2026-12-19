#include "gui/shell/contest_charts.hpp"

#include "gui/runcode/theme.hpp"
#include "gui/shell/contest_controller.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QStringList>

#include <algorithm>

using namespace std;

namespace {

constexpr qint64 minuteMs = 60000;
const QStringList verdicts = {"AC", "WA", "TLE", "MLE", "RE", "CE", "IE"};

void drawHeading(QPainter& painter, const QRect& area, const QString& title,
                 const QString& detail, const QColor& ink, const QColor& muted) {
    painter.save();
    auto font = painter.font();
    font.setPixelSize(15);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(ink);
    painter.drawText(QRect(area.topLeft(), QSize(area.width(), 20)), Qt::AlignVCenter, title);
    painter.restore();
    painter.setPen(muted);
    painter.drawText(QRect(area.x(), area.y() + 22, area.width(), 18), Qt::AlignVCenter, detail);
}

}

ContestChartData collectContestChartData(const QList<SubmissionEntry>& submissions,
                                         const QList<StandingsRow>& standings) {
    ContestChartData data;
    for (const auto& entry : submissions) {
        if (entry.state != QLatin1String("Judged") || !verdicts.contains(entry.verdict)) continue;
        ++data.verdictCounts[entry.verdict];
        ++data.judged;
    }
    for (const auto& row : standings) {
        for (const auto& result : row.problemsSummary.split(',')) {
            const auto fields = result.split(':');
            if (fields.size() != 4 || fields[1] != QLatin1String("AC")) continue;
            bool valid = false;
            const auto minute = fields[3].toULongLong(&valid);
            if (!valid) continue;
            ++data.solvesByMinute[minute];
            ++data.solves;
        }
    }
    return data;
}

ContestCharts::ContestCharts(const ContestController& controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
    setObjectName("contestCharts");
    setAccessibleName(QStringLiteral("Contest Charts"));
    setMinimumHeight(355);
    setFocusPolicy(Qt::StrongFocus);
    const auto invalidate = [this] { dirty_ = true; update(); };
    connect(&controller, &ContestController::submissionsChanged, this, invalidate);
    connect(&controller, &ContestController::standingsChanged, this, invalidate);
    connect(&controller, &ContestController::timerChanged, this, qOverload<>(&QWidget::update));
}

void ContestCharts::setDark(bool dark) {
    dark_ = dark;
    update();
}

void ContestCharts::refreshData() {
    data_ = collectContestChartData(controller_.submissions(), controller_.standings());
    dirty_ = false;
    QStringList summary;
    for (const auto& verdict : verdicts) {
        const int count = data_.verdictCounts.value(verdict);
        if (count > 0) summary << QStringLiteral("%1: %2").arg(verdict).arg(count);
    }
    int cumulative = 0;
    for (auto it = data_.solvesByMinute.cbegin(); it != data_.solvesByMinute.cend(); ++it) {
        cumulative += it.value();
        summary << QStringLiteral("Solves at minute %1: %2").arg(it.key()).arg(cumulative);
    }
    setAccessibleDescription(summary.isEmpty() ? QStringLiteral("No contest results yet.")
                                                : summary.join(QStringLiteral(". ")));
}

void ContestCharts::paintEvent(QPaintEvent*) {
    if (dirty_) refreshData();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    auto font = painter.font();
    font.setPixelSize(12);
    painter.setFont(font);
    painter.fillRect(rect(), theme::color(dark_, "editor_bg"));
    painter.setPen(theme::color(dark_, hasFocus() ? "focus_ring" : "divider"));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));

    const QRect area = rect().adjusted(14, 12, -14, -12);
    const int topHeight = max(176, area.height() / 2);
    drawVerdicts(painter, QRect(area.topLeft(), QSize(area.width(), topHeight)));
    painter.setPen(theme::color(dark_, "divider"));
    painter.drawLine(area.left(), area.top() + topHeight + 2, area.right(), area.top() + topHeight + 2);
    drawSolves(painter, area.adjusted(0, topHeight + 16, 0, 0));
}

void ContestCharts::drawVerdicts(QPainter& painter, const QRect& area) const {
    const QColor ink = theme::color(dark_, "text");
    const QColor muted = theme::color(dark_, "text_muted");
    const QString detail = data_.judged > 0 ? QStringLiteral("%1 judged").arg(data_.judged)
                                            : QStringLiteral("No judged submissions yet.");
    drawHeading(painter, area, QStringLiteral("Verdict Counts"), detail, ink, muted);
    if (data_.judged == 0) return;

    const int peak = *max_element(data_.verdictCounts.cbegin(), data_.verdictCounts.cend());
    const int rowHeight = min(30, (area.height() - 45) / int(data_.verdictCounts.size()));
    const int trackWidth = area.width() - 86;
    const QColor track = theme::color(dark_, "bg");
    const QColor accepted = theme::color(dark_, "primary_border");
    const QColor other = theme::color(dark_, "border");
    int top = area.top() + 44;
    for (const auto& verdict : verdicts) {
        const int count = data_.verdictCounts.value(verdict);
        if (!count) continue;
        const int barHeight = min(13, rowHeight - 4);
        const int trackX = area.left() + 40;
        const int barY = top + (rowHeight - barHeight) / 2;
        const int barWidth = max(1, qRound(double(trackWidth) * count / peak));
        painter.fillRect(QRect(trackX, barY, trackWidth, barHeight), track);
        painter.fillRect(QRect(trackX, barY, barWidth, barHeight), verdict == QLatin1String("AC") ? accepted : other);
        painter.setPen(ink);
        painter.drawText(QRect(area.left(), top, 37, rowHeight), Qt::AlignVCenter, verdict);
        painter.drawText(QRect(trackX + barWidth + 6, top, 40, rowHeight),
                         Qt::AlignVCenter, QString::number(count));
        top += rowHeight;
    }
}

void ContestCharts::drawSolves(QPainter& painter, const QRect& area) const {
    const QColor ink = theme::color(dark_, "text");
    const QColor muted = theme::color(dark_, "text_muted");
    const QString detail = data_.solves > 0 ? QStringLiteral("%1 total across all teams").arg(data_.solves)
                                             : QStringLiteral("No scoring solves yet.");
    drawHeading(painter, area, QStringLiteral("Solves Over Time"), detail, ink, muted);
    if (data_.solves == 0) return;

    const QRect plot = area.adjusted(34, 52, -18, -26);
    const auto elapsed = qulonglong(max<qint64>(0, min(controller_.elapsedMs(), controller_.durationMs())));
    const auto end = max({1ULL, (elapsed + minuteMs - 1) / minuteMs, data_.solvesByMinute.lastKey()});
    const auto x = [&](qulonglong minute) { return plot.left() + double(plot.width()) * minute / end; };
    const auto y = [&](int solves) { return plot.bottom() - double(plot.height()) * solves / data_.solves; };

    painter.setPen(theme::color(dark_, "divider"));
    painter.drawLine(plot.topLeft(), plot.topRight());
    painter.drawLine(plot.bottomLeft(), plot.bottomRight());
    painter.setPen(muted);
    painter.drawText(QRect(area.left(), plot.top() - 8, 27, 16), Qt::AlignRight, QString::number(data_.solves));
    painter.drawText(QRect(area.left(), plot.bottom() - 8, 27, 16), Qt::AlignRight, QStringLiteral("0"));
    const QRect labels(plot.left() - 2, plot.bottom() + 7, plot.width() + 14, 18);
    painter.drawText(labels, Qt::AlignLeft, QStringLiteral("0 min"));
    painter.drawText(labels, Qt::AlignRight, QStringLiteral("%1 min").arg(end));
    if (end >= 4) {
        const int midpoint = qRound(x(end / 2));
        painter.drawText(QRect(midpoint - 35, labels.top(), 70, labels.height()),
                         Qt::AlignHCenter, QStringLiteral("%1 min").arg(end / 2));
    }

    QPainterPath trace(QPointF(x(0), y(0)));
    int total = 0;
    for (auto it = data_.solvesByMinute.cbegin(); it != data_.solvesByMinute.cend(); ++it) {
        trace.lineTo(x(it.key()), y(total));
        total += it.value();
        trace.lineTo(x(it.key()), y(total));
    }
    trace.lineTo(x(end), y(total));
    painter.setPen(QPen(theme::color(dark_, "primary_border"), 2.5));
    painter.drawPath(trace);
}
