// Test of emtweaks' beam (src/beam.hpp; change add-skills-unleashed, task 8.15): checking a definition, the fade, moving it, and
// its cells. No game needed. The doctest main is in test_shockwave.cpp; build the files into one executable (RECIPES.md).
#include "doctest.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include "beam.hpp"

using namespace beam;

namespace {

EmBeamDef def() {
    EmBeamDef d = {};
    d.size = sizeof d;
    d.dir[2] = -1.0f;
    d.length = 2.0f;
    d.radius_start = 0.5f;
    d.radius_end = 0.5f;
    d.color[0] = d.color[1] = d.color[2] = 1.0f;
    d.color[3] = 0.8f;
    d.edge_alpha = 0.2f;
    d.pixel_size = 0.25f;
    d.life_ticks = 100;
    return d;
}

Params params(const EmBeamDef& d, float default_pixel = 0.25f) {
    Params p;
    std::string why;
    REQUIRE_MESSAGE(make_params(&d, &p, &why, default_pixel), why);
    return p;
}

double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
double along(const Vertex& v, const Params& p) { return v.x * p.dir[0] + v.y * p.dir[1] + v.z * p.dir[2]; }
unsigned alpha_of(uint32_t argb) { return argb >> 24; }

}  // namespace

TEST_CASE("beam: a definition is read, clamped and checked") {
    EmBeamDef d = def();
    d.pos[0] = 65536 * 3;
    d.dir[0] = 0;
    d.dir[2] = -5.0f;   // any length
    d.length = 1000.0f;
    d.radius_end = -1.0f;
    d.color[3] = 2.0f;
    d.life_ticks = 0;
    d.additive = 1;
    Params p = params(d);
    CHECK(p.units[0] == 65536 * 3);
    CHECK(p.dir[2] == doctest::Approx(-1.0f));
    CHECK(p.length == kMaxLength);
    CHECK(p.radius_end == kMinRadius);
    CHECK(p.color[3] == 1.0f);
    CHECK(p.life_ticks == 1);
    CHECK(p.additive);

    d = def();
    d.dir[0] = d.dir[1] = d.dir[2] = 0.0f;   // all zero is straight down
    CHECK(params(d).dir[2] == doctest::Approx(-1.0f));
    d.life_ticks = 100000;
    CHECK(params(d).life_ticks == kMaxLifeTicks);

    // pixel_size: 0 is the mod's default, below 0 is smooth, a tiny one is held at the smallest cell
    d = def();
    d.pixel_size = 0.0f;
    CHECK(params(d, 0.3f).pixel_size == doctest::Approx(0.3f));
    d.pixel_size = -1.0f;
    CHECK(params(d).pixel_size == 0.0f);
    d.pixel_size = 0.001f;
    CHECK(params(d).pixel_size == kMinPixel);

    std::string why;
    Params q;
    CHECK(!make_params(nullptr, &q, &why));
    d = def();
    d.size = sizeof(EmBeamDef) - 8;   // stops before `additive`: an older or wrong table
    CHECK(!make_params(&d, &q, &why));
    CHECK(why.find("size") != std::string::npos);
    d = def();
    d.radius_start = std::nanf("");
    CHECK(!make_params(&d, &q, &why));
}

TEST_CASE("beam: the fade in rises from nothing, the fade out is the shockwave's, life ends it") {
    EmBeamDef d = def();
    d.fade_in_ticks = 10;
    d.life_ticks = 100;
    d.fade_on_tick = 50;
    d.fade_speed = 0.05f;
    const Params p = params(d);
    CHECK(fade_at(p, 0) == 0.0f);
    CHECK(alive_at(p, 0));   // the fade in does not end it
    CHECK(fade_at(p, 5) == doctest::Approx(0.5f));
    CHECK(fade_at(p, 10) == doctest::Approx(1.0f));
    CHECK(fade_at(p, 50) == doctest::Approx(1.0f));
    CHECK(fade_at(p, 60) == doctest::Approx(0.5f));
    CHECK(alive_at(p, 69));
    CHECK(!alive_at(p, 70));   // faded out
    d.fade_speed = 0.0f;
    const Params never = params(d);
    CHECK(fade_at(never, 99) == doctest::Approx(1.0f));
    CHECK(alive_at(never, 99.5));
    CHECK(!alive_at(never, 100));   // cut off at life_ticks
}

TEST_CASE("beam: the band faces the camera and lies across the line") {
    EmBeamDef d = def();
    d.dir[0] = 1.0f;
    d.dir[1] = 2.0f;
    d.dir[2] = -3.0f;
    const Params p = params(d);
    const double a[3] = {p.dir[0], p.dir[1], p.dir[2]};
    const double eyes[3][3] = {{10, 0, 4}, {-3, 7, 1}, {0, 0, 50}};
    for (const auto& eye : eyes) {
        double w[3];
        across(p, eye, w);
        CHECK(dot(w, w) == doctest::Approx(1.0));
        CHECK(dot(w, a) == doctest::Approx(0.0).epsilon(1e-6));
        // w is at right angles to the way from the line's middle to the camera: the band is seen face on
        const double half = 0.5 * p.length;
        const double e[3] = {eye[0] - a[0] * half, eye[1] - a[1] * half, eye[2] - a[2] * half};
        CHECK(std::fabs(dot(w, e)) < 1e-6);
    }
    // straight along the line: still a unit vector across it
    const double on_line[3] = {a[0] * 9, a[1] * 9, a[2] * 9};
    double w[3];
    across(p, on_line, w);
    CHECK(dot(w, w) == doctest::Approx(1.0));
    CHECK(dot(w, a) == doctest::Approx(0.0).epsilon(1e-6));
}

TEST_CASE("beam: square cells, rows along the line, columns within the radius") {
    // A ray straight down, 2 long, radius 0.5, cells of 0.25: 8 rows of 5 cells (middles at 0, +-0.25, +-0.5).
    const Params p = params(def());
    const double eye[3] = {10, 0, -1};
    std::vector<Vertex> v;
    REQUIRE(build_beam(p, 1, eye, v));
    CHECK(v.size() == 8 * 5 * 6);
    double w[3];
    across(p, eye, w);
    double widest = 0;
    for (const auto& q : v) {
        const double u = along(q, p);
        CHECK(u >= -1e-6);
        CHECK(u <= 2.0 + 1e-6);
        const double side = q.x * w[0] + q.y * w[1] + q.z * w[2];
        widest = std::max(widest, std::fabs(side));
        // every vertex is in the band's plane: along the line plus across it, nothing towards the camera
        const double off[3] = {q.x - u * p.dir[0] - side * w[0], q.y - u * p.dir[1] - side * w[1], q.z - u * p.dir[2] - side * w[2]};
        CHECK(std::sqrt(dot(off, off)) < 1e-5);
    }
    CHECK(widest == doctest::Approx(0.625));   // the outer cells' middles at 0.5, their edges a half cell further
    // the cell on the line has the core's opacity (0.8), the outermost cells the edge's (0.2)
    std::set<unsigned> alphas;
    for (size_t i = 0; i < v.size(); i += 6) alphas.insert(alpha_of(v[i].argb));
    CHECK(alphas.count(unsigned(0.8f * 255 + 0.5f)) == 1);
    CHECK(alphas.count(unsigned(0.2f * 255 + 0.5f)) == 1);
    CHECK(alphas.size() == 3);   // core, between, edge
}

TEST_CASE("beam: a widening ray has more cells near its end; a thin one is one cell wide") {
    EmBeamDef d = def();
    d.radius_start = 0.25f;
    d.radius_end = 1.0f;
    const Params p = params(d);
    const double eye[3] = {10, 0, -1};
    std::vector<Vertex> v;
    REQUIRE(build_beam(p, 1, eye, v));
    double w[3];
    across(p, eye, w);
    double near_start = 0, near_end = 0;
    for (const auto& q : v) {
        const double side = std::fabs(q.x * w[0] + q.y * w[1] + q.z * w[2]);
        if (along(q, p) < 0.25) near_start = std::max(near_start, side);
        if (along(q, p) > 1.75) near_end = std::max(near_end, side);
    }
    CHECK(near_end > near_start + 0.4);

    d = def();
    d.radius_start = d.radius_end = 0.01f;
    REQUIRE(build_beam(params(d), 1, eye, v));
    CHECK(v.size() == 8 * 6);   // one cell a row
    for (size_t i = 0; i < v.size(); i += 6) CHECK(alpha_of(v[i].argb) == unsigned(0.8f * 255 + 0.5f));
}

TEST_CASE("beam: the cells do not swim along the ray as the camera goes round it") {
    const Params p = params(def());
    const double eyes[2][3] = {{10, 0, -1}, {-4, 6, -1.5}};
    std::set<long> rows[2];
    for (int k = 0; k < 2; ++k) {
        std::vector<Vertex> v;
        REQUIRE(build_beam(p, 1, eyes[k], v));
        for (const auto& q : v) rows[k].insert(std::lround(along(q, p) * 1000));
    }
    CHECK(rows[0] == rows[1]);
    CHECK(rows[0].size() == 9);   // the edges of 8 rows
}

TEST_CASE("beam: a smooth band, the fade on the opacity, nothing drawn when it is gone") {
    EmBeamDef d = def();
    d.pixel_size = -1.0f;
    d.fade_in_ticks = 10;
    const Params p = params(d);
    const double eye[3] = {10, 0, -1};
    std::vector<Vertex> v;
    CHECK(!build_beam(p, 0, eye, v));   // the fade in starts from nothing
    REQUIRE(build_beam(p, 5, eye, v));
    CHECK(v.size() == 12);
    std::set<unsigned> alphas;
    for (const auto& q : v) alphas.insert(alpha_of(q.argb));
    CHECK(alphas == std::set<unsigned>{unsigned(0.4f * 255 + 0.5f), unsigned(0.1f * 255 + 0.5f)});   // half the core and the edge
    CHECK(!build_beam(p, 100, eye, v));   // its life is over
}

TEST_CASE("beam: a huge ray gets larger cells, never more than about kMaxCells") {
    EmBeamDef d = def();
    d.length = 256.0f;
    d.radius_start = d.radius_end = 64.0f;
    d.pixel_size = 0.02f;
    const Params p = params(d);
    const double eye[3] = {500, 0, -100};
    std::vector<Vertex> v;
    REQUIRE(build_beam(p, 1, eye, v));
    CHECK(v.size() / 6 <= size_t(kMaxCells + kMaxRows));
    CHECK(cell_size(p) > 2.0);
}

TEST_CASE("beam: move keeps the age and the look, NULL keeps a field, and the manager's limits") {
    Manager m;
    const Params p = params(def());
    const uint32_t id = m.spawn(p);
    REQUIRE(id != 0);
    m.advance(200);   // 10 ticks
    const int64_t to[3] = {65536, 2 * 65536, 3 * 65536};
    const float sideways[3] = {3, 0, 0};
    CHECK(m.move(id, to, sideways, 5.0f));
    const Beam* b = m.find(id);
    REQUIRE(b);
    CHECK(b->age == doctest::Approx(10.0));
    CHECK(b->p.units[2] == 3 * 65536);
    CHECK(b->p.dir[0] == doctest::Approx(1.0f));
    CHECK(b->p.length == 5.0f);
    CHECK(b->p.color[3] == doctest::Approx(0.8f));
    CHECK(m.move(id, nullptr, nullptr, -1.0f));   // keeps everything
    CHECK(b->p.units[0] == 65536);
    CHECK(b->p.dir[0] == doctest::Approx(1.0f));
    CHECK(b->p.length == 5.0f);
    const float zero[3] = {0, 0, 0};
    CHECK(m.move(id, nullptr, zero, -1.0f));
    CHECK(b->p.dir[2] == doctest::Approx(-1.0f));   // all zero is down, as at the spawn
    CHECK(!m.move(id + 100, to, nullptr, 1.0f));

    m.advance(100 * kTickMs);   // past life_ticks (100)
    CHECK(m.empty());

    for (uint32_t i = 0; i < kMaxBeams; ++i) CHECK(m.spawn(p) != 0);
    CHECK(m.spawn(p) == 0);   // 64 alive
    const uint32_t last = m.beams().back().id;
    CHECK(m.cancel(last));
    CHECK(!m.cancel(last));
    CHECK(m.size() == kMaxBeams - 1);
    m.clear();
    CHECK(m.empty());
}

TEST_CASE("beam: the rays of a cone start on the top circle and end on the bottom one") {
    const double top[3] = {10, 20, 30};
    for (unsigned k = 0; k < 6; ++k) {
        double start[3];
        float dir[3], len = 0;
        cone_ray(top, 1.5, 3.0, 7.0, 6, k, 15.0, start, dir, &len);
        const double t = (15.0 + 60.0 * k) * 3.14159265358979323846 / 180.0;
        CHECK(start[0] == doctest::Approx(10 + 1.5 * std::cos(t)));
        CHECK(start[1] == doctest::Approx(20 + 1.5 * std::sin(t)));
        CHECK(start[2] == doctest::Approx(30));
        const double end[3] = {start[0] + dir[0] * len, start[1] + dir[1] * len, start[2] + dir[2] * len};
        CHECK(std::hypot(end[0] - 10, end[1] - 20) == doctest::Approx(3.0).epsilon(1e-5));
        CHECK(end[2] == doctest::Approx(23.0).epsilon(1e-5));
        CHECK(std::sqrt(double(dir[0]) * dir[0] + double(dir[1]) * dir[1] + double(dir[2]) * dir[2]) == doctest::Approx(1.0));
    }
}
