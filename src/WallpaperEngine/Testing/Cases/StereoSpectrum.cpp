#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "WallpaperEngine/Audio/Drivers/Recorders/PulseAudioPlaybackRecorder.h"

using namespace WallpaperEngine::Audio::Drivers::Recorders;

namespace {
struct Bands {
    float b64[64] = {};
    float b32[32] = {};
    float b16[16] = {};
};

// a quiet tone on bin 46 (64-band 23, the last band of its 32- and 16-band groups, which they keep) on one side of an interleaved stereo window, silence on the other
std::vector<uint8_t> toneOn (const size_t channel) {
    std::vector<uint8_t> frames (CAPTURE_BYTES, 128);
    for (size_t i = 0; i < WAVE_BUFFER_SIZE; i++) {
	const double s = std::sin (2.0 * M_PI * 46.0 * static_cast<double> (i) / WAVE_BUFFER_SIZE);
	frames[i * CAPTURE_CHANNELS + channel] = static_cast<uint8_t> (128 + std::lround (2.0 * s));
    }
    return frames;
}

Bands spectrum (const float* samples) {
    kiss_fftr_cfg cfg = kiss_fftr_alloc (WAVE_BUFFER_SIZE, 0, nullptr, nullptr);
    std::vector<kiss_fft_cpx> fft (WAVE_BUFFER_SIZE / 2 + 1);
    kiss_fftr (cfg, samples, fft.data ());
    free (cfg);
    Bands bands;
    reduceSpectrum (fft.data (), 1.0f, bands.b64, bands.b32, bands.b16);
    return bands;
}

struct Split {
    Bands mix, left, right;
};

Split analyse (const std::vector<uint8_t>& frames) {
    std::vector<float> mix (WAVE_BUFFER_SIZE), left (WAVE_BUFFER_SIZE), right (WAVE_BUFFER_SIZE);
    splitStereo (frames.data (), mix.data (), left.data (), right.data ());
    return { spectrum (mix.data ()), spectrum (left.data ()), spectrum (right.data ()) };
}
} // namespace

TEST_CASE ("a tone on one channel lights that side's bands and leaves the other silent", "[audio]") {
    const Split leftTone = analyse (toneOn (0));
    CHECK (leftTone.left.b64[23] > 0.5f);
    CHECK (leftTone.left.b32[11] > 0.5f);
    CHECK (leftTone.left.b16[5] > 0.5f);
    for (int band = 0; band < 64; band++) {
	CHECK (leftTone.right.b64[band] == 0.0f);
    }

    const Split rightTone = analyse (toneOn (1));
    CHECK (rightTone.right.b64[23] > 0.5f);
    for (int band = 0; band < 64; band++) {
	CHECK (rightTone.left.b64[band] == 0.0f);
    }
}

TEST_CASE ("the mixed bands read a one-sided tone at half its amplitude, as a mono capture would", "[audio]") {
    const Split split = analyse (toneOn (0));
    // a quarter of the power is 0.35 * log10 (4) lower before the band curve
    CHECK (split.mix.b64[23] > 0.0f);
    CHECK (split.mix.b64[23] < split.left.b64[23]);
}
