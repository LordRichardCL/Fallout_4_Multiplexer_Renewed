#pragma once

#include "diagnostics/LoadMonitorLog.hpp"

#include <QWidget>

namespace gui {

// A Load Monitor session on a time line: the stages, silences, hangs and loading during play, what was read
// in each 5 s summary (bars) and the committed memory (a line). The same picture as the HTML report's.
// Hovering shows what is under the pointer.
class LoadTimeline : public QWidget {
    Q_OBJECT
public:
    explicit LoadTimeline(fo4mx::diagnostics::LoadMonitorTimeline timeline, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {900, 190}; }
    QSize minimumSizeHint() const override { return {320, 190}; }
    // What is at a point (stage, silence, play load), for the tooltip and tests.
    QString describeAt(const QPoint& p) const;

protected:
    void paintEvent(QPaintEvent*) override;
    bool event(QEvent* e) override;

private:
    double xOf(double seconds) const;
    double secondsAt(int x) const;
    fo4mx::diagnostics::LoadMonitorTimeline t_;
};

} // namespace gui
