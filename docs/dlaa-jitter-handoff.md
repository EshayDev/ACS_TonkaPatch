# Handoff: DLAA jitter flicker (phase 2)

> **Resolved 2026-11-25.** The fix and the cause are in `docs/dlaa-plan.md`, under "Phase 2". Kept for history; the hypotheses below were written before the fix.

Written 2026-11-25. Read `docs/dlaa-plan.md` first for the whole DLAA design. This file covers only the open problem: **with sub-pixel jitter on, structural geometry flickers**.

## Status in one paragraph

DLAA phase 1 works and is user-confirmed: DLSS replaces the TXAA resolve, preset K, sharper than TXAA, debug views correct. Phase 2 injects a Halton(2,3) sub-pixel jitter into the camera so DLSS can resolve sub-pixel detail. The jitter reaches the frame (the offsets recovered in the resolve match Halton exactly). But with `[DLAA] Jitter = true`, **building walls, roofs, roads and the ground flash/flicker** (dark or black on some frames). Placed assets (letterboxes, trees, benches), NPCs and the player do **not** flicker. The loading-screen white sandbox (flat floor, no buildings) does not flicker. AO and shadow settings make no difference. With `Jitter = false` there is no flicker. The latest build (race-free camera update, see below) still flickers.

## Environment and build

- Repo: `E:\Development\TonkaPatch\ACS_TonkaPatch`. Game: `D:\Games\Assassin's Creed Syndicate`.
- Build (Git Bash):
  ```
  C=$(ls -d "/c/Program Files/Microsoft Visual Studio/18/"*/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin | head -1); export PATH="$C:$PATH"; cmake --build --preset windows-x64-release
  ```
  Output: `build/x64/bin/Release/ACS_TonkaPatch.asi`. Install by copying it to `D:\Games\Assassin's Creed Syndicate\plugins\` (check that `ACS.exe` isn't running first). The game INI is `plugins\ACS_TonkaPatch.ini`, and the log is `plugins\ACS_TonkaPatch.log`.
- The project uses `std::format` (fmt isn't available). Hooks use safetyhook: `InlineHook::create(target, detour)`, `.call<T>(...)`. Config is read with `registry().config<Tag>().field.get()`; INI fields update live.
- ACS.exe is D3D11 and VMProtect/UBX-packed. Pattern hooks install about 5 s after the unpack.
- IDA: the runtime dump is `E:\Development\TonkaPatch\re\ACS_unpacked.exe` (ida-pro-mcp, session "acs", image base 0x140000000). Most code isn't analysed: use `ida_ua.create_insn` or a byte search before decompiling.
- Python must be given Windows paths (`D:/...`), not `/d/...`.

## Relevant files

- `games/ac/syndicate/src/hooks/dlaa.cpp`: everything. Jitter section around lines 190–400.
  - `halton`, `jitter_wanted` (on, not failed, resolve seen in the last 500 ms), `frame_offset` (one Halton step per resolve).
  - `same_screen_projection` (projection match ignoring column 2 / depth terms).
  - `jitter_for(camera, is_main, off)`: decides whether a camera gets jittered. Main camera, or any camera whose P matches main's (copies, about 23 seen).
  - `detour_cam_update(camera)`: **current approach.** It copies camera bytes 0..0x740 into a thread-local buffer, subtracts the offset from P[8]/P[9] in the copy, runs the original `Camera_UpdateMatrices` on the copy, then copies back only the outputs: +0x1A0..+0x260, the byte +0x6A8 and +0x6C0..+0x740. The real P at +0x60 is never modified.
  - `detour_cam_vp`: if `src == camera+0x1E0`, records the camera in `t_txaa_camera` (thread-local). `detour_resolve` then promotes it to `g_main_camera`.
  - `unjitter(mvp)`: recovers `ox = dot3(row0,row3)/dot3(row3,row3)` (same with row1 for oy) and removes it. `run()` uses the un-jittered current/prior matrices for motion vectors and passes `(ox*W/2, -oy*H/2)` px as `InJitterOffsetX/Y`.
- `games/ac/syndicate/include/games/ac/syndicate/hooks/dlaa.hpp`: config. `Jitter`, `JitterPhases` (16), `InvertJitterX/Y`, `JitterScale`, `JitterTrace` (writes about 400 trace lines when switched on).
- `games/ac/syndicate/include/games/ac/syndicate/game_data.hpp`: patterns `CAMERA_VP_FOR_TXAA` and `CAMERA_UPDATE_MATRICES`.
- `games/ac/syndicate/src/hooks/jitter_probe.cpp`: `[Jitter Probe]` research hook. It sets a hardware write breakpoint (DR0 on all threads) plus a vectored handler that logs unique writer stacks. It is skipped when DLAA is on. It is reusable for watching any address.

## What is known about the engine

- **TXAA call:** `TxaaResolveDX(ctx, dxCtx, dstRTV, msaaSRV, depthSRV, feedSRV, mode, w, h, depth1, depth2, motion1, motion2, mvpCurrent, mvpPrior)`. Matrices are clip = M*v, m[row*4+col]. mvpPrior equals the previous call's mvpCurrent bit for bit. Depth is reversed infinite Z.
- **Camera object** (row-vector convention, v*View*P):
  - +0x60 P, e.g. `[1.358,0,0,0; 0,2.414,0,0; 0,0,-1.00008,-1; 0,0,-0.100008,0]`. Jitter goes in P[8], P[9] (row 2, cols 0–1).
  - +0xA0 inverse P. **Not recomputed by Camera_UpdateMatrices, and never jittered by us.**
  - +0xE0 view; +0x120 view rotation; +0x160 C (identity).
  - +0x1A0 VP (via sub_141D1FED0); +0x1E0 P*View (TXAA source); +0x220 P*rotation-only view; +0x260 read by sub_141D1FED0.
  - +0x3C0 z-remap flag; +0x6A8 byte set to 1; +0x6C0 transposed VP; +0x700 transposed C.
- **`Camera_UpdateMatrices` (0x141D68080):**
  1. +0x1E0 = P*View
  2. +0x220 = P*Rot
  3. +0x1A0 = sub_141D1FED0(...)
  4. +0x6A8 = 1
  5. Camera_GetViewProjForTxaa(...)
  6. writes the transposes
- **`Camera_GetViewProjForTxaa` (0x141D41440):** a generic helper, about 87k calls a second. The TXAA pass calls it with (cam, out, cam+0x1E0) right before the resolve, on the same thread.
- **Critical:** `Camera_UpdateMatrices` runs on the main camera hundreds of times per millisecond from many worker threads at once. The earlier in-place write to P was therefore racy. The current copy-and-write-back build fixes that race, **but the flicker remains**, so the race was not (or not the only) cause.

## History of attempts (all still flicker)

| Attempt | Result |
|---|---|
| Write the jitter in place into the main camera's P only | Heavy full-screen flashing |
| Flip DLSS jitter sign (InvertJitterX/Y) | No change |
| Restore the original P right after the update | No change |
| Also jitter every camera whose P matches the main (copies) | Much better, still flickers |
| Relaxed projection matching | No change |
| `JitterPhases = 1` (constant offset, never changes) | **Still flickers.** So it's not a DLSS history/sign problem: a *constant* offset in some matrices and not in others breaks rendering |
| Race-free: run the update on a jittered private copy, write back outputs only | Still flickers |

The constant-offset result is the strongest clue. Some render path uses matrices that **don't carry the jitter** while another path does, and they must agree to the sub-pixel (depth-equal tests, or position reconstruction).

## Leading hypotheses (untested)

1. **Depth-prepass / GPU-driven world pipeline mismatch.** Structural geometry (buildings, terrain, roads) in AC Unity/Syndicate goes through a GPU-driven batch renderer with a depth prepass and likely a `DepthFunc = EQUAL` GBuffer pass. Props and characters use the classic path. If one of the two passes builds its VP from a source we don't jitter (P at +0xA0/+0x60 directly, a cached constant buffer, a different camera object, or matrices computed on the GPU), the EQUAL test fails on alternate pixels or frames. That gives black or dark surfaces, on structural geometry only. This fits every observation, including the sandbox (no buildings).
2. **Position reconstruction with an unjittered inverse.** Deferred lighting and sun shadows reconstruct world position from depth using an inverse projection or inverse VP. +0xA0 (inverse P) is never jittered, so reconstructed positions shift by the jitter. Shadow-map lookups then move and sunlit surfaces could flicker (the user noticed a possible "sun" link). Props may hide it through different bias. Cheaper to test than #1: also write a jittered inverse into +0xA0 (in the copy-back, or compute it).
3. **Matrices built outside `Camera_UpdateMatrices`.** Other code may compute `P*View` itself from +0x60 (which now always holds the unjittered P) and upload it. Before the race-free build, P was jittered in place, so those paths sometimes saw the jitter; now they never do. Both builds flicker, which is consistent with "some consumers read P directly".

## Suggested next steps

1. **Find which draws get unjittered matrices.** This is the most direct route. Hook `ID3D11DeviceContext::Map`/`Unmap` and `UpdateSubresource` on constant buffers. Each frame, compare uploaded float4x4s against the known jittered VP (+0x1E0 transposed or not) and the unjittered one (compute from the real P and View). Log which shaders or passes (the bound VS/PS pointers, render target formats, `DepthFunc` from the current depth-stencil state) receive the unjittered version. Alternative: a RenderDoc/PIX capture with `Jitter = true, JitterPhases = 1, JitterScale = 20` (exaggerated so the shift is visible). Then inspect the GBuffer/depth passes for buildings and find the cbuffer with the unjittered matrix.
2. **Quick experiments with existing INI knobs** (live, no rebuild):
   - `JitterScale = 20`, `JitterPhases = 1`: see whether buildings shift or double, or only lighting changes. A geometric shift points to #1/#3; a lighting-only change points to #2.
   - `InvertJitterX` only, or Y only, to see whether the flicker pattern is direction-dependent.
3. **Jitter the inverse projection (+0xA0)** in `detour_cam_update` (hypothesis 2). Invert the jittered P (`invert()` already exists in dlaa.cpp) and write it back too. Low cost.
4. **Find other readers of +0x60.** In IDA, search for `[reg+60h]` loads of 4x xmm near calls to the matrix multiply `sub_140009B60`. Or use the JitterProbe DR mechanism in *read* mode (RW = 11) on cam+0x80 to log every code path that reads P[8]. Each unique reader outside `Camera_UpdateMatrices` is a candidate that needs the jitter.
5. If the GPU-driven pipeline computes its own matrices, an alternative injection point is **after** constants are built: patch the uploaded cbuffer (Map/Unmap hook) for the identified passes, instead of the camera object.

## Other open items (not this task)

- RTSS overlay doesn't draw when DLAA is on (parked by the user).
- DLSS attribution and licence before release; decide whether to keep the testing-aid INI options (`InvertJitter*`, `JitterScale`, `JitterTrace`, `[Jitter Probe]`).
- `AspectRatioFix` and `LanguageUnlock` hooks skip because of missing patterns (already present before this work).
