#pragma once

namespace WallpaperEngine::Audio::Drivers::Recorders {
class PlaybackRecorder {
public:
    virtual ~PlaybackRecorder () = default;

    virtual void update ();

    bool enabled = true;

    // both channels mixed
    float audio16[16] = { 0 };
    float audio32[32] = { 0 };
    float audio64[64] = { 0 };

    // each channel on its own, for g_AudioSpectrum<n>Left and g_AudioSpectrum<n>Right
    float audio16Left[16] = { 0 };
    float audio16Right[16] = { 0 };
    float audio32Left[32] = { 0 };
    float audio32Right[32] = { 0 };
    float audio64Left[64] = { 0 };
    float audio64Right[64] = { 0 };
};
} // namespace WallpaperEngine::Audio::Drivers::Recorders