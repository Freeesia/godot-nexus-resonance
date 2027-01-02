#ifndef RESONANCE_BAND_EQ_H
#define RESONANCE_BAND_EQ_H

#include <array>
#include <cstdint>

namespace resonance {

/// Octave bands 125 Hz to 16 kHz as a cascade of a low shelf, six peaking filters and a high shelf (Fyvem-Change:
/// speech-directivity).
constexpr int kEqBands = 8;
using BandDecibels = std::array<float, kEqBands>;

/// Filter gains of a voice's direct and indirect cascades. Trivially copyable for LatestValueSlot.
struct BandGains {
    BandDecibels direct{};
    BandDecibels indirect{};
    /// Bumped on every change, so a consumer can tell a new value from the one it holds.
    uint32_t serial = 0;
};

/// Main thread. Moves gains (filter gains in dB) towards the ones whose cascade meets target_db (dB at the octave centres)
/// at the centres. The interaction of neighbouring filters is solved by re-linearising around the current gains (Valimaki
/// and Liski 2017): four times from rest when gains are all 0 dB, otherwise once, as a target that moves a little from
/// the last solved one is met by one step from the last gains.
void solve_band_filters(const BandDecibels& target_db, float mix_rate, BandDecibels& gains);

/// Audio-thread cascade over up to kMaxChannels channels. Filter gains start at the first target and then move to the
/// target with a 50 ms time constant. No allocation.
class BandEq {
  public:
    static constexpr int kMaxChannels = 16;

    /// The next block takes its target at once, as the first block of a voice does (Fyvem-Change: band-eq-start).
    void restart();

    void process(float* const* channels, int channel_count, int frames, const BandDecibels& target_db, float mix_rate);

    /// Runs two cascades on two channels each. Same output as two process calls; the four channels are filtered together.
    static void process_stereo_pair(BandEq& first, float* const* first_channels, const BandDecibels& first_db, BandEq& second,
                                    float* const* second_channels, const BandDecibels& second_db, int frames, float mix_rate);

  private:
    /// Channels filtered together in one SIMD register.
    static constexpr int kLanes = 4;
    struct Lane {
        BandEq* eq;
        int channel;
        float* samples;
    };
    static void filter_lanes(const Lane* lanes, int lane_count, int frames);
    /// Moves the filter gains by one block. Returns false when the cascade has nothing to do.
    bool advance(int frames, const BandDecibels& target_db, float mix_rate);

    struct Section {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    };

    BandDecibels current_db_{};
    std::array<Section, kEqBands> sections_{};
    /// Transposed direct form II memory, [channel][band][z1, z2].
    std::array<std::array<std::array<float, 2>, kEqBands>, kMaxChannels> state_{};
    /// True until the first block (Fyvem-Change: band-eq-start).
    bool starting_ = true;
    /// True while state_ may hold memory, so an unused cascade does not clear it every block.
    bool filtering_ = false;
};

} // namespace resonance

#endif // RESONANCE_BAND_EQ_H
