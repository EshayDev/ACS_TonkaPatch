# DLAA for Assassin's Creed Syndicate — research and plan

Status: phases 1 and 2 work in the game (tested 2026-11-25). DLAA with preset K replaces TXAA and is clearly sharper, both debug views behave as expected, and sub-pixel jitter runs without flicker. Flip model gives VRR in borderless. Still open: a velocity buffer for moving objects; FXAA is already off through the NVIDIA profile.

## What I found

### The game
- `ACS.exe` (2016 build) is D3D11 (`d3d11.dll!D3D11CreateDevice`, `dxgi.dll!CreateDXGIFactory1`). DLSS works on D3D11 through NGX, so the API itself is not a blocker.
- The exe is packed (Ubisoft `.UBX0`/`.UBX1` sections; most imports are resolved at runtime). PatchFix-style pattern scanning already works on it, so this is the same terrain TonkaPatch already handles.
- **TXAA lives in a separate, unprotected DLL**: `GFSDK_TXAA.win64.dll`, which exports `TxaaOpenDX`, `TxaaResolveDX`, `TxaaCloseDX` (plus GL versions). `ACS.exe` imports `TxaaResolveDX` directly.

That last point is the key finding. TXAA is already a temporal AA, so whenever TXAA is selected the engine already does most of the work DLAA needs, and passes all of it through one well-defined function. In the TXAA 2.x API, `TxaaResolveDX` takes:

| Argument | What DLAA uses it for |
|---|---|
| `ID3D11DeviceContext*` | the context to run DLSS on |
| destination RTV | where the anti-aliased frame goes |
| MSAA colour SRV | DLSS colour input (after a resolve, see below) |
| depth SRV | DLSS depth input, and the source for motion vectors |
| feedback SRV (last frame's output) | not needed, DLSS keeps its own history |
| mode, width, height | sizing and the sample count |
| `mvpCurrent`, `mvpPrior` (4x4 matrices) | camera motion vectors, computed from depth |

### Phase 0 findings (2026-11-25)
- **The signature is confirmed in IDA** against the shipped DLL: `TxaaResolveDX(ctx, dxCtx, dstRtv, msaaSrv, depthSrv, feedSrv, u32 mode, f32 width, f32 height, f32 depth1, f32 depth2, f32 motionLimit1, f32 motionLimit2, const f32 *mvpCurrent, const f32 *mvpPrior)`.
- **The resolve is a single pass.** It binds `dst` and the three SRVs at `t0..t2`, sets a `width x height` viewport, picks pixel shader `ctx[mode + 1]`, and fills a cbuffer: `{width, height, -0.5, -0.5}`, then `inverse(mvpCurrent) * mvpPrior`, then depth linearisation terms from `depth1/depth2`, then the motion limits. It ends with one 3-vertex `Draw`. So TXAA reprojects from depth and the camera matrices only, with no velocity buffer.
- **`TxaaOpenDX(ctx, ID3D11Device*, ID3D11DeviceContext*)` runs a 16x16 self-test resolve**, reads the result back, and closes the context if the result is wrong. The recon hook ignores this internal call.
- **`ACS.exe` is fully packed on disk**: `.text`, `.rdata` and `.data` have no raw data. Static IDA work on the call site and the camera code needs a runtime dump. The recon hook's `DumpImage` option writes one (`ACS_unpacked.exe`, with raw offsets equal to RVAs and the image base set to the base it was taken at).
- **Recon hook:** `[TXAA Recon]` (`games/ac/syndicate/src/hooks/txaa_recon.cpp`), off by default and observe-only. With logging on and TXAA selected in game, it logs:
  - the call sites as `ACS.exe+RVA`
  - the render thread, and whether each context is immediate or deferred
  - the formats, sizes and sample counts of the `dst/msaa/depth/feed` textures
  - the mode, size, depth and motion-limit values
  - the first N `mvpCurrent/mvpPrior` pairs. Standing still shows whether the engine jitters.
  - every 10 s: the resolve rate, plus how often `mvpPrior` equals the previous call's `mvpCurrent`

### Phase 0 run results (main menu, TXAA 2x, 2560x1440)
- **Loader requirement.** TonkaPatch only loads if `version.ini` next to `version.dll` contains `[GlobalSets] DontLoadFromDllMain=0`. Without it the plugin never loads and nothing is logged. The release zip doesn't ship this file yet.
- **One call site**, `ACS.exe+0x1DF30E7`. It runs once per frame (about 170/s), always with `mode=0`, `depth1=0`, `depth2=1` and `motionLimit=8/8`.
- **The context is always the immediate one** (the same pointer every call), so the "deferred context" risk is gone. The calling *thread* changes almost every frame, because the engine submits from job-system workers. DLSS evaluation must not assume a fixed render thread, but the engine serialises access to the context.
- **Textures**, all 2560x1440, each with one fixed pointer for the whole run:
  - `msaa`: `R16G16B16A16_FLOAT`, 2 samples, SRV+RTV. This is linear HDR, before tonemapping, so DLSS needs `IsHDR`.
  - `depth`: `R32_FLOAT`, single-sample. It's a resolved or copied depth, not the depth-stencil itself. DLSS accepts it as is.
  - `dst` and `feed`: `R16G16B16A16_FLOAT`, single-sample, bind `SRV|RTV` with **no UAV**. DLSS's output therefore goes to our own texture and is then copied.
  - The engine copies `dst` into `feed` itself, because the pointers never swap.
- **Matrices.** Every call's `mvpPrior` is bit-identical to the previous call's `mvpCurrent`, so the history is consistent. About 27% of frames have `mvpCurrent == mvpPrior` *exactly*, which means **the engine applies no sub-pixel jitter**. Jitter injection (phase 2) is required. The matrices as TXAA receives them hold w in the last row: `[.. | .. | .. | 0.61 0.61 -0.5 25.0]`.
- **Unpacked dump:** `E:\Development\TonkaPatch\re\ACS_unpacked.exe` (155 MiB, base `0x140000000`, nothing unreadable). The IDA database is beside it. A full auto-analysis times out, so functions are defined on demand from `.pdata`. The named functions so far:
  - `Txaa_ResolveWrapper` `0x141DF2F00`: the engine-side wrapper. It **transposes** both matrices (the engine stores row-vector matrices) and calls TXAA through a VMP thunk.
  - `PostFx_TxaaPass` `0x141D62680`: the TXAA post pass. It runs only when the AA mode is 2 or 4, builds the current VP from the camera, calls the wrapper, then stores the VP at `this+0x3FB0`, which becomes the next frame's `mvpPrior`.
  - `Camera_GetViewProjForTxaa` `0x141D41440`: copies the camera's view-projection from `camera+0x1E0`, remapping z when the flag at `camera+0x3C0` is set.
  - `Txaa_CloseWrapper` `0x141DB6410`.
- **Jitter lead.** Whatever writes `camera+0x1E0` (or the projection it's built from) is where a Halton offset goes. The unjittered VP must still go to `mvpCurrent`/`mvpPrior`, and the offset goes to DLSS.
- **Still to do:** RenderDoc captures to find the FXAA pass and check for a velocity buffer, then find the writer of `camera+0x1E0`.

### Similar projects
- **No DLSS/DLAA mod exists for Syndicate.** Mods for the later Assassin's Creed games (Mirage, Shadows) swap out an existing FSR or DLSS integration, which Syndicate doesn't have. ([PCGamesN](https://www.pcgamesn.com/assassins-creed-mirage/nvidia-dlss-3-mod), [Nexus: Mirage](https://nexusmods.com/assassinscreedmirage/mods/48))
- **DLSSTweaks and OptiScaler** only change or redirect a game's existing upscaler, so they don't apply here. ([wccftech on DLSSTweaks](https://wccftech.com/dlsstweaks-wrapper-can-force-dlaa-into-most-dlss-titles-lets-users-tweak-presets/))
- **[Luma Framework](https://github.com/Filoppi/Luma-Framework)** (Filoppi/Pumbo) is the closest prior art. It is a ReShade addon that adds DLSS/DLAA to D3D11 games by replacing their TAA pass. Its supported list includes Far Cry 5, Mafia DE, Mass Effect LE/Andromeda, MGS V and Sunset Overdrive, and Watch Dogs/Watch Dogs 2 are listed as work in progress. Its DLSS code is in `Source/Core/dlss/DLSS.cpp` and is worth reading for D3D11 NGX handling. It uses a custom MIT license that requires attribution and asks permission for commercial use. It also needs ReShade, which TonkaPatch shouldn't depend on, so treat it as a reference, not a dependency.
- **PureDark's per-game DLSS mods** (Skyrim, Fallout 4 and others) use the same pattern of hooking the engine's TAA and feeding DLSS. They're closed source.
- **The NVIDIA DLSS SDK** ([github.com/NVIDIA/DLSS](https://github.com/NVIDIA/DLSS)) has D3D11 NGX headers and libs, and `nvngx_dlss.dll` can be redistributed. Use NGX directly, not Streamline: Streamline is built around D3D12/Vulkan and is overkill for a single D3D11 evaluation.

## Approach: replace `TxaaResolveDX` with DLAA

Hook the `TxaaResolveDX` export in `GFSDK_TXAA.win64.dll` from the ASI using safetyhook. The DLL is unprotected and has a stable ABI, so the hook doesn't depend on the game version. The user selects **TXAA 2x or 4x** in game, and with `[DLAA] Enabled = true` the hook runs DLSS (DLAA mode, input resolution equal to output) instead of TXAA. If NGX isn't available (non-RTX GPU, old driver, DLL missing), the hook calls the original TXAA, so nothing breaks.

### The gaps between "what TXAA gets" and "what DLAA needs"

1. **MSAA colour.** TXAA is fed 2x/4x MSAA, and DLSS needs single-sample colour.
   - First version: `ResolveSubresource` into our own texture and feed that to DLSS. This is correct but pays for MSAA that DLAA doesn't need.
   - Later: find where the engine picks the TXAA sample count and force 1x. That gives TXAA-mode rendering without the MSAA cost, but only if the engine accepts it.
2. **Motion vectors.** TXAA reprojects with camera matrices only. The first version computes camera-only motion vectors in a compute shader from depth, `inverse(mvpCurrent)` and `mvpPrior`, which is the same thing TXAA does internally.
   - Risk: moving objects (NPCs, carriages, cloth) have no object motion. DLSS's disocclusion handling hides a lot of this, but expect some smearing on fast movers. Check with a capture whether the engine already renders a velocity buffer, for example for motion blur. If it does, use it.
3. **Sub-pixel jitter.** TXAA relies on MSAA sample positions, so the engine probably doesn't jitter the projection. DLAA without jitter is temporally stable but resolves static edges poorly.
   - Fix: find the engine's projection or view-projection setup in IDA (it is where `mvpCurrent` comes from) and add a Halton(2,3) sub-pixel offset.
   - Pass the jitter offsets to DLSS, and compute the motion vectors from the unjittered matrices.
   - This is the hardest reverse-engineering step, and it's what takes DLAA from "OK" to "good".
4. **Post FXAA.** Every AA mode in the game includes FXAA, which would soften DLAA's output. Find the FXAA pass, either as an engine flag in IDA or by skipping its pixel shader by hash in a `PSSetShader` hook, and turn it off while DLAA is active.
5. **Output target.** DLSS on D3D11 writes through a UAV, and the game's destination texture probably has no UAV bind flag. Have DLSS write into our own texture, then `CopyResource` or blit it into the destination RTV's resource.
6. **History resets.** Detect camera cuts (a large jump between `mvpPrior` and `mvpCurrent`, or a cutscene/loading flag) and set DLSS `Reset = 1`.
7. **Exposure and HDR.** TXAA resolves before tonemapping, so the input is linear HDR. Set the DLSS `IsHDR` and `AutoExposure` flags.

### Risks to check before building
- **Deferred contexts.** If the `ID3D11DeviceContext*` passed to `TxaaResolveDX` is deferred, NGX evaluation (which needs the immediate context) can't run inside the hook. This needs another plan: record the inputs and run DLSS on the immediate context before `ExecuteCommandList` or `Present`. Step 0 answers this.
- **Overlays.** Other tools that hook D3D11 (ReShade, Special K, RTSS) should coexist, because nothing here hooks `Present`. Creating an `ID3DDeviceContextState` broke the RTSS overlay, though (see the test findings).
- **Licensing.** Follow the DLSS SDK license for attribution and redistribution of `nvngx_dlss.dll`. Add it to `licenses/`.

## Phases

0. **Recon (no user-facing change).**
   - Open `ACS.exe` in IDA and find the `TxaaResolveDX` call site through the import.
   - Confirm the argument layout, and find the matrix source and the MSAA sample-count choice.
   - Add a logging-only `TxaaResolveDX` hook that records texture formats, sizes and sample count, whether the context is immediate (`GetType()`), and whether the matrices move sub-pixel from frame to frame (which shows whether jitter is already present).
   - Take a RenderDoc or Nsight capture of one TXAA frame to find the FXAA pass and any velocity buffer.
1. **DLAA MVP.**
   - Add a `[DLAA]` section to the INI: `Enabled`, `Preset` (default K, the transformer model), `DebugView` (shows the motion vectors).
   - Initialise NGX on the game's device, then resolve MSAA, generate camera motion vectors and evaluate DLSS (DLAA).
   - Copy the result into the destination, with fallback to TXAA. Ship `nvngx_dlss.dll` beside the ASI.
2. **Quality.** Jitter injection, FXAA off, camera-cut resets.
3. **Performance and polish.** Force 1x MSAA in TXAA mode, use object motion vectors if they exist, hot-reload the preset, and add a passthrough toggle for side-by-side comparison.
4. **Optional.** DLSS upscaling (Quality/Balanced). This needs a lower render resolution than the output, which the engine doesn't expose, so it's a much bigger job. Out of scope unless phases 1–3 go smoothly.

### Phase 1 as built (2026-11-25, not yet tested in game)

- `games/ac/syndicate/src/hooks/dlaa.cpp` hooks `TxaaResolveDX` and `TxaaCloseDX`. The recon hook skips itself while `[DLAA]` is enabled.
- Each resolve saves the compute state it touches (shader, constant buffers, samplers, SRVs, UAVs) and restores it afterwards. (The first build used its own `ID3DDeviceContextState`; see the RTSS finding below.) Steps:
  1. `ResolveSubresource` the MSAA colour into a single-sample texture.
  2. A compute shader builds camera motion vectors from depth and `mvpPrior * inverse(mvpCurrent)`.
  3. DLSS runs with `PerfQuality DLAA` and the flags IsHDR, MVLowRes, AutoExposure and DepthInverted. Jitter is 0.
  4. The result is copied into TXAA's target.
- History is reset whenever `mvpPrior` isn't bit-identical to the previous frame's `mvpCurrent`.
- NGX initialises lazily on the first resolve. A failure at any step logs one error, then uses TXAA for the rest of the session.
- `[DLAA] Enabled` toggles live, through the INI watcher. `DebugView` 1 shows the motion vectors; 2 shows the reprojection error and should be mostly black while the camera turns.
- `cmake/deps/dlss.cmake` downloads the pinned SDK v310.9.16 files and checks their hashes. `nvngx_dlss.dll` is copied next to the ASI.
- Before any release:
  - Attribute DLSS in the README and credits.
  - Keep the SDK out of the MIT-licensed tree (clause 2(e)).
  - Decide whether to ship `nvngx_dlss.dll`.

### Test findings (2026-11-25)

- In gameplay, depth is reversed infinite Z: d = near / view distance, with near about 0.095. The TXAA camera matrices map it straight to NDC z, so DepthScale = 1 and DepthBias = 0. The first build used 2d - 1, which put every pixel behind the camera and wrecked translation motion vectors; that caused the jitter in the first test.
- The user reports that NVIDIA's driver profile for the game already turns the game's FXAA off, so phase 2 only needs jitter.
- Second test: VRR works in borderless with flip model, DLAA is stable and much sharper than TXAA, and DebugView 1 and 2 both look right.
- With [DLAA] enabled the RTSS overlay didn't render, in borderless and fullscreen alike. Fixed 2026-11-26. Merely creating an `ID3DDeviceContextState` (`CreateDeviceContextState`) stops RTSS from drawing, whether or not it is ever swapped in. Bisected by the user with separate switches: no state object and no NGX (overlay shows), NGX without the state object (overlay shows, DLAA works). The resolve now saves and restores the compute state by hand.
- The swap chain is created during the VMP unpack, before the registry hooks install. The flip-model hook is therefore armed from DllMain, through a thread that waits for dxgi.dll.

### Phase 2: jitter (works, 2026-11-25)

- Camera layout (row-vector, `v * View * P`):
  - `+0x60` projection P; the jitter goes in `P[2][0]` and `P[2][1]` (floats 8 and 9)
  - `+0xA0` its inverse
  - `+0xE0` view; `+0x120` view rotation; `+0x160` an identity
  - `+0x1A0` and `+0x1E0` view-projection; `+0x220` view-projection without translation
  - `+0x410` onward: the CPU copy of the per-view constant buffer (656 bytes, uploaded by `GfxConstantBufferBaseWrapper::Commit`, `0x141CFD6C0`), including transposed matrices at `+0x420..+0x550`
  - `+0x6C0` and `+0x700` transposed copies
- Functions:
  - `Camera_SetProjection(cam, P)` (`0x141D57500`, pattern `CAMERA_SET_PROJECTION`): the only writer of P. It writes P, calls `Camera_UpdateMatrices`, writes the inverse at `+0xA0` and the transposed copies. It runs thousands of times a second on the main camera and its copies.
  - `Camera_SetView` (`0x141D56C50`): writes the view, calls `Camera_UpdateMatrices`, and refreshes the transposed copies from whatever P the camera holds.
  - `Camera_UpdateMatrices` (`0x141D68080`): builds the view-projections from P. It runs on the same camera from many job threads at once.
  - `Camera_GetViewProjForTxaa` (`0x141D41440`): a general helper. The TXAA pass calls it with `(cam, out, cam+0x1E0)` right before the resolve, which identifies the main camera.
- Injection: `Camera_SetProjection` is hooked, and the projection it is given is replaced by a jittered one (Halton 2,3, one step per resolved frame). Because the camera never holds an unjittered P, its inverse, the view-projections and every constant-buffer copy all agree, whichever thread builds them.
- It applies to the main camera and to every camera whose projection matches one of the main camera's last 8 projections (column 2, the depth terms, ignored; tolerance 1e-4).
- The resolve reads the offset back from `mvpCurrent`: `ox = dot3(row0, row3) / dot3(row3, row3)`. It holds because the unjittered row0 is perpendicular to row3. It then un-jitters both matrices for the motion vectors and passes `(ox*W/2, -oy*H/2)` px to DLSS. This needs no sync with the camera threads.
- `[DLAA] Jitter`, `JitterPhases` and `JitterScale` control it. Jitter only runs while the resolve has run in the last 500 ms.

HUD (fixed 2026-11-26): with jitter on, the HUD and the markers attached to the world (zipline icons and the like) shook, which was easy to see at `JitterScale = 15`. They are drawn after anti-aliasing by one pass function, `0x141D2E950` (called from `0x141D31F50`), with the main camera. It sets the camera's projection three times: the view's projection (`[renderer+0x4D0]+0x320`) at `0x141D2EA92` and `0x141D2F483`, and a projection the renderer keeps for the HUD (`renderer+0x1BB0`) at `0x141D2EB1A` in between. The `Camera_SetProjection` hook leaves projections set from these three calls unjittered (patterns `HUD_SET_PROJECTION_CALL`, `HUD_VIEW_PROJ_FIRST`, `HUD_VIEW_PROJ_SECOND`, matched by return address).

What didn't work, or ruled things out:
- Re-setting the main camera's projection without jitter after the resolve: no effect, because the HUD pass sets the projection itself.
- Leaving the main camera unjittered and jittering only its copies: the HUD was steady, but some lighting and shadow passes then flipped between two different results every frame. The scene uses both the main camera and its copies. DLSS got the correct offset (recorded per jitter step, which matched the matrix exactly at lag 0), so that wasn't the cause.
- The call stacks of the 11 per-frame paths that set the main camera were logged. A live `JitterSkip` list (since removed) found the HUD path by elimination.

What went wrong first (all of these flickered on buildings, roads and terrain, even with a constant offset):
1. Writing the jitter into P before `Camera_UpdateMatrices`. That is racy across job threads, and `Camera_SetProjection` rewrites P with the unjittered value thousands of times a second anyway.
2. Running the update on a jittered private copy of the camera. P and its inverse stayed unjittered, so the constant buffers carried both kinds of matrix.
3. Hooking `Camera_SetProjection` but matching copies only against the main camera's latest projection. The field of view eases a little every frame (P00 drifted from 1.358 to 1.3735 while walking). Copies are set up with a projection one frame old, so about 1 in 6 constant-buffer writes stayed unjittered. Matching against a short history fixed it.

Research aids used to find this. All were removed from the build on 2026-11-25; the `[Jitter Probe]` hook sources were moved out of the tree.
- `JitterScanSeconds`: scanned every buffer the game uploads (Map/Unmap, UpdateSubresource) for matrices with the main camera's field of view and reported, per call site, whether they carried the jitter.
- `JitterWatchOffset` and `[Jitter Probe]`: a hardware write breakpoint on main camera + offset that logged the writing call stacks.
- `JitterWatchShadow`: watched the CPU copy of the first unjittered per-view constant buffer it saw.
- `JitterTrace`: logged a burst of camera updates and resolves.
- `JitterLag`: handed DLSS the offset of a neighbouring jitter step. No visible effect.
- Logging, every 5 s, of DLSS history resets and of which jitter step each resolved frame carried.

Remaining shimmer (accepted by the user 2026-11-25, "yonks better than TXAA"): sub-pixel slivers of bright sky between dark chimney pots blink with jitter on. Ruled out: DLSS history resets (logged every 5 s, 0 per ~800 frames), a step mismatch (every resolved frame carries the newest step), the jitter sign (matches the FSR2/DLSS convention; flipping X/Y didn't help) and the input format (R16G16B16A16_FLOAT, IsHDR). It is DLSS's anti-ghosting rejecting history on high-contrast sub-pixel detail. The user tried presets, `JitterScale` and `JitterPhases` and settled on preset K and 16 phases. They first preferred `JitterScale = 0.5`, then found 1.0 (the shipped default) better on long flat surfaces such as railings, once the HUD no longer shook.

NoMsaa (2026-11-25, `[DLAA] NoMsaa`, default off): with TXAA selected, renders without MSAA and leaves all anti-aliasing to DLAA, saving the MSAA cost (TXAA 4x cost the user about 50 fps). Patching the game's TXAA code to accept 1-sample input does not work: the MSAA resolve step (`0x141D31C30`) returns at once when renderer `+0x39F4` (sample count) is 1, and forcing it on crashes, because without MSAA the game creates no multisampled colour target. So it takes one patch and one hook:

- `MSAA_SETUP_JZ` (`0x141D5DEB3`, jz -> jmp): the render-target setup takes its no-MSAA branch. It applies at once, so the option toggles live.
- `MSAA_RESOLVE_STEP` (`0x141D31C30`, hooked; args renderer, main camera): after the original, when the sample count is 1, the frame flag `[[camera]+0x840]` is 0 and the AA option is TXAA (`TXAA_MODE_CALL` target, 4 or 5), DLAA runs in place on the single-sample HDR scene. Its inputs are the ones `PostFx_TxaaPass` uses: the context `[[camera]+0x38]`; colour `[[[[[camera+0x24F0]+0xA1]]+8]+8]+0x60` (sample count at obj `+0x20`); depth from D3D (below); and the matrix from `Camera_GetViewProjForTxaa(camera, out, camera+0x1E0)`, transposed as TXAA's wrapper does. Tested by the user: DLAA applies and fps improves.

Depth without MSAA: the depth TXAA reads (`[[[desc+0x20]+8]+0x60]`, `desc = [renderer+0x1B90]->vfunc(0x90)`) is the MSAA depth resolve, and it doesn't exist when the game runs without MSAA from launch. An early test only seemed to work because it read a stale texture left over from before a live toggle. No engine object leads to a full-size depth buffer either; scans found only R11G11B10 and R10G10B10A2 textures. So the depth comes from D3D: on the first own pass, `OMSetRenderTargets` and `OMSetRenderTargetsAndUnorderedAccessViews` (immediate-context vtable slots 33 and 34) are inline-hooked. The last depth-stencil view bound with the scene's size, one sample and an SRV bind flag is taken as the scene depth. In testing it was 2560x1440, `R24G8_TYPELESS` (format 44). An SRV on it (typeless formats mapped to their depth-readable view format) feeds a small compute pass that copies it to an R32_FLOAT texture, which DLSS and the motion vectors read.

## Where it goes in the codebase
- `games/ac/syndicate/src/hooks/dlaa.cpp` plus a header: the hook, registered in `registry.cpp` like the other hooks and gated by its INI section.
- `core/src/render/` (new): NGX wrapper, motion-vector compute shader (compiled to bytecode at build time and embedded), and texture helpers. These are kept game-agnostic so `ACBFR_TonkaPatch` can reuse them. The original Black Flag had TXAA. Whether the build ACBFR targets still does is unchecked.
- `cmake/deps`: the DLSS SDK (headers and `nvsdk_ngx_s.lib`).
