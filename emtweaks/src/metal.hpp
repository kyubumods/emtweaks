// The metallic shimmer on chosen blocks: the sets of marked places, and picking their quads out of a chunk slice's mesh. No game
// access: main.cpp hands in the slice's vertices and indices and draws what comes back.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "../api/emtweaks.h"

namespace metal {

// A vertex of a chunk's mesh: its corner in the slice, the face (0 to 5: +x, -x, +y, -y, +z, -z), and a D3DCOLOR whose alpha is
// the baked shade.
struct Vertex {
    uint8_t x, y, z, face;
    uint32_t color;
};
static_assert(sizeof(Vertex) == 8, "the chunk mesh's vertex is 8 bytes");

constexpr int kChunkBlocks = 32;
constexpr double kUnitsPerBlock = 65536.0;
constexpr double kMatrixTolerance = 0.01;   // blocks; chunk corners are 32 apart

// One slice of a chunk's mesh.
struct Slice {
    int32_t cx = 0, cy = 0;   // the chunk (world blocks / 32)
    int32_t base_z = 0;       // the world z of the slice's local z 0
};

// Whether a world matrix (row vectors, the translation in 12 to 14) places a chunk slice, given the render origin in world units.
inline bool read_chunk_matrix(const float* m, int64_t origin_x, int64_t origin_y, Slice* out) {
    for (int i = 0; i < 12; ++i)
        if (m[i] != (i % 5 == 0 ? 1.0f : 0.0f)) return false;
    if (m[15] != 1.0f) return false;
    const double x = double(m[12]) - double(origin_x) / kUnitsPerBlock;
    const double y = double(m[13]) - double(origin_y) / kUnitsPerBlock;
    const double z = double(m[14]);
    const double cx = std::round(x / kChunkBlocks), cy = std::round(y / kChunkBlocks), bz = std::round(z);
    if (cx < 0.0 || cy < 0.0 || cx > 2147483647.0 || cy > 2147483647.0 || std::fabs(bz) > 2147483647.0) return false;
    if (std::fabs(x - cx * kChunkBlocks) > kMatrixTolerance || std::fabs(y - cy * kChunkBlocks) > kMatrixTolerance ||
        std::fabs(z - bz) > kMatrixTolerance)
        return false;
    out->cx = int32_t(cx);
    out->cy = int32_t(cy);
    out->base_z = int32_t(bz);
    return true;
}

// A quad's block in the slice: the lowest corner, one back along the face's axis on the positive faces.
inline bool quad_block(const Vertex* q, int* lx, int* ly, int* lz) {
    const uint8_t face = q[0].face;
    if (face > 5 || q[1].face != face || q[2].face != face || q[3].face != face) return false;
    int x = q[0].x, y = q[0].y, z = q[0].z;
    for (int i = 1; i < 4; ++i) {
        if (q[i].x < x) x = q[i].x;
        if (q[i].y < y) y = q[i].y;
        if (q[i].z < z) z = q[i].z;
    }
    if (face == 0) --x;
    if (face == 2) --y;
    if (face == 4) --z;
    if (x < 0 || x >= kChunkBlocks || y < 0 || y >= kChunkBlocks || z < 0) return false;
    *lx = x, *ly = y, *lz = z;
    return true;
}

// The tint in place of a corner's RGB: the corner's darkness against the quad's brightest corner stays.
inline uint32_t tinted(uint32_t color, const uint8_t tint[3], int brightest) {
    const int r = (color >> 16) & 255, g = (color >> 8) & 255, b = color & 255;
    const int luma = (r * 77 + g * 150 + b * 29) >> 8;
    const int top = brightest > 0 ? brightest : 1;
    const int scale = brightest > 0 ? luma : 1;
    const uint32_t nr = uint32_t(tint[0] * scale / top), ng = uint32_t(tint[1] * scale / top), nb = uint32_t(tint[2] * scale / top);
    return (color & 0xFF000000u) | (nr << 16) | (ng << 8) | nb;
}

struct Set {
    uint32_t id = 0;
    std::vector<EmMetalBlock> blocks;
    bool has_tint = false;
    uint8_t tint[3] = {0, 0, 0};
};

class Manager {
public:
    uint32_t add(const EmMetalDef* d, std::string* why) {
        if (!d || d->size < sizeof(EmMetalDef)) return refuse(why, "the definition is missing or too small");
        if (d->flags) return refuse(why, "flags must be 0");
        if (!valid_list(d->blocks, d->count, 0, why)) return 0;
        if (sets_.size() >= EM_METAL_LIVE_MAX) return refuse(why, "8 sets are alive already");
        Set s;
        for (int k = 0; k < 3; ++k) {
            const float c = d->color[k];
            if (!(c >= 0.0f && c <= 1.0f)) return refuse(why, "a tint channel is outside 0 to 1");
            s.tint[k] = uint8_t(std::lround(c * 255.0f));
            if (c > 0.0f) s.has_tint = true;
        }
        s.id = next_id_++;
        s.blocks.assign(d->blocks, d->blocks + d->count);
        sets_.push_back(std::move(s));
        reindex();
        return sets_.back().id;
    }

    bool remove(uint32_t id) {
        for (size_t i = 0; i < sets_.size(); ++i)
            if (sets_[i].id == id) {
                sets_.erase(sets_.begin() + std::ptrdiff_t(i));
                reindex();
                return true;
            }
        return false;
    }

    bool update(uint32_t id, const EmMetalBlock* blocks, uint32_t count, std::string* why) {
        for (Set& s : sets_)
            if (s.id == id) {
                if (!valid_list(blocks, count, uint32_t(s.blocks.size()), why)) return false;
                s.blocks.assign(blocks, blocks + count);
                reindex();
                return true;
            }
        if (why) *why = "no such set";
        return false;
    }

    void clear() {
        sets_.clear();
        reindex();
    }

    size_t size() const { return sets_.size(); }
    const std::vector<Set>& sets() const { return sets_; }
    uint32_t total_blocks() const { return total_; }
    uint32_t generation() const { return generation_; }
    bool has_column(int32_t cx, int32_t cy) const { return columns_.count(column_key(cx, cy)) != 0; }

    // The marked quads of one slice, as triangles in the game's corner order. Quads that are not four consecutive vertices in the
    // mesh's 0-1-2, 0-2-3 order are passed over. Returns how many quads it found.
    uint32_t pick(const Slice& s, const Vertex* v, uint32_t vertex_count, const uint32_t* indices, uint32_t index_count,
                  std::vector<Vertex>* out) const {
        out->clear();
        const auto col = columns_.find(column_key(s.cx, s.cy));
        if (col == columns_.end()) return 0;
        uint32_t quads = 0;
        for (uint32_t i = 0; i + 6 <= index_count; i += 6) {
            const uint32_t a = indices[i];
            if (a > vertex_count || vertex_count - a < 4) continue;
            if (indices[i + 1] != a + 1 || indices[i + 2] != a + 2 || indices[i + 3] != a || indices[i + 4] != a + 2 ||
                indices[i + 5] != a + 3)
                continue;
            const Vertex* q = v + a;
            int lx, ly, lz;
            if (!quad_block(q, &lx, &ly, &lz)) continue;
            const auto mark = col->second.find(block_key(lx, ly, s.base_z + lz));
            if (mark == col->second.end()) continue;
            Vertex c[4] = {q[0], q[1], q[2], q[3]};
            if (mark->second.has_tint) {
                int brightest = 0;
                for (const Vertex& w : c) {
                    const int luma = (int((w.color >> 16) & 255) * 77 + int((w.color >> 8) & 255) * 150 + int(w.color & 255) * 29) >> 8;
                    if (luma > brightest) brightest = luma;
                }
                for (Vertex& w : c) w.color = tinted(w.color, mark->second.tint, brightest);
            }
            for (int k : {0, 1, 2, 0, 2, 3}) out->push_back(c[k]);
            ++quads;
        }
        return quads;
    }

private:
    struct Mark {
        bool has_tint = false;
        uint8_t tint[3] = {0, 0, 0};
    };

    static uint64_t column_key(int32_t cx, int32_t cy) { return (uint64_t(uint32_t(cx)) << 32) | uint32_t(cy); }
    static uint64_t block_key(int lx, int ly, int32_t z) { return (uint64_t(uint32_t(z)) << 10) | (uint64_t(ly) << 5) | uint64_t(lx); }

    static uint32_t refuse(std::string* why, const char* text) {
        if (why) *why = text;
        return 0;
    }

    // `replaced` is how many live blocks the list would take the place of.
    bool valid_list(const EmMetalBlock* blocks, uint32_t count, uint32_t replaced, std::string* why) const {
        if (!blocks || count < 1 || count > EM_METAL_COUNT_MAX) {
            if (why) *why = "a set holds 1 to 16384 blocks";
            return false;
        }
        if (uint64_t(total_) - replaced + count > EM_METAL_TOTAL_MAX) {
            if (why) *why = "more than 32768 blocks would be alive";
            return false;
        }
        return true;
    }

    void reindex() {
        columns_.clear();
        total_ = 0;
        for (const Set& s : sets_) {   // oldest first: a newer set's tint wins
            total_ += uint32_t(s.blocks.size());
            Mark m;
            m.has_tint = s.has_tint;
            for (int k = 0; k < 3; ++k) m.tint[k] = s.tint[k];
            for (const EmMetalBlock& b : s.blocks)
                columns_[column_key(b.x >> 5, b.y >> 5)][block_key(b.x & 31, (b.y & 31), b.z)] = m;
        }
        ++generation_;
    }

    std::vector<Set> sets_;
    std::unordered_map<uint64_t, std::unordered_map<uint64_t, Mark>> columns_;
    uint32_t next_id_ = 1, total_ = 0, generation_ = 1;
};

}  // namespace metal
