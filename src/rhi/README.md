# RHI

`src/rhi/` is the render hardware interface: a thin, header-only abstraction over one graphics API at a time.
`RhiDevice`, `RhiCommandBuffer` and `RhiSwapchain` are abstract classes; each backend lives in a sibling folder
(`vulkan/`, later `d3d12/`, `metal/`) and is the only code that includes that API's headers. The build links exactly
one backend per platform.

![Every RHI example's last frame: one program per feature, each checking its own pixels](../../screenshots/rhi_hero.png)

This file states the principles the interface is built on, how the interface is organised, how the Vulkan backend
implements it, and what an integrator (an engine, an app, a test harness) is expected to provide. Read it before adding
to the interface or writing code on top of it.

## Layout

| File | Contents |
|---|---|
| `rhitypes.h` | Enums, flag types, descs, the opaque resource classes, barrier and submit structs, `RhiCommandStats`, `RhiDeviceLimits` |
| `rhidevice.h` | `RhiDevice`: creates and destroys everything, descriptor updates, submission, presentation, mapping, queries, limits |
| `rhicommandbuffer.h` | `RhiCommandBuffer`: recording (rendering, barriers, copies, draws, indirect draws, dispatch, timestamps, GPU zones, labels) |
| `rhiswapchain.h` | `RhiSwapchain`: acquire, image access, recreate, vsync; `RhiOffscreenSwapchain`, one with no window, and its `resize` |
| `rhiwindow.h` | `RhiWindow`: the contract with whoever owns the window |
| `vulkan/` | The Vulkan backend: `RhiDeviceVulkan`, `RhiCommandBufferVulkan`, `RhiSwapchainVulkan`, `RhiSwapchainOffscreenVulkan`, resource structs in `rhiresourcesvulkan.h` |
| `examples/` | One program per feature plus `common/` (window glue, upload, readback, shader compile, PNG, the `RhiExample` base) |

The interface is header-only. Only the backend folder has `.cpp` files and includes the graphics API's headers.

## Principles

### The RHI executes; the engine schedules

The RHI does what it is told, when it is told, and nothing more. It never waits, batches, defers or caches on the
caller's behalf. Every operation maps to a small number of backend calls with no hidden synchronization.

Concretely:

- `destroyX()` destroys now. If a frame in flight still references the resource, that is the caller's bug. The engine
  knows its frame pacing; the RHI does not. ngen keeps a `DeletionQueue` in `src/renderer/` that tags each pending
  destroy with a frame number and drains it once that frame's fence has signaled.
- Uploads are commands. `RhiCommandBuffer::copyBuffer` (one region, or `copyBufferRegions` for many between the same two buffers: one
  call, which the Vulkan backend records as a command per 1,024 regions, since the validation layer's checks of one command's regions take
  minutes at the hundreds of thousands a streamed tile's instance upload has) and `copyBufferToTexture` record into a command buffer the
  caller owns. Staging buffers, layout barriers, submission and the fence wait are the caller's. `RhiTextureDesc` has
  no `initialData`; `RhiDevice` has no `copyBuffer`. ngen's `GpuUploader` in `src/renderer/` shows the expected shape:
  one command buffer, N copies, one submit, one fence wait, then free staging.
- `waitIdle()` exists for shutdown and swapchain recreation. It is not a synchronization primitive for normal frames.
- No frame concept. The RHI does not know what a frame is; fences and semaphores are the only sync objects, and the
  engine decides how many are in flight.

Why: hidden waits were the first thing removed from this interface. `copyBuffer` used to `vkQueueWaitIdle` per call,
so uploading a scene stalled the GPU once per buffer. Making the cost visible at the call site keeps it honest.

### No window layer in the RHI

Nothing under `src/rhi/` includes SDL, GLFW, xlib, wayland or win32. A backend knows its graphics API and nothing
else. Whoever owns the window fills in `RhiWindow` (`rhiwindow.h`): the instance extensions the window layer needs and
a `createSurface` callback that receives and returns backend-native handles as opaque pointers. The header documents
what each backend expects. ngen-view's SDL glue is a static function in `src/apps/view.cpp` (`makeRhiWindowSdl`); the
examples have their own (`src/rhi/examples/common/windowsdl.h`).

Swapchain size is passed in (`createSwapchain(extent)`, `recreate(extent)`). The backend never asks the window.

A device can have no window: an `RhiWindow` without `createSurface` makes a device with no surface, which can't make a window's swapchain.
`createOffscreenSwapchain(extent)` makes one with no window instead: three images the device owns, which a program reads back after the frame.
ngen-view renders headless this way (`--headless`, `src/view/README.md`), with no SDL video driver. Its acquire waits only for the image's last frame; `resize(extent)`, from any thread, makes the
next acquire out of date, so the renderer recreates it at the new size as it would a window's.

### The application chooses the backend

There is no factory. The application constructs the concrete type (`RhiDeviceVulkan`) and hands `RhiDevice*` to the
engine. Everything below `main.cpp` sees only the interface. Renderer code must not include anything from a backend
folder.

### No engine or app concepts

ImGui, scenes, materials, frame graphs, editor UI: none of it belongs here. The RHI vocabulary is buffers, textures,
samplers, shaders, pipelines, descriptor sets, command buffers, fences, semaphores, swapchains. If a type needs a name
from a higher layer to make sense, it is in the wrong folder. `ImGuiBackend` lives in `src/renderer/` for this reason.

### Bytecode in, no file IO

`createShaderModule` takes `RhiShaderDesc`: stage, a span of compiled bytecode in the backend's native format
(SPIR-V for Vulkan), entry point. Loading files and cross-compiling shader languages happen outside. ngen's
`PipelineRegistry` (`src/renderer/pipelineregistry.cpp`) creates modules from packed shaders streamed from the asset server.

### Errors are classes, not codes

Fallible calls return `std::expected<T, RhiError>`. `RhiError` names the class the caller can branch on: `Failed`,
`OutOfDate`, `Suboptimal`, `DeviceLost`. The backend reports the native code as a message before returning; the caller
never sees a `VkResult`.

### Messages go to the integrator

Everything the backend has to say — what it set up (API version, instance extensions, the GPU and its driver, the
optional features it found, swapchain size), validation
messages and native errors — goes to `RhiDeviceOptions::onMessage`, a `RhiMessageHandler` taking a `RhiMessageSeverity`
(`Info`, `Warning`, `Error`) and the text. The device passes it on to the swapchains it creates. Without a handler info
prints on stdout and the rest on stderr, which is what the examples use; ngen-view puts them into its log. The RHI
depends on no logging or log library and prints nothing on its own.

### Descs with defaults, flags with types

Every `*Desc` struct is designable with designated initializers and has defaults for optional fields. Flag enums opt in
to `RhiFlags<E>` via `RhiFlagEnum<E>`; `A | B` yields `RhiFlags<E>` and `.has(E)` tests a bit. The old bool-returning
`operator&` was removed because `usage & (A | B)` silently meant "any of".

## The interface

### Object model

`RhiDevice` is the factory and owner of everything: `createX` returns a pointer to an opaque class (`RhiBuffer`,
`RhiTexture`, `RhiSampler`, `RhiShaderModule`, `RhiPipeline`, `RhiDescriptorSetLayout`, `RhiDescriptorPool`,
`RhiDescriptorSet`, `RhiQueryPool`, `RhiSemaphore`, `RhiFence`, `RhiCommandBuffer`, `RhiSwapchain`), and a matching
`destroyX` frees it immediately. The classes carry no methods; the backend downcasts them to its own structs. Creation
takes a `*Desc` with defaults; failures return `nullptr` (resources) or `std::expected` (`init`, `recreate`, acquire,
present) after logging the native error.

### Resources

- **Buffers.** `RhiBufferDesc { size, usage, memory }`. Usage flags: `TransferSrc`, `TransferDst`, `Vertex`, `Index`, `Uniform`, `Storage`,
  `Indirect`. Memory is `GpuOnly` (device-local, filled by copies), `CpuToGpu` (host-visible and coherent, for the CPU to write: uploads; usually
  write-combined, so reading it is slow) or `GpuToCpu` (host-visible, coherent and cached, for the CPU to read: readback). `mapBuffer` returns a
  pointer that stays valid until `unmapBuffer` or destroy. Readback buffers use `GpuToCpu`: reading 664,000 words a frame from `CpuToGpu` memory took
  200 ms. `limits().maxBufferBytes` is the largest size `createBuffer` makes (one allocation and one buffer; in Vulkan the smaller of
  `maxMemoryAllocationSize` and `maxBufferSize`); a larger one is invalid (a validation error) and may fail, or work on one driver and not another.
- **Textures.** `RhiTextureDesc { width, height, format, usage, mipLevels, arrayLayers, sampleCount, dimension }`;
  dimensions `Texture2D`, `Texture2DArray`, `TextureCube`. A storage texture with mips is written and read one level at a time: a
  `StorageImage` descriptor names its level (`RhiDescriptorWrite::mipLevel`); sampled descriptors see every level. Usage flags: `Sampled`, `ColorAttachment`, `DepthAttachment`,
  `Storage`, `TransferSrc`, `TransferDst`. Optional formats are checked with `supportsTextureFormat(format, usage)`.
  Textures are always device-local and filled with `copyBufferToTexture`.
- **Samplers.** Filters, mip mode, address modes, anisotropy (ignored when `limits().samplerAnisotropy` is false),
  LOD bias and range, and an optional compare op for shadow sampling.
- **Shaders.** `RhiShaderDesc { stage, code, entryPoint }` with bytecode in the backend's format.

### States and barriers

Synchronisation is expressed as state transitions, not stage and access masks. `RhiTextureState` (`Undefined`,
`ColorAttachment`, `DepthStencilAttachment`, `ShaderReadOnly`, `General`, `TransferSrc`, `TransferDst`, `PresentSrc`) and
`RhiBufferState` (`Undefined`, `VertexRead`, `IndexRead`, `UniformRead`, `StorageRead`, `StorageWrite`, `TransferSrc`,
`TransferDst`, `IndirectRead`) name what a resource is used for; `pipelineBarrier(textureBarriers, bufferBarriers)`
moves resources from an old to a new state and the backend derives layouts, stages and accesses. The caller tracks the
current state; the RHI does not. Shader states cover every shader stage (vertex, fragment, compute), which is
conservative but correct.

![A pipelineBarrier from ColorAttachment to ShaderReadOnly: the caller (the frame graph) names the states, the Vulkan backend derives layouts, stage and access masks and records one vkCmdPipelineBarrier2](../../screenshots/rhi_state_barriers.svg)

### Descriptors

Vulkan-shaped: a `RhiDescriptorSetLayout` from `RhiDescriptorBinding { binding, type, stage, count }`, a
`RhiDescriptorPool` sized for `maxSets` sets of those bindings, sets allocated from the pool, and `updateDescriptorSet`
with `RhiDescriptorWrite { binding, arrayElement, type, buffer/offset/range or texture/sampler }`. Types:
`UniformBuffer`, `StorageBuffer`, `CombinedImageSampler` (texture in `ShaderReadOnly`), `StorageImage` (texture in
`General`). `count > 1` makes an array binding: every element must be written before the set is bound, and shaders may
index it with a value that is uniform per draw. Sets are bound per pipeline with `bindDescriptorSet(pipeline, index, set)`.
A set must not be updated while a submitted command buffer still uses it.

### Pipelines

`createGraphicsPipeline(RhiGraphicsPipelineDesc)`: vertex and fragment shaders, an optional geometry shader
(`limits().geometryShaders`), or for mesh shading a mesh shader with an optional task shader in place of the vertex stage (no vertex input or
topology; `limits()` has the mesh output and task payload limits), set layouts, one push constant range,
colour and depth formats (dynamic rendering: no render pass objects), one vertex binding with a stride and attributes,
topology (`TriangleList`, `LineList`), raster (cull mode, front face, line width), depth and one blend state.
`createComputePipeline(RhiComputePipelineDesc)`: one shader, set layouts, one push constant range. Both return
`RhiPipeline`; `bindPipeline` picks the bind point, and `bindDescriptorSet`/`pushConstants` use the pipeline's layout.

### Recording

A command buffer is recorded between `begin()` and `end()` and reset for reuse. Rendering is dynamic:
`beginRendering(RhiRenderingInfo)` names the colour and depth attachments with their state, load (clear or keep) and
clear values; draws happen inside, dispatches and copies outside. Commands:

- viewport and scissor (with offset, for atlas tiles), pipeline, vertex and index buffer, descriptor set, push constants
- `draw`, `drawIndexed`, `drawIndexedIndirect(commands, offset, drawCount)` and
  `drawIndexedIndirectCount(commands, offset, count, countOffset, maxDrawCount)` reading packed
  `RhiDrawIndexedIndirectCommand`s (layout of `VkDrawIndexedIndirectCommand` and `D3D12_DRAW_INDEXED_ARGUMENTS`), each
  with its own `firstInstance`
- `drawMeshTasksIndirect(commands, offset, drawCount, stride)` and
  `drawMeshTasksIndirectCount(commands, offset, stride, count, countOffset, maxDrawCount)` with a mesh pipeline: packed
  `RhiDrawMeshTasksIndirectCommand`s (`VkDrawMeshTasksIndirectCommandEXT`, `D3D12_DISPATCH_MESH_ARGUMENTS`) `stride` bytes apart, so a caller
  can put its own words after each command and read them in the task shader at `gl_DrawID`
- `dispatch`
- `copyBuffer`, `copyBufferToTexture`, `copyTextureToBuffer`, `blitTexture` (per-side mip level and filter)
- `pipelineBarrier`

### Timing, statistics and labels

- **Timestamps.** `createQueryPool`, `resetQueryPool`/`writeTimestamp` on a command buffer, `readTimestamps` after the
  fence; `limits().timestampPeriodNs` converts ticks.
- **GPU zones.** `beginGpuZone(name, tag)`/`endGpuZone()` nest on a command buffer; `collectGpuZones(cmd, out)` returns them
  with depth and start/end in nanoseconds once the fence has passed, and the `tag` each was begun with: a number for the caller (the profiler's
  site id), which the RHI keeps and does not read. `calibrateGpuClock` samples the GPU and CPU clocks
  together so zones can be placed on the CPU timeline.
- **Command stats.** `RhiCommandStats` counts, since `begin()`: draws, dispatches, barriers, pipeline binds, descriptor
  binds, vertex/index buffer binds, indirect draw calls, copies and estimated primitives. Indirect calls count once; their
  draws and primitives are GPU-side and not counted.
- **Pipeline statistics.** `beginPipelineStats(name)`/`endPipelineStats()` on a command buffer count the work between
  them (fragment and compute invocations; no input-assembly, vertex shader or clipping counts, since such a query may not be active while a
  mesh shader draws);
  `collectPipelineStats(cmd, out)` returns them after the fence. They don't nest and sit outside rendering. No-ops without
  `limits().pipelineStatistics`.
- **Labels.** `beginLabel`/`endLabel` for RenderDoc and validation messages; no-ops without debug support.

### Debugging and introspection

Tools read the RHI's own view of its objects; the RHI never formats for a specific tool.

- **Debug names.** Every desc has `debugName`, and `setDebugName(RhiDebugObject, name)` names any object afterwards
  (buffers, textures, samplers, shaders, pipelines, layouts, pools, sets, query pools, command buffers, fences,
  semaphores). Vulkan passes them to `VK_EXT_debug_utils`, so validation messages and RenderDoc show them, and keeps them
  for the command log and descriptor contents.
- **Allocations.** `allocations()` lists every live buffer and texture allocation (name, kind, size requested and
  allocated, memory usage, creation order); `memoryHeaps()` lists heaps with size and, where the device reports it,
  usage and budget. `allocationSerial()` moves whenever an allocation is added or removed, so a reader asks for
  `allocations()` only when it changed. `limits()` carries the PCI `vendorId` and `deviceId`, which name the card to
  the driver's own counters (sysfs).
- **Barrier details.** `describeTransition(old, new)` for texture or buffer states returns the stage masks, access masks
  and layouts the backend records for that transition, as text, from the same functions it records barriers with.
- **Command log.** `setCommandLog(true)` on a command buffer keeps one `RhiCommandRecord` of text per recorded command
  (objects by name, push constants as floats and hex) until the next `begin()`. Formatting costs; off by default.
- **Descriptor contents.** `describeDescriptorSet(set)` returns the last resource written to each binding and array
  element.
- **Sub-rectangle copies.** `RhiBufferTextureCopy` has `x`/`y` offsets, so a readback can copy a single texel.

### Submission and presentation

`submitCommandBuffer(cmd, { waitSemaphore, signalSemaphore, fence })` submits one command buffer on the single queue.
`acquireNextImage(semaphore)` returns the swapchain image index, `present(swapchain, waitSemaphore, index)` presents it;
both report `OutOfDate`/`Suboptimal` for the caller to `recreate(extent)`. `waitForFence`/`resetFence` pace the CPU.
`limits()` reports device name, driver, alignment and push constant limits, line width, anisotropy, timestamp support,
calibration and the per-stage sampled-image limit. `validationErrorCount()` turns validation output into a number a
program can check.

## Vulkan backend

`vulkan/` implements the interface on Vulkan and is the only code that includes Vulkan headers.

- **Device.** `RhiDeviceVulkan::init` creates the instance (with `VK_EXT_debug_utils` when available, and the
  Khronos validation layer when `RhiDeviceOptions::enableValidation` is set), picks the first physical device with a
  graphics queue that can present to the window's surface, and creates one queue and one command pool.
- **Required features.** API 1.3 or newer (so `synchronization2`, `dynamicRendering`, `maintenance4` and `shaderDemoteToHelperInvocation` are
  core; the last two are enabled because SPIR-V 1.6 shaders declare their workgroup size as `LocalSizeId` and demote on `discard`), subgroup
  arithmetic in compute shaders (not guaranteed by Vulkan; every driver ngen runs on has it), plus `shaderSampledImageArrayDynamicIndexing`,
  `multiDrawIndirect`, `drawIndirectFirstInstance`, `drawIndirectCount`, `shaderSampledImageArrayNonUniformIndexing`, `shaderDrawParameters`
  and `VK_EXT_mesh_shader` with `taskShader`
  and `meshShader` (RADV, ANV, NVK and lavapipe have it); `init` fails with a message when one is missing. `wideLines`, `samplerAnisotropy`, `pipelineStatisticsQuery`, `geometryShader`, `VK_EXT_memory_budget` and
  `VK_EXT_calibrated_timestamps` are enabled when present and reported in `limits()`.
- **Memory.** One `vkAllocateMemory` per buffer and texture, device-local for `GpuOnly` and textures, host-visible and
  coherent for `CpuToGpu`, host-visible, coherent and cached for `GpuToCpu` (falling back to `CpuToGpu`'s type, with a
  warning, on a device without one). There is no suballocator.
- **CPU zones.** The backend links `profile` (`src/profile/README.md`, the foundation library every ngen program links) for detail zones
  around what the driver can make slow: `RhiCreateBuffer` (value: the bytes asked for) and `RhiCreateTexture`, each with a `vkAllocateMemory`
  zone inside (a texture's value: the bytes allocated), `vkMapMemory`, `RhiDestroyBuffer` and `RhiDestroyTexture`. They sit inside the caller's
  zone, so growing a buffer shows the driver's allocation under the zone that grew it. The interface headers stay free of it; a program
  that links the backend links `profile`, `tracy` and `cvar` too.
- **Barriers.** `pipelineBarrier` maps each state to a layout (textures), stage mask and access mask and records one
  `vkCmdPipelineBarrier2` for all texture and buffer barriers.
- **Command buffers.** Each `RhiCommandBufferVulkan` owns a timestamp query pool for up to 1,024 GPU zones, reset at
  `begin()`, and a pipeline statistics pool for up to 64 queries, reset on its first use in a recording. It counts
  `RhiCommandStats` as commands are recorded.
- **Object registry.** The device keeps every live allocation (for `allocations()`) and the writes of every descriptor
  set (for `describeDescriptorSet`); the resource structs keep their debug names.
- **Textures.** `createTexture` checks every step (the image, its memory, binding it, its views) and returns null, with the error
  reported, when one fails, having freed what the steps before it made.
- **Offscreen swapchain.** Three `B8G8R8A8_SRGB` textures, as a window's swapchain on this machine has them, each with a fence. Present makes
  an empty submit that waits on the frame's semaphore and signals the image's fence; acquire waits for that fence and signals the acquire
  semaphore with an empty submit. A fence is waited for only once a present was submitted with it, so a submit that failed leaves no wait that
  can't end. A `recreate` that fails frees the images it made and keeps the extent it had; the next acquire is out of date, so it is tried
  again. `present` on the device sees which kind of swapchain it has.
- **Swapchain.** FIFO present mode (vsync), or IMMEDIATE after `setVsync(false)` and a `recreate` when the surface has it (else FIFO, with a
  warning); the message handler says which it took. An sRGB surface format (`B8G8R8A8_SRGB` or `R8G8B8A8_SRGB`, sRGB colour space) when the surface
  offers one, else its first, so a window and a headless surface encode the same; `recreate` rebuilds the images, which
  invalidates earlier `image(i)` pointers.
- **Validation.** Messages go to the message handler (stderr without one), prefixed `vulkan validation:`; errors and
  warnings are counted, and `validationErrorCount()` reports the errors.

## What an integrator provides

`src/rhi/examples/common/rhiexample.h` is the reference implementation of this list, numbered sections in run order.
`src/rhi/examples/triangle.cpp` is the smallest program on top of it: shaders, pipeline, draw, checks.

![Frame pacing (point 3): command buffer, fence and image-available semaphore per frame context, render-finished semaphore per swapchain image, and one frame from waitForFence through acquire and submit to present](../../screenshots/rhi_frame_pacing.svg)

1. A window and an `RhiWindow` filled from it.
2. A concrete backend instance, `init(window, options)`, then `createSwapchain(extent)` with the framebuffer size in pixels.
   `options.onMessage` takes the backend's messages; leave it unset for stdout and stderr.
3. Frame pacing: N command buffers, N fences, semaphores per frame context and per swapchain image, and the decision of
   which resource is indexed by which. Fences and command buffers belong to the frame context; the render-finished
   semaphore belongs to the swapchain image because `present` consumes it per image.
4. An upload path: staging buffers, `copyBuffer` / `copyBufferToTexture` on a command buffer, barriers
   `Undefined -> TransferDst -> ShaderReadOnly` for textures, a submit and a fence wait.
5. Deferred destruction keyed by frame, or a `waitIdle` before every destroy if stalls are acceptable.
   Readback is the same shape in reverse: `copyTextureToBuffer` into a host-visible buffer, wait on the frame's fence, map.
6. Compiled shader bytecode and the code to read it.
   Optional formats (depth-stencil, compressed) checked with `supportsTextureFormat` before use.
7. `recreate(extent)` on `RhiError::OutOfDate` from `acquireNextImage` or `present`, followed by dropping anything
   that referenced the old swapchain images.

## Examples

`src/rhi/examples/` holds small programs, one `.cpp` each, that use the RHI the way an integrator would. They are the
verification loop for RHI changes, for humans and for agents. No registry, no reporting: each example is a plain program
with flags and an exit code.

`common/rhiexample.h` is the shared part: window, device, swapchain, frame pacing, frame loop, readback, flags, exit code.
An example derives `RhiExample` and overrides `setup`, `record`, `check`, `teardown`. Read `rhiexample.h` top to bottom for
the integrator contract; read an example for what a specific feature needs. Only what every example needs goes in the base.

Build and run unattended:

```sh
./_out/ngen-build -p linux-vulkan -c debug ngen-example-triangle
SDL_VIDEODRIVER=offscreen ./_out/linux-vulkan/debug/ngen-example-triangle --frames=60 --check --validation
```

The whole set, after any RHI change (a build without a target builds them too; `examples` builds only them):

```sh
./_out/ngen-build -p linux-vulkan -c debug examples
for t in triangle quad texture uniforms depth rendertarget pushconstants blend lines mipcube compute timestamps gpuzones bindless indirect meshshader mipchain; do
  SDL_VIDEODRIVER=offscreen ./_out/linux-vulkan/debug/ngen-example-$t --frames=10 --check --validation >/dev/null 2>&1; echo "$t=$?"
done
```

Flags every example supports:

- `--frames=N` render N frames then exit. `0` (default) runs until the window closes.
- `--size=WxH` window size in pixels. Fixed default so output is deterministic across runs.
- `--check` read the last frame back and assert pixel values derived from constants in the source. Exit 2 on mismatch.
- `--screenshot=PATH` read the last frame back and write a PNG. Humans look at it; agents read it.
- `--resize-at=N` resize the window at frame N to exercise swapchain recreation.
- `--validation` enable the backend validation layer; any error message fails the run with exit 2.

Exit codes: `0` ok, `1` setup failed (device, swapchain, shader, pipeline), `2` a check or validation failed. The last
stdout line is a one-line summary: `triangle: ok frames=60 validation_errors=0`.

**In CI** (`.github/workflows/build.yml`, the `examples` job) every example runs with `--frames=10 --check --validation
--screenshot` on Mesa's software Vulkan driver (lavapipe), since the runners have no GPU. The screenshots and their hashes are
uploaded as the `rhi-example-screenshots` artifact, and the hashes must match `src/rhi/examples/screenshots.sha256`. Those are
lavapipe's hashes on the workflow's pinned Arch snapshot, not a hardware GPU's: when an example's output changes on purpose, or
the snapshot is bumped, copy the new hashes from the job summary into that file.

**Running on lavapipe locally** reproduces CI: a driver bug or a failing check shows the same pixels as in the CI log, and the
screenshot hashes can be regenerated without a CI round trip. Lavapipe is Arch's `vulkan-swrast` package. The Vulkan loader uses
one driver when `VK_DRIVER_FILES` names its ICD file, so it runs next to the hardware driver without changing the system default.

Installed system-wide:

```sh
sudo pacman -S vulkan-swrast
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json SDL_VIDEODRIVER=offscreen \
  ./_out/linux-vulkan/debug/ngen-example-pushconstants --frames=10 --check --validation
```

Or, without installing anything, the exact package CI uses, from the Arch Linux Archive snapshot in `ARCH_SNAPSHOT`, extracted into a
scratch folder with an ICD file that points at it. The version is the one the snapshot's `extra.db` lists (`tar -tzf extra.db | rg
'^vulkan-swrast'`); it links the system's `libLLVM`, so the snapshot's LLVM major version has to be installed (`ldd` says when it isn't):

```sh
dir=/tmp/lavapipe && mkdir -p $dir && cd $dir
# Saved under a plain name: tar reads the epoch's ':' in the package's own name as host:path.
curl -fL -o vulkan-swrast.pkg.tar.zst "https://archive.archlinux.org/repos/2026/10/02/extra/os/x86_64/vulkan-swrast-1:26.2.3-2-x86_64.pkg.tar.zst"
tar --zstd -xf vulkan-swrast.pkg.tar.zst
sed "s|\"library_path\": \"[^\"]*\"|\"library_path\": \"$dir/usr/lib/libvulkan_lvp.so\"|" \
  usr/share/vulkan/icd.d/lvp_icd.json > lvp_local.json
cd - && VK_DRIVER_FILES=/tmp/lavapipe/lvp_local.json SDL_VIDEODRIVER=offscreen \
  ./_out/linux-vulkan/debug/ngen-example-pushconstants --frames=10 --check --validation
```

Take the package version from the snapshot's `extra` listing, or `pacman -Si vulkan-swrast` on an Arch system synced to it. To
regenerate the hashes the way CI computes them, run every example with `--screenshot=<dir>/<name>.png` and `(cd <dir> && sha256sum
*.png) > src/rhi/examples/screenshots.sha256`. Lavapipe compiles shaders with the system's LLVM, and the examples' GLSL goes
through the system's shaderc, so hashes made on a machine whose versions differ from the snapshot's can still differ from CI's;
CI's job summary has the authoritative ones.

Lavapipe has bugs of its own. Mesa 26.1 gives the fragment stage stale data for a push constant at a non-zero offset once it
changes between draws, which is why `pushconstants` puts its colour first. When an example fails only on lavapipe, check whether
the Vulkan usage is valid (validation is clean, a hardware GPU passes) before changing the RHI.

Examples, each adding one concept to the previous:

| target | shows |
|---|---|
| `ngen-example-triangle` | pipeline, draw, clear, present, resize, `RhiCommandStats` counts |
| `ngen-example-quad` | staging upload, vertex attributes, `drawIndexed` with uint16 and uint32 |
| `ngen-example-texture` | `copyBufferToTexture`, samplers, descriptor sets |
| `ngen-example-uniforms` | per-frame-context uniform buffer, `bufferOffset`, `minUniformBufferOffsetAlignment` |
| `ngen-example-depth` | example-owned depth texture, `resized()`, four `RhiDepthState`s including `Equal`, `supportsTextureFormat`, compare sampler |
| `ngen-example-rendertarget` | render to texture, sample it, `blitTexture`, every layout transition |
| `ngen-example-pushconstants` | one push constant range read by both stages, `maxPushConstantSize` |
| `ngen-example-blend` | blend factors, cull mode, front face |
| `ngen-example-lines` | `LineList`, `lineWidth`, `wideLines` fallback |
| `ngen-example-mipcube` | mip levels, array layers, cube faces, one copy per subresource, blit from a mip level, sampler `mipLodBias` and `minLod` |
| `ngen-example-compute` | compute pipelines, storage image and buffer, `dispatch`, buffer barriers |
| `ngen-example-timestamps` | query pools, `writeTimestamp`, readback after the fence, `timestampPeriodNs`, `calibrateGpuClock` |
| `ngen-example-gpuzones` | nested `beginGpuZone`/`endGpuZone`, `collectGpuZones` depth, order and containment |
| `ngen-example-indirect` | `drawIndexedIndirect` and `drawIndexedIndirectCount`, `RhiDrawIndexedIndirectCommand` with per-command `firstInstance`, a GPU count below `maxDrawCount`, `indirectDraws` stat |
| `ngen-example-bindless` | array binding (`RhiDescriptorBinding::count`, `RhiDescriptorWrite::arrayElement`) indexed per draw through `firstInstance`, one descriptor bind for eight textures, `maxPerStageSampledImages` |
| `ngen-example-mipchain` | a compute-written mip chain: `R32_SFLOAT`, single-level storage views (`RhiDescriptorWrite::mipLevel`), a `General` to `General` barrier between dispatches so one level's writes reach the next's reads, `texelFetch` of each level |
| `ngen-example-meshshader` | a task and a mesh shader in place of the vertex shader, `drawMeshTasksIndirectCount` with a stride and the caller's word after each command read at `gl_DrawID`, culling in the task shader, a GPU count below the commands |

Run them all: `for t in triangle quad texture uniforms depth rendertarget pushconstants blend lines mipcube compute timestamps gpuzones bindless indirect meshshader mipchain; do
SDL_VIDEODRIVER=offscreen ./_out/linux-vulkan/debug/ngen-example-$t --frames=10 --check --validation || echo "$t FAILED"; done`

Rules for examples: include only headers under `src/rhi/` and `examples/common/` (plus `stb_image_write.h` for PNG);
shaders embedded as GLSL strings and compiled at startup with shaderc; no animation or time dependence so a screenshot
is byte-stable; every check derives its expected value from a constant in the same file, never from a stored image;
helpers a feature needs (depth buffer, uploads, descriptors) start next to the example that needs them and move into
`common/` only when a second example repeats them.

## Adding to the interface

Before adding a method or field, ask:

- Does it wait, block or hide a submit? Then it belongs in the engine, not here.
- Does it name a window system, a UI library, or an engine type? Then it belongs one layer up.
- Can D3D12 and Metal implement it without faking it? If not, either generalize it or document the limitation next to
  the declaration (see `lineWidth` in `RhiRasterState`).
- Does the Vulkan backend need something from the renderer to implement it? Then the layering is wrong.

Header-only interface changes touch every backend and every pass. Prefer adding a field with a default over changing a
signature.

## Threads

A device is driven from one thread (the render thread), with one exception: making resources.

- **Safe from any thread**, at the same time as the render thread records and submits: `createBuffer`, `createTexture`, `mapBuffer` on a
  buffer that thread made, and `destroyBuffer` / `destroyTexture` on a resource no other thread uses. Vulkan synchronises the device for these
  (only the new object is externally synchronised); the allocation registry (`allocations()`) takes its own lock, and debug names are copied
  into the resource. The renderer makes its large buffers on background jobs this way (`src/renderer/README.md`, "Growth").
- **One thread at a time**: everything else: command buffers (`createCommandBuffer` uses the one command pool), descriptor pools and sets,
  pipelines, submits, the swapchain, `waitIdle`.

The RHI's messages (`RhiDeviceOptions::onMessage`) can come from the thread that made the resource; the handler is thread safe in ngen
(the log).

## Known gaps

Kept honest rather than papered over.

- Single queue, single command pool. `createCommandBuffer` is not thread safe.
- One device memory allocation per resource, no suballocator; fine at current resource counts, a limit for streaming.
- Barriers are resource-state transitions (`RhiTextureState` for textures, `RhiBufferState` for buffers); the backend
  derives stages and access. No explicit masks, no split barriers, no queue ownership transfer.
- One blend state for all color attachments.
- One push constant range per pipeline.
- `blitTexture` takes a mip level per side (`RhiBlitRegion`) and a filter; layers are still 0 only.
- No compressed formats (BC/ASTC). Add when an asset path produces them.
- Resource objects are virtual-dtor classes returned by raw pointer; `swapchain->image(i)` pointers are invalidated by
  `recreate`. Opaque generational handles would fix this; deferred until a second backend makes the cost worth it.
- Compute shares the graphics queue. No async compute, no indirect dispatch (indirect draws exist).
- Indirect draws are counted per call in `RhiCommandStats::indirectDraws`; their draws and primitives are GPU-side and
  not in `draws`/`primitives`. Callers that know them report them (ngen: `FrameGraphContext::addIndirectStats`).
- Descriptor model is Vulkan-shaped (pool, layout, set, write). D3D12 and Metal can implement it, but it is not their
  native shape; revisit when a second backend exists.
- Array bindings are fixed-size and must be fully written before binding. Sampled-image arrays may be indexed non-uniformly
  (`shaderSampledImageArrayNonUniformIndexing`, required; the shader marks the index `nonuniformEXT`): a renderer draw spans many
  materials. No runtime-sized arrays, partially bound sets or update-after-bind. Add the rest of descriptor indexing when textures
  stream or a scene outgrows a fixed array.
