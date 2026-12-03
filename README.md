# AI-Fun

C++17 project built with [Premake](https://premake.github.io/). The executable opens a blank GLFW window and
initialises a Vulkan instance when a Vulkan loader is available.

## Layout
- `app/` – the executable: a Vulkan window that shows a live path-traced image with an ImGui control panel and a scene editor (spheres, materials, save/load `scene.json`)
- `modules/<name>/include` (`.h`) and `modules/<name>/src` (`.cpp`), each with a `premake5.lua`
  - `raytracer` – CPU path tracer (binned-SAH BVH with front-to-back traversal, adaptive per-pixel sampling, render stats, free-fly camera with bookmarks, spheres/triangles, diffuse/metal/glass/emissive, thin-lens camera,
    progressive multi-threaded renderer, next-event estimation with MIS for sphere/triangle lights, variance-guided à-trous denoiser for the
    displayed frame, preset scenes: showcase / Cornell box / glass gallery, Wavefront OBJ and glTF 2.0 (.gltf/.glb) loaders, JSON scene save/load (`--save`/`--load`, strictly validated), Reinhard/ACES tone mapping, exposure and bloom, procedural and image textures, sun + importance-sampled HDRI environment lighting, homogeneous fog with Henyey-Greenstein scattering). No GPU or window needed.
  - `glfw` – window wrapper around GLFW
  - `vulkan` – Vulkan backend (instance/device/swapchain/frame loop, texture upload; loaded with volk) and an experimental headless compute path tracer (`GpuTracer`, `rtcli --gpu`; GLSL in `modules/vulkan/shaders`, regenerate SPIR-V with `tools/compile_shaders.sh`)
  - `ui` – Dear ImGui on top of GLFW + the Vulkan backend
  - `audio` – miniaudio engine wrapper (volume, test tone, file playback, synthesised "render finished" chime); degrades to a no-op without a device
- `tools/rtbench` – micro benchmarks (BVH build, rays/s, samples/s per preset); `--quick` for CI
- `tools/rtcli` – headless renderer that writes a PPM: `rtcli [--denoise] [--adaptive THRESHOLD] [--no-nee] [--scene showcase|cornell|glass] [--tonemap clamp|reinhard|aces] [--bloom N] [--sun ELEV_DEG] [--fog DENSITY] [--fog-g G] [--hdr map.hdr] [--obj model.obj] [--gltf model.gltf|.glb] [--load scene.json] [--save scene.json] [width height samples out.ppm]`
- `tests/` – doctest unit tests (math, BVH vs brute force, renderer determinism, audio/Vulkan failure paths)
- `vendor/` – submodules: GLFW, Vulkan-Headers, volk, Dear ImGui, miniaudio, doctest

Further reading: [architecture](docs/architecture.md), [scene file format](docs/scene-format.md).

Adding a module: create `modules/<name>/{include,src,premake5.lua}`; it is picked up automatically.
Link it from `app`/`tests` in the top-level `premake5.lua`.

## Build
```
git clone --recursive <repo>
premake5 gmake2   # or vs2022 / xcode4
make -C build config=release
```
Run the tests (no GPU/audio device required): `./bin/Release-*/tests`

Linux needs `libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev`.

## CI
- `format.yml` – clang-format check
- `build.yml` – Linux / macOS / Windows builds + unit tests + rtcli smoke render + informational `rtbench --quick` in the job summary
- `release.yml` – push to `dev` or `dev/**` publishes a GitHub release with binaries and a `SHA256SUMS.txt` (verify with `sha256sum -c SHA256SUMS.txt`), then runs the Linux build
  under Xvfb with software Vulkan (lavapipe), records it with ffmpeg and attaches `demo.mp4`/`demo.gif` to the release

The app takes `--demo` (bakes a smooth, fully converged camera sweep, then plays it back in real time), `--demo-samples/-fps/-duration/-sweep/-pingpong`, `--size WxH` and `--seconds N`.
