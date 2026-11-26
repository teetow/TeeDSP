#include "../src/ui/VisualizerWindow.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QThread>

#include <cmath>
#include <cstdio>

// At the default size each of the 336 history columns is one logical pixel.
// Track a bright broadband pulse as quieter spectra arrive at different rates.
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setOrganizationName("TeeDSP tests");
    app.setApplicationName("Waterfall timing");
    app.setStyleSheet("QWidget { background-color: #16171B; }");
    ui::VisualizerWindow window;
    window.resize(336, 112);
    const auto render = [&] {
        QImage image(window.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        window.render(&image);
        return image;
    };
    const QImage idle = render();
    for (int y = 0; y < idle.height(); ++y)
        for (int x = 0; x < idle.width(); ++x)
            if (qAlpha(idle.pixel(x, y)) != 0) {
                std::fprintf(stderr, "Idle overlay has an opaque background or markings\n");
                return 1;
            }
    const std::vector<float> packet(800, 0.25f);
    constexpr int fftSize = 2048;
    QVector<float> spectrum(fftSize / 2 + 1, 0.0f);
    window.appendSamples(packet, 48000);
    QElapsedTimer elapsed;
    elapsed.start();
    window.appendSpectrum(spectrum, 48000, fftSize);
    const auto live = render();
    const int peakAlpha = qAlpha(live.pixel(live.width() - 1, 0));
    if (peakAlpha == 0 || peakAlpha == 255) {
        std::fprintf(stderr, "Expected a translucent peak at the window edge\n");
        return 1;
    }

    const auto checkPulse = [&] {
        // Deliver any overdue timer after a deliberate event-loop stall.
        app.processEvents();
        const qint64 ms = elapsed.elapsed();
        const QImage image = render();
        const int liveEdge = image.width() - 1;
        int x = liveEdge;
        while (x >= 0 && qAlpha(image.pixel(x, 32)) < peakAlpha) --x;
        const int offset = liveEdge - x;
        if (x >= 0 && std::abs(offset - ms * 0.060) <= 2) return true;
        std::fprintf(stderr, "Pulse offset %d after %lld ms (expected %.1f columns)\n",
                     offset, static_cast<long long>(ms), ms * 0.060);
        return false;
    };

    QThread::msleep(50);
    spectrum.fill(-120.0f);
    spectrum[10] = -12.0f;
    for (int burst = 0; burst < 3; ++burst) {
        for (int i = 0; i < 40; ++i) {
            window.appendSamples(packet, 48000);
            window.appendSpectrum(spectrum, 48000, fftSize);
        }
        QThread::msleep(70);
        if (!checkPulse()) return 1;
    }

    // Broadband audio with infrequent callbacks, followed by no callbacks.
    spectrum.fill(-24.0f);
    for (int i = 0; i < 3; ++i) {
        window.appendSamples(packet, 48000);
        window.appendSpectrum(spectrum, 48000, fftSize);
        QThread::msleep(90);
        if (!checkPulse()) return 1;
    }
    QThread::msleep(400);
    return checkPulse() ? 0 : 1;
}
