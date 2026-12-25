# Kanso on the arcade engine

Fork files for the arcade engine. The v3 motion pack is not changed; the strips are built from its frames.

## Install

Copy into a fork of the engine, keeping the folders:

- `Game/Kanso.ailang`: the actor (states, gestures, timing, drawing)
- `Game/KansoSheet.ailang`: generated clip table and strip list
- `kanso_app.ailang`: fork of `arcade_app.ailang`
- `assets/kanso/`: 259 strips, 8 cells each, same layout as `assets/gyre/*-strip.svg`

Build with `ailang.x kanso_app.ailang kanso_app.x`. Run it through a copy of `run_arcade.sh` that starts `kanso_app.x`.

Demo controls: left/right change state, fire plays the next gesture. The cabinet, pause menu and games are compiled in but not run.

## Use it from other code

    Kanso_Init(4, Ipc_NowMs())        // 4 = 120 px tall; pixels per 10 art units
    Kanso_Place(400, 450)             // feet, in screen pixels
    Kanso_Go(KState.THINK)            // hold a state; transitions are automatic
    Kanso_Shot(KClip.WAVE)            // one gesture, then back to the held state
    Kanso_Tick(Ipc_NowMs())           // once per frame
    Kanso_Draw()                      // after the background

`Kanso_Go` waits for a frame where the change will not show. The longest waits are about 2.5 s from `speak`, 2.1 s from `sleep` and 1.8 s from `stand`. `Kanso_GoNow` leaves at once, with a small jump.

Playback follows the clock at 30 fps, so slow frames do not slow the character.

## Memory

All 259 strips take 106 MB at 120 px (32-bit pixels). `Kanso_BakeStep` loads them all at start. Skip it and strips load on first use instead: less memory, possible hitches.

Gyre stops making sheets at `Sheet.n` 2000. Kanso adds 259 to that count.

## If a strip does not load

The largest strip is about 310 KB and holds about 1,500 paths. If the SVG loader has a smaller limit, rebuild with fewer cells:

    python3 tools/build_strips.py <v3 pack folder> . 4

This rewrites the strips and `KansoSheet.ailang` together. Delete the old `assets/kanso` files first.

The strips use absolute `M L Z` paths, one `ellipse` per cell for the ground shadow, solid fills, round joins and `fill-opacity`. They have no groups and no transforms.

## Tested, and not tested

The AILang source was run in a small interpreter with stand-ins for the engine calls: all frames match v3, all 81 state routes arrive, and a long random run stayed valid. It has **not** been compiled with `ailang.x` or drawn by the real `Gfx_Sheet` and `Blit_Cell`.

The mouth is the flat line baked into the v3 frames. It does not move yet.
