// The metal sets and the picking of marked quads out of a chunk slice's mesh (emtweaks/src/metal.hpp).
#include <cstddef>
#include <vector>

#include "doctest.h"
#include "metal.hpp"

namespace {

static_assert(offsetof(EmMetalDef, blocks) == 8, "EmMetalDef layout");
static_assert(sizeof(EmMetalBlock) == 12, "EmMetalBlock layout");
static_assert(offsetof(EmMetalApi, add) == 8, "EmMetalApi layout");

struct Mesh {
    std::vector<metal::Vertex> v;
    std::vector<uint32_t> i;

    // One face of the block at local (x, y, z), four consecutive vertices indexed as the game indexes them.
    void face(int x, int y, int z, uint8_t f, uint32_t color = 0xC0806040u) {
        const uint32_t a = uint32_t(v.size());
        for (uint32_t k : {a, a + 1, a + 2, a, a + 2, a + 3}) i.push_back(k);
        static const int corners[6][4][3] = {
            {{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}, {{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}},
            {{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}}, {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}},
            {{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}, {{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}},
        };
        for (const auto& c : corners[f])
            v.push_back({uint8_t(x + c[0]), uint8_t(y + c[1]), uint8_t(z + c[2]), f, color});
    }
};

EmMetalDef def_of(const std::vector<EmMetalBlock>& b) {
    EmMetalDef d{};
    d.size = sizeof d;
    d.blocks = b.data();
    d.count = uint32_t(b.size());
    return d;
}

float* identity_with(float* m, float x, float y, float z) {
    for (int i = 0; i < 16; ++i) m[i] = i % 5 == 0 ? 1.0f : 0.0f;
    m[12] = x, m[13] = y, m[14] = z;
    return m;
}

}  // namespace

TEST_CASE("metal: a quad's block for each of the six faces") {
    for (uint8_t f = 0; f < 6; ++f) {
        Mesh m;
        m.face(7, 9, 11, f);
        int x = -1, y = -1, z = -1;
        REQUIRE(metal::quad_block(m.v.data(), &x, &y, &z));
        CHECK(x == 7);
        CHECK(y == 9);
        CHECK(z == 11);
    }
}

TEST_CASE("metal: only the marked block's quads are picked, in the game's corner order") {
    metal::Manager mgr;
    const std::vector<EmMetalBlock> blocks = {{32 * 5 + 3, 32 * 6 + 4, 105}};
    auto d = def_of(blocks);
    REQUIRE(mgr.add(&d, nullptr) == 1);
    Mesh mesh;
    mesh.face(3, 4, 5, 4);   // the marked block's top: base 100 + 5
    mesh.face(3, 4, 6, 4);   // the block above it
    mesh.face(2, 4, 5, 0);   // the +x face of its neighbour: not the marked block
    mesh.face(3, 4, 5, 1);   // the marked block's -x side
    std::vector<metal::Vertex> out;
    const metal::Slice slice{5, 6, 100};
    CHECK(mgr.pick(slice, mesh.v.data(), uint32_t(mesh.v.size()), mesh.i.data(), uint32_t(mesh.i.size()), &out) == 2);
    REQUIRE(out.size() == 12);
    for (int k = 0; k < 6; ++k) {
        static const int order[6] = {0, 1, 2, 0, 2, 3};
        CHECK(out[size_t(k)].x == mesh.v[size_t(order[k])].x);
        CHECK(out[size_t(k)].y == mesh.v[size_t(order[k])].y);
        CHECK(out[size_t(k)].z == mesh.v[size_t(order[k])].z);
        CHECK(out[size_t(k)].color == mesh.v[size_t(order[k])].color);
    }
    SUBCASE("another slice or chunk picks nothing") {
        CHECK(mgr.pick({5, 6, 350}, mesh.v.data(), uint32_t(mesh.v.size()), mesh.i.data(), uint32_t(mesh.i.size()), &out) == 0);
        CHECK(mgr.pick({6, 6, 100}, mesh.v.data(), uint32_t(mesh.v.size()), mesh.i.data(), uint32_t(mesh.i.size()), &out) == 0);
    }
}

TEST_CASE("metal: broken index data is passed over") {
    metal::Manager mgr;
    const std::vector<EmMetalBlock> blocks = {{3, 4, 5}};
    auto d = def_of(blocks);
    mgr.add(&d, nullptr);
    Mesh mesh;
    mesh.face(3, 4, 5, 4);
    std::vector<metal::Vertex> out;
    auto bad = mesh.i;
    bad[0] = bad[3] = 3;   // would read past the four vertices
    CHECK(mgr.pick({0, 0, 0}, mesh.v.data(), 4, bad.data(), uint32_t(bad.size()), &out) == 0);
    CHECK(mgr.pick({0, 0, 0}, mesh.v.data(), 3, mesh.i.data(), uint32_t(mesh.i.size()), &out) == 0);
}

TEST_CASE("metal: a tint replaces the colour and keeps the alpha and the corners' darkening") {
    metal::Manager mgr;
    const std::vector<EmMetalBlock> blocks = {{3, 4, 5}};
    auto d = def_of(blocks);
    d.color[0] = 1.0f, d.color[1] = 0.5f, d.color[2] = 0.0f;
    mgr.add(&d, nullptr);
    Mesh mesh;
    mesh.face(3, 4, 5, 4, 0x80FFFFFFu);
    mesh.v[1].color = 0x40808080u;   // a darker corner
    std::vector<metal::Vertex> out;
    REQUIRE(mgr.pick({0, 0, 0}, mesh.v.data(), 4, mesh.i.data(), 6, &out) == 1);
    CHECK((out[0].color >> 24) == 0x80);
    CHECK(((out[0].color >> 16) & 255) == 255);
    CHECK(((out[0].color >> 8) & 255) == 128);
    CHECK((out[0].color & 255) == 0);
    CHECK((out[1].color >> 24) == 0x40);
    CHECK(((out[1].color >> 16) & 255) < 140);
    CHECK(((out[1].color >> 16) & 255) > 115);
}

TEST_CASE("metal: the caps, remove, update and clear") {
    metal::Manager mgr;
    std::string why;
    const std::vector<EmMetalBlock> one = {{1, 2, 3}};
    auto d = def_of(one);
    uint32_t first = 0;
    for (uint32_t i = 0; i < EM_METAL_LIVE_MAX; ++i) {
        const uint32_t id = mgr.add(&d, &why);
        CHECK(id > 0);
        if (!i) first = id;
    }
    CHECK(mgr.add(&d, &why) == 0);
    CHECK(mgr.size() == EM_METAL_LIVE_MAX);
    const uint32_t gen = mgr.generation();
    CHECK(mgr.remove(first));
    CHECK_FALSE(mgr.remove(first));
    CHECK(mgr.generation() != gen);
    mgr.clear();
    CHECK(mgr.size() == 0);
    CHECK_FALSE(mgr.has_column(0, 0));

    const std::vector<EmMetalBlock> many(EM_METAL_COUNT_MAX, EmMetalBlock{1, 2, 3});
    auto big = def_of(many);
    uint32_t last = 0;
    for (uint32_t i = 0; i < EM_METAL_TOTAL_MAX / EM_METAL_COUNT_MAX; ++i) last = mgr.add(&big, &why);
    CHECK(last > 0);
    CHECK(mgr.total_blocks() == EM_METAL_TOTAL_MAX);
    CHECK(mgr.update(last, many.data(), EM_METAL_COUNT_MAX, &why));
    CHECK_FALSE(mgr.update(last + 100, one.data(), 1, &why));
    CHECK(mgr.update(last, one.data(), 1, &why));
    CHECK(mgr.total_blocks() == EM_METAL_TOTAL_MAX - EM_METAL_COUNT_MAX + 1);

    metal::Manager fresh;
    auto over = def_of(one);
    over.count = EM_METAL_COUNT_MAX + 1;
    CHECK(fresh.add(&over, &why) == 0);
    auto bad_tint = def_of(one);
    bad_tint.color[1] = 1.5f;
    CHECK(fresh.add(&bad_tint, &why) == 0);
    CHECK(fresh.size() == 0);
}

TEST_CASE("metal: reading a chunk's matrix") {
    float m[16];
    metal::Slice s;
    const int64_t ox = -int64_t(1000) * 65536, oy = -int64_t(2000) * 65536;
    REQUIRE(metal::read_chunk_matrix(identity_with(m, 32.0f * 40 - 1000.0f, 32.0f * 70 - 2000.0f, 214.0f), ox, oy, &s));
    CHECK(s.cx == 40);
    CHECK(s.cy == 70);
    CHECK(s.base_z == 214);
    CHECK(metal::read_chunk_matrix(identity_with(m, 32.0f * 40 - 1000.0f, 32.0f * 70 - 2000.0f, -12.0f), ox, oy, &s));
    CHECK(s.base_z == -12);
    CHECK_FALSE(metal::read_chunk_matrix(identity_with(m, 32.0f * 40 - 1000.0f + 0.5f, 32.0f * 70 - 2000.0f, 214.0f), ox, oy, &s));
    CHECK_FALSE(metal::read_chunk_matrix(identity_with(m, 32.0f * 40 - 1000.0f, 32.0f * 70 - 2000.0f, 214.5f), ox, oy, &s));
    identity_with(m, 32.0f * 40 - 1000.0f, 32.0f * 70 - 2000.0f, 214.0f);
    m[1] = 0.1f;   // a turned model
    CHECK_FALSE(metal::read_chunk_matrix(m, ox, oy, &s));
}
