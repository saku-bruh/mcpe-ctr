<p align="center">
  <img src="handheld/project/ctr/3ds/banner.png" alt="Minecraft PE for Nintendo 3DS Banner">
</p>

<p align="center">
  <img width="400" height="240" alt="2026-06-12_18-45-03 218_top" src="https://github.com/user-attachments/assets/417def12-1372-4c5f-847f-c4c033206abb" />
  <img width="400" height="240" alt="2026-06-12_18-44-10 285_top" src="https://github.com/user-attachments/assets/4a00bcea-c670-4eef-a5dc-23221ba164d4" />
</p>

<p align="center">
  <img src="docs/images/screenshot-1.png" width="480" height="640" alt="Screenshot 3">
</p>

# Minecraft PE for the (Old & New) Nintendo 3DS!

A source port of Minecraft Pocket Edition v0.6.1 targeting the Nintendo 3DS, using [NovaGL](https://github.com/efimandreev0/NovaGL) (OpenGL ES 1.1 translator) and a custom [SDL fork](https://github.com/efimandreev0/SDL-N3DS_NovaGL) optimized for 3DS via NovaGL.

[![Build 3DS MCPE](../../actions/workflows/build.yml/badge.svg)](../../actions/workflows/build.yml)

## What's new in v0.6.1.1

- **Render distance fixed**: Far and Normal no longer leave holes in the seafloor and cliff sides. The 3DS no longer uses the Far Terrain Preview option, and mobs and chests now draw out to your render distance.
- **Render distance order**: the option now steps Tiny, Short, Normal, Far.
- **Creative flight in water**: double-tap jump toggles flight in water, and flying rises out of water normally.
- **Swimming**: only holding jump (or pushing forward with Auto Jump on) swims up; sideways and back sink.

## What's new in v0.6.1

- **Runs on Old 3DS / 2DS hardware**, with a locked 30 FPS target on Old models (New 3DS keeps 60).
- **Second CPU core** builds chunk meshes in the background (capped at 30% of core 1, the stable limit on Old 3DS).
- **Faster, safer saving**: quit-save writes edited chunks and their neighbours, region-file failures can no longer corrupt worlds, and world ticking pauses while saving.
- **Big chunk and rendering speedups**: cheaper chunk rebuilds, budgeted visibility updates, distance-staggered animal ticking and smoothed mob spawning.
- **Redesigned bottom-screen UI**: crafting and furnace screens built for the 3DS, crisp outlined item counts, minimap and coordinates box.
- **Three control schemes**, including XYBA layouts with jump on the touch screen or on SELECT.
- **Stability**: fixes for HOME menu, sleep and exit hangs and crashes, plus bounded GPU and IO shutdown.

## Installation

1. Download the `.cia` file from the latest release (or from the latest CI run).
2. Install it using your preferred CIA installer.
3. Copy the `minecraftpe` folder from the `minecraftpe.rar` to: `sdmc:/3ds/`
4. Launch Minecraft PE from your Home Menu.

## Building via CI / GitHub Actions

Pushing to the `0.6.1` branch (or triggering manually) will run the full build via GitHub Actions. A compiled `.cia` artifact is uploaded automatically.

You can also grab the latest release from the **Releases** tab. Once a major version is released that requires updated assets, it will be published there with the matching assets included.

## Local Building

### Dependencies

Make sure you have the latest [devkitPro](https://devkitpro.org/) toolchain installed (devkitARM).

The following libraries are cloned and built automatically by the CI workflow, but for local builds you need to set them up manually:

| Dependency | Source | Description |
|---|---|---|
| **NovaGL** | [efimandreev0/NovaGL](https://github.com/efimandreev0/NovaGL) | OpenGL ES 1.1 translator for Nintendo 3DS |
| **SDL-N3DS_NovaGL** | [efimandreev0/SDL-N3DS_NovaGL](https://github.com/efimandreev0/SDL-N3DS_NovaGL) | Custom SDL2 fork for 3DS with NovaGL rendering backend |

### Starting the local building process

```bash
# 1. Clone and build SDL-N3DS_NovaGL
git clone https://github.com/efimandreev0/SDL-N3DS_NovaGL.git handheld/lib/SDL-N3DS_NovaGL
mkdir -p handheld/lib/SDL-N3DS_NovaGL/build && cd handheld/lib/SDL-N3DS_NovaGL/build
cmake -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/3DS.cmake -DCMAKE_BUILD_TYPE=Release ..
make -j$(nproc)
find . -name "*.a" -exec cp {} ../../ \;
cd ../../../..

# 2. Clone and build NovaGL (pinned: upstream main references gas.c/mem.c/pvrtc.c/
#    NovaGL_shader_cube.pica which were never committed, so create the minimal
#    stubs from .github/workflows/build.yml first -- or copy them from there.
#    Older NovaGL pins mis-render bottom-screen scissored panes, so use this pin.
git clone --recursive https://github.com/efimandreev0/NovaGL.git handheld/lib/NovaGL
git -C handheld/lib/NovaGL checkout eff4fb353df80fa55cac2a4f14483a42b4837ec7
# (create src/mem.c, src/pvrtc.c, src/gas.c stubs + copy NovaGL_shader_basic.pica
#  to NovaGL_shader_cube.pica exactly as in .github/workflows/build.yml)
mkdir -p handheld/lib/NovaGL/build && cd handheld/lib/NovaGL/build
cmake -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/3DS.cmake -DCMAKE_BUILD_TYPE=Release -DNOVAGL_SPLASHSCREEN=OFF ..
make NovaGL -j$(nproc)
find . -name "*.a" -exec cp {} ../../ \;
cd ../../../..

# 3. Build MCPE
cmake -DPUBLISH=on -B build -S handheld/project/ctr
cd build
make -j$(nproc)
```

If you want to build the demo, add the `-DDEMO=on` flag to the cmake line. (However this hasn't been tested yet)

## Credits
- **Olebeck** — graphics, sound, networking
- **Li** — controls, refining options, menuing
- **Koutsie** — original options menu concept
- **PVR_PSP2 developers** (GrapheneCt) — Vita graphics backend
- **Silica** — PSV port
- **efimandreev0** — NX / 3DS port, [NovaGL](https://github.com/efimandreev0/NovaGL), [SDL-N3DS_NovaGL](https://github.com/efimandreev0/SDL-N3DS_NovaGL)

## Other Information
- After the `.cia` is installed you need to transfer the minecraftpe folder to `sdmc:/3ds/`.
- Due to the 3DS having limited IO speeds, world generation can take a while the first time.
- Save data (worlds, options, etc.) is stored in `sdmc:/3ds/minecraftpe/`.
