// Test of emtweaks' pulse (src/pulse.hpp; change add-skills-unleashed, the Water Mage's Chain of the Deep, 2026-10-18): a definition
// checked, the steps of the radius as the Animator preview had them (20 steps from 2.5 to 62 voxels, the fade per step), a step's
// model (the band of cells, the crest of drops), the radius in time and the step drawn, and the manager. No game needed. The
// doctest main is in test_shockwave.cpp; build the files into one executable (RECIPES.md).
#include "doctest.h"
#include <vector>
#include <thread>
#include <memory>

#include <cmath>
#include <string>

#include "pulse.hpp"

using namespace pulse;

namespace {

EmPulseDef def() {
    EmPulseDef d = {};
    d.size = sizeof d;
    d.radius = 62 * kDefaultVoxel;   // the preview's
    return d;
}

Params params(const EmPulseDef& d) {
    Params p;
    std::string why;
    REQUIRE_MESSAGE(make_params(&d, &p, &why), why);
    return p;
}

bool refused(const EmPulseDef& d, const char* part) {
    Params p;
    std::string why;
    if (make_params(&d, &p, &why)) return false;
    return why.find(part) != std::string::npos;
}

}  // namespace

TEST_CASE("pulse: a definition is checked; zeros mean the preview's") {
    const Params p = params(def());
    CHECK(p.r0 == doctest::Approx(2.5));
    CHECK(p.r1 == doctest::Approx(62.0).epsilon(1e-5));
    CHECK(p.lag == doctest::Approx(5.0));
    CHECK(p.alpha == 1.0f);
    CHECK(p.ramp[kCyan][2] == doctest::Approx(248 / 255.0));
    CHECK(p.axis[2] == 1.0);
    // the preview's 0.112 voxels a ms: 59.5 voxels in about 531 ms, 27 ticks
    CHECK(p.travel == 27);

    EmPulseDef d = def();
    d.size = 8;
    CHECK(refused(d, "below"));
    d = def();
    d.radius = 0.1f;
    CHECK(refused(d, "radius is not above"));
    d = def();
    d.radius = 60.0f;
    CHECK(refused(d, "1024"));
    d = def();
    d.travel_ticks = 5000;
    CHECK(refused(d, "travel_ticks"));
    d = def();
    d.alpha = NAN;
    CHECK(refused(d, "not a number"));
    d = def();
    d.lag = -1.0f;
    CHECK(params(d).lag < 0);
    d = def();
    d.travel_ticks = 40;
    CHECK(params(d).travel == 40);
}

TEST_CASE("pulse: 20 steps from 2.5 to 62 voxels, each at most 1.18 times the last, fading after step 9") {
    const Params p = params(def());
    const int n = step_count(p.r0, p.r1);
    CHECK(n == 20);
    CHECK(step_radius(p.r0, p.r1, n, 0) == doctest::Approx(2.5));
    CHECK(step_radius(p.r0, p.r1, n, n - 1) == doctest::Approx(62.0).epsilon(1e-5));
    for (int k = 1; k < n; ++k) CHECK(step_radius(p.r0, p.r1, n, k) / step_radius(p.r0, p.r1, n, k - 1) <= kStepRatio + 1e-6);
    CHECK(step_alpha(9, n) == 1.0f);
    CHECK(step_alpha(10, n) == doctest::Approx(1 - 0.072));
    CHECK(step_alpha(19, n) == doctest::Approx(0.28));
}

TEST_CASE("pulse: a step's model is the band of cells round its radius, with the drops' crest behind it") {
    const Params p = params(def());
    const int n = step_count(p.r0, p.r1);
    ghost::Model m;
    build_step(p, 12, n, &m);
    const double r = step_radius(p.r0, p.r1, n, 12);
    const int c = m.size[0] / 2;
    CHECK(m.size[0] == across_of(r));
    CHECK(m.size[2] > 1);   // drops above the ring
    int ring = 0, stray = 0, drops = 0;
    for (int x = 0; x < m.size[0]; ++x)
        for (int y = 0; y < m.size[1]; ++y) {
            const double e = std::hypot(double(x - c), double(y - c)) - r;
            if (m.solid(x, y, 0)) {
                if (std::fabs(e) <= kBand) ++ring;
                else if (std::fabs(e + p.lag) > 2.8) ++stray;
            }
            for (int z = 1; z < m.size[2]; ++z)
                if (m.solid(x, y, z)) {
                    ++drops;
                    CHECK(std::fabs(e + p.lag) <= 2.8);
                }
        }
    CHECK(ring > int(2 * kPi * r * 2));   // a band about 2.4 voxels wide
    CHECK(stray == 0);
    CHECK(drops > 20);
    // the first steps are too small for drops; with lag < 0 there are none
    build_step(p, 0, n, &m);
    CHECK(m.size[2] == 1);
    EmPulseDef d = def();
    d.lag = -1.0f;
    build_step(params(d), 12, n, &m);
    CHECK(m.size[2] == 1);
}

TEST_CASE("pulse: the radius grows straight in time; the step below it is drawn stretched up to it") {
    const Params p = params(def());
    const int n = step_count(p.r0, p.r1);
    CHECK(radius_at(p, 0) == doctest::Approx(2.5));
    CHECK(radius_at(p, p.travel) == doctest::Approx(62.0).epsilon(1e-5));
    CHECK(radius_at(p, p.travel / 2.0) == doctest::Approx(32.25).epsilon(1e-4));
    double stretch = 0;
    for (double t = 0; t < p.travel; t += 0.25) {
        const double r = radius_at(p, t);
        const int k = step_at(p, n, r, &stretch);
        CHECK(stretch >= 1.0 - 1e-9);
        CHECK(stretch <= kStepRatio + 1e-6);
        CHECK(step_radius(p.r0, p.r1, n, k) * stretch == doctest::Approx(r));
    }
    CHECK(alive_at(p, p.travel - 0.1));
    CHECK(!alive_at(p, p.travel));
}

TEST_CASE("pulse: the manager builds, reports the radius in blocks and ends a pulse at its radius") {
    Params p = params(def());
    std::vector<Step> steps;
    std::string why;
    REQUIRE_MESSAGE(make_steps(p, &steps, &why), why);
    CHECK(steps.size() == 20);
    for (const Step& s : steps) CHECK(s.mesh.faces() > 0);
    Manager m;
    const uint32_t travel = p.travel;
    const uint32_t id = m.spawn(std::move(p), std::move(steps));
    CHECK(id == 1);
    CHECK(m.radius(id) == doctest::Approx(2.5 * kDefaultVoxel));
    m.advance(travel * kTickMs / 2);
    CHECK(m.radius(id) == doctest::Approx(32.25 * kDefaultVoxel).epsilon(1e-4));
    m.advance(travel * kTickMs / 2 + 1);
    CHECK(m.empty());
    CHECK(m.radius(id) == -1.0f);
    CHECK(!m.cancel(id));
}

TEST_CASE("pulse: built on a worker thread, a pulse has no faces until the build is done, then the same steps as a direct build") {
    const Params p = params(def());
    std::vector<Step> direct;
    std::string why;
    REQUIRE_MESSAGE(make_steps(p, &direct, &why), why);

    auto build = std::make_shared<Build>();
    build->p = p;
    Manager m;
    Params q = p;
    const uint32_t id = m.spawn(std::move(q), {}, build);
    REQUIRE(id == 1);
    CHECK(m.pulses()[0].steps.empty());                 // nothing to draw yet: the pulse's clock runs all the same
    m.advance(kTickMs);
    CHECK(m.pulses()[0].steps.empty());                 // the build is not done: taken by no one
    CHECK(m.pulses()[0].build != nullptr);
    CHECK(m.radius(id) == doctest::Approx(radius_at(p, 1.0) * p.voxel));

    std::thread worker([build] { build->run(); });      // as EMTweaks does, off the caller's thread
    worker.join();
    m.advance(kTickMs);
    REQUIRE(m.size() == 1);
    CHECK(m.pulses()[0].build == nullptr);
    REQUIRE(m.pulses()[0].steps.size() == direct.size());
    for (size_t k = 0; k < direct.size(); ++k) {
        CHECK(m.pulses()[0].steps[k].mesh.dirs == direct[k].mesh.dirs);
        CHECK(m.pulses()[0].steps[k].layers == direct[k].layers);
    }
    CHECK(m.take_failures().empty());
}

TEST_CASE("pulse: a build that fails drops its pulse at the next advance and says why") {
    EmPulseDef d = def();
    d.radius = 62 * kDefaultVoxel;
    Params p = params(d);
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
    CHECK(m.take_failures().empty());
}
