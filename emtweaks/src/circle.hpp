// The circle effect without the game: a magic circle's two voxel models built from numbers (the ring with its flames, and the
// flat star with the inner ring), its timing (the flames rising, the star growing in, the spin, the pulse, the fades) and where the
// two models are placed. Nothing here touches Direct3D or the game, so tests/ builds it on its own
// (mods-gameplay/tests/emtweaks/test_circle.cpp). The models are drawn as a ghost's are: ghost.hpp builds their outer faces and
// shades the ones the camera sees. Its summon, the points that come down onto it before it forms, is a swirl (swirl.hpp).
//
// The models are built for the radius at the spawn and the voxel size is kept, so a larger circle has more voxels, not larger ones.
// Model frame: x east and y north while the circle lies flat, z up from the ground; the middle of the centre voxel is the centre.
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

namespace circle {

constexpr double kUnitsPerBlock = 65536.0;   // the game's world units
constexpr double kTickMs = 20.0;             // a tick is one World step of the game
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kMaxCircles = 16;
constexpr int kMaxAcross = 1024;             // voxels: the circle's own bound (its models are built here, not read from a .cub)
constexpr float kMaxVoxel = 1.0f;            // blocks
constexpr uint32_t kDefaultLineWidth = 3, kMaxLineWidth = 16, kMaxFlame = 32, kMaxStarPoints = 12;
constexpr uint32_t kMaxTicks = 360000;       // 2 hours
constexpr float kMaxPulseHz = 10.0f;
// The summon (EmCircleDef's summon_* fields, after version 1's first release)
constexpr uint32_t kSummonSize = offsetof(EmCircleDef, summon_color) + 3 * sizeof(float);
constexpr uint32_t kDefaultSummonPoints = 2, kMaxSummonPoints = 8, kDefaultSpreadTicks = 10;
constexpr float kDefaultSummonSpin = -300.0f, kMaxSummonSpin = 900.0f;
// The preview's timing (compose_fire_mage_preview.py): the points grow in over 160 ms, turn 7/3 as fast at the landing as at the
// top and ten times as fast on the ground, and shrink away from 100 ms before the circle has formed to 160 ms after.
constexpr uint32_t kSummonGrowTicks = 8, kSummonShrinkBefore = 5, kSummonShrinkAfter = 8;
constexpr double kSummonLandSpin = 7.0 / 3.0, kSummonGroundSpin = 10.0;
constexpr uint32_t kSummonTrailTicks = 20;   // a vanishing summon: its points go at the landing and the tails are eaten over this many ticks

// A definition checked and converted.
struct Params {
    int64_t units[3] = {0, 0, 0};     // the centre on the ground, world units
    float rotation[3] = {0, 0, 0};    // yaw, pitch, roll in degrees (ghost::rotation)
    float radius = 1.0f;              // blocks, to the middle of the line
    float voxel = 0.0625f;            // blocks
    uint32_t line_width = kDefaultLineWidth, flame_height = 0, star_points = 0, star_step = 0;
    float inner_radius = 0.0f;        // blocks; 0 for none
    float ring_color[3] = {1, 1, 1}, flame_color[3] = {1, 1, 1}, star_color[3] = {1, 1, 1};
    uint32_t seed = 0;
    float alpha = 1.0f;
    uint32_t rise_ticks = 0, star_delay_ticks = 0, star_in_ticks = 0;
    float spin = 0.0f, pulse = 0.0f, pulse_hz = 0.0f;
    uint32_t fade_in_ticks = 0, life_ticks = 0, fade_out_ticks = 0;
    uint32_t summon_ticks = 0;        // 0: no summon. Else the circle's own times count from the landing
    bool summon_vanish = false;       // the points shrink away over the last kSummonVanishTicks of the descent and end at the landing
    swirl::Params summon;             // the summon's points (keys from the spawn), when summon_ticks is above 0
};

// The two models: the ring with its flames (1 + flame_height layers) and the star with the inner ring (one layer).
struct Models {
    ghost::Model ring, star;
    bool has_star = false;
};

// Their outer faces, made once at the spawn.
struct Meshes {
    ghost::Mesh ring, star, summon;
    std::vector<ghost::Mesh> summon_trail;   // the summon's eroded models, level 1 up (swirl::erode_level), when it vanishes: made one a
                                             // tick by Manager::advance after the spawn (all at once they stall a big circle)
    int ring_layers = 1, summon_layers = 1;
    bool has_star = false;
};

// The slow part of a spawn made away from the game's thread (make_ring_meshes, then the summon's eroded models): about 10 ms for a
// circle 200 voxels across, which would stall the frame of the cast. EMTweaks runs `run` on a worker thread while the
// summon comes down, and Manager::advance takes the meshes once `done` is set; until then the ring has no faces to draw.
struct Build {
    Params p;
    Meshes meshes;          // ring, star, ring_layers, has_star, summon_trail
    std::string why;        // when !ok
    bool ok = false;
    std::atomic<bool> done{false};
    void run();
};

struct Circle {
    uint32_t id = 0;
    Params p;
    Meshes meshes;
    double age = 0;   // ticks
    std::shared_ptr<Build> build;   // its meshes, while they are being made
};

inline bool finite(float v) { return std::isfinite(v); }
inline float clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }
inline double clampd(double v, double lo, double hi) { return std::min(std::max(v, lo), hi); }

// A fixed pseudo-random number 0..1 for a column, so the flames are ragged but the same for the same seed on every client.
inline double hash01(int x, int y, uint32_t seed) {
    uint32_t n = (uint32_t(x) * 73856093u) ^ (uint32_t(y) * 19349663u) ^ ((seed + 1u) * 83492791u);
    n = (n ^ (n >> 13)) * 1274126177u;
    n ^= n >> 16;
    return double(n & 0xFFFFu) / 65535.0;
}

// The star's step: 0 means 2, or 1 for 3 and 4 points (which have no star of step 2).
inline uint32_t star_step_of(uint32_t points, uint32_t step) {
    if (step) return step;
    return points <= 4 ? 1u : 2u;
}

// Half the line's width in voxels as drawn: a line of one voxel is taken a little wider, so the ring has no gaps at the diagonals.
inline double half_width(uint32_t line_width) { return std::max(line_width * 0.5, 0.6); }

// How many voxels across the models are for a radius of `rv` voxels: the ring and one empty voxel round it, odd so that a voxel
// sits in the middle.
inline int across_of(double rv, uint32_t line_width) { return 2 * (int(std::ceil(rv + half_width(line_width))) + 1) + 1; }

// The circle's up in the world: the third column of its rotation (spin turns about it, so it does not change it).
inline void up_of(const float rot[3], double out[3]) {
    double m[3][3];
    ghost::rotation(rot, m);
    for (int i = 0; i < 3; ++i) out[i] = m[i][2];
}

// The circle's age counted from the landing of its summon (its own times: the rise, the star, the fades, the life). Below 0 while
// the points are still coming down.
inline double local_age(const Params& p, double age) { return age - double(p.summon_ticks); }

// The summon's last part: the points spin on the ground over the rise.
inline uint32_t spread_ticks(const Params& p) { return p.rise_ticks ? p.rise_ticks : kDefaultSpreadTicks; }

// The summon's points as a swirl of the preview's sparks, its keys from the spawn: they grow in summon_height above the centre on the
// circle's ring (or summon_radius) and come down onto it, turning 7/3 as fast at the landing; on the ground they turn ten times as
// fast while the flames rise, and shrink away as the circle forms. Their ramp: a near-white core, then the flames' colour down to
// the ring's and darker, so a circle of another colour is summoned in its own.
inline void make_summon(const Params& q, const EmCircleDef* d, swirl::Params* out) {
    swirl::Params s;
    for (int i = 0; i < 3; ++i) s.units[i] = q.units[i];
    up_of(q.rotation, s.axis);
    s.style = EM_SWIRL_SPARKS;
    s.points = d->summon_points ? d->summon_points : kDefaultSummonPoints;
    s.radius = d->summon_radius > 0.0f ? d->summon_radius : q.radius;
    s.voxel = d->summon_voxel > 0.0f ? d->summon_voxel : q.voxel;
    s.tail_degrees = swirl::kDefaultSparkTail;
    if (d->size >= offsetof(EmCircleDef, summon_tilt) + sizeof(float)) s.tilt = d->summon_tilt;
    const double height = d->summon_height > 0.0f ? d->summon_height : 2.0 * s.radius;
    const double spin = d->summon_spin != 0.0f ? d->summon_spin : kDefaultSummonSpin;
    const double land = double(q.summon_ticks), spread = double(spread_ticks(q));
    s.keys = {swirl::Key{0, height, spin, swirl::kSmooth}, swirl::Key{land, 0, kSummonLandSpin * spin, swirl::kSmooth},
              swirl::Key{land + 1, 0, kSummonGroundSpin * spin, swirl::kLinear}};
    const bool own = d->summon_color[0] != 0.0f || d->summon_color[1] != 0.0f || d->summon_color[2] != 0.0f;
    for (int c = 0; c < 3; ++c) {
        const float f = q.flame_color[c], r = q.ring_color[c];
        s.ramp[0][c] = own ? clamp01(d->summon_color[c]) : f + (1.0f - f) * 0.8f;
        s.ramp[1][c] = f;
        s.ramp[2][c] = f + (r - f) / 3.0f;
        s.ramp[3][c] = f + (r - f) * 2.0f / 3.0f;
        s.ramp[4][c] = r;
        s.ramp[5][c] = r * 0.6f;
    }
    s.grow = true;
    s.fade_in_ticks = kSummonGrowTicks;
    s.life_ticks = uint32_t(land + spread) + kSummonShrinkAfter;
    s.fade_out_ticks = kSummonShrinkBefore + kSummonShrinkAfter;
    if (q.summon_vanish) {
        // the points vanish at the landing and their tails keep turning, eaten from the points' end, until they are gone
        s.keys[2].spin = s.keys[1].spin;
        s.erode_from = q.summon_ticks;
        s.erode_ticks = kSummonTrailTicks;
        s.life_ticks = q.summon_ticks + kSummonTrailTicks;
        s.fade_out_ticks = 0;
    }
    *out = std::move(s);
}

// Fills `p` from a definition: the shape is checked (refused when it cannot be built), the colours, the opacity and the timing are
// held to their ranges. False, with the reason, when it is refused.
inline bool make_params(const EmCircleDef* d, Params* p, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmCircleDef, fade_out_ticks) + sizeof(uint32_t);   // the whole of version 1
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    const float f[] = {d->rotation[0],   d->rotation[1],   d->rotation[2],   d->radius,         d->voxel_size,
                       d->inner_radius,  d->ring_color[0], d->ring_color[1], d->ring_color[2],  d->flame_color[0],
                       d->flame_color[1], d->flame_color[2], d->star_color[0], d->star_color[1], d->star_color[2],
                       d->alpha,         d->spin,          d->pulse,         d->pulse_hz};
    for (float v : f)
        if (!finite(v)) {
            *why = "a field is not a number";
            return false;
        }
    if (!(d->voxel_size > 0.0f) || d->voxel_size > kMaxVoxel) {
        *why = "voxel_size is not above 0 and at most 1";
        return false;
    }
    if (!(d->radius > 0.0f)) {
        *why = "radius is not above 0";
        return false;
    }
    const uint32_t width = d->line_width ? d->line_width : kDefaultLineWidth;
    if (width > kMaxLineWidth) {
        *why = "line_width is above " + std::to_string(kMaxLineWidth);
        return false;
    }
    if (d->flame_height > kMaxFlame) {
        *why = "flame_height is above " + std::to_string(kMaxFlame);
        return false;
    }
    if (d->star_points && (d->star_points < 3 || d->star_points > kMaxStarPoints)) {
        *why = "star_points is not 0 or 3 to " + std::to_string(kMaxStarPoints);
        return false;
    }
    const uint32_t step = star_step_of(d->star_points, d->star_step);
    if (d->star_points && step > d->star_points / 2) {
        *why = "star_step is above star_points / 2";
        return false;
    }
    const double rv = double(d->radius) / double(d->voxel_size);
    if (rv < double(width)) {
        *why = "the radius is less than the line's width (" + std::to_string(width) + " voxels of voxel_size)";
        return false;
    }
    const int across = across_of(rv, width);
    if (across > kMaxAcross) {
        *why = "the circle is " + std::to_string(across) + " voxels across, more than " + std::to_string(kMaxAcross) +
               ": give a larger voxel_size or a smaller radius";
        return false;
    }
    if (d->inner_radius < 0.0f || (d->inner_radius > 0.0f && d->inner_radius >= d->radius)) {
        *why = "inner_radius is not 0 or between 0 and radius";
        return false;
    }
    Params q;
    for (int i = 0; i < 3; ++i) {
        q.units[i] = d->pos[i];
        q.rotation[i] = d->rotation[i];
        q.ring_color[i] = clamp01(d->ring_color[i]);
        q.flame_color[i] = clamp01(d->flame_color[i]);
        q.star_color[i] = clamp01(d->star_color[i]);
    }
    q.radius = d->radius;
    q.voxel = d->voxel_size;
    q.line_width = width;
    q.flame_height = d->flame_height;
    q.star_points = d->star_points;
    q.star_step = d->star_points ? step : 0;
    q.inner_radius = d->inner_radius;
    q.seed = d->seed;
    q.alpha = d->alpha == 0.0f ? 1.0f : clamp01(d->alpha);
    q.rise_ticks = std::min(d->rise_ticks, kMaxTicks);
    q.star_delay_ticks = std::min(d->star_delay_ticks, kMaxTicks);
    q.star_in_ticks = std::min(d->star_in_ticks, kMaxTicks);
    q.spin = d->spin;
    q.pulse = clamp01(d->pulse);
    q.pulse_hz = std::min(std::max(d->pulse_hz, 0.0f), kMaxPulseHz);
    q.fade_in_ticks = std::min(d->fade_in_ticks, kMaxTicks);
    q.life_ticks = std::min(d->life_ticks, kMaxTicks);
    q.fade_out_ticks = std::min(d->fade_out_ticks, kMaxTicks);
    if (d->size >= kSummonSize && d->summon_ticks) {
        const float g[] = {d->summon_height, d->summon_radius,   d->summon_spin,    d->summon_voxel,
                           d->summon_color[0], d->summon_color[1], d->summon_color[2]};
        for (float v : g)
            if (!finite(v)) {
                *why = "a summon field is not a number";
                return false;
            }
        if (d->summon_points > kMaxSummonPoints || d->summon_height < 0.0f || d->summon_height > 64.0f || d->summon_radius < 0.0f ||
            d->summon_radius > 64.0f || std::fabs(d->summon_spin) > kMaxSummonSpin || d->summon_voxel < 0.0f || d->summon_voxel > 1.0f) {
            *why = "a summon field is out of its range (points 0 to 8, height 0 to 64, radius 0 to 64, spin to 900, voxel 0 to 1)";
            return false;
        }
        const bool has_tilt = d->size >= offsetof(EmCircleDef, summon_tilt) + sizeof(float);
        if (has_tilt && (!finite(d->summon_tilt) || std::fabs(d->summon_tilt) > swirl::kMaxTilt)) {
            *why = "summon_tilt is not -80 to 80";
            return false;
        }
        q.summon_ticks = std::min(d->summon_ticks, kMaxTicks);
        q.summon_vanish = d->size >= offsetof(EmCircleDef, summon_vanish) + sizeof(uint32_t) && d->summon_vanish != 0;
        make_summon(q, d, &q.summon);
        const int high = swirl::layers_of(q.summon.style, double(q.summon.radius) / double(q.summon.voxel), q.summon.tail_degrees,
                                          q.summon.tilt);
        if (high > swirl::kMaxAcross) {
            *why = "the summon_tilt makes its points " + std::to_string(high) + " voxels high, more than 256: give a smaller tilt";
            return false;
        }
        const int across = swirl::across_of(double(q.summon.radius) / double(q.summon.voxel));
        if (across > swirl::kMaxAcross) {
            *why = "the summon's ring is " + std::to_string(across) + " voxels across, more than 256: give a larger summon_voxel";
            return false;
        }
    }
    *p = std::move(q);
    return true;
}


namespace detail {

inline void set_voxel(ghost::Model& m, int x, int y, int z, const double c[3]) {
    uint8_t* v = m.rgb.data() + 3 * (size_t(x) + size_t(m.size[0]) * (size_t(y) + size_t(m.size[1]) * size_t(z)));
    for (int i = 0; i < 3; ++i) v[i] = uint8_t(std::lround(clampd(c[i], 0.0, 1.0) * 255.0));
    if (!v[0] && !v[1] && !v[2]) v[0] = v[1] = v[2] = 1;   // pure black would read as an empty voxel
}

inline double segment_distance(double px, double py, double ax, double ay, double bx, double by) {
    const double vx = bx - ax, vy = by - ay, len2 = vx * vx + vy * vy;
    const double t = len2 > 0 ? clampd(((px - ax) * vx + (py - ay) * vy) / len2, 0.0, 1.0) : 0.0;
    const double ex = px - (ax + t * vx), ey = py - (ay + t * vy);
    return std::sqrt(ex * ex + ey * ey);   // not std::hypot: the MinGW one costs ~0.3 us, and this runs for every voxel of the disc
}

}  // namespace detail

// Builds the two models for `p`. The ring: every voxel whose middle lies within half the line's width of the radius, with a flame
// on it up to flame_height voxels (tallest in the middle of the line, ragged by the seed), its colour going from ring_color at the
// ground to flame_color at the top. The star: the lines between its points, which lie on the ring's inner edge (the first one north,
// the model's +y), half as wide as a third of the line, and the inner ring, one voxel wide; nothing of it under the ring.
inline void build_models(const Params& p, Models* out) {
    const double rv = double(p.radius) / double(p.voxel);
    const double hw = half_width(p.line_width);
    const int n = across_of(rv, p.line_width), half = n / 2;
    const int layers = 1 + int(p.flame_height);
    Models m;
    m.ring.size[0] = m.ring.size[1] = n;
    m.ring.size[2] = layers;
    m.ring.rgb.assign(size_t(n) * n * layers * 3, 0);
    m.star.size[0] = m.star.size[1] = n;
    m.star.size[2] = 1;
    m.star.rgb.assign(size_t(n) * n * 3, 0);

    std::vector<double> tips;   // x, y of each point of the star, voxels from the centre
    const double rs = rv - hw;
    for (uint32_t i = 0; i < p.star_points; ++i) {
        const double a = (90.0 + 360.0 * double(i) / double(p.star_points)) * kPi / 180.0;
        tips.push_back(rs * std::cos(a));
        tips.push_back(rs * std::sin(a));
    }
    const double star_half = std::max(0.6, p.line_width * 0.3);
    const double ri = double(p.inner_radius) / double(p.voxel);

    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const int dx = x - half, dy = y - half;
            const double d = std::sqrt(double(dx * dx + dy * dy));
            const double off = std::fabs(d - rv);
            if (off <= hw) {
                const double mid = 1.0 - off / hw;   // 1 on the radius, 0 at the line's edges
                const int top = std::min(layers, 1 + int(std::lround(p.flame_height * mid * (0.45 + 0.55 * hash01(dx, dy, p.seed)))));
                for (int z = 0; z < top; ++z) {
                    double f = p.flame_height ? double(z) / double(p.flame_height) : 0.0;
                    if (top > 1 && z == top - 1) f = std::max(f, 0.5);   // the tip of every flame leans to the flame's colour
                    double c[3];
                    for (int i = 0; i < 3; ++i) c[i] = p.ring_color[i] + (p.flame_color[i] - p.ring_color[i]) * f;
                    if (z == 0 && mid < 0.34)
                        for (double& ci : c) ci *= 0.7;   // a darker rim along the line's edges
                    detail::set_voxel(m.ring, x, y, z, c);
                }
                continue;
            }
            if (d >= rv - hw) continue;   // outside the ring
            bool on = ri > 0.0 && std::fabs(d - ri) <= 0.6;
            for (uint32_t i = 0; i < p.star_points && !on; ++i) {
                const uint32_t j = (i + p.star_step) % p.star_points;
                on = detail::segment_distance(dx, dy, tips[2 * i], tips[2 * i + 1], tips[2 * j], tips[2 * j + 1]) <= star_half;
            }
            if (!on) continue;
            const double k = 0.88 + 0.12 * hash01(dx, dy, p.seed ^ 0x5BD1u);
            const double c[3] = {p.star_color[0] * k, p.star_color[1] * k, p.star_color[2] * k};
            detail::set_voxel(m.star, x, y, 0, c);
            m.has_star = true;
        }
    *out = std::move(m);
}

// The ring's and the star's models and their outer faces into `out`. False, with the reason, when a model has more than
// ghost::kMaxFaces outer faces.
inline bool make_ring_meshes(const Params& p, Meshes* out, std::string* why) {
    Models models;
    build_models(p, &models);
    out->ring_layers = models.ring.size[2];
    out->has_star = models.has_star;
    if (!ghost::build_mesh(models.ring, &out->ring, why, true)) return false;   // flat lines with open tops: no hollows to fill
    if (out->has_star && !ghost::build_mesh(models.star, &out->star, why, true)) return false;
    return true;
}

// The summon's points (none without a summon): small, made at the spawn.
inline bool make_summon_mesh(const Params& p, Meshes* out, std::string* why) {
    return !p.summon_ticks || swirl::make_mesh(p.summon, &out->summon, &out->summon_layers, why);
}

// The summon's next eroded model into out->summon_trail (an empty one when it cannot be made). False when they are all there.
inline bool add_summon_trail(const Params& p, Meshes* out) {
    const int want = p.summon_ticks ? swirl::erode_levels(p.summon) : 0;
    if (int(out->summon_trail.size()) >= want) return false;
    int layers = 0;
    std::string why;
    ghost::Mesh mesh;
    if (swirl::make_mesh(p.summon, &mesh, &layers, &why, int(out->summon_trail.size()) + 1))
        out->summon_trail.push_back(std::move(mesh));
    else
        out->summon_trail.emplace_back();   // an empty model: nothing drawn at that level
    return true;
}

// Builds the models and their outer faces, all on the caller's thread (the summon's eroded models excepted). False, with the
// reason, when a model has more than ghost::kMaxFaces outer faces.
inline bool make_meshes(const Params& p, Meshes* out, std::string* why) {
    Meshes m;
    if (!make_ring_meshes(p, &m, why) || !make_summon_mesh(p, &m, why)) return false;
    *out = std::move(m);
    return true;
}

inline void Build::run() {
    ok = make_ring_meshes(p, &meshes, &why);
    if (ok)
        while (add_summon_trail(p, &meshes)) {}
    done.store(true, std::memory_order_release);
}

// ---- timing -----------------------------------------------------------------------------------------------------------------

inline double seconds(double age_ticks) { return age_ticks * kTickMs / 1000.0; }

// The ring's height as a part of its full height: one layer's worth at the spawn, up to 1 over rise_ticks (fast, then slowing),
// then swelling and sinking by `pulse`, `pulse_hz` times a second.
inline double height_scale(const Params& p, int layers, double age) {
    const double base = 1.0 / double(std::max(layers, 1));
    double r = 1.0;
    if (p.rise_ticks) {
        const double x = clampd(age / double(p.rise_ticks), 0.0, 1.0);
        r = 1.0 - (1.0 - x) * (1.0 - x);
    }
    double s = base + (1.0 - base) * r;
    if (p.pulse > 0.0f && p.pulse_hz > 0.0f && layers > 1) s *= 1.0 + p.pulse * r * std::sin(2.0 * kPi * p.pulse_hz * seconds(age));
    return std::max(s, base * 0.5);
}

// The star's size as a part of its full size: 0 before star_delay_ticks, then out to about 1.1 and back to 1 over star_in_ticks.
inline double star_scale(const Params& p, double age) {
    if (age < double(p.star_delay_ticks)) return 0.0;
    if (!p.star_in_ticks) return 1.0;
    const double x = clampd((age - double(p.star_delay_ticks)) / double(p.star_in_ticks), 0.0, 1.0) - 1.0;
    constexpr double c1 = 1.70158, c3 = c1 + 1.0;   // the usual "back" ease: an overshoot of about 10 %
    return 1.0 + c3 * x * x * x + c1 * x * x;
}

// The factor on the opacity: the fade in times the fade out over the last fade_out_ticks of its life. `age` here, as in
// height_scale, star_scale, spin_deg and place, is local_age: counted from the summon's landing.
inline float fade_at(const Params& p, double age) {
    float k = p.fade_in_ticks ? clamp01(float(age / double(p.fade_in_ticks))) : 1.0f;
    if (p.life_ticks && p.fade_out_ticks) k *= clamp01(float((double(p.life_ticks) - age) / double(p.fade_out_ticks)));
    return k;
}

// A circle with a life ends at it (counted from the landing); one with none lives until it is ended. `age` is from the spawn.
inline bool alive_at(const Params& p, double age) { return p.life_ticks == 0 || local_age(p, age) < double(p.life_ticks); }

// Whether the summon's points are drawn at `age` (from the spawn).
inline bool summon_on(const Params& p, double age) { return p.summon_ticks && swirl::alive_at(p.summon, age); }

inline double spin_deg(const Params& p, double age) { return double(p.spin) * seconds(age); }

// ---- placement --------------------------------------------------------------------------------------------------------------

// Where one model is drawn: its turn (the columns of `m` are the model's axes in the world), the blocks a voxel spans along each of
// the model's axes, and the middle of its box in blocks.
struct Placement {
    double m[3][3];
    double scale[3];
    double centre[3];
};

// The two models' placements for a circle whose centre on the ground is `base` (blocks), lifted `lift` blocks along its own up
// (so that it does not fight the ground). The spin turns it about its up before its rotation; the ring is stretched up by
// height_scale and the star across by star_scale.
inline void place(const Params& p, int layers, double age, const double base[3], double lift, Placement* ring, Placement* star) {
    double r[3][3];
    ghost::rotation(p.rotation, r);
    const double a = spin_deg(p, age) * kPi / 180.0, c = std::cos(a), s = std::sin(a);
    const double z[3][3] = {{c, -s, 0}, {s, c, 0}, {0, 0, 1}};
    double m[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m[i][j] = r[i][0] * z[0][j] + r[i][1] * z[1][j] + r[i][2] * z[2][j];
    const double up[3] = {m[0][2], m[1][2], m[2][2]};
    const double v = p.voxel, hs = height_scale(p, layers, age), k = star_scale(p, age);
    for (Placement* pl : {ring, star})
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) pl->m[i][j] = m[i][j];
    ring->scale[0] = ring->scale[1] = v;
    ring->scale[2] = v * hs;
    star->scale[0] = star->scale[1] = v * k;
    star->scale[2] = v;
    const double ring_up = lift + 0.5 * layers * v * hs, star_up = lift + 0.5 * v;
    for (int i = 0; i < 3; ++i) {
        ring->centre[i] = base[i] + up[i] * ring_up;
        star->centre[i] = base[i] + up[i] * star_up;
    }
}

// The camera at `eye` (blocks) in the model's own voxels: the scale undone after m^T (eye - centre).
inline void eye_in_model(const Placement& pl, const double eye[3], double out[3]) {
    const double d[3] = {eye[0] - pl.centre[0], eye[1] - pl.centre[1], eye[2] - pl.centre[2]};
    for (int c = 0; c < 3; ++c)
        out[c] = (pl.m[0][c] * d[0] + pl.m[1][c] * d[1] + pl.m[2][c] * d[2]) / std::max(pl.scale[c], 1e-9);
}

// The Direct3D world matrix (row vectors, v' = v * W, as _11 to _44) that puts a model-local vertex v (voxels) at
// centre + m * (scale * v) (blocks).
inline void world_matrix(const Placement& pl, float out[16]) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) out[r * 4 + c] = float(pl.m[c][r] * pl.scale[r]);   // row r is the model's axis r in the world
        out[r * 4 + 3] = 0.0f;
    }
    for (int c = 0; c < 3; ++c) out[12 + c] = float(pl.centre[c]);
    out[15] = 1.0f;
}

// ---- the circles alive ------------------------------------------------------------------------------------------------------

class Manager {
public:
    // The new id (1 or more), or 0 when kMaxCircles are alive. With `build`, the ring, the star and the summon's eroded models
    // come from it once it is done (advance), and `meshes` holds the summon's points only.
    uint32_t spawn(const Params& p, Meshes&& meshes, std::shared_ptr<Build> build = nullptr) {
        if (circles_.size() >= kMaxCircles) return 0;
        Circle c;
        c.id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        c.p = p;
        c.meshes = std::move(meshes);
        c.build = std::move(build);
        circles_.push_back(std::move(c));
        return circles_.back().id;
    }
    // The reasons of the builds that failed since the last call (their circles show only the summon).
    std::vector<std::string> take_failures() {
        std::vector<std::string> out;
        out.swap(failures_);
        return out;
    }
    // A new place, rotation and opacity at full; NULL keeps the place or the rotation, an alpha below 0 (or not a number) keeps it.
    bool set(uint32_t id, const int64_t* units, const float* rot, float alpha) {
        Circle* c = find(id);
        if (!c) return false;
        if (units)
            for (int i = 0; i < 3; ++i) c->p.units[i] = c->p.summon.units[i] = units[i];
        if (rot && finite(rot[0]) && finite(rot[1]) && finite(rot[2])) {
            for (int i = 0; i < 3; ++i) c->p.rotation[i] = rot[i];
            up_of(c->p.rotation, c->p.summon.axis);
        }
        if (finite(alpha) && alpha >= 0.0f) c->p.alpha = clamp01(alpha);
        return true;
    }
    // Fades it out over `fade_ticks` from now and ends it then (0 ends it now). A life that ends sooner is kept. A circle whose
    // summon has not landed yet ends now.
    bool end(uint32_t id, uint32_t fade_ticks) {
        if (!fade_ticks) return cancel(id);
        Circle* c = find(id);
        if (!c) return false;
        if (local_age(c->p, c->age) < 0) return cancel(id);
        const double now = std::ceil(local_age(c->p, c->age));
        const uint32_t life = uint32_t(std::min(now + double(fade_ticks), double(UINT32_MAX)));
        if (c->p.life_ticks == 0 || life < c->p.life_ticks) {
            c->p.life_ticks = life;
            c->p.fade_out_ticks = fade_ticks;
        }
        return true;
    }
    bool cancel(uint32_t id) {
        for (size_t i = 0; i < circles_.size(); ++i)
            if (circles_[i].id == id) {
                circles_.erase(circles_.begin() + i);
                return true;
            }
        return false;
    }
    // Ages every circle by `ms` of game time and drops the ones whose life is over.
    void advance(double ms) {
        const double ticks = ms / kTickMs;
        for (auto& c : circles_) {
            c.age += ticks;
            if (c.build) {
                if (!c.build->done.load(std::memory_order_acquire)) continue;
                Meshes& made = c.build->meshes;
                if (c.build->ok) {
                    c.meshes.ring = std::move(made.ring);
                    c.meshes.star = std::move(made.star);
                    c.meshes.ring_layers = made.ring_layers;
                    c.meshes.has_star = made.has_star;
                    c.meshes.summon_trail = std::move(made.summon_trail);
                } else {
                    failures_.push_back(c.build->why);
                }
                c.build.reset();
                continue;
            }
            add_summon_trail(c.p, &c.meshes);   // one more eroded model of the summon a tick (they are only wanted at the landing)
        }
        circles_.erase(std::remove_if(circles_.begin(), circles_.end(), [](const Circle& c) { return !alive_at(c.p, c.age); }),
                       circles_.end());
    }
    void clear() { circles_.clear(); }
    size_t size() const { return circles_.size(); }
    bool empty() const { return circles_.empty(); }
    const std::vector<Circle>& circles() const { return circles_; }
    Circle* find(uint32_t id) {
        for (auto& c : circles_)
            if (c.id == id) return &c;
        return nullptr;
    }

private:
    std::vector<Circle> circles_;
    std::vector<std::string> failures_;
    uint32_t next_id_ = 1;
};

}  // namespace circle
