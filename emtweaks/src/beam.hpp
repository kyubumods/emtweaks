// The beam effect without the game: validating a definition, fading it, moving it, and building its cells. Nothing here touches
// Direct3D or the game, so tests/ builds it on its own (mods-gameplay/tests/emtweaks/test_beam.cpp).
//
// A beam is a band along its line, from the start to `length` along `dir`, half as wide as the radius there. The band is turned
// about its line to face the camera, so it reads as a ray from every side but straight along it. Its cells are squares on a grid
// in the band: rows along the line from the start, columns across it centred on the line, so moving the camera never makes them
// swim along the ray.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "../api/emtweaks.h"

namespace beam {

constexpr double kTickMs = 20.0;            // a tick is one World step of the game
constexpr double kUnitsPerBlock = 65536.0;  // the game's world units
constexpr uint32_t kMaxBeams = 64;
constexpr uint32_t kMaxLifeTicks = 6000;    // 2 minutes
constexpr float kMinLength = 0.01f, kMaxLength = 256.0f;
constexpr float kMinRadius = 0.01f, kMaxRadius = 64.0f;
constexpr float kMinPixel = 0.02f;           // a cell is never smaller
constexpr int kMaxRows = 512;                // cells along the line: a longer beam gets larger cells
constexpr int kMaxColumns = 96;              // cells across the widest part
constexpr double kMaxCells = 4096;           // about how many cells one beam may have

// A definition checked and converted: the direction a unit vector, the lengths and colours clamped.
struct Params {
    int64_t units[3] = {0, 0, 0};   // the start in world units, as given
    float dir[3] = {0, 0, -1};
    float length = 1, radius_start = 0.5f, radius_end = 0.5f;
    float color[4] = {1, 1, 1, 1};
    float edge_alpha = 0;
    float pixel_size = 0;           // blocks: the size of a square cell; 0 draws a smooth band
    uint32_t fade_in_ticks = 0, life_ticks = 1, fade_on_tick = 0;
    float fade_speed = 0;
    bool additive = false;
};

struct Beam {
    uint32_t id = 0;
    Params p;
    double age = 0;   // ticks
};

// Position in blocks relative to the start; `argb` is a D3DCOLOR (0xAARRGGBB).
struct Vertex {
    float x, y, z;
    uint32_t argb;
};

inline bool finite(float v) { return std::isfinite(v); }
inline float clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }

// Makes `out` the unit vector of `d`; all zero (or too short) is straight down.
inline void set_dir(const float d[3], float out[3]) {
    const double len = std::sqrt(double(d[0]) * d[0] + double(d[1]) * d[1] + double(d[2]) * d[2]);
    if (len < 1e-6) {
        out[0] = 0;
        out[1] = 0;
        out[2] = -1;
        return;
    }
    for (int i = 0; i < 3; ++i) out[i] = float(d[i] / len);
}

inline float clamp_length(float v) { return std::min(std::max(v, kMinLength), kMaxLength); }
inline float clamp_radius(float v) { return std::min(std::max(v, kMinRadius), kMaxRadius); }

// Fills `out` from a definition. False, with the reason, when it is refused.
inline bool make_params(const EmBeamDef* d, Params* out, std::string* why, float default_pixel = 0.0f) {
    constexpr uint32_t kMinSize = offsetof(EmBeamDef, additive) + sizeof(uint32_t);   // the whole of version 1
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    const float f[13] = {d->dir[0],   d->dir[1],   d->dir[2],   d->length,     d->radius_start, d->radius_end, d->color[0],
                         d->color[1], d->color[2], d->color[3], d->edge_alpha, d->pixel_size,   d->fade_speed};
    for (float v : f)
        if (!finite(v)) {
            *why = "a field is not a number";
            return false;
        }
    Params p;
    for (int i = 0; i < 3; ++i) p.units[i] = d->pos[i];
    set_dir(d->dir, p.dir);
    p.length = clamp_length(d->length);
    p.radius_start = clamp_radius(d->radius_start);
    p.radius_end = clamp_radius(d->radius_end);
    for (int i = 0; i < 4; ++i) p.color[i] = clamp01(d->color[i]);
    p.edge_alpha = clamp01(d->edge_alpha);
    const float px = d->pixel_size != 0.0f ? d->pixel_size : default_pixel;   // 0 is the default; below 0 is smooth
    p.pixel_size = px > 0.0f ? std::max(px, kMinPixel) : 0.0f;
    p.fade_in_ticks = std::min(d->fade_in_ticks, kMaxLifeTicks);
    p.life_ticks = std::min(std::max(d->life_ticks, 1u), kMaxLifeTicks);
    p.fade_on_tick = d->fade_on_tick;
    p.fade_speed = std::max(d->fade_speed, 0.0f);
    p.additive = d->additive != 0;
    *out = p;
    return true;
}

// The part of the opacity left after `age` ticks by the fade out alone (1 before fade_on_tick, 0 once it has faded).
inline float fade_out_at(const Params& p, double age) {
    if (p.fade_speed <= 0 || age < double(p.fade_on_tick)) return 1.0f;
    return std::max(0.0f, 1.0f - p.fade_speed * float(age - double(p.fade_on_tick)));
}

// The whole factor on the opacity after `age` ticks: the rise of the fade in times the fade out, 0 to 1.
inline float fade_at(const Params& p, double age) {
    float k = 1.0f;
    if (p.fade_in_ticks > 0) k = std::min(1.0f, float(std::max(age, 0.0) / double(p.fade_in_ticks)));
    return k * fade_out_at(p, age);
}

// A beam ends at life_ticks or once it has faded out (the fade in does not end it).
inline bool alive_at(const Params& p, double age) { return age < double(p.life_ticks) && fade_out_at(p, age) > 0.0f; }

// The half-width at `u` blocks along the line (held at the ends outside 0 to length).
inline float radius_at(const Params& p, double u) {
    const double t = std::min(std::max(u / double(p.length), 0.0), 1.0);
    return float(p.radius_start + (p.radius_end - p.radius_start) * t);
}

// The unit vector across the band, for a camera at `eye` (blocks, relative to the start): at right angles to the line and to the
// way from the line's middle to the camera, so the band faces the camera. Looking straight along the line, any vector across it.
inline void across(const Params& p, const double eye[3], double w[3]) {
    double a[3] = {p.dir[0], p.dir[1], p.dir[2]};
    const double al = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);   // a unit vector in doubles, not only in floats
    for (int i = 0; i < 3; ++i) a[i] /= al;
    const double half = 0.5 * p.length;
    double e[3] = {eye[0] - a[0] * half, eye[1] - a[1] * half, eye[2] - a[2] * half};
    const double whole = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
    const double along = e[0] * a[0] + e[1] * a[1] + e[2] * a[2];
    for (int i = 0; i < 3; ++i) e[i] -= along * a[i];   // the part of the way to the camera at right angles to the line
    double el = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
    if (el <= 1e-6 * whole || el < 1e-12) {   // straight along the line: any vector at right angles to it
        e[0] = 0;
        e[1] = 0;
        e[2] = 1;
        if (std::fabs(a[2]) > 0.9) {
            e[0] = 1;
            e[2] = 0;
        }
        const double d = e[0] * a[0] + e[1] * a[1] + e[2] * a[2];
        for (int i = 0; i < 3; ++i) e[i] -= d * a[i];
        el = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
    }
    for (int i = 0; i < 3; ++i) e[i] /= el;
    // w = a x e: across the line, in the band's plane (e is the band's normal)
    w[0] = a[1] * e[2] - a[2] * e[1];
    w[1] = a[2] * e[0] - a[0] * e[2];
    w[2] = a[0] * e[1] - a[1] * e[0];
}

inline uint32_t argb_of(const float c[4], float alpha) {
    const auto byte = [](float v) { return uint32_t(clamp01(v) * 255.0f + 0.5f); };
    return (byte(alpha) << 24) | (byte(c[0]) << 16) | (byte(c[1]) << 8) | byte(c[2]);
}

// The cell size actually used: the asked size, made larger so that a beam has at most kMaxRows rows, kMaxColumns columns and
// about kMaxCells cells.
inline double cell_size(const Params& p) {
    const double rmax = std::max(p.radius_start, p.radius_end);
    double s = std::max(double(p.pixel_size), double(kMinPixel));
    s = std::max(s, double(p.length) / kMaxRows);
    s = std::max(s, 2.0 * rmax / kMaxColumns);
    s = std::max(s, std::sqrt(double(p.length) * 2.0 * rmax / kMaxCells));
    return s;
}

// Builds the beam at its age for a camera at `eye` (blocks, relative to the start), as a triangle list in blocks relative to the
// start. Square cells when pixel_size is above 0: rows of `s` from the start (the nearest whole number of them to the length, at
// least one), and in each row the cells whose middle lies within the radius at the row's middle, the one on the line always. The
// cell on the line has the opacity color[3], the outermost ones of the row edge_alpha, and the ones between go evenly from one to
// the other. Smooth otherwise: a band of four triangles, color[3] along its middle and edge_alpha at its sides. Both times the
// fade. False when there is nothing to draw.
inline bool build_beam(const Params& p, double age, const double eye[3], std::vector<Vertex>& out) {
    out.clear();
    const float k = fade_at(p, age);
    if (k <= 0.0f || !alive_at(p, age)) return false;
    const float core = p.color[3] * k, edge = p.edge_alpha * k;
    if (core <= 0.0f && edge <= 0.0f) return false;
    double w[3];
    across(p, eye, w);
    const double a[3] = {p.dir[0], p.dir[1], p.dir[2]};
    const auto pt = [&](double u, double v, uint32_t c) {
        return Vertex{float(u * a[0] + v * w[0]), float(u * a[1] + v * w[1]), float(u * a[2] + v * w[2]), c};
    };
    if (p.pixel_size <= 0.0f) {
        const uint32_t cc = argb_of(p.color, core), ce = argb_of(p.color, edge);
        const double L = p.length, r0 = p.radius_start, r1 = p.radius_end;
        const Vertex l0 = pt(0, -r0, ce), m0 = pt(0, 0, cc), q0 = pt(0, r0, ce);
        const Vertex l1 = pt(L, -r1, ce), m1 = pt(L, 0, cc), q1 = pt(L, r1, ce);
        out.insert(out.end(), {l0, m0, m1, l0, m1, l1, m0, q0, q1, m0, q1, m1});
        return true;
    }
    const double s = cell_size(p);
    const int rows = std::max(1, int(double(p.length) / s + 0.5));
    for (int i = 0; i < rows; ++i) {
        const double u0 = i * s, u1 = u0 + s;
        const double r = radius_at(p, u0 + 0.5 * s);
        const int n = int(std::floor(r / s + 1e-9));   // columns -n to n: their middles j * s are within the radius
        for (int j = -n; j <= n; ++j) {
            const double t = n > 0 ? double(std::abs(j)) / n : 0.0;
            const uint32_t c = argb_of(p.color, float(core + (edge - core) * t));
            const double v0 = (j - 0.5) * s, v1 = (j + 0.5) * s;
            const Vertex q00 = pt(u0, v0, c), q10 = pt(u1, v0, c), q01 = pt(u0, v1, c), q11 = pt(u1, v1, c);
            out.insert(out.end(), {q00, q10, q11, q00, q11, q01});
        }
    }
    return !out.empty();
}

// Where ray `k` of `n` of a cone goes: it starts on a level circle of `top_radius` blocks round `top` (blocks) and ends `drop`
// blocks lower on a circle of `bottom_radius`, both at the angle `phase + 360 * k / n` degrees from east, counter-clockwise.
// Fills the start, the direction (a unit vector) and the length. For a ring of rays that drifts, grow `phase` with time.
inline void cone_ray(const double top[3], double top_radius, double bottom_radius, double drop, unsigned n, unsigned k,
                     double phase_deg, double start[3], float dir[3], float* length) {
    const double t = (phase_deg + 360.0 * double(k) / double(std::max(n, 1u))) * 3.14159265358979323846 / 180.0;
    const double c = std::cos(t), s = std::sin(t);
    start[0] = top[0] + top_radius * c;
    start[1] = top[1] + top_radius * s;
    start[2] = top[2];
    const double d[3] = {(bottom_radius - top_radius) * c, (bottom_radius - top_radius) * s, -drop};
    const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int i = 0; i < 3; ++i) dir[i] = len > 0 ? float(d[i] / len) : (i == 2 ? -1.0f : 0.0f);
    *length = float(len);
}

// The beams alive.
class Manager {
public:
    // The new id (1 or more), or 0 when kMaxBeams are alive.
    uint32_t spawn(const Params& p) {
        if (beams_.size() >= kMaxBeams) return 0;
        Beam b;
        b.id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        b.p = p;
        beams_.push_back(b);
        return b.id;
    }
    // A new start (world units), way and length; NULL keeps the start or the way, a length below 0 keeps it.
    bool move(uint32_t id, const int64_t* units, const float* dir, float length) {
        Beam* b = find(id);
        if (!b) return false;
        if (units)
            for (int i = 0; i < 3; ++i) b->p.units[i] = units[i];
        if (dir && finite(dir[0]) && finite(dir[1]) && finite(dir[2])) set_dir(dir, b->p.dir);
        if (finite(length) && length >= 0.0f) b->p.length = clamp_length(length);
        return true;
    }
    bool cancel(uint32_t id) {
        for (size_t i = 0; i < beams_.size(); ++i)
            if (beams_[i].id == id) {
                beams_.erase(beams_.begin() + i);
                return true;
            }
        return false;
    }
    // Ages every beam by `ms` of game time and drops the ones that ended.
    void advance(double ms) {
        const double ticks = ms / kTickMs;
        for (auto& b : beams_) b.age += ticks;
        beams_.erase(std::remove_if(beams_.begin(), beams_.end(), [](const Beam& b) { return !alive_at(b.p, b.age); }), beams_.end());
    }
    void clear() { beams_.clear(); }
    size_t size() const { return beams_.size(); }
    bool empty() const { return beams_.empty(); }
    const std::vector<Beam>& beams() const { return beams_; }
    Beam* find(uint32_t id) {
        for (auto& b : beams_)
            if (b.id == id) return &b;
        return nullptr;
    }

private:
    std::vector<Beam> beams_;
    uint32_t next_id_ = 1;
};

}  // namespace beam
