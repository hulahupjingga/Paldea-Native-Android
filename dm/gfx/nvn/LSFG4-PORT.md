# LSFG 4.0 in Paldea Native

Paldea's LSFG 4.0 path is an in-process Vulkan compute backend. It borrows the current
Paldea `VkDevice`, physical device, command buffer, and presentation compositor;
it does not create an Android capture session, Vulkan instance, or separate Vulkan device.

## Import and selection

One `Lossless.dll` import extracts both shader sets:

- LSFG 3.1: the existing 25 shaders in `files/lsfg/*.spv`.
- LSFG 4.0: resources 401–432 in `files/lsfg/lsfg40/*.spv`.

The importer converts the LSFG 4.0 DXBC resources to SPIR-V, normalizes descriptor
bindings, and applies the mobile workgroup adjustment to the shaders that require it.
The settings menu exposes LSFG 4.0 only when the complete 32-shader cache is present.
Select **Lossless Scaling 4.0** under Frame generation (or set
`DM_FRAMEGEN=lsfg4` in `env.txt`). **Lossless Scaling 3.1** remains a separate choice.

## Vulkan execution

`lsfg4_graph.cpp` builds the two-slot, 32-shader pass graph.
`lsfg4_vk.cpp` creates the compute pipelines, descriptor sets, history and transient
images on Paldea's existing device, records analysis/generation dispatches into the
current command buffer, and returns each generated image to `present_compose`.
A full memory dependency is recorded before reusing history/transient/output images
across frames. The graph's generated output images are shared across multiplier
settings (three images total).

The path currently accepts SDR RGBA8/BGRA8 (UNORM or sRGB) and RGBA16F frame inputs.
Other formats, missing shader resources, and unsupported storage/linear-filter image
formats cause a clean fallback rather than running a partially compatible pipeline.

## Validation

The branch CI compiles the importer, graph, Vulkan executor, and the full Android
native library for the Pokémon Scarlet profile. Host graph tests cover resolutions,
flow scales, image formats, dependency ordering, shader descriptor layouts, mobile
workgroup policy, and invalid inputs. A physical Android GPU run is still required
to validate driver-specific pipeline creation, frame pacing, image formats, and
visual quality.
