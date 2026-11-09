// Test of emtweaks' circle (src/circle.hpp; change add-skills-unleashed, the Fire Mage's circle, 2026-10-18): the two models built
// from numbers (a larger radius gives more voxels of the same size), the timing, the placement and the manager. No game needed. The
// doctest main is in test_shockwave.cpp; build the files into one executable (RECIPES.md).
#include "doctest.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "circle.hpp"

using namespace circle;

namespace {

EmCircleDef def() {
    EmCircleDef d = {};
    d.size = sizeof d;
    d.radius = 2.0f;
    d.voxel_size = 0.0625f;   // 32 voxels to the middle of the line
    d.flame_height = 4;
    d.star_points = 5;
    d.ring_color[0] = 0.8f; d.ring_color[1] = 0.1f; d.ring_color[2] = 0.05f;
    d.flame_color[0] = 1.0f; d.flame_color[1] = 0.8f; d.flame_color[2] = 0.3f;
    d.star_color[0] = 1.0f; d.star_color[1] = 0.6f; d.star_color[2] = 0.1f;
    return d;
}

Params params(const EmCircleDef& d) {
    Params p;
    std::string why;
    REQUIRE_MESSAGE(make_params(&d, &p, &why), why);
    return p;
}

Models models(const EmCircleDef& d) {
    Models m;
    build_models(params(d), &m);
    return m;
}

size_t solid_count(const ghost::Model& m) {
    size_t n = 0;
    for (int z = 0; z < m.size[2]; ++z)
        for (int y = 0; y < m.size[1]; ++y)
            for (int x = 0; x < m.size[0]; ++x) n += m.solid(x, y, z);
    return n;
}

// The ground layer's solid voxels along the ray from the centre at `deg` (0 east, 90 north): how many in a row the ring has there.
int ring_run(const ghost::Model& m, double deg) {
    const int half = m.size[0] / 2;
    int run = 0, best = 0, lx = -1, ly = -1;
    for (double r = 0; r < half; r += 0.25) {
        const int x = half + int(std::lround(r * std::cos(deg * kPi / 180.0)));
        const int y = half + int(std::lround(r * std::sin(deg * kPi / 180.0)));
        if (x == lx && y == ly) continue;
        lx = x;
        ly = y;
        run = m.solid(x, y, 0) ? run + 1 : 0;
        best = std::max(best, run);
    }
    return best;
}

bool refused(const EmCircleDef& d, const char* part) {
    Params p;
    std::string why;
    if (make_params(&d, &p, &why)) return false;
    INFO(why);
    return why.find(part) != std::string::npos;
}

}  // namespace

TEST_CASE("circle: a definition is checked; the shape is refused, the rest held to its range") {
    EmCircleDef d = def();
    d.size = 8;
    CHECK(refused(d, "def->size"));
    d = def();
    d.radius = NAN;
    CHECK(refused(d, "not a number"));
    d = def();
    d.voxel_size = 0.0f;
    CHECK(refused(d, "voxel_size"));
    d.voxel_size = 1.5f;
    CHECK(refused(d, "voxel_size"));
    d = def();
    d.radius = -1.0f;
    CHECK(refused(d, "radius is not above 0"));
    d = def();
    d.radius = 0.1f;   // 1.6 voxels: less than the line
    CHECK(refused(d, "less than the line"));
    d = def();
    d.radius = 40.0f;   // 640 voxels: about 1285 across, over the 1024
    CHECK(refused(d, "voxels across"));
    d = def();
    d.line_width = 17;
    CHECK(refused(d, "line_width"));
    d = def();
    d.flame_height = 33;
    CHECK(refused(d, "flame_height"));
    d = def();
    d.star_points = 2;
    CHECK(refused(d, "star_points"));
    d.star_points = 5;
    d.star_step = 3;
    CHECK(refused(d, "star_step"));
    d = def();
    d.inner_radius = 2.0f;
    CHECK(refused(d, "inner_radius"));

    d = def();
    d.ring_color[0] = 2.0f;
    d.alpha = 0.0f;
    d.pulse = 3.0f;
    d.pulse_hz = 50.0f;
    d.life_ticks = 999999;
    const Params p = params(d);
    CHECK(p.ring_color[0] == 1.0f);
    CHECK(p.alpha == 1.0f);   // 0 means 1
    CHECK(p.pulse == 1.0f);
    CHECK(p.pulse_hz == kMaxPulseHz);
    CHECK(p.life_ticks == kMaxTicks);
    CHECK(p.line_width == kDefaultLineWidth);   // 0 means 3
    CHECK(p.star_step == 2);                    // 0 means 2 for 5 points
    d.star_points = 4;
    d.star_step = 0;
    CHECK(params(d).star_step == 1);            // and 1 for 4
    d.star_points = 0;
    CHECK(params(d).star_step == 0);
}

TEST_CASE("circle: a larger radius gives more voxels of the same size, the line as wide") {
    EmCircleDef d = def();
    d.flame_height = 0;
    d.star_points = 0;
    const Models small = models(d);
    d.radius = 4.0f;   // twice: 64 voxels
    const Models large = models(d);
    CHECK(small.ring.size[0] == across_of(32.0, 3));
    CHECK(large.ring.size[0] == across_of(64.0, 3));
    CHECK(small.ring.size[2] == 1);
    const double ratio = double(solid_count(large.ring)) / double(solid_count(small.ring));
    CHECK(ratio > 1.9);
    CHECK(ratio < 2.1);
    for (double deg : {0.0, 30.0, 45.0, 90.0, 137.0, 200.0, 270.0, 315.0}) {
        INFO("at " << deg << " degrees");
        CHECK(ring_run(small.ring, deg) >= 2);
        CHECK(ring_run(small.ring, deg) <= 4);
        CHECK(ring_run(large.ring, deg) >= 2);
        CHECK(ring_run(large.ring, deg) <= 4);
    }
    // every solid voxel of the ring lies within half the line (and half a voxel's diagonal) of the radius
    const int half = large.ring.size[0] / 2;
    for (int y = 0; y < large.ring.size[1]; ++y)
        for (int x = 0; x < large.ring.size[0]; ++x)
            if (large.ring.solid(x, y, 0)) CHECK(std::fabs(std::hypot(double(x - half), double(y - half)) - 64.0) <= 1.5 + 1e-9);
}

TEST_CASE("circle: the flames stand on the line, no taller than flame_height, the same for the same seed") {
    EmCircleDef d = def();
    const Models a = models(d), b = models(d);
    CHECK(a.ring.size[2] == 5);
    CHECK(a.ring.rgb == b.ring.rgb);
    CHECK(a.star.rgb == b.star.rgb);
    d.seed = 7;
    const Models c = models(d);
    CHECK(c.ring.rgb != a.ring.rgb);
    // the ground layer is the same whatever the seed; only the flames differ
    const size_t layer = size_t(a.ring.size[0]) * a.ring.size[1] * 3;
    CHECK(std::memcmp(a.ring.rgb.data(), c.ring.rgb.data(), layer) == 0);
    int tallest = 0;
    bool floating = false;
    for (int y = 0; y < a.ring.size[1]; ++y)
        for (int x = 0; x < a.ring.size[0]; ++x)
            for (int z = 1; z < a.ring.size[2]; ++z)
                if (a.ring.solid(x, y, z)) {
                    tallest = std::max(tallest, z);
                    floating = floating || !a.ring.solid(x, y, z - 1);
                }
    CHECK(tallest == 4);
    CHECK_FALSE(floating);
    // the top of the tallest flame leans to the flame's colour, the ground to the ring's
    const int half = a.ring.size[0] / 2;
    const uint8_t* ground = a.ring.voxel(half + 32, half, 0);
    CHECK(ground[0] > ground[1]);
}

TEST_CASE("circle: the star lies inside the ring, its points on the ring's inner edge, one north") {
    EmCircleDef d = def();
    const Models m = models(d);
    REQUIRE(m.has_star);
    CHECK(m.star.size[2] == 1);
    const int half = m.star.size[0] / 2;
    double far = 0;
    for (int y = 0; y < m.star.size[1]; ++y)
        for (int x = 0; x < m.star.size[0]; ++x)
            if (m.star.solid(x, y, 0)) {
                const double r = std::hypot(double(x - half), double(y - half));
                CHECK(r < 32.0 - 1.5);
                CHECK_FALSE(m.ring.solid(x, y, 0));
                far = std::max(far, r);
            }
    CHECK(far > 32.0 - 1.5 - 1.5);
    CHECK(m.star.solid(half, half + 29, 0));   // the north point
    CHECK_FALSE(m.star.solid(half, half - 29, 0));   // a pentagram has no point south
    CHECK_FALSE(m.star.solid(half, half, 0));   // its middle is empty
    // five points and step 2 cross in the middle of the star: more voxels than the pentagon of step 1
    d.star_step = 1;
    const size_t pentagon = solid_count(models(d).star);
    CHECK(solid_count(m.star) > pentagon);
    d.star_points = 0;
    CHECK_FALSE(models(d).has_star);
    d.inner_radius = 1.0f;   // the inner ring alone
    const Models ring_only = models(d);
    CHECK(ring_only.has_star);
    CHECK(ring_only.star.solid(half + 16, half, 0));
}

TEST_CASE("circle: the meshes are built; a fire circle of 4 blocks is far below the face limit") {
    EmCircleDef d = def();
    d.radius = 4.0f;
    Meshes m;
    std::string why;
    REQUIRE_MESSAGE(make_meshes(params(d), &m, &why), why);
    CHECK(m.ring_layers == 5);
    CHECK(m.has_star);
    CHECK(m.ring.faces() > 0);
    CHECK(m.star.faces() > 0);
    CHECK(m.ring.faces() + m.star.faces() < ghost::kMaxFaces / 2);
    // the largest circle at the largest line and flames still builds or is refused with the reason, never more than the limit
    d.radius = 7.5f;
    d.line_width = 16;
    d.flame_height = 32;
    Params p;
    if (make_params(&d, &p, &why)) {
        const bool ok = make_meshes(p, &m, &why);
        if (!ok) CHECK(why.find("outer faces") != std::string::npos);
        else CHECK(m.ring.faces() <= ghost::kMaxFaces);
    }
}

TEST_CASE("circle: the Fire Mage's circle, 5 blocks and doubled to 10, of voxels of 0.1 block, is built under the face limit") {
    for (float radius : {5.0f, 10.0f}) {
        EmCircleDef d = def();
        d.radius = radius;
        d.voxel_size = 0.1f;
        d.flame_height = 6;
        Params p;
        std::string why;
        REQUIRE_MESSAGE(make_params(&d, &p, &why), why);
        Meshes m;
        REQUIRE_MESSAGE(make_meshes(p, &m, &why), why);
        CHECK(m.ring.faces() > 0);
        CHECK(m.ring.faces() <= ghost::kMaxFaces);
        CHECK(m.star.faces() <= ghost::kMaxFaces);
        MESSAGE("radius ", radius, ": ring ", m.ring.faces(), " faces, star ", m.star.faces());
    }
}

TEST_CASE("circle: the flames rise, the star grows in past its size, the fades, the life") {
    EmCircleDef d = def();
    d.rise_ticks = 20;
    d.star_delay_ticks = 20;
    d.star_in_ticks = 10;
    d.fade_in_ticks = 5;
    d.life_ticks = 100;
    d.fade_out_ticks = 20;
    const Params p = params(d);
    CHECK(height_scale(p, 5, 0) == doctest::Approx(0.2));   // one layer of five
    CHECK(height_scale(p, 5, 10) > 0.2 + 0.8 * 0.5);          // fast first
    CHECK(height_scale(p, 5, 20) == doctest::Approx(1.0));
    CHECK(height_scale(p, 5, 60) == doctest::Approx(1.0));
    CHECK(star_scale(p, 19.9) == 0.0);
    CHECK(star_scale(p, 20) == doctest::Approx(0.0));
    double peak = 0;
    for (double t = 20; t <= 30; t += 0.25) peak = std::max(peak, star_scale(p, t));
    CHECK(peak > 1.05);
    CHECK(peak < 1.15);
    CHECK(star_scale(p, 30) == doctest::Approx(1.0));
    CHECK(fade_at(p, 0) == 0.0f);
    CHECK(fade_at(p, 5) == 1.0f);
    CHECK(fade_at(p, 80) == 1.0f);
    CHECK(fade_at(p, 90) == doctest::Approx(0.5f));
    CHECK(alive_at(p, 99.9));
    CHECK_FALSE(alive_at(p, 100));
    d.life_ticks = 0;
    CHECK(alive_at(params(d), 1e7));
    CHECK(fade_at(params(d), 1e7) == 1.0f);   // no life, no fade out

    d = def();
    d.pulse = 0.2f;
    d.pulse_hz = 1.0f;   // a second a cycle: 50 ticks
    const Params q = params(d);
    CHECK(height_scale(q, 5, 12.5) == doctest::Approx(1.2));
    CHECK(height_scale(q, 5, 37.5) == doctest::Approx(0.8));
    CHECK(height_scale(q, 1, 12.5) == doctest::Approx(1.0));   // a flat circle does not pulse
}

TEST_CASE("circle: placed on the ground, lifted, stretched, turned by the spin; the matrix and the camera agree") {
    EmCircleDef d = def();
    d.spin = 90.0f;   // a quarter turn a second
    d.rise_ticks = 20;
    const Params p = params(d);
    const double base[3] = {10, 20, 5};
    Placement ring, star;
    place(p, 5, 0, base, 0.03, &ring, &star);
    // lying flat: the ring's box middle is above the centre by the lift and half its (one layer) height
    CHECK(ring.centre[0] == doctest::Approx(10));
    CHECK(ring.centre[1] == doctest::Approx(20));
    CHECK(ring.centre[2] == doctest::Approx(5 + 0.03 + 0.5 * 5 * 0.0625 * 0.2));
    CHECK(ring.scale[0] == doctest::Approx(0.0625));
    CHECK(ring.scale[2] == doctest::Approx(0.0625 * 0.2));
    CHECK(star.scale[0] == doctest::Approx(1.0 * 0.0625));   // no delay: whole at once
    CHECK(star.centre[2] == doctest::Approx(5 + 0.03 + 0.5 * 0.0625));
    // after a second it has turned a quarter: its +x points north
    place(p, 5, 50, base, 0.03, &ring, &star);
    CHECK(ring.m[0][0] == doctest::Approx(0.0).epsilon(1e-9));
    CHECK(ring.m[1][0] == doctest::Approx(1.0));
    CHECK(ring.centre[2] == doctest::Approx(5 + 0.03 + 0.5 * 5 * 0.0625));
    // stood up by pitch 90 its up is the world's south... the model's z goes to -y; the box is moved along it
    d.rotation[1] = 90.0f;
    d.spin = 0.0f;
    place(params(d), 5, 100, base, 0.0, &ring, &star);
    CHECK(ring.m[2][1] == doctest::Approx(1.0));    // the model's +y goes up
    CHECK(ring.m[1][2] == doctest::Approx(-1.0));   // and its +z (the circle's up) to the south
    CHECK(ring.centre[1] == doctest::Approx(20 - 0.5 * 5 * 0.0625));
    // a vertex through the world matrix lands where the camera's inverse says it is
    float w[16];
    world_matrix(ring, w);
    const double v[3] = {3, -2, 1.5};
    double at[3];
    for (int c = 0; c < 3; ++c) at[c] = v[0] * w[0 * 4 + c] + v[1] * w[1 * 4 + c] + v[2] * w[2 * 4 + c] + w[12 + c];
    double back[3];
    eye_in_model(ring, at, back);
    for (int i = 0; i < 3; ++i) CHECK(back[i] == doctest::Approx(v[i]).epsilon(1e-4));
}

TEST_CASE("circle: set keeps what is NULL, end fades it out, the manager's limits") {
    Manager mgr;
    EmCircleDef d = def();
    d.life_ticks = 0;
    Meshes meshes;
    std::string why;
    REQUIRE(make_meshes(params(d), &meshes, &why));
    std::vector<uint32_t> ids;
    for (uint32_t i = 0; i < kMaxCircles; ++i) {
        Meshes copy = meshes;
        ids.push_back(mgr.spawn(params(d), std::move(copy)));
        CHECK(ids.back() != 0);
    }
    Meshes extra = meshes;
    CHECK(mgr.spawn(params(d), std::move(extra)) == 0);
    const int64_t at[3] = {1, 2, 3};
    CHECK(mgr.set(ids[0], at, nullptr, -1.0f));
    CHECK(mgr.find(ids[0])->p.units[2] == 3);
    CHECK(mgr.find(ids[0])->p.alpha == 1.0f);
    CHECK(mgr.set(ids[0], nullptr, nullptr, 0.4f));
    CHECK(mgr.find(ids[0])->p.units[0] == 1);
    CHECK(mgr.find(ids[0])->p.alpha == 0.4f);
    mgr.advance(200);   // 10 ticks
    CHECK(mgr.size() == kMaxCircles);
    CHECK(mgr.end(ids[1], 25));
    CHECK(mgr.find(ids[1])->p.life_ticks == 35);
    CHECK(fade_at(mgr.find(ids[1])->p, 10) == 1.0f);
    CHECK(mgr.end(ids[2], 0));
    CHECK(mgr.find(ids[2]) == nullptr);
    mgr.advance(25 * kTickMs);
    CHECK(mgr.find(ids[1]) == nullptr);
    CHECK(mgr.size() == kMaxCircles - 2);
    CHECK(mgr.cancel(ids[3]));
    CHECK_FALSE(mgr.cancel(ids[3]));
    CHECK_FALSE(mgr.set(9999, at, nullptr, 1.0f));
    mgr.clear();
    CHECK(mgr.empty());
}

TEST_CASE("circle: a vanishing summon loses its points at the landing and its tails are eaten from the points' end") {
    EmCircleDef d = def();
    d.rise_ticks = 20;
    d.life_ticks = 100;
    d.summon_ticks = 75;
    d.summon_vanish = 1;
    Params p = params(d);
    const swirl::Params& s = p.summon;
    CHECK(p.summon_vanish);
    CHECK(s.life_ticks == 75 + kSummonTrailTicks);
    CHECK(swirl::size_at(s, 74.9) == doctest::Approx(1.0));   // it does not shrink: the tails are eaten instead
    CHECK(swirl::erode_level(s, 74.9) == 0);
    CHECK(swirl::erode_level(s, 75) == 1);
    CHECK(swirl::erode_level(s, 75 + kSummonTrailTicks - 0.1) == swirl::erode_levels(s));
    CHECK(swirl::erode_levels(s) > 2);
    CHECK(summon_on(p, 94));
    CHECK_FALSE(summon_on(p, 75 + kSummonTrailTicks));
    // the spin on the ground is the landing's: no spin-up while the tails go
    CHECK(swirl::angle_at(s, 90) - swirl::angle_at(s, 80) == doctest::Approx(10.0 * s.keys[1].spin * swirl::kTickMs / 1000.0));
    // each level has fewer voxels than the one before; the first has no points
    Meshes m;
    std::string why;
    REQUIRE(make_meshes(p, &m, &why));
    CHECK(m.summon_trail.empty());   // made one a tick after the spawn, not all at once
    Manager mgr;
    const uint32_t id = mgr.spawn(p, std::move(m));
    for (int i = 0; i < swirl::erode_levels(s) + 3; ++i) mgr.advance(swirl::kTickMs);
    m = mgr.find(id)->meshes;
    REQUIRE(m.summon_trail.size() == size_t(swirl::erode_levels(s)));
    CHECK(m.summon_trail[0].faces() < m.summon.faces());
    for (size_t i = 1; i < m.summon_trail.size(); ++i) CHECK(m.summon_trail[i].faces() <= m.summon_trail[i - 1].faces());
    // an older size, or 0, keeps the spin on the ground
    d.summon_vanish = 0;
    CHECK_FALSE(params(d).summon_vanish);
    d.summon_vanish = 1;
    d.size = uint32_t(offsetof(EmCircleDef, summon_vanish));
    CHECK_FALSE(params(d).summon_vanish);
}

TEST_CASE("circle: a ring made away from the spawn is taken once its build is done; until then it has no faces") {
    EmCircleDef d = def();
    d.summon_ticks = 75;
    d.summon_vanish = 1;
    const Params p = params(d);
    Meshes whole;
    std::string why;
    REQUIRE(make_meshes(p, &whole, &why));
    Meshes m;
    REQUIRE(make_summon_mesh(p, &m, &why));
    CHECK(m.summon.faces() == whole.summon.faces());
    CHECK(m.ring.faces() == 0);
    auto build = std::make_shared<Build>();
    build->p = p;
    Manager mgr;
    const uint32_t id = mgr.spawn(p, std::move(m), build);
    mgr.advance(swirl::kTickMs);
    CHECK(mgr.find(id)->meshes.ring.faces() == 0);   // not done: nothing taken, no trail made here
    CHECK(mgr.find(id)->meshes.summon_trail.empty());
    build->run();
    REQUIRE(build->ok);
    mgr.advance(swirl::kTickMs);
    const Circle& c = *mgr.find(id);
    CHECK_FALSE(c.build);
    CHECK(c.meshes.ring.faces() == whole.ring.faces());
    CHECK(c.meshes.star.faces() == whole.star.faces());
    CHECK(c.meshes.has_star == whole.has_star);
    CHECK(c.meshes.ring_layers == whole.ring_layers);
    CHECK(c.meshes.summon_trail.size() == size_t(swirl::erode_levels(p.summon)));
    CHECK(mgr.take_failures().empty());
    // a build that failed leaves the summon alone and is reported once
    auto bad = std::make_shared<Build>();
    bad->why = "too many faces";
    bad->done = true;
    Meshes summon_only;
    REQUIRE(make_summon_mesh(p, &summon_only, &why));
    const uint32_t id2 = mgr.spawn(p, std::move(summon_only), bad);
    mgr.advance(swirl::kTickMs);
    CHECK(mgr.find(id2)->meshes.ring.faces() == 0);
    const auto failures = mgr.take_failures();
    REQUIRE(failures.size() == 1);
    CHECK(failures[0] == "too many faces");
    CHECK(mgr.take_failures().empty());
}

TEST_CASE("circle: the summon comes down on the ring, spins on the ground, shrinks away; the circle's times start at the landing") {
    EmCircleDef d = def();
    d.rise_ticks = 20;
    d.life_ticks = 100;
    d.summon_ticks = 75;   // 1.5 s
    Params p = params(d);
    REQUIRE(p.summon_ticks == 75);
    const swirl::Params& s = p.summon;
    CHECK(s.style == EM_SWIRL_SPARKS);
    CHECK(s.points == kDefaultSummonPoints);
    CHECK(s.radius == p.radius);   // on the circle's own ring, as in the preview
    CHECK(s.voxel == p.voxel);
    REQUIRE(s.keys.size() == 3);
    CHECK(swirl::height_at(s, 0) == doctest::Approx(2.0 * p.radius));
    CHECK(swirl::height_at(s, 75) == doctest::Approx(0.0).epsilon(1e-9));   // landed
    // the preview's turn: 300 degrees a second at the top, 700 at the landing, 3000 on the ground
    CHECK(s.keys[0].spin == doctest::Approx(kDefaultSummonSpin));
    CHECK(s.keys[1].spin == doctest::Approx(-700.0));
    CHECK(s.keys[2].spin == doctest::Approx(-3000.0));
    // they grow in, and shrink away from 100 ms before the circle has formed to 160 ms after
    CHECK(s.grow);
    CHECK(swirl::size_at(s, 0) == doctest::Approx(0.0));
    CHECK(swirl::size_at(s, 40) == doctest::Approx(1.0));
    CHECK(swirl::size_at(s, 90) == doctest::Approx(1.0));
    CHECK(swirl::size_at(s, 96.5) == doctest::Approx(0.5));
    // their colours: the flames' and the ring's, a near-white core
    CHECK(s.ramp[1][0] == p.flame_color[0]);
    CHECK(s.ramp[4][1] == p.ring_color[1]);
    CHECK(s.ramp[0][2] > p.flame_color[2]);
    // the circle waits for the landing, then counts its own times from it
    CHECK(local_age(p, 0) < 0);
    CHECK(local_age(p, 75) == 0.0);
    CHECK(summon_on(p, 0));
    CHECK(summon_on(p, 102));
    CHECK_FALSE(summon_on(p, 103));
    CHECK(alive_at(p, 174));
    CHECK_FALSE(alive_at(p, 175));
    // its model is built with the circle's
    Meshes built;
    std::string why;
    REQUIRE(make_meshes(p, &built, &why));
    CHECK(built.summon_layers == 3);
    CHECK(built.summon.faces() > 0);
    // a definition of version 1 before the summon has none; a bad summon field is refused
    d.size = uint32_t(offsetof(EmCircleDef, summon_ticks));
    CHECK(params(d).summon_ticks == 0);
    d = def();
    d.summon_ticks = 75;
    d.summon_points = kMaxSummonPoints + 1;
    CHECK(refused(d, "summon"));
    d.summon_points = 0;
    d.summon_height = NAN;
    CHECK(refused(d, "summon"));
    d.summon_height = 0.0f;
    d.summon_voxel = 0.001f;   // 2,000 voxels to the ring's radius
    CHECK(refused(d, "summon"));
    d.summon_voxel = 0.0f;
    d.summon_tilt = 30.0f;
    CHECK(params(d).summon.tilt == 30.0f);   // the points' tails climb behind them
    d.summon_tilt = 90.0f;
    CHECK(refused(d, "summon_tilt"));
    d.summon_tilt = 0.0f;

    // the manager: a circle ended before the landing ends now; set turns the summon with the circle
    Manager mgr;
    d = def();
    d.summon_ticks = 75;
    Meshes meshes;
    REQUIRE(make_meshes(params(d), &meshes, &why));
    Meshes copy = meshes;
    const uint32_t a = mgr.spawn(params(d), std::move(meshes)), b = mgr.spawn(params(d), std::move(copy));
    const float stand[3] = {0, 90, 0};
    CHECK(mgr.set(b, nullptr, stand, -1.0f));
    CHECK(std::fabs(mgr.find(b)->p.summon.axis[2]) < 1e-9);   // stood up: the summon comes in along the circle's up
    mgr.advance(10 * kTickMs);
    CHECK(mgr.end(a, 10));
    CHECK(mgr.find(a) == nullptr);
    mgr.advance(70 * kTickMs);   // landed
    CHECK(mgr.end(b, 10));
    CHECK(mgr.find(b)->p.life_ticks == 15);   // from the landing: 5 ticks of its own, then 10 of fade
}
