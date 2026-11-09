# EMTweaks

`emtweaks` (EMTweaks) is a native client mod (`emtweaks`) that other mods depend on for custom effects. It
holds:

- the **shockwave**: a flat ring that expands and fades in the 3D world, with any facing. It is not a billboard: it keeps its
  orientation in the world as the camera moves, and the world's terrain and creatures hide it as they would hide any object;
- the game's own **particles by name**: the small cubes of a hit's spray or a bomb's puff, with a table of presets that mods share,
  and tools to find out what each type and number does ([below](#the-games-own-particles));
- the **beam**: a see-through ray of light made of square cells, that a mod can move at each step ([below](#the-beam));
- the **ghost**: a voxel model drawn see-through at any angle, which the game cannot do with its own models ([below](#the-ghost));
- the **circle**: a magic circle on the ground, a ring of fire with a star inside, built for its radius at the spawn so that a
  larger one has more voxels and not larger ones, and which points can summon, coming down onto it ([below](#the-circle));
- the **swirl**: a ring of fiery points with tails of sparks, built as a voxel model and turned round a centre a mod moves at each
  step (embers round a pair of hands), or brought down onto a spot ([below](#the-swirl));
- the **pulse**: the Water Mage's ring of cells running out over the ground with a crest of drops behind it, built as a model
  for each step of its radius so its cells stay small ([below](#the-pulse));
- the **chains**: the Water Mage's see-through chains round a snared creature, shooting up out of the ground, snapping tight and
  fading with drops, sized by the creature ([below](#the-chains)).

Other mods use the [interfaces](#the-interface) `emtweaks:shockwave`, `emtweaks:particles`, `emtweaks:beam`, `emtweaks:ghost`,
`emtweaks:circle`, `emtweaks:swirl`, `emtweaks:pulse` and `emtweaks:chains`;
a player can try them by hand with the [console commands](#console). The example and test mod `shockwave_demo` (`mods-examples/shockwave_demo`) is a warrior's fourth
ability that plays four shockwaves and a burst, and has [commands](#the-demo-mods-commands) that use the interfaces from Lua.

## The shockwave

| Parameter | Unit | Meaning |
|---|---|---|
| `pos` | world units, 65,536 to a block | the centre; x east, y north, z up |
| `facing` | a vector of any length | the direction the ring faces (its normal); all zero means up |
| `inner_radius` | blocks | the radius of the empty circle in the middle, at birth. 0 makes a disc |
| `thickness` | blocks | the width of the ring, outer radius minus inner radius (at least 0.01) |
| `expansion` | blocks per tick | how fast both radii grow; negative shrinks the ring (it ends at radius 0) |
| `life_ticks` | ticks | how long it lives, 1 to 6000 |
| `fade_on_tick` | ticks | the tick the fade starts on; 0 fades from the first tick |
| `fade_speed` | part of the alpha per tick | 0.05 takes 20 ticks to vanish; 0 never fades (cut off at `life_ticks`) |
| `color` | RGBA, 0 to 1 | the alpha is the opacity at birth |
| `pixel_size` | blocks | the ring is drawn as square cells of this size, like the game's cubes. 0 uses the mod's `pixel_size` option (0.25); negative draws a smooth ring. Rings wider than 96 cells get larger cells |

A **tick** is 20 ms of game time, one step of the game's World. The ring at tick `t` spans the radii
`inner_radius + expansion * t` to `inner_radius + thickness + expansion * t`, and its alpha is
`alpha * max(0, 1 - fade_speed * (t - fade_on_tick))` once `t >= fade_on_tick`. It ends at `life_ticks`, when it has faded
out, or when its outer radius reaches 0. At most 256 are alive at once.

## The interface

The mod publishes `emtweaks:shockwave` (version 1). The header is `api/emtweaks.h`; declare
`emtweaks` as a dependency so that it loads first.

C or C++:

```cpp
EmShockwaveApi* sw = nullptr; uint32_t version = 0;
if (api->get_interface(EM_SHOCKWAVE_INTERFACE, EM_SHOCKWAVE_VERSION, (void**)&sw, &version) == KY_OK) {
    EmShockwaveDef d = {};
    d.size = sizeof d;
    d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;               // world units
    d.facing[2] = 1.0f;                                     // flat on the ground
    d.inner_radius = 1.0f; d.thickness = 0.5f; d.expansion = 0.25f;
    d.life_ticks = 40; d.fade_on_tick = 20; d.fade_speed = 0.05f;
    d.color[0] = 1.0f; d.color[1] = 0.6f; d.color[2] = 0.1f; d.color[3] = 0.9f;
    uint32_t id = sw->spawn(&d);                            // 0 when refused: the log says why
}
```

Lua (full trust, because the interface is a table of C functions and needs the FFI; see `mods-examples/shockwave_demo`):

```lua
local ffi = require("ffi")
pcall(ffi.cdef, [[ ...the two structs of api/emtweaks.h... ]])
local sw = ffi.cast("EmShockwaveApi*", kyubu.interface("emtweaks:shockwave", 1))
local d = ffi.new("EmShockwaveDef")
d.size = ffi.sizeof(d)
d.pos[0], d.pos[1], d.pos[2] = p.x, p.y, p.z
d.facing[2] = 1
d.inner_radius, d.thickness, d.expansion = 1, 0.5, 0.25
d.life_ticks, d.fade_on_tick, d.fade_speed = 40, 20, 0.05
d.color[0], d.color[1], d.color[2], d.color[3] = 1, 0.6, 0.1, 0.9
sw.spawn(d)
```

Call it from the game's main thread on the client side (an ability's `on_start` and `on_step` are). The interface only grows:
a later version adds members after `clear`, and `size` of the table says how many there are.

## The game's own particles

One of the game's particle effects is a record of `count` small cubes that start at a point and fly out and fall: the spray of a
hit, a bomb's puff. The game draws and moves them itself, so they look like its own. EMTweaks does not draw them: it starts them
through Kyubu's `particle_spawn` (Kyubu's `docs/game-api.md`) and keeps the table of presets.

| Field | Unit | Meaning |
|---|---|---|
| `type` | 0 to 4 | the game's particle type (cuwo's names: 0 solid, 1 bomb, 2 no spread, 3 no acceleration, 4 no gravity). The game's own code uses 1 and 2. What each looks like is for the [catalogue](#catalogue) below |
| `pos` | world units | where the effect starts |
| `accel` | blocks per second squared (a guess from cuwo; the hit effect has 0, 0, 10) | the acceleration given to the cubes |
| `color` | RGBA, 0 to 1 | the colour |
| `scale` | blocks, above 0 to 16 | the size of one cube; the game's places use 0.1 to 0.5 |
| `count` | 1 to 1000 | how many cubes; the game's places make 3 to 20 |
| `spreading` | blocks per second, 0 to 64 | how far they scatter; the game's places use 3 and 8 |

### The particle interface

`emtweaks:particles` (version 1, `api/emtweaks.h`, `EmParticleApi`). Client side, the main thread; a call returns 1 when the effect
was queued and 0 when it was refused (the log says why: a field out of its range, no world, or a Kyubu without verified entries).

| Member | Does |
|---|---|
| `spawn(def)` | starts the effect `def` (an `EmParticleDef`; set `size`) |
| `spawn_preset(name, pos, color, scale_mul)` | starts the preset `name` at `pos` (world units). A `color` (4 floats) replaces the preset's, `scale_mul` multiplies its scale (0 means 1) |
| `define_preset(name, def)` | saves a preset under `name` (a mod's prefix and a dot: `my_mod.sparkle`; 1 to 63 characters, no spaces). `def->pos` is ignored. It replaces a preset of that name. The `vanilla.*` ones are read only |
| `preset_get(name, out)` | copies a preset to `out` |
| `preset_count()`, `preset_name(i)` | list the presets |
| `spawn_ring(def)` | a [ring of particles](#a-ring-of-particles) (an `EmParticleRingDef`); returns how many effects were queued |

Presets live for the session; they are not written to disk. A mod that wants its own defines them at start-up.

The built-in presets are the constants the game's own code writes where it spawns particles (the colour and acceleration there are
built by helpers, so the built-ins take the hit effect's, white and 0, 0, 10): `vanilla.hit` (a hit with mode 0x1C: scale 0.5,
8 cubes), and `vanilla.site_60d625`, `vanilla.site_611024`, `vanilla.site_6153ca`, named after the call sites in `cube::World::update`
until the trace says what they are for. Unlike a shockwave a preset can be played by every mod, and tuned in one place.

### A ring of particles

One effect has one acceleration, so a ring is made of several effects: `points` of them are placed on a circle of `radius` blocks
round `pos`, in the plane whose normal is `facing` (all zero is up, a ring lying flat), and each is given an acceleration along its
radius, towards the centre when `time` is above 0 and away from it when it is below 0. A particle that starts at rest then covers
the radius in `|time|` seconds, as the acceleration is `2 * radius / time^2`. Give `spreading` 0 to keep the ring tidy. The type
4 (cuwo's "no gravity") keeps a ring in its plane; types with gravity fall as they go (`accel` is added to every point, so
`accel=0,0,10` cancels or doubles it).

**Found 2026-10-12 (see the game's combat page, "What a record becomes"): the game uses a record's `accel` as the particle's
starting velocity and lets every particle live 4 s, so a ring with `time` above 0 flies through its middle and on outward. It
does not gather. Until EMTweaks steers live particles itself, `skills_unleashed` does it in its `lib/fx` (`sphere`, `rule`, `steer`).**

The older note: two things are not confirmed yet and decide how it looks: the unit of the game's `accel` (a guess: blocks per second squared) and how
long the game lets a particle live, which may end the gathering before the centre. Use `emtweaks:particle_ring` to tune
`time` and `radius` until particles meet in the middle, then write the values here.

### Catalogue

What the five types and the numbers do is found by hand, with the commands below, and written here. The trace says which of the
game's places each effect comes from. Until it is filled in, treat the table of fields above as the contract and the pictures as
unknown.

| What | Result |
|---|---|
| `type` 0 to 4 with the same count, scale, spreading | not recorded yet (`emtweaks:particle_types`) |
| `accel` | not recorded yet |
| `scale` unit | not recorded yet |
| `spreading` unit | not recorded yet |
| which game event pushes which record | not recorded yet (`emtweaks:trace`) |

## The beam

A ray of light from `pos` along `dir`. It is a band about its own line, turned about that line towards the camera, so it reads as
a ray from every side but one: looking straight along it, it is seen edge on. The band is made of square cells: rows of
`pixel_size` from the start along the line (the nearest whole number of them to `length`), and in each row the cells whose middle
lies within the radius there, the one on the line always. The cell on the line has the opacity `color[3]`, the outermost cells of
the row `edge_alpha`, and the ones between go evenly from one to the other. The cells keep their places along the line as the
camera moves, and move with the beam when it is moved. A beam with a negative `pixel_size` is a smooth band, `color[3]` along its
middle and `edge_alpha` at its sides.

| Parameter | Unit | Meaning |
|---|---|---|
| `pos` | world units | where the ray starts |
| `dir` | a vector of any length | the way it goes; all zero means straight down |
| `length` | blocks, 0.01 to 256 | how long it is |
| `radius_start`, `radius_end` | blocks, 0.01 to 64 | its half-width at the start and at the far end (a ray can widen towards the ground) |
| `color` | RGBA, 0 to 1 | the alpha is the opacity along the middle |
| `edge_alpha` | 0 to 1 | the opacity at the rim |
| `pixel_size` | blocks | the size of a cell. 0 uses the mod's `pixel_size` option (0.25); negative draws a smooth band. A beam gets larger cells beyond 512 rows, 96 cells across or about 4,096 cells |
| `fade_in_ticks` | ticks | how long it takes to rise from nothing to full opacity; 0 starts at full |
| `life_ticks` | ticks | how long it lives, 1 to 6000 |
| `fade_on_tick`, `fade_speed` | ticks; part of the opacity per tick | the fade out, as the shockwave's |
| `additive` | 0 or 1 | 1 adds its light to what is behind it (a glow); 0 blends over it like the shockwave |

At tick `t` the opacities are multiplied by `min(1, t / fade_in_ticks)` and by the shockwave's fade out,
`max(0, 1 - fade_speed * (t - fade_on_tick))` once `t >= fade_on_tick`. It ends at `life_ticks` or when it has faded out; the
fade in does not end it. At most 64 are alive at once.

`emtweaks:beam` (version 1, `api/emtweaks.h`, `EmBeamDef` and `EmBeamApi`). Client side, the main thread.

| Member | Does |
|---|---|
| `spawn(def)` | starts a beam; returns its id, or 0 when it was refused (the log says why) |
| `move(id, pos, dir, length)` | gives a beam a new start (world units), way and length. NULL keeps `pos` or `dir`, a `length` below 0 keeps it; its age, fade and look are kept. Returns 1 when it was alive |
| `cancel(id)`, `count()`, `clear()` | as the shockwave's |

A ring of rays that drifts is a ring of beams moved at each step: `src/beam.hpp`'s `cone_ray` is the sum the console's cone uses.

```lua
local bm = ffi.cast("EmBeamApi*", kyubu.interface("emtweaks:beam", 1))
local d = ffi.new("EmBeamDef")
d.size = ffi.sizeof(d)
d.pos[0], d.pos[1], d.pos[2] = p.x, p.y, p.z + 8 * 65536   -- 8 blocks over the player
d.dir[2], d.length = -1, 8
d.radius_start, d.radius_end = 0.3, 0.6
d.color[0], d.color[1], d.color[2], d.color[3] = 1, 1, 1, 0.45
d.edge_alpha, d.fade_in_ticks, d.life_ticks = 0.05, 25, 400
local id = bm.spawn(d)
-- each step: bm.move(id, new_pos, new_dir, -1)
```

## The ghost

A voxel model, from the bytes of a `.cub` file (assets.md (Kyubu's `docs/assets.md`)), drawn see-through at any angle. The game draws its own
models opaque and turns them by yaw only; a ghost has an opacity and a full rotation. Only its outer faces are built, once, at the
spawn: the faces of solid voxels that border the empty space joined to the outside of the model's box, so a hollow sealed inside
it makes none. At each frame the faces turned towards the camera are drawn, so its far side does not show through its near side.
Each face is shaded by the way it faces in the world (1 looking up, 0.5 looking down, 0.65 to 0.85 for the sides), so the shape
reads without a light and the light stays above it however it turns.

| Parameter | Unit | Meaning |
|---|---|---|
| `cub`, `cub_size` | bytes | the model, copied at the spawn (the caller's bytes can go after it). At most 65,536 outer faces |
| `pos` | world units | the middle of the model's box |
| `rotation` | degrees | yaw, pitch, roll. Yaw turns about up (0 faces the model's +y north, 90 west, like a creature's yaw); pitch about the model's +x (positive lifts its +y); roll about the model's +y (positive lowers its +x). The model is turned by roll first, then pitch, then yaw |
| `voxel_size` | blocks | the size of one voxel, above 0, at most 4 |
| `color` | RGBA, 0 to 1 | multiplies each voxel's colour and the opacity; all four zero means white, opaque |
| `alpha` | 0 to 1 | the opacity now; drawn as `color[3] * alpha` |

A ghost lives until it is cancelled or cleared. At most 16 are alive at once.

`emtweaks:ghost` (version 1, `api/emtweaks.h`, `EmGhostDef` and `EmGhostApi`). Client side, the main thread.

| Member | Does |
|---|---|
| `spawn(def)` | reads the model and starts the ghost; returns its id, or 0 when it was refused (the log says why: a bad field, bytes that are not a model, 16 alive). The faces are built on a worker thread, so the call is quick and the ghost is drawn when they are done; a model of too many faces drops the ghost then, and the log says why |
| `set(id, pos, rotation, alpha)` | places it: NULL keeps `pos` or `rotation`, an `alpha` below 0 keeps it. Call it at each step for a fade or a turn. Returns 1 when it is alive |
| `cancel(id)`, `count()`, `clear()` | as the shockwave's |

```lua
local gh = ffi.cast("EmGhostApi*", kyubu.interface("emtweaks:ghost", 1))
local d = ffi.new("EmGhostDef")
d.size = ffi.sizeof(d)
d.cub, d.cub_size = white_bow, #white_bow                  -- a Lua string; keep it until spawn returns
d.pos[0], d.pos[1], d.pos[2] = x, y, z
d.rotation[0], d.rotation[1], d.rotation[2] = yaw, 0, 90
d.voxel_size, d.alpha = 0.06, 0
local id = gh.spawn(d)
-- each step of the fade: gh.set(id, nil, nil, t / 1.5)
```

## The circle

A magic circle: a ring with flames on its line and, inside it, a star and a thin inner ring, drawn see-through like a
[ghost](#the-ghost). Its two voxel models are built at the spawn from the numbers below, for the radius asked and with the voxel
size kept, so a circle twice as wide has twice the voxels round its line and the same line, flames and voxels; a ghost scaled up
would grow all three. The flames stand on the line, tallest in its middle and ragged by `seed`, their colour going from
`ring_color` at the ground to `flame_color` at the top. The star's points lie on the ring's inner edge, the first one on the
model's +y (north when it lies flat with yaw 0).

It can move by itself: the flames rise out of the ground over `rise_ticks` (the ring starts one voxel high), the star appears after
`star_delay_ticks` and grows from the centre a little past its size and back over `star_in_ticks`, the whole turns at `spin`
degrees a second about its own up and its flames swell and sink by `pulse`, and it fades in, lives and fades out. A mod that
gives it a life only spawns it.

It can be **summoned**, as the Fire Mage's Animator preview showed it: with `summon_ticks` above 0, nothing of it shows at first;
`summon_points` white-hot points, each with a long trail of sparks, grow in `summon_height` blocks above it on its ring and come down
onto it over `summon_ticks`, turning at 300 degrees a second at the top and 700 at the landing; on the ground they spin at ten times
the first speed while its flames rise, and shrink away as it forms. The points are a [swirl](#the-swirl) of sparks of the circle's
own, in its colours, drawn over the ring. The circle's own times (the rise, the star, the fades, the life) count from the landing,
so its whole life is `summon_ticks` longer, and an `end` before the landing ends it at once.

| Parameter | Unit | Meaning |
|---|---|---|
| `pos` | world units | the centre, on the ground (the bottom of the ring) |
| `rotation` | degrees | yaw, pitch, roll as a ghost's; all zero lies flat, pitch 90 stands it up |
| `radius` | blocks | from the centre to the middle of the line |
| `voxel_size` | blocks | one voxel, above 0, at most 1. The circle is at most 1024 voxels across (`2 * (radius / voxel_size + line_width / 2 + 1)` and one) |
| `line_width` | voxels | the line's width, 1 to 16; 0 means 3 |
| `flame_height` | voxels | the tallest flame, 0 to 32; 0 is a flat line one voxel high |
| `star_points`, `star_step` | | a star of 3 to 12 points (0: none), each joined to the one `star_step` further on: 5 and 2 make a pentagram, 6 and 2 two triangles, 1 a polygon. A step of 0 means 2 (1 for 3 or 4 points); at most half the points |
| `inner_radius` | blocks | a thin ring inside, drawn with the star; 0 for none |
| `ring_color`, `flame_color`, `star_color` | RGB, 0 to 1 | the line at the ground, the flames' tips, the star and the inner ring |
| `seed` | | the flames' pattern: the same fields and seed build the same circle on every client |
| `alpha` | 0 to 1 | the opacity at full; 0 means 1 |
| `rise_ticks`, `star_delay_ticks`, `star_in_ticks` | ticks | the rise of the flames; the wait before the star; its growth (0: at once) |
| `spin` | degrees a second | about its own up, counter-clockwise seen from above when positive |
| `pulse`, `pulse_hz` | 0 to 1; 0 to 10 | the part of the flames' height they swell and sink by, and how often a second |
| `fade_in_ticks`, `life_ticks`, `fade_out_ticks` | ticks | the fade in; the life, up to 360,000 (0: until it is ended); the fade over the last ticks of the life |
| `summon_ticks` | ticks | the points' way down; 0: no summon (also for a caller whose `size` ends before these fields) |
| `summon_points` | | 1 to 8; 0 means 2 |
| `summon_height`, `summon_radius` | blocks | where they appear above the centre, 0 to 64 (0 means twice the radius); the ring they turn on, 0 to 64 (0 means the circle's radius) |
| `summon_spin` | degrees a second | at the top, the way as `spin`'s, up to 900: 7/3 as fast landing, ten times on the ground. 0 means -300, clockwise seen from above |
| `summon_voxel` | blocks | the points' voxels, 0 to 1; 0 means the circle's `voxel_size` |
| `summon_tilt` | degrees | -80 to 80: the points' tails climb at this slope behind them, so the points lean down onto the circle (the swirl's `tilt_degrees`); 0 lies flat |
| `summon_vanish` | 0 or 1 | 1: the points vanish at the landing and their tails go on turning at the landing's speed, eaten from the points' end over 0.4 s, instead of spinning up on the ground while the flames rise (console `vanish=1`) |
| `summon_color` | RGB, 0 to 1 | the points' cores; all zero means `flame_color` brought near white. The rest of their colours run from `flame_color` to `ring_color` and darker |

At most 16 circles are alive at once, apart from the ghosts' 16. A circle of radius 4 at 16 voxels a block, with a line of 3,
flames of 4 and a pentagram, has about 10,000 outer faces (17,000 at radius 7); a model of more than 65,536 is refused. At 16
voxels a block the largest radius is about 7.8 blocks (the face limit); a larger circle needs larger voxels. The Fire Mage's, at voxels of 0.1 block: 5 blocks has about 8,500 faces and 10 blocks about 17,400 (the width is at most 1024 voxels, raised from 256 on 2026-10-18).

`emtweaks:circle` (version 1, `api/emtweaks.h`, `EmCircleDef` and `EmCircleApi`). Client side, the main thread.

| Member | Does |
|---|---|
| `spawn(def)` | builds the models and starts the circle; returns its id, or 0 when it was refused (the log says why: a bad field, a radius under the line's width, more than 1024 voxels across, too many faces, 16 alive) |
| `set(id, pos, rotation, alpha)` | places it: NULL keeps `pos` or `rotation`, an `alpha` below 0 keeps it; its age, spin and look are kept |
| `end(id, fade_ticks)` | fades it out over `fade_ticks` and ends it (0 ends it now); a life that ends sooner is kept |
| `cancel(id)`, `count()`, `clear()` | as the shockwave's |

```lua
local ci = ffi.cast("EmCircleApi*", kyubu.interface("emtweaks:circle", 1))
local d = ffi.new("EmCircleDef")
d.size = ffi.sizeof(d)
d.pos[0], d.pos[1], d.pos[2] = x, y, ground_z
d.radius, d.voxel_size = radius, 0.0625                -- any radius the charge gives, the same voxels
d.flame_height, d.star_points = 4, 5
d.ring_color[0], d.ring_color[1], d.ring_color[2] = 0.78, 0.1, 0.05
d.flame_color[0], d.flame_color[1], d.flame_color[2] = 1, 0.82, 0.3
d.star_color[0], d.star_color[1], d.star_color[2] = 1, 0.55, 0.1
d.rise_ticks, d.star_delay_ticks, d.star_in_ticks = 20, 20, 6
d.spin, d.pulse, d.pulse_hz = -3, 0.12, 1.5
d.life_ticks, d.fade_out_ticks = 500, 25
d.summon_ticks = 75                                     -- two points come down over 1.5 s first
local id = ci.spawn(d)
```

## The swirl

A ring of fiery points round an axis through a centre, each with a tail of sparks behind it, built as one voxel model at the spawn
and turned round the axis, drawn see-through like a [ghost](#the-ghost). Its two looks are the stand-ins of the Fire Mage's Animator
preview, made the same way:

- `EM_SWIRL_EMBERS`: points of 2 by 2 by 2 voxels, by turns yellow, orange, amber and red, riding a wave two voxels up and down round
  the ring, each with three sparks behind it (14, 24 and 33 degrees back: orange, red, dark red). Embers round raised hands; the
  preview has a second ring over the first, half its size, upside down and faster (the console's `emtweaks:swirl` makes both).
- `EM_SWIRL_SPARKS`: points of 3 by 3 by 3 voxels, white at the core, yellow on the faces and amber on the edges, each with a trail
  one voxel a step along the ring over `tail_degrees`, thicker near the point, going from yellow to dark red and breaking up towards
  its end (where, by `seed`). The points that come down onto a magic circle.

The model is built for the radius asked with the voxel size kept, so a larger ring has more voxels and a longer trail, not larger
voxels. The tails lie behind the points as the ring turns. Over `travel_ticks` its height along the axis and its spin go from their
start values to their end values, which then hold. With `grow` its fades grow it in from nothing and shrink it out (at full
opacity), as the preview's do; `scale` above 1 is a flare. With `tilt_degrees` each tail climbs along the axis as it goes back
from its point, so the points lean down as they turn, diving towards the ground (negative: the tails drop instead). A mod moves it
with `set` at each step, to the hands.

| Parameter | Unit | Meaning |
|---|---|---|
| `pos` | world units | the ring's centre; `set` moves it |
| `axis` | | the axis it turns round, any length; all zero means up. Down turns the model upside down (the turn seen from above then goes the other way for the same `spin`) |
| `style` | | `EM_SWIRL_EMBERS` (0) or `EM_SWIRL_SPARKS` (1) |
| `points` | | 1 to 16, evenly round the ring; 0 means 8 embers or 2 sparks |
| `radius` | blocks | from the axis to the points, above 0, at most 64 |
| `voxel_size` | blocks | above 0, at most 1; 0 means 0.086, the player model's own voxels (the preview's). The model is at most 256 voxels across (`2 * (radius / voxel_size + 3) + 1`) |
| `height`, `height_end` | blocks | along the axis from `pos`, -256 to 256 |
| `spin`, `spin_end` | degrees a second | -3600 to 3600, counter-clockwise seen from the axis's tip when positive; the spin goes straight from one to the other |
| `travel_ticks`, `ease` | ticks | the travel (0: the start values hold); how the height goes: `EM_SWIRL_EASE_SMOOTH`, `_LINEAR`, `_IN` (slow first), `_OUT` (fast first) |
| `ramp` | 6 RGB, 0 to 1 | the colours, hot to cold: the core, yellow, amber, orange, red, dark red; all zero means the preview's fire |
| `tail_degrees` | degrees | how far round the ring a tail reaches, 0 to 180; 0 means 33 (embers) or 75 (sparks) |
| `tilt_degrees` | degrees | -80 to 80: the tails' slope along the axis, up behind the points when positive; 0 lies flat (the preview). The model grows as many layers above and below as the tails climb, at most 256 voxels high |
| `seed` | | where a sparks trail breaks up; 0 is the preview's |
| `additive` | 0 or 1 | 1 adds its light to what is behind it, as a beam's can |
| `grow` | 0 or 1 | 1: the fades grow it in (fast, then slowing) and shrink it out (smoothly); 0: they fade its opacity |
| `alpha`, `scale` | 0 to 1; 0 to 8 | the opacity at full and the size (0 means 1 for both); `set` changes them |
| `fade_in_ticks`, `life_ticks`, `fade_out_ticks` | ticks | as the circle's |

At most 32 swirls are alive at once. A ring of 8 embers has about 350 outer faces; a ring of two sparks at a radius of 4 blocks of
16 voxels, about 1,000 (estimates).

`emtweaks:swirl` (version 1, `api/emtweaks.h`, `EmSwirlDef` and `EmSwirlApi`). Client side, the main thread.

| Member | Does |
|---|---|
| `spawn(def)` | starts the swirl; returns its id, or 0 when it was refused (the log says why: a bad field, 32 alive). The model is built on a worker thread, so the call is quick and the swirl is drawn when it is done; a build that fails (more than 256 voxels across) drops the swirl, and the log says why |
| `set(id, pos, axis, scale, alpha)` | moves it: NULL keeps `pos` or `axis`, a `scale` or an `alpha` below 0 keeps it; its age and way are kept |
| `end(id, fade_ticks)` | shrinks (or fades) it out over `fade_ticks` and ends it (0 ends it now); a life that ends sooner is kept |
| `cancel(id)`, `count()`, `clear()` | as the shockwave's |

```lua
local sw = ffi.cast("EmSwirlApi*", kyubu.interface("emtweaks:swirl", 1))
local d = ffi.new("EmSwirlDef")
d.size = ffi.sizeof(d)
d.pos[0], d.pos[1], d.pos[2] = hx, hy, hz              -- between the raised hands
d.style, d.radius, d.spin = 0, 0.69, -750              -- 8 embers on a ring of 8 voxels, clockwise
d.grow, d.fade_in_ticks = 1, 22                        -- grows in as the hands rise
local id = sw.spawn(d)
-- each step while charging: sw.set(id, hands, nil, -1, -1); the release: sw.set(id, nil, nil, 1.2, -1); the cast: sw["end"](id, 6)
```

## The pulse

The Water Mage's pulse, as its Animator preview drew it: a thin ring of cells running out over the ground from a centre, with a
crest of blue drops riding just behind it. At the spawn one voxel model is built for each step of the radius, each step at most
1.184 times the last (20 steps from 2.5 to 62 voxels for the preview's 5.33 blocks), the voxel size kept; at any moment the step
under the radius is drawn stretched in its plane up to it, so the cells stay small as the ring grows. A step's model is the ring's
band (2.4 voxels wide: white and foam on its outer edge, cyan on its line, azure inside, a white sparkle here and there) and, `lag`
behind it, drops in a band 4 voxels wide whose crest rises over the first steps and falls again, thinning. The opacity is whole to
47 % of the steps, then falls to 0.28 at the last; the pulse is gone when it reaches its radius. It is drawn see-through like a
[ghost](#the-ghost).

At tick `t` its radius is `radius_start + (radius - radius_start) * t / travel_ticks` blocks, so a mod's hitbox can grow with it, or
ask `radius(id)`.

| Parameter | Unit | Meaning |
|---|---|---|
| `pos` | world units | the centre, on the ground |
| `axis` | | the ring's normal, any length; all zero means up |
| `radius` | blocks | where the ring runs out to, above `radius_start`; the model is at most 1024 voxels across (`2 * ceil(radius / voxel_size + 2.5) + 1`; raised from 256 on 2026-10-19) |
| `radius_start` | blocks | at the spawn; 0 means 2.5 voxels |
| `voxel_size` | blocks | above 0, at most 1; 0 means 0.086, the player model's own (the preview's) |
| `travel_ticks` | ticks | to reach `radius`, up to 3000; 0 means at the preview's speed, 9.63 blocks a second (27 ticks for the preview's pulse) |
| `lag` | blocks | how far the crest of drops rides behind the ring; 0 means 5 voxels; below 0: no drops |
| `ramp` | 6 RGB, 0 to 1 | white, foam, cyan, azure, blue, deep; all zero means the preview's water |
| `alpha`, `additive` | | the opacity at full (0 means 1); 1 adds its light |
| `seed` | | where the cells sparkle and the drops fall; 0 is the preview's sparkle (its drops were random: here they come from the seed) |

At most 16 pulses are alive at once. The preview's pulse builds 20 models at the spawn.

`emtweaks:pulse` (version 1, `api/emtweaks.h`, `EmPulseDef` and `EmPulseApi`). Client side, the main thread.

| Member | Does |
|---|---|
| `spawn(def)` | starts the pulse and returns its id, or 0 when it was refused (the log says why: a bad field, more than 1024 voxels across, 16 alive). The models are built on a worker thread (about 25 ms at 11 blocks), so the call is quick: the pulse's clock runs at once and its ring appears when they are done; a build that fails (too many faces) drops the pulse and logs why |
| `radius(id)` | the ring's radius now, blocks; -1 when the pulse has ended |
| `cancel(id)`, `count()`, `clear()` | as the shockwave's |

## The chains

The Water Mage's chains round a snared creature, as its Animator preview drew them: blue see-through chains at random places round
it, each from an anchor on the ground up to a point near its middle, leaning in to it. Their links are ovals of wire lying by turns
in two planes along the chain (the face-on ones lighter, a glint on some), the foot on the ground darker. They shoot up out of the
ground, stretching up to `1 + overshoot` of their length over `snap_ticks` (fast, then slowing), ease back to their length over
`settle_ticks` (smoothly) and hold. At the end of `life_ticks` (or at `end`) they fade in eight steps over `fade_ticks`: at each step
more voxels drop out (60 % at the last), the links' opacity falls (to 0.08) and drops fall off the chains (from four places along
each, after their own delay, under a gravity of 0.0005 voxels a ms squared), splashing when they reach the ground; then the set is
gone. The whole set and its eight fade steps are built as voxel models at the spawn and drawn like a [ghost](#the-ghost). The snare
itself (the freeze, the white tint) is the calling mod's.

The shape follows the creature, in voxels of `voxel_size` (fitted to the preview's slime, radius 6 and height 8, and ogre, 9 and 34):

| Part | Rule |
|---|---|
| chains | `count`, or the radius / 1.5, 4 to 8 (4 round the slime, 6 round the ogre) |
| anchors | 1.6 radii out (10 % jitter), at angles evenly round with jitter, turned by `yaw` and the seed |
| upper ends | half a radius out, as high as 0.69 of the height but at most 1.55 radii (20 % jitter) |
| links | 1.083 radii long, 0.67 of that wide, wire 0.05 radii + 0.15 thick (0.35 to 2) |

| Parameter | Unit | Meaning |
|---|---|---|
| `pos` | world units | the creature's feet (the ground under its middle); `set` moves it |
| `target_radius`, `target_height` | blocks | half the creature's width (0 to 8) and its height (0 to 16); 0 means the preview's slime, 0.52 and 0.69 |
| `count` | | 1 to 12; 0 means by size |
| `voxel_size` | blocks | above 0, at most 1; 0 means 0.086. The set is at most 256 voxels across |
| `yaw` | degrees | turns the set about the vertical |
| `seed` | | where the chains stand and the drops fall: the same on every client for the same seed (a creature's id) |
| `ramp` | 6 RGB, 0 to 1 | glint, light links, links, the foot, drop, drop's tail; all zero means the preview's blues |
| `alpha`, `additive` | | the opacity at full, 0 means 0.75 (see-through); 1 adds its light |
| `snap_ticks`, `settle_ticks`, `overshoot` | ticks; 0 to 1 | 0 means 10 (0.2 s), 18 and 0.12; an overshoot below 0 is none |
| `life_ticks`, `fade_ticks` | ticks | to the fade's start (0: until `end`), and the fade (0 means 24, the preview's 8 steps of 60 ms) |

At most 32 sets are alive at once.

`emtweaks:chains` (version 1, `api/emtweaks.h`, `EmChainsDef` and `EmChainsApi`). Client side, the main thread.

| Member | Does |
|---|---|
| `spawn(def)` | starts the set and returns its id, or 0 when it was refused (a bad field, 32 alive). The models are built on a worker thread (a few ms for a set 8 voxels in radius, 200 ms at 35), so the call is quick: the set's clock runs at once and the chains appear when they are done; a build that fails (more than 1024 voxels across, too many faces) drops the set and logs why |
| `set(id, pos, alpha)` | moves it (NULL keeps `pos`) and changes its opacity (below 0 keeps it) |
| `end(id)` | starts the fade now, unless it has started; the set ends after it |
| `cancel(id)`, `count()`, `clear()` | as the shockwave's |

```lua
local pu = ffi.cast("EmPulseApi*", kyubu.interface("emtweaks:pulse", 1))
local ch = ffi.cast("EmChainsApi*", kyubu.interface("emtweaks:chains", 1))
local d = ffi.new("EmPulseDef")
d.size = ffi.sizeof(d)
d.pos[0], d.pos[1], d.pos[2] = fx, fy, fz              -- the caster's feet
d.radius = 5.33
local id = pu.spawn(d)
-- each step: local r = pu.radius(id); chain every enemy whose distance minus its radius is under r:
local c = ffi.new("EmChainsDef")
c.size = ffi.sizeof(c)
c.pos[0], c.pos[1], c.pos[2] = ex, ey, ez              -- the enemy's feet
c.target_radius, c.target_height, c.seed = 0.77, 2.9, enemy_id
local chain = ch.spawn(c)                              -- ch["end"](chain) when its snare ends
```

## Console

With a world loaded, in the console (the key left of 1, dev-tools.md (Kyubu's `docs/dev-tools.md`)):

| Command | Does |
|---|---|
| `emtweaks:shockwave` | an orange ring at the player's feet, flat |
| `emtweaks:shockwave wall` | a ring on its edge in front of the player, facing the way the player looks |
| `emtweaks:shockwave tilt` | a ring tilted 45 degrees |
| `emtweaks:shockwave pos=10,20,215 facing=1,0,0 inner=2 thick=1 speed=0.1 life=100 fade_on=60 fade=0.05 color=0,1,0.5,0.8` | everything by hand (`pos` in blocks; `pos=here`, `up=<blocks>`) |
| `emtweaks:shockwave pixel=0.5` | blocky rings of half-block cells; `pixel=-1` is smooth, `pixel=0.1` is fine |
| `emtweaks:shockwave clear` | ends every shockwave |
| `emtweaks:particle` | one of the game's particle effects 2 blocks ahead of the player, 1 up (bomb type, 8 cubes, hit effect values) |
| `emtweaks:particle vanilla.hit scale=1 color=1,0,0,1` | a preset, with the words after it changing its values |
| `emtweaks:particle type=3 count=30 scale=0.2 spread=5 accel=0,0,0 pos=10,20,215` | everything by hand (`pos` in blocks; `forward=<blocks>`, `up=<blocks>` move it from the player) |
| `emtweaks:particle ... save=my_mod.spray` | also keeps the values as the preset `my_mod.spray` for the session |
| `emtweaks:particle list` | every preset with its values |
| `emtweaks:particle_types` | the five types side by side, 3 blocks ahead, 1.5 apart (left to right 0 to 4), same count, scale and spreading, no acceleration. The same words as `particle` change them: run it again with `accel=0,0,10`, then `scale=0.5`, to see what each does |
| `emtweaks:particle_ring` | a ring of 24 particles, 3 blocks wide round the player's chest, that gathers to the centre in 1 s |
| `emtweaks:particle_ring out radius=4 points=32 time=1.5` | the same spreading out from the centre; `in` is the default |
| `emtweaks:particle_ring facing=forward type=1 count=2 color=1,0.8,0.2,1` | a ring that stands up and faces where the player looks; the words of `emtweaks:particle` apply to every point |
| `emtweaks:trace on` | counts every particle the game itself pushes, by the call site that pushed it |
| `emtweaks:trace dump` | the groups seen, most often first: `site 0x59570C: type 1, count 8, scale 0.50, ...: seen 14`. Effects made by a mod say `from a mod` |
| `emtweaks:trace clear`, `emtweaks:trace off` | empty the counts, stop counting |
| `emtweaks:beam` | a white ray from 8 blocks over a point 2 blocks ahead of the player down to its feet, for 8 s |
| `emtweaks:beam pos=10,20,215 dir=1,0,-1 len=6 r0=0.2 r1=1 color=1,0.9,0.5,0.6 edge=0 pixel=0.5 fade_in=50 life=200 fade_on=150 fade=0.02 add=1` | everything by hand (`pos` in blocks; `forward=`, `up=` move it from the player); `pixel=-1` is smooth |
| `emtweaks:beam cone` | six rays from a level ring 7 blocks over a point 1.5 blocks ahead, down and outward to the ground, turning slowly: the mod moves them at each frame |
| `emtweaks:beam cone n=7 ring=1.5 spread=3 spin=20 len=6` | the cone by hand: `ring` and `spread` are the radii of the top and the bottom, `spin` degrees a second, `len` the drop; the ray words above apply to every ray |
| `emtweaks:beam clear` | ends every beam |
| `emtweaks:ghost` | the game's bow (`bow.cub`, else `wood-bow1-random1.cub`) as a ghost 2 blocks ahead of the player at chest height, fading in over 1.5 s, for 8 s |
| `emtweaks:ghost white roll=90` | the same, white and turned on its side; `yaw=` counts from the way the player looks, `pitch=`, `roll=` |
| `emtweaks:ghost model=skills_unleashed-bow-of-light.cub voxel=0.05 color=1,0.9,0.6,1 alpha=0.8 fade=3 spin=30 life=20` | any model key of `data1.db` (a mod's own models too), the size of a voxel in blocks, a turn of `spin` degrees a second; `fade=0` starts at `alpha` |
| `emtweaks:ghost clear` | ends every ghost |
| `emtweaks:circle` | a circle of fire 4 blocks ahead of the player on the ground: radius 3, 16 voxels a block, flames of 4, a pentagram, rising over 0.4 s, the star 0.4 s after, turning slowly, for 8 s |
| `emtweaks:circle radius=5 flames=6 star=6/2 inner=2 color=0.1,0.3,0.9 tip=0.7,0.9,1 starcolor=0.6,0.8,1 spin=10 life=20` | everything by hand: `pos=x,y,z` (blocks) or `forward=`, `up=`; `width=`, `voxel=`, `seed=`, `alpha=`, `pulse=`, `hz=`, `yaw=`, `pitch=`, `roll=`; times in seconds: `rise=`, `delay=`, `grow=`, `fade_in=`, `life=`, `fade=`; `star=none` |
| `emtweaks:circle summon=0` | the summon: two points come down over 1.5 s by default (`summon=0` for none); `points=`, `height=`, `sradius=`, `sspin=`, `svoxel=`, `stilt=` (degrees: the points lean down onto the circle), `scolor=r,g,b` |
| `emtweaks:circle clear` | ends every circle |
| `emtweaks:swirl` | the Fire Mage's embers as the preview has them, 2.5 blocks over the player's feet and 0.55 ahead, following the player: 8 embers on a ring of 0.69 blocks turning clockwise at 750 degrees a second, and 0.43 blocks over it a ring 0.55 its size, upside down, at 1200; they grow in over 0.45 s, for 10 s |
| `emtweaks:swirl descent` | the preview's two points with their trails coming down onto a spot 4 blocks ahead in 1.5 s (2.6 blocks up, on a ring of 1.4) |
| `emtweaks:swirl descent tilt=25` | the same, the points leaning down towards the ground, their trails climbing behind them (any word takes `tilt=`) |
| `emtweaks:swirl style=sparks points=4 radius=2 spin=200 tail=120 inner=0 follow=0` | everything by hand: `pos=x,y,z` or `forward=`, `up=`, `follow=0\|1`, `inner=0\|1` (the second ring); `voxel=`, `height=`, `height_end=`, `spin_end=`, `travel=s`, `ease=smooth\|linear\|in\|out`, `seed=`, `add=0\|1`, `grow=0\|1`, `alpha=`, `scale=`, `fade_in=`, `life=`, `fade=` |
| `emtweaks:swirl clear` | ends every swirl |
| `emtweaks:pulse` | the Water Mage's pulse from the player's feet out to 5.33 blocks in 0.54 s, and the preview's slime and ogre spots ahead of the player chained as the ring reaches them (held 2 s, then their fade) |
| `emtweaks:pulse radius=8 time=1 lag=0.6 chains=0` | everything by hand: `pos=x,y,z` (blocks; no chains then unless `chains=1`), `up=`, `start=`, `voxel=`, `alpha=`, `add=0\|1`, `seed=`; `lag=-1` for no drops |
| `emtweaks:pulse clear` | ends every pulse |
| `emtweaks:chains` | chains round a spot 3 blocks ahead of the player for a creature of the preview's ogre (radius 0.77, height 2.9), held 2 s |
| `emtweaks:chains radius=0.52 height=0.69 count=5 seed=3 life=4 fade=1` | by hand: `pos=x,y,z` or `forward=`, `up=`; `voxel=`, `yaw=`, `alpha=`, `add=0\|1`, `snap=s`, `settle=s`, `over=` |
| `emtweaks:chains end` | the console's chains fade out now |
| `emtweaks:chains clear` | ends every set of chains |
| `emtweaks:status` | what the drawing has seen: shockwaves, beams, ghosts, circles and swirls alive, the camera, the hook, the frames drawn, particles started |

## Options

`kyubu/config/emtweaks.toml`, written with the defaults at the first run:

| Option | Default | Meaning |
|---|---|---|
| `debug` | `false` | log what the drawing sees (the camera, the device, where each ring lands on the screen) and mark, in screen space, where the first ring should be: small squares, white at its centre, red east, green west, blue north and yellow south of it on its outer edge. They sit on the ring when the ring is where it should be |
| `pixel_size` | `0.25` | default cell size, in blocks, of the pixelated ring; 0 makes rings smooth |
| `lift_blocks` | `0.03` | how far a ring stands off its plane towards the camera, so that a ring on the ground does not flicker |
| `depth_bias` | `-0.00005` | depth bias added to the rings; another way to keep one from flickering against a surface |

## How it is drawn, and its limits

- The game draws the world with its own shaders, then clears the depth buffer and draws the interface. The mod hooks the
  device's `Clear` and draws the rings just before that depth clear, so they are hidden by the world and the interface is over
  them. It reads the camera from the matrices the game gives its shader (`cube::CubeShader::setMatrices`) and draws with the
  fixed-function pipeline, so it carries no shader. It saves the device's state in a state block first and applies it again after.
- Beams, ghosts, circles and swirls are drawn the same way, after the rings: ghosts, circles (each with its summon over it),
  swirls, then beams. Nothing writes the depth buffer, so see-through effects behind one another are blended in the order they are
  drawn, and a ghost does not hide a beam behind it.
- It is a drawing on the client that makes it. Another player does not see your shockwave, and a client joined to a server draws
  the ones its own mods make. For one both see, the mods send a message on a channel and each side calls `spawn`.
- It needs the build the mapping knows (`cube-0x51D2CE9C`). Without the camera hook the mod logs a warning and draws nothing.
- Shockwaves are drawn in the world only. In a menu or a loading screen the list may be non-empty and nothing is drawn. Ghosts
  have no life of their own: a mod that leaves the world cancels its own (and its circles and swirls of no life).

## The demo mod's commands

`shockwave_demo` (a Lua mod of full trust, depending on `emtweaks`) has console commands that make effects through the two
interfaces, to try them without the ability:

| Command | Does |
|---|---|
| `shockwave_demo:nova [rings]` | rings of different speeds start together on the ground; the fast ones leave the slow ones behind |
| `shockwave_demo:pulse [rings]` | one ground ring every 0.25 s from where the player is then |
| `shockwave_demo:gyro` | three rings at right angles round the player's chest (red faces east, green north, blue up) |
| `shockwave_demo:tower [rings]` | a funnel of flat rings, one above the other |
| `shockwave_demo:burst [type]` | the game's particles of one type, or all five in a row |
| `shockwave_demo:combo` | a ground ring and a ring ahead, each with a `vanilla.hit` effect |
| `shockwave_demo:implode [seconds]` | particles gather from a ring while a ring shrinks, then a shockwave leaves: a charge-up |
| `shockwave_demo:halo [type]` | a standing ring of particles that spreads out in front of the player |
| `shockwave_demo:clear` | ends every shockwave |

## Getting it

Players install it in the game: choose **Mods** on the title menu (ModManager, which comes with Kyubu) and pick it
from the catalog.

## Building

This repository builds against a checkout of the Kyubu repository, with the toolchain Kyubu's
`docs/building.md` describes (MinGW-w64 i686 or MSVC Win32):

```bash
cmake -S <kyubu checkout> -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKYUBU_MODS=<this folder>
cmake --build build --target emtweaks
```

The staged mod is in `build/gameplay-mods/emtweaks/`, ready to copy into the game's `mods/`.

With `-DKYUBU_BUILD_TESTS=ON` the target `emtweaks_tests` builds its unit tests (`ctest --test-dir build -R emtweaks`).

## Licence

MIT, in [LICENSE](LICENSE).
