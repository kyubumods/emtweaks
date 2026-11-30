# EMTweaks

Adds effects other mods depend on. It changes nothing by itself: install it when a mod asks for it.

## Features

| Effect | What you see | Try it in the console |
|---|---|---|
| Shockwave | A flat ring that spreads and fades, on the ground or at any angle | `emtweaks:shockwave` |
| Particles | The game's own little cubes, as a spray, a puff or a ring | `emtweaks:particle`, `emtweaks:particle_ring` |
| Beam | A see-through ray of light | `emtweaks:beam` |
| Ghost | A see-through copy of a game model | `emtweaks:ghost` |
| Magic circle | A ring of fire with a star in it, on the ground | `emtweaks:circle` |
| Swirl | Glowing points with trails, turning round a spot | `emtweaks:swirl` |
| Pulse | A ring of water running out over the ground | `emtweaks:pulse` |
| Flakes | Small solid pieces that fly off, tumble and fall | `emtweaks:flakes` |
| Chains | See-through chains that shoot up around a creature | `emtweaks:chains` |
| Metal | The game's metal shimmer on blocks you choose | `emtweaks:metal add x y z` |

Add `clear` after a command to remove that effect (not for particles). You see only the effects your own game makes.

## Options

| Option | Default | What it does |
|---|---|---|
| `pixel_size` | `0.25` | Size of the little squares of shockwaves and beams; `0` draws them smooth |
| `lift_blocks` | `0.03` | Raises ground effects a little so they do not flicker |
| `depth_bias` | `-0.00005` | Draws effects a touch closer to you, against flicker (below 0) |
| `debug` | `false` | Shows extra marks on screen and writes notes to the log |

Set them in the console with `config emtweaks <option> <value>`, then restart the game.

## Multiplayer

Client-Only

## Requirements

- [Kyubu](https://github.com/kyubumods/kyubu) 1.1.0 or newer

## Getting it

Players install it in the game: choose **Mods** on the title menu (ModManager, which the Kyubu installer adds)
and pick it from the catalog.

## Building

This repository builds against a checkout of the Kyubu repository, with the toolchain Kyubu's
`docs/building.md` describes (MinGW-w64 i686 or MSVC Win32):

```bash
cmake -S <kyubu checkout> -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKYUBU_MODS=<this folder>
cmake --build build --target emtweaks
```

The built mod is in `build/gameplay-mods/emtweaks/`, ready to copy into the game's `mods/`.

With `-DKYUBU_BUILD_TESTS=ON` the target `emtweaks_tests` builds its unit tests (`ctest --test-dir build -R emtweaks`).

## Licence

MIT, in [LICENSE](LICENSE).
