#pragma once

#include "PlaybackRecorder.h"
#include "kiss_fftr.h"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <pulse/pulseaudio.h>
#include <string>

#define WAVE_BUFFER_SIZE 1024

namespace WallpaperEngine::Audio::Drivers::Recorders {
// the monitor is captured as interleaved unsigned 8-bit stereo
inline constexpr size_t CAPTURE_CHANNELS = 2;
inline constexpr size_t CAPTURE_BYTES = WAVE_BUFFER_SIZE * CAPTURE_CHANNELS;

/**
 * Splits a captured window into samples in [-1, 1] for each channel and for their mix, which is
 * what a mono capture of the same monitor would have read
 *
 * @param interleaved WAVE_BUFFER_SIZE stereo frames
 */
void splitStereo (const uint8_t* interleaved, float* mix, float* left, float* right);

/**
 * Reduces a window's spectrum to the 64, 32 and 16 bands in [0, 1] that shaders and scripts read
 *
 * @param fft WAVE_BUFFER_SIZE / 2 + 1 bins
 * @param gain The live band gain
 */
void reduceSpectrum (const kiss_fft_cpx* fft, float gain, float* bands64, float* bands32, float* bands16);

class PlaybackRecorder;

class PulseAudioPlaybackRecorder final : public PlaybackRecorder {
public:
    /**
     * Struct that contains all the required data for the PulseAudio callbacks
     */
    struct PulseAudioData {
	kiss_fftr_cfg kisscfg;
	uint8_t* audioBuffer;
	uint8_t* audioBufferTmp;
	size_t currentWritePointer;
	bool fullFrameReady;
	pa_stream* captureStream;
	std::string currentSink;
	bool streamFailed = false;
	bool contextLost = false;
    };

    PulseAudioPlaybackRecorder ();
    ~PulseAudioPlaybackRecorder () override;

    void update () override;

private:
    void releaseContext ();
    void maintainConnection (std::chrono::steady_clock::time_point now);

    pa_mainloop* m_mainloop;
    pa_mainloop_api* m_mainloopApi;
    pa_context* m_context;
    PulseAudioData m_captureData;

    std::chrono::steady_clock::time_point m_lastFrame = {};
    std::chrono::steady_clock::time_point m_lastUpdate = {};
    std::chrono::steady_clock::time_point m_nextRetry = {};
    std::chrono::milliseconds m_retryDelay { 250 };
    bool m_starved = false;

    // per channel: the mix, then left, then right
    static constexpr int CHANNEL_SETS = 3;
    float m_audioFFTbuffer[CHANNEL_SETS][WAVE_BUFFER_SIZE] = {};
    kiss_fft_cpx m_FFTinfo[WAVE_BUFFER_SIZE / 2 + 1] = { { .r = 0.0f, .i = 0.0f } };
    float m_FFTdestination64[CHANNEL_SETS][64] = {};
    float m_FFTdestination32[CHANNEL_SETS][32] = {};
    float m_FFTdestination16[CHANNEL_SETS][16] = {};
};
} // namespace WallpaperEngine::Audio::Drivers::Recorders
