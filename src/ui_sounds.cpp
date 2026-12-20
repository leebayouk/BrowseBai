#include "ui_sounds.hpp"

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

namespace browsebai {

namespace {
constexpr double kPi = 3.14159265358979323846;

void AppendLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void AppendLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}
} // namespace

std::vector<uint8_t> SynthesizeUiSoundWav(UiSoundKind kind) {
    constexpr uint32_t kSampleRate = 22050;
    double duration_sec = 0.055;
    double f_start = 560.0;
    double f_end = 740.0;
    double gain = 0.16;
    double decay = 48.0;
    bool harmonic = false;

    switch (kind) {
        case UiSoundKind::TabOpen:
            duration_sec = 0.068;
            f_start = 520.0;
            f_end = 760.0;
            gain = 0.15;
            decay = 42.0;
            harmonic = true;
            break;
        case UiSoundKind::TabClose:
            duration_sec = 0.055;
            f_start = 470.0;
            f_end = 300.0;
            gain = 0.14;
            decay = 54.0;
            break;
        case UiSoundKind::Click:
            duration_sec = 0.028;
            f_start = 680.0;
            f_end = 520.0;
            gain = 0.12;
            decay = 115.0;
            break;
        case UiSoundKind::Notify:
        default:
            duration_sec = 0.088;
            f_start = 660.0;
            f_end = 880.0;
            gain = 0.15;
            decay = 34.0;
            harmonic = true;
            break;
    }

    const uint32_t num_samples = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(duration_sec * kSampleRate)));
    const uint32_t data_bytes = num_samples * 2u;
    std::vector<uint8_t> wav;
    wav.reserve(44u + data_bytes);

    wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
    AppendLe32(wav, 36u + data_bytes);
    wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    AppendLe32(wav, 16u);
    AppendLe16(wav, 1u);
    AppendLe16(wav, 1u);
    AppendLe32(wav, kSampleRate);
    AppendLe32(wav, kSampleRate * 2u);
    AppendLe16(wav, 2u);
    AppendLe16(wav, 16u);
    wav.insert(wav.end(), {'d', 'a', 't', 'a'});
    AppendLe32(wav, data_bytes);

    double phase = 0.0;
    for (uint32_t i = 0; i < num_samples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSampleRate);
        const double progress = static_cast<double>(i) / static_cast<double>(num_samples);
        const double freq = f_start + (f_end - f_start) * progress;
        phase += 2.0 * kPi * freq / static_cast<double>(kSampleRate);

        const double attack = std::min<double>(1.0, t / 0.0035);
        const double tail = (progress > 0.85) ? ((1.0 - progress) / 0.15) : 1.0;
        const double env = attack * tail * std::exp(-decay * t);

        double s = std::sin(phase);
        if (harmonic) {
            s = 0.78 * s + 0.22 * std::sin(phase * 1.5);
        }
        const double clamped = std::clamp(s * env * gain, -0.95, 0.95);
        const int16_t pcm = static_cast<int16_t>(std::lround(clamped * 32767.0));
        AppendLe16(wav, static_cast<uint16_t>(pcm));
    }
    return wav;
}

void UiSoundEngine::EnsureLoaded(UiSoundKind kind) {
    const std::size_t idx = static_cast<std::size_t>(kind);
    if (idx >= m_cache.size()) return;
    if (m_cache[idx].empty()) {
        m_cache[idx] = SynthesizeUiSoundWav(kind);
    }
}

void UiSoundEngine::AdoptPrewarmed(std::array<std::vector<uint8_t>, static_cast<std::size_t>(UiSoundKind::Count)>&& wavs) {
    for (std::size_t i = 0; i < m_cache.size(); ++i) {
        if (m_cache[i].empty() && !wavs[i].empty()) {
            m_cache[i] = std::move(wavs[i]);
        }
    }
}

void UiSoundEngine::Play(UiSoundKind kind) {
    if (!m_enabled) return;
    PlayForce(kind);
}

void UiSoundEngine::PlayForce(UiSoundKind kind) {
    const std::size_t idx = static_cast<std::size_t>(kind);
    if (idx >= m_cache.size()) return;
    EnsureLoaded(kind);
#ifdef _WIN32
    if (!m_cache[idx].empty()) {
        PlaySoundW(reinterpret_cast<LPCWSTR>(m_cache[idx].data()), nullptr,
                   SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }
#endif
}

} // namespace browsebai
