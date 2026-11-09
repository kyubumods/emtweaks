// Test of emtweaks' shockwave (change add-particle-effects, task 4.1). No game needed: src/shockwave.hpp has no game or
// Direct3D access. Each TEST_CASE names the spec scenario it checks.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "shockwave.hpp"

using namespace shockwave;

namespace {

EmShockwaveDef def() {
    EmShockwaveDef d = {};
    d.size = sizeof d;
    d.facing[2] = 1.0f;
    d.inner_radius = 1.0f;
    d.thickness = 0.5f;
    d.expansion = 0.25f;
    d.life_ticks = 40;
    d.color[0] = 1.0f;
    d.color[1] = 0.5f;
    d.color[2] = 0.25f;
    d.color[3] = 0.8f;
    return d;
}

Params params(const EmShockwaveDef& d) {
    Params p;
    std::string why;
    REQUIRE_MESSAGE(make_params(&d, &p, &why), why);
    return p;
}

float distance_from_axis(const Vertex& v, const float n[3]) {
    const float along = v.x * n[0] + v.y * n[1] + v.z * n[2];
    const float px = v.x - along * n[0], py = v.y - along * n[1], pz = v.z - along * n[2];
    return std::sqrt(px * px + py * py + pz * pz);
}

}  // namespace

TEST_CASE("shockwave-effect: the parameters are read and checked") {
    // covers: shockwave-effect/The parameters
    EmShockwaveDef d = def();
    d.pos[0] = 65536 * 10;
    d.pos[1] = -65536 * 3;
    d.pos[2] = 65536 * 2 + 32768;
    d.facing[0] = 0;
    d.facing[1] = 0;
    d.facing[2] = 4.0f;   // any length
    Params p = params(d);
    CHECK(p.pos[0] == 10.0);
    CHECK(p.pos[1] == -3.0);
    CHECK(p.pos[2] == 2.5);
    CHECK(p.facing[2] == doctest::Approx(1.0f));
    CHECK(p.inner_radius == 1.0f);
    CHECK(p.life_ticks == 40);

    // a zero facing means up; the thickness has a floor; the life a floor and a ceiling; the colour is clamped
    d = def();
    d.facing[2] = 0;
    d.thickness = 0.0f;
    d.life_ticks = 0;
    d.color[0] = 2.0f;
    d.color[3] = -1.0f;
    d.inner_radius = -3.0f;
    p = params(d);
    CHECK(p.facing[0] == 0.0f);
    CHECK(p.facing[1] == 0.0f);
    CHECK(p.facing[2] == 1.0f);
    CHECK(p.thickness == kMinThickness);
    CHECK(p.life_ticks == 1);
    CHECK(p.color[0] == 1.0f);
    CHECK(p.color[3] == 0.0f);
    CHECK(p.inner_radius == 0.0f);
    d.life_ticks = 1000000;
    CHECK(params(d).life_ticks == kMaxLifeTicks);

    // refused: a NULL definition, a size below version 1's fields, a field that is not a number
    std::string why;
    Params out;
    CHECK_FALSE(make_params(nullptr, &out, &why));
    d = def();
    d.size = 16;
    CHECK_FALSE(make_params(&d, &out, &why));
    CHECK(why == "def->size is 16, below " + std::to_string(offsetof(EmShockwaveDef, color) + 16));
    d = def();
    d.expansion = NAN;
    CHECK_FALSE(make_params(&d, &out, &why));
    CHECK(why == "a field is not a number");
    d = def();
    d.color[1] = INFINITY;
    CHECK_FALSE(make_params(&d, &out, &why));
}

TEST_CASE("shockwave-effect: expansion") {
    // covers: shockwave-effect/Expansion
    const Params p = params(def());
    CHECK(inner_at(p, 0) == doctest::Approx(1.0f));
    CHECK(outer_at(p, 0) == doctest::Approx(1.5f));
    CHECK(inner_at(p, 4) == doctest::Approx(2.0f));
    CHECK(outer_at(p, 4) == doctest::Approx(2.5f));

    // a shrinking ring never goes below 0 and ends when its outer radius does
    EmShockwaveDef d = def();
    d.expansion = -0.5f;
    d.life_ticks = 100;
    const Params s = params(d);
    CHECK(inner_at(s, 4) == 0.0f);
    CHECK(outer_at(s, 4) == doctest::Approx(0.0f));
    CHECK(alive_at(s, 2));
    CHECK_FALSE(alive_at(s, 4));
}

TEST_CASE("shockwave-effect: fade") {
    // covers: shockwave-effect/Fade
    EmShockwaveDef d = def();
    d.fade_on_tick = 10;
    d.fade_speed = 0.1f;
    const Params p = params(d);
    CHECK(alpha_at(p, 0) == doctest::Approx(0.8f));
    CHECK(alpha_at(p, 10) == doctest::Approx(0.8f));
    CHECK(alpha_at(p, 15) == doctest::Approx(0.4f));
    CHECK(alpha_at(p, 20) == 0.0f);
    CHECK(alive_at(p, 19));
    CHECK_FALSE(alive_at(p, 20));

    // no fade speed: the alpha does not move whatever fade_on_tick says
    d.fade_speed = 0.0f;
    CHECK(alpha_at(params(d), 30) == doctest::Approx(0.8f));
}

TEST_CASE("shockwave-effect: life") {
    // covers: shockwave-effect/Life
    EmShockwaveDef d = def();
    d.life_ticks = 30;
    Manager m;
    REQUIRE(m.spawn(params(d)) == 1);
    m.advance(29 * kTickMs);
    CHECK(m.size() == 1);
    CHECK(alpha_at(m.effects()[0].p, m.effects()[0].age) == doctest::Approx(0.8f));
    m.advance(2 * kTickMs);
    CHECK(m.empty());
}

TEST_CASE("shockwave-effect: the ring's triangles lie in the plane of the facing") {
    // covers: shockwave-effect/A shockwave is a flat ring drawn in the 3D world (the geometry half)
    const float facings[][3] = {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}, {0.5f, 0.5f, 0.7f}, {0, 0, -1}, {-0.3f, 0.9f, 0.1f}};
    for (const auto& f : facings) {
        EmShockwaveDef d = def();
        d.facing[0] = f[0];
        d.facing[1] = f[1];
        d.facing[2] = f[2];
        const Params p = params(d);
        std::vector<Vertex> v(kRingVertices);
        REQUIRE(build_ring(p, 0.0, v.data()));
        const float* n = p.facing;
        float lo = 1e9f, hi = 0.0f;
        for (const Vertex& x : v) {
            // every vertex is in the plane through the centre with normal n ...
            CHECK(std::fabs(x.x * n[0] + x.y * n[1] + x.z * n[2]) < 1e-4f);
            // ... and on the inner or the outer circle
            const float r = distance_from_axis(x, n);
            if (std::fabs(r - 1.0f) > 1e-3f) CHECK(r == doctest::Approx(1.5f).epsilon(1e-3));
            lo = std::fmin(lo, r);
            hi = std::fmax(hi, r);
        }
        CHECK(lo == doctest::Approx(1.0f).epsilon(1e-3));
        CHECK(hi == doctest::Approx(1.5f).epsilon(1e-3));
    }
}

TEST_CASE("shockwave-effect: the ring's colour and invisible rings") {
    // covers: shockwave-effect/The parameters (the colour), shockwave-effect/Fade (nothing is drawn when it is gone)
    EmShockwaveDef d = def();
    const Params p = params(d);
    std::vector<Vertex> v(kRingVertices);
    REQUIRE(build_ring(p, 0.0, v.data()));
    CHECK(v[0].argb == 0xCCFF8040u);   // alpha 0.8 -> 204; red 255; green 0.5 -> 128; blue 0.25 -> 64
    d.fade_speed = 1.0f;
    d.fade_on_tick = 0;
    CHECK_FALSE(build_ring(params(d), 1.0, v.data()));
}

TEST_CASE("shockwave-effect: the interface's limits") {
    // covers: shockwave-effect/Too many, shockwave-effect/Spawn and cancel
    Manager m;
    const Params p = params(def());
    for (uint32_t i = 0; i < kMaxEffects; ++i) REQUIRE(m.spawn(p) != 0);
    CHECK(m.spawn(p) == 0);
    CHECK(m.size() == kMaxEffects);
    const uint32_t first = m.effects().front().id;
    CHECK(m.cancel(first));
    CHECK_FALSE(m.cancel(first));
    CHECK(m.size() == kMaxEffects - 1);
    CHECK(m.spawn(p) != 0);   // there is room again, and ids do not repeat
    CHECK(m.effects().back().id != first);
    m.clear();
    CHECK(m.empty());
}

TEST_CASE("pixel ring: square cells inside the ring, none outside, a thin ring is one cell wide") {
    using namespace shockwave;
    EmShockwaveDef d = {};
    d.size = sizeof d;
    d.facing[2] = 1;
    d.inner_radius = 2.0f;
    d.thickness = 1.0f;
    d.life_ticks = 10;
    d.color[3] = 1;
    d.pixel_size = 0.25f;
    Params p;
    std::string why;
    REQUIRE(make_params(&d, &p, &why));
    CHECK(p.pixel_size == doctest::Approx(0.25f));
    std::vector<Vertex> v;
    REQUIRE(build_pixel_ring(p, 0, v));
    CHECK(v.size() % 6 == 0);
    for (const auto& q : v) {
        const double r = std::sqrt(double(q.x) * q.x + double(q.y) * q.y);
        CHECK(r < 3.0 + 0.25 * 1.5);
        CHECK(r > 2.0 - 0.25 * 1.5);
        CHECK(q.z == 0.0f);
    }
    // smooth when asked, and the default applies to a table that ends before the field
    d.pixel_size = -1.0f;
    REQUIRE(make_params(&d, &p, &why, 0.5f));
    CHECK(p.pixel_size == 0.0f);
    d.pixel_size = 0.0f;
    REQUIRE(make_params(&d, &p, &why, 0.5f));
    CHECK(p.pixel_size == doctest::Approx(0.5f));
    d.size = offsetof(EmShockwaveDef, pixel_size);
    d.pixel_size = 3.0f;
    REQUIRE(make_params(&d, &p, &why, 0.5f));
    CHECK(p.pixel_size == doctest::Approx(0.5f));
    // a huge ring gets larger cells instead of a huge list
    d.size = sizeof d;
    d.inner_radius = 200.0f;
    d.pixel_size = 0.1f;
    REQUIRE(make_params(&d, &p, &why));
    REQUIRE(build_pixel_ring(p, 0, v));
    CHECK(v.size() < 6u * 96u * 96u);
}
