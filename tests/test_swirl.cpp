// Test of emtweaks' swirl (src/swirl.hpp; change add-skills-unleashed, the Fire Mage's embers and summon, 2026-10-18): a definition
// checked, the two models built as the Animator preview built its stand-ins (make_fx_models.py), the way (the height and the exact
// turn of a spin that changes), the growing and the placement, and the manager. No game needed. The doctest main is in
// test_shockwave.cpp; build the files into one executable (RECIPES.md).
#include "doctest.h"
#include <thread>
#include <memory>

#include <cmath>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "swirl.hpp"

using namespace swirl;

namespace {

EmSwirlDef def(uint32_t style = EM_SWIRL_EMBERS) {
    EmSwirlDef d = {};
    d.size = sizeof d;
    d.style = style;
    d.radius = style == EM_SWIRL_SPARKS ? 16 * kDefaultVoxel : 8 * kDefaultVoxel;   // the preview's rings
    d.spin = -300.0f;
    return d;
}

Params params(const EmSwirlDef& d) {
    Params p;
    std::string why;
    REQUIRE_MESSAGE(make_params(&d, &p, &why), why);
    return p;
}

bool refused(const EmSwirlDef& d, const char* part) {
    Params p;
    std::string why;
    if (make_params(&d, &p, &why)) return false;
    return why.find(part) != std::string::npos;
}

ghost::Model model(const EmSwirlDef& d) {
    ghost::Model m;
    build_model(params(d), &m);
    return m;
}

using Rgb = std::tuple<int, int, int>;
Rgb at(const ghost::Model& m, int x, int y, int z) {
    const uint8_t* v = m.voxel(x, y, z);
    return Rgb{v[0], v[1], v[2]};
}
Rgb ramp(int i) {
    return Rgb{int(std::lround(kFireRamp[i][0] * 255)), int(std::lround(kFireRamp[i][1] * 255)), int(std::lround(kFireRamp[i][2] * 255))};
}

}  // namespace

TEST_CASE("swirl: a definition is checked; zeros mean their defaults") {
    EmSwirlDef d = def();
    d.size = 8;
    CHECK(refused(d, "def->size"));
    d = def();
    d.spin = NAN;
    CHECK(refused(d, "not a number"));
    d = def();
    d.style = 2;
    CHECK(refused(d, "style"));
    d = def();
    d.points = kMaxPoints + 1;
    CHECK(refused(d, "points"));
    d = def();
    d.radius = 0.0f;
    CHECK(refused(d, "radius"));
    d = def();
    d.voxel_size = 2.0f;
    CHECK(refused(d, "voxel_size"));
    d = def();
    d.radius = 20.0f;   // 233 voxels of 0.086: more than 256 across
    CHECK(refused(d, "voxels across"));
    d = def();
    d.spin_end = 4000.0f;
    CHECK(refused(d, "spin"));
    d = def();
    d.tail_degrees = 200.0f;
    CHECK(refused(d, "tail_degrees"));

    const Params e = params(def()), s = params(def(EM_SWIRL_SPARKS));
    CHECK(e.points == kDefaultEmbers);
    CHECK(s.points == kDefaultSparks);
    CHECK(e.voxel == kDefaultVoxel);
    CHECK(e.tail_degrees == kDefaultEmberTail);
    CHECK(s.tail_degrees == kDefaultSparkTail);
    CHECK(e.ramp[0][1] == kFireRamp[0][1]);   // no colours: the preview's fire
    CHECK(e.alpha == 1.0f);
    CHECK(e.scale == 1.0f);
    CHECK(e.axis[2] == 1.0);                  // all zero is up
    CHECK(e.keys.size() == 1);                // no travel: the start holds
}

TEST_CASE("swirl: the embers are the preview's: cubes of 2 by turns yellow, orange, amber, red on a wave, three sparks behind") {
    const ghost::Model m = model(def());
    // fm-embers.cub was 19 x 19 x 7 for a ring of 8 voxels; here the box has the margin of the sparks' (two more each way), the
    // ring in its middle all the same
    CHECK(m.size[0] == 23);
    CHECK(m.size[1] == 23);
    CHECK(m.size[2] == 7);
    const int c = 11;
    // the first ember at angle 0: x0 = c + 8, the wave at 3 + round(2 sin 0) = 3, yellow
    for (int dx = 0; dx < 2; ++dx)
        for (int dy = 0; dy < 2; ++dy)
            for (int dz = 0; dz < 2; ++dz) CHECK(at(m, c + 8 + dx, c + dy, 3 + dz) == ramp(1));
    // the second at 45 degrees rides the wave's top (z 5) in orange, the third at 90 at its middle in amber, the fourth at 135
    // at its bottom (z 1) in red
    CHECK(at(m, c + 6, c + 6, 5) == ramp(3));
    CHECK(at(m, c + 0, c + 8, 3) == ramp(2));
    CHECK(at(m, c - 6, c + 6, 1) == ramp(4));
    // the first one's sparks at 14, 24 and 33 degrees behind it (a clockwise ring trails at larger angles): orange, red, dark red
    const double deg[3] = {14, 24, 33};
    for (int k = 0; k < 3; ++k) {
        const double a = deg[k] * kPi / 180.0;
        const int x = c + int(std::lround(8 * std::cos(a))), y = c + int(std::lround(8 * std::sin(a)));
        CHECK(at(m, x, y, 3 + (k % 2)) == ramp(3 + k));
    }
    // a ring turning the other way trails the other way
    EmSwirlDef d = def();
    d.spin = 300.0f;
    const ghost::Model n = model(d);
    const double a = -24.0 * kPi / 180.0;
    CHECK(n.solid(c + int(std::lround(8 * std::cos(a))), c + int(std::lround(8 * std::sin(a))), 4));
    CHECK_FALSE(n.solid(c + int(std::lround(8 * std::cos(-a))), c + int(std::lround(8 * std::sin(-a))), 4));
}

TEST_CASE("swirl: the sparks are the preview's: a white core in yellow and amber, a trail that thins, cools and breaks up") {
    const ghost::Model m = model(def(EM_SWIRL_SPARKS));
    CHECK(m.size[0] == 2 * (16 + 3) + 1);   // fm-points.cub: 39 x 39 x 3
    CHECK(m.size[2] == 3);
    const int c = 19;
    CHECK(at(m, c + 16, c, 1) == ramp(0));       // the core
    CHECK(at(m, c + 15, c, 1) == ramp(1));       // a face
    CHECK(at(m, c + 15, c + 1, 0) == ramp(2));   // a corner
    CHECK(at(m, c - 16, c, 1) == ramp(0));       // the second point, opposite
    // the trail: one voxel a step over 75 degrees (21 steps at a radius of 16), yellow, then cooler, dark at its end; the preview
    // trail broke up on the same steps (its hash, seed 0)
    std::map<int, Rgb> trail;
    int kept = 0;
    for (int k = 1; k <= 21; ++k) {
        const double f = k / 21.0, a = 75.0 * f * kPi / 180.0;
        const int x = c + int(std::lround(16 * std::cos(a))), y = c + int(std::lround(16 * std::sin(a)));
        if (f > 0.55 && hash01(uint32_t(k), 0, 0) < f - 0.35) {
            CHECK_FALSE(m.solid(x, y, 1));
            continue;
        }
        ++kept;
        CHECK(m.solid(x, y, 1));
        trail[k] = at(m, x, y, 1);
    }
    CHECK(kept < 21);   // it has broken up somewhere
    CHECK(trail.begin()->second == ramp(1));
    CHECK(trail.rbegin()->second == ramp(5));
    // the same seed builds the same model; a larger ring keeps its voxels and grows its trail
    CHECK(model(def(EM_SWIRL_SPARKS)).rgb == m.rgb);
    EmSwirlDef big = def(EM_SWIRL_SPARKS);
    big.radius = 48 * kDefaultVoxel;
    const ghost::Model b = model(big);
    CHECK(b.size[0] == 2 * (48 + 3) + 1);
    int solid_small = 0, solid_big = 0;
    for (size_t i = 0; i < m.rgb.size(); i += 3) solid_small += m.rgb[i] || m.rgb[i + 1] || m.rgb[i + 2];
    for (size_t i = 0; i < b.rgb.size(); i += 3) solid_big += b.rgb[i] || b.rgb[i + 1] || b.rgb[i + 2];
    CHECK(solid_big * 2 > 3 * solid_small);   // 195 voxels against 95
}

TEST_CASE("swirl: the travel goes from the start height to the end and holds; the turn is the spin's exact sum") {
    EmSwirlDef d = def(EM_SWIRL_SPARKS);
    d.height = 6.0f;
    d.height_end = 0.0f;
    d.spin = 100.0f;
    d.spin_end = 300.0f;
    d.travel_ticks = 75;   // 1.5 s
    const Params p = params(d);
    CHECK(height_at(p, 0) == doctest::Approx(6.0));
    CHECK(height_at(p, 37.5) == doctest::Approx(3.0));   // smooth: halfway at half the time
    CHECK(height_at(p, 75) == doctest::Approx(0.0));
    CHECK(height_at(p, 500) == doctest::Approx(0.0));
    CHECK(angle_at(p, 75) == doctest::Approx(300.0));    // 1.5 s at a spin going straight from 100 to 300
    CHECK(angle_at(p, 125) == doctest::Approx(600.0));   // then 300 a second
    double last = 7;
    for (int t = 0; t <= 90; ++t) {
        CHECK(height_at(p, t) <= last + 1e-12);
        last = height_at(p, t);
    }
    d.ease = EM_SWIRL_EASE_IN;
    CHECK(height_at(params(d), 37.5) == doctest::Approx(4.5));   // slow first
    d.ease = EM_SWIRL_EASE_OUT;
    CHECK(height_at(params(d), 37.5) == doctest::Approx(1.5));   // fast first
}

TEST_CASE("swirl: placed on its axis and turned; a growing one takes its fades in its size, another in its opacity") {
    EmSwirlDef d = def();
    d.spin = 90.0f;     // a quarter turn a second
    d.height = 2.0f;
    const Params p = params(d);
    const double base[3] = {10, 20, 30};
    Placement pl;
    place(p, 50, base, &pl);
    CHECK(pl.centre[2] == doctest::Approx(32.0));
    CHECK(pl.m[0][0] == doctest::Approx(0.0).epsilon(1e-9));   // the model's x turned to north
    CHECK(pl.m[1][0] == doctest::Approx(1.0));
    CHECK(pl.voxel == doctest::Approx(kDefaultVoxel));
    // upside down: the model's z goes down and its y south, as the preview's inner ring (rot_x 180)
    d.axis[2] = -1.0f;
    place(params(d), 0, base, &pl);
    CHECK(pl.m[2][2] == doctest::Approx(-1.0));
    CHECK(pl.m[1][1] == doctest::Approx(-1.0));
    CHECK(pl.m[0][0] == doctest::Approx(1.0));
    // the fades
    d = def();
    d.fade_in_ticks = 10;
    d.life_ticks = 100;
    d.fade_out_ticks = 10;
    d.scale = 1.2f;
    const Params faded = params(d);
    d.grow = 1;
    const Params grown = params(d);
    CHECK(fade_at(faded, 0) == 0.0f);
    CHECK(size_at(faded, 0) == doctest::Approx(1.2));
    CHECK(fade_at(grown, 0) == 1.0f);
    CHECK(size_at(grown, 0) == doctest::Approx(0.0));
    CHECK(size_at(grown, 5) == doctest::Approx(1.2 * 0.75));   // fast, then slowing
    CHECK(size_at(grown, 50) == doctest::Approx(1.2));
    CHECK(size_at(grown, 95) == doctest::Approx(0.6));         // shrinking out, smooth
    CHECK(size_at(grown, 100) == doctest::Approx(0.0));
}

TEST_CASE("swirl: the mesh is small; the manager moves, scales, ends with a shrink, and drops what is over") {
    ghost::Mesh mesh;
    int layers = 0;
    std::string why;
    REQUIRE(make_mesh(params(def()), &mesh, &layers, &why));
    CHECK(layers == 7);
    CHECK(mesh.faces() > 8 * 6);
    CHECK(mesh.faces() < 2000);
    Manager m;
    EmSwirlDef d = def();
    d.life_ticks = 100;
    const uint32_t id = m.spawn(params(d), ghost::Mesh(mesh), layers);
    CHECK(id == 1);
    const int64_t pos[3] = {65536, 0, 0};
    const float axis[3] = {0, 0, 0};
    CHECK(m.set(id, pos, axis, 1.2f, 0.5f));
    CHECK(m.find(id)->p.units[0] == 65536);
    CHECK(m.find(id)->p.scale == 1.2f);
    CHECK(m.find(id)->p.alpha == 0.5f);
    CHECK(m.set(id, nullptr, nullptr, -1.0f, -1.0f));
    CHECK(m.find(id)->p.scale == 1.2f);
    CHECK(m.find(id)->p.alpha == 0.5f);
    m.advance(200);   // 10 ticks
    CHECK(m.end(id, 10));
    CHECK(m.find(id)->p.life_ticks == 20);
    m.advance(200);
    CHECK(m.empty());
    CHECK_FALSE(m.end(id, 5));
    for (uint32_t i = 0; i < kMaxSwirls; ++i) CHECK(m.spawn(params(def()), ghost::Mesh(mesh), layers) != 0);
    CHECK(m.spawn(params(def()), ghost::Mesh(mesh), layers) == 0);
    m.clear();
    CHECK(m.empty());
}

TEST_CASE("swirl: a tilt lifts each tail along the axis behind its point, so the points lean down; the box grows round them") {
    EmSwirlDef d = def(EM_SWIRL_SPARKS);
    d.tilt_degrees = 30.0f;
    const Params p = params(d);
    // 75 degrees of a ring of 16 voxels is 20.9 voxels of tail; at 30 degrees it climbs 12.1: 13 layers more above and below
    CHECK(tilt_layers(16.0, 75.0f, 30.0f) == 13);
    const ghost::Model m = model(d);
    REQUIRE(m.size[2] == 3 + 2 * 13);
    const int c = 19, lift = 13;
    CHECK(at(m, c + 16, c, lift + 1) == ramp(0));   // the core, in the middle of the box
    int last_z = lift + 1, climbed = 0;
    for (int k = 1; k <= 21; ++k) {
        const double f = k / 21.0, a = 75.0 * f * kPi / 180.0;
        const int x = c + int(std::lround(16 * std::cos(a))), y = c + int(std::lround(16 * std::sin(a)));
        const int z = lift + 1 + int(std::lround(16 * a * std::tan(30.0 * kPi / 180.0)));
        if (f > 0.55 && hash01(uint32_t(k), 0, 0) < f - 0.35) continue;
        CHECK(m.solid(x, y, z));
        CHECK(z >= last_z);   // never back down
        last_z = z;
        climbed = z - (lift + 1);
    }
    CHECK(climbed >= 11);
    // a negative tilt lowers the tails instead; the points stay in the middle
    d.tilt_degrees = -30.0f;
    const ghost::Model n = model(d);
    CHECK(n.size[2] == m.size[2]);
    CHECK(at(n, c + 16, c, lift + 1) == ramp(0));
    const double a = 75.0 * (1.0 / 21.0) * kPi / 180.0;
    CHECK(n.solid(c + int(std::lround(16 * std::cos(a))), c + int(std::lround(16 * std::sin(a))), lift + 1 - int(std::lround(16 * a * std::tan(30.0 * kPi / 180.0)))));
    // the embers tilt too
    EmSwirlDef e = def();
    e.tilt_degrees = 45.0f;
    CHECK(model(e).size[2] > base_layers(EM_SWIRL_EMBERS));
    // refused: too steep, or too high a box; a caller of before the tilt gets none
    d.tilt_degrees = 85.0f;
    CHECK(refused(d, "tilt_degrees"));
    d.tilt_degrees = 80.0f;
    d.radius = 10.0f;
    d.voxel_size = 0.1f;
    CHECK(refused(d, "voxels high"));
    d = def(EM_SWIRL_SPARKS);
    d.tilt_degrees = 30.0f;
    d.size = uint32_t(offsetof(EmSwirlDef, tilt_degrees));
    CHECK(params(d).tilt == 0.0f);
}

TEST_CASE("swirl: built on a worker thread, a swirl has no faces until the build is done, then the same model and faces") {
    const Params p = params(def());
    ghost::Mesh direct;
    int direct_layers = 0;
    std::string why;
    REQUIRE_MESSAGE(make_mesh(p, &direct, &direct_layers, &why), why);

    auto build = std::make_shared<Build>();
    build->p = p;
    Manager m;
    Params q = p;
    const uint32_t id = m.spawn(std::move(q), {}, 1, build);
    REQUIRE(id == 1);
    m.advance(kTickMs);
    CHECK(m.find(id)->build != nullptr);                // not done: nothing taken
    CHECK(m.find(id)->mesh.verts.empty());

    std::thread worker([build] { build->run(); });
    worker.join();
    m.advance(kTickMs);
    REQUIRE(m.find(id) != nullptr);
    CHECK(m.find(id)->build == nullptr);
    CHECK(m.find(id)->mesh.dirs == direct.dirs);
    CHECK(m.find(id)->layers == direct_layers);
    CHECK(m.take_failures().empty());
    // end and cancel work while a swirl is still being built
    auto later = std::make_shared<Build>();
    later->p = p;
    Params r = p;
    const uint32_t id2 = m.spawn(std::move(r), {}, 1, later);
    CHECK(m.end(id2, 10));
    CHECK(m.cancel(id2));
}

TEST_CASE("swirl: a build that fails drops its swirl at the next advance and says why") {
    Params p = params(def());
    auto build = std::make_shared<Build>();
    build->p = p;
    Manager m;
    REQUIRE(m.spawn(std::move(p), {}, 1, build) == 1);
    build->ok = false;
    build->why = "refused for the test";
    build->done.store(true, std::memory_order_release);
    m.advance(kTickMs);
    CHECK(m.empty());
    const auto failures = m.take_failures();
    REQUIRE(failures.size() == 1);
    CHECK(failures[0] == "refused for the test");
}
