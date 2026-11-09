// The swirl effect without the game: a ring of fiery points, each with a tail of sparks, built as one voxel model at the spawn and
// turned round its axis, so it looks as the Fire Mage's Animator preview drew it (its stand-in models, ported from the preview's
// generator). Two looks:
//   embers   points of 2 x 2 x 2 voxels in alternating colours, riding a wave two voxels up and down, each with three sparks behind it
//            (the embers round a caster's raised hands)
//   sparks   points of 3 x 3 x 3 voxels, white at the core, each with an unbroken trail of sparks over tail_degrees behind it that
//            thins, cools and breaks up (the points that come down onto a magic circle)
// The model is built for the radius asked with the voxel size kept, so a larger ring has more voxels, not larger ones. Its way is a
// path of keys (the height along the axis and the spin); it can grow in and shrink out. With a tilt each tail rises along the axis
// as it goes back from its point, so the points lean down as they turn (a helix: points diving onto the ground). Nothing here touches Direct3D or the game,
// so tests/ builds it on its own (mods-gameplay/tests/emtweaks/test_swirl.cpp); it is drawn as a ghost is (ghost.hpp).
//
// Model frame: x and y in the ring's plane, z along the axis; the middle of the box is the ring's centre.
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

namespace swirl {

constexpr double kUnitsPerBlock = 65536.0;   // the game's world units
constexpr double kTickMs = 20.0;             // a tick is one World step of the game
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kMaxSwirls = 32;
constexpr uint32_t kMaxPoints = 16, kDefaultEmbers = 8, kDefaultSparks = 2;
constexpr int kMaxAcross = 256;              // voxels: the model format's own bound
constexpr float kDefaultVoxel = 0.086f;      // blocks: the player model's voxel, the preview's
constexpr float kMaxVoxel = 1.0f, kMaxRadius = 64.0f, kMaxHeight = 256.0f, kMaxSpin = 3600.0f, kMaxScale = 8.0f;
constexpr float kDefaultEmberTail = 33.0f, kDefaultSparkTail = 75.0f, kMaxTail = 180.0f, kMaxTilt = 80.0f;
constexpr uint32_t kMaxTicks = 360000;       // 2 hours
constexpr int kEmberWave = 2;                // voxels: how far an ember rides up and down round the ring

// The preview's fire, hot to cold: the core, yellow, amber, orange, red, dark red.
constexpr float kFireRamp[6][3] = {{1.0f, 0.973f, 0.824f}, {1.0f, 0.886f, 0.361f}, {1.0f, 0.659f, 0.157f},
                                   {0.961f, 0.439f, 0.086f}, {0.804f, 0.125f, 0.071f}, {0.471f, 0.055f, 0.031f}};

enum Ease : uint32_t { kSmooth = 0, kLinear = 1, kIn = 2, kOut = 3 };

// One key of the way: from the key before it the height goes to this key's by `ease`, the spin straight (so the turn it has made is
// exact). Before the first key and after the last the way holds still.
struct Key {
    double tick = 0;      // from the spawn
    double height = 0;    // blocks along the axis from the centre
    double spin = 0;      // degrees a second, counter-clockwise seen from the axis's tip when positive
    uint32_t ease = kSmooth;
};

// A definition checked and converted.
struct Params {
    int64_t units[3] = {0, 0, 0};       // the centre, world units
    double axis[3] = {0, 0, 1};         // unit
    uint32_t style = EM_SWIRL_EMBERS;
    uint32_t points = kDefaultEmbers;
    float radius = 0.7f;                // blocks
    float voxel = kDefaultVoxel;        // blocks
    float ramp[6][3] = {};
    float tail_degrees = kDefaultEmberTail;
    float tilt = 0.0f;                  // degrees: the tails' slope along the axis, positive up behind the points
    uint32_t seed = 0;
    std::vector<Key> keys;              // 1 or more, by tick; the first at tick 0
    bool additive = false, grow = false;
    float alpha = 1.0f, scale = 1.0f;
    uint32_t fade_in_ticks = 0, life_ticks = 0, fade_out_ticks = 0;
    uint32_t erode_from = 0, erode_ticks = 0;   // sparks only: from this tick the points go and their tails are eaten from the head end
                                                // over erode_ticks (0: not); the swirl should end at the last of them
};

// The slow part of a spawn, the model and its faces, made away from the game's thread (as pulse::Build does); Manager::advance takes them once `done` is set.
struct Build {
    Params p;
    ghost::Mesh mesh;
    int layers = 1;
    std::string why;        // when !ok
    bool ok = false;
    std::atomic<bool> done{false};
    void run();
};

struct Swirl {
    uint32_t id = 0;
    Params p;
    ghost::Mesh mesh;
    int layers = 1;
    double age = 0;   // ticks
    std::shared_ptr<Build> build;   // its model's faces, while they are being made
    bool failed = false;            // the build said no: the swirl is dropped at the next advance
};

inline bool finite(float v) { return std::isfinite(v); }
inline float clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }
inline double clampd(double v, double lo, double hi) { return std::min(std::max(v, lo), hi); }
inline double seconds(double ticks) { return ticks * kTickMs / 1000.0; }

// A fixed pseudo-random number 0..1, the same for the same seed on every client. In 64 bits it is the preview's own: Python's
// integers do not wrap, but only the low 32 bits of the product reach the 16 kept, so seed 0 breaks the trails as the preview did.
inline double hash01(uint32_t x, uint32_t y, uint32_t seed) {
    uint64_t n = (uint64_t(x) * 73856093u) ^ (uint64_t(y) * 19349663u) ^ (uint64_t(seed) * 83492791u);
    n = (n ^ (n >> 13)) * 1274126177u;
    n ^= n >> 16;
    return double(n & 0xFFFFu) / 65535.0;
}

// A unit vector from `v`, or up when it is zero (or not a number).
inline void unit_or_up(const float v[3], double out[3]) {
    const double x = v[0], y = v[1], z = v[2], n = std::sqrt(x * x + y * y + z * z);
    if (!(n > 1e-9) || !std::isfinite(n)) {
        out[0] = out[1] = 0;
        out[2] = 1;
        return;
    }
    out[0] = x / n;
    out[1] = y / n;
    out[2] = z / n;
}

// Two unit vectors square to the axis, e1 x e2 = axis: for the axis up they are east and north; for the axis down, east and south
// (the model turned upside down about x).
inline void basis(const double a[3], double e1[3], double e2[3]) {
    const double ref[3] = {std::fabs(a[0]) > 0.9 ? 0.0 : 1.0, std::fabs(a[0]) > 0.9 ? 1.0 : 0.0, 0.0};
    const double d = ref[0] * a[0] + ref[1] * a[1] + ref[2] * a[2];
    double u[3] = {ref[0] - a[0] * d, ref[1] - a[1] * d, ref[2] - a[2] * d};
    const double n = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    for (double& c : u) c /= n;
    for (int i = 0; i < 3; ++i) e1[i] = u[i];
    e2[0] = a[1] * u[2] - a[2] * u[1];
    e2[1] = a[2] * u[0] - a[0] * u[2];
    e2[2] = a[0] * u[1] - a[1] * u[0];
}

// How many voxels across the model is for a ring of `rv` voxels: the points and one empty voxel round them, odd.
inline int across_of(double rv) { return 2 * (int(std::ceil(rv - 1e-4)) + 3) + 1; }   // (n voxels of a float radius may be n + 1e-6)
inline int base_layers(uint32_t style) { return style == EM_SWIRL_SPARKS ? 3 : 2 * kEmberWave + 3; }

// How many voxels a tail climbs (or drops) at its far end for the tilt; the model gets as many more layers above and below, so
// its points stay in the middle of the box.
inline int tilt_layers(double rv, float tail_degrees, float tilt) {
    if (tilt == 0.0f) return 0;
    const double reach = rv * double(tail_degrees) * kPi / 180.0;   // voxels along the ring to the tail's end
    return int(std::ceil(reach * std::fabs(std::tan(double(tilt) * kPi / 180.0)) - 1e-9));
}
inline int layers_of(uint32_t style, double rv, float tail_degrees, float tilt) {
    return base_layers(style) + 2 * tilt_layers(rv, tail_degrees, tilt);
}

// Fills `p` from a definition. False, with the reason, when it is refused.
inline bool make_params(const EmSwirlDef* d, Params* p, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmSwirlDef, fade_out_ticks) + sizeof(uint32_t);   // the whole of version 1
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    std::vector<float> f = {d->axis[0], d->axis[1], d->axis[2], d->radius,       d->voxel_size, d->height,
                            d->height_end, d->spin, d->spin_end, d->tail_degrees, d->alpha,     d->scale};
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) f.push_back(d->ramp[i][c]);
    for (float v : f)
        if (!finite(v)) {
            *why = "a field is not a number";
            return false;
        }
    if (d->style > EM_SWIRL_SPARKS) {
        *why = "style is not EM_SWIRL_EMBERS or EM_SWIRL_SPARKS";
        return false;
    }
    if (d->points > kMaxPoints) {
        *why = "points is above " + std::to_string(kMaxPoints);
        return false;
    }
    const float voxel = d->voxel_size == 0.0f ? kDefaultVoxel : d->voxel_size;
    if (!(voxel > 0.0f) || voxel > kMaxVoxel) {
        *why = "voxel_size is not above 0 and at most 1";
        return false;
    }
    if (!(d->radius > 0.0f) || d->radius > kMaxRadius) {
        *why = "radius is not above 0 and at most 64";
        return false;
    }
    const int across = across_of(double(d->radius) / double(voxel));
    if (across > kMaxAcross) {
        *why = "the swirl is " + std::to_string(across) + " voxels across, more than " + std::to_string(kMaxAcross) +
               ": give a larger voxel_size or a smaller radius";
        return false;
    }
    if (std::fabs(d->height) > kMaxHeight || std::fabs(d->height_end) > kMaxHeight) {
        *why = "height or height_end is beyond 256 blocks";
        return false;
    }
    if (std::fabs(d->spin) > kMaxSpin || std::fabs(d->spin_end) > kMaxSpin) {
        *why = "spin or spin_end is beyond 3600 degrees a second";
        return false;
    }
    if (d->tail_degrees < 0.0f || d->tail_degrees > kMaxTail || d->scale < 0.0f || d->scale > kMaxScale) {
        *why = "tail_degrees is not 0 to 180 or scale not 0 to 8";
        return false;
    }
    Params q;
    for (int i = 0; i < 3; ++i) q.units[i] = d->pos[i];
    unit_or_up(d->axis, q.axis);
    q.style = d->style;
    const bool sparks = d->style == EM_SWIRL_SPARKS;
    q.points = d->points ? d->points : sparks ? kDefaultSparks : kDefaultEmbers;
    q.radius = d->radius;
    q.voxel = voxel;
    bool any = false;
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) any = any || d->ramp[i][c] != 0.0f;
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) q.ramp[i][c] = any ? clamp01(d->ramp[i][c]) : kFireRamp[i][c];
    q.tail_degrees = d->tail_degrees > 0.0f ? d->tail_degrees : sparks ? kDefaultSparkTail : kDefaultEmberTail;
    q.seed = d->seed;
    if (d->size >= offsetof(EmSwirlDef, tilt_degrees) + sizeof(float)) {   // added after version 1's first release
        if (!finite(d->tilt_degrees) || std::fabs(d->tilt_degrees) > kMaxTilt) {
            *why = "tilt_degrees is not -80 to 80";
            return false;
        }
        q.tilt = d->tilt_degrees;
    }
    const int layers = layers_of(q.style, double(q.radius) / double(q.voxel), q.tail_degrees, q.tilt);
    if (layers > kMaxAcross) {
        *why = "the tilt makes the swirl " + std::to_string(layers) + " voxels high, more than 256: give a smaller tilt or radius";
        return false;
    }
    const uint32_t travel = std::min(d->travel_ticks, kMaxTicks);
    q.keys.push_back(Key{0, d->height, d->spin, kSmooth});
    if (travel) q.keys.push_back(Key{double(travel), d->height_end, d->spin_end, d->ease <= kOut ? d->ease : kSmooth});
    q.additive = d->additive != 0;
    q.grow = d->grow != 0;
    q.alpha = d->alpha == 0.0f ? 1.0f : clamp01(d->alpha);
    q.scale = d->scale == 0.0f ? 1.0f : d->scale;
    q.fade_in_ticks = std::min(d->fade_in_ticks, kMaxTicks);
    q.life_ticks = std::min(d->life_ticks, kMaxTicks);
    q.fade_out_ticks = std::min(d->fade_out_ticks, kMaxTicks);
    *p = std::move(q);
    return true;
}

// ---- the model --------------------------------------------------------------------------------------------------------------

namespace detail {

inline void put(ghost::Model& m, int x, int y, int z, const float c[3]) {
    if (x < 0 || y < 0 || z < 0 || x >= m.size[0] || y >= m.size[1] || z >= m.size[2]) return;
    uint8_t* v = m.rgb.data() + 3 * (size_t(x) + size_t(m.size[0]) * (size_t(y) + size_t(m.size[1]) * size_t(z)));
    for (int i = 0; i < 3; ++i) v[i] = uint8_t(std::lround(clamp01(c[i]) * 255.0f));
    if (!v[0] && !v[1] && !v[2]) v[0] = v[1] = v[2] = 1;   // pure black would read as an empty voxel
}

}  // namespace detail

// The way the tails lie from their points: behind them as the ring turns, so against the spin (a ring of no spin trails as a
// clockwise one does).
inline double tail_sign(const Params& p) {
    for (const Key& k : p.keys)
        if (k.spin != 0) return k.spin < 0 ? 1.0 : -1.0;
    return 1.0;
}

// The spark tail's voxels along the ring, and the models of an eroding swirl: level 0 is whole; level e (1 up to erode_levels) has no
// points and the first (e - 1) / levels of the tail gone.
constexpr int kMaxErodeLevels = 12;
inline int tail_steps(const Params& p) {
    return std::max(3, int(std::lround(double(p.tail_degrees) * kPi / 180.0 * double(p.radius) / double(p.voxel))));
}
inline int erode_levels(const Params& p) {
    return p.erode_ticks && p.style == EM_SWIRL_SPARKS ? std::min(tail_steps(p), kMaxErodeLevels) : 0;
}
// The level at `age` ticks: 0 before it starts.
inline int erode_level(const Params& p, double age) {
    const int n = erode_levels(p);
    if (!n || age < double(p.erode_from)) return 0;
    return 1 + std::min(n - 1, int(std::floor((age - double(p.erode_from)) / double(p.erode_ticks) * double(n))));
}

// Builds the ring's model (the preview's stand-ins, make_fx_models.py, for any radius and number of points), eroded to `erode`.
inline void build_model(const Params& p, ghost::Model* out, int erode = 0) {
    const double rv = double(p.radius) / double(p.voxel), sign = tail_sign(p);
    const int n = across_of(rv), c = n / 2, lift = tilt_layers(rv, p.tail_degrees, p.tilt);
    const int layers = base_layers(p.style) + 2 * lift;
    const double slope = std::tan(double(p.tilt) * kPi / 180.0);
    // how far a tail voxel `deg` degrees behind its point is lifted along the axis
    const auto rise = [&](double deg) { return int(std::lround(rv * deg * kPi / 180.0 * slope)); };
    ghost::Model m;
    m.size[0] = m.size[1] = n;
    m.size[2] = layers;
    m.rgb.assign(size_t(n) * n * layers * 3, 0);
    const auto at = [&](double a, int* x, int* y) {
        *x = c + int(std::lround(rv * std::cos(a)));
        *y = c + int(std::lround(rv * std::sin(a)));
    };
    for (uint32_t i = 0; i < p.points; ++i) {
        const double a = 2.0 * kPi * double(i) / double(p.points);
        int x0, y0;
        at(a, &x0, &y0);
        if (p.style == EM_SWIRL_EMBERS) {
            // a cube of 2 in yellow, orange, amber and red by turns, riding the wave; three sparks behind it, cooling
            static const int kCycle[4] = {1, 3, 2, 4};
            const int z0 = lift + kEmberWave + 1 + int(std::lround(kEmberWave * std::sin(2.0 * a)));
            for (int dx = 0; dx < 2; ++dx)
                for (int dy = 0; dy < 2; ++dy)
                    for (int dz = 0; dz < 2; ++dz) detail::put(m, x0 + dx, y0 + dy, z0 + dz, p.ramp[kCycle[i % 4]]);
            static const double kAt[3] = {14.0 / 33.0, 24.0 / 33.0, 1.0};
            for (int k = 0; k < 3; ++k) {
                int x, y;
                at(a + sign * p.tail_degrees * kAt[k] * kPi / 180.0, &x, &y);
                detail::put(m, x, y, z0 + (k % 2) + rise(p.tail_degrees * kAt[k]), p.ramp[3 + k]);
            }
        } else {
            // a cube of 3, white in the middle, yellow on the faces, amber on the edges; behind it one voxel a step along the ring
            if (!erode)
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dz = 0; dz <= 2; ++dz) {
                            const int edge = std::abs(dx) + std::abs(dy) + std::abs(dz - 1);
                            detail::put(m, x0 + dx, y0 + dy, lift + dz, p.ramp[edge == 0 ? 0 : edge == 1 ? 1 : 2]);
                        }
            const int steps = tail_steps(p);
            const int gone = erode ? (erode - 1) * steps / std::max(erode_levels(p), 1) : 0;   // the tail's first voxels, eaten
            for (int k = gone + 1; k <= steps; ++k) {
                const double f = double(k) / double(steps);
                if (f > 0.55 && hash01(uint32_t(k), 360u * i / p.points, p.seed) < f - 0.35) continue;   // it breaks up towards its end
                const float* col = p.ramp[f < 0.2 ? 1 : f < 0.4 ? 2 : f < 0.65 ? 3 : f < 0.85 ? 4 : 5];
                int x, y;
                at(a + sign * p.tail_degrees * f * kPi / 180.0, &x, &y);
                const int z = lift + 1 + rise(p.tail_degrees * f);
                detail::put(m, x, y, z, col);
                if (f < 0.35) detail::put(m, x, y, z + (k % 2 ? -1 : 1), col);   // thicker near the point
            }
        }
    }
    *out = std::move(m);
}

// Builds the model and its outer faces. False, with the reason, when there are too many faces.
inline bool make_mesh(const Params& p, ghost::Mesh* out, int* layers, std::string* why, int erode = 0) {
    ghost::Model m;
    build_model(p, &m, erode);
    *layers = m.size[2];
    return ghost::build_mesh(m, out, why, true);   // no hollows: the fill is skipped (it was most of the time of a big circle's spawn)
}

inline void Build::run() {
    ok = make_mesh(p, &mesh, &layers, &why);
    done.store(true, std::memory_order_release);
}

// ---- the way ----------------------------------------------------------------------------------------------------------------

inline double ease(uint32_t kind, double x) {
    x = clampd(x, 0.0, 1.0);
    switch (kind) {
    case kLinear: return x;
    case kIn: return x * x;
    case kOut: return 1.0 - (1.0 - x) * (1.0 - x);
    default: return x * x * (3.0 - 2.0 * x);
    }
}

// The height along the axis at `t` ticks.
inline double height_at(const Params& p, double t) {
    const auto& k = p.keys;
    if (t <= k.front().tick || k.size() == 1) return k.front().height;
    for (size_t i = 1; i < k.size(); ++i)
        if (t < k[i].tick) {
            const double s = ease(k[i].ease, (t - k[i - 1].tick) / std::max(k[i].tick - k[i - 1].tick, 1e-9));
            return k[i - 1].height + (k[i].height - k[i - 1].height) * s;
        }
    return k.back().height;
}

// The turn made by `t` ticks, degrees: the spin goes straight from key to key, so this is its exact sum.
inline double angle_at(const Params& p, double t) {
    const auto& k = p.keys;
    if (t <= 0) return 0;
    double a = 0;
    for (size_t i = 1; i < k.size(); ++i) {
        const double t0 = k[i - 1].tick, t1 = k[i].tick;
        if (t <= t0) return a;
        const double dt = std::min(t, t1) - t0, len = std::max(t1 - t0, 1e-9);
        a += seconds(k[i - 1].spin * dt + (k[i].spin - k[i - 1].spin) * dt * dt / (2.0 * len));
        if (t <= t1) return a;
    }
    return a + seconds(k.back().spin * (t - k.back().tick));
}

// The fades as a factor 0..1: in over fade_in_ticks (fast, then slowing), out over the last fade_out_ticks of the life (smooth).
inline double fade_part(const Params& p, double age) {
    double k = p.fade_in_ticks ? ease(kOut, age / double(p.fade_in_ticks)) : 1.0;
    if (p.life_ticks && p.fade_out_ticks) k *= ease(kSmooth, (double(p.life_ticks) - age) / double(p.fade_out_ticks));
    return k;
}

// The factor on the opacity and on the size: a swirl that grows takes the fades in its size, else in its opacity.
inline float fade_at(const Params& p, double age) { return p.grow ? 1.0f : float(fade_part(p, age)); }
inline double size_at(const Params& p, double age) { return double(p.scale) * (p.grow ? fade_part(p, age) : 1.0); }

inline bool alive_at(const Params& p, double age) { return p.life_ticks == 0 || age < double(p.life_ticks); }

// Where the model is drawn at `age`: its turn (the columns of `m` are the model's axes in the world), the blocks a voxel spans and
// the middle of its box (blocks) for a centre at `base`.
struct Placement {
    double m[3][3];
    double voxel;
    double centre[3];
};

inline void place(const Params& p, double age, const double base[3], Placement* out) {
    double e1[3], e2[3];
    basis(p.axis, e1, e2);
    const double a = angle_at(p, age) * kPi / 180.0, c = std::cos(a), s = std::sin(a), h = height_at(p, age);
    for (int i = 0; i < 3; ++i) {
        out->m[i][0] = c * e1[i] + s * e2[i];
        out->m[i][1] = -s * e1[i] + c * e2[i];
        out->m[i][2] = p.axis[i];
        out->centre[i] = base[i] + p.axis[i] * h;
    }
    out->voxel = double(p.voxel) * size_at(p, age);
}

// ---- the swirls alive -------------------------------------------------------------------------------------------------------

class Manager {
public:
    // The new id (1 or more), or 0 when kMaxSwirls are alive. With `build`, the faces come from it once it is done (advance).
    uint32_t spawn(Params&& p, ghost::Mesh&& mesh, int layers, std::shared_ptr<Build> build = nullptr) {
        if (swirls_.size() >= kMaxSwirls) return 0;
        Swirl s;
        s.id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        s.p = std::move(p);
        s.mesh = std::move(mesh);
        s.layers = layers;
        s.build = std::move(build);
        swirls_.push_back(std::move(s));
        return swirls_.back().id;
    }
    // The reasons of the builds that failed since the last call (their swirls were dropped).
    std::vector<std::string> take_failures() {
        std::vector<std::string> out;
        out.swap(failures_);
        return out;
    }
    // A new centre, axis, size and opacity at full; NULL keeps the centre or the axis, a scale or an alpha below 0 (or not a
    // number) keeps it.
    bool set(uint32_t id, const int64_t* units, const float* axis, float scale, float alpha) {
        Swirl* s = find(id);
        if (!s) return false;
        if (units)
            for (int i = 0; i < 3; ++i) s->p.units[i] = units[i];
        if (axis) unit_or_up(axis, s->p.axis);
        if (finite(scale) && scale >= 0.0f) s->p.scale = std::min(scale, kMaxScale);
        if (finite(alpha) && alpha >= 0.0f) s->p.alpha = clamp01(alpha);
        return true;
    }
    // Fades (or shrinks) it out over `fade_ticks` from now and ends it then (0 ends it now). A life that ends sooner is kept.
    bool end(uint32_t id, uint32_t fade_ticks) {
        if (!fade_ticks) return cancel(id);
        Swirl* s = find(id);
        if (!s) return false;
        const uint32_t life = uint32_t(std::min(std::ceil(s->age) + double(fade_ticks), double(UINT32_MAX)));
        if (s->p.life_ticks == 0 || life < s->p.life_ticks) {
            s->p.life_ticks = life;
            s->p.fade_out_ticks = fade_ticks;
        }
        return true;
    }
    bool cancel(uint32_t id) {
        for (size_t i = 0; i < swirls_.size(); ++i)
            if (swirls_[i].id == id) {
                swirls_.erase(swirls_.begin() + i);
                return true;
            }
        return false;
    }
    // Ages every swirl by `ms`, takes the faces of the builds that are done, and drops the swirls that are over or whose build failed.
    void advance(double ms) {
        const double ticks = ms / kTickMs;
        for (auto& s : swirls_) {
            s.age += ticks;
            if (s.build && s.build->done.load(std::memory_order_acquire)) {
                if (s.build->ok) {
                    s.mesh = std::move(s.build->mesh);
                    s.layers = s.build->layers;
                } else {
                    failures_.push_back(s.build->why);
                    s.failed = true;
                }
                s.build.reset();
            }
        }
        swirls_.erase(std::remove_if(swirls_.begin(), swirls_.end(), [](const Swirl& s) { return s.failed || !alive_at(s.p, s.age); }),
                      swirls_.end());
    }
    void clear() { swirls_.clear(); }
    size_t size() const { return swirls_.size(); }
    bool empty() const { return swirls_.empty(); }
    const std::vector<Swirl>& swirls() const { return swirls_; }
    Swirl* find(uint32_t id) {
        for (auto& s : swirls_)
            if (s.id == id) return &s;
        return nullptr;
    }

private:
    std::vector<Swirl> swirls_;
    std::vector<std::string> failures_;
    uint32_t next_id_ = 1;
};

}  // namespace swirl
