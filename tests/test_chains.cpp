// Test of emtweaks' chains (src/chains.hpp; change add-skills-unleashed, the Water Mage's Chain of the Deep, 2026-10-18): a
// definition checked, the shape from the creature's size as the Animator preview had it (4 chains round a slime, 6 round an ogre),
// the links from the ground up to the creature, the fade's thinning and drops, the rise and the levels in time, and the manager. No
// game needed. The doctest main is in test_shockwave.cpp; build the files into one executable (RECIPES.md).
#include "doctest.h"
#include <thread>
#include <memory>

#include <cmath>
#include <string>

#include "chains.hpp"

using namespace chains;

namespace {

EmChainsDef def(double rv = 6, double hv = 8) {
    EmChainsDef d = {};
    d.size = sizeof d;
    d.target_radius = float(rv * kDefaultVoxel);
    d.target_height = float(hv * kDefaultVoxel);
    return d;
}

Params params(const EmChainsDef& d) {
    Params p;
    std::string why;
    REQUIRE_MESSAGE(make_params(&d, &p, &why), why);
    return p;
}

bool refused(const EmChainsDef& d, const char* part) {
    Params p;
    std::string why;
    if (make_params(&d, &p, &why)) return false;
    return why.find(part) != std::string::npos;
}

}  // namespace

TEST_CASE("chains: a definition is checked; zeros mean the preview's") {
    EmChainsDef d = {};
    d.size = sizeof d;
    Params p = params(d);
    CHECK(p.rv == doctest::Approx(6.0));
    CHECK(p.hv == doctest::Approx(8.0));
    CHECK(p.alpha == kDefaultAlpha);
    CHECK(p.snap == 10);
    CHECK(p.settle == 18);
    CHECK(p.fade == 24);
    CHECK(p.overshoot == doctest::Approx(0.12));
    CHECK(p.life == 0);
    d.overshoot = -1.0f;
    CHECK(params(d).overshoot == 0.0f);
    d = def();
    d.size = 4;
    CHECK(refused(d, "below"));
    d = def();
    d.count = 13;
    CHECK(refused(d, "count"));
    d = def();
    d.target_radius = 12.0f;
    CHECK(refused(d, "target_radius"));
    d = def();
    d.yaw = INFINITY;
    CHECK(refused(d, "not a number"));
    d = def();
    d.target_radius = 7.9f;   // the anchors 147 out: 294 voxels across at 0.086 a voxel, which is within 1024 ...
    d.voxel_size = 0.01f;     // ... so a small voxel makes the set about 1270 voxels across: refused
    Params big = params(d);
    Models m;
    std::string why;
    CHECK(!make_models(big, &m, &why));
    CHECK(why.find("1024") != std::string::npos);
}

TEST_CASE("chains: the shape follows the creature's size (the preview's slime and ogre)") {
    const Shape slime = shape_of(6, 8, 0), ogre = shape_of(9, 34, 0);
    CHECK(slime.count == 4);
    CHECK(ogre.count == 6);
    CHECK(slime.height == doctest::Approx(5.52));
    CHECK(ogre.height == doctest::Approx(13.95));
    CHECK(slime.link == doctest::Approx(6.5).epsilon(1e-3));
    CHECK(ogre.link > slime.link);
    CHECK(ogre.wire == doctest::Approx(0.6));
    CHECK(shape_of(1, 1, 0).count == 4);
    CHECK(shape_of(60, 60, 0).count == 8);
    CHECK(shape_of(6, 8, 3).count == 3);
}

TEST_CASE("chains: each chain leans in from the ground, the links reach from the ground to near the creature") {
    const Params p = params(def(9, 34));
    const std::vector<Chain> g = geometry(p);
    REQUIRE(g.size() == 6);
    for (const Chain& c : g) {
        CHECK(std::hypot(c.a[0], c.a[1]) > std::hypot(c.b[0], c.b[1]));
        CHECK(c.a[2] < 0.0);
        CHECK(c.b[2] > 8.0);
    }
    const std::vector<Voxel> v = link_voxels(p, g);
    int ground = 0, high = 0;
    for (const Voxel& x : v) {
        CHECK(x.z >= 0);
        if (x.z == 0) {
            ++ground;
            CHECK(x.col == kFoot);
        }
        if (x.z > 8) ++high;
    }
    CHECK(ground > 0);
    CHECK(high > 0);
    // the same seed gives the same set; another seed another
    const std::vector<Chain> again = geometry(p);
    CHECK(again[0].a[0] == g[0].a[0]);
    EmChainsDef d = def(9, 34);
    d.seed = 7;
    CHECK(geometry(params(d))[0].a[0] != g[0].a[0]);
}

TEST_CASE("chains: the fade thins the links more at each level, and the drops fall") {
    const Params p = params(def(9, 34));
    const std::vector<Chain> g = geometry(p);
    const std::vector<Voxel> v = link_voxels(p, g);
    size_t prev = v.size() + 1;
    for (int lv = 0; lv <= kLevels; ++lv) {
        size_t kept = 0;
        for (const Voxel& x : v)
            if (!dropped(x, lv)) ++kept;
        CHECK(kept < prev);
        prev = kept;
        if (lv) CHECK(link_alpha(lv) < link_alpha(lv - 1));
    }
    CHECK(prev > v.size() / 3);   // 60 % at most drop out
    CHECK(link_alpha(kLevels) == doctest::Approx(0.08));
    // the drops: the mean height falls from level to level
    const auto mean = [&](int lv) {
        const auto d = drop_voxels(p, g, lv, 480);
        double s = 0;
        for (const Voxel& x : d) s += x.z;
        return d.empty() ? 0.0 : s / double(d.size());
    };
    CHECK(mean(1) > mean(4));
    CHECK(mean(4) > mean(8));
    Models m;
    std::string why;
    REQUIRE_MESSAGE(make_models(p, &m, &why), why);
    CHECK(m.links[0].faces() > m.links[kLevels].faces());
    CHECK(m.drops[0].faces() == 0);
    CHECK(m.drops[1].faces() > 0);
}

TEST_CASE("chains: they snap up past their length in 0.2 s, ease back, and fade in eight steps from life or end") {
    Params p = params(def());
    CHECK(rise_at(p, 0) == doctest::Approx(0.001));
    CHECK(rise_at(p, 5) == doctest::Approx(1.12 * 0.75));
    CHECK(rise_at(p, 10) == doctest::Approx(1.12));
    CHECK(rise_at(p, 19) == doctest::Approx(1.06));
    CHECK(rise_at(p, 28) == doctest::Approx(1.0));
    CHECK(rise_at(p, 500) == doctest::Approx(1.0));
    CHECK(level_at(p, 100, -1) == 0);
    CHECK(level_at(p, 100, 100) == 1);
    CHECK(level_at(p, 102.9, 100) == 1);
    CHECK(level_at(p, 103, 100) == 2);
    CHECK(level_at(p, 124, 100) == 9);

    EmChainsDef d = def();
    d.life_ticks = 100;
    Params q = params(d);
    Models models;
    std::string why;
    REQUIRE_MESSAGE(make_models(q, &models, &why), why);
    Manager m;
    const uint32_t a = m.spawn(std::move(q), Models(models));
    const uint32_t b = m.spawn(params(def()), Models(models));
    m.advance(100 * kTickMs);
    CHECK(m.size() == 2);
    CHECK(level_at(m.find(a)->p, m.find(a)->age, m.find(a)->fade_at) == 1);
    m.advance(12 * kTickMs);
    CHECK(m.end(b));               // its fade from tick 112
    m.advance(12 * kTickMs);
    CHECK(m.find(a) == nullptr);   // 124 ticks: gone
    CHECK(m.find(b) != nullptr);
    m.advance(12 * kTickMs);
    CHECK(m.empty());
    CHECK(!m.end(b));
}

TEST_CASE("chains: built on a worker thread, a set has no models until the build is done, then the same as a direct build") {
    const Params p = params(def());
    Models direct;
    std::string why;
    REQUIRE_MESSAGE(make_models(p, &direct, &why), why);

    auto build = std::make_shared<Build>();
    build->p = p;
    Manager m;
    Params q = p;
    const uint32_t id = m.spawn(std::move(q), {}, build);
    REQUIRE(id == 1);
    m.advance(kTickMs);
    CHECK(m.find(id)->build != nullptr);               // not done: nothing taken, nothing to draw
    CHECK(m.find(id)->m.links[0].dirs.empty());

    std::thread worker([build] { build->run(); });
    worker.join();
    m.advance(kTickMs);
    REQUIRE(m.find(id) != nullptr);
    CHECK(m.find(id)->build == nullptr);
    for (int lv = 0; lv <= kLevels; ++lv) {
        CHECK(m.find(id)->m.links[lv].dirs == direct.links[lv].dirs);
        CHECK(m.find(id)->m.drops[lv].dirs == direct.drops[lv].dirs);
    }
    CHECK(m.find(id)->m.size[2] == direct.size[2]);
    CHECK(m.take_failures().empty());
    // its set, end and cancel work while it is still being built
    auto later = std::make_shared<Build>();
    later->p = p;
    const uint32_t id2 = m.spawn(params(def()), {}, later);
    CHECK(m.end(id2));
    CHECK(m.cancel(id2));
}

TEST_CASE("chains: a build that fails drops its set at the next advance and says why") {
    Params p = params(def());
    auto build = std::make_shared<Build>();
    build->p = p;
    Manager m;
    const uint32_t id = m.spawn(std::move(p), {}, build);
    REQUIRE(id == 1);
    build->ok = false;
    build->why = "refused for the test";
    build->done.store(true, std::memory_order_release);
    m.advance(kTickMs);
    CHECK(m.empty());
    const auto why = m.take_failures();
    REQUIRE(why.size() == 1);
    CHECK(why[0] == "refused for the test");
}
