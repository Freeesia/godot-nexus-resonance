#include "resonance_band_eq.h"

#include <algorithm>
#include <cmath>

#if defined(_M_X64) || defined(__SSE2__)
#define RESONANCE_BAND_EQ_SSE
#include <emmintrin.h>
#endif

namespace resonance {

namespace {
constexpr double kPi = 3.141592653589793;
constexpr double kCentres[kEqBands] = {125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
/// Shelf corners halfway (in octaves) between the outer bands and their neighbours.
constexpr double kLowShelfCorner = 176.7766952966369;
constexpr double kHighShelfCorner = 11313.708498984761;
/// Gain used for a filter whose last solution is near 0 dB, where its response no longer tells its shape.
constexpr double kPrototypeDb = 17.0;
constexpr int kSolveIterationsFromRest = 4;

struct Coefficients {
    double b0, b1, b2, a1, a2;
};

// Low and high shelf: RBJ Audio EQ Cookbook, slope 1. Peaking: Orfanidis's design with the band-edge gain G^0.3 and
// bandwidth 1.5 times the centre, as in the accurate cascade graphic equalizer (Valimaki and Liski 2017).
Coefficients design(int band, double db, double rate) {
    if (db == 0.0)
        return {1.0, 0.0, 0.0, 0.0, 0.0};
    if (band == 0 || band == kEqBands - 1) {
        const double a = std::pow(10.0, db / 40.0);
        const double w = 2.0 * kPi * (band == 0 ? kLowShelfCorner : kHighShelfCorner) / rate;
        const double cw = std::cos(w);
        const double sa = std::sqrt(2.0 * a) * std::sin(w);
        const double sign = band == 0 ? 1.0 : -1.0;
        const double b0 = a * ((a + 1.0) - sign * (a - 1.0) * cw + sa);
        const double b1 = sign * 2.0 * a * ((a - 1.0) - sign * (a + 1.0) * cw);
        const double b2 = a * ((a + 1.0) - sign * (a - 1.0) * cw - sa);
        const double a0 = (a + 1.0) + sign * (a - 1.0) * cw + sa;
        const double a1 = -sign * 2.0 * ((a - 1.0) + sign * (a + 1.0) * cw);
        const double a2 = (a + 1.0) + sign * (a - 1.0) * cw - sa;
        return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
    }
    const double g = std::pow(10.0, db / 20.0);
    const double gb = std::pow(g, 0.3);
    const double wc = 2.0 * kPi * kCentres[band] / rate;
    const double beta = std::tan(0.75 * wc) * std::sqrt(std::abs(gb * gb - 1.0) / std::abs(g * g - gb * gb));
    const double cw = std::cos(wc);
    const double n = 1.0 + beta;
    return {(1.0 + g * beta) / n, -2.0 * cw / n, (1.0 - g * beta) / n, -2.0 * cw / n, (1.0 - beta) / n};
}

double response_db(const Coefficients& c, double cos_w, double cos_2w) {
    const double num = c.b0 * c.b0 + c.b1 * c.b1 + c.b2 * c.b2 + 2.0 * (c.b0 * c.b1 + c.b1 * c.b2) * cos_w +
                       2.0 * c.b0 * c.b2 * cos_2w;
    const double den = 1.0 + c.a1 * c.a1 + c.a2 * c.a2 + 2.0 * (c.a1 + c.a1 * c.a2) * cos_w + 2.0 * c.a2 * cos_2w;
    return 10.0 * std::log10(num / den);
}

// Gaussian elimination with partial pivoting; m is overwritten.
void solve_in_place(double (&m)[kEqBands][kEqBands], double (&x)[kEqBands]) {
    for (int i = 0; i < kEqBands; ++i) {
        int pivot = i;
        for (int r = i + 1; r < kEqBands; ++r) {
            if (std::abs(m[r][i]) > std::abs(m[pivot][i]))
                pivot = r;
        }
        std::swap(m[i], m[pivot]);
        std::swap(x[i], x[pivot]);
        for (int r = i + 1; r < kEqBands; ++r) {
            const double f = m[r][i] / m[i][i];
            for (int c = i; c < kEqBands; ++c)
                m[r][c] -= f * m[i][c];
            x[r] -= f * x[i];
        }
    }
    for (int i = kEqBands - 1; i >= 0; --i) {
        for (int c = i + 1; c < kEqBands; ++c)
            x[i] -= m[i][c] * x[c];
        x[i] /= m[i][i];
    }
}
} // namespace

void solve_band_filters(const BandDecibels& target_db, float mix_rate, BandDecibels& gains_db) {
    const auto is_zero = [](float v) { return v == 0.0f; };
    if (std::all_of(target_db.begin(), target_db.end(), is_zero)) {
        gains_db = {};
        return;
    }
    const bool from_rest = std::all_of(gains_db.begin(), gains_db.end(), is_zero);
    const double rate = mix_rate;
    double cos_w[kEqBands];
    double cos_2w[kEqBands];
    for (int k = 0; k < kEqBands; ++k) {
        const double w = 2.0 * kPi * kCentres[k] / rate;
        cos_w[k] = std::cos(w);
        cos_2w[k] = std::cos(2.0 * w);
    }
    double gains[kEqBands];
    for (int m = 0; m < kEqBands; ++m)
        gains[m] = from_rest ? kPrototypeDb : gains_db[m];
    const int iterations = from_rest ? kSolveIterationsFromRest : 1;
    for (int iteration = 0; iteration < iterations; ++iteration) {
        double interaction[kEqBands][kEqBands];
        for (int m = 0; m < kEqBands; ++m) {
            const double g = std::abs(gains[m]) < 0.1 ? kPrototypeDb : gains[m];
            const Coefficients c = design(m, g, rate);
            for (int k = 0; k < kEqBands; ++k)
                interaction[k][m] = response_db(c, cos_w[k], cos_2w[k]) / g;
        }
        for (int k = 0; k < kEqBands; ++k)
            gains[k] = target_db[k];
        solve_in_place(interaction, gains);
    }
    for (int m = 0; m < kEqBands; ++m)
        gains_db[m] = static_cast<float>(gains[m]);
}

void BandEq::restart() {
    starting_ = true;
    state_ = {};
}

bool BandEq::advance(int frames, const BandDecibels& target_db, float mix_rate) {
    const float alpha = starting_ ? 1.0f : 1.0f - std::exp(-static_cast<float>(frames) / (mix_rate * 0.05f));
    starting_ = false;
    bool active = false;
    for (int m = 0; m < kEqBands; ++m) {
        const float diff = target_db[m] - current_db_[m];
        if (diff == 0.0f) {
            active |= current_db_[m] != 0.0f;
            continue;
        }
        current_db_[m] = std::abs(diff) < 0.01f ? target_db[m] : current_db_[m] + diff * alpha;
        const Coefficients c = design(m, current_db_[m], mix_rate);
        sections_[m] = {static_cast<float>(c.b0), static_cast<float>(c.b1), static_cast<float>(c.b2),
                        static_cast<float>(c.a1), static_cast<float>(c.a2)};
        active |= current_db_[m] != 0.0f;
    }
    // A cascade that came back to 0 dB starts again from rest, so its old memory cannot click later.
    if (!active && filtering_)
        state_ = {};
    filtering_ = active;
    return active;
}

void BandEq::filter_lanes(const Lane* lanes, int lane_count, int frames) {
    // Unused lanes keep zero coefficients and stay silent.
    alignas(16) float b0[kEqBands][kLanes] = {}, b1[kEqBands][kLanes] = {}, b2[kEqBands][kLanes] = {}, a1[kEqBands][kLanes] = {},
                      a2[kEqBands][kLanes] = {}, z1[kEqBands][kLanes] = {}, z2[kEqBands][kLanes] = {};
    for (int l = 0; l < lane_count; ++l) {
        const BandEq& eq = *lanes[l].eq;
        for (int m = 0; m < kEqBands; ++m) {
            const Section& s = eq.sections_[m];
            b0[m][l] = s.b0;
            b1[m][l] = s.b1;
            b2[m][l] = s.b2;
            a1[m][l] = s.a1;
            a2[m][l] = s.a2;
            z1[m][l] = eq.state_[lanes[l].channel][m][0];
            z2[m][l] = eq.state_[lanes[l].channel][m][1];
        }
    }
    // Sample-outer, band-inner: the eight recurrences are independent, so the CPU overlaps them.
    alignas(16) float v[kLanes] = {};
    for (int i = 0; i < frames; ++i) {
        for (int l = 0; l < lane_count; ++l)
            v[l] = lanes[l].samples[i];
#ifdef RESONANCE_BAND_EQ_SSE
        __m128 x = _mm_load_ps(v);
        for (int m = 0; m < kEqBands; ++m) {
            const __m128 out = _mm_add_ps(_mm_mul_ps(_mm_load_ps(b0[m]), x), _mm_load_ps(z1[m]));
            _mm_store_ps(z1[m], _mm_add_ps(_mm_sub_ps(_mm_mul_ps(_mm_load_ps(b1[m]), x), _mm_mul_ps(_mm_load_ps(a1[m]), out)),
                                           _mm_load_ps(z2[m])));
            _mm_store_ps(z2[m], _mm_sub_ps(_mm_mul_ps(_mm_load_ps(b2[m]), x), _mm_mul_ps(_mm_load_ps(a2[m]), out)));
            x = out;
        }
        _mm_store_ps(v, x);
#else
        for (int m = 0; m < kEqBands; ++m) {
            for (int l = 0; l < kLanes; ++l) {
                const float out = b0[m][l] * v[l] + z1[m][l];
                z1[m][l] = b1[m][l] * v[l] - a1[m][l] * out + z2[m][l];
                z2[m][l] = b2[m][l] * v[l] - a2[m][l] * out;
                v[l] = out;
            }
        }
#endif
        for (int l = 0; l < lane_count; ++l)
            lanes[l].samples[i] = v[l];
    }
    // Silence would decay the memory into denormals, which are slow to compute.
    const auto flushed = [](float value) { return std::abs(value) < 1.0e-15f ? 0.0f : value; };
    for (int l = 0; l < lane_count; ++l) {
        auto& z = lanes[l].eq->state_[lanes[l].channel];
        for (int m = 0; m < kEqBands; ++m)
            z[m] = {flushed(z1[m][l]), flushed(z2[m][l])};
    }
}

void BandEq::process(float* const* channels, int channel_count, int frames, const BandDecibels& target_db,
                     float mix_rate) {
    if (frames <= 0 || !advance(frames, target_db, mix_rate))
        return;
    Lane lanes[kLanes];
    int count = 0;
    for (int ch = 0; ch < std::min(channel_count, kMaxChannels); ++ch) {
        if (!channels[ch])
            continue;
        lanes[count++] = {this, ch, channels[ch]};
        if (count == kLanes) {
            filter_lanes(lanes, count, frames);
            count = 0;
        }
    }
    if (count > 0)
        filter_lanes(lanes, count, frames);
}

void BandEq::process_stereo_pair(BandEq& first, float* const* first_channels, const BandDecibels& first_db, BandEq& second,
                                 float* const* second_channels, const BandDecibels& second_db, int frames, float mix_rate) {
    if (frames <= 0)
        return;
    Lane lanes[kLanes];
    int count = 0;
    if (first.advance(frames, first_db, mix_rate)) {
        lanes[count++] = {&first, 0, first_channels[0]};
        lanes[count++] = {&first, 1, first_channels[1]};
    }
    if (second.advance(frames, second_db, mix_rate)) {
        lanes[count++] = {&second, 0, second_channels[0]};
        lanes[count++] = {&second, 1, second_channels[1]};
    }
    if (count > 0)
        filter_lanes(lanes, count, frames);
}

} // namespace resonance
