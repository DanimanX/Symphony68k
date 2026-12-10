# Ports: handhelds, ARM64, renderer choice

Status in 0.0.1: the SDL3 build and the SDL2 compatibility build are in place and compile; the PortMaster package script
exists; **none of it has been run on handheld hardware for this game yet** (no ROM was available where 0.0.1 was built).

## How video reaches the screen

The F3 video core (`f3video`, MAME-derived) rasterises on the **CPU** into an RGBA frame; the host uploads it as one
streaming texture and draws a single quad through SDL's renderer. The GPU only has to blit and scale, so any renderer
driver works: `vulkan`, `opengles2`, `opengl`, `gpu` (SDL_GPU) or `software`. On a Mali/PowerVR device the CPU
rasteriser is the cost centre, not the GPU: keep `render_scale=1` (and HD xBR off) on weak cores.

## Choosing the backend

```sh
bubblesymphony --list-renderers            # video driver + compiled-in render drivers
bubblesymphony --renderer vulkan,software  # preference list, first that initialises wins
BS_RENDERER=opengles2 bubblesymphony       # same via environment
renderer=opengles2,vulkan                  # same in settings.ini (default: auto)
```

`--handheld` switches to the handheld profile: fullscreen, and `opengles2,vulkan,software` as the driver order.

## SDL2 build

Firmwares whose SDL3 has no usable video driver (Mali + KMSDRM, old kernels, old glibc) can use the system SDL2:

```sh
cmake -S . -B build-sdl2 -G Ninja -DCMAKE_BUILD_TYPE=Release -DBS_SDL2=ON -DBS_STATIC_CXX=ON
```

`src/host/sdl_compat.h` maps the SDL3 calls the host uses onto SDL2 (>= 2.0.12; `SDL_RenderSetVSync` from 2.0.18 is
resolved at run time and vsync is set at creation when it is missing), including an 8 × 8 bitmap font for the menu and a
rate-adjustable audio queue.

## Packaging

```sh
tools/package_portmaster.sh build/bubblesymphony aarch64   # folder + zip, no ROM inside
```

The package ships the binary, `assets/bezel-*.bmp`, a launcher that `cd`s into the port folder (so the art and
`settings.ini` resolve), `gamecontrollerdb.txt` and the gptk mapping. The user adds `bublbob2.zip` next to the binary.
`tools/build_handheld_legacy.sh` builds inside an `ubuntu:18.04` container (old glibc) for firmwares that need it.
