#include "widgets/LoadTimeline.hpp"

#include "Theme.hpp"

#include <QHelpEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>

namespace gui {

namespace {
constexpr int kLeft = 8, kRight = 8;
constexpr int kStageTop = 4, kStageH = 24, kMarkTop = 32, kMarkH = 10, kPlayTop = 46, kPlotTop = 74, kPlotH = 90;
const QColor kStageA(0x2f, 0x6f, 0x4f), kStageB(0x3d, 0x8a, 0x63), kSilence(0xe0, 0xa0, 0x30),
    kHang(0xff, 0x5c, 0x5c), kPlay(0x5c, 0xb8, 0xff), kMemory(0xc6, 0x78, 0xdd);
}

LoadTimeline::LoadTimeline(fo4mx::diagnostics::LoadMonitorTimeline timeline, QWidget* parent)
    : QWidget(parent), t_(std::move(timeline))
{
    setObjectName("loadTimeline");
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(190);
}

double LoadTimeline::xOf(double seconds) const
{
    const double end = t_.end > 0 ? t_.end : 1;
    return kLeft + (width() - kLeft - kRight) * std::clamp(seconds / end, 0.0, 1.0);
}

double LoadTimeline::secondsAt(int x) const
{
    const double w = std::max(1, width() - kLeft - kRight);
    return std::clamp((x - kLeft) / w, 0.0, 1.0) * (t_.end > 0 ? t_.end : 1);
}

QString LoadTimeline::describeAt(const QPoint& p) const
{
    const double s = secondsAt(p.x());
    auto find = [&](const std::vector<fo4mx::diagnostics::LoadMonitorTimeline::Span>& v) -> const auto* {
        const fo4mx::diagnostics::LoadMonitorTimeline::Span* hit = nullptr;
        const double slack = (t_.end > 0 ? t_.end : 1) / std::max(1, width()) * 3; // 3 pixels
        for (const auto& sp : v)
            if (s >= sp.from - slack && s <= sp.to + slack)
                hit = &sp;
        return hit;
    };
    const QString at = QString::fromStdString(fo4mx::diagnostics::timelineTickLabel(s));
    const fo4mx::diagnostics::LoadMonitorTimeline::Span* sp = nullptr;
    if (p.y() < kMarkTop)
        sp = find(t_.stages);
    else if (p.y() < kPlayTop)
        sp = find(t_.hangs) ? find(t_.hangs) : find(t_.silences);
    else if (p.y() < kPlotTop)
        sp = find(t_.playLoads);
    if (sp)
        return QString::fromStdString(sp->label) + " (" +
               QString::fromStdString(fo4mx::diagnostics::timelineTickLabel(sp->from)) + " to " +
               QString::fromStdString(fo4mx::diagnostics::timelineTickLabel(sp->to)) + ")";
    if (p.y() >= kPlotTop) {
        for (const auto& [when, mb] : t_.reads)
            if (s > when - 5 && s <= when)
                return QString("%1: %2 MB read in the 5 s before").arg(at).arg(mb, 0, 'f', 1);
    }
    return at;
}

bool LoadTimeline::event(QEvent* e)
{
    if (e->type() == QEvent::ToolTip) {
        auto* h = static_cast<QHelpEvent*>(e);
        QToolTip::showText(h->globalPos(), describeAt(h->pos()), this);
        return true;
    }
    return QWidget::event(e);
}

void LoadTimeline::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), theme::kPanel);
    if (t_.empty()) {
        p.setPen(theme::kMuted);
        p.drawText(rect(), Qt::AlignCenter, "No time line: the log has no timed lines.");
        return;
    }
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.85);
    p.setFont(small);
    for (size_t i = 0; i < t_.stages.size(); ++i) {
        const auto& sp = t_.stages[i];
        const QRectF r(xOf(sp.from), kStageTop, std::max(1.0, xOf(sp.to) - xOf(sp.from)), kStageH);
        p.fillRect(r, i % 2 ? kStageB : kStageA);
        if (r.width() > 60) {
            p.setPen(Qt::white);
            p.drawText(r.adjusted(4, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft,
                       p.fontMetrics().elidedText(QString::fromStdString(sp.label), Qt::ElideRight, int(r.width()) - 6));
        }
    }
    auto spans = [&](const std::vector<fo4mx::diagnostics::LoadMonitorTimeline::Span>& v, int top, const QColor& c) {
        for (const auto& sp : v)
            p.fillRect(QRectF(xOf(sp.from), top, std::max(2.0, xOf(sp.to) - xOf(sp.from)), kMarkH), c);
    };
    spans(t_.silences, kMarkTop, kSilence);
    spans(t_.hangs, kMarkTop, kHang);
    spans(t_.playLoads, kPlayTop, kPlay);
    if (t_.maxReadMb > 0) {
        QColor bar = theme::kAccent;
        bar.setAlpha(190);
        for (size_t i = 0; i < t_.reads.size(); ++i) {
            const double from = std::max({0.0, t_.reads[i].first - 5, i ? t_.reads[i - 1].first : 0.0});
            const double h = kPlotH * t_.reads[i].second / t_.maxReadMb;
            p.fillRect(QRectF(xOf(from), kPlotTop + kPlotH - h, std::max(1.0, xOf(t_.reads[i].first) - xOf(from) - 0.5), h),
                       bar);
        }
    }
    if (t_.commit.size() > 1 && t_.maxCommitGb > 0) {
        QPainterPath path;
        for (size_t i = 0; i < t_.commit.size(); ++i) {
            const QPointF pt(xOf(t_.commit[i].first), kPlotTop + kPlotH - kPlotH * t_.commit[i].second / t_.maxCommitGb);
            i ? path.lineTo(pt) : path.moveTo(pt);
        }
        p.setPen(QPen(kMemory, 2));
        p.drawPath(path);
    }
    p.setPen(theme::kLine);
    p.drawLine(QPointF(kLeft, kPlotTop + kPlotH), QPointF(width() - kRight, kPlotTop + kPlotH));
    p.setPen(theme::kMuted);
    for (double tick : fo4mx::diagnostics::timelineTicks(t_.end, std::max(3, width() / 110))) {
        const QString label = QString::fromStdString(fo4mx::diagnostics::timelineTickLabel(tick));
        const int w = p.fontMetrics().horizontalAdvance(label);
        p.drawText(QPointF(std::clamp(xOf(tick) - w / 2.0, 0.0, double(width() - w)), kPlotTop + kPlotH + 16), label);
    }
    p.drawText(QPointF(kLeft, kPlotTop - 3),
               QString("Read per 5 s (bars, up to %1 MB) · committed memory (line, up to %2 GB) · silences (orange) · "
                       "loading during play (blue)")
                   .arg(t_.maxReadMb, 0, 'f', 0)
                   .arg(t_.maxCommitGb, 0, 'f', 1));
}

} // namespace gui
