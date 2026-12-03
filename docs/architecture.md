# Architecture

```
app/            window + UI loop (GLFW, Vulkan, ImGui) around the path tracer
modules/raytracer   CPU path tracer (no GPU or window needed)
modules/glfw        window wrapper
modules/vulkan      Vulkan backend (instance, swapchain, texture upload)
modules/ui          Dear ImGui layer
modules/audio       miniaudio wrapper (tone, file playback, chime)
tools/rtcli         headless renderer
tools/rtbench       micro benchmarks
tests/              doctest unit tests + golden images (tests/golden)
```

## Rendering pipeline (`modules/raytracer`)
1. **Scene** (`scene.h`): spheres, triangles, materials, textures, sun, HDRI. `build()` constructs a
   binned-SAH BVH and collects emissive primitives for light sampling.
2. **Renderer** (`renderer.h`): progressive, multi-threaded. One `step()` adds one sample per pixel.
   Each pixel's RNG is seeded from its own sample number, so output does **not** depend on thread count.
   - Next-event estimation with multiple importance sampling (power heuristic) for sphere/triangle
     lights, the sun, and an importance-sampled HDRI. Keep NEE on: plain path tracing of small lights is
     rare-event sampling and makes the noise estimate unreliable.
   - Optional adaptive sampling retires pixels whose neighbourhood has converged.
3. **Display path only**: variance-guided à-trous denoiser, then exposure, tone mapping
   (clamp/Reinhard/ACES) and bloom. The accumulated radiance buffer is never modified by these.
4. **Importers**: Wavefront OBJ (`obj.h`) and glTF 2.0 .gltf/.glb (`gltf.h`: node hierarchy, triangle primitives,
   base colour/metallic/roughness/emissive factors; textures are ignored). Both validate their input.
5. **Camera** (`camera_rig.h`): orbit and free-fly rigs, bookmarks persisted to `bookmarks.txt`.

## Threading model
The render thread owns the accumulation buffer. Scenes are immutable once handed to the renderer; the
scene editor edits a private copy, rebuilds it and swaps the `shared_ptr` in, which restarts accumulation.

## Testing
`tests/` runs without a GPU or audio device. Golden images compare small renders of each preset against
committed references with a tolerance (see `tests/test_golden.cpp` for how to regenerate them).

## GPU path tracer (experimental)
`vkbackend::GpuTracer` (`modules/vulkan`) runs a compute-shader path tracer on any Vulkan device, headless.
It uploads the CPU scene's BVH, triangles, spheres and materials as storage buffers and accumulates
radiance per pixel. It supports the same four materials, thin-lens camera and gradient sky, but **not**
next-event estimation, textures, sun/HDRI or fog, so compare it with `rtcli --no-nee`. The shader
(`shaders/pathtrace.comp`) is compiled to SPIR-V by `tools/compile_shaders.sh` and the generated
`pathtrace_spv.h` is committed, so builds need no shader compiler. Tests skip themselves when no Vulkan
compute device exists; with one (e.g. Mesa lavapipe) they check the output against the CPU renderer.
