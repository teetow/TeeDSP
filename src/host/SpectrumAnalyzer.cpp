#include "SpectrumAnalyzer.h"

#include "Fft.h"
#include "../ui/widgets/WidgetMetrics.h"

#include <algorithm>
#include <cmath>

namespace host {

namespace {
constexpr int kBins = SpectrumAnalyzer::kFftSize / 2 + 1;
} // namespace

SpectrumAnalyzer::SpectrumAnalyzer(QObject *parent)
    : QObject(parent)
{
    m_preRing.assign(kRingSize, 0.0f);
    m_postRing.assign(kRingSize, 0.0f);
    m_inDb.resize(kBins);
    m_outDb.resize(kBins);
    m_instantOutDb.resize(kBins);
    m_inDb.fill(-120.0f);
    m_outDb.fill(-120.0f);
    m_preFrame.resize(kFftSize);
    m_postFrame.resize(kFftSize);
    m_preSpec.resize(kFftSize);
    m_postSpec.resize(kFftSize);
    m_hannWindow.assign(kFftSize, 1.0f);
    Fft::hannWindow(m_hannWindow.data(), kFftSize);
}

void SpectrumAnalyzer::start(double sampleRate, int /*channels*/)
{
    m_sampleRate.store(sampleRate);
    m_preWriteIdx.store(0);
    m_postWriteIdx.store(0);
    m_processClock.invalidate();
    m_running.store(true);
}

void SpectrumAnalyzer::setUiActive(bool active)
{
    if (m_uiActive == active) return;
    m_uiActive = active;
    m_processClock.invalidate();
    if (!active) {
        // Drop a "no data" frame so consumers clear immediately rather than
        // freezing on the last spectrum until the window is shown again.
        emit spectraUpdated(QVector<float>(), QVector<float>(),
                            m_sampleRate.load(), kFftSize);
    }
}

void SpectrumAnalyzer::stop()
{
    m_running.store(false);
    m_inDb.fill(-120.0f);
    m_outDb.fill(-120.0f);
    m_preWriteIdx.store(0);
    m_postWriteIdx.store(0);
    // Empty vectors signal "no data" to the UI so it stops drawing the overlay.
    emit spectraUpdated(QVector<float>(), QVector<float>(),
                        m_sampleRate.load(), kFftSize);
}

void SpectrumAnalyzer::pushImpl(const float *src, int frames, int channels,
                                std::vector<float> &ring,
                                std::atomic<size_t> &writeIdx)
{
    if (!src || frames <= 0 || channels <= 0) return;
    if (!m_running.load()) return;

    // Down-mix to mono. For visualization this is plenty.
    size_t w = writeIdx.load(std::memory_order_relaxed);
    const size_t cap = ring.size();
    const float invCh = 1.0f / static_cast<float>(channels);
    for (int f = 0; f < frames; ++f) {
        float acc = 0.0f;
        const float *p = src + f * channels;
        for (int c = 0; c < channels; ++c) acc += p[c];
        ring[w % cap] = acc * invCh;
        ++w;
    }
    writeIdx.store(w, std::memory_order_release);
}

void SpectrumAnalyzer::pushPre(const float *src, int frames, int channels)
{
    std::lock_guard<std::mutex> g(m_preMutex);
    pushImpl(src, frames, channels, m_preRing, m_preWriteIdx);
}

void SpectrumAnalyzer::pushPost(const float *src, int frames, int channels)
{
    std::lock_guard<std::mutex> g(m_postMutex);
    pushImpl(src, frames, channels, m_postRing, m_postWriteIdx);
}

bool SpectrumAnalyzer::snapshot(std::vector<float> &dst,
                                const std::vector<float> &ring,
                                std::atomic<size_t> &writeIdx)
{
    const size_t w = writeIdx.load(std::memory_order_acquire);
    if (w < static_cast<size_t>(kFftSize)) return false;
    dst.resize(kFftSize);
    const size_t cap = ring.size();
    const size_t start = w - kFftSize;
    for (int i = 0; i < kFftSize; ++i)
        dst[i] = ring[(start + i) % cap];
    return true;
}

void SpectrumAnalyzer::processPending(bool spectrogram)
{
    if (!m_running.load() || (!m_uiActive && !spectrogram)) return;

    // 1-pole release coefficient: y += a * (target - y). Use measured elapsed
    // time so the visual release remains stable across timer jitter.
    float elapsedMs = 1000.0f / 60.0f;
    if (m_processClock.isValid()) {
        elapsedMs = std::clamp(
            static_cast<float>(m_processClock.nsecsElapsed()) / 1'000'000.0f,
            1.0f, 100.0f);
        m_processClock.restart();
    } else {
        m_processClock.start();
    }
    constexpr float kFalloffTauMs = ui::widget_metrics::meter_runtime::kSpectrumFalloffTauMs;
    const float releaseAlpha = 1.0f - std::exp(-elapsedMs / kFalloffTauMs);

    bool havePre = false;
    if (m_uiActive) {
        std::lock_guard<std::mutex> g(m_preMutex);
        havePre = snapshot(m_preFrame, m_preRing, m_preWriteIdx);
    }
    bool havePost = false;
    {
        std::lock_guard<std::mutex> g(m_postMutex);
        havePost = snapshot(m_postFrame, m_postRing, m_postWriteIdx);
    }
    if (!havePre && !havePost) return;

    auto runFft = [this, releaseAlpha](std::vector<float> &frame,
                                       std::vector<std::complex<float>> &spec,
                                       QVector<float> &outDb, QVector<float> *instantDb) {
        for (int i = 0; i < kFftSize; ++i)
            frame[i] *= m_hannWindow[i];
        Fft::realToComplex(frame.data(), static_cast<int>(frame.size()), spec);
        Fft::forward(spec);

        // Hann window coherent gain = 0.5 → multiply magnitudes by 2 to compensate.
        const float scale = 2.0f / static_cast<float>(SpectrumAnalyzer::kFftSize);
        for (int i = 0; i < kBins; ++i) {
            const float re = spec[i].real();
            const float im = spec[i].imag();
            const float mag = std::sqrt(re * re + im * im) * scale;
            const float db  = (mag > 1e-7f)
                ? 20.0f * std::log10(mag)
                : -120.0f;
            const float prev = outDb[i];
            if (instantDb) (*instantDb)[i] = db;
            // Fast attack with controlled release: keeps peaks responsive while
            // preventing the background spectrum from collapsing too quickly.
            outDb[i] = (db > prev) ? db : (prev + releaseAlpha * (db - prev));
        }
    };

    if (havePre)  runFft(m_preFrame,  m_preSpec,  m_inDb, nullptr);
    if (havePost) runFft(m_postFrame, m_postSpec, m_outDb, spectrogram ? &m_instantOutDb : nullptr);

    if (havePost && spectrogram)
        emit outputSpectrumReady(m_instantOutDb, m_sampleRate.load(), kFftSize);
    if (m_uiActive)
        emit spectraUpdated(m_inDb, m_outDb, m_sampleRate.load(), kFftSize);
}

} // namespace host
