# AMD frame guidance module

This module provides `optihost::CreateGuidanceModule()` from the host module interface.
It ports Magpie's AMD OF dispatch and FrameGuidanceService identity/cache rules to
the host's D3D12 list. `src/magpie_shaders.h` contains the unchanged prepare and
densify HLSL. FidelityFX SDK 2.3.0 is the optical-flow estimator; no replacement
optical-flow implementation is used.

The host calls this module only when motion vectors are missing. Supplied motion
vectors remain authoritative. Color stays untouched at capture resolution; AMD
OF uses full source resolution, emits R16G16_FLOAT current-to-previous motion in
source pixels, and produces a same-size fixed R32_FLOAT depth of 0.5. Existing
same-frame depth is preserved. `[Guidance] ZeroDepth=1` in the executable's
`OptiCaptureHost.ini` selects constant zero instead. This setting does not control
NR, upscaling or frame generation.

`RequiresCompletion()` is true. After submitting `Record`, the host passes that
submission's fence/value to `Complete` before standard OptiScaler evaluation.
`Complete` rejects a different frameId, color identity or extent, waits that
fence, reads AMD's 3x1 R32_UINT SCD output and propagates `Reset=true` using the
SDK's `(historyBits & 0xf) != 0` rule. Initialize, resize and input reset frames
also reset history and clear motion/confidence. Repeated frame IDs reuse only a
coherent cached bundle. Resize and shutdown drain the host queue before releasing
resources still referenced by the later standard dispatch. Normal reuse is safe
because guidance and standard dispatch use the same ordered host queue.

Capture resolution policy is enforced by the capture module: OBS defaults to
original client dimensions, and nonzero input scaling is accepted only for
explicit video sources. Guidance validates the color/depth extent and never
resizes the captured color. It cannot infer a game's original dimensions from
the host Frame fields alone.

Build inputs (paths relative to `suite-candidate`):

- Source: `guidance/src/amd_guidance.cpp`.
- Includes: `host/include`, `guidance/src`, plus SDK `api/include`,
  `api/internal`, `backend/dx12`, `framegeneration/fsr3/include` under
  `build-deps/ffx-sdk-v2.3.0/Kits/FidelityFX`.
- Objects under `build-deps/optical-flow-objects`: `ffx_assert.obj`,
  `ffx_message.obj`, `ffx_object_management.obj`, `ffx_backends_dx12.obj`,
  `ffx_dx12.obj`, `ffx_opticalflow.obj`, `ffx_opticalflow_shaderblobs.obj`.
- The host already links D3D12 and D3DCompiler. Objects use MSVC x64 `/MT`.

The one SDK `CreateDXGIFactory2` call is bound by the module to an explicit
System32-only resolver, so linking these objects does not add a static or delay
`dxgi.dll` dependency or change the host's OptiScaler proxy factory path.

Supply those to host `build.ps1` via `-GuidanceSources`, `-ModuleIncludeDirs` and
`-ExtraObjects`. Run `guidance/check-cpu.ps1` for the standalone CPU compile/link,
shader compile and identity/SCD contract check. `out`, `tmp`, SDK objects and
generated shader headers are build intermediates, not release payloads.

Remaining validation: no D3D device, GPU optical-flow dispatch, game, capture or
OptiScaler runtime has been run for this module. HDR preserves captured color;
the OF preparation uses float16 for scRGB and SDK PQ/scRGB transfer flags, with
the host's unavailable display-luminance metadata represented by 0–1000 nits.
Real-device HDR quality, SCD latency and all menu combinations remain to be
verified under an allocated GPU session.
