#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace browsebai {

enum class UiSoundKind : std::size_t {
    TabOpen = 0,
    TabClose = 1,
    Click = 2,
    Notify = 3,
    Count = 4,
};

// Pure-logic PCM WAV synthesizer (22050 Hz, 16-bit mono, zero external files)
std::vector<uint8_t> SynthesizeUiSoundWav(UiSoundKind kind);

class UiSoundEngine {
public:
    void SetEnabled(bool enabled) { m_enabled = enabled; }
    bool IsEnabled() const { return m_enabled; }
    void Play(UiSoundKind kind);
    void PlayForce(UiSoundKind kind);
    void AdoptPrewarmed(std::array<std::vector<uint8_t>, static_cast<std::size_t>(UiSoundKind::Count)>&& wavs);

private:
    void EnsureLoaded(UiSoundKind kind);

    bool m_enabled = true;
    std::array<std::vector<uint8_t>, static_cast<std::size_t>(UiSoundKind::Count)> m_cache;
};

} // namespace browsebai
