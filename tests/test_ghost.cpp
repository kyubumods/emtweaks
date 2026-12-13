// Test of emtweaks' ghost (src/ghost.hpp): reading a .cub, building only its outer faces, turning it, and the faces the camera
// sees with their shade. No game needed. The doctest main is in test_shockwave.cpp; the test files build into one executable.
#include "doctest.h"
#include <thread>
#include <memory>

#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "ghost.hpp"

using namespace ghost;

namespace {

// The bytes of a .cub of sx x sy x sz voxels; `solid(x, y, z)` says which are filled (white, or `rgb`).
std::vector<uint8_t> cub(int sx, int sy, int sz, const std::function<bool(int, int, int)>& solid, uint32_t rgb = 0xFFFFFF) {
    std::vector<uint8_t> b;
    for (uint32_t s : {uint32_t(sx), uint32_t(sy), uint32_t(sz)})
        for (int i = 0; i < 4; ++i) b.push_back(uint8_t(s >> (8 * i)));
    for (int z = 0; z < sz; ++z)
        for (int y = 0; y < sy; ++y)
            for (int x = 0; x < sx; ++x) {
                const bool on = solid(x, y, z);
                b.push_back(on ? uint8_t(rgb >> 16) : 0);
                b.push_back(on ? uint8_t(rgb >> 8) : 0);
                b.push_back(on ? uint8_t(rgb) : 0);
            }
    return b;
}

Mesh mesh_of(const std::vector<uint8_t>& bytes) {
    Model m;
    Mesh mesh;
    std::string why;
    REQUIRE_MESSAGE(parse_cub(bytes.data(), bytes.size(), &m, &why), why);
    REQUIRE_MESSAGE(build_mesh(m, &mesh, &why), why);
    return mesh;
}

EmGhostDef def(const std::vector<uint8_t>& bytes) {
    EmGhostDef d = {};
    d.size = sizeof d;
    d.cub = reinterpret_cast<const char*>(bytes.data());
    d.cub_size = uint32_t(bytes.size());
    d.voxel_size = 0.1f;
    d.color[0] = d.color[1] = d.color[2] = d.color[3] = 1.0f;
    d.alpha = 1.0f;
    return d;
}

const auto kAll = [](int, int, int) { return true; };

void column(const double m[3][3], int c, double out[3]) {
    for (int r = 0; r < 3; ++r) out[r] = m[r][c];
}

}  // namespace

TEST_CASE("ghost: bytes that are not a model are refused") {
    Model m;
    std::string why;
    const std::vector<uint8_t> one = cub(1, 1, 1, kAll);
    CHECK(parse_cub(one.data(), one.size(), &m, &why));
    CHECK(m.size[0] == 1);
    CHECK(!parse_cub(one.data(), 11, &m, &why));             // shorter than the header
    CHECK(!parse_cub(one.data(), one.size() - 1, &m, &why)); // the length does not match the sizes
    CHECK(why.find("length") != std::string::npos);
    std::vector<uint8_t> zero = cub(1, 1, 1, kAll);
    zero[0] = 0;
    CHECK(!parse_cub(zero.data(), zero.size(), &m, &why));  // a size of 0
    const std::vector<uint8_t> empty = cub(2, 2, 2, [](int, int, int) { return false; });
    CHECK(!parse_cub(empty.data(), empty.size(), &m, &why));
    CHECK(why.find("no voxel") != std::string::npos);
}

TEST_CASE("ghost: only the outer faces are built") {
    // one voxel: its six faces, round the box's middle
    Mesh one = mesh_of(cub(1, 1, 1, kAll));
    CHECK(one.faces() == 6);
    CHECK(one.verts.size() == 36);
    for (const auto& v : one.verts) {
        CHECK(std::fabs(v.x) == doctest::Approx(0.5f));
        CHECK(std::fabs(v.y) == doctest::Approx(0.5f));
        CHECK(std::fabs(v.z) == doctest::Approx(0.5f));
    }
    // two voxels side by side: the face between them is not built
    CHECK(mesh_of(cub(2, 1, 1, kAll)).faces() == 10);
    // a 3x3x3 block with a hollow sealed in its middle: the 54 squares of its outside only
    CHECK(mesh_of(cub(3, 3, 3, [](int x, int y, int z) { return !(x == 1 && y == 1 && z == 1); })).faces() == 54);
    // the same hollow opened by a tunnel through the bottom: the outside now reaches it, so its walls are outer faces
    // (53 squares of the outside, the tunnel's 4 walls, the hollow's 5 others)
    CHECK(mesh_of(cub(3, 3, 3, [](int x, int y, int z) { return !(x == 1 && y == 1 && z <= 1); })).faces() == 62);
}

TEST_CASE("ghost: a model of too many outer faces is refused") {
    // a 64x64x64 grid of 32,768 single voxels one apart, all in the open: six outer faces each
    const std::vector<uint8_t> b = cub(64, 64, 64, [](int x, int y, int z) { return x % 2 == 0 && y % 2 == 0 && z % 2 == 0; });
    Model m;
    Mesh mesh;
    std::string why;
    REQUIRE(parse_cub(b.data(), b.size(), &m, &why));
    CHECK(!build_mesh(m, &mesh, &why));
    CHECK(why.find("outer faces") != std::string::npos);
}

TEST_CASE("ghost: yaw, pitch and roll turn the model as documented") {
    double m[3][3], v[3];
    const float yaw[3] = {90, 0, 0};
    rotation(yaw, m);
    column(m, 1, v);   // the model's +y goes west, as a creature's yaw
    CHECK(v[0] == doctest::Approx(-1.0));
    CHECK(v[1] == doctest::Approx(0.0));
    const float pitch[3] = {0, 90, 0};
    rotation(pitch, m);
    column(m, 1, v);   // the model's +y goes up
    CHECK(v[2] == doctest::Approx(1.0));
    const float roll[3] = {0, 0, 90};
    rotation(roll, m);
    column(m, 0, v);   // the model's +x goes down
    CHECK(v[2] == doctest::Approx(-1.0));
    // roll first, then yaw: +z rolls to +x, which the yaw of 90 takes to north
    const float both[3] = {90, 0, 90};
    rotation(both, m);
    column(m, 2, v);
    CHECK(v[1] == doctest::Approx(1.0));
    column(m, 0, v);   // +x rolled down stays down
    CHECK(v[2] == doctest::Approx(-1.0));
    // any angles give a rotation: orthonormal columns, right-handed
    const float any[3] = {37, -112, 211};
    rotation(any, m);
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b) {
            const double d = m[0][a] * m[0][b] + m[1][a] * m[1][b] + m[2][a] * m[2][b];
            CHECK(d == doctest::Approx(a == b ? 1.0 : 0.0).epsilon(1e-9));
        }
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    CHECK(det == doctest::Approx(1.0));
}

TEST_CASE("ghost: the world matrix and the camera in the model agree") {
    double m[3][3];
    const float rot[3] = {30, 20, -50};
    rotation(rot, m);
    const double centre[3] = {100, -20, 7};
    const double voxel = 0.25;
    float w[16];
    world_matrix(m, voxel, centre, w);
    const double local[3] = {1, 2, 3};
    double world[3];
    for (int c = 0; c < 3; ++c) world[c] = local[0] * w[c] + local[1] * w[4 + c] + local[2] * w[8 + c] + w[12 + c];   // v * W
    for (int r = 0; r < 3; ++r)
        CHECK(world[r] == doctest::Approx(centre[r] + voxel * (m[r][0] * local[0] + m[r][1] * local[1] + m[r][2] * local[2])).epsilon(1e-5));
    double back[3];
    eye_in_model(m, centre, voxel, world, back);
    for (int c = 0; c < 3; ++c) CHECK(back[c] == doctest::Approx(local[c]).epsilon(1e-4));
}

TEST_CASE("ghost: only the faces turned towards the camera are drawn") {
    const Mesh one = mesh_of(cub(1, 1, 1, kAll));
    double m[3][3];
    const float none[3] = {0, 0, 0};
    rotation(none, m);
    const float white[4] = {1, 1, 1, 1};
    std::vector<Vertex> out;
    const double east[3] = {10, 0, 0}, corner[3] = {10, 10, 10}, inside[3] = {0, 0, 0};
    CHECK(build_visible(one, m, east, white, 1.0f, out) == 1);
    for (const auto& v : out) CHECK(v.x == doctest::Approx(0.5f));   // the east face
    out.clear();
    CHECK(build_visible(one, m, corner, white, 1.0f, out) == 3);
    CHECK(out.size() == 18);
    out.clear();
    CHECK(build_visible(one, m, inside, white, 1.0f, out) == 0);
    // a hollow block seen from outside: never more than three of its sides, never a face of the sealed hollow
    const Mesh hollow = mesh_of(cub(3, 3, 3, [](int x, int y, int z) { return !(x == 1 && y == 1 && z == 1); }));
    out.clear();
    CHECK(build_visible(hollow, m, corner, white, 1.0f, out) == 27);
}

TEST_CASE("ghost: the shade follows the world's up, the alpha is color[3] * alpha") {
    const Mesh one = mesh_of(cub(1, 1, 1, kAll));
    double m[3][3];
    const float none[3] = {0, 0, 0};
    rotation(none, m);
    const float white[4] = {1, 1, 1, 1};
    std::vector<Vertex> out;
    const double above[3] = {0, 0, 10}, below[3] = {0, 0, -10};
    REQUIRE(build_visible(one, m, above, white, 1.0f, out) == 1);
    CHECK(out[0].argb == 0xFFFFFFFFu);   // the top: full white
    out.clear();
    REQUIRE(build_visible(one, m, below, white, 1.0f, out) == 1);
    CHECK((out[0].argb & 0xFF) == 128u);   // the bottom: half
    // upside down (pitch 180) the model's top looks down, so it is the dark one now
    const float flip[3] = {0, 180, 0};
    rotation(flip, m);
    out.clear();
    double eye[3];
    const double centre[3] = {0, 0, 0}, under[3] = {0, 0, -10};
    eye_in_model(m, centre, 1.0, under, eye);
    REQUIRE(build_visible(one, m, eye, white, 1.0f, out) == 1);
    CHECK(out[0].z == doctest::Approx(0.5f));      // the model's own top face...
    CHECK((out[0].argb & 0xFF) == 128u);           // ...shaded as a face looking down
    // the opacity and the colour
    rotation(none, m);
    out.clear();
    const float tint[4] = {1, 0, 0, 0.5f};
    REQUIRE(build_visible(one, m, above, tint, 0.5f, out) == 1);
    CHECK((out[0].argb >> 24) == 64u);           // 0.25 of 255
    CHECK((out[0].argb & 0x0000FFFFu) == 0u);   // green and blue gone
    out.clear();
    CHECK(build_visible(one, m, above, white, 0.0f, out) == 0);   // invisible: nothing to draw
}

TEST_CASE("ghost: a definition is checked, its bytes copied, the colour defaults to white") {
    std::vector<uint8_t> bytes = cub(2, 1, 1, kAll, 0x204080);
    EmGhostDef d = def(bytes);
    d.color[0] = d.color[1] = d.color[2] = d.color[3] = 0.0f;   // all zero is white
    d.alpha = 3.0f;
    d.voxel_size = 10.0f;
    Params p;
    Mesh mesh;
    std::string why;
    REQUIRE_MESSAGE(make_ghost(&d, &p, &mesh, &why), why);
    CHECK(p.color[0] == 1.0f);
    CHECK(p.color[3] == 1.0f);
    CHECK(p.alpha == 1.0f);
    CHECK(p.voxel_size == kMaxVoxel);
    CHECK(mesh.faces() == 10);
    std::fill(bytes.begin(), bytes.end(), uint8_t(0));   // the caller's bytes can go after the spawn
    CHECK(mesh.verts[0].argb == 0xFF204080u);

    bytes = cub(1, 1, 1, kAll);
    d = def(bytes);
    CHECK(!make_ghost(nullptr, &p, &mesh, &why));
    d.size = sizeof(EmGhostDef) - sizeof(float) - 4;
    CHECK(!make_ghost(&d, &p, &mesh, &why));
    d = def(bytes);
    d.voxel_size = 0.0f;
    CHECK(!make_ghost(&d, &p, &mesh, &why));
    CHECK(why.find("voxel_size") != std::string::npos);
    d = def(bytes);
    d.rotation[1] = std::nanf("");
    CHECK(!make_ghost(&d, &p, &mesh, &why));
    d = def(bytes);
    d.cub = nullptr;
    CHECK(!make_ghost(&d, &p, &mesh, &why));
    d = def(bytes);
    d.cub_size = 5;
    CHECK(!make_ghost(&d, &p, &mesh, &why));
}

TEST_CASE("ghost: set keeps what is NULL, the manager's limits") {
    const std::vector<uint8_t> bytes = cub(1, 1, 1, kAll);
    const EmGhostDef d = def(bytes);
    Params p;
    Mesh mesh;
    std::string why;
    REQUIRE(make_ghost(&d, &p, &mesh, &why));
    Manager g;
    const uint32_t id = g.spawn(p, Mesh(mesh));
    REQUIRE(id != 0);
    const int64_t to[3] = {1, 2, 3};
    const float rot[3] = {10, 20, 30};
    CHECK(g.set(id, to, rot, 0.25f));
    CHECK(g.ghosts()[0].p.units[2] == 3);
    CHECK(g.ghosts()[0].p.rotation[1] == 20.0f);
    CHECK(g.ghosts()[0].p.alpha == 0.25f);
    CHECK(g.set(id, nullptr, nullptr, -1.0f));   // keeps all three
    CHECK(g.ghosts()[0].p.units[0] == 1);
    CHECK(g.ghosts()[0].p.rotation[2] == 30.0f);
    CHECK(g.ghosts()[0].p.alpha == 0.25f);
    CHECK(g.set(id, nullptr, nullptr, 7.0f));
    CHECK(g.ghosts()[0].p.alpha == 1.0f);
    CHECK(!g.set(id + 1, to, rot, 1.0f));
    for (uint32_t i = 1; i < kMaxGhosts; ++i) CHECK(g.spawn(p, Mesh(mesh)) != 0);
    CHECK(g.spawn(p, Mesh(mesh)) == 0);   // all alive
    CHECK(g.cancel(id));
    CHECK(!g.cancel(id));
    CHECK(g.size() == kMaxGhosts - 1);
    g.clear();
    CHECK(g.empty());
}

TEST_CASE("ghost: the face builder finds every solid voxel and makes its faces in the order z, y, x, axis, side, whatever the width") {
    // The builder skips the empty bytes of a row eight at a time: a reference with no skipping gives the same faces, for rows of every
    // width (a row's bytes are 3 a voxel, so most are not a multiple of 8) and every density, one voxel to a full box.
    uint32_t seed = 12345;
    const auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) & 0xFFFFu;
    };
    for (int sx = 1; sx <= 21; ++sx)
        for (int density : {0, 1, 5, 30, 100}) {
            Model m;
            m.size[0] = sx;
            m.size[1] = 3;
            m.size[2] = 3;
            m.rgb.assign(size_t(sx) * 3 * 3 * 3, 0);
            for (size_t v = 0; v < size_t(sx) * 9; ++v)
                if (int(next() % 100) < density || (density == 1 && v == size_t(sx) * 9 - 1))
                    for (int k = 0; k < 3; ++k) m.rgb[3 * v + size_t(k)] = uint8_t(1 + next() % 255);
            Mesh got;
            std::string why;
            REQUIRE_MESSAGE(build_mesh(m, &got, &why, true), why);
            std::vector<uint8_t> want;   // the dirs in the order the faces are made in
            for (int z = 0; z < 3; ++z)
                for (int y = 0; y < 3; ++y)
                    for (int x = 0; x < sx; ++x) {
                        if (!m.solid(x, y, z)) continue;
                        for (int axis = 0; axis < 3; ++axis)
                            for (int side = 0; side < 2; ++side) {
                                int n[3] = {x, y, z};
                                n[axis] += side ? 1 : -1;
                                if (!m.solid(n[0], n[1], n[2])) want.push_back(uint8_t(axis * 2 + side));
                            }
                    }
            CHECK(got.dirs == want);
            CHECK(got.verts.size() == want.size() * 6);
        }
}

TEST_CASE("ghost: built on a worker thread, a ghost has no faces until the build is done, then the same faces as a direct build") {
    const std::vector<uint8_t> bytes = cub(4, 5, 3, [](int x, int y, int z) { return (x + y + z) % 3 != 0; });
    EmGhostDef d = def(bytes);
    Params direct_p;
    Mesh direct;
    std::string why;
    REQUIRE_MESSAGE(make_ghost(&d, &direct_p, &direct, &why), why);

    auto build = std::make_shared<Build>();
    Params p;
    REQUIRE_MESSAGE(make_ghost_model(&d, &p, &build->model, &why), why);
    Manager m;
    const uint32_t id = m.spawn(p, {}, build);
    REQUIRE(id == 1);
    m.collect();
    CHECK(m.ghosts()[0].build != nullptr);              // not done: nothing taken
    CHECK(m.ghosts()[0].mesh.verts.empty());

    std::thread worker([build] { build->run(); });
    worker.join();
    m.collect();
    REQUIRE(m.size() == 1);
    CHECK(m.ghosts()[0].build == nullptr);
    CHECK(m.ghosts()[0].mesh.dirs == direct.dirs);
    CHECK(m.ghosts()[0].mesh.verts.size() == direct.verts.size());
    CHECK(m.take_failures().empty());
    CHECK(m.set(id, nullptr, nullptr, 0.5f));          // a ghost still being built can be moved and cancelled too
}

TEST_CASE("ghost: a build that fails drops its ghost at the next collect and says why") {
    // a model whose faces pass the limit: 484 columns, each 44 voxels tall and apart from the others, have 86,152 outer faces
    const std::vector<uint8_t> bytes = cub(44, 44, 44, [](int x, int y, int) { return x % 2 == 0 && y % 2 == 0; });
    EmGhostDef d = def(bytes);
    auto build = std::make_shared<Build>();
    Params p;
    std::string why;
    REQUIRE_MESSAGE(make_ghost_model(&d, &p, &build->model, &why), why);
    Manager m;
    REQUIRE(m.spawn(p, {}, build) == 1);
    build->run();
    m.collect();
    CHECK(m.empty());
    const auto failures = m.take_failures();
    REQUIRE(failures.size() == 1);
    CHECK(failures[0].find("outer faces") != std::string::npos);
}

TEST_CASE("ghost: the faces come farthest voxel first, from any side") {
    // three voxels in a row along x, each its own red, so a face tells which voxel it is from
    const uint32_t size[3] = {3, 1, 1};
    std::vector<uint8_t> bytes(12);
    for (int i = 0; i < 3; ++i) std::memcpy(&bytes[4 * i], &size[i], 4);
    for (int x = 0; x < 3; ++x) bytes.insert(bytes.end(), {uint8_t(50 * (x + 1)), 0, 0});
    Model model;
    std::string why;
    REQUIRE(parse_cub(bytes.data(), bytes.size(), &model, &why));
    Mesh mesh;
    REQUIRE(build_mesh(model, &mesh, &why));
    const float rot[3] = {0, 0, 0}, white[4] = {1, 1, 1, 1};
    double m[3][3];
    rotation(rot, m);
    for (const double side : {1.0, -1.0}) {
        const double eye[3] = {side * 20.0, 0.0, 5.0};   // off one end of the row, above it
        std::vector<Vertex> out;
        REQUIRE(build_visible(mesh, m, eye, white, 1.0f, out) == 4);   // three tops and the end's face
        std::vector<double> centres;
        for (size_t f = 0; f < out.size(); f += 6) {
            double sum = 0;
            for (int k = 0; k < 6; ++k) sum += out[f + k].x;
            centres.push_back(sum / 6 * side);   // larger is nearer the camera
        }
        for (size_t i = 1; i < centres.size(); ++i) CHECK(centres[i] >= centres[i - 1] - 0.5);
    }
}

TEST_CASE("ghost: solid or full opacity writes the depth") {
    Params p;
    CHECK(writes_depth(p));
    p.alpha = 0.9f;
    CHECK(!writes_depth(p));
    p.solid = true;
    CHECK(writes_depth(p));
    p.solid = false;
    p.alpha = 1.0f;
    p.color[3] = 0.5f;
    CHECK(!writes_depth(p));
}
