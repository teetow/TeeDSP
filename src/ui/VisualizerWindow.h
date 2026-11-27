#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QWidget>
#include <vector>

class QAction;
class QMenu;

namespace ui {

class VisualizerWindow : public QWidget
{
    Q_OBJECT
public:
    VisualizerWindow();
    void addToMenu(QMenu *menu);
    void keepAboveTaskbar();
    void appendSamples(const std::vector<float> &samples, double sampleRate);
    void appendSpectrum(const QVector<float> &magnitudes, double sampleRate, int fftSize);

signals:
    void enabledChanged(bool enabled);

protected:
    void paintEvent(QPaintEvent *) override;
    void closeEvent(QCloseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void clearPlots();
    void advanceWaterfall();
    void setInteractive(bool enabled);

    QAction *m_enabledAction = nullptr;
    QTimer m_refresh;
    QElapsedTimer m_clock;
    QImage m_waterfall;
    qint64 m_timeColumn = 0;
    qint64 m_lastSpectrumColumn = -1;
    qint64 m_lastSamplesMs = 0;
    int m_packetColumns = 1;
    std::vector<float> m_samples;
    double m_sampleRate = 0;
    int m_windowMs = 20;
    bool m_autoTrigger = true;
    bool m_dragging = false;
    Qt::Edges m_resizeEdges;
    QPoint m_pressPosition;
    QRect m_pressGeometry;
};

} // namespace ui
