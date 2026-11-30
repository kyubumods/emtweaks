// Test of emtweaks' flakes (src/flakes.hpp): the checks of a definition, the size and shape of a piece, the motion, the landing, the
// colours and the end of an effect. No game needed. The doctest main is in test_shockwave.cpp; the test files build into one executable.
#include "doctest.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include "flakes.hpp"

using namespace flakes;

namespace {
EmFlakesDef base() {
    EmFlakesDef d = {};
    d.size = sizeof d;
    d.count = 40;
    d.color_count = 2;
    d.colors[0][0] = 1.0f;
    d.colors[1][2] = 1.0f;
    d.extent[0] = d.extent[1] = 0.6f;
    d.extent[2] = 0.8f;
    d.seed = 7;
    return d;
}
Effect made(const EmFlakesDef& d) {
    Effect e;
    std::string why;
    REQUIRE(make_params(&d, &e.p, &why));
    make_flakes(e.p, &e.flakes, &e.end);
    return e;
}
}  // namespace

TEST_CASE("flakes: a bad definition is refused, zeros take the defaults") {
    std::string why;
    Params p;
    EmFlakesDef d = base();
    REQUIRE(make_params(&d, &p, &why));
    CHECK(p.voxel == doctest::Approx(kDefaultVoxel));
    CHECK(p.cells_min == 5);
    CHECK(p.cells_max == 10);
    CHECK(p.gravity == doctest::Approx(kDefaultGravity));
    CHECK(!make_params(nullptr, &p, &why));
    d = base();
    d.size = 8;
    CHECK(!make_params(&d, &p, &why));
    d = base();
    d.count = 0;
    CHECK(!make_params(&d, &p, &why));
    d.count = EM_FLAKES_MAX_COUNT + 1;
    CHECK(!make_params(&d, &p, &why));
    d = base();
    d.color_count = 0;
    CHECK(!make_params(&d, &p, &why));
    d.color_count = EM_FLAKES_MAX_COLORS + 1;
    CHECK(!make_params(&d, &p, &why));
    d = base();
    d.colors[1][0] = 1.5f;
    CHECK(!make_params(&d, &p, &why));
    d = base();
    d.speed = NAN;
    CHECK(!make_params(&d, &p, &why));
    d = base();
    d.cells_min = 8;
    d.cells_max = 6;
    CHECK(!make_params(&d, &p, &why));
    d.cells_min = 1;
    d.cells_max = kMaxCells + 1;
    CHECK(!make_params(&d, &p, &why));
    d = base();
    d.gravity = -1.0f;
    d.drag = -1.0f;
    REQUIRE(make_params(&d, &p, &why));
    CHECK(p.gravity == 0.0f);
    CHECK(p.drag == 0.0f);
}

TEST_CASE("flakes: a piece is 3D and has 5 to 10 voxels in all") {
    const Effect e = made(base());
    std::set<int> sizes;
    for (const Flake& f : e.flakes) {
        CHECK(f.cells >= 5);
        CHECK(f.cells <= 10);
        for (int k = 0; k < 3; ++k) CHECK(f.across[k] >= 2);   // never flat
        CHECK(!f.faces.empty());
        CHECK(f.faces.size() <= f.cells * 6 - 2 * (f.cells - 1));   // joined: at least one shared face per voxel after the first
        sizes.insert(int(f.cells));
        for (const Face& q : f.faces)
            for (const auto& v : q.v)
                for (int k = 0; k < 3; ++k) CHECK(std::fabs(v[k]) <= 0.5 * f.across[k] * e.p.voxel + 1e-4);
    }
    CHECK(sizes.size() > 3);
}

TEST_CASE("flakes: they start on the surface, fly outward, and the same seed gives the same pieces") {
    EmFlakesDef d = base();
    d.lift = -1.0f;
    d.gravity = -1.0f;
    d.drag = -1.0f;
    const Effect a = made(d), b = made(d);
    REQUIRE(a.flakes.size() == 40);
    for (size_t i = 0; i < a.flakes.size(); ++i) {
        const Flake& f = a.flakes[i];
        const double r = f.p0[0] * f.p0[0] / 0.36 + f.p0[1] * f.p0[1] / 0.36 + f.p0[2] * f.p0[2] / 0.64;
        CHECK(r == doctest::Approx(1.0).epsilon(0.001));
        double o[3];
        flight(a.p, f, 0.1, o);
        CHECK(o[0] * o[0] / 0.36 + o[1] * o[1] / 0.36 + o[2] * o[2] / 0.64 > 1.0);
        CHECK(f.p0[0] == b.flakes[i].p0[0]);
        CHECK(f.faces.size() == b.flakes[i].faces.size());
    }
    d.seed = 8;
    CHECK(made(d).flakes[0].p0[0] != a.flakes[0].p0[0]);
}

TEST_CASE("flakes: every colour comes from the caller's list") {
    const Effect e = made(base());
    std::set<int> seen;
    for (const Flake& f : e.flakes)
        for (const Face& q : f.faces) {
            const bool red = q.rgb[0] == 255 && q.rgb[1] == 0 && q.rgb[2] == 0, blue = q.rgb[0] == 0 && q.rgb[1] == 0 && q.rgb[2] == 255;
            CHECK((red || blue));
            seen.insert(red ? 0 : 1);
        }
    CHECK(seen.size() == 2);
}

TEST_CASE("flakes: with a floor they land, rest on it and stop turning") {
    EmFlakesDef d = base();
    d.flags = EM_FLAKES_FLOOR;
    d.pos[2] = 1000000;
    d.floor_z = d.pos[2] - int64_t(0.8 * kUnitsPerBlock);
    d.life = 2.0f;
    const Effect e = made(d);
    int landed = 0;
    for (const Flake& f : e.flakes) {
        if (f.land < 0.0f) continue;
        ++landed;
        const double t = f.land + 0.01;
        if (t >= kShrinkFrom * f.life) continue;
        double c[3] = {}, m[3][3] = {}, c2[3] = {}, m2[3][3] = {}, s = 0;
        REQUIRE(place(e.p, f, t, c, m, &s));
        double low = 1e9;
        for (const Face& q : f.faces)
            for (const auto& v : q.v) low = std::min(low, c[2] + m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]);
        CHECK(low == doctest::Approx(e.p.floor + kFloorLift).epsilon(0.001));
        REQUIRE(place(e.p, f, std::min(t + 0.05, double(f.life) - 0.001), c2, m2, &s));
        CHECK(c2[0] == doctest::Approx(c[0]));
        CHECK(c2[1] == doctest::Approx(c[1]));
        CHECK(m2[0][0] == doctest::Approx(m[0][0]));
    }
    CHECK(landed > 30);
}

TEST_CASE("flakes: each shrinks to nothing and the effect ends after the last") {
    Manager m;
    Params p;
    std::string why;
    EmFlakesDef d = base();
    REQUIRE(make_params(&d, &p, &why));
    const uint32_t id = m.spawn(p);
    REQUIRE(id == 1);
    std::vector<Vertex> v;
    build_vertices(m.effects()[0], v);
    size_t faces = 0;
    for (const Flake& f : m.effects()[0].flakes) faces += f.faces.size();
    CHECK(v.size() == faces * 6);
    const Flake& f = m.effects()[0].flakes[0];
    CHECK(size_at(f, 0.0) == 1.0);
    CHECK(size_at(f, kShrinkFrom * f.life) == 1.0);
    CHECK(size_at(f, 0.9 * f.life) > 0.0);
    CHECK(size_at(f, 0.9 * f.life) < 1.0);
    CHECK(size_at(f, f.life) == 0.0);
    const double end = m.effects()[0].end;
    m.advance((end - 0.01) * 1000.0);
    CHECK(m.size() == 1);
    m.advance(20.0);
    CHECK(m.empty());
}

TEST_CASE("flakes: the limit of effects, cancel and clear") {
    Manager m;
    Params p;
    std::string why;
    EmFlakesDef d = base();
    d.count = 1;
    REQUIRE(make_params(&d, &p, &why));
    uint32_t last = 0;
    for (uint32_t i = 0; i < kMaxEffects; ++i) last = m.spawn(p);
    CHECK(last == kMaxEffects);
    CHECK(m.spawn(p) == 0);
    CHECK(m.cancel(last));
    CHECK(!m.cancel(last));
    CHECK(m.size() == kMaxEffects - 1);
    m.clear();
    CHECK(m.empty());
}
