// The ghost effect without the game: reading a .cub model, building its outer faces, turning it and choosing the faces the
// camera sees. Nothing here touches Direct3D or the game, so the unit tests build it on its own (test_ghost.cpp).
//
// The .cub layout is docs/assets.md's: three little-endian uint32 sizes (x, y, z), then one RGB triple per voxel, x fastest, then
// y, then z; (0, 0, 0) is an empty voxel. A model is centred on its box: one of (sx, sy, sz) voxels spans -s/2 to +s/2 on each axis.
// Only the faces that border the empty space joined to the outside are built, so a hollow sealed inside the model makes none.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../api/emtweaks.h"

namespace ghost {

constexpr double kUnitsPerBlock = 65536.0;  // the game's world units
constexpr uint32_t kMaxGhosts = 64;
constexpr int kMaxCubSize = 256;             // per axis, the format's own bound
constexpr size_t kMaxFaces = 65536;          // outer faces of one model
constexpr float kMaxVoxel = 4.0f;            // blocks

// Position in voxels, model-local, or in blocks; `argb` is a D3DCOLOR (0xAARRGGBB).
struct Vertex {
    float x, y, z;
    uint32_t argb;
};

struct Model {
    int size[3] = {0, 0, 0};       // x, y, z
    std::vector<uint8_t> rgb;      // 3 bytes per voxel, x fastest
    const uint8_t* voxel(int x, int y, int z) const {
        return rgb.data() + 3 * (size_t(x) + size_t(size[0]) * (size_t(y) + size_t(size[1]) * size_t(z)));
    }
    bool solid(int x, int y, int z) const {
        if (x < 0 || y < 0 || z < 0 || x >= size[0] || y >= size[1] || z >= size[2]) return false;
        const uint8_t* p = voxel(x, y, z);
        return p[0] != 0 || p[1] != 0 || p[2] != 0;
    }
};

// The outer faces of a model, made once.
struct Mesh {
    std::vector<Vertex> verts;    // six a face (two triangles), in voxels round the box's middle; argb is the voxel's colour, opaque
    std::vector<uint8_t> dirs;    // one a face: axis * 2, plus 1 when it looks along +axis (axis 0 is x, 1 y, 2 z)
    float half[3] = {0, 0, 0};    // half the model's sizes: a vertex plus this is on the voxel grid
    size_t faces() const { return dirs.size(); }
};

// A definition checked and converted.
struct Params {
    int64_t units[3] = {0, 0, 0};   // the middle of the model's box, world units
    float rotation[3] = {0, 0, 0};  // yaw, pitch, roll in degrees
    float voxel_size = 0.1f;        // blocks
    float color[4] = {1, 1, 1, 1};
    float alpha = 1;
    bool solid = false;             // EM_GHOST_SOLID: it also writes the depth
};

// The slow part of a spawn, the outer faces of a big model, made away from the game's thread (every effect
// that builds a 3D mesh builds it on a worker thread): the model is read at the call (the caller's bytes may go), `run` makes the
// faces on a worker, and Manager::collect takes them once `done` is set. Until then the ghost has no faces to draw.
struct Build {
    Model model;
    Mesh mesh;
    std::string why;        // when !ok
    bool ok = false;
    std::atomic<bool> done{false};
    void run();
};

struct Ghost {
    uint32_t id = 0;
    Params p;
    Mesh mesh;
    std::shared_ptr<Build> build;   // its faces, while they are being made
    bool failed = false;            // the build said no: the ghost is dropped at the next collect
};

inline bool finite(float v) { return std::isfinite(v); }
inline float clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }

// A ghost writes the depth when it is EM_GHOST_SOLID, or opaque now: its drawn alpha, a byte, is 255.
inline bool writes_depth(const Params& p) { return p.solid || clamp01(p.color[3]) * clamp01(p.alpha) * 255.0f >= 254.5f; }

// Reads a model from its bytes. False, with the reason, when the length does not match the sizes, a size is 0 or above 256, or the
// model has no voxel.
inline bool parse_cub(const uint8_t* data, size_t n, Model* out, std::string* why) {
    if (!data || n < 12) {
        *why = "the model is shorter than its 12-byte header";
        return false;
    }
    uint32_t s[3];
    for (int i = 0; i < 3; ++i)
        s[i] = uint32_t(data[4 * i]) | uint32_t(data[4 * i + 1]) << 8 | uint32_t(data[4 * i + 2]) << 16 | uint32_t(data[4 * i + 3]) << 24;
    for (uint32_t v : s)
        if (v == 0 || v > uint32_t(kMaxCubSize)) {
            *why = "a size of the model is 0 or above 256";
            return false;
        }
    const size_t voxels = size_t(s[0]) * s[1] * s[2];
    if (n != 12 + 3 * voxels) {
        *why = "the length of the model (" + std::to_string(n) + " bytes) does not match its sizes " + std::to_string(s[0]) + "x" +
               std::to_string(s[1]) + "x" + std::to_string(s[2]);
        return false;
    }
    Model m;
    for (int i = 0; i < 3; ++i) m.size[i] = int(s[i]);
    m.rgb.assign(data + 12, data + n);
    bool any = false;
    for (size_t i = 0; i < voxels && !any; ++i) any = m.rgb[3 * i] != 0 || m.rgb[3 * i + 1] != 0 || m.rgb[3 * i + 2] != 0;
    if (!any) {
        *why = "the model has no voxel";
        return false;
    }
    *out = std::move(m);
    return true;
}

// Builds the outer faces of `m`: a flood fill from outside the model's box marks the empty voxels the outside reaches, and a face
// is made where a solid voxel borders one. False, with the reason, when there are more than kMaxFaces. `open` skips the fill and
// takes every empty voxel for outside: right for a model with no closed hollow (the swirl's thin points and tails), and far cheaper.
inline bool build_mesh(const Model& m, Mesh* out, std::string* why, bool open = false) {
    const int px = m.size[0] + 2, py = m.size[1] + 2, pz = m.size[2] + 2;   // the box with an empty layer all round
    const auto at = [&](int x, int y, int z) { return size_t(x) + size_t(px) * (size_t(y) + size_t(py) * size_t(z)); };
    // The fill's map of the padded box: 2 a solid voxel, 1 an empty one the outside reaches, 0 an empty one it does not (a closed
    // hollow). The padding is outside; the fill starts from every empty voxel of the box's own faces and only ever visits the box's
    // voxels, so its steps need no bounds checks, and the whole is one pass over small integers (decoding each index with divisions
    // and calling solid() for every neighbour is 5 to 20 times slower).
    std::vector<uint8_t> grid;
    if (!open) {
        grid.assign(size_t(px) * py * pz, 0);
        for (int z = 0; z < pz; ++z)
            for (int y = 0; y < py; ++y) {
                uint8_t* row = grid.data() + at(0, y, z);
                if (z == 0 || z == pz - 1 || y == 0 || y == py - 1) {
                    std::fill(row, row + px, uint8_t(1));
                } else {
                    row[0] = 1;
                    row[px - 1] = 1;
                }
            }
        const uint8_t* c = m.rgb.data();
        for (int z = 0; z < m.size[2]; ++z)
            for (int y = 0; y < m.size[1]; ++y) {
                uint8_t* row = grid.data() + at(1, y + 1, z + 1);
                for (int x = 0; x < m.size[0]; ++x, c += 3)
                    if (c[0] != 0 || c[1] != 0 || c[2] != 0) row[x] = 2;
            }
        std::vector<uint32_t> todo;
        const auto seed = [&](int x, int y, int z) {
            const size_t i = at(x, y, z);
            if (grid[i] == 0) {
                grid[i] = 1;
                todo.push_back(uint32_t(i));
            }
        };
        for (int z = 1; z <= m.size[2]; ++z)
            for (int y = 1; y <= m.size[1]; ++y) {
                if (z == 1 || z == m.size[2] || y == 1 || y == m.size[1]) {
                    for (int x = 1; x <= m.size[0]; ++x) seed(x, y, z);
                } else {
                    seed(1, y, z);
                    seed(m.size[0], y, z);
                }
            }
        const ptrdiff_t sy = px, sz = ptrdiff_t(px) * py;
        const ptrdiff_t around[6] = {-1, 1, -sy, sy, -sz, sz};
        while (!todo.empty()) {
            const ptrdiff_t i = ptrdiff_t(todo.back());
            todo.pop_back();
            for (const ptrdiff_t d : around) {
                uint8_t& g = grid[size_t(i + d)];
                if (g == 0) {
                    g = 1;
                    todo.push_back(uint32_t(i + d));
                }
            }
        }
    }
    // The solid voxels, in the order the faces are made in (z, then y, then x): found once, skipping the empty bytes eight at a
    // time (a model is mostly empty: a ring step is 1 % solid), so the faces' vectors can be sized before they are filled.
    struct Cell {
        int x, y, z;
        const uint8_t* c;
    };
    std::vector<Cell> cells;
    {
        const size_t row = size_t(m.size[0]) * 3;
        const uint8_t* base = m.rgb.data();
        for (int z = 0; z < m.size[2]; ++z)
            for (int y = 0; y < m.size[1]; ++y) {
                const uint8_t* r = base + (size_t(y) + size_t(m.size[1]) * size_t(z)) * row;
                size_t b = 0;
                while (b < row) {
                    uint64_t w;
                    while (b + 8 <= row && (std::memcpy(&w, r + b, 8), w == 0)) b += 8;
                    if (b + 8 <= row && w != 0) {
                        while (r[b] == 0) ++b;   // the first used byte of the word
                    } else {
                        while (b < row && r[b] == 0) ++b;
                        if (b >= row) break;
                    }
                    const size_t x = b / 3;
                    cells.push_back(Cell{int(x), y, z, r + x * 3});
                    b = (x + 1) * 3;
                }
            }
    }
    Mesh mesh;
    mesh.verts.reserve(cells.size() * 4 * 6);
    mesh.dirs.reserve(cells.size() * 4);
    const float half[3] = {m.size[0] * 0.5f, m.size[1] * 0.5f, m.size[2] * 0.5f};
    std::copy(half, half + 3, mesh.half);
    for (const Cell& cell : cells) {
        const int x = cell.x, y = cell.y, z = cell.z;
        const uint8_t* c = cell.c;
        const uint32_t argb = 0xFF000000u | uint32_t(c[0]) << 16 | uint32_t(c[1]) << 8 | uint32_t(c[2]);
        for (int axis = 0; axis < 3; ++axis)
            for (int side = 0; side < 2; ++side) {
                int n[3] = {x + 1, y + 1, z + 1};
                n[axis] += side ? 1 : -1;
                if (open ? m.solid(n[0] - 1, n[1] - 1, n[2] - 1) : grid[at(n[0], n[1], n[2])] != 1) continue;
                if (mesh.dirs.size() >= kMaxFaces) {
                    *why = "the model has more than " + std::to_string(kMaxFaces) + " outer faces";
                    return false;
                }
                // The quad: corners 0 (lo), 1 (+u), 2 (+u +v), 3 (+v), with u, v the next two axes.
                float lo[3] = {x - half[0], y - half[1], z - half[2]};
                if (side) lo[axis] += 1.0f;
                const int u = (axis + 1) % 3, v = (axis + 2) % 3;
                float q[4][3];
                for (auto& p : q) std::copy(lo, lo + 3, p);
                q[1][u] += 1;
                q[2][u] += 1;
                q[2][v] += 1;
                q[3][v] += 1;
                static const int kForward[6] = {0, 1, 2, 0, 2, 3}, kBackward[6] = {0, 2, 1, 0, 3, 2};
                const int* order = side ? kForward : kBackward;
                for (int k = 0; k < 6; ++k) mesh.verts.push_back(Vertex{q[order[k]][0], q[order[k]][1], q[order[k]][2], argb});
                mesh.dirs.push_back(uint8_t(axis * 2 + side));
            }
    }
    *out = std::move(mesh);
    return true;
}

// The rotation of `rot` (yaw, pitch, roll in degrees) as m[row][column]; its columns are the model's x, y and z axes in the
// world. It is Rz(yaw) * Rx(pitch) * Ry(roll): roll about the model's y first, then pitch about x, then yaw about up. Yaw 90
// takes the model's +y to west (-1, 0, 0), as a creature's yaw does; pitch 90 takes it up; roll 90 takes the model's +x down.
inline void rotation(const float rot[3], double m[3][3]) {
    const double k = 3.14159265358979323846 / 180.0;
    const double cy = std::cos(rot[0] * k), sy = std::sin(rot[0] * k);
    const double cp = std::cos(rot[1] * k), sp = std::sin(rot[1] * k);
    const double cr = std::cos(rot[2] * k), sr = std::sin(rot[2] * k);
    const double z[3][3] = {{cy, -sy, 0}, {sy, cy, 0}, {0, 0, 1}};
    const double x[3][3] = {{1, 0, 0}, {0, cp, -sp}, {0, sp, cp}};
    const double y[3][3] = {{cr, 0, sr}, {0, 1, 0}, {-sr, 0, cr}};
    double zx[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) zx[r][c] = z[r][0] * x[0][c] + z[r][1] * x[1][c] + z[r][2] * x[2][c];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) m[r][c] = zx[r][0] * y[0][c] + zx[r][1] * y[1][c] + zx[r][2] * y[2][c];
}

// The Direct3D world matrix (row vectors, v' = v * W, as _11 to _44) that puts a model-local vertex v (voxels) at
// centre + m * v * voxel (blocks).
inline void world_matrix(const double m[3][3], double voxel, const double centre[3], float out[16]) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) out[r * 4 + c] = float(m[c][r] * voxel);   // row r is the model's axis r in the world
        out[r * 4 + 3] = 0.0f;
    }
    for (int c = 0; c < 3; ++c) out[12 + c] = float(centre[c]);
    out[15] = 1.0f;
}

// The camera at `eye` (blocks) in the model's own voxels, for the model at `centre` (blocks) turned by `m`: m^T (eye - centre) / voxel.
inline void eye_in_model(const double m[3][3], const double centre[3], double voxel, const double eye[3], double out[3]) {
    const double d[3] = {eye[0] - centre[0], eye[1] - centre[1], eye[2] - centre[2]};
    for (int c = 0; c < 3; ++c) out[c] = (m[0][c] * d[0] + m[1][c] * d[1] + m[2][c] * d[2]) / voxel;
}

// The shade of a face whose outward normal in the world is `n` (a unit vector): 1 for a face looking up, 0.5 for one looking down,
// 0.65 to 0.85 for the sides (east is the brightest side, then north), so the shape reads without a light.
inline float shade(const double n[3]) {
    return std::min(1.0f, std::max(0.0f, float(0.75 + 0.10 * n[0] + 0.05 * n[1] + 0.25 * n[2])));
}

// Appends to `out` the faces of `mesh` that face the camera at `eye_local` (eye_in_model): the camera is on the outer side of the
// face's plane. Each vertex's colour is its voxel's times `color` times the shade of the face's normal turned by `m` (the world's
// up stays bright however the model turns), and its alpha is color[3] * alpha. Returns how many faces it added.
// The faces are added farthest voxel first, so that drawn in this order without writing the depth a nearer part of the model lies
// over a farther one. A voxel can be in front of another only when it is fewer grid steps from the camera's cell (the sum over the
// three axes), so that sum, counted down, is the order; the faces of one voxel that the camera sees do not overlap.
inline size_t build_visible(const Mesh& mesh, const double m[3][3], const double eye_local[3], const float color[4], float alpha,
                            std::vector<Vertex>& out) {
    const float a = clamp01(color[3]) * clamp01(alpha);
    if (a <= 0.0f) return 0;
    const uint32_t ab = uint32_t(a * 255.0f + 0.5f) << 24;
    float mul[6][3];
    for (int d = 0; d < 6; ++d) {
        const int axis = d / 2;
        const double sign = (d & 1) ? 1.0 : -1.0;
        const double n[3] = {sign * m[0][axis], sign * m[1][axis], sign * m[2][axis]};
        const float s = shade(n);
        for (int c = 0; c < 3; ++c) mul[d][c] = clamp01(color[c]) * s;
    }
    // The camera's cell. Beyond the grid (at most kMaxCubSize cells) every place farther out gives the same order.
    int eye[3];
    for (int c = 0; c < 3; ++c)
        eye[c] = int(std::floor(std::min(std::max(eye_local[c] + mesh.half[c], -1.0), double(kMaxCubSize))));
    // The faces the camera sees and each one's grid steps from that cell, then a counting sort on the steps.
    constexpr int kSteps = 3 * (kMaxCubSize + 1) + 1;
    static std::vector<std::pair<uint32_t, uint16_t>> seen;
    seen.clear();
    uint32_t slot[kSteps] = {};
    for (size_t f = 0; f < mesh.dirs.size(); ++f) {
        const int d = mesh.dirs[f], axis = d / 2;
        const Vertex* v = &mesh.verts[f * 6];
        const float lo[3] = {v[0].x, v[0].y, v[0].z};   // the quad's lowest corner
        const bool sees = (d & 1) ? eye_local[axis] > lo[axis] : eye_local[axis] < lo[axis];
        if (!sees) continue;
        int steps = 0;
        for (int c = 0; c < 3; ++c) {
            const int cell = int(lo[c] + mesh.half[c] + 0.5f) - (c == axis && (d & 1) ? 1 : 0);
            steps += std::abs(cell - eye[c]);
        }
        seen.emplace_back(uint32_t(f), uint16_t(steps));
        ++slot[steps];
    }
    uint32_t next = 0;
    for (int s = kSteps - 1; s >= 0; --s) {   // the most steps first
        const uint32_t n = slot[s];
        slot[s] = next;
        next += n;
    }
    const size_t first = out.size();
    out.resize(first + seen.size() * 6);
    for (const auto& face : seen) {
        const size_t f = face.first;
        const int d = mesh.dirs[f];
        const Vertex* v = &mesh.verts[f * 6];
        Vertex* to = &out[first + size_t(slot[face.second]++) * 6];
        const uint32_t src = v[0].argb;
        const auto ch = [&](int shift, int c) { return uint32_t(float((src >> shift) & 0xFF) * mul[d][c] + 0.5f); };
        const uint32_t argb = ab | std::min(255u, ch(16, 0)) << 16 | std::min(255u, ch(8, 1)) << 8 | std::min(255u, ch(0, 2));
        for (int k = 0; k < 6; ++k) to[k] = Vertex{v[k].x, v[k].y, v[k].z, argb};
    }
    return seen.size();
}

// Checks a definition and reads its model, without making the faces (make_ghost does, and Build does on a worker). False, with
// the reason, when it is refused.
inline bool make_ghost_model(const EmGhostDef* d, Params* p, Model* model, std::string* why) {
    constexpr uint32_t kMinSize = offsetof(EmGhostDef, alpha) + sizeof(float);   // the whole of version 1
    if (!d) {
        *why = "the definition is NULL";
        return false;
    }
    if (d->size < kMinSize) {
        *why = "def->size is " + std::to_string(d->size) + ", below " + std::to_string(kMinSize);
        return false;
    }
    const float f[9] = {d->rotation[0], d->rotation[1], d->rotation[2], d->voxel_size, d->color[0],
                        d->color[1],    d->color[2],    d->color[3],    d->alpha};
    for (float v : f)
        if (!finite(v)) {
            *why = "a field is not a number";
            return false;
        }
    if (!(d->voxel_size > 0.0f)) {
        *why = "voxel_size is not above 0";
        return false;
    }
    if (!d->cub) {
        *why = "cub is NULL";
        return false;
    }
    Params q;
    for (int i = 0; i < 3; ++i) {
        q.units[i] = d->pos[i];
        q.rotation[i] = d->rotation[i];
    }
    q.voxel_size = std::min(d->voxel_size, kMaxVoxel);
    const bool no_color = d->color[0] == 0.0f && d->color[1] == 0.0f && d->color[2] == 0.0f && d->color[3] == 0.0f;
    for (int i = 0; i < 4; ++i) q.color[i] = no_color ? 1.0f : clamp01(d->color[i]);
    q.alpha = clamp01(d->alpha);
    q.solid = (d->flags & EM_GHOST_SOLID) != 0;
    Model parsed;
    if (!parse_cub(reinterpret_cast<const uint8_t*>(d->cub), d->cub_size, &parsed, why)) return false;
    *p = q;
    *model = std::move(parsed);
    return true;
}

// The whole of it on the caller's thread.
inline bool make_ghost(const EmGhostDef* d, Params* p, Mesh* mesh, std::string* why) {
    Params q;
    Model model;
    Mesh built;
    if (!make_ghost_model(d, &q, &model, why) || !build_mesh(model, &built, why)) return false;
    *p = q;
    *mesh = std::move(built);
    return true;
}

inline void Build::run() {
    ok = build_mesh(model, &mesh, &why);
    model = Model();   // the bytes are not wanted again: a big model is megabytes
    done.store(true, std::memory_order_release);
}

// The ghosts alive.
class Manager {
public:
    // The new id (1 or more), or 0 when kMaxGhosts are alive. With `build`, the faces come from it once it is done (collect).
    uint32_t spawn(const Params& p, Mesh&& mesh, std::shared_ptr<Build> build = nullptr) {
        if (ghosts_.size() >= kMaxGhosts) return 0;
        Ghost g;
        g.id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        g.p = p;
        g.mesh = std::move(mesh);
        g.build = std::move(build);
        ghosts_.push_back(std::move(g));
        return ghosts_.back().id;
    }
    // Takes the faces of the builds that are done and drops the ghosts whose build failed (a ghost has no age: it stays until
    // cancelled).
    void collect() {
        for (auto& g : ghosts_) {
            if (!g.build || !g.build->done.load(std::memory_order_acquire)) continue;
            if (g.build->ok) {
                g.mesh = std::move(g.build->mesh);
            } else {
                failures_.push_back(g.build->why);
                g.failed = true;
            }
            g.build.reset();
        }
        ghosts_.erase(std::remove_if(ghosts_.begin(), ghosts_.end(), [](const Ghost& g) { return g.failed; }), ghosts_.end());
    }
    // The reasons of the builds that failed since the last call (their ghosts were dropped).
    std::vector<std::string> take_failures() {
        std::vector<std::string> out;
        out.swap(failures_);
        return out;
    }
    // A new place, rotation and opacity; NULL keeps the place or the rotation, an alpha below 0 (or not a number) keeps it.
    bool set(uint32_t id, const int64_t* units, const float* rot, float alpha) {
        for (auto& g : ghosts_) {
            if (g.id != id) continue;
            if (units)
                for (int i = 0; i < 3; ++i) g.p.units[i] = units[i];
            if (rot && finite(rot[0]) && finite(rot[1]) && finite(rot[2]))
                for (int i = 0; i < 3; ++i) g.p.rotation[i] = rot[i];
            if (finite(alpha) && alpha >= 0.0f) g.p.alpha = clamp01(alpha);
            return true;
        }
        return false;
    }
    bool cancel(uint32_t id) {
        for (size_t i = 0; i < ghosts_.size(); ++i)
            if (ghosts_[i].id == id) {
                ghosts_.erase(ghosts_.begin() + i);
                return true;
            }
        return false;
    }
    void clear() { ghosts_.clear(); }
    size_t size() const { return ghosts_.size(); }
    bool empty() const { return ghosts_.empty(); }
    const std::vector<Ghost>& ghosts() const { return ghosts_; }

private:
    std::vector<Ghost> ghosts_;
    std::vector<std::string> failures_;
    uint32_t next_id_ = 1;
};

}  // namespace ghost
