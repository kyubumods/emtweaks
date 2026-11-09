// Test of emtweaks' vanilla particle side (src/particles.hpp): checking a definition, the preset table, reading a console line and
// the trace's grouping. No game needed. The doctest main is in test_shockwave.cpp; build both files into one executable.
#include "doctest.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "particles.hpp"

using namespace vparticles;

TEST_CASE("a definition outside the game's ranges is refused with the field named") {
    std::string why;
    EmParticleDef d = defaults();
    CHECK(check(&d, &why));
    d.type = 5;
    CHECK(!check(&d, &why));
    CHECK(why.find("type") != std::string::npos);
    d = defaults();
    d.count = 0;
    CHECK(!check(&d, &why));
    d.count = EM_PARTICLE_COUNT_MAX + 1;
    CHECK(!check(&d, &why));
    d = defaults();
    d.scale = 0.0f;
    CHECK(!check(&d, &why));
    d.scale = 16.5f;
    CHECK(!check(&d, &why));
    d = defaults();
    d.spreading = 65.0f;
    CHECK(!check(&d, &why));
    d = defaults();
    d.color[3] = 1.5f;
    CHECK(!check(&d, &why));
    d = defaults();
    d.accel[1] = NAN;
    CHECK(!check(&d, &why));
    CHECK(!check(nullptr, &why));
}

TEST_CASE("a definition from a header with fewer members is refused when it lacks version 1 fields") {
    std::string why;
    EmParticleDef full = defaults(), out;
    CHECK(normalize(&full, &out, &why));
    CHECK(out.size == sizeof(EmParticleDef));
    EmParticleDef shortdef = defaults();
    shortdef.size = offsetof(EmParticleDef, scale);   // ends before scale
    CHECK(!normalize(&shortdef, &out, &why));
    CHECK(why.find("size") != std::string::npos);
}

TEST_CASE("presets: built-ins are read only, a mod's own are replaced by name") {
    Presets p;
    std::string why;
    REQUIRE(p.find("vanilla.hit"));
    EmParticleDef d = defaults();
    d.type = EM_PARTICLE_SOLID;
    d.pos[0] = 12345;   // a preset has no place
    CHECK(!p.define("vanilla.hit", d, &why));
    CHECK(why.find("read only") != std::string::npos);
    CHECK(p.define("my_mod.sparkle", d, &why));
    REQUIRE(p.find("my_mod.sparkle"));
    CHECK(p.find("my_mod.sparkle")->def.type == EM_PARTICLE_SOLID);
    CHECK(p.find("my_mod.sparkle")->def.pos[0] == 0);
    const size_t n = p.size();
    d.count = 3;
    CHECK(p.define("my_mod.sparkle", d, &why));
    CHECK(p.size() == n);
    CHECK(p.find("my_mod.sparkle")->def.count == 3);
    CHECK(!p.define("two words", d, &why));
    CHECK(!p.define("", d, &why));
    d.count = 0;
    CHECK(!p.define("my_mod.bad", d, &why));
    CHECK(!p.find("my_mod.bad"));
}

TEST_CASE("a console line: a preset first, then key=value words override it") {
    Presets p;
    Request r;
    std::string why;
    REQUIRE(parse_request(split_words("count=3 vanilla.hit type=2 accel=1,2,3 color=1,0,0,0.5 scale=0.1 spread=0 up=2 save=x.y"), p, defaults(), &r, &why));
    CHECK(r.preset == "vanilla.hit");
    CHECK(r.def.count == 3);
    CHECK(r.def.type == 2);
    CHECK(r.def.accel[0] == 1.0f);
    CHECK(r.def.accel[2] == 3.0f);
    CHECK(r.def.color[3] == 0.5f);
    CHECK(r.def.scale == doctest::Approx(0.1f));
    CHECK(r.def.spreading == 0.0f);
    CHECK(r.up_set);
    CHECK(r.up == 2.0);
    CHECK(!r.have_pos);
    CHECK(r.save == "x.y");

    REQUIRE(parse_request(split_words("pos=10,20,30.5"), p, defaults(), &r, &why));
    CHECK(r.have_pos);
    CHECK(r.pos[2] == 30.5);
}

TEST_CASE("a console line it cannot read is refused whole") {
    Presets p;
    Request r;
    std::string why;
    CHECK(!parse_request(split_words("type=7"), p, defaults(), &r, &why));
    CHECK(!parse_request(split_words("count=abc"), p, defaults(), &r, &why));
    CHECK(!parse_request(split_words("accel=1,2"), p, defaults(), &r, &why));
    CHECK(!parse_request(split_words("nothing_like_this"), p, defaults(), &r, &why));
    CHECK(why.find("no preset") != std::string::npos);
    CHECK(!parse_request(split_words("vanilla.hit vanilla.hit"), p, defaults(), &r, &why));
    CHECK(!parse_request(split_words("colour=1,1,1,1"), p, defaults(), &r, &why));
    CHECK(parse_request(split_words("list"), p, defaults(), &r, &why));
    CHECK(r.list);
}

TEST_CASE("the trace groups records by call site and values, most seen first") {
    Trace t;
    Seen a{};
    a.ret = 0x59570C + 5;
    a.from_game = true;
    a.type = 1;
    a.count = 8;
    a.scale = 0.5f;
    a.spreading = 3.0f;
    a.accel[2] = 10.0f;
    Seen b = a;
    b.ret = 0x611024 + 5;
    b.count = 20;
    t.note(b);
    t.note(a);
    t.note(a);
    a.scale = 0.5004f;   // the same group: scale compares at 1/1000
    t.note(a);
    Seen c = a;
    c.from_game = false;
    c.ret = 0x10001234;
    t.note(c);
    CHECK(t.total() == 5);
    CHECK(t.group_count() == 3);
    const auto top = t.top(10);
    REQUIRE(top.size() == 3);
    CHECK(top[0].seen == 3);
    CHECK(top[0].ret == 0x59570C + 5);
    const std::string line = format_group(top[0]);
    CHECK(line.find("site 0x59570C") != std::string::npos);
    CHECK(line.find("count 8") != std::string::npos);
    CHECK(format_group(top[2]).find("from a mod") != std::string::npos);
    t.clear();
    CHECK(t.total() == 0);
    CHECK(t.group_count() == 0);
}

TEST_CASE("a ring of particles: points on the circle, each accelerating towards the centre") {
    EmParticleDef base = defaults();
    base.accel[0] = base.accel[1] = base.accel[2] = 0.0f;
    const double c[3] = {10.0, 20.0, 5.0};
    const float up[3] = {0, 0, 0};   // all zero is up
    std::vector<EmParticleDef> ring;
    std::string why;
    REQUIRE(make_ring(base, c, up, 3.0f, 8, 2.0f, &ring, &why));
    REQUIRE(ring.size() == 8);
    for (const auto& d : ring) {
        const double x = double(d.pos[0]) / kUnitsPerBlock - c[0], y = double(d.pos[1]) / kUnitsPerBlock - c[1], z = double(d.pos[2]) / kUnitsPerBlock - c[2];
        CHECK(std::sqrt(x * x + y * y) == doctest::Approx(3.0).epsilon(1e-4));   // on the circle, in the flat plane
        CHECK(z == doctest::Approx(0.0).epsilon(1e-4));
        // 2 r / t^2 = 1.5 blocks per second squared, pointing at the centre (opposite the offset)
        const double ax = d.accel[0], ay = d.accel[1];
        CHECK(std::sqrt(ax * ax + ay * ay) == doctest::Approx(1.5).epsilon(1e-4));
        CHECK(ax * x + ay * y < 0.0);
        CHECK(d.accel[2] == doctest::Approx(0.0));
    }
}

TEST_CASE("a ring that leaves, a standing ring, and the base acceleration is kept") {
    EmParticleDef base = defaults();   // accel 0, 0, 10
    const double c[3] = {0, 0, 0};
    const float facing[3] = {0, 1, 0};   // the ring stands in the x-z plane
    std::vector<EmParticleDef> ring;
    std::string why;
    REQUIRE(make_ring(base, c, facing, 2.0f, 12, -1.0f, &ring, &why));
    for (const auto& d : ring) {
        const double x = double(d.pos[0]) / kUnitsPerBlock, y = double(d.pos[1]) / kUnitsPerBlock, z = double(d.pos[2]) / kUnitsPerBlock;
        CHECK(y == doctest::Approx(0.0).epsilon(1e-4));
        CHECK(std::sqrt(x * x + z * z) == doctest::Approx(2.0).epsilon(1e-4));
        // outward: along the offset; 2 * 2 / 1 = 4 blocks per second squared, plus the base 10 on z
        CHECK(d.accel[0] * x + (d.accel[2] - 10.0) * z > 0.0);
        CHECK(std::sqrt(double(d.accel[0]) * d.accel[0] + (d.accel[2] - 10.0) * (d.accel[2] - 10.0)) == doctest::Approx(4.0).epsilon(1e-4));
    }
}

TEST_CASE("a ring with a bad number is refused whole") {
    EmParticleDef base = defaults();
    const double c[3] = {0, 0, 0};
    const float up[3] = {0, 0, 1};
    std::vector<EmParticleDef> ring;
    std::string why;
    CHECK(!make_ring(base, c, up, 0.0f, 8, 1.0f, &ring, &why));
    CHECK(!make_ring(base, c, up, 3.0f, 2, 1.0f, &ring, &why));
    CHECK(!make_ring(base, c, up, 3.0f, 65, 1.0f, &ring, &why));
    CHECK(!make_ring(base, c, up, 3.0f, 8, 0.0f, &ring, &why));
    CHECK(!make_ring(base, c, up, 3.0f, 8, 31.0f, &ring, &why));
    base.count = 0;
    CHECK(!make_ring(base, c, up, 3.0f, 8, 1.0f, &ring, &why));
    CHECK(ring.empty());
}

TEST_CASE("a console line for a ring: in and out words, radius, points, time, facing") {
    Presets p;
    Request r;
    std::string why;
    REQUIRE(parse_request(split_words("out radius=4 points=16 time=2 facing=1,0,0"), p, defaults(), &r, &why));
    CHECK(r.outward);
    CHECK(r.radius == 4.0f);
    CHECK(r.points == 16);
    CHECK(r.time == 2.0f);
    CHECK(r.facing[0] == 1.0f);
    CHECK(!r.facing_forward);
    REQUIRE(parse_request(split_words("in facing=forward"), p, defaults(), &r, &why));
    CHECK(!r.outward);
    CHECK(r.facing_forward);
    CHECK(!parse_request(split_words("points=2"), p, defaults(), &r, &why));
}
