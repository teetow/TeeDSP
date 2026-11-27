#include "VisualizerWindow.h"

#include "SpectrogramColors.h"
#include "Theme.h"

#include <QActionGroup>
#include <QCloseEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <qt_windows.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace ui {
namespace {
constexpr int kHistoryColumns = 336;
constexpr int kColumnsPerSecond = 60;
constexpr int kFrequencyRows = 84;
constexpr int kResizeMargin = 7;
constexpr int kTriggerSearchMs = 50;
constexpr std::array kWindowChoices = {5, 10, 20, 50};
constexpr auto kEnabled = "visualizer/enabled";
constexpr auto kInteractive = "visualizer/interactive";
constexpr auto kWindowMs = "visualizer/windowMs";
constexpr auto kAutoTrigger = "visualizer/autoTrigger";
constexpr auto kGeometry = "visualizer/geometry";
constexpr auto kPosition = "visualizer/position";

struct TaskbarOverlap {
    HWND overlay;
    RECT bounds;
    HWND taskbar = nullptr;
};

BOOL CALLBACK findCoveringTaskbar(HWND window, LPARAM param)
{
    auto &overlap = *reinterpret_cast<TaskbarOverlap *>(param);
    // EnumWindows visits the frontmost windows first.
    if (window == overlap.overlay) return FALSE;
    if (!IsWindowVisible(window)) return TRUE;

    wchar_t name[64];
    if (!GetClassNameW(window, name, 64) ||
        (wcscmp(name, L"Shell_TrayWnd") && wcscmp(name, L"Shell_SecondaryTrayWnd")))
        return TRUE;

    RECT bounds, intersection;
    if (!GetWindowRect(window, &bounds) || !IntersectRect(&intersection, &bounds, &overlap.bounds))
        return TRUE;
    overlap.taskbar = window;
    return FALSE;
}

// Use the brightest channel as pixel coverage. This retains the palette over
// black and lets the desktop show through the dimmest parts of the spectrum.
QRgb lightPixel(QRgb rgb)
{
    constexpr int opacity = 200;
    const int r = qRed(rgb) * opacity / 255;
    const int g = qGreen(rgb) * opacity / 255;
    const int b = qBlue(rgb) * opacity / 255;
    return qRgba(r, g, b, std::max({r, g, b})); // premultiplied
}

Qt::Edges resizeEdges(QPoint point, QSize size)
{
    Qt::Edges edges;
    if (point.x() < kResizeMargin) edges |= Qt::LeftEdge;
    else if (point.x() >= size.width() - kResizeMargin) edges |= Qt::RightEdge;
    if (point.y() < kResizeMargin) edges |= Qt::TopEdge;
    else if (point.y() >= size.height() - kResizeMargin) edges |= Qt::BottomEdge;
    return edges;
}

Qt::CursorShape hoverCursor(Qt::Edges edges)
{
    if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge))
        return Qt::SizeFDiagCursor;
    if (edges == (Qt::LeftEdge | Qt::BottomEdge) || edges == (Qt::RightEdge | Qt::TopEdge))
        return Qt::SizeBDiagCursor;
    if (edges & (Qt::LeftEdge | Qt::RightEdge)) return Qt::SizeHorCursor;
    if (edges & (Qt::TopEdge | Qt::BottomEdge)) return Qt::SizeVerCursor;
    return Qt::OpenHandCursor;
}

// Find the newest complete sweep that starts on a rising zero crossing.
// Require a negative excursion first so small ripples around zero don't retrigger.
int sweepStart(const std::vector<float> &samples, int count, bool trigger)
{
    const int latest = static_cast<int>(samples.size()) - count;
    if (!trigger || latest < 1) return latest;
    float peak = 0;
    for (float sample : samples) peak = std::max(peak, std::abs(sample));
    const float threshold = std::max(0.0001f, peak * 0.1f);
    bool armed = false;
    int start = latest;
    for (int i = 1; i <= latest; ++i) {
        if (samples[i - 1] < -threshold) armed = true;
        if (armed && samples[i - 1] < 0 && samples[i] >= 0) {
            start = i;
            armed = false;
        }
    }
    return start;
}
} // namespace

VisualizerWindow::VisualizerWindow()
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                       | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput)
    , m_waterfall(kHistoryColumns, kFrequencyRows, QImage::Format_ARGB32_Premultiplied)
{
    setWindowTitle(QStringLiteral("TeeDSP visualizer"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_QuitOnClose, false);
    setMinimumSize(80, 32);
    resize(kHistoryColumns, 112);
    QSettings settings;
    if (!restoreGeometry(settings.value(kGeometry).toByteArray())) {
        const QRect area = screen()->availableGeometry();
        move(area.right() - width() - 15, area.bottom() - height() - 15);
    } else if (settings.contains(kPosition)) {
        // Qt fits restored windows into the work area, including overlays
        // deliberately dropped on a taskbar. Keep that placement if it still fits.
        const QRect placed(settings.value(kPosition).toPoint(), size());
        if (screen()->geometry().contains(placed) && !screen()->availableGeometry().contains(placed))
            move(placed.topLeft());
    }
    m_refresh.setTimerType(Qt::PreciseTimer);
    m_refresh.setInterval(1000 / kColumnsPerSecond);
    connect(&m_refresh, &QTimer::timeout, this, [this] {
        advanceWaterfall();
        if (m_clock.elapsed() - m_lastSamplesMs >= 250)
            m_samples.clear();
        update();
        if (m_samples.empty() && (m_lastSpectrumColumn < 0 ||
            m_timeColumn - m_lastSpectrumColumn >= m_waterfall.width()))
            m_refresh.stop();
    });
    clearPlots();
}

void VisualizerWindow::addToMenu(QMenu *menu)
{
    QSettings settings;
    m_enabledAction = menu->addAction(QStringLiteral("On-screen visualizer"));
    m_enabledAction->setCheckable(true);
    connect(m_enabledAction, &QAction::toggled, this, [this](bool on) {
        clearPlots();
        setVisible(on);
        emit enabledChanged(on);
        QSettings().setValue(kEnabled, on);
    });

    auto *prefs = menu->addMenu(QStringLiteral("Visualizer settings"));
    auto *interactive = prefs->addAction(QStringLiteral("Interactive"));
    interactive->setCheckable(true);
    interactive->setChecked(settings.value(kInteractive, false).toBool());
    setInteractive(interactive->isChecked());
    connect(interactive, &QAction::toggled, this, [this](bool on) {
        setInteractive(on);
        QSettings().setValue(kInteractive, on);
    });

    prefs->addSeparator();
    m_windowMs = settings.value(kWindowMs, 20).toInt();
    if (std::find(kWindowChoices.begin(), kWindowChoices.end(), m_windowMs) == kWindowChoices.end())
        m_windowMs = 20;
    auto *timeBase = prefs->addMenu(QStringLiteral("Oscilloscope window"));
    auto *group = new QActionGroup(timeBase);
    for (int ms : kWindowChoices) {
        auto *action = timeBase->addAction(QStringLiteral("%1 ms").arg(ms));
        group->addAction(action);
        action->setCheckable(true);
        action->setChecked(ms == m_windowMs);
        connect(action, &QAction::triggered, this, [this, ms] {
            m_windowMs = ms;
            QSettings().setValue(kWindowMs, ms);
            update();
        });
    }
    auto *trigger = prefs->addAction(QStringLiteral("Auto-trigger (rising edge)"));
    trigger->setCheckable(true);
    m_autoTrigger = settings.value(kAutoTrigger, true).toBool();
    trigger->setChecked(m_autoTrigger);
    connect(trigger, &QAction::toggled, this, [this](bool on) {
        m_autoTrigger = on;
        QSettings().setValue(kAutoTrigger, on);
        update();
    });
    m_enabledAction->setChecked(settings.value(kEnabled, false).toBool());
}

void VisualizerWindow::keepAboveTaskbar()
{
    if (!isVisible()) return;

    TaskbarOverlap overlap{reinterpret_cast<HWND>(winId()), {}};
    if (!GetWindowRect(overlap.overlay, &overlap.bounds)) return;
    EnumWindows(findCoveringTaskbar, reinterpret_cast<LPARAM>(&overlap));
    if (!overlap.taskbar) return;

    // Explorer can raise its own topmost taskbar. Insert just above it so
    // popups already in front of the taskbar keep their place.
    const HWND above = GetWindow(overlap.taskbar, GW_HWNDPREV);
    SetWindowPos(overlap.overlay, above ? above : HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void VisualizerWindow::setInteractive(bool enabled)
{
    const bool visible = isVisible();
    const QRect bounds = geometry();
    m_dragging = false;
    setWindowFlag(Qt::WindowTransparentForInput, !enabled);
    setMouseTracking(enabled);
    setCursor(enabled ? Qt::OpenHandCursor : Qt::ArrowCursor);
    setGeometry(bounds);
    if (visible) show();
    update();
}

void VisualizerWindow::clearPlots()
{
    m_refresh.stop();
    m_clock.start();
    m_samples.clear();
    m_sampleRate = 0;
    m_waterfall.fill(Qt::transparent);
    m_timeColumn = 0;
    m_lastSpectrumColumn = -1;
    m_packetColumns = 1;
    update();
}

void VisualizerWindow::advanceWaterfall()
{
    const qint64 now = m_clock.elapsed() * kColumnsPerSecond / 1000;
    if (now == m_timeColumn) return;

    // Erase expired ring slots before they reappear at the live edge.
    const int width = m_waterfall.width();
    const int count = int(std::min<qint64>(now - m_timeColumn, width));
    const int first = int((m_timeColumn + 1) % width);
    const int tail = std::min(count, width - first);
    QPainter clear(&m_waterfall);
    clear.setCompositionMode(QPainter::CompositionMode_Clear);
    clear.fillRect(first, 0, tail, m_waterfall.height(), Qt::transparent);
    clear.fillRect(0, 0, count - tail, m_waterfall.height(), Qt::transparent);
    m_timeColumn = now;
}

void VisualizerWindow::appendSamples(const std::vector<float> &samples, double sampleRate)
{
    if (samples.empty()) return;
    if (sampleRate != m_sampleRate) {
        clearPlots();
        m_sampleRate = sampleRate;
    }
    m_lastSamplesMs = m_clock.elapsed();
    m_packetColumns = std::max(1, int(std::ceil(samples.size() * double(kColumnsPerSecond) / sampleRate)));
    const int capacity = qRound(sampleRate * (kWindowChoices.back() + kTriggerSearchMs) / 1000);
    const int take = std::min(capacity, static_cast<int>(samples.size()));
    const int keep = std::min(capacity - take, static_cast<int>(m_samples.size()));
    m_samples.erase(m_samples.begin(), m_samples.end() - keep);
    m_samples.insert(m_samples.end(), samples.end() - take, samples.end());
    if (!m_refresh.isActive()) m_refresh.start();
}

void VisualizerWindow::appendSpectrum(const QVector<float> &db, double sampleRate, int fftSize)
{
    if (db.isEmpty()) return;
    advanceWaterfall();
    // One FFT describes the newest audio in this packet. Extend it only over
    // time covered by both the packet and the FFT window; leave missing audio blank.
    const int fftColumns = std::max(1, int(std::ceil(fftSize * double(kColumnsPerSecond) / sampleRate)));
    const int covered = std::min({m_packetColumns, fftColumns, m_waterfall.width()});
    const qint64 firstColumn = std::clamp(m_lastSpectrumColumn + 1,
                                          m_timeColumn - covered + 1, m_timeColumn);
    const double topHz = std::min(20000.0, sampleRate / 2);
    const double rowRatio = std::pow(topHz / 20.0, 1.0 / m_waterfall.height());
    double lowBin = 20.0 * fftSize / sampleRate;
    for (int y = m_waterfall.height() - 1; y >= 0; --y) {
        const double highBin = lowBin * rowRatio;
        const int first = std::clamp(qRound(lowBin), 0, int(db.size()) - 1);
        const int end = std::clamp(qRound(highBin), first + 1, int(db.size()));
        const float peak = *std::max_element(db.begin() + first, db.begin() + end);
        const QRgb color = peak > -84.0f ? lightPixel(infernoRgb((peak + 84.0f) / 84.0f)) : 0;
        auto *row = reinterpret_cast<QRgb *>(m_waterfall.scanLine(y));
        for (qint64 column = firstColumn; column <= m_timeColumn; ++column)
            row[column % m_waterfall.width()] = color;
        lowBin = highBin;
    }
    m_lastSpectrumColumn = m_timeColumn;
}

void VisualizerWindow::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const bool interactive = !windowFlags().testFlag(Qt::WindowTransparentForInput);
    // Windows hit-tests layered windows per pixel. One alpha step keeps silent
    // areas draggable without adding a visible panel behind the plots.
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), QColor(0, 0, 0, interactive ? 1 : 0));
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    const int spectrumHeight = qRound(height() * 0.6);
    const QRect spectrum(0, 0, width(), spectrumHeight);
    const QRect scope(0, spectrumHeight, width(), height() - spectrumHeight);

    if (interactive) {
        p.setPen(QColor(160, 190, 200, 48));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }

    // The next write column is the oldest. Draw the two spans in time order.
    const int nextColumn = int((m_timeColumn + 1) % m_waterfall.width());
    const int tail = m_waterfall.width() - nextColumn;
    const int tailWidth = qRound(double(spectrum.width()) * tail / m_waterfall.width());
    p.drawImage(QRect(spectrum.topLeft(), QSize(tailWidth, spectrum.height())), m_waterfall,
                QRect(nextColumn, 0, tail, m_waterfall.height()));
    if (nextColumn)
        p.drawImage(spectrum.adjusted(tailWidth, 0, 0, 0), m_waterfall,
                    QRect(0, 0, nextColumn, m_waterfall.height()));

    const qreal center = QRectF(scope).center().y();

    const int count = qRound(m_sampleRate * m_windowMs / 1000);
    if (count < 2 || int(m_samples.size()) < count) return;
    const int start = sweepStart(m_samples, count, m_autoTrigger);
    const QColor traceColor = QColor::fromRgba(qUnpremultiply(lightPixel(theme::kAccent.rgb())));
    const auto sampleY = [&](float sample) {
        return center - std::clamp(sample, -1.0f, 1.0f) * (scope.height() / 2 - 1);
    };
    if (count >= 2 * scope.width()) {
        // A dense, noisy trace can spend an entire refresh stroking overlapping
        // segments. Draw the visible peak range of each pixel column once.
        QVector<QLine> spans;
        spans.reserve(scope.width());
        const float *samples = m_samples.data() + start;
        for (int x = 0; x < scope.width(); ++x) {
            const int begin = x * count / scope.width();
            const int end = (x + 1) * count / scope.width();
            const auto [low, high] = std::minmax_element(samples + std::max(0, begin - 1), samples + end);
            spans.append(QLine(scope.left() + x, qRound(sampleY(*high)),
                               scope.left() + x, qRound(sampleY(*low))));
        }
        p.setPen(traceColor);
        p.drawLines(spans);
        return;
    }
    QPolygonF trace;
    trace.reserve(count);
    for (int i = 0; i < count; ++i) {
        trace.append(QPointF(scope.left() + qreal(i) * (scope.width() - 1) / (count - 1),
                             sampleY(m_samples[start + i])));
    }
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(traceColor, 1.25));
    p.drawPolyline(trace);
}

void VisualizerWindow::closeEvent(QCloseEvent *event)
{
    if (m_enabledAction) m_enabledAction->setChecked(false);
    event->accept();
}

void VisualizerWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || windowFlags().testFlag(Qt::WindowTransparentForInput))
        return;
    m_dragging = true;
    m_resizeEdges = resizeEdges(event->position().toPoint(), size());
    m_pressPosition = event->globalPosition().toPoint();
    m_pressGeometry = geometry();
    setCursor(m_resizeEdges ? hoverCursor(m_resizeEdges) : Qt::ClosedHandCursor);
}

void VisualizerWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (windowFlags().testFlag(Qt::WindowTransparentForInput)) return;
    if (!m_dragging || !event->buttons().testFlag(Qt::LeftButton)) {
        setCursor(hoverCursor(resizeEdges(event->position().toPoint(), size())));
        return;
    }
    const QPoint delta = event->globalPosition().toPoint() - m_pressPosition;
    QRect bounds = m_pressGeometry;
    if (!m_resizeEdges) {
        move(bounds.topLeft() + delta);
        return;
    }
    if (m_resizeEdges.testFlag(Qt::LeftEdge))
        bounds.setLeft(std::min(bounds.left() + delta.x(), bounds.right() - minimumWidth() + 1));
    if (m_resizeEdges.testFlag(Qt::RightEdge))
        bounds.setWidth(std::max(minimumWidth(), bounds.width() + delta.x()));
    if (m_resizeEdges.testFlag(Qt::TopEdge))
        bounds.setTop(std::min(bounds.top() + delta.y(), bounds.bottom() - minimumHeight() + 1));
    if (m_resizeEdges.testFlag(Qt::BottomEdge))
        bounds.setHeight(std::max(minimumHeight(), bounds.height() + delta.y()));
    setGeometry(bounds);
}

void VisualizerWindow::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_dragging) return;
    m_dragging = false;
    setCursor(hoverCursor(resizeEdges(event->position().toPoint(), size())));
    QSettings settings;
    settings.setValue(kGeometry, saveGeometry());
    settings.setValue(kPosition, pos());
}

} // namespace ui
