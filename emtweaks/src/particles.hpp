// The game's own particles without the game: checking a definition, the table of presets, reading a console line, and the
// summary of what the game itself pushes. Nothing here touches the game, so the unit tests build it on its own (test_particles.cpp).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../api/emtweaks.h"

namespace vparticles {

constexpr double kUnitsPerBlock = 65536.0;
constexpr uint32_t kMaxPresets = 128;
constexpr size_t kMaxName = 63;
constexpr size_t kMaxGroups = 256;       // the trace keeps this many different records
constexpr float kMaxScale = 16.0f;
constexpr float kMaxSpreading = 64.0f;

inline bool finite(float v) { return std::isfinite(v); }

// The definition every command and preset starts from: the game's own hit effect (a bomb-type puff thrown up).
inline EmParticleDef defaults() {
    EmParticleDef d = {};
    d.size = sizeof d;
    d.type = EM_PARTICLE_BOMB;
    d.accel[2] = 10.0f;
    d.color[0] = d.color[1] = d.color[2] = d.color[3] = 1.0f;
    d.scale = 0.25f;
    d.count = 8;
    d.spreading = 3.0f;
    return d;
}

// False, with the reason, when the definition is not one the game can be given.
inline bool check(const EmParticleDef* d, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmParticleDef, spreading) + sizeof(float);
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    if (d->type > EM_PARTICLE_NO_GRAVITY) {
        *why = "type " + std::to_string(d->type) + " is not 0 to 4";
        return false;
    }
    for (int i = 0; i < 3; ++i)
        if (!finite(d->accel[i])) {
            *why = "accel is not a number";
            return false;
        }
    for (int i = 0; i < 4; ++i)
        if (!finite(d->color[i]) || d->color[i] < 0.0f || d->color[i] > 1.0f) {
            *why = "color is not 0 to 1";
            return false;
        }
    if (!finite(d->scale) || d->scale <= 0.0f || d->scale > kMaxScale) {
        *why = "scale is not above 0 and at most 16";
        return false;
    }
    if (d->count < 1 || d->count > EM_PARTICLE_COUNT_MAX) {
        *why = "count is not 1 to " + std::to_string(EM_PARTICLE_COUNT_MAX);
        return false;
    }
    if (!finite(d->spreading) || d->spreading < 0.0f || d->spreading > kMaxSpreading) {
        *why = "spreading is not 0 to 64";
        return false;
    }
    return true;
}

// A caller's definition may be built with an older header (a shorter `size`, longer than the version 1 fields in later versions):
// copies the bytes it has over zeros, so the struct is whole.
inline bool normalize(const EmParticleDef* d, EmParticleDef* out, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmParticleDef, spreading) + sizeof(float);
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    std::memset(out, 0, sizeof *out);
    std::memcpy(out, d, std::min<size_t>(d->size, sizeof *out));
    out->size = sizeof *out;
    return true;
}

inline bool valid_name(const std::string& n) {
    if (n.empty() || n.size() > kMaxName) return false;
    for (unsigned char c : n)
        if (c <= ' ' || c == 0x7f || c == '=') return false;
    return true;
}

// ---- a ring of particles ----------------------------------------------------------------------------------------------------
constexpr uint32_t kMinRingPoints = 3, kMaxRingPoints = 64;
constexpr float kMaxRingRadius = 64.0f, kMinRingTime = 0.05f, kMaxRingTime = 30.0f;

// The effects of a ring: `base` gives the type, colour, scale, count, spreading and a common `accel`. `center` is in blocks.
// Each point sits on the circle and adds to `accel` a vector of 2 r / t^2 towards the centre (time > 0) or away (time < 0). The
// game takes `accel` as the particles' starting velocity.
inline bool make_ring(const EmParticleDef& base, const double center[3], const float facing[3], float radius, uint32_t points, float time,
                      std::vector<EmParticleDef>* out, std::string* why) {
    if (!finite(radius) || radius < 0.1f || radius > kMaxRingRadius) {
        *why = "radius is not 0.1 to 64";
        return false;
    }
    if (points < kMinRingPoints || points > kMaxRingPoints) {
        *why = "points is not 3 to 64";
        return false;
    }
    if (!finite(time) || std::fabs(time) < kMinRingTime || std::fabs(time) > kMaxRingTime) {
        *why = "time is not 0.05 to 30 seconds (negative spreads out)";
        return false;
    }
    double n[3] = {facing[0], facing[1], facing[2]};
    const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!std::isfinite(len)) {
        *why = "facing is not a number";
        return false;
    }
    if (len < 1e-6) {
        n[0] = n[1] = 0;
        n[2] = 1;
    } else {
        for (double& c : n) c /= len;
    }
    // Two unit vectors in the ring's plane.
    const double h[3] = {std::fabs(n[2]) < 0.9 ? 0.0 : 1.0, 0.0, std::fabs(n[2]) < 0.9 ? 1.0 : 0.0};
    double u[3] = {h[1] * n[2] - h[2] * n[1], h[2] * n[0] - h[0] * n[2], h[0] * n[1] - h[1] * n[0]};
    const double ul = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    for (double& c : u) c /= ul;
    const double v[3] = {n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0]};
    const double accel = 2.0 * double(radius) / (double(time) * double(time));   // 2 r / t^2
    const double sign = time > 0 ? -1.0 : 1.0;                                    // inward is against the radial direction
    std::vector<EmParticleDef> v_out;
    v_out.reserve(points);
    for (uint32_t i = 0; i < points; ++i) {
        const double a = 6.283185307179586 * double(i) / double(points);
        double r[3];
        for (int k = 0; k < 3; ++k) r[k] = std::cos(a) * u[k] + std::sin(a) * v[k];
        EmParticleDef d = base;
        for (int k = 0; k < 3; ++k) {
            d.pos[k] = int64_t(std::llround((center[k] + r[k] * double(radius)) * kUnitsPerBlock));
            d.accel[k] = base.accel[k] + float(sign * accel * r[k]);
        }
        if (!check(&d, why)) return false;
        v_out.push_back(d);
    }
    *out = std::move(v_out);
    return true;
}

// ---- presets ---------------------------------------------------------------------------------------------------------------
struct Preset {
    std::string name;
    EmParticleDef def;
    bool builtin;
};

class Presets {
public:
    // The built-ins are the constants the game's own code writes at the places it spawns particles (mapping atlas, combat.md,
    // "Particles"); the colour and the acceleration are built by helpers there, so the built-ins take the hit effect's.
    Presets() {
        auto add = [&](const char* name, uint32_t type, float scale, uint32_t count, float spreading) {
            EmParticleDef d = defaults();
            d.type = type;
            d.scale = scale;
            d.count = count;
            d.spreading = spreading;
            list_.push_back({name, d, true});
        };
        add("vanilla.hit", EM_PARTICLE_BOMB, 0.5f, 8, 3.0f);            // cube::World::hitCreature, a hit with mode 0x1C
        add("vanilla.site_60d625", EM_PARTICLE_BOMB, 0.25f, 20, 3.0f);  // cube::World::update, an entity of type 0x90
        add("vanilla.site_611024", EM_PARTICLE_BOMB, 0.25f, 20, 8.0f);  // cube::World::update
        add("vanilla.site_6153ca", EM_PARTICLE_BOMB, 0.1f, 5, 3.0f);    // cube::World::update
    }
    // 1 saved, 0 refused (the reason in *why).
    bool define(const std::string& name, const EmParticleDef& d, std::string* why) {
        if (!valid_name(name)) {
            *why = "the name must be 1 to 63 characters without spaces";
            return false;
        }
        if (!check(&d, why)) return false;
        EmParticleDef stored = d;
        stored.size = sizeof stored;
        stored.pos[0] = stored.pos[1] = stored.pos[2] = 0;
        for (auto& p : list_) {
            if (p.name != name) continue;
            if (p.builtin) {
                *why = "'" + name + "' is a built-in preset and is read only";
                return false;
            }
            p.def = stored;
            return true;
        }
        if (list_.size() >= kMaxPresets) {
            *why = "there are " + std::to_string(kMaxPresets) + " presets already";
            return false;
        }
        list_.push_back({name, stored, false});
        return true;
    }
    const Preset* find(const std::string& name) const {
        for (const auto& p : list_)
            if (p.name == name) return &p;
        return nullptr;
    }
    size_t size() const { return list_.size(); }
    const Preset* at(size_t i) const { return i < list_.size() ? &list_[i] : nullptr; }

private:
    std::vector<Preset> list_;
};

// ---- reading a console line ---------------------------------------------------------------------------------------------------
inline std::vector<std::string> split_words(const char* s) {
    std::vector<std::string> out;
    for (s = s ? s : ""; *s;) {
        while (*s == ' ') ++s;
        const char* b = s;
        while (*s && *s != ' ') ++s;
        if (s > b) out.emplace_back(b, s);
    }
    return out;
}

// "1,0.5,0" into out[0..n); a comma or a space-free list. False when a number is missing or not a number.
inline bool parse_floats(const std::string& v, float* out, int n) {
    const char* s = v.c_str();
    for (int i = 0; i < n; ++i) {
        char* end = nullptr;
        out[i] = std::strtof(s, &end);
        if (end == s) return false;
        s = end;
        if (*s == ',') ++s;
    }
    return true;
}

// What `emtweaks:particle` was asked for. The definition comes from the preset (or the defaults) and the key=value words.
struct Request {
    EmParticleDef def = defaults();
    bool have_pos = false;           // pos=x,y,z given (blocks); else it is the player's, moved by `forward` and `up`
    double pos[3] = {0, 0, 0};
    double forward = 0.0, up = 0.0;  // blocks, from the player (with no pos=) or from pos=
    bool forward_set = false, up_set = false;
    std::string preset;              // the preset the line named, or empty
    std::string save;                // save=name: keep the result as a preset
    bool help = false, list = false;
    // `emtweaks:particle_ring`
    float radius = 3.0f, time = 1.0f;
    uint32_t points = 24;
    bool outward = false;
    float facing[3] = {0, 0, 1};
    bool facing_forward = false;   // facing=forward: the ring stands up and faces where the player looks
};

// `words` are the words of the line. `base` starts the definition when no preset is named. False, with the reason, when a word is
// not understood; nothing is half applied.
inline bool parse_request(const std::vector<std::string>& words, const Presets& presets, const EmParticleDef& base, Request* out,
                          std::string* why) {
    Request r;
    r.def = base;
    // The preset first, wherever it is on the line, so that the key=value words override it.
    for (const auto& w : words) {
        if (w.find('=') != std::string::npos) continue;
        if (w == "list") {
            r.list = true;
            continue;
        }
        if (w == "help") {
            r.help = true;
            continue;
        }
        if (w == "in" || w == "out") {
            r.outward = w == "out";
            continue;
        }
        if (!r.preset.empty()) {
            *why = "only one preset can be named ('" + r.preset + "' and '" + w + "')";
            return false;
        }
        const Preset* p = presets.find(w);
        if (!p) {
            *why = "no preset '" + w + "' (list shows them)";
            return false;
        }
        r.preset = w;
        r.def = p->def;
    }
    for (const auto& w : words) {
        const size_t eq = w.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = w.substr(0, eq), v = w.substr(eq + 1);
        float f[4] = {};
        bool ok = true;
        if (k == "type") {
            char* end = nullptr;
            const long t = std::strtol(v.c_str(), &end, 10);
            ok = end != v.c_str() && *end == 0 && t >= 0 && t <= 4;
            if (ok) r.def.type = uint32_t(t);
        } else if (k == "count") {
            char* end = nullptr;
            const long c = std::strtol(v.c_str(), &end, 10);
            ok = end != v.c_str() && *end == 0 && c >= 1 && c <= long(EM_PARTICLE_COUNT_MAX);
            if (ok) r.def.count = uint32_t(c);
        } else if (k == "scale") {
            ok = parse_floats(v, f, 1);
            r.def.scale = f[0];
        } else if (k == "spread" || k == "spreading") {
            ok = parse_floats(v, f, 1);
            r.def.spreading = f[0];
        } else if (k == "accel") {
            ok = parse_floats(v, f, 3);
            if (ok) std::memcpy(r.def.accel, f, sizeof(float) * 3);
        } else if (k == "color") {
            ok = parse_floats(v, r.def.color, 4);
        } else if (k == "pos") {
            if (v == "here") r.have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) r.pos[i] = f[i];
                r.have_pos = ok;
            }
        } else if (k == "up") {
            ok = parse_floats(v, f, 1);
            r.up = f[0];
            r.up_set = ok;
        } else if (k == "forward") {
            ok = parse_floats(v, f, 1);
            r.forward = f[0];
            r.forward_set = ok;
        } else if (k == "radius") {
            ok = parse_floats(v, f, 1);
            r.radius = f[0];
        } else if (k == "time") {
            ok = parse_floats(v, f, 1);
            r.time = f[0];
        } else if (k == "points") {
            char* end = nullptr;
            const long c = std::strtol(v.c_str(), &end, 10);
            ok = end != v.c_str() && *end == 0 && c >= long(kMinRingPoints) && c <= long(kMaxRingPoints);
            if (ok) r.points = uint32_t(c);
        } else if (k == "facing") {
            if (v == "up") {
                r.facing[0] = r.facing[1] = 0;
                r.facing[2] = 1;
                r.facing_forward = false;
            } else if (v == "forward") {
                r.facing_forward = true;
            } else {
                ok = parse_floats(v, r.facing, 3);
                r.facing_forward = false;
            }
        } else if (k == "save") {
            ok = valid_name(v);
            r.save = v;
        } else ok = false;
        if (!ok) {
            *why = "cannot read '" + w + "'";
            return false;
        }
    }
    *out = r;
    return true;
}

// ---- what the game pushes ---------------------------------------------------------------------------------------------------
// One record as the game wrote it, with the address after the call that pushed it.
struct Seen {
    uintptr_t ret;      // the return address of the push
    bool from_game;     // the call is inside the game's image (not the loader's own push of a mod's effect)
    uint32_t type, count;
    float scale, spreading, accel[3], color[4];
};

struct Group {
    uintptr_t ret = 0;
    bool from_game = false;
    uint32_t type = 0, count = 0;
    float scale = 0, spreading = 0, accel[3] = {}, color[4] = {};
    uint64_t seen = 0;
};

class Trace {
public:
    void note(const Seen& s) {
        ++total_;
        const long sc = std::lround(double(s.scale) * 1000.0), sp = std::lround(double(s.spreading) * 100.0);
        for (auto& g : groups_) {
            if (g.ret == s.ret && g.type == s.type && g.count == s.count && std::lround(double(g.scale) * 1000.0) == sc &&
                std::lround(double(g.spreading) * 100.0) == sp) {
                ++g.seen;
                std::memcpy(g.accel, s.accel, sizeof g.accel);   // the latest colour and acceleration of the group
                std::memcpy(g.color, s.color, sizeof g.color);
                return;
            }
        }
        if (groups_.size() >= kMaxGroups) {
            ++lost_;
            return;
        }
        Group g;
        g.ret = s.ret;
        g.from_game = s.from_game;
        g.type = s.type;
        g.count = s.count;
        g.scale = s.scale;
        g.spreading = s.spreading;
        std::memcpy(g.accel, s.accel, sizeof g.accel);
        std::memcpy(g.color, s.color, sizeof g.color);
        g.seen = 1;
        groups_.push_back(g);
    }
    void clear() {
        groups_.clear();
        total_ = lost_ = 0;
    }
    uint64_t total() const { return total_; }
    uint64_t lost() const { return lost_; }
    size_t group_count() const { return groups_.size(); }
    // The groups seen most often first.
    std::vector<Group> top(size_t n) const {
        std::vector<Group> v = groups_;
        std::stable_sort(v.begin(), v.end(), [](const Group& a, const Group& b) { return a.seen > b.seen; });
        if (v.size() > n) v.resize(n);
        return v;
    }

private:
    std::vector<Group> groups_;
    uint64_t total_ = 0, lost_ = 0;
};

// One line for a group: the call site (the address of the call instruction: the return address minus 5), then the record.
inline std::string format_group(const Group& g) {
    char b[320];
    char site[40];
    if (g.from_game) std::snprintf(site, sizeof site, "site 0x%06X", unsigned(g.ret - 5));
    else std::snprintf(site, sizeof site, "from a mod");
    std::snprintf(b, sizeof b, "%s: type %u, count %u, scale %.2f, spreading %.1f, accel %.1f,%.1f,%.1f, color %.2f,%.2f,%.2f,%.2f: seen %llu", site,
                  g.type, g.count, g.scale, g.spreading, g.accel[0], g.accel[1], g.accel[2], g.color[0], g.color[1], g.color[2], g.color[3],
                  (unsigned long long)g.seen);
    return b;
}

}  // namespace vparticles
