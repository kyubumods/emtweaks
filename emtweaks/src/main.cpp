// emtweaks: additional utilities and particles for Cube World Alpha.
//
// EMTweaks is the mod other mods depend on for custom effects. It adds:
//  * the shockwave: a flat ring that expands and fades, placed in the 3D world with any facing (a ring on the ground, a wall of
//    rings, a tilted one), not a billboard. Other mods ask for one through the interface `emtweaks:shockwave`
//    (api/emtweaks.h); the console command `emtweaks:shockwave` makes one by hand.
//  * the game's own particles by name: the interface `emtweaks:particles` (a table of presets over Kyubu's `particle_spawn`), the
//    console commands `emtweaks:particle` and `emtweaks:particle_types`, and `emtweaks:trace`, which counts what the game itself
//    pushes and from which call site.
//  * the beam: a see-through, pixelated ray of light that can be moved (`emtweaks:beam`, src/beam.hpp), and the ghost: a voxel
//    model drawn see-through at any angle (`emtweaks:ghost`, src/ghost.hpp). Both are drawn with the shockwaves.
//  * the circle: a magic circle (a ring of fire with a star inside) built as voxel models at the spawn for its radius, so a
//    larger one has more voxels, not larger ones, and drawn like a ghost (`emtweaks:circle`, src/circle.hpp). It can be summoned
//    by points that come down onto it.
//  * the swirl: a ring of fiery points with tails of sparks, built as one voxel model and turned round a centre a mod moves, or
//    brought down onto a spot (`emtweaks:swirl`, src/swirl.hpp); the circle's summon is one.
//
// How it is drawn:
//  * The effects are drawn from Kyubu's render_draw_register_at at KY_DRAW_AFTER_WORLD: all of the world is drawn and the game
//    has not yet cleared the depth for the interface, so they are depth-tested against the world and the interface is drawn
//    over them. The camera and the draw space are the callback's frame.
//  * The ring is drawn with the fixed-function pipeline, so the mod needs no shader of its own. Every device state it
//    changes is put back.
//  * The metal marks are drawn with the game's terrain shader, right after the game's own draw of each marked slice.
//
// Builds with MinGW (i686) and MSVC (Win32).
#include <windows.h>

#include <d3d9.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <string>
#include <unordered_map>
#include <vector>

#include <cubeworld/cubeworld.h>

#include "beam.hpp"
#include "circle.hpp"
#include "ghost.hpp"
#include "kyubu.hpp"
#include "metal.hpp"
#include "particles.hpp"
#include "shockwave.hpp"
#include "swirl.hpp"
#include "pulse.hpp"
#include "flakes.hpp"
#include "chains.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;

// ---- the effects --------------------------------------------------------------------------------------------------------
std::mutex g_mu;                 // the interface may be called from a mod's VM; drawing is on the game's thread
shockwave::Manager g_fx;
beam::Manager g_beams;
ghost::Manager g_ghosts;
circle::Manager g_circles;
swirl::Manager g_swirls;
pulse::Manager g_pulses;
flakes::Manager g_flakes;
chains::Manager g_chains;
bool g_logged_pulses_full = false, g_logged_chains_full = false, g_logged_flakes_full = false;
bool g_logged_full = false, g_logged_beams_full = false, g_logged_ghosts_full = false, g_logged_circles_full = false,
     g_logged_swirls_full = false;

// ---- the camera ---------------------------------------------------------------------------------------------------------
struct Camera {
    float view[16], proj[16];
};
Camera g_camera{};               // the camera of the latest frame drawn
bool g_camera_valid = false;
uint32_t g_camera_frames = 0;
bool g_debug = false;            // config `debug`: log what the drawing sees, and mark where the first ring should be on the screen

// cube::CubeShader::setMatrices(this, world, view, projection) (thiscall, ret 0xC) sets the world vertex shader's matrices. Only
// metal needs it: the world matrix says which chunk slice the next draw is.
using SetMatricesFn = void(__fastcall*)(void* self, void* edx, const float* world, const float* view, const float* proj);
SetMatricesFn g_set_matrices_next = nullptr;

// ---- metal: the state the draw hooks share ----------------------------------------------------------------------------------
std::mutex g_metal_mu;                  // the sets and the cache; the interface may be called from a mod's VM
metal::Manager g_metal;
std::atomic<bool> g_metal_live{false};  // a set is alive
bool g_metal_enabled = true;            // config `metal`
KyubuId g_metal_draw_hook = 0;          // the device's DrawIndexedPrimitive, hooked once a set exists
uintptr_t g_metal_controller = 0;       // cube::GameController, read at frame.begin
bool g_metal_map = false;               // the map screen is open
bool g_metal_armed = false;             // the next indexed draw is a slice whose column holds marks
metal::Slice g_metal_slice;

// A world matrix that places a chunk slice whose column holds marks arms the next draw. The game draws in a space that follows
// the camera's focus: cube::GameController.render_origin is added to a position's x and y (world units; z is not moved).
void metal_arm(const float* world) {
    g_metal_armed = false;
    if (!world || !g_metal_controller || g_metal_map || !g_metal_live.load(std::memory_order_relaxed)) return;
    const int64_t* origin = reinterpret_cast<const int64_t*>(g_metal_controller + offsetof(cube_GameController, render_origin));
    metal::Slice slice;
    if (!metal::read_chunk_matrix(world, origin[0], origin[1], &slice)) return;
    std::lock_guard<std::mutex> lock(g_metal_mu);
    if (!g_metal.has_column(slice.cx, slice.cy)) return;
    g_metal_slice = slice;
    g_metal_armed = true;
}

void __fastcall set_matrices_hook(void* self, void* edx, const float* world, const float* view, const float* proj) {
    if (g_metal_draw_hook) metal_arm(world);
    g_set_matrices_next(self, edx, world, view, proj);
}

// ---- drawing ------------------------------------------------------------------------------------------------------------
IDirect3DDevice9* g_device = nullptr;
KyubuId g_draw_id = 0;           // the draw callback after the world
bool g_warned_state_block = false;
float g_lift = 0.03f;            // blocks: how far a ring stands off its plane, towards the camera
float g_depth_bias = -0.00005f;
float g_pixel_default = 0.25f;   // blocks per cell when a caller does not say; 0 is smooth
uint32_t g_frames_drawn = 0, g_rings_drawn = 0, g_beams_drawn = 0, g_ghosts_drawn = 0,
         g_circles_drawn = 0, g_swirls_drawn = 0;
uint32_t g_pulses_drawn = 0, g_chains_drawn = 0, g_flakes_drawn = 0;

D3DMATRIX to_d3d(const float* m) {
    D3DMATRIX r;
    std::memcpy(&r, m, sizeof r);
    return r;
}

uint32_t game_controller() {
    static uintptr_t controller = 0;
    if (!controller) controller = g_mod->symbol("cube::game_controller");
    uint32_t gc = 0;
    if (!controller || !g_mod->read(controller, gc)) return 0;
    return gc;
}

// The map screen: cube::GameController.map_open is set by the map button and the teleport statue, and while it is set the game
// draws the world again from straight above as the map. The draw callback is told by its frame; metal asks here.
bool map_open() {
    const uint32_t gc = game_controller();
    uint8_t open = 0;
    return gc && g_mod->read(gc + offsetof(cube_GameController, map_open), open) && open;
}

// A point's position on the screen (clip space), the way the world shader puts it: view, then projection, row vectors.
void project_point(const double p[3], float out[4]) {
    const float* view = g_camera.view;
    const float* proj = g_camera.proj;
    float v[4];
    for (int j = 0; j < 4; ++j) v[j] = float(p[0]) * view[j] + float(p[1]) * view[4 + j] + float(p[2]) * view[8 + j] + view[12 + j];
    for (int j = 0; j < 4; ++j) out[j] = v[0] * proj[j] + v[1] * proj[4 + j] + v[2] * proj[8 + j] + v[3] * proj[12 + j];
}

// Debug: small squares in screen space (pre-transformed vertices) at where the camera puts the ring's centre (white) and four points
// of its outer edge: east red, west green, north blue, south yellow. They sit on the ring when the ring is where it should be.
void draw_marks(IDirect3DDevice9* dev, const shockwave::Params& p, const double c[3], float width, float height) {
    const double outer = double(p.inner_radius + p.thickness);
    struct Mark {
        double d[3];
        D3DCOLOR col;
    } marks[] = {{{0, 0, 0}, 0xffffffff}, {{outer, 0, 0}, 0xffff0000}, {{-outer, 0, 0}, 0xff00ff00}, {{0, outer, 0}, 0xff0000ff}, {{0, -outer, 0}, 0xffffff00}};
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    for (const Mark& m : marks) {
        const double q[3] = {c[0] + m.d[0], c[1] + m.d[1], c[2] + m.d[2]};
        float o[4];
        project_point(q, o);
        if (o[3] <= 0.01f) continue;
        const float px = (o[0] / o[3] * 0.5f + 0.5f) * width, py = (0.5f - o[1] / o[3] * 0.5f) * height;
        struct V {
            float x, y, z, rhw;
            DWORD c;
        } v[6] = {{px - 6, py - 6, 0, 1, m.col}, {px + 6, py - 6, 0, 1, m.col}, {px - 6, py + 6, 0, 1, m.col},
                  {px + 6, py - 6, 0, 1, m.col}, {px + 6, py + 6, 0, 1, m.col}, {px - 6, py + 6, 0, 1, m.col}};
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, v, sizeof(V));
    }
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
}

// One swirl's model, placed for `age` from the centre `base` (render space, blocks) and drawn as a ghost is, seen from `eye`; an
// additive one adds its light, and the blend is put back after it.
void draw_swirl(IDirect3DDevice9* dev, const swirl::Params& p, const ghost::Mesh& mesh, double age, const double base[3], const double eye[3],
                float alpha) {
    if (alpha <= 0.0f) return;
    swirl::Placement pl;
    swirl::place(p, age, base, &pl);
    if (pl.voxel <= 1e-6) return;
    static std::vector<ghost::Vertex> faces;
    static const float kWhite[4] = {1, 1, 1, 1};
    faces.clear();
    double local[3];
    ghost::eye_in_model(pl.m, pl.centre, pl.voxel, eye, local);
    if (!ghost::build_visible(mesh, pl.m, local, kWhite, alpha, faces)) return;
    float wm[16];
    ghost::world_matrix(pl.m, pl.voxel, pl.centre, wm);
    D3DMATRIX w;
    std::memcpy(&w, wm, sizeof w);
    dev->SetTransform(D3DTS_WORLD, &w);
    if (p.additive) dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    constexpr size_t kChunk = 3 * 0x8000;
    for (size_t at = 0; at < faces.size(); at += kChunk)
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(std::min(kChunk, faces.size() - at) / 3), faces.data() + at, sizeof(ghost::Vertex));
    if (p.additive) dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
}

// A model drawn as a ghost is: turned by `m` (orthonormal), stretched along its own axes by `scale`, the middle of its box at
// `centre` (render space, blocks), seen from `eye`; an additive one adds its light, and the blend is put back after it.
void draw_model(IDirect3DDevice9* dev, const double m[3][3], const double scale[3], double voxel, const double centre[3], const double eye[3],
                const ghost::Mesh& mesh, float alpha, bool additive) {
    if (alpha <= 0.0f || mesh.faces() == 0 || voxel <= 1e-6) return;
    for (int i = 0; i < 3; ++i)
        if (scale[i] <= 1e-6) return;
    static std::vector<ghost::Vertex> faces;
    static const float kWhite[4] = {1, 1, 1, 1};
    faces.clear();
    double local[3];
    ghost::eye_in_model(m, centre, voxel, eye, local);
    for (int i = 0; i < 3; ++i) local[i] /= scale[i];
    if (!ghost::build_visible(mesh, m, local, kWhite, alpha, faces)) return;
    double ms[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) ms[r][c] = m[r][c] * scale[c];
    float wm[16];
    ghost::world_matrix(ms, voxel, centre, wm);
    D3DMATRIX w;
    std::memcpy(&w, wm, sizeof w);
    dev->SetTransform(D3DTS_WORLD, &w);
    if (additive) dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    constexpr size_t kChunk = 3 * 0x8000;
    for (size_t at = 0; at < faces.size(); at += kChunk)
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(std::min(kChunk, faces.size() - at) / 3), faces.data() + at, sizeof(ghost::Vertex));
    if (additive) dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
}

void draw_effects(IDirect3DDevice9* dev, const KyubuDrawFrame& frame) {
    std::lock_guard<std::mutex> lock(g_mu);
    if ((g_fx.empty() && g_beams.empty() && g_ghosts.empty() && g_circles.empty() && g_swirls.empty() && g_pulses.empty() && g_chains.empty() && g_flakes.empty()) ) return;
    const int64_t* org = frame.origin;

    // What the draw changes is put back from a state block taken first. (Get* calls would not do on a pure device.)
    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) {
        if (!g_warned_state_block) {
            g_warned_state_block = true;
            g_mod->warn("cannot save the device's state: shockwaves, beams and ghosts are not drawn");
        }
        return;
    }
    D3DVIEWPORT9 vp{};
    dev->GetViewport(&vp);
    const float width = vp.Width ? float(vp.Width) : 1024.0f, height = vp.Height ? float(vp.Height) : 768.0f;
    if (g_debug && !g_frames_drawn)
        g_mod->info("device before the first draw: viewport %lu %lu %lux%lu z %.2f..%.2f",
                    (unsigned long)vp.X, (unsigned long)vp.Y, (unsigned long)vp.Width, (unsigned long)vp.Height, vp.MinZ, vp.MaxZ);

    // The fixed-function pipeline, alpha-blended, tested against the world's depth and not written to it.
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetTexture(0, nullptr);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_CLIPPING, TRUE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);
    dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
    DWORD bias_bits = 0;
    std::memcpy(&bias_bits, &g_depth_bias, sizeof bias_bits);
    dev->SetRenderState(D3DRS_DEPTHBIAS, bias_bits);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    const D3DMATRIX view = to_d3d(g_camera.view), proj = to_d3d(g_camera.proj);
    dev->SetTransform(D3DTS_VIEW, &view);
    dev->SetTransform(D3DTS_PROJECTION, &proj);

    const float* eye = frame.eye;

    // Flakes first: they are solid, so they write the depth and the see-through effects drawn after them blend over them.
    static std::vector<flakes::Vertex> flake_verts;
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    for (const auto& fe : g_flakes.effects()) {
        flakes::build_vertices(fe, flake_verts);
        if (flake_verts.empty()) continue;
        D3DMATRIX w = {};
        w._11 = w._22 = w._33 = w._44 = 1.0f;
        w._41 = float(double(fe.p.units[0] + org[0]) / flakes::kUnitsPerBlock);
        w._42 = float(double(fe.p.units[1] + org[1]) / flakes::kUnitsPerBlock);
        w._43 = float(double(fe.p.units[2]) / flakes::kUnitsPerBlock);
        dev->SetTransform(D3DTS_WORLD, &w);
        constexpr size_t kChunk = 3 * 0x8000;   // vertices a call
        for (size_t at = 0; at < flake_verts.size(); at += kChunk)
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(std::min(kChunk, flake_verts.size() - at) / 3), flake_verts.data() + at, sizeof(flakes::Vertex));
        ++g_flakes_drawn;
    }
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);

    static shockwave::Vertex verts[shockwave::kRingVertices];
    static std::vector<shockwave::Vertex> cells;
    bool first = true;
    for (const auto& e : g_fx.effects()) {
        const shockwave::Vertex* data = verts;
        UINT tris = shockwave::kSegments * 2;
        if (e.p.pixel_size > 0.0f) {
            if (!shockwave::build_pixel_ring(e.p, e.age, cells)) continue;
            data = cells.data();
            tris = UINT(cells.size() / 3);
        } else if (!shockwave::build_ring(e.p, e.age, verts)) continue;
        // Stand the ring off its plane, on the camera's side, so that it does not fight a surface it lies on.
        double c[3] = {double(e.p.units[0] + org[0]) / shockwave::kUnitsPerBlock, double(e.p.units[1] + org[1]) / shockwave::kUnitsPerBlock,
                       double(e.p.units[2]) / shockwave::kUnitsPerBlock};
        const double side = (eye[0] - c[0]) * e.p.facing[0] + (eye[1] - c[1]) * e.p.facing[1] + (eye[2] - c[2]) * e.p.facing[2];
        const double s = (side >= 0 ? 1.0 : -1.0) * g_lift;
        for (int k = 0; k < 3; ++k) c[k] += s * e.p.facing[k];
        D3DMATRIX w = {};
        w._11 = w._22 = w._33 = w._44 = 1.0f;
        w._41 = float(c[0]);
        w._42 = float(c[1]);
        w._43 = float(c[2]);
        dev->SetTransform(D3DTS_WORLD, &w);
        const HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, tris, data, sizeof(shockwave::Vertex));
        ++g_rings_drawn;
        if (g_debug && g_frames_drawn < 3) {
            float cc[4], oo[4];
            project_point(c, cc);
            const double o[3] = {c[0] + double(data[1].x), c[1] + double(data[1].y), c[2] + double(data[1].z)};
            project_point(o, oo);
            g_mod->info("shockwave %u: centre %.2f %.2f %.2f facing %.2f %.2f %.2f -> w %.2f ndc %.2f %.2f %.2f; an outer vertex -> ndc %.2f %.2f (w %.2f); "
                        "colour 0x%08x; draw 0x%08lx",
                        e.id, c[0], c[1], c[2], e.p.facing[0], e.p.facing[1], e.p.facing[2], cc[3], cc[0] / cc[3], cc[1] / cc[3], cc[2] / cc[3],
                        oo[0] / oo[3], oo[1] / oo[3], oo[3], data[0].argb, (unsigned long)hr);
        }
        if (g_debug && first) draw_marks(dev, e.p, c, width, height);
        first = false;
    }

    // Ghosts: the outer faces of each model that are turned towards the camera, placed and turned by the world matrix.
    const double eye_d[3] = {eye[0], eye[1], eye[2]};
    static std::vector<ghost::Vertex> faces;
    // An opaque ghost, or a solid one, writes the depth: its parts, and the other opaque ghosts it is built with, hide one another
    // by where they are, not by the order they are drawn in. Those come first, then the see-through ones, the farthest first.
    struct Drawn {
        const ghost::Ghost* g;
        double c[3];
        bool opaque;
        double distance;   // squared, to the camera
    };
    static std::vector<Drawn> order;
    order.clear();
    for (const auto& g : g_ghosts.ghosts()) {
        if (g.build) continue;   // its faces are still being made
        Drawn d{&g,
                {double(g.p.units[0] + org[0]) / ghost::kUnitsPerBlock, double(g.p.units[1] + org[1]) / ghost::kUnitsPerBlock,
                 double(g.p.units[2]) / ghost::kUnitsPerBlock},
                ghost::writes_depth(g.p),
                0};
        for (int k = 0; k < 3; ++k) d.distance += (d.c[k] - eye_d[k]) * (d.c[k] - eye_d[k]);
        order.push_back(d);
    }
    std::stable_sort(order.begin(), order.end(), [](const Drawn& a, const Drawn& b) {
        return a.opaque != b.opaque ? a.opaque : !a.opaque && a.distance > b.distance;
    });
    for (const auto& drawn : order) {
        const ghost::Ghost& g = *drawn.g;
        const double* c = drawn.c;
        double m[3][3], local[3];
        ghost::rotation(g.p.rotation, m);
        ghost::eye_in_model(m, c, g.p.voxel_size, eye_d, local);
        faces.clear();
        if (!ghost::build_visible(g.mesh, m, local, g.p.color, g.p.alpha, faces)) continue;
        float wm[16];
        ghost::world_matrix(m, g.p.voxel_size, c, wm);
        D3DMATRIX w;
        std::memcpy(&w, wm, sizeof w);
        dev->SetTransform(D3DTS_WORLD, &w);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, drawn.opaque ? TRUE : FALSE);
        constexpr size_t kChunk = 3 * 0x8000;   // vertices a call: far below any device's primitive limit
        for (size_t at = 0; at < faces.size(); at += kChunk)
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(std::min(kChunk, faces.size() - at) / 3), faces.data() + at, sizeof(ghost::Vertex));
        ++g_ghosts_drawn;
    }
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);

    // Circles: the ring and the star of each, drawn as ghosts are, each stretched by its own scale (the flames rising, the star
    // growing in) and turned by the spin. A star not grown in yet is not drawn, nor a circle whose summon has not landed; the
    // summon's points are drawn over the ring.
    static const float kWhite[4] = {1, 1, 1, 1};
    for (const auto& ci : g_circles.circles()) {
        const double base[3] = {double(ci.p.units[0] + org[0]) / circle::kUnitsPerBlock,
                                double(ci.p.units[1] + org[1]) / circle::kUnitsPerBlock, double(ci.p.units[2]) / circle::kUnitsPerBlock};
        const double local = circle::local_age(ci.p, ci.age);
        const float a = local >= 0 ? circle::clamp01(ci.p.alpha) * circle::fade_at(ci.p, local) : 0.0f;
        circle::Placement ring, star;
        circle::place(ci.p, ci.meshes.ring_layers, std::max(local, 0.0), base, g_lift, &ring, &star);
        const int parts = a <= 0.0f ? 0 : ci.meshes.has_star && star.scale[0] > 1e-4 ? 2 : 1;
        // The star first: nothing writes the depth buffer, so what is drawn last lies on top, and the ring must cover the star.
        for (int part = parts - 1; part >= 0; --part) {
            const circle::Placement& pl = part ? star : ring;
            const ghost::Mesh& mesh = part ? ci.meshes.star : ci.meshes.ring;
            double local[3];
            circle::eye_in_model(pl, eye_d, local);
            faces.clear();
            if (!ghost::build_visible(mesh, pl.m, local, kWhite, a, faces)) continue;
            float wm[16];
            circle::world_matrix(pl, wm);
            D3DMATRIX w;
            std::memcpy(&w, wm, sizeof w);
            dev->SetTransform(D3DTS_WORLD, &w);
            constexpr size_t kChunk = 3 * 0x8000;
            for (size_t at = 0; at < faces.size(); at += kChunk)
                dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(std::min(kChunk, faces.size() - at) / 3), faces.data() + at,
                                     sizeof(ghost::Vertex));
        }
        if (circle::summon_on(ci.p, ci.age)) {
            const swirl::Params& sp = ci.p.summon;
            // at height 0 the points stand on the ground, however much they have grown (a tilt's layers lie round them)
            const double up = g_lift + 0.5 * swirl::base_layers(sp.style) * sp.voxel * swirl::size_at(sp, ci.age);
            const double c[3] = {base[0] + sp.axis[0] * up, base[1] + sp.axis[1] * up, base[2] + sp.axis[2] * up};
            const int level = swirl::erode_level(sp, ci.age);
            draw_swirl(dev, sp, level && !ci.meshes.summon_trail.empty() ? ci.meshes.summon_trail[std::min(size_t(level), ci.meshes.summon_trail.size()) - 1] : ci.meshes.summon, ci.age, c, eye_d, circle::clamp01(ci.p.alpha) * swirl::fade_at(sp, ci.age));
        }
        ++g_circles_drawn;
    }

    // Swirls: each its ring's model, turned round its axis.
    for (const auto& sw : g_swirls.swirls()) {
        if (sw.build) continue;   // its model's faces are still being made
        const double c[3] = {double(sw.p.units[0] + org[0]) / swirl::kUnitsPerBlock, double(sw.p.units[1] + org[1]) / swirl::kUnitsPerBlock,
                             double(sw.p.units[2]) / swirl::kUnitsPerBlock};
        draw_swirl(dev, sw.p, sw.mesh, sw.age, c, eye_d, sw.p.alpha * swirl::fade_at(sw.p, sw.age));
        ++g_swirls_drawn;
    }

    // Pulses: the step under the ring's radius, stretched in its plane up to it, standing on the ground.
    for (const auto& pu : g_pulses.pulses()) {
        if (pu.steps.empty()) continue;
        const double base[3] = {double(pu.p.units[0] + org[0]) / pulse::kUnitsPerBlock, double(pu.p.units[1] + org[1]) / pulse::kUnitsPerBlock,
                                double(pu.p.units[2]) / pulse::kUnitsPerBlock};
        double stretch = 1;
        const int k = pulse::step_at(pu.p, int(pu.steps.size()), pulse::radius_at(pu.p, pu.age), &stretch);
        const pulse::Step& st = pu.steps[size_t(k)];
        double e1[3], e2[3];
        swirl::basis(pu.p.axis, e1, e2);
        const double m[3][3] = {{e1[0], e2[0], pu.p.axis[0]}, {e1[1], e2[1], pu.p.axis[1]}, {e1[2], e2[2], pu.p.axis[2]}};
        const double up = g_lift + 0.5 * st.layers * pu.p.voxel;
        const double c[3] = {base[0] + pu.p.axis[0] * up, base[1] + pu.p.axis[1] * up, base[2] + pu.p.axis[2] * up};
        const double scale[3] = {stretch, stretch, 1.0};
        draw_model(dev, m, scale, pu.p.voxel, c, eye_d, st.mesh, pu.p.alpha * st.alpha, pu.p.additive);
        ++g_pulses_drawn;
    }

    // Chains: stretched up from the ground by their rise; in the fade a level's links and its drops, each at its own opacity.
    for (const auto& ch : g_chains.sets()) {
        if (ch.build) continue;   // its models are still being made
        const int lv = chains::level_at(ch.p, ch.age, ch.fade_at);
        if (lv > chains::kLevels) continue;
        static const double kIdentity[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        const double rise = chains::rise_at(ch.p, ch.age);
        const double c[3] = {double(ch.p.units[0] + org[0]) / chains::kUnitsPerBlock, double(ch.p.units[1] + org[1]) / chains::kUnitsPerBlock,
                             double(ch.p.units[2]) / chains::kUnitsPerBlock + g_lift + 0.5 * ch.m.size[2] * ch.p.voxel * rise};
        const double scale[3] = {1.0, 1.0, rise};
        draw_model(dev, kIdentity, scale, ch.p.voxel, c, eye_d, ch.m.links[lv], ch.p.alpha * chains::link_alpha(lv), ch.p.additive);
        if (lv) draw_model(dev, kIdentity, scale, ch.p.voxel, c, eye_d, ch.m.drops[lv], ch.p.alpha * chains::drop_alpha(lv), ch.p.additive);
        ++g_chains_drawn;
    }

    // Beams: each a band about its line, turned towards the camera. The additive ones add their light to what is behind them.
    static std::vector<beam::Vertex> band;
    bool adding = false;
    for (const auto& b : g_beams.beams()) {
        const double s[3] = {double(b.p.units[0] + org[0]) / beam::kUnitsPerBlock, double(b.p.units[1] + org[1]) / beam::kUnitsPerBlock,
                             double(b.p.units[2]) / beam::kUnitsPerBlock};
        const double rel[3] = {eye_d[0] - s[0], eye_d[1] - s[1], eye_d[2] - s[2]};
        if (!beam::build_beam(b.p, b.age, rel, band)) continue;
        if (b.p.additive != adding) {
            adding = b.p.additive;
            dev->SetRenderState(D3DRS_DESTBLEND, adding ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
        }
        D3DMATRIX w = {};
        w._11 = w._22 = w._33 = w._44 = 1.0f;
        w._41 = float(s[0]);
        w._42 = float(s[1]);
        w._43 = float(s[2]);
        dev->SetTransform(D3DTS_WORLD, &w);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(band.size() / 3), band.data(), sizeof(beam::Vertex));
        ++g_beams_drawn;
    }
    if (g_debug && !g_frames_drawn)
        g_mod->info("first frame with effects drawn (%u shockwave(s), %u beam(s), %u ghost(s) alive)", unsigned(g_fx.size()),
                    unsigned(g_beams.size()), unsigned(g_ghosts.size()));
    ++g_frames_drawn;

    // Put the device back.
    saved->Apply();
    saved->Release();
}

// KY_DRAW_AFTER_WORLD, once a frame on the game thread. The frame's matrices are the ones the world was drawn with.
void KYUBU_CALL draw_after_world(const KyubuDrawFrame* frame, void*) {
    // Effects drawn into the map screen's pass would show on the map.
    if ((frame->flags & KY_DRAW_FRAME_MAP) || !g_device) return;
    std::memcpy(g_camera.view, frame->view, sizeof g_camera.view);
    std::memcpy(g_camera.proj, frame->projection, sizeof g_camera.proj);
    if (!g_camera_valid && g_debug) {
        const float* v = g_camera.view;
        const float* p = g_camera.proj;
        g_mod->info("first frame: view row 3 %.2f %.2f %.2f, projection %.3f %.3f %.3f %.3f", v[12], v[13], v[14], p[0], p[5], p[10], p[15]);
    }
    g_camera_valid = true;
    ++g_camera_frames;
    draw_effects(g_device, *frame);
}

// Registered once, at the first world: the call needs a world loaded, and the callback lasts as long as the mod.
void KYUBU_CALL register_draw_task(void*) {
    if (g_draw_id) return;
    const KyubuResult r = g_mod->render_draw_register_at(KY_DRAW_AFTER_WORLD, &draw_after_world, nullptr, &g_draw_id);
    if (r != KY_OK) {
        g_draw_id = 0;
        g_mod->warn("cannot register a draw after the world (%d): shockwaves are not drawn", int(r));
        return;
    }
    g_mod->info("drawing registered after the world (shockwaves are drawn before the game clears the depth buffer)");
}

// ---- metal: the overlay --------------------------------------------------------------------------------------------------------
// A slice's marked quads, kept while the game keeps its buffers. The references stop a new buffer from taking the same address.
struct MetalSlice {
    IDirect3DVertexBuffer9* vertices = nullptr;
    IDirect3DIndexBuffer9* indices = nullptr;
    metal::Slice slice;
    uint32_t generation = 0;
    uint32_t last_frame = 0;
    std::vector<metal::Vertex> triangles;
};
using DrawIndexedFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
DrawIndexedFn g_draw_indexed_next = nullptr;
std::unordered_map<IDirect3DIndexBuffer9*, MetalSlice> g_metal_cache;
uint32_t g_metal_frame = 0, g_metal_draws = 0, g_metal_builds = 0, g_metal_read_failures = 0;
bool g_metal_hook_failed = false, g_metal_logged_read = false;
constexpr uint32_t kMetalKeepFrames = 300;

void metal_release(MetalSlice& s) {
    if (s.vertices) s.vertices->Release();
    if (s.indices) s.indices->Release();
    s.vertices = nullptr;
    s.indices = nullptr;
}

// Reads the slice's buffers once and keeps the quads of its marked blocks. Called with g_metal_mu held.
bool metal_build(MetalSlice& s, UINT vertex_count, UINT primitives) {
    s.triangles.clear();
    s.generation = g_metal.generation();
    ++g_metal_builds;
    D3DVERTEXBUFFER_DESC vd{};
    D3DINDEXBUFFER_DESC id{};
    if (FAILED(s.vertices->GetDesc(&vd)) || FAILED(s.indices->GetDesc(&id))) return false;
    const uint64_t index_count = uint64_t(primitives) * 3;
    if (id.Format != D3DFMT_INDEX32 || uint64_t(vertex_count) * sizeof(metal::Vertex) > vd.Size || index_count * 4 > id.Size) return false;
    void* vp = nullptr;
    void* ip = nullptr;
    if (FAILED(s.vertices->Lock(0, 0, &vp, D3DLOCK_READONLY))) return false;
    if (FAILED(s.indices->Lock(0, 0, &ip, D3DLOCK_READONLY))) {
        s.vertices->Unlock();
        return false;
    }
    g_metal.pick(s.slice, static_cast<const metal::Vertex*>(vp), vertex_count, static_cast<const uint32_t*>(ip), uint32_t(index_count),
                 &s.triangles);
    s.indices->Unlock();
    s.vertices->Unlock();
    return true;
}

// After the game's draw of a slice: its marked quads again, from its own vertices, with the shader's shininess (c4) on. The depth is
// the same, so the game's LESSEQUAL lets them win without a bias.
void metal_overlay(IDirect3DDevice9* dev, UINT vertex_count, UINT primitives) {
    DWORD cull = 0;
    if (FAILED(dev->GetRenderState(D3DRS_CULLMODE, &cull)) || cull != D3DCULL_CW) return;   // the water pass draws with no culling
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(dev->GetStreamSource(0, &vb, &offset, &stride)) || !vb) return;
    if (FAILED(dev->GetIndices(&ib)) || !ib) {
        vb->Release();
        return;
    }
    bool failed_read = false, first_read = false;
    size_t first_quads = 0;
    if (offset == 0 && stride == sizeof(metal::Vertex)) {
        std::lock_guard<std::mutex> lock(g_metal_mu);
        MetalSlice& s = g_metal_cache[ib];
        if (!s.indices) {
            ib->AddRef();
            s.indices = ib;
        }
        if (s.vertices != vb) {
            if (s.vertices) s.vertices->Release();
            vb->AddRef();
            s.vertices = vb;
            s.generation = 0;
        }
        if (s.slice.cx != g_metal_slice.cx || s.slice.cy != g_metal_slice.cy || s.slice.base_z != g_metal_slice.base_z) {
            s.slice = g_metal_slice;
            s.generation = 0;
        }
        s.last_frame = g_metal_frame;
        if (s.generation != g_metal.generation()) {
            if (!metal_build(s, vertex_count, primitives)) {
                ++g_metal_read_failures;
                failed_read = g_metal_read_failures == 1;
            } else if (!g_metal_logged_read && !s.triangles.empty()) {
                g_metal_logged_read = true;
                first_read = true;
                first_quads = s.triangles.size() / 6;
            }
        }
        if (!s.triangles.empty()) {
            static const float on[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            float was[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            DWORD zfunc = D3DCMP_LESSEQUAL;
            dev->GetPixelShaderConstantF(4, was, 1);
            dev->GetRenderState(D3DRS_ZFUNC, &zfunc);
            dev->SetPixelShaderConstantF(4, on, 1);
            dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
            if (SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(s.triangles.size() / 3), s.triangles.data(), sizeof(metal::Vertex))))
                ++g_metal_draws;
            dev->SetRenderState(D3DRS_ZFUNC, zfunc);
            dev->SetPixelShaderConstantF(4, was, 1);
            dev->SetStreamSource(0, vb, offset, stride);   // DrawPrimitiveUP leaves stream 0 empty
        }
    }
    ib->Release();
    vb->Release();
    if (failed_read) g_mod->warn("metal: cannot read a chunk's mesh: its blocks will not shimmer");
    if (first_read) g_mod->info("metal: first marked slice read from the game's mesh (%u quad(s))", unsigned(first_quads));
}

HRESULT WINAPI draw_indexed_hook(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, INT base, UINT min_index, UINT vertex_count, UINT start,
                                 UINT primitives) {
    const HRESULT hr = g_draw_indexed_next(dev, type, base, min_index, vertex_count, start, primitives);
    if (g_metal_armed) {
        g_metal_armed = false;
        if (SUCCEEDED(hr) && type == D3DPT_TRIANGLELIST && base == 0 && min_index == 0 && start == 0) metal_overlay(dev, vertex_count, primitives);
    }
    return hr;
}

// Each frame: what the draw needs from the game, the hook once a set exists, and the cache's old entries.
void metal_frame() {
    ++g_metal_frame;
    const bool live = g_metal_live.load(std::memory_order_relaxed);
    if (live) {
        g_metal_controller = game_controller();
        g_metal_map = map_open();
        if (!g_metal_draw_hook && !g_metal_hook_failed && g_device) {
            // IDirect3DDevice9::DrawIndexedPrimitive is slot 82 of the device's vtable.
            if (g_mod->api()->hook_vtable(g_mod->handle(), g_device, 82, reinterpret_cast<void*>(&draw_indexed_hook), 0,
                                          reinterpret_cast<void**>(&g_draw_indexed_next), &g_metal_draw_hook) != KY_OK) {
                g_metal_draw_hook = 0;
                g_metal_hook_failed = true;
                g_mod->warn("metal: cannot hook the device's DrawIndexedPrimitive: blocks will not shimmer");
            }
        }
    }
    if (g_metal_frame % 60 != 0) return;
    std::lock_guard<std::mutex> lock(g_metal_mu);
    for (auto it = g_metal_cache.begin(); it != g_metal_cache.end();) {
        if (!live || g_metal_frame - it->second.last_frame > kMetalKeepFrames) {
            metal_release(it->second);
            it = g_metal_cache.erase(it);
        } else {
            ++it;
        }
    }
}

// The Direct3D device, as soon as the game has one.
void try_get_device() {
    if (g_device) return;
    KyubuRenderData rd{};
    if (g_mod->render_get(&rd) == KY_OK && rd.device) g_device = static_cast<IDirect3DDevice9*>(rd.device);
}

// ---- the interface ------------------------------------------------------------------------------------------------------
uint32_t sw_spawn(const EmShockwaveDef* d) {
    shockwave::Params p;
    std::string why;
    if (!shockwave::make_params(d, &p, &why, g_pixel_default)) {
        g_mod->warn("shockwave refused: %s", why.c_str());
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_mu);
    const uint32_t id = g_fx.spawn(p);
    if (!id && !g_logged_full) {
        g_logged_full = true;
        g_mod->warn("shockwave refused: %u are alive already", shockwave::kMaxEffects);
    }
    return id;
}
int sw_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_fx.cancel(id) ? 1 : 0;
}
uint32_t sw_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_fx.size());
}
void sw_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_fx.clear();
}
EmShockwaveApi g_api = {sizeof(EmShockwaveApi), EM_SHOCKWAVE_VERSION, &sw_spawn, &sw_cancel, &sw_count, &sw_clear};

uint32_t bm_spawn(const EmBeamDef* d) {
    beam::Params p;
    std::string why;
    if (!beam::make_params(d, &p, &why, g_pixel_default)) {
        g_mod->warn("beam refused: %s", why.c_str());
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_mu);
    const uint32_t id = g_beams.spawn(p);
    if (!id && !g_logged_beams_full) {
        g_logged_beams_full = true;
        g_mod->warn("beam refused: %u are alive already", beam::kMaxBeams);
    }
    return id;
}
int bm_move(uint32_t id, const int64_t pos[3], const float dir[3], float length) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_beams.move(id, pos, dir, length) ? 1 : 0;
}
int bm_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_beams.cancel(id) ? 1 : 0;
}
uint32_t bm_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_beams.size());
}
void bm_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_beams.clear();
}
EmBeamApi g_beam_api = {sizeof(EmBeamApi), EM_BEAM_VERSION, &bm_spawn, &bm_move, &bm_cancel, &bm_count, &bm_clear};

// The pulse's, the chains', the swirl's and the ghost's models are built on a worker thread (every effect that
// builds a 3D mesh does it off the game's thread, lazily): the definition is checked at the call, the effect starts at once, and
// Manager::advance (or collect) takes its faces when they are done; until then there is nothing to draw, and a build that fails (too
// many faces) drops the effect with a warning. As the circle's summon (ci_spawn).
template <class Build>
void start_build(const std::shared_ptr<Build>& build) {
    try {
        std::thread([build] { build->run(); }).detach();
    } catch (...) {
        build->run();   // no thread to be had: made here instead
    }
}

// The model is read at the call (the caller's bytes may go) and its faces are built on a worker: a large one takes a while.
uint32_t gh_spawn(const EmGhostDef* d) {
    ghost::Params p;
    auto build = std::make_shared<ghost::Build>();
    std::string why;
    if (!ghost::make_ghost_model(d, &p, &build->model, &why)) {
        g_mod->warn("ghost refused: %s", why.c_str());
        return 0;
    }
    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        id = g_ghosts.spawn(p, {}, build);
        if (!id && !g_logged_ghosts_full) {
            g_logged_ghosts_full = true;
            g_mod->warn("ghost refused: %u are alive already", ghost::kMaxGhosts);
        }
    }
    if (id) start_build(build);
    return id;
}
int gh_set(uint32_t id, const int64_t pos[3], const float rotation[3], float alpha) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_ghosts.set(id, pos, rotation, alpha) ? 1 : 0;
}
int gh_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_ghosts.cancel(id) ? 1 : 0;
}
uint32_t gh_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_ghosts.size());
}
void gh_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_ghosts.clear();
}
EmGhostApi g_ghost_api = {sizeof(EmGhostApi), EM_GHOST_VERSION, &gh_spawn, &gh_set, &gh_cancel, &gh_count, &gh_clear};

// The circle's models are built before the lock, as a ghost's are. With a summon, the ring and the star (the slow part: about 10 ms
// at 200 voxels across) are made on a worker thread while the points come down (circle::Build): the cast's frame does not stall.
uint32_t ci_spawn(const EmCircleDef* d) {
    circle::Params p;
    circle::Meshes meshes;
    std::string why;
    const bool made = circle::make_params(d, &p, &why);
    const bool later = made && p.summon_ticks;
    if (!made || !(later ? circle::make_summon_mesh(p, &meshes, &why) : circle::make_meshes(p, &meshes, &why))) {
        g_mod->warn("circle refused: %s", why.c_str());
        return 0;
    }
    std::shared_ptr<circle::Build> build;
    if (later) {
        build = std::make_shared<circle::Build>();
        build->p = p;
    }
    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        id = g_circles.spawn(p, std::move(meshes), build);
        if (!id && !g_logged_circles_full) {
            g_logged_circles_full = true;
            g_mod->warn("circle refused: %u are alive already", circle::kMaxCircles);
        }
    }
    if (id && build) {
        try {
            std::thread([build] { build->run(); }).detach();
        } catch (...) {
            build->run();   // no thread to be had: made here instead
        }
    }
    return id;
}
int ci_set(uint32_t id, const int64_t pos[3], const float rotation[3], float alpha) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_circles.set(id, pos, rotation, alpha) ? 1 : 0;
}
int ci_end(uint32_t id, uint32_t fade_ticks) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_circles.end(id, fade_ticks) ? 1 : 0;
}
int ci_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_circles.cancel(id) ? 1 : 0;
}
uint32_t ci_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_circles.size());
}
void ci_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_circles.clear();
}
EmCircleApi g_circle_api = {sizeof(EmCircleApi), EM_CIRCLE_VERSION, &ci_spawn, &ci_set, &ci_end, &ci_cancel, &ci_count, &ci_clear};

// The swirl's model is built on a worker thread, as a ghost's is.
uint32_t sl_spawn(const EmSwirlDef* d) {
    swirl::Params p;
    std::string why;
    if (!swirl::make_params(d, &p, &why)) {
        g_mod->warn("swirl refused: %s", why.c_str());
        return 0;
    }
    auto build = std::make_shared<swirl::Build>();
    build->p = p;
    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        id = g_swirls.spawn(std::move(p), {}, 1, build);
        if (!id && !g_logged_swirls_full) {
            g_logged_swirls_full = true;
            g_mod->warn("swirl refused: %u are alive already", swirl::kMaxSwirls);
        }
    }
    if (id) start_build(build);
    return id;
}
int sl_set(uint32_t id, const int64_t pos[3], const float axis[3], float scale, float alpha) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_swirls.set(id, pos, axis, scale, alpha) ? 1 : 0;
}
int sl_end(uint32_t id, uint32_t fade_ticks) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_swirls.end(id, fade_ticks) ? 1 : 0;
}
int sl_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_swirls.cancel(id) ? 1 : 0;
}
uint32_t sl_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_swirls.size());
}
void sl_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_swirls.clear();
}
EmSwirlApi g_swirl_api = {sizeof(EmSwirlApi), EM_SWIRL_VERSION, &sl_spawn, &sl_set, &sl_end, &sl_cancel, &sl_count, &sl_clear};

uint32_t pu_spawn(const EmPulseDef* d) {
    pulse::Params p;
    std::string why;
    if (!pulse::make_params(d, &p, &why)) {
        g_mod->warn("pulse refused: %s", why.c_str());
        return 0;
    }
    auto build = std::make_shared<pulse::Build>();
    build->p = p;
    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        id = g_pulses.spawn(std::move(p), {}, build);
        if (!id && !g_logged_pulses_full) {
            g_logged_pulses_full = true;
            g_mod->warn("pulse refused: %u are alive already", pulse::kMaxPulses);
        }
    }
    if (id) start_build(build);
    return id;
}
float pu_radius(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_pulses.radius(id);
}
int pu_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_pulses.cancel(id) ? 1 : 0;
}
uint32_t pu_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_pulses.size());
}
void pu_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_pulses.clear();
}
EmPulseApi g_pulse_api = {sizeof(EmPulseApi), EM_PULSE_VERSION, &pu_spawn, &pu_radius, &pu_cancel, &pu_count, &pu_clear};

uint32_t fl_spawn(const EmFlakesDef* d) {
    flakes::Params p;
    std::string why;
    if (!flakes::make_params(d, &p, &why)) {
        g_mod->warn("flakes refused: %s", why.c_str());
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_mu);
    const uint32_t id = g_flakes.spawn(p);
    if (!id && !g_logged_flakes_full) {
        g_logged_flakes_full = true;
        g_mod->warn("flakes refused: %u effects are alive already", flakes::kMaxEffects);
    }
    return id;
}
int fl_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_flakes.cancel(id) ? 1 : 0;
}
uint32_t fl_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_flakes.size());
}
void fl_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_flakes.clear();
}
EmFlakesApi g_flakes_api = {sizeof(EmFlakesApi), EM_FLAKES_VERSION, &fl_spawn, &fl_cancel, &fl_count, &fl_clear};

uint32_t ch_spawn(const EmChainsDef* d) {
    chains::Params p;
    std::string why;
    if (!chains::make_params(d, &p, &why)) {
        g_mod->warn("chains refused: %s", why.c_str());
        return 0;
    }
    auto build = std::make_shared<chains::Build>();
    build->p = p;
    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        id = g_chains.spawn(std::move(p), {}, build);
        if (!id && !g_logged_chains_full) {
            g_logged_chains_full = true;
            g_mod->warn("chains refused: %u sets are alive already", chains::kMaxSets);
        }
    }
    if (id) start_build(build);
    return id;
}
int ch_set(uint32_t id, const int64_t pos[3], float alpha) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_chains.set(id, pos, alpha) ? 1 : 0;
}
int ch_end(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_chains.end(id) ? 1 : 0;
}
int ch_cancel(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_chains.cancel(id) ? 1 : 0;
}
uint32_t ch_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return uint32_t(g_chains.size());
}
void ch_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_chains.clear();
}
EmChainsApi g_chains_api = {sizeof(EmChainsApi), EM_CHAINS_VERSION, &ch_spawn, &ch_set, &ch_end, &ch_cancel, &ch_count, &ch_clear};

// ---- the game's own particles -------------------------------------------------------------------------------------------
// Kyubu's particle_spawn queues a record and pushes it on the World step's output, where the game plays it. This is the mod's table
// of presets over it, and a trace of what the game itself pushes (Kyubu's particle.push event, subscribed the first time
// `emtweaks:trace on` runs).
std::mutex g_pmu;
vparticles::Presets g_presets;
vparticles::Trace g_trace;
bool g_trace_on = false;
KyubuId g_push_sub = 0;
uint32_t g_particles_spawned = 0, g_particles_refused = 0;

void on_particle_push(KyubuEvent& ev) {
    const auto* d = kyubu::Mod::data<KyubuParticlePushData>(ev);
    if (!g_trace_on || !d) return;
    vparticles::Seen s{};
    s.ret = d->caller;
    s.from_game = d->from_game != 0;
    s.type = d->particle.type;
    s.count = d->particle.count;
    s.scale = d->particle.scale;
    s.spreading = d->particle.spreading;
    std::memcpy(s.accel, d->particle.accel, sizeof s.accel);
    std::memcpy(s.color, d->particle.color, sizeof s.color);
    std::lock_guard<std::mutex> lock(g_pmu);
    g_trace.note(s);
}

bool ensure_trace_events() {
    if (!g_push_sub) g_push_sub = g_mod->on("particle.push", &on_particle_push);
    return g_push_sub != 0;
}

// Queues one effect. False, with the reason, when the definition or the game refuses it.
bool spawn_particle(const EmParticleDef& d, std::string* why) {
    if (!vparticles::check(&d, why)) return false;
    KyubuParticle p{};
    p.type = d.type;
    std::memcpy(p.pos, d.pos, sizeof p.pos);
    std::memcpy(p.accel, d.accel, sizeof p.accel);
    std::memcpy(p.color, d.color, sizeof p.color);
    p.scale = d.scale;
    p.count = d.count;
    p.spreading = d.spreading;
    const KyubuResult r = g_mod->particle_spawn(p);
    if (r != KY_OK) {
        *why = "Kyubu's particle_spawn returned " + std::to_string(int(r)) + " (the log says why: no world, the server side, or no verified entries)";
        return false;
    }
    return true;
}

int pa_spawn(const EmParticleDef* d) {
    EmParticleDef c;
    std::string why;
    if (!vparticles::normalize(d, &c, &why) || !spawn_particle(c, &why)) {
        ++g_particles_refused;
        g_mod->warn("particle refused: %s", why.c_str());
        return 0;
    }
    ++g_particles_spawned;
    return 1;
}
int pa_spawn_preset(const char* name, const int64_t pos[3], const float* color, float scale_mul) {
    EmParticleDef c;
    std::string why;
    {
        std::lock_guard<std::mutex> lock(g_pmu);
        const vparticles::Preset* p = name ? g_presets.find(name) : nullptr;
        if (!p) why = std::string("no preset '") + (name ? name : "(null)") + "'";
        else c = p->def;
    }
    if (why.empty() && !pos) why = "pos is NULL";
    if (why.empty()) {
        for (int i = 0; i < 3; ++i) c.pos[i] = pos[i];
        if (color) std::memcpy(c.color, color, sizeof c.color);
        if (scale_mul > 0.0f) c.scale *= scale_mul;
        if (spawn_particle(c, &why)) {
            ++g_particles_spawned;
            return 1;
        }
    }
    ++g_particles_refused;
    g_mod->warn("preset refused: %s", why.c_str());
    return 0;
}
int pa_define_preset(const char* name, const EmParticleDef* d) {
    EmParticleDef c;
    std::string why;
    if (!name) why = "the name is NULL";
    else if (vparticles::normalize(d, &c, &why)) {
        std::lock_guard<std::mutex> lock(g_pmu);
        if (g_presets.define(name, c, &why)) return 1;
    }
    g_mod->warn("preset not saved: %s", why.c_str());
    return 0;
}
int pa_preset_get(const char* name, EmParticleDef* out) {
    if (!name || !out || out->size < sizeof(uint32_t)) return 0;
    std::lock_guard<std::mutex> lock(g_pmu);
    const vparticles::Preset* p = g_presets.find(name);
    if (!p) return 0;
    const uint32_t keep = out->size;
    std::memcpy(out, &p->def, std::min<size_t>(keep, sizeof *out));
    out->size = keep;
    return 1;
}
uint32_t pa_preset_count() {
    std::lock_guard<std::mutex> lock(g_pmu);
    return uint32_t(g_presets.size());
}
const char* pa_preset_name(uint32_t i) {
    std::lock_guard<std::mutex> lock(g_pmu);
    const vparticles::Preset* p = g_presets.at(i);
    return p ? p->name.c_str() : nullptr;
}
// Queues the points of a ring from the centre (blocks) and a base definition. Returns how many, or 0 with the reason.
int spawn_ring_points(const EmParticleDef& base, const double center[3], const float facing[3], float radius, uint32_t points, float time,
                      std::string* why) {
    std::vector<EmParticleDef> ring;
    if (!vparticles::make_ring(base, center, facing, radius, points, time, &ring, why)) return 0;
    for (const auto& d : ring) {
        if (!spawn_particle(d, why)) return 0;   // a refusal stops the ring: part of it may be queued (the queue was full)
        ++g_particles_spawned;
    }
    return int(ring.size());
}

int pa_spawn_ring(const EmParticleRingDef* r) {
    std::string why;
    constexpr uint32_t kMinSize = offsetof(EmParticleRingDef, spreading) + sizeof(float);
    if (!r || r->size < kMinSize) {
        ++g_particles_refused;
        g_mod->warn("ring refused: the definition is NULL or its size is below %u", unsigned(kMinSize));
        return 0;
    }
    EmParticleDef base = vparticles::defaults();
    base.type = r->type;
    std::memcpy(base.accel, r->accel, sizeof base.accel);
    std::memcpy(base.color, r->color, sizeof base.color);
    base.scale = r->scale;
    base.count = r->count;
    base.spreading = r->spreading;
    double c[3];
    for (int i = 0; i < 3; ++i) c[i] = double(r->pos[i]) / vparticles::kUnitsPerBlock;
    const int n = spawn_ring_points(base, c, r->facing, r->radius, r->points, r->time, &why);
    if (!n) {
        ++g_particles_refused;
        g_mod->warn("ring refused: %s", why.c_str());
    }
    return n;
}

EmParticleApi g_particle_api = {sizeof(EmParticleApi), EM_PARTICLES_VERSION, &pa_spawn,      &pa_spawn_preset, &pa_define_preset,
                                &pa_preset_get,        &pa_preset_count,     &pa_preset_name, &pa_spawn_ring};

// ---- console ------------------------------------------------------------------------------------------------------------
using vparticles::parse_floats;

// emtweaks:shockwave [ground|wall|tilt|clear] [pos=here|x,y,z] [up=blocks] [facing=up|forward|x,y,z] [inner=] [thick=]
//   [speed=] [life=] [fade_on=] [fade=] [color=r,g,b,a] [pixel=]   (pos in blocks)
void KYUBU_CALL cmd_shockwave(const char* args, KyubuPrintFn print, void* pctx, void*) {
    std::vector<std::string> tok;
    for (const char* s = args ? args : ""; *s;) {
        while (*s == ' ') ++s;
        const char* b = s;
        while (*s && *s != ' ') ++s;
        if (s > b) tok.emplace_back(b, s);
    }
    EmShockwaveDef d = {};
    d.size = sizeof d;
    d.inner_radius = 1.0f;
    d.thickness = 0.5f;
    d.expansion = 0.25f;
    d.life_ticks = 40;
    d.fade_on_tick = 20;
    d.fade_speed = 0.05f;
    d.color[0] = 1.0f;
    d.color[1] = 0.55f;
    d.color[2] = 0.1f;
    d.color[3] = 0.9f;
    d.facing[2] = 1.0f;
    bool have_pos = false, facing_forward = false;
    double pos[3] = {0, 0, 0}, up = 0;
    for (const auto& t : tok) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                sw_clear();
                print(pctx, "emtweaks: every shockwave ended");
                return;
            }
            if (t == "wall") facing_forward = true;
            else if (t == "tilt") {
                d.facing[0] = 0.5f;
                d.facing[1] = 0.5f;
                d.facing[2] = 0.7f;
            } else if (t != "ground") {
                print(pctx, ("emtweaks: unknown word '" + t + "' (ground, wall, tilt, clear or key=value)").c_str());
                return;
            }
            continue;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        float f[4] = {};
        bool ok = true;
        if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "up") up = std::atof(v.c_str());
        else if (k == "facing") {
            if (v == "up") { d.facing[0] = 0; d.facing[1] = 0; d.facing[2] = 1; facing_forward = false; }
            else if (v == "forward") facing_forward = true;
            else { ok = parse_floats(v, d.facing, 3); facing_forward = false; }
        } else if (k == "inner") d.inner_radius = std::strtof(v.c_str(), nullptr);
        else if (k == "thick") d.thickness = std::strtof(v.c_str(), nullptr);
        else if (k == "speed") d.expansion = std::strtof(v.c_str(), nullptr);
        else if (k == "life") d.life_ticks = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
        else if (k == "fade_on") d.fade_on_tick = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
        else if (k == "fade") d.fade_speed = std::strtof(v.c_str(), nullptr);
        else if (k == "pixel") d.pixel_size = std::strtof(v.c_str(), nullptr);
        else if (k == "color") {
            ok = parse_floats(v, d.color, 4);
        } else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    // The player: where "here" is, and what "forward" means.
    KyubuCreature player = 0;
    KyubuCreatureInfo info{};
    const bool have_player = g_mod->creature_player(player) == KY_OK && g_mod->creature_get(player, info) == KY_OK;
    if (!have_pos) {
        if (!have_player) {
            print(pctx, "emtweaks: no player to put the shockwave at (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        for (int i = 0; i < 3; ++i) pos[i] = double(info.pos[i]) / shockwave::kUnitsPerBlock;
    }
    if (facing_forward) {
        const double yaw = have_player ? double(info.body_yaw) * 3.14159265358979 / 180.0 : 0.0;
        d.facing[0] = float(-std::sin(yaw));
        d.facing[1] = float(std::cos(yaw));
        d.facing[2] = 0.0f;
        if (!have_pos) {   // a wall of rings stands in front of the player, at chest height
            pos[0] += d.facing[0] * 3.0;
            pos[1] += d.facing[1] * 3.0;
            pos[2] += 1.5;
        }
    }
    pos[2] += up;
    for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(pos[i] * shockwave::kUnitsPerBlock));
    const uint32_t id = sw_spawn(&d);
    char line[160];
    std::snprintf(line, sizeof line, id ? "emtweaks: shockwave %u at %.1f, %.1f, %.1f" : "emtweaks: refused (see the log)", id,
                  pos[0], pos[1], pos[2]);
    print(pctx, line);
}

// ---- metal: the interface and the console -------------------------------------------------------------------------------------
uint32_t mt_add(const EmMetalDef* d) {
    if (!g_metal_enabled) {
        g_mod->warn("metal refused: the option `metal` is off");
        return 0;
    }
    std::string why;
    uint32_t id;
    {
        std::lock_guard<std::mutex> lock(g_metal_mu);
        id = g_metal.add(d, &why);
        g_metal_live.store(g_metal.size() != 0, std::memory_order_relaxed);
    }
    if (!id) g_mod->warn("metal refused: %s", why.c_str());
    return id;
}
int mt_remove(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_metal_mu);
    const bool done = g_metal.remove(id);
    g_metal_live.store(g_metal.size() != 0, std::memory_order_relaxed);
    return done ? 1 : 0;
}
int mt_update(uint32_t id, const EmMetalBlock* blocks, uint32_t count) {
    std::string why;
    bool done;
    {
        std::lock_guard<std::mutex> lock(g_metal_mu);
        done = g_metal.update(id, blocks, count, &why);
    }
    if (!done) g_mod->warn("metal update refused: %s", why.c_str());
    return done ? 1 : 0;
}
uint32_t mt_count() {
    std::lock_guard<std::mutex> lock(g_metal_mu);
    return uint32_t(g_metal.size());
}
void mt_clear() {
    std::lock_guard<std::mutex> lock(g_metal_mu);
    g_metal.clear();
    g_metal_live.store(false, std::memory_order_relaxed);
}
EmMetalApi g_metal_api = {sizeof(EmMetalApi), EM_METAL_VERSION, mt_add, mt_remove, mt_update, mt_count, mt_clear};

void KYUBU_CALL cmd_metal(const char* args, KyubuPrintFn print, void* pctx, void*) {
    const std::vector<std::string> words = vparticles::split_words(args);
    char line[200];
    const std::string verb = words.empty() ? "help" : words[0];
    if (verb == "add") {
        std::vector<int32_t> numbers;
        float color[3] = {0.0f, 0.0f, 0.0f};
        for (size_t i = 1; i < words.size(); ++i) {
            if (words[i].rfind("color=", 0) == 0) {
                if (std::sscanf(words[i].c_str() + 6, "%f,%f,%f", &color[0], &color[1], &color[2]) != 3) {
                    print(pctx, "emtweaks: color=r,g,b, each 0 to 1");
                    return;
                }
                continue;
            }
            char* end = nullptr;
            const long n = std::strtol(words[i].c_str(), &end, 10);
            if (end == words[i].c_str() || *end) {
                print(pctx, "emtweaks: emtweaks:metal add x y z [x y z ...] [color=r,g,b]");
                return;
            }
            numbers.push_back(int32_t(n));
        }
        if (numbers.empty() || numbers.size() % 3 != 0) {
            print(pctx, "emtweaks: emtweaks:metal add x y z [x y z ...] [color=r,g,b]");
            return;
        }
        std::vector<EmMetalBlock> blocks;
        for (size_t i = 0; i < numbers.size(); i += 3) blocks.push_back({numbers[i], numbers[i + 1], numbers[i + 2]});
        EmMetalDef d{};
        d.size = sizeof d;
        d.blocks = blocks.data();
        d.count = uint32_t(blocks.size());
        for (int k = 0; k < 3; ++k) d.color[k] = color[k];
        const uint32_t id = mt_add(&d);
        std::snprintf(line, sizeof line, id ? "emtweaks: metal set %u, %u block(s)" : "emtweaks: refused (see the log)", id, d.count);
        print(pctx, line);
    } else if (verb == "remove" && words.size() == 2) {
        const uint32_t id = uint32_t(std::strtoul(words[1].c_str(), nullptr, 10));
        print(pctx, mt_remove(id) ? "emtweaks: metal set removed" : "emtweaks: no such set");
    } else if (verb == "list") {
        std::lock_guard<std::mutex> lock(g_metal_mu);
        std::snprintf(line, sizeof line, "emtweaks: %u metal set(s), %u block(s)", unsigned(g_metal.size()), g_metal.total_blocks());
        print(pctx, line);
        for (const metal::Set& s : g_metal.sets()) {
            std::snprintf(line, sizeof line, "  set %u: %u block(s), first at %d %d %d, %s", s.id, unsigned(s.blocks.size()), s.blocks[0].x,
                          s.blocks[0].y, s.blocks[0].z, s.has_tint ? "tinted" : "own colours");
            print(pctx, line);
        }
    } else if (verb == "clear") {
        mt_clear();
        print(pctx, "emtweaks: every metal set ended");
    } else {
        print(pctx, "emtweaks:metal add x y z [x y z ...] [color=r,g,b] | remove <id> | list | clear");
    }
}

void KYUBU_CALL cmd_status(const char*, KyubuPrintFn print, void* pctx, void*) {
    char line[256];
    std::lock_guard<std::mutex> lock(g_mu);
    std::snprintf(line, sizeof line, "emtweaks: %u shockwave(s) alive; camera %s (%u frame(s))", unsigned(g_fx.size()),
                  g_camera_valid ? "known" : "not seen yet", g_camera_frames);
    print(pctx, line);
    std::snprintf(line, sizeof line, "emtweaks: draw after the world %s; %u frame(s) drawn, %u ring(s)",
                  g_draw_id ? "registered" : "not registered", g_frames_drawn, g_rings_drawn);
    print(pctx, line);
    std::snprintf(line, sizeof line,
                  "emtweaks: %u beam(s), %u ghost(s), %u circle(s) and %u swirl(s) alive; %u beam(s), %u ghost(s), %u circle(s) and %u swirl(s) drawn",
                  unsigned(g_beams.size()), unsigned(g_ghosts.size()), unsigned(g_circles.size()), unsigned(g_swirls.size()), g_beams_drawn,
                  g_ghosts_drawn, g_circles_drawn, g_swirls_drawn);
    print(pctx, line);
    {
        std::lock_guard<std::mutex> plock(g_pmu);
        std::snprintf(line, sizeof line, "emtweaks: particles: %u started, %u refused, %u preset(s); trace %s (%llu record(s) from the game)",
                      g_particles_spawned, g_particles_refused, unsigned(g_presets.size()), g_trace_on ? "on" : "off",
                      (unsigned long long)g_trace.total());
    }
    print(pctx, line);
    {
        std::lock_guard<std::mutex> mlock(g_metal_mu);
        std::snprintf(line, sizeof line, "emtweaks: metal: %u set(s), %u block(s), draw hook %s, %u slice(s) cached, %u built, %u draw(s), %u read failure(s)",
                      unsigned(g_metal.size()), g_metal.total_blocks(), g_metal_draw_hook ? "on" : "off", unsigned(g_metal_cache.size()),
                      g_metal_builds, g_metal_draws, g_metal_read_failures);
    }
    print(pctx, line);
    if (g_camera_valid) {
        const float* v = g_camera.view;
        const float* p = g_camera.proj;
        std::snprintf(line, sizeof line, "emtweaks: view row 3 %.2f %.2f %.2f %.2f; projection diag %.3f %.3f %.3f %.3f", v[12], v[13], v[14],
                      v[15], p[0], p[5], p[10], p[15]);
        print(pctx, line);
    }
}

// Where the player is and which way it looks (blocks; the facing vector is (-sin yaw, cos yaw)).
struct Pose {
    bool ok = false;
    double pos[3] = {0, 0, 0};
    double fwd[2] = {0, 1};
};
Pose player_pose() {
    Pose p;
    KyubuCreature player = 0;
    KyubuCreatureInfo info{};
    if (g_mod->creature_player(player) != KY_OK || g_mod->creature_get(player, info) != KY_OK) return p;
    p.ok = true;
    for (int i = 0; i < 3; ++i) p.pos[i] = double(info.pos[i]) / vparticles::kUnitsPerBlock;
    const double yaw = double(info.body_yaw) * 3.14159265358979 / 180.0;
    p.fwd[0] = -std::sin(yaw);
    p.fwd[1] = std::cos(yaw);
    return p;
}

void print_particle_help(KyubuPrintFn print, void* pctx) {
    print(pctx, "emtweaks:particle [preset] [type=0-4] [count=1-1000] [scale=] [spread=0-64] [accel=x,y,z] [color=r,g,b,a] [pos=here|x,y,z] [forward=] [up=] [save=name]");
    print(pctx, "  starts one of the game's own particle effects at the player (2 blocks ahead, 1 up) or at pos= (blocks). A preset gives the starting values;");
    print(pctx, "  the key=value words change them. save=name keeps the result as a preset. `emtweaks:particle list` shows the presets.");
    print(pctx, "emtweaks:particle_types [preset] [count=] [scale=] [spread=] [accel=] [color=]: the five types side by side, 3 blocks ahead, 1.5 apart (left to right 0 to 4)");
    print(pctx, "emtweaks:particle_ring [in|out] [radius=3] [points=3-64] [time=1] [facing=up|forward|x,y,z] [type= count= scale= spread= color= accel=]: a ring of effects that gathers (in) or leaves (out) its centre");
    print(pctx, "emtweaks:trace on|off|dump|clear: counts what the game itself pushes, by call site");
}

void KYUBU_CALL cmd_particle(const char* args, KyubuPrintFn print, void* pctx, void*) {
    vparticles::Presets snapshot;
    {
        std::lock_guard<std::mutex> lock(g_pmu);
        snapshot = g_presets;
    }
    vparticles::Request r;
    std::string why;
    if (!vparticles::parse_request(vparticles::split_words(args), snapshot, vparticles::defaults(), &r, &why)) {
        print(pctx, ("emtweaks: " + why).c_str());
        print_particle_help(print, pctx);
        return;
    }
    char line[320];
    if (r.help) {
        print_particle_help(print, pctx);
        return;
    }
    if (r.list) {
        for (size_t i = 0; i < snapshot.size(); ++i) {
            const vparticles::Preset* p = snapshot.at(i);
            std::snprintf(line, sizeof line, "emtweaks: %s%s: type %u, count %u, scale %.2f, spreading %.1f, accel %.1f,%.1f,%.1f, color %.2f,%.2f,%.2f,%.2f",
                          p->name.c_str(), p->builtin ? " (built in)" : "", p->def.type, p->def.count, p->def.scale, p->def.spreading, p->def.accel[0],
                          p->def.accel[1], p->def.accel[2], p->def.color[0], p->def.color[1], p->def.color[2], p->def.color[3]);
            print(pctx, line);
        }
        return;
    }
    double at[3] = {r.pos[0], r.pos[1], r.pos[2]};
    if (!r.have_pos) {
        const Pose pose = player_pose();
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the particles at (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        const double fwd = r.forward_set ? r.forward : 2.0;
        at[0] = pose.pos[0] + pose.fwd[0] * fwd;
        at[1] = pose.pos[1] + pose.fwd[1] * fwd;
        at[2] = pose.pos[2] + (r.up_set ? r.up : 1.0);
    } else if (r.up_set) {
        at[2] += r.up;
    }
    for (int i = 0; i < 3; ++i) r.def.pos[i] = int64_t(std::llround(at[i] * vparticles::kUnitsPerBlock));
    if (!r.save.empty()) {
        EmParticleDef copy = r.def;
        if (!pa_define_preset(r.save.c_str(), &copy)) {
            print(pctx, "emtweaks: the preset was not saved (see the log)");
            return;
        }
        print(pctx, ("emtweaks: saved preset " + r.save).c_str());
    }
    if (!spawn_particle(r.def, &why)) {
        print(pctx, ("emtweaks: refused: " + why).c_str());
        return;
    }
    ++g_particles_spawned;
    std::snprintf(line, sizeof line, "emtweaks: particles type %u x%u, scale %.2f, spreading %.1f, accel %.1f,%.1f,%.1f at %.1f, %.1f, %.1f", r.def.type,
                  r.def.count, r.def.scale, r.def.spreading, r.def.accel[0], r.def.accel[1], r.def.accel[2], at[0], at[1], at[2]);
    print(pctx, line);
}

void KYUBU_CALL cmd_particle_types(const char* args, KyubuPrintFn print, void* pctx, void*) {
    vparticles::Presets snapshot;
    {
        std::lock_guard<std::mutex> lock(g_pmu);
        snapshot = g_presets;
    }
    EmParticleDef base = vparticles::defaults();   // the same count, scale and spreading for every type; no acceleration
    base.count = 12;
    base.accel[0] = base.accel[1] = base.accel[2] = 0.0f;
    vparticles::Request r;
    std::string why;
    if (!vparticles::parse_request(vparticles::split_words(args), snapshot, base, &r, &why)) {
        print(pctx, ("emtweaks: " + why).c_str());
        print_particle_help(print, pctx);
        return;
    }
    const Pose pose = player_pose();
    if (!pose.ok) {
        print(pctx, "emtweaks: no player to put the particles at (load a world first)");
        return;
    }
    const double right[2] = {pose.fwd[1], -pose.fwd[0]};   // (cos yaw, sin yaw)
    unsigned made = 0;
    for (uint32_t t = 0; t <= EM_PARTICLE_NO_GRAVITY; ++t) {
        EmParticleDef d = r.def;
        d.type = t;
        const double side = (double(t) - 2.0) * 1.5, ahead = r.forward_set ? r.forward : 3.0;
        const double at[3] = {pose.pos[0] + pose.fwd[0] * ahead + right[0] * side, pose.pos[1] + pose.fwd[1] * ahead + right[1] * side,
                              pose.pos[2] + (r.up_set ? r.up : 1.2)};
        for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(at[i] * vparticles::kUnitsPerBlock));
        if (spawn_particle(d, &why)) {
            ++made;
            ++g_particles_spawned;
        }
    }
    char line[240];
    std::snprintf(line, sizeof line, "emtweaks: %u of 5 types made, left to right type 0 to 4: count %u, scale %.2f, spreading %.1f, accel %.1f,%.1f,%.1f", made,
                  r.def.count, r.def.scale, r.def.spreading, r.def.accel[0], r.def.accel[1], r.def.accel[2]);
    print(pctx, line);
    if (made < 5) print(pctx, ("emtweaks: refused: " + why).c_str());
}

// emtweaks:particle_ring [in|out] [preset] [radius=] [points=] [time=] [facing=up|forward|x,y,z] and the words of emtweaks:particle.
void KYUBU_CALL cmd_particle_ring(const char* args, KyubuPrintFn print, void* pctx, void*) {
    vparticles::Presets snapshot;
    {
        std::lock_guard<std::mutex> lock(g_pmu);
        snapshot = g_presets;
    }
    EmParticleDef base = vparticles::defaults();   // a tidy ring: one cube a point, no scatter, no acceleration of its own
    base.type = EM_PARTICLE_NO_GRAVITY;
    base.count = 1;
    base.scale = 0.2f;
    base.spreading = 0.0f;
    base.accel[0] = base.accel[1] = base.accel[2] = 0.0f;
    vparticles::Request r;
    std::string why;
    if (!vparticles::parse_request(vparticles::split_words(args), snapshot, base, &r, &why)) {
        print(pctx, ("emtweaks: " + why).c_str());
        print_particle_help(print, pctx);
        return;
    }
    Pose pose = player_pose();
    double c[3] = {r.pos[0], r.pos[1], r.pos[2]};
    float facing[3] = {r.facing[0], r.facing[1], r.facing[2]};
    if (!r.have_pos) {
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the ring at (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        const double fwd = r.forward_set ? r.forward : 0.0;
        c[0] = pose.pos[0] + pose.fwd[0] * fwd;
        c[1] = pose.pos[1] + pose.fwd[1] * fwd;
        c[2] = pose.pos[2] + (r.up_set ? r.up : 1.0);
    } else if (r.up_set) {
        c[2] += r.up;
    }
    if (r.facing_forward) {
        facing[0] = float(pose.fwd[0]);
        facing[1] = float(pose.fwd[1]);
        facing[2] = 0.0f;
    }
    const float time = r.outward ? -std::fabs(r.time) : std::fabs(r.time);
    const int n = spawn_ring_points(r.def, c, facing, r.radius, r.points, time, &why);
    char line[300];
    if (!n) {
        print(pctx, ("emtweaks: refused: " + why).c_str());
        return;
    }
    std::snprintf(line, sizeof line, "emtweaks: ring of %d point(s), radius %.1f, %s in %.2f s (if accel is in blocks per second squared), at %.1f, %.1f, %.1f", n,
                  r.radius, r.outward ? "leaves the centre" : "gathers to the centre", std::fabs(r.time), c[0], c[1], c[2]);
    print(pctx, line);
}

void KYUBU_CALL cmd_trace(const char* args, KyubuPrintFn print, void* pctx, void*) {
    const auto words = vparticles::split_words(args);
    const std::string w = words.empty() ? "dump" : words[0];
    char line[360];
    if (w == "on") {
        if (!ensure_trace_events()) {
            print(pctx, "emtweaks: the particle.push event is not available on this build (see the log)");
            return;
        }
        g_trace_on = true;
        print(pctx, "emtweaks: tracing the game's particles; play, then `emtweaks:trace dump`");
    } else if (w == "off") {
        g_trace_on = false;
        print(pctx, "emtweaks: trace off (the counts are kept)");
    } else if (w == "clear") {
        std::lock_guard<std::mutex> lock(g_pmu);
        g_trace.clear();
        print(pctx, "emtweaks: trace cleared");
    } else if (w == "dump") {
        std::vector<vparticles::Group> top;
        uint64_t total, lost;
        size_t groups;
        {
            std::lock_guard<std::mutex> lock(g_pmu);
            top = g_trace.top(24);
            total = g_trace.total();
            lost = g_trace.lost();
            groups = g_trace.group_count();
        }
        std::snprintf(line, sizeof line, "emtweaks: trace %s: %llu record(s), %u different%s", g_trace_on ? "on" : "off", (unsigned long long)total,
                      unsigned(groups), lost ? " (some not counted: too many)" : "");
        print(pctx, line);
        for (const auto& g : top) print(pctx, ("  " + vparticles::format_group(g)).c_str());
        if (!total && !g_trace_on) print(pctx, "  `emtweaks:trace on` starts it");
    } else {
        print(pctx, "emtweaks:trace on|off|dump|clear");
    }
}

// ---- console: beams and ghosts ------------------------------------------------------------------------------------------
// The console's cone of rays drifts: the mod moves its beams at each frame, as a mod moves its own at each step.
struct DemoCone {
    std::vector<uint32_t> ids;
    double top[3] = {0, 0, 0};                                         // blocks
    double ring = 1.2, spread = 2.5, drop = 7, phase = 0, spin = 12;   // blocks; degrees; degrees a second
};
DemoCone g_cone;

// The console's ghost fades in, turns at `spin` and ends after `life` seconds.
struct DemoGhost {
    uint32_t id = 0;
    double t = 0, fade = 1.5, life = 8, spin = 0;   // seconds; degrees a second
    float rot[3] = {0, 0, 0};
    float alpha = 1;
};
DemoGhost g_demo_ghost;

// The console's swirl (two rings, for the embers) may follow the player, `forward` blocks ahead and `up` above its feet, as a mod
// moves one to the hands.
struct DemoSwirl {
    uint32_t ids[2] = {0, 0};
    double up[2] = {0, 0};
    bool follow = false;
    double forward = 0;
};
DemoSwirl g_demo_swirl;

// The console's pulse may chain two stand-in creatures as the ring reaches them: sets waiting their time.
struct PendingChains {
    double ms;
    EmChainsDef d;
};
std::vector<PendingChains> g_pending_chains;
std::vector<uint32_t> g_demo_chains;

// On frame.begin, with the frame's game time.
void step_demos(double ms) {
    for (size_t i = 0; i < g_pending_chains.size();) {
        g_pending_chains[i].ms -= ms;
        if (g_pending_chains[i].ms > 0) {
            ++i;
            continue;
        }
        if (const uint32_t id = ch_spawn(&g_pending_chains[i].d)) g_demo_chains.push_back(id);
        g_pending_chains.erase(g_pending_chains.begin() + i);
    }
    if (g_demo_swirl.follow) {
        const Pose pose = player_pose();
        for (int k = 0; k < 2 && pose.ok; ++k) {
            if (!g_demo_swirl.ids[k]) continue;
            int64_t at[3];
            const double c[3] = {pose.pos[0] + pose.fwd[0] * g_demo_swirl.forward, pose.pos[1] + pose.fwd[1] * g_demo_swirl.forward,
                                 pose.pos[2] + g_demo_swirl.up[k]};
            for (int i = 0; i < 3; ++i) at[i] = int64_t(std::llround(c[i] * swirl::kUnitsPerBlock));
            if (!sl_set(g_demo_swirl.ids[k], at, nullptr, -1.0f, -1.0f)) g_demo_swirl.ids[k] = 0;
        }
    }
    if (!g_cone.ids.empty()) {
        g_cone.phase += g_cone.spin * ms / 1000.0;
        int alive = 0;
        for (unsigned k = 0; k < g_cone.ids.size(); ++k) {
            double start[3];
            float dir[3], len = 0;
            beam::cone_ray(g_cone.top, g_cone.ring, g_cone.spread, g_cone.drop, unsigned(g_cone.ids.size()), k, g_cone.phase, start, dir, &len);
            int64_t at[3];
            for (int i = 0; i < 3; ++i) at[i] = int64_t(std::llround(start[i] * beam::kUnitsPerBlock));
            alive += bm_move(g_cone.ids[k], at, dir, len);
        }
        if (!alive) g_cone.ids.clear();
    }
    if (g_demo_ghost.id) {
        DemoGhost& g = g_demo_ghost;
        g.t += ms / 1000.0;
        if (g.t >= g.life) {
            gh_cancel(g.id);
            g.id = 0;
            return;
        }
        const float rot[3] = {float(g.rot[0] + g.spin * g.t), g.rot[1], g.rot[2]};
        const float a = g.fade > 0 ? float(std::min(1.0, g.t / g.fade)) * g.alpha : g.alpha;
        if (!gh_set(g.id, nullptr, rot, a)) g.id = 0;
    }
}

// emtweaks:beam [ray|cone|clear] [pos=here|x,y,z] [forward=] [up=] [dir=x,y,z] [len=] [r0=] [r1=] [color=r,g,b,a] [edge=]
//   [pixel=] [fade_in=] [life=] [fade_on=] [fade=] [add=0|1] [n=] [ring=] [spread=] [spin=]   (pos and lengths in blocks)
void KYUBU_CALL cmd_beam(const char* args, KyubuPrintFn print, void* pctx, void*) {
    EmBeamDef d = {};
    d.size = sizeof d;
    d.dir[2] = -1.0f;
    d.radius_start = 0.3f;
    d.radius_end = 0.6f;
    d.color[0] = d.color[1] = d.color[2] = 1.0f;
    d.color[3] = 0.45f;
    d.edge_alpha = 0.05f;
    d.fade_in_ticks = 25;
    d.life_ticks = 400;
    d.fade_on_tick = 350;
    d.fade_speed = 0.02f;
    bool cone = false, have_pos = false, have_len = false, forward_set = false, up_set = false;
    double pos[3] = {0, 0, 0}, forward = 0, up = 0, ring = 1.2, spread = 2.5, spin = 12;
    unsigned n = 6;
    for (const auto& t : vparticles::split_words(args)) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                bm_clear();
                g_cone.ids.clear();
                print(pctx, "emtweaks: every beam ended");
                return;
            }
            if (t == "cone") cone = true;
            else if (t != "ray") {
                print(pctx, ("emtweaks: unknown word '" + t + "' (ray, cone, clear or key=value)").c_str());
                return;
            }
            continue;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        const float x = std::strtof(v.c_str(), nullptr);
        const unsigned long u = std::strtoul(v.c_str(), nullptr, 10);
        float f[3] = {};
        bool ok = true;
        if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "forward") { forward = x; forward_set = true; }
        else if (k == "up") { up = x; up_set = true; }
        else if (k == "dir") ok = parse_floats(v, d.dir, 3);
        else if (k == "len") { d.length = x; have_len = true; }
        else if (k == "r0") d.radius_start = x;
        else if (k == "r1") d.radius_end = x;
        else if (k == "color") ok = parse_floats(v, d.color, 4);
        else if (k == "edge") d.edge_alpha = x;
        else if (k == "pixel") d.pixel_size = x;
        else if (k == "fade_in") d.fade_in_ticks = uint32_t(u);
        else if (k == "life") d.life_ticks = uint32_t(u);
        else if (k == "fade_on") d.fade_on_tick = uint32_t(u);
        else if (k == "fade") d.fade_speed = x;
        else if (k == "add") d.additive = u ? 1u : 0u;
        else if (k == "n") n = unsigned(u);
        else if (k == "ring") ring = x;
        else if (k == "spread") spread = x;
        else if (k == "spin") spin = x;
        else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    // A ray starts 8 blocks over a point 2 blocks ahead of the player and reaches its feet; a cone's ring is 7 over 1.5 ahead.
    double at[3] = {pos[0], pos[1], pos[2]};
    if (!have_pos) {
        const Pose pose = player_pose();
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the beam at (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        const double ahead = forward_set ? forward : (cone ? 1.5 : 2.0);
        at[0] = pose.pos[0] + pose.fwd[0] * ahead;
        at[1] = pose.pos[1] + pose.fwd[1] * ahead;
        at[2] = pose.pos[2] + (up_set ? up : (cone ? 7.0 : 8.0));
    } else if (up_set) {
        at[2] += up;
    }
    const double height = !have_pos && up_set ? up : (cone ? 7.0 : 8.0);   // down to the feet, when the start is over the player
    char line[200];
    if (!cone) {
        if (!have_len) d.length = float(height);
        for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(at[i] * beam::kUnitsPerBlock));
        const uint32_t id = bm_spawn(&d);
        std::snprintf(line, sizeof line, id ? "emtweaks: beam %u from %.1f, %.1f, %.1f, %.1f blocks long" : "emtweaks: refused (see the log)", id,
                      at[0], at[1], at[2], double(d.length));
        print(pctx, line);
        return;
    }
    // A cone: n rays from a level ring round the top, down and outward to a wider ring; the mod turns it at `spin`.
    for (uint32_t id : g_cone.ids) bm_cancel(id);   // the console's last cone ends
    g_cone = DemoCone{};
    for (int i = 0; i < 3; ++i) g_cone.top[i] = at[i];
    g_cone.ring = ring;
    g_cone.spread = spread;
    g_cone.drop = have_len ? double(d.length) : height;
    g_cone.spin = spin;
    n = std::min(std::max(n, 1u), beam::kMaxBeams);
    for (unsigned k = 0; k < n; ++k) {
        double start[3];
        beam::cone_ray(g_cone.top, ring, spread, g_cone.drop, n, k, 0.0, start, d.dir, &d.length);
        for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(start[i] * beam::kUnitsPerBlock));
        const uint32_t id = bm_spawn(&d);
        if (id) g_cone.ids.push_back(id);
    }
    std::snprintf(line, sizeof line, "emtweaks: a cone of %u of %u ray(s) round %.1f, %.1f, %.1f, %.1f down, turning %.0f degrees a second",
                  unsigned(g_cone.ids.size()), n, at[0], at[1], at[2], g_cone.drop, spin);
    print(pctx, line);
}

// A model from data1.db, through every layer (a mod's own models too), into `out`.
bool read_model(const std::string& key, std::vector<uint8_t>& out) {
    uint32_t len = 0;
    const KyubuResult r = g_mod->api()->asset_read("data1.db", key.c_str(), nullptr, 0, &len);
    if ((r != KY_E_BUFFER && r != KY_OK) || !len) return false;
    out.resize(len);
    return g_mod->api()->asset_read("data1.db", key.c_str(), out.data(), len, &len) == KY_OK && len == out.size();
}

// emtweaks:ghost [clear] [white] [model=key] [pos=here|x,y,z] [forward=] [up=] [yaw=] [pitch=] [roll=] [voxel=] [color=r,g,b,a]
//   [alpha=] [fade=seconds] [spin=degrees a second] [life=seconds]
void KYUBU_CALL cmd_ghost(const char* args, KyubuPrintFn print, void* pctx, void*) {
    std::string model;
    bool white = false, have_pos = false, forward_set = false, up_set = false;
    double pos[3] = {0, 0, 0}, forward = 0, up = 0, fade = 1.5, spin = 0, life = 8;
    float rot[3] = {0, 0, 0}, voxel = 0.06f, color[4] = {1, 1, 1, 1}, alpha = 1;
    for (const auto& t : vparticles::split_words(args)) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                gh_clear();
                g_demo_ghost.id = 0;
                print(pctx, "emtweaks: every ghost ended");
                return;
            }
            if (t == "white") white = true;
            else {
                print(pctx, ("emtweaks: unknown word '" + t + "' (white, clear or key=value)").c_str());
                return;
            }
            continue;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        const float x = std::strtof(v.c_str(), nullptr);
        float f[3] = {};
        bool ok = true;
        if (k == "model") model = v;
        else if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "forward") { forward = x; forward_set = true; }
        else if (k == "up") { up = x; up_set = true; }
        else if (k == "yaw") rot[0] = x;
        else if (k == "pitch") rot[1] = x;
        else if (k == "roll") rot[2] = x;
        else if (k == "voxel") voxel = x;
        else if (k == "color") ok = parse_floats(v, color, 4);
        else if (k == "alpha") alpha = std::min(std::max(x, 0.0f), 1.0f);
        else if (k == "fade") fade = x;
        else if (k == "spin") spin = x;
        else if (k == "life") life = x;
        else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    const std::vector<std::string> keys = model.empty() ? std::vector<std::string>{"bow.cub", "wood-bow1-random1.cub"} : std::vector<std::string>{model};
    std::vector<uint8_t> bytes;
    std::string used;
    for (const auto& key : keys)
        if (read_model(key, bytes)) {
            used = key;
            break;
        }
    if (used.empty()) {
        print(pctx, ("emtweaks: cannot read " + keys[0] + " from data1.db (model=<a model's key>)").c_str());
        return;
    }
    if (white)   // every voxel pure white, an empty one left empty
        for (size_t i = 12; i + 2 < bytes.size(); i += 3)
            if (bytes[i] | bytes[i + 1] | bytes[i + 2]) bytes[i] = bytes[i + 1] = bytes[i + 2] = 255;
    // The ghost stands 2 blocks ahead of the player at chest height; its yaw counts from the way the player looks.
    const Pose pose = player_pose();
    double at[3] = {pos[0], pos[1], pos[2]};
    if (!have_pos) {
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the ghost at (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        const double ahead = forward_set ? forward : 2.0;
        at[0] = pose.pos[0] + pose.fwd[0] * ahead;
        at[1] = pose.pos[1] + pose.fwd[1] * ahead;
        at[2] = pose.pos[2] + (up_set ? up : 1.2);
    } else if (up_set) {
        at[2] += up;
    }
    if (pose.ok) rot[0] += float(std::atan2(-pose.fwd[0], pose.fwd[1]) * 180.0 / 3.14159265358979);
    EmGhostDef d = {};
    d.size = sizeof d;
    for (int i = 0; i < 3; ++i) {
        d.pos[i] = int64_t(std::llround(at[i] * ghost::kUnitsPerBlock));
        d.rotation[i] = rot[i];
    }
    d.cub = reinterpret_cast<const char*>(bytes.data());
    d.cub_size = uint32_t(bytes.size());
    d.voxel_size = voxel;
    std::memcpy(d.color, color, sizeof d.color);
    d.alpha = fade > 0 ? 0.0f : alpha;
    if (g_demo_ghost.id) gh_cancel(g_demo_ghost.id);   // the console's last ghost ends
    const uint32_t id = gh_spawn(&d);
    g_demo_ghost = DemoGhost{};
    char line[240];
    if (!id) {
        print(pctx, "emtweaks: refused (see the log)");
        return;
    }
    g_demo_ghost.id = id;
    g_demo_ghost.fade = fade;
    g_demo_ghost.life = life > 0 ? life : 8.0;
    g_demo_ghost.spin = spin;
    std::memcpy(g_demo_ghost.rot, rot, sizeof rot);
    g_demo_ghost.alpha = alpha;
    size_t faces = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (const auto& g : g_ghosts.ghosts())
            if (g.id == id) {
                faces = g.mesh.faces();
                if (g.build) used += " [its faces are being made]";
            }
    }
    std::snprintf(line, sizeof line, "emtweaks: ghost %u: %s%s, %u outer face(s), at %.1f, %.1f, %.1f, yaw %.0f pitch %.0f roll %.0f, fading in over %.1f s",
                  id, used.c_str(), white ? " (white)" : "", unsigned(faces), at[0], at[1], at[2], rot[0], rot[1], rot[2], fade > 0 ? fade : 0.0);
    print(pctx, line);
}

// emtweaks:circle [clear] [pos=here|x,y,z] [forward=] [up=] [radius=] [voxel=] [width=] [flames=] [star=N|N/K|none] [inner=]
//   [color=r,g,b] [tip=r,g,b] [starcolor=r,g,b] [seed=] [alpha=] [rise=s] [delay=s] [grow=s] [spin=deg/s] [pulse=] [hz=]
//   [fade_in=s] [life=s] [fade=s] [yaw=] [pitch=] [roll=] [summon=s] [points=] [height=] [sradius=] [sspin=] [svoxel=] [stilt=deg]
//   [vanish=0|1] [scolor=r,g,b]   (pos and lengths in blocks, times in seconds)
// The default is a circle of fire 4 blocks ahead of the player on the ground, summoned over 1.5 s. A new one ends the console's
// last.
uint32_t g_demo_circle = 0;
uint32_t ticks_of(double seconds) { return seconds > 0 ? uint32_t(std::lround(seconds * 1000.0 / circle::kTickMs)) : 0; }

void KYUBU_CALL cmd_circle(const char* args, KyubuPrintFn print, void* pctx, void*) {
    EmCircleDef d = {};
    d.size = sizeof d;
    d.radius = 3.0f;
    d.voxel_size = 0.0625f;
    d.line_width = 3;
    d.flame_height = 4;
    d.star_points = 5;
    const float ring[3] = {0.78f, 0.1f, 0.05f}, tip[3] = {1.0f, 0.82f, 0.3f}, star[3] = {1.0f, 0.55f, 0.1f};
    std::memcpy(d.ring_color, ring, sizeof ring);
    std::memcpy(d.flame_color, tip, sizeof tip);
    std::memcpy(d.star_color, star, sizeof star);
    double rise = 0.4, delay = 0.4, grow = 0.12, fade_in = 0, life = 8, fade = 0.5, summon = 1.5;
    d.spin = -3.0f;
    d.pulse = 0.12f;
    d.pulse_hz = 1.5f;
    bool have_pos = false, forward_set = false;
    double pos[3] = {0, 0, 0}, forward = 4, up = 0;
    for (const auto& t : vparticles::split_words(args)) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                ci_clear();
                g_demo_circle = 0;
                print(pctx, "emtweaks: every circle ended");
                return;
            }
            print(pctx, ("emtweaks: unknown word '" + t + "' (clear or key=value)").c_str());
            return;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        const float x = std::strtof(v.c_str(), nullptr);
        const uint32_t u = uint32_t(std::max(0L, std::strtol(v.c_str(), nullptr, 10)));
        float f[3] = {};
        bool ok = true;
        if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "forward") { forward = x; forward_set = true; }
        else if (k == "up") up = x;
        else if (k == "radius") d.radius = x;
        else if (k == "voxel") d.voxel_size = x;
        else if (k == "width") d.line_width = u;
        else if (k == "flames") d.flame_height = u;
        else if (k == "star") {
            if (v == "none") d.star_points = 0;
            else {
                const size_t slash = v.find('/');
                d.star_points = u;
                d.star_step = slash == std::string::npos ? 0 : uint32_t(std::max(0L, std::strtol(v.c_str() + slash + 1, nullptr, 10)));
            }
        } else if (k == "inner") d.inner_radius = x;
        else if (k == "color") ok = parse_floats(v, d.ring_color, 3);
        else if (k == "tip") ok = parse_floats(v, d.flame_color, 3);
        else if (k == "starcolor") ok = parse_floats(v, d.star_color, 3);
        else if (k == "seed") d.seed = u;
        else if (k == "alpha") d.alpha = x;
        else if (k == "rise") rise = x;
        else if (k == "delay") delay = x;
        else if (k == "grow") grow = x;
        else if (k == "spin") d.spin = x;
        else if (k == "pulse") d.pulse = x;
        else if (k == "hz") d.pulse_hz = x;
        else if (k == "fade_in") fade_in = x;
        else if (k == "life") life = x;
        else if (k == "fade") fade = x;
        else if (k == "yaw") d.rotation[0] = x;
        else if (k == "pitch") d.rotation[1] = x;
        else if (k == "roll") d.rotation[2] = x;
        else if (k == "summon") summon = x;
        else if (k == "points") d.summon_points = u;
        else if (k == "height") d.summon_height = x;
        else if (k == "sradius") d.summon_radius = x;
        else if (k == "sspin") d.summon_spin = x;
        else if (k == "svoxel") d.summon_voxel = x;
        else if (k == "stilt") d.summon_tilt = x;
        else if (k == "vanish") d.summon_vanish = u;
        else if (k == "scolor") ok = parse_floats(v, d.summon_color, 3);
        else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    double at[3] = {pos[0], pos[1], pos[2]};
    if (!have_pos) {
        const Pose pose = player_pose();
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the circle by (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        const double ahead = forward_set ? forward : 4.0;
        at[0] = pose.pos[0] + pose.fwd[0] * ahead;
        at[1] = pose.pos[1] + pose.fwd[1] * ahead;
        at[2] = pose.pos[2];
    }
    at[2] += up;
    for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(at[i] * circle::kUnitsPerBlock));
    d.rise_ticks = ticks_of(rise);
    d.star_delay_ticks = ticks_of(delay);
    d.star_in_ticks = ticks_of(grow);
    d.fade_in_ticks = ticks_of(fade_in);
    d.life_ticks = ticks_of(life);
    d.fade_out_ticks = ticks_of(fade);
    d.summon_ticks = ticks_of(summon);
    if (g_demo_circle) ci_cancel(g_demo_circle);
    g_demo_circle = ci_spawn(&d);
    if (!g_demo_circle) {
        print(pctx, "emtweaks: refused (see the log)");
        return;
    }
    size_t faces = 0;
    int layers = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (const auto& c : g_circles.circles())
            if (c.id == g_demo_circle) {
                faces = c.meshes.ring.faces() + c.meshes.star.faces();
                layers = c.meshes.ring_layers;
            }
    }
    char line[260];
    std::snprintf(line, sizeof line, "emtweaks: circle %u: radius %.2f blocks, %d voxels across, %d layer(s), %u outer face(s), at %.1f, %.1f, %.1f, "
                  "summoned over %.1f s, for %.1f s",
                  g_demo_circle, d.radius, circle::across_of(double(d.radius) / double(d.voxel_size), d.line_width ? d.line_width : 3u), layers,
                  unsigned(faces), at[0], at[1], at[2], d.summon_ticks ? summon : 0.0, life);
    print(pctx, line);
}

}  // namespace

// emtweaks:swirl [hands|descent|clear] [pos=here|x,y,z] [forward=] [up=] [follow=0|1] [inner=0|1] [style=embers|sparks] [points=]
//   [radius=] [voxel=] [height=] [height_end=] [spin=] [spin_end=] [travel=s] [ease=smooth|linear|in|out] [tail=degrees] [tilt=degrees] [seed=]
//   [add=0|1] [grow=0|1] [alpha=] [scale=] [fade_in=s] [life=s] [fade=s]   (pos and lengths in blocks)
// `hands` (the default) is embers over the player's head, following it: a ring of 8 turning clockwise at 750 degrees a second
// and, 0.43 blocks over it, a ring 0.55 its size, upside down, at 1200 (`inner=0` for the first alone). `descent` is two points
// coming down onto a spot 4 blocks ahead in 1.5 s. A new one ends the last.
void KYUBU_CALL cmd_swirl(const char* args, KyubuPrintFn print, void* pctx, void*) {
    EmSwirlDef d = {};
    d.size = sizeof d;
    bool have_pos = false, forward_set = false, up_set = false, descent = false;
    int follow = -1, inner = -1;
    double pos[3] = {0, 0, 0}, forward = 0, up = 0, travel = 0, fade_in = 0, life = 0, fade = 0;
    const auto hands = [&] {
        d = EmSwirlDef{};
        d.size = sizeof d;
        d.style = EM_SWIRL_EMBERS;
        d.radius = 8 * swirl::kDefaultVoxel;   // a ring of 8 voxels
        d.spin = -750.0f;
        d.grow = 1;
        descent = false;
        travel = 0;
        fade_in = 0.45;   // grows in as the hands rise
        life = 10;
        fade = 0.12;      // drawn into the hands at the cast
    };
    hands();
    for (const auto& t : vparticles::split_words(args)) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                sl_clear();
                g_demo_swirl = DemoSwirl{};
                print(pctx, "emtweaks: every swirl ended");
                return;
            }
            if (t == "hands") {
                hands();
                continue;
            }
            if (t == "descent") {
                d = EmSwirlDef{};
                d.size = sizeof d;
                descent = true;
                d.style = EM_SWIRL_SPARKS;
                d.radius = 16 * swirl::kDefaultVoxel;   // a ring of 16 voxels
                d.height = 30 * swirl::kDefaultVoxel;   // 30 voxels up
                d.height_end = 0.0f;
                d.spin = -300.0f;
                d.spin_end = -700.0f;
                d.grow = 1;
                travel = 1.5;
                fade_in = 0.16;
                life = 1.8;
                fade = 0.26;
                continue;
            }
            print(pctx, ("emtweaks: unknown word '" + t + "' (hands, descent, clear or key=value)").c_str());
            return;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        const float x = std::strtof(v.c_str(), nullptr);
        const uint32_t u = uint32_t(std::max(0L, std::strtol(v.c_str(), nullptr, 10)));
        float f[3] = {};
        bool ok = true;
        if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "forward") { forward = x; forward_set = true; }
        else if (k == "up") { up = x; up_set = true; }
        else if (k == "follow") follow = u ? 1 : 0;
        else if (k == "inner") inner = u ? 1 : 0;
        else if (k == "style") {
            if (v == "embers") d.style = EM_SWIRL_EMBERS;
            else if (v == "sparks") d.style = EM_SWIRL_SPARKS;
            else ok = false;
        } else if (k == "points") d.points = u;
        else if (k == "radius") d.radius = x;
        else if (k == "voxel") d.voxel_size = x;
        else if (k == "height") d.height = x;
        else if (k == "height_end") d.height_end = x;
        else if (k == "spin") d.spin = x;
        else if (k == "spin_end") d.spin_end = x;
        else if (k == "travel") travel = x;
        else if (k == "ease") {
            if (v == "smooth") d.ease = EM_SWIRL_EASE_SMOOTH;
            else if (v == "linear") d.ease = EM_SWIRL_EASE_LINEAR;
            else if (v == "in") d.ease = EM_SWIRL_EASE_IN;
            else if (v == "out") d.ease = EM_SWIRL_EASE_OUT;
            else ok = false;
        } else if (k == "tail") d.tail_degrees = x;
        else if (k == "tilt") d.tilt_degrees = x;
        else if (k == "seed") d.seed = u;
        else if (k == "add") d.additive = u ? 1u : 0u;
        else if (k == "grow") d.grow = u ? 1u : 0u;
        else if (k == "alpha") d.alpha = x;
        else if (k == "scale") d.scale = x;
        else if (k == "fade_in") fade_in = x;
        else if (k == "life") life = x;
        else if (k == "fade") fade = x;
        else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    const bool follows = !have_pos && (follow < 0 ? !descent : follow == 1);
    const bool two = inner < 0 ? !descent && d.style == EM_SWIRL_EMBERS : inner == 1;
    const float voxel = d.voxel_size > 0.0f ? d.voxel_size : swirl::kDefaultVoxel;
    // the embers sit 2.5 blocks over the feet and 0.55 ahead (between raised hands); the descending points' cores end on the ground
    const double ahead = forward_set ? forward : descent ? 4.0 : 0.55;
    const double above = (up_set ? up : descent ? 0.0 : 2.5) + (descent ? 1.5 * voxel : 0.0);
    double at[3] = {pos[0], pos[1], pos[2] + (have_pos ? up : 0.0)};
    if (!have_pos) {
        const Pose pose = player_pose();
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the swirl by (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        at[0] = pose.pos[0] + pose.fwd[0] * ahead;
        at[1] = pose.pos[1] + pose.fwd[1] * ahead;
        at[2] = pose.pos[2] + above;
    }
    d.travel_ticks = ticks_of(travel);
    d.fade_in_ticks = ticks_of(fade_in);
    d.life_ticks = ticks_of(life);
    d.fade_out_ticks = ticks_of(fade);
    for (int k = 0; k < 2; ++k)
        if (g_demo_swirl.ids[k]) sl_cancel(g_demo_swirl.ids[k]);
    g_demo_swirl = DemoSwirl{};
    constexpr double kInnerUp = 5 * swirl::kDefaultVoxel;   // the inner ring: 5 voxels higher, 0.55 the size, 1.6 as fast
    for (int k = 0; k < (two ? 2 : 1); ++k) {
        EmSwirlDef e = d;
        const double z = at[2] + (k ? kInnerUp : 0.0);
        if (k) {
            e.radius = d.radius * 0.55f;
            e.voxel_size = voxel * 0.55f;
            e.axis[2] = -1.0f;            // upside down; seen from above it still turns the same way
            e.spin = -d.spin * 1.6f;
            e.spin_end = -d.spin_end * 1.6f;
        }
        e.pos[0] = int64_t(std::llround(at[0] * swirl::kUnitsPerBlock));
        e.pos[1] = int64_t(std::llround(at[1] * swirl::kUnitsPerBlock));
        e.pos[2] = int64_t(std::llround(z * swirl::kUnitsPerBlock));
        g_demo_swirl.ids[k] = sl_spawn(&e);
        g_demo_swirl.up[k] = above + (k ? kInnerUp : 0.0);
        if (!g_demo_swirl.ids[k]) {
            print(pctx, "emtweaks: refused (see the log)");
            return;
        }
    }
    g_demo_swirl.follow = follows;
    g_demo_swirl.forward = ahead;
    char line[240];
    std::snprintf(line, sizeof line, "emtweaks: swirl %u%s: %s, radius %.2f blocks of %.3f voxels, spin %.0f deg/s, at %.1f, %.1f, %.1f%s, for %.1f s",
                  g_demo_swirl.ids[0], two ? " and an inner ring" : "", d.style == EM_SWIRL_SPARKS ? "sparks" : "embers", d.radius, voxel, d.spin,
                  at[0], at[1], at[2], follows ? " following the player" : "", life);
    print(pctx, line);
}

// emtweaks:flakes [chip|burst|clear] [colors=r,g,b/r,g,b/...] [pos=here|x,y,z] [forward=] [up=] [extent=x,y,z] [floor=z|none] [count=]
//   [voxel=] [cells=min,max] [speed=] [random=] [lift=] [gravity=] [drag=] [life=] [spin=] [seed=]   (lengths in blocks, colours 0 to 255)
// `chip` (the default) is a few small 3D pieces knocked off, `burst` a whole shell going. Without pos= they leave an egg-sized shape standing on
// the ground in front of the player.
void KYUBU_CALL cmd_flakes(const char* args, KyubuPrintFn print, void* pctx, void*) {
    EmFlakesDef d = {};
    d.size = sizeof d;
    d.extent[0] = d.extent[1] = 0.6f;
    d.extent[2] = 0.8f;
    d.count = 6;
    d.speed = 2.4f;
    d.life = 0.9f;
    d.color_count = 1;
    d.colors[0][0] = d.colors[0][1] = d.colors[0][2] = 0.85f;
    static uint32_t s_seed = 1;
    d.seed = s_seed++;
    bool have_pos = false, no_floor = false, have_floor = false;
    double pos[3] = {0, 0, 0}, forward = 2.5, up = 0.8, floor_z = 0;
    const auto words = vparticles::split_words(args);
    for (const auto& t : words)
        if (t == "burst") {
            d.count = 24;
            d.speed = 4.2f;
            d.life = 1.3f;
        }
    for (const auto& t : words) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                fl_clear();
                print(pctx, "emtweaks: every flake effect ended");
                return;
            }
            if (t != "chip" && t != "burst") {
                print(pctx, ("emtweaks: unknown word '" + t + "' (chip, burst, clear or key=value)").c_str());
                return;
            }
            continue;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        const float x = std::strtof(v.c_str(), nullptr);
        const uint32_t u = uint32_t(std::max(0L, std::strtol(v.c_str(), nullptr, 10)));
        float f[3] = {};
        bool ok = true;
        if (k == "colors" || k == "color") {
            uint32_t n = 0;
            for (size_t at = 0; ok && at <= v.size();) {
                size_t end = v.find('/', at);
                if (end == std::string::npos) end = v.size();
                ok = n < EM_FLAKES_MAX_COLORS && parse_floats(v.substr(at, end - at), f, 3);
                if (ok) {
                    for (int c = 0; c < 3; ++c) d.colors[n][c] = f[c] / 255.0f;
                    ++n;
                }
                at = end + 1;
            }
            if (ok) d.color_count = n;
        } else if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "forward") forward = x;
        else if (k == "up") up = x;
        else if (k == "extent") {
            ok = parse_floats(v, f, 3);
            if (ok) std::memcpy(d.extent, f, sizeof f);
        } else if (k == "floor") {
            if (v == "none") no_floor = true;
            else {
                floor_z = x;
                have_floor = true;
            }
        } else if (k == "count") d.count = u;
        else if (k == "voxel") d.voxel_size = x;
        else if (k == "cells") {
            ok = parse_floats(v, f, 2) && f[0] >= 1.0f && f[1] >= f[0];
            if (ok) {
                d.cells_min = uint32_t(f[0]);
                d.cells_max = uint32_t(f[1]);
            }
        }
        else if (k == "speed") d.speed = x;
        else if (k == "random") d.speed_random = x;
        else if (k == "lift") d.lift = x;
        else if (k == "gravity") d.gravity = x;
        else if (k == "drag") d.drag = x;
        else if (k == "life") d.life = x;
        else if (k == "spin") d.spin = x;
        else if (k == "seed") d.seed = u;
        else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    double at[3] = {pos[0], pos[1], pos[2]};
    if (!have_pos) {
        const Pose pose = player_pose();
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the flakes at (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        at[0] = pose.pos[0] + pose.fwd[0] * forward;
        at[1] = pose.pos[1] + pose.fwd[1] * forward;
        at[2] = pose.pos[2] + up;
        if (!have_floor) {
            floor_z = pose.pos[2];
            have_floor = true;
        }
    }
    for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(at[i] * flakes::kUnitsPerBlock));
    if (have_floor && !no_floor) {
        d.flags |= EM_FLAKES_FLOOR;
        d.floor_z = int64_t(std::llround(floor_z * flakes::kUnitsPerBlock));
    }
    const uint32_t id = fl_spawn(&d);
    if (!id) {
        print(pctx, "emtweaks: refused (see the log)");
        return;
    }
    char line[160];
    std::snprintf(line, sizeof line, "emtweaks: flakes %u, %u of them at %.1f, %.1f, %.1f", id, d.count, at[0], at[1], at[2]);
    print(pctx, line);
}

// emtweaks:pulse [clear] [pos=here|x,y,z] [up=] [radius=] [start=] [voxel=] [time=s] [lag=] [alpha=] [add=0|1] [seed=] [chains=0|1]
//   (pos and lengths in blocks)
// By default a ring from the player's feet out to 5.33 blocks at 9.6 blocks a second with the drops behind it. With chains=1 (the
// default, without pos=) two spots ahead of the player are chained as the ring reaches them, as stand-ins for a slime and an ogre
// (creatures of 0.52 and 0.77 blocks radius, held 2 s).
void KYUBU_CALL cmd_pulse(const char* args, KyubuPrintFn print, void* pctx, void*) {
    EmPulseDef d = {};
    d.size = sizeof d;
    d.radius = 62 * pulse::kDefaultVoxel;
    bool have_pos = false;
    int with_chains = -1;
    double pos[3] = {0, 0, 0}, up = 0, time = 0;
    for (const auto& t : vparticles::split_words(args)) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                pu_clear();
                print(pctx, "emtweaks: every pulse ended");
                return;
            }
            print(pctx, ("emtweaks: unknown word '" + t + "' (clear or key=value)").c_str());
            return;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        const float x = std::strtof(v.c_str(), nullptr);
        const uint32_t u = uint32_t(std::max(0L, std::strtol(v.c_str(), nullptr, 10)));
        float f[3] = {};
        bool ok = true;
        if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "up") up = x;
        else if (k == "radius") d.radius = x;
        else if (k == "start") d.radius_start = x;
        else if (k == "voxel") d.voxel_size = x;
        else if (k == "time") time = x;
        else if (k == "lag") d.lag = x;
        else if (k == "alpha") d.alpha = x;
        else if (k == "add") d.additive = u ? 1u : 0u;
        else if (k == "seed") d.seed = u;
        else if (k == "chains") with_chains = u ? 1 : 0;
        else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    double at[3] = {pos[0], pos[1], pos[2] + up}, fwd[2] = {0, 1};
    if (!have_pos) {
        const Pose pose = player_pose();
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the pulse at (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        for (int i = 0; i < 3; ++i) at[i] = pose.pos[i];
        at[2] += up;
        fwd[0] = pose.fwd[0];
        fwd[1] = pose.fwd[1];
    }
    for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(at[i] * pulse::kUnitsPerBlock));
    d.travel_ticks = ticks_of(time);
    const uint32_t id = pu_spawn(&d);
    if (!id) {
        print(pctx, "emtweaks: refused (see the log)");
        return;
    }
    const float r1 = pu_radius(id);
    char line[200];
    std::snprintf(line, sizeof line, "emtweaks: pulse %u from %.2f to %.2f blocks at %.1f, %.1f, %.1f", id, r1, d.radius, at[0], at[1], at[2]);
    print(pctx, line);
    if (with_chains == 0 || (with_chains < 0 && have_pos)) return;
    // the two stand-in creatures: (right, ahead, radius, height) in voxels; the ring reaches them at distance - radius
    const double v = d.voxel_size > 0.0f ? d.voxel_size : pulse::kDefaultVoxel;
    static const double kSpots[2][4] = {{-14, 26, 6, 8}, {21, 37, 9, 34}};
    const double start = d.radius_start > 0.0f ? d.radius_start : pulse::kStartVoxels * v;
    const double travel = d.travel_ticks ? double(d.travel_ticks) : std::max(1.0, std::round((d.radius - start) / pulse::kSpeedBlocksPerTick));
    const double speed = (d.radius - start) / (travel * pulse::kTickMs);   // blocks a ms
    for (const auto& s : kSpots) {
        const double right = s[0] * v, ahead = s[1] * v, reach = std::hypot(right, ahead) - s[2] * v;
        if (reach > d.radius) continue;
        PendingChains pc{};
        pc.ms = std::max(0.0, (reach - start) / speed);
        pc.d.size = sizeof pc.d;
        pc.d.pos[0] = int64_t(std::llround((at[0] + fwd[1] * right + fwd[0] * ahead) * chains::kUnitsPerBlock));
        pc.d.pos[1] = int64_t(std::llround((at[1] - fwd[0] * right + fwd[1] * ahead) * chains::kUnitsPerBlock));
        pc.d.pos[2] = int64_t(std::llround((at[2] - up) * chains::kUnitsPerBlock));
        pc.d.target_radius = float(s[2] * v);
        pc.d.target_height = float(s[3] * v);
        pc.d.seed = uint32_t(s[2]);
        pc.d.life_ticks = 100;
        g_pending_chains.push_back(pc);
    }
}

// emtweaks:chains [clear|end] [pos=here|x,y,z] [forward=] [up=] [radius=] [height=] [count=] [voxel=] [yaw=] [seed=] [alpha=] [add=0|1]
//   [snap=s] [settle=s] [over=] [life=s] [fade=s]   (pos and lengths in blocks)
// By default chains round a spot 3 blocks ahead of the player, sized for an ogre (radius 0.77, height 2.9), held 2 s. `end` fades
// out the console's sets now.
void KYUBU_CALL cmd_chains(const char* args, KyubuPrintFn print, void* pctx, void*) {
    EmChainsDef d = {};
    d.size = sizeof d;
    d.target_radius = float(9 * chains::kDefaultVoxel);
    d.target_height = float(34 * chains::kDefaultVoxel);
    bool have_pos = false;
    double pos[3] = {0, 0, 0}, forward = 3, up = 0, snap = 0, settle = 0, life = 2, fade = 0;
    for (const auto& t : vparticles::split_words(args)) {
        const size_t eq = t.find('=');
        if (eq == std::string::npos) {
            if (t == "clear") {
                ch_clear();
                g_pending_chains.clear();
                g_demo_chains.clear();
                print(pctx, "emtweaks: every set of chains ended");
                return;
            }
            if (t == "end") {
                for (uint32_t id : g_demo_chains) ch_end(id);
                g_demo_chains.clear();
                print(pctx, "emtweaks: the console's chains fade out");
                return;
            }
            print(pctx, ("emtweaks: unknown word '" + t + "' (clear, end or key=value)").c_str());
            return;
        }
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1);
        const float x = std::strtof(v.c_str(), nullptr);
        const uint32_t u = uint32_t(std::max(0L, std::strtol(v.c_str(), nullptr, 10)));
        float f[3] = {};
        bool ok = true;
        if (k == "pos") {
            if (v == "here") have_pos = false;
            else {
                ok = parse_floats(v, f, 3);
                for (int i = 0; i < 3; ++i) pos[i] = f[i];
                have_pos = ok;
            }
        } else if (k == "forward") forward = x;
        else if (k == "up") up = x;
        else if (k == "radius") d.target_radius = x;
        else if (k == "height") d.target_height = x;
        else if (k == "count") d.count = u;
        else if (k == "voxel") d.voxel_size = x;
        else if (k == "yaw") d.yaw = x;
        else if (k == "seed") d.seed = u;
        else if (k == "alpha") d.alpha = x;
        else if (k == "add") d.additive = u ? 1u : 0u;
        else if (k == "snap") snap = x;
        else if (k == "settle") settle = x;
        else if (k == "over") d.overshoot = x;
        else if (k == "life") life = x;
        else if (k == "fade") fade = x;
        else ok = false;
        if (!ok) {
            print(pctx, ("emtweaks: cannot read '" + t + "'").c_str());
            return;
        }
    }
    double at[3] = {pos[0], pos[1], pos[2] + up};
    if (!have_pos) {
        const Pose pose = player_pose();
        if (!pose.ok) {
            print(pctx, "emtweaks: no player to put the chains by (load a world, or give pos=x,y,z in blocks)");
            return;
        }
        at[0] = pose.pos[0] + pose.fwd[0] * forward;
        at[1] = pose.pos[1] + pose.fwd[1] * forward;
        at[2] = pose.pos[2] + up;
    }
    for (int i = 0; i < 3; ++i) d.pos[i] = int64_t(std::llround(at[i] * chains::kUnitsPerBlock));
    d.snap_ticks = ticks_of(snap);
    d.settle_ticks = ticks_of(settle);
    d.life_ticks = ticks_of(life);
    d.fade_ticks = ticks_of(fade);
    const uint32_t id = ch_spawn(&d);
    if (!id) {
        print(pctx, "emtweaks: refused (see the log)");
        return;
    }
    g_demo_chains.push_back(id);
    char line[200];
    std::snprintf(line, sizeof line, "emtweaks: chains %u round a creature of radius %.2f and height %.2f blocks at %.1f, %.1f, %.1f, for %.1f s", id,
                  d.target_radius, d.target_height, at[0], at[1], at[2], life);
    print(pctx, line);
}

struct UtilitiesParticles {
    explicit UtilitiesParticles(kyubu::Mod& m) : mod(m) {
        g_mod = &m;
        g_debug = m.config_bool("debug", false);
        g_lift = float(m.config_float("lift_blocks", 0.03));
        g_depth_bias = float(m.config_float("depth_bias", -0.00005));
        g_pixel_default = float(m.config_float("pixel_size", 0.25));
        g_metal_enabled = m.config_bool("metal", true);

        if (!m.hook("cube::CubeShader::setMatrices", &set_matrices_hook, &g_set_matrices_next))
            m.warn("cube::CubeShader::setMatrices is not available on this build: metal marks will not shimmer");
        m.on("lifecycle.world_enter", [](KyubuEvent&) {
            g_mod->api()->run_on_main_thread(g_mod->handle(), &register_draw_task, nullptr);
        });

        // The game's frame time advances the effects; the device is taken as soon as the game has one.
        m.on("frame.begin", [](KyubuEvent& ev) {
            const auto* f = kyubu::Mod::data<KyubuFrameData>(ev);
            double dt = f ? f->dt : 0.0;
            if (dt < 0) dt = 0;
            if (dt > 100) dt = 100;   // a hitch must not end every effect at once
            {
                std::lock_guard<std::mutex> lock(g_mu);
                g_fx.advance(dt);
                g_beams.advance(dt);
                g_circles.advance(dt);
                g_swirls.advance(dt);
                g_ghosts.collect();
                g_pulses.advance(dt);
                g_chains.advance(dt);
                g_flakes.advance(dt);
                for (const auto& why : g_circles.take_failures()) g_mod->warn("circle: its ring was not made: %s", why.c_str());
                for (const auto& why : g_ghosts.take_failures()) g_mod->warn("ghost refused: %s", why.c_str());
                for (const auto& why : g_swirls.take_failures()) g_mod->warn("swirl refused: %s", why.c_str());
                for (const auto& why : g_pulses.take_failures()) g_mod->warn("pulse refused: %s", why.c_str());
                for (const auto& why : g_chains.take_failures()) g_mod->warn("chains refused: %s", why.c_str());
            }
            step_demos(dt);
            try_get_device();
            metal_frame();
        });

        static EmShockwaveApi* s_api = &g_api;
        if (m.api()->publish_interface(m.handle(), EM_SHOCKWAVE_INTERFACE, EM_SHOCKWAVE_VERSION, s_api) != KY_OK)
            m.warn("cannot publish %s", EM_SHOCKWAVE_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:shockwave",
                                  "make a shockwave: [ground|wall|tilt|clear] [pos=here|x,y,z] [up=] [facing=up|forward|x,y,z] [inner=] [thick=] "
                                  "[speed=] [life=] [fade_on=] [fade=] [color=r,g,b,a] [pixel=blocks, 0 default, -1 smooth]",
                                  cmd_shockwave, nullptr);
        m.api()->register_command(m.handle(), "emtweaks:status", "what the effects have seen and made", cmd_status, nullptr);
        static EmParticleApi* s_papi = &g_particle_api;
        if (m.api()->publish_interface(m.handle(), EM_PARTICLES_INTERFACE, EM_PARTICLES_VERSION, s_papi) != KY_OK)
            m.warn("cannot publish %s", EM_PARTICLES_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:particle",
                                  "one of the game's own particle effects: [preset|list|help] [type=0-4] [count=] [scale=] [spread=] [accel=x,y,z] "
                                  "[color=r,g,b,a] [pos=here|x,y,z] [forward=] [up=] [save=name]",
                                  cmd_particle, nullptr);
        m.api()->register_command(m.handle(), "emtweaks:particle_types",
                                  "the five particle types side by side in front of the player: [preset] [count=] [scale=] [spread=] [accel=] [color=]",
                                  cmd_particle_types, nullptr);
        m.api()->register_command(m.handle(), "emtweaks:particle_ring",
                                  "a ring of particles that gathers to its centre (or, with `out`, leaves it): [in|out] [radius=] [points=] [time=] "
                                  "[facing=up|forward|x,y,z] and the words of emtweaks:particle",
                                  cmd_particle_ring, nullptr);
        m.api()->register_command(m.handle(), "emtweaks:trace", "count what the game itself pushes: on|off|dump|clear", cmd_trace, nullptr);
        static EmBeamApi* s_bapi = &g_beam_api;
        if (m.api()->publish_interface(m.handle(), EM_BEAM_INTERFACE, EM_BEAM_VERSION, s_bapi) != KY_OK)
            m.warn("cannot publish %s", EM_BEAM_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:beam",
                                  "a see-through ray of light: [ray|cone|clear] [pos=here|x,y,z] [forward=] [up=] [dir=x,y,z] [len=] [r0=] [r1=] "
                                  "[color=r,g,b,a] [edge=] [pixel=] [fade_in=] [life=] [fade_on=] [fade=] [add=0|1]; a cone: [n=] [ring=] [spread=] [spin=]",
                                  cmd_beam, nullptr);
        static EmGhostApi* s_gapi = &g_ghost_api;
        if (m.api()->publish_interface(m.handle(), EM_GHOST_INTERFACE, EM_GHOST_VERSION, s_gapi) != KY_OK)
            m.warn("cannot publish %s", EM_GHOST_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:ghost",
                                  "a see-through model: [clear] [white] [model=key] [pos=here|x,y,z] [forward=] [up=] [yaw=] [pitch=] [roll=] "
                                  "[voxel=] [color=r,g,b,a] [alpha=] [fade=s] [spin=deg/s] [life=s]",
                                  cmd_ghost, nullptr);
        static EmCircleApi* s_capi = &g_circle_api;
        if (m.api()->publish_interface(m.handle(), EM_CIRCLE_INTERFACE, EM_CIRCLE_VERSION, s_capi) != KY_OK)
            m.warn("cannot publish %s", EM_CIRCLE_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:circle",
                                  "a magic circle on the ground: [clear] [pos=here|x,y,z] [forward=] [up=] [radius=] [voxel=] [width=] [flames=] "
                                  "[star=N|N/K|none] [inner=] [color=r,g,b] [tip=r,g,b] [starcolor=r,g,b] [seed=] [alpha=] [rise=s] [delay=s] "
                                  "[grow=s] [spin=] [pulse=] [hz=] [fade_in=s] [life=s] [fade=s] [yaw=] [pitch=] [roll=]; its summon (0 for none): "
                                  "[summon=s] [points=] [height=] [sradius=] [sspin=] [svoxel=] [stilt=deg] [vanish=0|1] [scolor=r,g,b]",
                                  cmd_circle, nullptr);
        static EmSwirlApi* s_slapi = &g_swirl_api;
        if (m.api()->publish_interface(m.handle(), EM_SWIRL_INTERFACE, EM_SWIRL_VERSION, s_slapi) != KY_OK)
            m.warn("cannot publish %s", EM_SWIRL_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:swirl",
                                  "a ring of fiery points with tails of sparks: [hands|descent|clear] [pos=here|x,y,z] [forward=] [up=] [follow=0|1] [inner=0|1] "
                                  "[style=embers|sparks] [points=] [radius=] [voxel=] [height=] [height_end=] [spin=] [spin_end=] [travel=s] "
                                  "[ease=smooth|linear|in|out] [tail=deg] [tilt=deg] [seed=] [add=0|1] [grow=0|1] [alpha=] [scale=] [fade_in=s] [life=s] [fade=s]",
                                  cmd_swirl, nullptr);
        static EmPulseApi* s_puapi = &g_pulse_api;
        if (m.api()->publish_interface(m.handle(), EM_PULSE_INTERFACE, EM_PULSE_VERSION, s_puapi) != KY_OK)
            m.warn("cannot publish %s", EM_PULSE_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:pulse",
                                  "a ring of cells and drops running out from the feet: [clear] [pos=here|x,y,z] [up=] [radius=] [start=] "
                                  "[voxel=] [time=s] [lag=] [alpha=] [add=0|1] [seed=] [chains=0|1: chain two spots ahead as stand-in creatures]",
                                  cmd_pulse, nullptr);
        static EmFlakesApi* s_flapi = &g_flakes_api;
        if (m.api()->publish_interface(m.handle(), EM_FLAKES_INTERFACE, EM_FLAKES_VERSION, s_flapi) != KY_OK)
            m.warn("cannot publish %s", EM_FLAKES_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:flakes",
                                  "small 3D pieces flying out in given colours: [chip|burst|clear] [colors=r,g,b/r,g,b (0-255)] [pos=here|x,y,z] [forward=] [up=] "
                                  "[extent=x,y,z] [floor=z|none] [count=] [voxel=] [cells=min,max] [speed=] [random=] [lift=] [gravity=] [drag=] [life=] [spin=] [seed=]",
                                  cmd_flakes, nullptr);
        static EmChainsApi* s_chapi = &g_chains_api;
        if (m.api()->publish_interface(m.handle(), EM_CHAINS_INTERFACE, EM_CHAINS_VERSION, s_chapi) != KY_OK)
            m.warn("cannot publish %s", EM_CHAINS_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:chains",
                                  "see-through chains round a creature: [clear|end] [pos=here|x,y,z] [forward=] [up=] [radius=] [height=] [count=] "
                                  "[voxel=] [yaw=] [seed=] [alpha=] [add=0|1] [snap=s] [settle=s] [over=] [life=s] [fade=s]",
                                  cmd_chains, nullptr);
        static EmMetalApi* s_mtapi = &g_metal_api;
        if (m.api()->publish_interface(m.handle(), EM_METAL_INTERFACE, EM_METAL_VERSION, s_mtapi) != KY_OK)
            m.warn("cannot publish %s", EM_METAL_INTERFACE);
        m.api()->register_command(m.handle(), "emtweaks:metal",
                                  "the game's metallic shimmer on world blocks: add x y z [x y z ...] [color=r,g,b] | remove <id> | list | clear",
                                  cmd_metal, nullptr);
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("emtweaks", KY_SIDE_CLIENT, UtilitiesParticles)
