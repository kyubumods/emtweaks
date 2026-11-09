// The chains effect without the game: the Water Mage's chains round a snared creature, as its Animator preview drew them (a port of
// compose_water_mage_preview.py's chain models). Each chain runs from an anchor on the ground, 1.6 creature radii out at a random
// angle, up to a point near the creature's middle; its links are ovals of wire lying by turns in two planes along it, the foot
// darker, a glint on the face-on links. The set is one voxel model built at the spawn, and eight more for the fade: voxels drop out
// more at each step and drops fall off the chains (gravity 0.0005 voxels a ms squared), drawn at an opacity that falls by step.
// Drawn like a ghost, stretched up from the ground by the rise: up to 1 + overshoot over snap_ticks (fast, then slowing), back to 1
// over settle_ticks (smooth). Nothing here touches Direct3D or the game, so tests/ builds it on its own
// (mods-gameplay/tests/emtweaks/test_chains.cpp).
//
// Model frame: x east, y north, z up; the middle of the box in x and y is the creature's middle, its bottom the ground.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../api/emtweaks.h"
#include "ghost.hpp"
#include "pulse.hpp"

namespace chains {

constexpr double kUnitsPerBlock = 65536.0;
constexpr double kTickMs = 20.0;
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kMaxSets = 32;
constexpr int kMaxAcross = 1024;                 // voxels: as the circle
constexpr int kLevels = 8;                       // fade steps
constexpr float kDefaultVoxel = 0.086f;
constexpr float kMaxVoxel = 1.0f, kMaxRadius = 11.0f, kMaxHeight = 16.0f;
constexpr uint32_t kMaxCount = 12, kMaxTicks = 360000;
constexpr uint32_t kDefaultSnap = 10, kDefaultSettle = 18, kDefaultFade = 24;
constexpr float kDefaultOvershoot = 0.12f, kDefaultAlpha = 0.75f;
constexpr double kDefaultRadiusVoxels = 6.0, kDefaultHeightVoxels = 8.0;   // the preview's slime
constexpr double kGravity = 0.0005;              // voxels a ms squared

// The preview's chains: glint, light links, links, the foot; the drops: cyan, foam.
constexpr float kBlues[6][3] = {{232 / 255.0f, 248 / 255.0f, 1.0f}, {172 / 255.0f, 224 / 255.0f, 1.0f}, {108 / 255.0f, 180 / 255.0f, 1.0f},
                                {58 / 255.0f, 118 / 255.0f, 218 / 255.0f}, {96 / 255.0f, 204 / 255.0f, 248 / 255.0f}, {186 / 255.0f, 236 / 255.0f, 1.0f}};
enum { kGlint = 0, kLight, kLink, kFoot, kDrop, kDropTail };

// The shape of a set, voxels, from the creature's size (fitted to the preview's slime and ogre).
struct Shape {
    int count = 4;
    double reach = 9.6, reach_jitter = 0.96;    // the anchors' distance from the middle
    double top = 3.0;                           // the chains' upper ends' distance from the middle
    double height = 5.5, height_jitter = 1.1;   // how high the upper ends are
    double link = 6.5, width = 4.35, wire = 0.45;
};

inline Shape shape_of(double rv, double hv, uint32_t count) {
    Shape s;
    s.count = count ? int(count) : std::min(8, std::max(4, int(std::lround(rv / 1.5))));
    s.reach = 1.6 * rv;
    s.reach_jitter = 0.1 * s.reach;
    s.top = 0.5 * rv;
    s.height = std::min(0.69 * hv, 1.55 * rv);
    s.height_jitter = 0.2 * s.height;
    s.link = 1.0833 * rv;
    s.width = 0.67 * s.link;
    s.wire = std::min(2.0, std::max(0.35, 0.05 * rv + 0.15));
    return s;
}

struct Params {
    int64_t units[3] = {0, 0, 0};
    double rv = kDefaultRadiusVoxels, hv = kDefaultHeightVoxels;   // the creature, voxels
    uint32_t count = 0;
    float voxel = kDefaultVoxel;
    double yaw = 0;                     // degrees
    uint32_t seed = 0;
    float ramp[6][3] = {};
    float alpha = kDefaultAlpha;
    bool additive = false;
    uint32_t snap = kDefaultSnap, settle = kDefaultSettle, fade = kDefaultFade;
    float overshoot = kDefaultOvershoot;
    uint32_t life = 0;                  // ticks to the fade's start; 0: until end
};

// The models: level 0 the chains whole, levels 1 to 8 the fade (the chains thinning, and the drops apart, drawn at their own
// opacity). All on one box.
struct Models {
    ghost::Mesh links[kLevels + 1];
    ghost::Mesh drops[kLevels + 1];     // [0] empty
    int size[3] = {1, 1, 1};
};

// The slow part of a spawn, made away from the game's thread: the
// nine models and their faces. EMTweaks runs `run` on a worker thread; Manager::advance takes the models once `done` is set, and
// until then the set has no faces to draw (its clock runs, so the chains snap up from where they should be when they appear).
struct Build {
    Params p;
    Models m;
    std::string why;        // when !ok
    bool ok = false;
    std::atomic<bool> done{false};
    void run();
};

struct Set {
    uint32_t id = 0;
    Params p;
    Models m;
    double age = 0;                     // ticks
    double fade_at = -1;                // ticks: when the fade starts; below 0: not yet known (no life, no end)
    std::shared_ptr<Build> build;       // its models, while they are being made
    bool failed = false;                // the build said no: the set is dropped at the next advance
};

inline float clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }
inline double hash4(int x, int y, int z, uint32_t k) { return pulse::hash4(x, y, z, k); }

inline bool make_params(const EmChainsDef* d, Params* p, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmChainsDef, fade_ticks) + sizeof(uint32_t);
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    std::vector<float> f = {d->target_radius, d->target_height, d->voxel_size, d->yaw, d->alpha, d->overshoot};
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
    if (d->target_radius < 0.0f || d->target_radius > kMaxRadius || d->target_height < 0.0f || d->target_height > kMaxHeight) {
        *why = "target_radius is not 0 to 8 or target_height not 0 to 16";
        return false;
    }
    if (d->count > kMaxCount) {
        *why = "count is above 12";
        return false;
    }
    if (d->overshoot > 1.0f) {
        *why = "overshoot is above 1";
        return false;
    }
    Params q;
    for (int i = 0; i < 3; ++i) q.units[i] = d->pos[i];
    q.voxel = voxel;
    q.rv = d->target_radius == 0.0f ? kDefaultRadiusVoxels : double(d->target_radius) / voxel;
    q.hv = d->target_height == 0.0f ? kDefaultHeightVoxels : double(d->target_height) / voxel;
    q.count = d->count;
    q.yaw = d->yaw;
    q.seed = d->seed;
    bool any = false;
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) any = any || d->ramp[i][c] != 0.0f;
    for (int i = 0; i < 6; ++i)
        for (int c = 0; c < 3; ++c) q.ramp[i][c] = any ? clamp01(d->ramp[i][c]) : kBlues[i][c];
    q.alpha = d->alpha == 0.0f ? kDefaultAlpha : clamp01(d->alpha);
    q.additive = d->additive != 0;
    q.snap = d->snap_ticks ? std::min(d->snap_ticks, kMaxTicks) : kDefaultSnap;
    q.settle = d->settle_ticks ? std::min(d->settle_ticks, kMaxTicks) : kDefaultSettle;
    q.fade = d->fade_ticks ? std::min(d->fade_ticks, kMaxTicks) : kDefaultFade;
    q.overshoot = d->overshoot == 0.0f ? kDefaultOvershoot : d->overshoot < 0.0f ? 0.0f : d->overshoot;
    q.life = std::min(d->life_ticks, kMaxTicks);
    *p = std::move(q);
    return true;
}

// ---- the models ---------------------------------------------------------------------------------------------------------------

struct Chain {
    double a[3], b[3];   // the anchor (a little under the ground) and the upper end, voxels round the middle
};

inline std::vector<Chain> geometry(const Params& p) {
    const Shape s = shape_of(p.rv, p.hv, p.count);
    const double az0 = p.yaw * kPi / 180.0 + 2.0 * kPi * hash4(1, 2, 3, p.seed);
    std::vector<Chain> out;
    for (int i = 0; i < s.count; ++i) {
        const double az = 2.0 * kPi * i / s.count + az0 + 0.7 * (hash4(i, 11, 0, p.seed) - 0.5);
        const double ra = s.reach + (2.0 * hash4(i, 12, 0, p.seed) - 1.0) * s.reach_jitter;
        const double ht = s.height + (2.0 * hash4(i, 13, 0, p.seed) - 1.0) * s.height_jitter;
        out.push_back(Chain{{ra * std::cos(az), ra * std::sin(az), -1.0}, {s.top * std::cos(az), s.top * std::sin(az), ht}});
    }
    return out;
}

struct Voxel {
    int x, y, z, col;
};

namespace detail {
inline void norm(double v[3]) {
    const double n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; ++i) v[i] /= n;
}
inline void cross(const double a[3], const double b[3], double o[3]) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
}  // namespace detail

// The links' voxels (signed, round the middle; z 0 and up), the first colour that reaches a voxel kept, as the preview's setdefault.
inline std::vector<Voxel> link_voxels(const Params& p, const std::vector<Chain>& chains) {
    const Shape s = shape_of(p.rv, p.hv, p.count);
    std::vector<Voxel> out;
    std::unordered_set<uint64_t> seen;
    const auto key = [](int x, int y, int z) { return (uint64_t(uint32_t(x + 4096)) << 40) | (uint64_t(uint32_t(y + 4096)) << 20) | uint64_t(uint32_t(z + 4096)); };
    for (size_t ci = 0; ci < chains.size(); ++ci) {
        const Chain& ch = chains[ci];
        double u[3] = {ch.b[0] - ch.a[0], ch.b[1] - ch.a[1], ch.b[2] - ch.a[2]};
        const double length = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        detail::norm(u);
        const double up[3] = {0, 0, 1};
        double w1[3], w2[3];
        detail::cross(u, up, w1);
        detail::norm(w1);
        detail::cross(u, w1, w2);
        const double step = s.link * 0.74;
        const int n = int(length / step) + 1;
        const double sa = s.link / 2 - s.wire, sb = s.width / 2 - s.wire, reach = s.wire + 0.3;
        for (int i = 0; i < n; ++i) {
            const double at = step * (i + 0.5);
            const double* w = i % 2 == 0 ? w1 : w2;
            const double centre[3] = {ch.a[0] + u[0] * at, ch.a[1] + u[1] * at, ch.a[2] + u[2] * at};
            for (int j = 0; j < 96; ++j) {
                const double th = 2.0 * kPi * j / 96.0, ct = std::cos(th), st = std::sin(th);
                double q[3];
                for (int k = 0; k < 3; ++k) q[k] = centre[k] + u[k] * sa * ct + w[k] * sb * st;
                for (int x = int(std::floor(q[0] - reach)); x <= int(std::ceil(q[0] + reach)); ++x)
                    for (int y = int(std::floor(q[1] - reach)); y <= int(std::ceil(q[1] + reach)); ++y)
                        for (int z = int(std::floor(q[2] - reach)); z <= int(std::ceil(q[2] + reach)); ++z) {
                            if (z < 0) continue;
                            const double dx = x + 0.5 - q[0], dy = y + 0.5 - q[1], dz = z + 0.5 - q[2];
                            if (dx * dx + dy * dy + dz * dz > reach * reach) continue;
                            const uint64_t kv = key(x, y, z);
                            if (!seen.insert(kv).second) continue;
                            int col;
                            if (z < 1) col = kFoot;
                            else if (ct > 0.55 && st > 0.2 && hash4(x, y, z, uint32_t(ci)) > 0.4) col = kGlint;
                            else col = i % 2 == 0 ? kLight : kLink;   // face-on links lighter than edge-on ones
                            out.push_back(Voxel{x, y, z, col});
                        }
            }
        }
    }
    return out;
}

// The drops off the chains at the middle of fade level `level` (1 to 8) of a fade of `fade_ms` (signed voxels): each chain drips
// from four places along it, each after its own delay; a drop that reaches the ground splashes for 70 ms.
inline std::vector<Voxel> drop_voxels(const Params& p, const std::vector<Chain>& chains, int level, double fade_ms) {
    std::vector<Voxel> out;
    const double tau = (level - 0.5) * fade_ms / kLevels;
    static const double kAlong[4] = {0.25, 0.45, 0.65, 0.85};
    for (size_t ci = 0; ci < chains.size(); ++ci) {
        const Chain& ch = chains[ci];
        for (int j = 0; j < 4; ++j) {
            const double delay = 140.0 * hash4(int(ci), j, 3, p.seed + 31u);
            double src[3];
            for (int k = 0; k < 3; ++k) src[k] = ch.a[k] + (ch.b[k] - ch.a[k]) * kAlong[j];
            if (src[2] < 1.5) continue;
            const int x = int(std::floor(src[0])), y = int(std::floor(src[1]));
            if (tau < delay) {
                out.push_back(Voxel{x, y, int(src[2]) - 1, kDrop});   // still forming under the link
                continue;
            }
            const double z = src[2] - 1 - 0.5 * kGravity * (tau - delay) * (tau - delay);
            if (z > 0.5) {
                out.push_back(Voxel{x, y, int(z), kDrop});
                out.push_back(Voxel{x, y, int(z) + 1, kDropTail});
            } else {
                const double land = delay + std::sqrt(2.0 * (src[2] - 1.5) / kGravity);
                if (tau - land < 70.0) {
                    out.push_back(Voxel{x + 1, y, 0, kDropTail});
                    out.push_back(Voxel{x - 1, y, 0, kDropTail});
                    out.push_back(Voxel{x, y + 1, 0, kDrop});
                    out.push_back(Voxel{x, y - 1, 0, kDrop});
                }
            }
        }
    }
    return out;
}

// Whether a link voxel is gone at fade level `level`: more drop out at each level, the same ones staying gone.
inline bool dropped(const Voxel& v, int level) { return level > 0 && hash4(v.x, v.y, v.z, 77) < 0.6 * double(level) / kLevels; }

// The opacity of the links and of the drops at a fade level (the preview's blend toward the background, as an opacity).
inline float link_alpha(int level) { return level ? float(1.0 - 0.92 * std::pow(double(level) / kLevels, 0.85)) : 1.0f; }
inline float drop_alpha(int level) { return float(1.0 - 0.4 * double(level) / kLevels); }

// Builds every level's faces on one box. False, with the reason, when the set is more than 1024 voxels across or a model has too
// many faces.
inline bool make_models(const Params& p, Models* out, std::string* why, bool open = false) {
    const Shape s = shape_of(p.rv, p.hv, p.count);
    if (2.0 * (s.reach + s.reach_jitter + s.width + 2.0) > kMaxAcross) {
        *why = "the chains are more than 1024 voxels across: give a larger voxel_size or a smaller creature";
        return false;
    }
    const std::vector<Chain> chains = geometry(p);
    const std::vector<Voxel> links = link_voxels(p, chains);
    std::vector<Voxel> drops[kLevels + 1];
    const double fade_ms = double(p.fade) * kTickMs;
    for (int lv = 1; lv <= kLevels; ++lv) drops[lv] = drop_voxels(p, chains, lv, fade_ms);
    int hx = 1, hy = 1, hz = 1;
    const auto grow = [&](const Voxel& v) {
        hx = std::max(hx, std::max(std::abs(v.x), std::abs(v.x + 1)) + 1);
        hy = std::max(hy, std::max(std::abs(v.y), std::abs(v.y + 1)) + 1);
        hz = std::max(hz, v.z + 1);
    };
    for (const Voxel& v : links) grow(v);
    for (int lv = 1; lv <= kLevels; ++lv)
        for (const Voxel& v : drops[lv])
            if (v.z >= 0) grow(v);
    if (2 * hx > kMaxAcross || 2 * hy > kMaxAcross || hz > kMaxAcross) {
        *why = "the chains are more than 1024 voxels across: give a larger voxel_size or a smaller creature";
        return false;
    }
    Models m;
    m.size[0] = 2 * hx;
    m.size[1] = 2 * hy;
    m.size[2] = hz;
    for (int lv = 0; lv <= kLevels; ++lv) {
        for (int part = 0; part < 2; ++part) {
            if (part == 1 && lv == 0) continue;
            ghost::Model g;
            for (int i = 0; i < 3; ++i) g.size[i] = m.size[i];
            g.rgb.assign(size_t(g.size[0]) * g.size[1] * g.size[2] * 3, 0);
            bool any = false;
            const auto put = [&](const Voxel& v) {
                if (v.z < 0) return;
                const int x = v.x + hx, y = v.y + hy;
                if (x < 0 || y < 0 || x >= g.size[0] || y >= g.size[1] || v.z >= g.size[2]) return;
                uint8_t* c = g.rgb.data() + 3 * (size_t(x) + size_t(g.size[0]) * (size_t(y) + size_t(g.size[1]) * size_t(v.z)));
                if (c[0] || c[1] || c[2]) return;
                for (int k = 0; k < 3; ++k) c[k] = uint8_t(std::lround(clamp01(p.ramp[v.col][k]) * 255.0f));
                if (!c[0] && !c[1] && !c[2]) c[0] = c[1] = c[2] = 1;
                any = true;
            };
            if (part == 0) {
                for (const Voxel& v : links)
                    if (!dropped(v, lv)) put(v);
            } else {
                for (const Voxel& v : drops[lv]) put(v);
            }
            ghost::Mesh& mesh = part == 0 ? m.links[lv] : m.drops[lv];
            if (any && !ghost::build_mesh(g, &mesh, why, open)) return false;
        }
    }
    *out = std::move(m);
    return true;
}

inline void Build::run() {
    ok = make_models(p, &m, &why);
    done.store(true, std::memory_order_release);
}

// ---- the time -----------------------------------------------------------------------------------------------------------------

// How far the chains reach up at `age` ticks: 0 to 1 + overshoot over the snap (fast, then slowing), back to 1 over the settle.
inline double rise_at(const Params& p, double age) {
    const double top = 1.0 + double(p.overshoot);
    if (age < double(p.snap)) {
        const double x = std::max(0.0, age / double(p.snap));
        return std::max(0.001, top * (1.0 - (1.0 - x) * (1.0 - x)));
    }
    const double x = std::min(1.0, (age - double(p.snap)) / double(p.settle));
    return top - double(p.overshoot) * x * x * (3.0 - 2.0 * x);
}

// The level drawn at `age` for a fade that starts at `fade_at` (below 0: none yet): 0 whole, 1 to 8 the fade, 9 gone.
inline int level_at(const Params& p, double age, double fade_at) {
    if (fade_at < 0 || age < fade_at) return 0;
    return 1 + int(std::floor((age - fade_at) / (double(p.fade) / kLevels)));
}

class Manager {
public:
    // The new id (1 or more), or 0 when kMaxSets are alive. With `build`, the models come from it once it is done (advance).
    uint32_t spawn(Params&& p, Models&& m, std::shared_ptr<Build> build = nullptr) {
        if (sets_.size() >= kMaxSets) return 0;
        Set s;
        s.id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        s.p = std::move(p);
        s.m = std::move(m);
        s.build = std::move(build);
        s.fade_at = s.p.life ? double(s.p.life) : -1.0;
        sets_.push_back(std::move(s));
        return sets_.back().id;
    }
    // The reasons of the builds that failed since the last call (their sets were dropped).
    std::vector<std::string> take_failures() {
        std::vector<std::string> out;
        out.swap(failures_);
        return out;
    }
    bool set(uint32_t id, const int64_t* units, float alpha) {
        Set* s = find(id);
        if (!s) return false;
        if (units)
            for (int i = 0; i < 3; ++i) s->p.units[i] = units[i];
        if (std::isfinite(alpha) && alpha >= 0.0f) s->p.alpha = clamp01(alpha);
        return true;
    }
    // Starts the fade now, unless it has started.
    bool end(uint32_t id) {
        Set* s = find(id);
        if (!s) return false;
        if (s->fade_at < 0 || s->fade_at > s->age) s->fade_at = s->age;
        return true;
    }
    bool cancel(uint32_t id) {
        for (size_t i = 0; i < sets_.size(); ++i)
            if (sets_[i].id == id) {
                sets_.erase(sets_.begin() + i);
                return true;
            }
        return false;
    }
    // Ages every set by `ms`, takes the models of the builds that are done, and drops the sets that are over or whose build failed.
    void advance(double ms) {
        for (auto& s : sets_) {
            s.age += ms / kTickMs;
            if (s.build && s.build->done.load(std::memory_order_acquire)) {
                if (s.build->ok) {
                    s.m = std::move(s.build->m);
                } else {
                    failures_.push_back(s.build->why);
                    s.failed = true;
                }
                s.build.reset();
            }
        }
        sets_.erase(std::remove_if(sets_.begin(), sets_.end(),
                                   [](const Set& s) { return s.failed || level_at(s.p, s.age, s.fade_at) > kLevels; }),
                    sets_.end());
    }
    void clear() { sets_.clear(); }
    size_t size() const { return sets_.size(); }
    bool empty() const { return sets_.empty(); }
    const std::vector<Set>& sets() const { return sets_; }
    Set* find(uint32_t id) {
        for (auto& s : sets_)
            if (s.id == id) return &s;
        return nullptr;
    }

private:
    std::vector<Set> sets_;
    std::vector<std::string> failures_;
    uint32_t next_id_ = 1;
};

}  // namespace chains
