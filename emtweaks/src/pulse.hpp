// The pulse effect without the game: the Water Mage's ring of cells running out over the ground with a crest of drops riding just
// behind it, as its Animator preview drew it (a port of compose_water_mage_preview.py's ring models). One voxel model is built at
// the spawn for each step of the radius, each step q times the last (q about 1.18), the voxel size kept; at any moment the step
// below the radius is drawn stretched in its plane up to it, so the cells stay small as the ring grows. The fade is per step: whole
// to 47 % of the steps, then down to 0.28 at the last; the drops' crest rises and falls over the steps and thins. Nothing here
// touches Direct3D or the game, so tests/ builds it on its own (mods-gameplay/tests/emtweaks/test_pulse.cpp); it is drawn as a
// ghost is (ghost.hpp).
//
// Model frame: x and y in the ring's plane, z along its normal; the ring's cells are the bottom layer, the drops above them.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../api/emtweaks.h"
#include "ghost.hpp"
#include "swirl.hpp"

namespace pulse {

constexpr double kUnitsPerBlock = 65536.0;
constexpr double kTickMs = 20.0;
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kMaxPulses = 16;
constexpr int kMaxAcross = 1024;                 // voxels (the Water Mage's ring at 11 blocks is 263 across)
constexpr float kDefaultVoxel = 0.086f;
constexpr float kMaxVoxel = 1.0f;
constexpr double kStartVoxels = 2.5;           // the preview's first ring, voxels
constexpr double kLagVoxels = 5.0;             // how far the drops' crest rides behind the ring, voxels
constexpr double kSpeedBlocksPerTick = 0.112 * kTickMs * 0.086;   // the preview's 0.112 voxels a ms
constexpr double kStepRatio = 1.18413;         // the preview's (62 / 2.5) ^ (1 / 19): at most this between steps
constexpr double kBand = 1.2;                  // voxels each side of the ring's line
constexpr uint32_t kMaxTravel = 3000;

// The preview's water: white, foam, cyan, azure, blue, deep.
constexpr float kWater[6][3] = {{236 / 255.0f, 250 / 255.0f, 1.0f}, {186 / 255.0f, 236 / 255.0f, 1.0f}, {96 / 255.0f, 204 / 255.0f, 248 / 255.0f},
                                {58 / 255.0f, 148 / 255.0f, 238 / 255.0f}, {30 / 255.0f, 96 / 255.0f, 210 / 255.0f}, {16 / 255.0f, 52 / 255.0f, 130 / 255.0f}};
enum { kWhite = 0, kFoam, kCyan, kAzure, kBlue, kDeep };

struct Params {
    int64_t units[3] = {0, 0, 0};
    double axis[3] = {0, 0, 1};
    double r0 = 0, r1 = 0;              // voxels: the start and the end radius
    float voxel = kDefaultVoxel;        // blocks
    uint32_t travel = 0;                // ticks
    double lag = kLagVoxels;            // voxels; below 0: no drops
    float ramp[6][3] = {};
    float alpha = 1.0f;
    bool additive = false;
    uint32_t seed = 0;
};

// One step of the radius: its model's faces, its radius (voxels), its opacity and how many layers its model has.
struct Step {
    ghost::Mesh mesh;
    double radius = 0;
    float alpha = 1.0f;
    int layers = 1;
};

// The slow part of a spawn, made away from the game's thread: all
// the steps' models and faces, 24 ms at 11 blocks, which stalled the frame of the cast. EMTweaks runs `run` on a worker thread;
// Manager::advance takes the steps once `done` is set, and until then the pulse has no faces to draw (its clock runs, so the ring is
// where the mod's hitbox is when it appears, a few frames late at most). Same as circle::Build.
struct Build {
    Params p;
    std::vector<Step> steps;
    std::string why;        // when !ok
    bool ok = false;
    std::atomic<bool> done{false};
    void run();
};

struct Pulse {
    uint32_t id = 0;
    Params p;
    std::vector<Step> steps;
    double age = 0;   // ticks
    std::shared_ptr<Build> build;   // its steps, while they are being made
    bool failed = false;            // the build said no: the pulse is dropped at the next advance
};

inline float clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }

// The preview's hash h(x, y, z, k): a fixed pseudo-random number 0..1. Python's integers do not wrap, but only the low 32 bits of
// each product reach the result, so 32-bit arithmetic gives the same numbers (negative coordinates included).
inline double hash4(int x, int y, int z, uint32_t k) {
    uint32_t n = (uint32_t(x) * 73856093u) ^ (uint32_t(y) * 19349663u) ^ (uint32_t(z) * 83492791u) ^ (k * 2654435761u);
    n = (n ^ (n >> 13)) * 1274126177u;
    return double((n ^ (n >> 16)) & 0xFFFFu) / 65535.0;
}

// How many steps from r0 to r1 (voxels), so that no step is more than kStepRatio times the last; at least 2.
inline int step_count(double r0, double r1) {
    return std::max(2, int(std::ceil(std::log(r1 / r0) / std::log(kStepRatio) - 1e-9)) + 1);
}
inline double step_radius(double r0, double r1, int n, int k) { return r0 * std::pow(r1 / r0, double(k) / double(n - 1)); }
inline int across_of(double r) { return 2 * int(std::ceil(r + 2.5)) + 1; }

// The opacity of step k of n: whole to 47 % of the steps, then down to 0.28 (the preview's 1 to step 9 of 19, then 0.72 less by 19).
inline float step_alpha(int k, int n) {
    const double u = double(k) / double(n - 1), from = 9.0 / 19.0;
    return u <= from ? 1.0f : float(1.0 - 0.72 * (u - from) / (1.0 - from));
}

inline bool make_params(const EmPulseDef* d, Params* p, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmPulseDef, seed) + sizeof(uint32_t);
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    std::vector<float> f = {d->axis[0], d->axis[1], d->axis[2], d->radius, d->radius_start, d->voxel_size, d->lag, d->alpha};
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) f.push_back(d->ramp[i][c]);
    for (float v : f)
        if (!std::isfinite(v)) {
            *why = "a field is not a number";
            return false;
        }
    const float voxel = d->voxel_size == 0.0f ? kDefaultVoxel : d->voxel_size;
    if (!(voxel > 0.0f) || voxel > kMaxVoxel) {
        *why = "voxel_size is not above 0 and at most 1";
        return false;
    }
    if (d->radius_start < 0.0f) {
        *why = "radius_start is below 0";
        return false;
    }
    Params q;
    q.voxel = voxel;
    q.r0 = d->radius_start == 0.0f ? kStartVoxels : double(d->radius_start) / voxel;
    q.r1 = double(d->radius) / voxel;
    if (!(q.r1 > q.r0) || q.r0 <= 0.0) {
        *why = "radius is not above radius_start";
        return false;
    }
    const int across = across_of(q.r1);
    if (across > kMaxAcross) {
        *why = "the pulse is " + std::to_string(across) + " voxels across, more than " + std::to_string(kMaxAcross) +
                ": give a larger voxel_size or a smaller radius";
        return false;
    }
    if (d->travel_ticks > kMaxTravel) {
        *why = "travel_ticks is above 3000";
        return false;
    }
    for (int i = 0; i < 3; ++i) q.units[i] = d->pos[i];
    swirl::unit_or_up(d->axis, q.axis);
    const double blocks = double(d->radius) - (d->radius_start == 0.0f ? kStartVoxels * voxel : double(d->radius_start));
    q.travel = d->travel_ticks ? d->travel_ticks : std::max(1u, uint32_t(std::lround(blocks / kSpeedBlocksPerTick)));
    q.lag = d->lag == 0.0f ? kLagVoxels : d->lag < 0.0f ? -1.0 : double(d->lag) / voxel;
    bool any = false;
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) any = any || d->ramp[i][c] != 0.0f;
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) q.ramp[i][c] = any ? clamp01(d->ramp[i][c]) : kWater[i][c];
    q.alpha = d->alpha == 0.0f ? 1.0f : clamp01(d->alpha);
    q.additive = d->additive != 0;
    q.seed = d->seed;
    *p = std::move(q);
    return true;
}

namespace detail {
inline void put(ghost::Model& m, int x, int y, int z, const float c[3]) {
    if (x < 0 || y < 0 || z < 0 || x >= m.size[0] || y >= m.size[1] || z >= m.size[2]) return;
    uint8_t* v = m.rgb.data() + 3 * (size_t(x) + size_t(m.size[0]) * (size_t(y) + size_t(m.size[1]) * size_t(z)));
    for (int i = 0; i < 3; ++i) v[i] = uint8_t(std::lround(clamp01(c[i]) * 255.0f));
    if (!v[0] && !v[1] && !v[2]) v[0] = v[1] = v[2] = 1;
}
}  // namespace detail

// The model of step k of n (radius r voxels): the ring's band of cells on layer 0 (white and foam on its outer edge, cyan on its
// line, azure inside, a white sparkle here and there) and, when the ring is far enough out, the crest of drops `lag` behind it.
inline void build_step(const Params& p, int k, int n, ghost::Model* out) {
    const double r = step_radius(p.r0, p.r1, n, k), u = double(k) / double(n - 1);
    const int size = across_of(r), c = size / 2;
    const uint32_t kk = uint32_t(k) + p.seed * 977u;
    // the drops first, to know the model's height
    struct Drop {
        int x, y, z, col;
        bool tail;
    };
    std::vector<Drop> drops;
    const double rw = r - p.lag;
    if (p.lag >= 0.0 && rw > 2.0) {
        const double crest = 1.5 + 3.5 * std::sin(kPi * std::pow(u, 0.7));
        const double density = 0.30 - 0.16 * u;
        const int count = int(2.0 * kPi * rw * 4.0 * density);
        static const int kColours[10] = {kCyan, kCyan, kCyan, kAzure, kAzure, kAzure, kFoam, kFoam, kBlue, kBlue};
        for (int i = 0; i < count; ++i) {
            const double a = 2.0 * kPi * hash4(i, 1, 0, kk + 1000u);
            const double dd = rw + 4.0 * hash4(i, 2, 0, kk + 1000u) - 2.0;
            const double prof = std::max(0.0, 1.0 - std::pow((dd - rw) / 2.0, 2));
            const int z = int(std::lround(crest * prof * (0.45 + 0.55 * hash4(i, 3, 0, kk + 1000u))));
            const int col = kColours[std::min(9, int(10.0 * hash4(i, 4, 0, kk + 1000u)))];
            drops.push_back(Drop{c + int(std::lround(dd * std::cos(a))), c + int(std::lround(dd * std::sin(a))), z, col,
                                 hash4(i, 5, 0, kk + 1000u) < 0.3});
        }
    }
    int layers = 1;
    for (const Drop& d : drops) layers = std::max(layers, d.z + (d.tail ? 2 : 1));
    ghost::Model m;
    m.size[0] = m.size[1] = size;
    m.size[2] = layers;
    m.rgb.assign(size_t(size) * size * layers * 3, 0);
    // Only the cells within kBand of the ring's line are tested: for each row, the columns whose distance from the middle can be
    // between r - kBand and r + kBand (a cell more of margin each side), not all size * size of them (the hypot of each was most of
    // the build). The cells tested are judged exactly as before.
    for (int y = 0; y < size; ++y) {
        const double dy = double(y - c);
        const double outer = r + kBand + 1.0, inner = r - kBand - 1.0;
        const double hi_d = outer * outer > dy * dy ? std::sqrt(outer * outer - dy * dy) : -1.0;
        if (hi_d < 0.0) continue;
        const double lo_d = inner > 0.0 && inner * inner > dy * dy ? std::sqrt(inner * inner - dy * dy) : 0.0;
        const int hi = int(std::ceil(hi_d)), lo = int(std::floor(lo_d));
        for (int dx = -hi; dx <= hi; ++dx) {
            if (dx > -lo && dx < lo) {
                dx = lo - 1;   // across the hole: the loop's step lands on lo
                continue;
            }
            const int x = c + dx;
            if (x < 0 || x >= size) continue;
            const double dxc = double(x - c);
            const double e = std::sqrt(dxc * dxc + dy * dy) - r;   // not hypot: the same distance (whole numbers squared are exact), 10 times faster
            if (std::fabs(e) > kBand) continue;
            int col = e > 0.45 ? (hash4(x, y, 0, kk) > 0.45 ? kWhite : kFoam) : e > -0.45 ? kCyan : kAzure;
            if (hash4(x, y, 5, kk) > 0.94) col = kWhite;
            detail::put(m, x, y, 0, p.ramp[col]);
        }
    }
    for (const Drop& d : drops) {
        detail::put(m, d.x, d.y, d.z, p.ramp[d.col]);
        if (d.tail) detail::put(m, d.x, d.y, d.z + 1, p.ramp[kFoam]);
    }
    *out = std::move(m);
}

// Builds every step's model and faces. False, with the reason, when a model has too many faces.
inline bool make_steps(const Params& p, std::vector<Step>* out, std::string* why, bool open = true) {
    const int n = step_count(p.r0, p.r1);
    std::vector<Step> steps(static_cast<size_t>(n));
    for (int k = 0; k < n; ++k) {
        ghost::Model m;
        build_step(p, k, n, &m);
        steps[size_t(k)].radius = step_radius(p.r0, p.r1, n, k);
        steps[size_t(k)].alpha = step_alpha(k, n);
        steps[size_t(k)].layers = m.size[2];
        // A flat band with a sprinkle of drops: no closed hollow to fill, so the outside-fill is skipped (it was most of the time).
        if (!ghost::build_mesh(m, &steps[size_t(k)].mesh, why, open)) return false;
    }
    *out = std::move(steps);
    return true;
}

inline void Build::run() {
    ok = make_steps(p, &steps, &why);
    done.store(true, std::memory_order_release);
}

// The radius at `age` ticks, voxels; it holds at the end.
inline double radius_at(const Params& p, double age) {
    const double f = std::min(std::max(age / double(p.travel), 0.0), 1.0);
    return p.r0 + (p.r1 - p.r0) * f;
}

// Which step is drawn at radius r (voxels) of n steps, and how much it is stretched in its plane to reach r.
inline int step_at(const Params& p, int n, double r, double* stretch) {
    int k = int(std::floor(std::log(r / p.r0) / std::log(p.r1 / p.r0) * double(n - 1) + 1e-9));
    k = std::min(std::max(k, 0), n - 1);
    *stretch = r / step_radius(p.r0, p.r1, n, k);
    return k;
}

inline bool alive_at(const Params& p, double age) { return age < double(p.travel); }

class Manager {
public:
    // The new id (1 or more), or 0 when kMaxPulses are alive. With `build`, the steps come from it once it is done (advance).
    uint32_t spawn(Params&& p, std::vector<Step>&& steps, std::shared_ptr<Build> build = nullptr) {
        if (pulses_.size() >= kMaxPulses) return 0;
        Pulse s;
        s.id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        s.p = std::move(p);
        s.steps = std::move(steps);
        s.build = std::move(build);
        pulses_.push_back(std::move(s));
        return pulses_.back().id;
    }
    // The reasons of the builds that failed since the last call (their pulses were dropped).
    std::vector<std::string> take_failures() {
        std::vector<std::string> out;
        out.swap(failures_);
        return out;
    }
    // The radius now, blocks, or -1 when it is not alive.
    float radius(uint32_t id) const {
        for (const auto& s : pulses_)
            if (s.id == id) return float(radius_at(s.p, s.age) * s.p.voxel);
        return -1.0f;
    }
    bool cancel(uint32_t id) {
        for (size_t i = 0; i < pulses_.size(); ++i)
            if (pulses_[i].id == id) {
                pulses_.erase(pulses_.begin() + i);
                return true;
            }
        return false;
    }
    // Ages every pulse by `ms`, takes the steps of the builds that are done, and drops the pulses that are over or whose build failed.
    void advance(double ms) {
        for (auto& s : pulses_) {
            s.age += ms / kTickMs;
            if (s.build && s.build->done.load(std::memory_order_acquire)) {
                if (s.build->ok) {
                    s.steps = std::move(s.build->steps);
                } else {
                    failures_.push_back(s.build->why);
                    s.failed = true;
                }
                s.build.reset();
            }
        }
        pulses_.erase(std::remove_if(pulses_.begin(), pulses_.end(), [](const Pulse& s) { return s.failed || !alive_at(s.p, s.age); }),
                      pulses_.end());
    }
    void clear() { pulses_.clear(); }
    size_t size() const { return pulses_.size(); }
    bool empty() const { return pulses_.empty(); }
    const std::vector<Pulse>& pulses() const { return pulses_; }

private:
    std::vector<Pulse> pulses_;
    std::vector<std::string> failures_;
    uint32_t next_id_ = 1;
};

}  // namespace pulse
