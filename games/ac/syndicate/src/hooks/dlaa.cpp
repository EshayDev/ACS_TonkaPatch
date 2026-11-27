#include "games/ac/syndicate/hooks/dlaa.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <intrin.h>
#include <wrl/client.h>

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>

#include <safetyhook/inline_hook.hpp>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/mem/write.hpp"
#include "core/win32/pe.hpp"

#include "games/ac/syndicate/registry.hpp"

// Replaces TxaaResolveDX (see txaa_recon.cpp for the reverse-engineered API)
// with NVIDIA DLSS running at native resolution (DLAA):
//
//   1. resolve the game's 2x/4x MSAA HDR colour into a single-sample texture,
//   2. build per-pixel camera motion vectors from depth and the two camera
//      matrices TXAA is given (the game has no velocity buffer, so moving
//      objects are not covered yet),
//   3. run DLSS into a UAV texture and copy the result into TXAA's target.
//
// With NoMsaa the game renders without MSAA and never calls TXAA; DLAA then
// runs from its own pass after the game's (skipped) MSAA resolve step, in
// place on the single-sample scene (see "Own DLAA pass" below).
//
// The compute state it touches is saved and restored around the work, so the
// engine's pipeline state is untouched. (A private ID3DDeviceContextState
// would be simpler, but merely creating one stops the RTSS overlay from
// drawing.) Any failure falls back to the original TXAA resolve for the rest
// of the session.

namespace hooks {
    namespace {
        using Tag = games::ac::syndicate::DlaaHook;
        using Microsoft::WRL::ComPtr;

        using CloseFn = void (*)(void *);

        // Identifies this integration to NGX (custom engine, no NVIDIA app ID).
        constexpr const char *kNgxProjectId = "5d3f0b1c-7a2e-4c69-9f4b-2e8d1a6c3b70";

        constexpr std::string_view kShaderSource = R"hlsl(
Texture2D<float>    g_depth : register(t0);
Texture2D<float4>   g_color : register(t1);
Texture2D<float4>   g_prev  : register(t2);
Texture2D<float2>   g_mv_in : register(t3);
RWTexture2D<float2> g_mv    : register(u0);
RWTexture2D<float4> g_out   : register(u1);
RWTexture2D<float>  g_depth_out : register(u2);
SamplerState        g_linear : register(s0);

cbuffer Params : register(b0) {
    row_major float4x4 g_reproj; // current NDC -> previous clip
    float2 g_size;
    float  g_depth_scale;
    float  g_depth_bias;
    uint   g_mode;
    uint3  g_pad;
};

[numthreads(8, 8, 1)]
void cs_motion(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)g_size)) {
        return;
    }
    float  d   = g_depth.Load(int3(id.xy, 0));
    float2 uv  = (id.xy + 0.5) / g_size;
    float4 cur = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d * g_depth_scale + g_depth_bias, 1.0);
    float4 prev = mul(g_reproj, cur);
    float2 prev_ndc = prev.xy / prev.w;
    float2 prev_uv  = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
    g_mv[id.xy] = (prev_uv - uv) * g_size;
}

[numthreads(8, 8, 1)]
void cs_debug(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)g_size)) {
        return;
    }
    float2 mv = g_mv_in.Load(int3(id.xy, 0));
    float4 c  = g_color.Load(int3(id.xy, 0));
    if (g_mode == 1) {
        // Red/green = horizontal/vertical motion, full at 32 px per frame.
        g_out[id.xy] = float4(saturate(abs(mv) / 32.0), 0.0, 1.0);
    } else {
        // Difference to last frame fetched along the motion vector: black where
        // the vectors line the two frames up, bright where they do not.
        float2 uv  = (id.xy + 0.5 + mv) / g_size;
        float4 p   = g_prev.SampleLevel(g_linear, uv, 0);
        float3 err = abs(c.rgb - p.rgb) / (max(c.rgb, p.rgb) + 1e-3);
        g_out[id.xy] = float4(err, 1.0);
    }
}

// NoMsaa: the scene depth buffer (any depth format) into R32_FLOAT.
[numthreads(8, 8, 1)]
void cs_depth(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)g_size)) {
        return;
    }
    g_depth_out[id.xy] = g_depth.Load(int3(id.xy, 0));
}
)hlsl";

        struct alignas(16) Constants {
            std::array<float, 16>         reproj {};
            std::array<float, 2>          size {};
            float                         depth_scale {};
            float                         depth_bias {};
            std::uint32_t                 mode {};
            std::array<std::uint32_t, 3>  pad {};
        };
        static_assert(sizeof(Constants) == 96);

        struct DeviceObjects {
            ComPtr<ID3D11Device>          device;
            ComPtr<ID3D11ComputeShader>   cs_motion;
            ComPtr<ID3D11ComputeShader>   cs_debug;
            ComPtr<ID3D11ComputeShader>   cs_depth;
            ComPtr<ID3D11Buffer>          constants;
            ComPtr<ID3D11SamplerState>    linear;
            NVSDK_NGX_Parameter          *ngx_params = nullptr;
            bool                          ngx_init   = false;
        };

        struct SizedObjects {
            UINT                              width  = 0;
            UINT                              height = 0;
            DXGI_FORMAT                       color_format = DXGI_FORMAT_UNKNOWN;
            DXGI_FORMAT                       out_format   = DXGI_FORMAT_UNKNOWN;
            ComPtr<ID3D11Texture2D>           color;
            ComPtr<ID3D11ShaderResourceView>  color_srv;
            ComPtr<ID3D11Texture2D>           prev;
            ComPtr<ID3D11ShaderResourceView>  prev_srv;
            ComPtr<ID3D11Texture2D>           mv;
            ComPtr<ID3D11ShaderResourceView>  mv_srv;
            ComPtr<ID3D11UnorderedAccessView> mv_uav;
            ComPtr<ID3D11Texture2D>           out;
            ComPtr<ID3D11UnorderedAccessView> out_uav;
            ComPtr<ID3D11Texture2D>           depth; // NoMsaa: R32_FLOAT copy of the scene depth
            ComPtr<ID3D11ShaderResourceView>  depth_srv;
            ComPtr<ID3D11UnorderedAccessView> depth_uav;
        };

        struct Feature {
            NVSDK_NGX_Handle *handle         = nullptr;
            int               preset         = -1;
            bool              depth_inverted = false;
        };

        safetyhook::InlineHook g_resolve;
        safetyhook::InlineHook g_close;
        HMODULE                g_txaa = nullptr;
        HMODULE                g_self = nullptr;

        std::mutex    g_mutex;
        DeviceObjects g_dev;
        SizedObjects  g_sized;
        Feature       g_feature;

        std::array<float, 16> g_last_current {};
        bool                  g_have_last = false;
        bool                  g_announced = false;
        std::atomic<bool>     g_failed {false};

        // DebugView probe: reads the depth buffer back to the CPU every couple
        // of seconds and logs it beside the camera matrices, to pin down what
        // the depth values mean. Stalls the GPU; debug only.
        ComPtr<ID3D11Texture2D> g_probe_tex;
        ULONGLONG               g_probe_last = 0;

        // ---- Sub-pixel jitter (phase 2) ----
        //
        // The engine renders without jitter. Camera_UpdateMatrices(camera)
        // rebuilds every view-projection of a camera from its projection at
        // +0x60 and its view at +0xE0 (row-vector, v * View * P). Adding an
        // offset to P[2][0] / P[2][1] shifts NDC x / y by that offset (w = -z),
        // so every matrix the game derives is jittered consistently.
        //
        // Only the main camera is jittered: the one the TXAA pass reads, which
        // calls Camera_GetViewProjForTxaa(camera, out, camera + 0x1E0) right
        // before the resolve, on the same thread.
        //
        // The resolve does not need to know which offset was used for the
        // frame it gets (the camera update can run a frame ahead on another
        // thread): it reads it back from the matrix. In clip = M * v form,
        // jitter turns row0 into row0 + ox * row3, and the unjittered row0 is
        // perpendicular to row3 in xyz (they are the view's x and z axes,
        // scaled), so ox = dot3(row0, row3) / dot3(row3, row3); same for y.
        constexpr std::size_t kTxaaVpOffset   = 0x1E0; // source of TXAA's matrix

        safetyhook::InlineHook g_cam_vp;

        std::atomic<void *>        g_main_camera {nullptr};
        thread_local void         *t_txaa_camera = nullptr;
        std::atomic<std::uint32_t> g_resolve_count {0};
        std::atomic<ULONGLONG>     g_last_resolve_tick {0};
        std::atomic<std::uint32_t> g_jit_width {0};
        std::atomic<std::uint32_t> g_jit_height {0};

        // The game keeps several camera objects for the main view (copies used
        // by other passes). All of them must carry the same jitter, or passes
        // that depth-test against each other stop lining up. A camera counts
        // as a copy of the main one when its projection matches apart from the
        // depth terms.
        struct JitterState {
            std::mutex            mutex;
            std::array<float, 16> main_proj {};
            bool                  have_main     = false;
            std::uint32_t         seen_resolves = ~0U;
            std::uint32_t         index         = 0;
            std::uint64_t         copies_logged = 0;
            std::array<void *, 64> seen {}; // cameras jittered, for logging
            std::size_t           seen_count = 0;
            std::array<std::array<float, 16>, 8> history {}; // recent main projections
            std::size_t           history_count  = 0;
            std::size_t           history_next   = 0;
            std::uint32_t         history_logged = 0;
            std::array<void *, 64> rejected {}; // near misses, for logging
            std::size_t           rejected_count = 0;
        };
        JitterState   g_jit;
        std::uint32_t g_jit_logged = 0; // under g_mutex

        auto halton(std::uint32_t i, std::uint32_t b) -> float {
            float f = 1.0F;
            float r = 0.0F;
            while (i > 0) {
                f /= static_cast<float>(b);
                r += f * static_cast<float>(i % b);
                i /= b;
            }
            return r;
        }

        auto jitter_wanted() -> bool {
            if (g_failed.load(std::memory_order_relaxed) || !games::ac::syndicate::registry().enabled<Tag>() ||
                !games::ac::syndicate::registry().config<Tag>().jitter.get()) {
                return false;
            }
            // Only while DLAA is actually resolving (TXAA selected, in game).
            return GetTickCount64() - g_last_resolve_tick.load(std::memory_order_relaxed) < 500;
        }

        // NDC offset for the current frame; call with g_jit.mutex held.
        auto frame_offset() -> std::array<float, 2> {
            const unsigned w = g_jit_width.load(std::memory_order_relaxed);
            const unsigned h = g_jit_height.load(std::memory_order_relaxed);
            if (w == 0 || h == 0 || !jitter_wanted()) {
                return {0.0F, 0.0F};
            }
            // One step per resolved frame, however often the cameras update.
            const std::uint32_t resolves = g_resolve_count.load(std::memory_order_relaxed);
            if (resolves != g_jit.seen_resolves) {
                g_jit.seen_resolves = resolves;
                ++g_jit.index;
            }
            const auto &cfg    = games::ac::syndicate::registry().config<Tag>();
            const auto  phases = static_cast<std::uint32_t>(std::clamp(cfg.jitter_phases.get(), 1, 256));
            const std::uint32_t i     = (g_jit.index % phases) + 1;
            const float         scale = cfg.jitter_scale.get();
            const float         jx    = (halton(i, 2) - 0.5F) * scale; // pixels, +x right
            const float         jy    = (halton(i, 3) - 0.5F) * scale; // pixels, +y down
            const std::array<float, 2> off {2.0F * jx / static_cast<float>(w), -2.0F * jy / static_cast<float>(h)};
            return off;
        }

        // Same field of view and centre as the main camera; the depth terms
        // (column 2: near / far) may differ, since the engine draws depth
        // ranges such as distant buildings with cameras of their own.
        auto same_screen_projection(const std::array<float, 16> &a, const std::array<float, 16> &b) -> bool {
            for (std::size_t i = 0; i < 16; ++i) {
                if (i % 4 == 2) {
                    continue;
                }
                // Cameras set up separately can differ by float rounding.
                if (std::abs(a[i] - b[i]) > 1e-4F * std::max(1.0F, std::abs(b[i]))) {
                    return false;
                }
            }
            return true;
        }

        // Camera_SetProjection(camera, P) (0x141D57500) is the only code that
        // writes a camera's projection. It runs thousands of times a second and
        // derives everything from P in one go: the view-projections (through
        // Camera_UpdateMatrices), the inverse projection at +0xA0 and several
        // transposed copies that go straight into constant buffers. Handing it
        // a jittered P keeps all of them consistent, and the camera never holds
        // an unjittered projection that another thread could read.
        safetyhook::InlineHook g_cam_set_proj;

        // Anything larger in P[2][0..1] is a real off-centre projection, not
        // an earlier jitter (which is at most a few pixels in NDC).
        constexpr float kMaxJitterNdc = 0.01F;

        // Turns the incoming projection into the jittered one; false when the
        // camera is not the main view (or a copy of it).
        auto jitter_for(void *camera, std::array<float, 16> &proj, void *ret) -> bool {
            if (std::abs(proj[8]) > kMaxJitterNdc || std::abs(proj[9]) > kMaxJitterNdc) {
                static std::atomic<int> logged {0};
                if (logged.fetch_add(1) < 8) {
                    log::get()->info("DLAA: off-centre projection on camera {} ({:+.5f} {:+.5f}), not jittered", camera,
                                     proj[8], proj[9]);
                }
                return false;
            }
            // The caller may pass a projection it copied from a jittered camera.
            proj[8] = 0.0F;
            proj[9] = 0.0F;
            const bool             is_main = camera == g_main_camera.load(std::memory_order_relaxed);
            const std::scoped_lock lock(g_jit.mutex);
            bool known = false;
            for (std::size_t i = 0; i < g_jit.history_count; ++i) {
                if (same_screen_projection(proj, g_jit.history[i])) {
                    known = true;
                    break;
                }
            }
            if (is_main) {
                g_jit.main_proj = proj;
                g_jit.have_main = true;
                // The main camera is set up with more than one projection
                // (passes with their own field of view); copies may use any.
                if (!known) {
                    g_jit.history[g_jit.history_next] = proj;
                    g_jit.history_next  = (g_jit.history_next + 1) % g_jit.history.size();
                    g_jit.history_count = std::min(g_jit.history_count + 1, g_jit.history.size());
                    if (g_jit.history_logged < 32) {
                        ++g_jit.history_logged;
                        log::get()->info("DLAA: main camera projection P00 {:.7g} P11 {:.7g} P[3] {:.7g} P[7] {:.7g} P[11] {:.7g} P[12] {:.7g} P[13] {:.7g} P[15] {:.7g}",
                                         proj[0], proj[5], proj[3], proj[7], proj[11], proj[12], proj[13], proj[15]);
                    }
                }
            } else if (!g_jit.have_main || !known) {
                // Log cameras with nearly the main field of view that are left alone.
                if (g_jit.have_main && std::abs(proj[0] / g_jit.main_proj[0] - 1.0F) < 0.05F &&
                    std::abs(proj[5] / g_jit.main_proj[5] - 1.0F) < 0.05F && g_jit.rejected_count < g_jit.rejected.size() &&
                    std::ranges::find(g_jit.rejected.begin(),
                                      g_jit.rejected.begin() + static_cast<std::ptrdiff_t>(g_jit.rejected_count),
                                      camera) == g_jit.rejected.begin() + static_cast<std::ptrdiff_t>(g_jit.rejected_count)) {
                    g_jit.rejected[g_jit.rejected_count++] = camera;
                    const auto &m = g_jit.main_proj;
                    log::get()->info("DLAA: not jittering camera {} (ret {}): P [{:.7g} {:.7g} {:.7g} {:.7g} | {:.7g} {:.7g} {:.7g} {:.7g} | {:.7g} {:.7g} {:.7g} {:.7g} | {:.7g} {:.7g} {:.7g} {:.7g}] main [{:.7g} {:.7g} {:.7g} {:.7g} | {:.7g} {:.7g} {:.7g} {:.7g} | {:.7g} {:.7g} {:.7g} {:.7g} | {:.7g} {:.7g} {:.7g} {:.7g}]",
                                     camera, ret, proj[0], proj[1], proj[2], proj[3], proj[4], proj[5], proj[6], proj[7], proj[8],
                                     proj[9], proj[10], proj[11], proj[12], proj[13], proj[14], proj[15], m[0], m[1], m[2],
                                     m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
                }
                return false;
            }
            const auto off = frame_offset();
            if (std::ranges::find(g_jit.seen.begin(), g_jit.seen.begin() + static_cast<std::ptrdiff_t>(g_jit.seen_count),
                                  camera) == g_jit.seen.begin() + static_cast<std::ptrdiff_t>(g_jit.seen_count) &&
                g_jit.seen_count < g_jit.seen.size()) {
                g_jit.seen[g_jit.seen_count++] = camera;
                log::get()->info("DLAA: jittering camera {} ({}); {} so far", camera,
                                 is_main ? "main" : "copy of the main", g_jit.seen_count);
            }
            proj[8] = -off[0];
            proj[9] = -off[1];
            return true;
        }

        // The HUD and the markers attached to the world (zipline icons and the
        // like) are drawn after anti-aliasing by one pass function (0x141D2E950),
        // with the main camera. It sets the camera's projection three times: the
        // view's projection (renderer view + 0x320) at the start and end, and a
        // projection the renderer keeps for the HUD (renderer + 0x1BB0) between.
        // Jittering any of them shakes the HUD, so projections set from these
        // calls are left alone.
        std::array<std::uintptr_t, 3> g_hud_proj_rets {}; // return addresses of those calls

        auto is_hud_proj_call(std::uintptr_t ret) -> bool {
            return ret != 0 && std::ranges::find(g_hud_proj_rets, ret) != g_hud_proj_rets.end();
        }

        auto __fastcall detour_cam_set_proj(void *camera, const float *proj) -> void * {
            if (camera == nullptr || proj == nullptr || g_main_camera.load(std::memory_order_relaxed) == nullptr) {
                return g_cam_set_proj.call<void *>(camera, proj);
            }
            if (is_hud_proj_call(reinterpret_cast<std::uintptr_t>(_ReturnAddress()))) { // NOLINT
                alignas(16) std::array<float, 16> p {};
                std::memcpy(p.data(), proj, sizeof(p));
                if (std::abs(p[8]) <= kMaxJitterNdc && std::abs(p[9]) <= kMaxJitterNdc) {
                    p[8] = 0.0F; // in case it was copied from a jittered camera
                    p[9] = 0.0F;
                }
                return g_cam_set_proj.call<void *>(camera, p.data());
            }
            alignas(16) std::array<float, 16> p {};
            std::memcpy(p.data(), proj, sizeof(p));
            if (!jitter_for(camera, p, _ReturnAddress())) {
                return g_cam_set_proj.call<void *>(camera, proj);
            }
            return g_cam_set_proj.call<void *>(camera, p.data());
        }

        auto __fastcall detour_cam_vp(void *camera, void *out, const void *src) -> void * {
            if (src == static_cast<const std::byte *>(camera) + kTxaaVpOffset) { // NOLINT
                t_txaa_camera = camera;
            }
            return g_cam_vp.call<void *>(camera, out, src);
        }

        struct Unjittered {
            std::array<float, 16> m {};
            float                 ox = 0.0F; // NDC offset found in the matrix
            float                 oy = 0.0F;
        };

        auto unjitter(const float *src) -> Unjittered {
            Unjittered u;
            std::memcpy(u.m.data(), src, sizeof(u.m));
            const double r3[3] = {src[12], src[13], src[14]}; // NOLINT
            const double len   = r3[0] * r3[0] + r3[1] * r3[1] + r3[2] * r3[2];
            if (len <= 0.0) {
                return u;
            }
            const auto along = [&](int row) {
                return (src[row * 4 + 0] * r3[0] + src[row * 4 + 1] * r3[1] + src[row * 4 + 2] * r3[2]) / len; // NOLINT
            };
            const double ox = along(0);
            const double oy = along(1);
            for (int c = 0; c < 4; ++c) {
                u.m[static_cast<std::size_t>(c)]     = static_cast<float>(src[c] - ox * src[12 + c]);     // NOLINT
                u.m[static_cast<std::size_t>(4 + c)] = static_cast<float>(src[4 + c] - oy * src[12 + c]); // NOLINT
            }
            u.ox = static_cast<float>(ox);
            u.oy = static_cast<float>(oy);
            return u;
        }

        auto mat_str(const float *m) -> std::string {
            std::string s;
            for (int r = 0; r < 4; ++r) {
                s += std::format(" [{:.6g} {:.6g} {:.6g} {:.6g}]",
                                 m[r * 4 + 0], m[r * 4 + 1], m[r * 4 + 2], m[r * 4 + 3]); // NOLINT
            }
            return s;
        }

        void probe_depth(ID3D11DeviceContext      *ctx,
                         ID3D11ShaderResourceView *depth,
                         const float              *mvp_current,
                         const float              *mvp_prior,
                         const std::array<double, 16> &reproj,
                         float                     depth_scale,
                         float                     depth_bias) {
            const ULONGLONG now = GetTickCount64();
            if (now - g_probe_last < 2000) {
                return;
            }
            g_probe_last = now;

            ComPtr<ID3D11Resource>  res;
            ComPtr<ID3D11Texture2D> tex;
            depth->GetResource(&res);
            if (FAILED(res.As(&tex))) {
                return;
            }
            D3D11_TEXTURE2D_DESC td {};
            tex->GetDesc(&td);
            D3D11_SHADER_RESOURCE_VIEW_DESC vd {};
            depth->GetDesc(&vd);

            D3D11_TEXTURE2D_DESC sd = td;
            sd.MipLevels      = 1;
            sd.ArraySize      = 1;
            sd.SampleDesc     = {1, 0};
            sd.Usage          = D3D11_USAGE_STAGING;
            sd.BindFlags      = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            sd.MiscFlags      = 0;
            if (g_probe_tex) {
                D3D11_TEXTURE2D_DESC have {};
                g_probe_tex->GetDesc(&have);
                if (have.Width != sd.Width || have.Height != sd.Height || have.Format != sd.Format) {
                    g_probe_tex.Reset();
                }
            }
            if (!g_probe_tex && FAILED(g_dev.device->CreateTexture2D(&sd, nullptr, &g_probe_tex))) {
                log::get()->warn("DLAA probe: staging texture failed");
                return;
            }
            ctx->CopySubresourceRegion(g_probe_tex.Get(), 0, 0, 0, 0, tex.Get(), 0, nullptr);
            D3D11_MAPPED_SUBRESOURCE m {};
            if (FAILED(ctx->Map(g_probe_tex.Get(), 0, D3D11_MAP_READ, 0, &m))) {
                log::get()->warn("DLAA probe: map failed");
                return;
            }
            const auto *base = static_cast<const std::uint8_t *>(m.pData);
            auto at = [&](UINT x, UINT y) -> float {
                float v = 0.0F;
                std::memcpy(&v, base + static_cast<std::size_t>(y) * m.RowPitch + x * 4U, 4); // NOLINT
                return v;
            };

            float  lo = 3.4e38F, hi = -3.4e38F;
            double sum = 0.0;
            int    n   = 0;
            for (UINT y = 0; y < sd.Height; y += 8) {
                for (UINT x = 0; x < sd.Width; x += 8) {
                    const float v = at(x, y);
                    lo = (std::min)(lo, v);
                    hi = (std::max)(hi, v);
                    sum += v;
                    ++n;
                }
            }
            log::get()->info("DLAA probe: depth tex fmt {} {}x{} mips {} samples {}, view fmt {} dim {}; "
                             "min {:.6g} max {:.6g} mean {:.6g}",
                             static_cast<int>(td.Format), td.Width, td.Height, td.MipLevels,
                             td.SampleDesc.Count, static_cast<int>(vd.Format),
                             static_cast<int>(vd.ViewDimension), lo, hi, n > 0 ? sum / n : 0.0);

            // A 5x3 grid of samples with the motion vector the shader computes there.
            for (int gy = 1; gy <= 3; ++gy) {
                std::string line;
                for (int gx = 1; gx <= 5; ++gx) {
                    const UINT  x = sd.Width * static_cast<UINT>(gx) / 6;
                    const UINT  y = sd.Height * static_cast<UINT>(gy) / 4;
                    const float d = at(x, y);
                    const double u  = (x + 0.5) / sd.Width;
                    const double v  = (y + 0.5) / sd.Height;
                    const std::array<double, 4> c {u * 2 - 1, 1 - v * 2, d * depth_scale + depth_bias, 1.0};
                    std::array<double, 4> p {};
                    for (std::size_t r = 0; r < 4; ++r) {
                        for (std::size_t k = 0; k < 4; ++k) {
                            p.at(r) += reproj.at(r * 4 + k) * c.at(k);
                        }
                    }
                    const double pu  = (p[0] / p[3]) * 0.5 + 0.5;
                    const double pv  = 0.5 - (p[1] / p[3]) * 0.5;
                    line += std::format(" ({},{}) d={:.6g} mv=({:.2f},{:.2f})", x, y, d,
                                        (pu - u) * sd.Width, (pv - v) * sd.Height);
                }
                log::get()->info("DLAA probe:{}", line);
            }
            ctx->Unmap(g_probe_tex.Get(), 0);
            log::get()->info("DLAA probe: current{}", mat_str(mvp_current));
            log::get()->info("DLAA probe: prior  {}", mat_str(mvp_prior));
        }

        auto hr_str(HRESULT hr) -> std::string {
            return std::format("0x{:08X}", static_cast<std::uint32_t>(hr));
        }

        // NVSDK_NGX_FAILED compares an unsigned mask against the enum.
        auto ngx_failed(NVSDK_NGX_Result r) -> bool {
            return (static_cast<std::uint32_t>(r) & 0xFFF00000U) ==
                   static_cast<std::uint32_t>(NVSDK_NGX_Result_Fail);
        }

        auto ngx_str(NVSDK_NGX_Result r) -> std::string {
            return std::format("0x{:08X}", static_cast<std::uint32_t>(r));
        }

        void NVSDK_CONV ngx_log(const char             *message,
                                NVSDK_NGX_Logging_Level /*level*/,
                                NVSDK_NGX_Feature       /*source*/) {
            std::string_view sv = message != nullptr ? message : "";
            while (!sv.empty() && (sv.back() == '\n' || sv.back() == '\r')) {
                sv.remove_suffix(1);
            }
            if (!sv.empty()) {
                log::get()->debug("NGX: {}", sv);
            }
        }

        // Fails for the rest of the session: the original TXAA resolve takes over.
        auto fail(std::string_view what) -> bool {
            log::get()->error("DLAA: {}; falling back to TXAA", what);
            g_failed.store(true, std::memory_order_relaxed);
            return false;
        }

        // ---- 4x4 matrices, m[row * 4 + col], clip = M * v -------------------

        using Mat4 = std::array<double, 16>;

        auto to_mat(const float *m) -> Mat4 {
            Mat4 r {};
            for (std::size_t i = 0; i < 16; ++i) {
                r.at(i) = static_cast<double>(m[i]); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
            }
            return r;
        }

        auto mul(const Mat4 &a, const Mat4 &b) -> Mat4 {
            Mat4 r {};
            for (std::size_t row = 0; row < 4; ++row) {
                for (std::size_t col = 0; col < 4; ++col) {
                    double s = 0.0;
                    for (std::size_t k = 0; k < 4; ++k) {
                        s += a.at(row * 4 + k) * b.at(k * 4 + col);
                    }
                    r.at(row * 4 + col) = s;
                }
            }
            return r;
        }

        auto invert(const Mat4 &m, Mat4 &out) -> bool {
            Mat4 inv {};
            inv[0]  = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] +
                     m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
            inv[4]  = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] -
                     m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
            inv[8]  = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] +
                     m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
            inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] -
                      m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
            inv[1]  = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] -
                     m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
            inv[5]  = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] +
                     m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
            inv[9]  = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] -
                     m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
            inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] +
                      m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
            inv[2]  = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] +
                     m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
            inv[6]  = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] -
                     m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
            inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] +
                      m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
            inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] -
                      m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
            inv[3]  = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] -
                     m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
            inv[7]  = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] +
                     m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
            inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] -
                      m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
            inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] +
                      m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];

            const double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
            if (det == 0.0 || det != det) {
                return false;
            }
            for (auto &v : inv) {
                v /= det;
            }
            out = inv;
            return true;
        }

        // ---- device-level setup --------------------------------------------

        auto compile(std::string_view entry, ComPtr<ID3D11ComputeShader> &out) -> bool {
            static HMODULE compiler =
                LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (compiler == nullptr) {
                return fail("d3dcompiler_47.dll not found");
            }
            const auto compile_fn =
                reinterpret_cast<pD3DCompile>(GetProcAddress(compiler, "D3DCompile"));
            if (compile_fn == nullptr) {
                return fail("D3DCompile not exported");
            }
            ComPtr<ID3DBlob> code;
            ComPtr<ID3DBlob> errors;
            const std::string entry_str(entry);
            const HRESULT     hr = compile_fn(kShaderSource.data(),
                                          kShaderSource.size(),
                                          "tonkapatch_dlaa.hlsl",
                                          nullptr,
                                          nullptr,
                                          entry_str.c_str(),
                                          "cs_5_0",
                                          D3DCOMPILE_OPTIMIZATION_LEVEL3,
                                          0,
                                          &code,
                                          &errors);
            if (FAILED(hr)) {
                const std::string_view msg =
                    errors ? std::string_view(static_cast<const char *>(errors->GetBufferPointer()),
                                              errors->GetBufferSize())
                           : std::string_view {};
                return fail(std::format("shader {} failed to compile ({}): {}", entry, hr_str(hr), msg));
            }
            const HRESULT hr2 = g_dev.device->CreateComputeShader(
                code->GetBufferPointer(), code->GetBufferSize(), nullptr, &out);
            if (FAILED(hr2)) {
                return fail(std::format("CreateComputeShader({}) failed: {}", entry, hr_str(hr2)));
            }
            return true;
        }

        void release_sized() {
            g_sized = SizedObjects {};
        }

        void release_feature() {
            if (g_feature.handle != nullptr) {
                NVSDK_NGX_D3D11_ReleaseFeature(g_feature.handle);
            }
            g_feature = Feature {};
        }

        auto init_device(ID3D11Device *device) -> bool {
            g_dev.device = device;

            HRESULT hr = S_OK;

            if (!compile("cs_motion", g_dev.cs_motion) || !compile("cs_debug", g_dev.cs_debug) ||
                !compile("cs_depth", g_dev.cs_depth)) {
                return false;
            }

            D3D11_BUFFER_DESC cb {};
            cb.ByteWidth      = sizeof(Constants);
            cb.Usage          = D3D11_USAGE_DYNAMIC;
            cb.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
            cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            hr                = device->CreateBuffer(&cb, nullptr, &g_dev.constants);
            if (FAILED(hr)) {
                return fail(std::format("CreateBuffer failed: {}", hr_str(hr)));
            }

            D3D11_SAMPLER_DESC sd {};
            sd.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxLOD   = D3D11_FLOAT32_MAX;
            hr          = device->CreateSamplerState(&sd, &g_dev.linear);
            if (FAILED(hr)) {
                return fail(std::format("CreateSamplerState failed: {}", hr_str(hr)));
            }
            return true;
        }

        // NGX is set up on first use by DLSS, so DebugView runs never load it.
        auto init_ngx(ID3D11Device *device) -> bool {
            // NGX looks for nvngx_dlss.dll in the game folder and then in the
            // folder this ASI was loaded from, where the release ships it.
            static const std::wstring plugin_dir = win32::get_module_path(g_self).parent_path().wstring();
            static const wchar_t     *paths[]    = {plugin_dir.c_str()};

            NVSDK_NGX_FeatureCommonInfo info {};
            info.PathListInfo.Path                 = paths;
            info.PathListInfo.Length               = 1;
            // With [Logging] Enabled = false the logger is level off. NGX then
            // gets no other sinks, so it writes none of its own nvngx*.log /
            // nvsdk_ngx.log files next to the ASI. The callback stays set either
            // way: NGX requires one whenever DisableOtherLoggingSinks is true and
            // fails Init without it, and with the logger off it discards lines.
            const bool logging = log::get()->should_log(spdlog::level::critical);
            info.LoggingInfo.LoggingCallback          = &ngx_log;
            info.LoggingInfo.MinimumLoggingLevel      = logging ? NVSDK_NGX_LOGGING_LEVEL_ON : NVSDK_NGX_LOGGING_LEVEL_OFF;
            info.LoggingInfo.DisableOtherLoggingSinks = !logging;

            NVSDK_NGX_Result r = NVSDK_NGX_D3D11_Init_with_ProjectID(kNgxProjectId,
                                                                     NVSDK_NGX_ENGINE_TYPE_CUSTOM,
                                                                     "1.0",
                                                                     plugin_dir.c_str(),
                                                                     device,
                                                                     &info);
            if (ngx_failed(r)) {
                return fail(std::format("NGX init failed ({}), needs an NVIDIA RTX GPU and a recent driver",
                                        ngx_str(r)));
            }
            g_dev.ngx_init = true;

            r = NVSDK_NGX_D3D11_GetCapabilityParameters(&g_dev.ngx_params);
            if (ngx_failed(r) || g_dev.ngx_params == nullptr) {
                return fail(std::format("NGX GetCapabilityParameters failed ({})", ngx_str(r)));
            }

            int available     = 0;
            int needs_driver  = 0;
            int init_result   = 0;
            NVSDK_NGX_Parameter_GetI(g_dev.ngx_params, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
            NVSDK_NGX_Parameter_GetI(g_dev.ngx_params, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_driver);
            NVSDK_NGX_Parameter_GetI(g_dev.ngx_params, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &init_result);
            if (needs_driver != 0) {
                return fail("DLSS needs a newer NVIDIA driver");
            }
            if (available == 0) {
                return fail(std::format("DLSS is not available (init result {}), is nvngx_dlss.dll next to the ASI?",
                                        ngx_str(static_cast<NVSDK_NGX_Result>(init_result))));
            }
            log::get()->info("DLAA: NGX ready, DLSS available");
            return true;
        }

        // ---- size-dependent resources --------------------------------------

        auto make_tex(UINT w, UINT h, DXGI_FORMAT fmt, UINT bind, ComPtr<ID3D11Texture2D> &tex) -> HRESULT {
            D3D11_TEXTURE2D_DESC d {};
            d.Width            = w;
            d.Height           = h;
            d.MipLevels        = 1;
            d.ArraySize        = 1;
            d.Format           = fmt;
            d.SampleDesc.Count = 1;
            d.Usage            = D3D11_USAGE_DEFAULT;
            d.BindFlags        = bind;
            return g_dev.device->CreateTexture2D(&d, nullptr, &tex);
        }

        auto ensure_sized(UINT w, UINT h, DXGI_FORMAT color_fmt, DXGI_FORMAT out_fmt) -> bool {
            if (g_sized.color && g_sized.width == w && g_sized.height == h &&
                g_sized.color_format == color_fmt && g_sized.out_format == out_fmt) {
                return true;
            }
            release_sized();
            release_feature();
            g_have_last = false;

            auto *dev        = g_dev.device.Get();
            constexpr UINT srv = D3D11_BIND_SHADER_RESOURCE;
            constexpr UINT uav = D3D11_BIND_UNORDERED_ACCESS;
            HRESULT hr = make_tex(w, h, color_fmt, srv, g_sized.color);
            if (SUCCEEDED(hr)) hr = dev->CreateShaderResourceView(g_sized.color.Get(), nullptr, &g_sized.color_srv);
            if (SUCCEEDED(hr)) hr = make_tex(w, h, color_fmt, srv, g_sized.prev);
            if (SUCCEEDED(hr)) hr = dev->CreateShaderResourceView(g_sized.prev.Get(), nullptr, &g_sized.prev_srv);
            if (SUCCEEDED(hr)) hr = make_tex(w, h, DXGI_FORMAT_R16G16_FLOAT, srv | uav, g_sized.mv);
            if (SUCCEEDED(hr)) hr = dev->CreateShaderResourceView(g_sized.mv.Get(), nullptr, &g_sized.mv_srv);
            if (SUCCEEDED(hr)) hr = dev->CreateUnorderedAccessView(g_sized.mv.Get(), nullptr, &g_sized.mv_uav);
            if (SUCCEEDED(hr)) hr = make_tex(w, h, out_fmt, srv | uav, g_sized.out);
            if (SUCCEEDED(hr)) hr = dev->CreateUnorderedAccessView(g_sized.out.Get(), nullptr, &g_sized.out_uav);
            if (SUCCEEDED(hr)) hr = make_tex(w, h, DXGI_FORMAT_R32_FLOAT, srv | uav, g_sized.depth);
            if (SUCCEEDED(hr)) hr = dev->CreateShaderResourceView(g_sized.depth.Get(), nullptr, &g_sized.depth_srv);
            if (SUCCEEDED(hr)) hr = dev->CreateUnorderedAccessView(g_sized.depth.Get(), nullptr, &g_sized.depth_uav);
            if (FAILED(hr)) {
                release_sized();
                return fail(std::format("creating {}x{} textures failed: {}", w, h, hr_str(hr)));
            }
            g_sized.width        = w;
            g_sized.height       = h;
            g_sized.color_format = color_fmt;
            g_sized.out_format   = out_fmt;
            log::get()->info("DLAA: textures created for {}x{} (colour format {}, output format {})",
                             w, h, static_cast<int>(color_fmt), static_cast<int>(out_fmt));
            return true;
        }

        auto ensure_feature(ID3D11DeviceContext *ctx, int preset, bool depth_inverted) -> bool {
            if (!g_dev.ngx_init && !init_ngx(g_dev.device.Get())) {
                return false;
            }
            if (g_feature.handle != nullptr && g_feature.preset == preset &&
                g_feature.depth_inverted == depth_inverted) {
                return true;
            }
            release_feature();
            g_have_last = false;

            NVSDK_NGX_Parameter_SetUI(g_dev.ngx_params,
                                      NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
                                      static_cast<unsigned int>(preset));

            NVSDK_NGX_DLSS_Create_Params cp {};
            cp.Feature.InWidth            = g_sized.width;
            cp.Feature.InHeight           = g_sized.height;
            cp.Feature.InTargetWidth      = g_sized.width;
            cp.Feature.InTargetHeight     = g_sized.height;
            cp.Feature.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_DLAA;
            cp.InFeatureCreateFlags       = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
                                      NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                      NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
            if (depth_inverted) {
                cp.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
            }

            NVSDK_NGX_Handle *handle = nullptr;
            const NVSDK_NGX_Result r = NGX_D3D11_CREATE_DLSS_EXT(ctx, &handle, g_dev.ngx_params, &cp);
            if (ngx_failed(r) || handle == nullptr) {
                return fail(std::format("creating the DLSS feature failed ({})", ngx_str(r)));
            }
            g_feature.handle         = handle;
            g_feature.preset         = preset;
            g_feature.depth_inverted = depth_inverted;
            log::get()->info("DLAA: DLSS feature created, {}x{}, preset {}, depth {}",
                             g_sized.width,
                             g_sized.height,
                             preset > 0 ? std::string(1, static_cast<char>('A' + preset - 1)) : "default",
                             depth_inverted ? "inverted" : "normal");
            return true;
        }

        // Saves the compute state our work touches and restores it on every
        // exit path.
        class StateScope {
          public:
            explicit StateScope(ID3D11DeviceContext *ctx) : ctx_(ctx) {
                ctx_->CSGetShader(&cs_, nullptr, nullptr);
                ctx_->CSGetConstantBuffers(0, kCb, cbs_.data());
                ctx_->CSGetSamplers(0, kSamp, samps_.data());
                ctx_->CSGetShaderResources(0, kSrv, srvs_.data());
                ctx_->CSGetUnorderedAccessViews(0, kUav, uavs_.data());
            }
            ~StateScope() {
                ctx_->CSSetShader(cs_, nullptr, 0);
                ctx_->CSSetConstantBuffers(0, kCb, cbs_.data());
                ctx_->CSSetSamplers(0, kSamp, samps_.data());
                ctx_->CSSetShaderResources(0, kSrv, srvs_.data());
                ctx_->CSSetUnorderedAccessViews(0, kUav, uavs_.data(), nullptr);
                release(cs_);
                for (auto *p : cbs_) release(p);
                for (auto *p : samps_) release(p);
                for (auto *p : srvs_) release(p);
                for (auto *p : uavs_) release(p);
            }
            StateScope(const StateScope &)            = delete;
            StateScope &operator=(const StateScope &) = delete;

          private:
            template<class T>
            static void release(T *p) {
                if (p != nullptr) {
                    p->Release();
                }
            }
            static constexpr UINT kCb   = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
            static constexpr UINT kSamp = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
            static constexpr UINT kSrv  = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
            static constexpr UINT kUav  = D3D11_PS_CS_UAV_REGISTER_COUNT;

            ID3D11DeviceContext                           *ctx_;
            ID3D11ComputeShader                           *cs_ = nullptr;
            std::array<ID3D11Buffer *, kCb>               cbs_ {};
            std::array<ID3D11SamplerState *, kSamp>       samps_ {};
            std::array<ID3D11ShaderResourceView *, kSrv>  srvs_ {};
            std::array<ID3D11UnorderedAccessView *, kUav> uavs_ {};
        };

        void clear_cs(ID3D11DeviceContext *ctx) {
            std::array<ID3D11ShaderResourceView *, 4>  no_srv {};
            std::array<ID3D11UnorderedAccessView *, 3> no_uav {};
            ctx->CSSetShaderResources(0, static_cast<UINT>(no_srv.size()), no_srv.data());
            ctx->CSSetUnorderedAccessViews(0, static_cast<UINT>(no_uav.size()), no_uav.data(), nullptr);
        }

        auto run_core(ID3D11DeviceContext      *ctx,
                      ID3D11Texture2D          *msaa_tex,
                      DXGI_FORMAT               color_fmt,
                      ID3D11Texture2D          *dst_tex,
                      UINT                      dst_sub,
                      DXGI_FORMAT               out_fmt,
                      ID3D11ShaderResourceView *depth,
                      const float              *mvp_current,
                      const float              *mvp_prior,
                      bool                      copy_depth = false) -> bool;

        // TXAA's resolve: unpack its views and run DLAA on them.
        auto run(ID3D11DeviceContext      *ctx,
                 ID3D11RenderTargetView   *dst,
                 ID3D11ShaderResourceView *msaa,
                 ID3D11ShaderResourceView *depth,
                 const float              *mvp_current,
                 const float              *mvp_prior) -> bool {
            if (dst == nullptr || msaa == nullptr || depth == nullptr || mvp_current == nullptr ||
                mvp_prior == nullptr) {
                return false; // not something we can handle; TXAA gets this call
            }

            // Colour: the MSAA HDR scene.
            ComPtr<ID3D11Resource>  msaa_res;
            ComPtr<ID3D11Texture2D> msaa_tex;
            msaa->GetResource(&msaa_res);
            if (FAILED(msaa_res.As(&msaa_tex))) {
                return fail("TXAA colour input is not a 2D texture");
            }
            D3D11_SHADER_RESOURCE_VIEW_DESC msaa_view {};
            msaa->GetDesc(&msaa_view);

            // Output: TXAA's render target.
            ComPtr<ID3D11Resource>  dst_res;
            ComPtr<ID3D11Texture2D> dst_tex;
            dst->GetResource(&dst_res);
            if (FAILED(dst_res.As(&dst_tex))) {
                return fail("TXAA output is not a 2D texture");
            }
            D3D11_TEXTURE2D_DESC dst_desc {};
            dst_tex->GetDesc(&dst_desc);
            D3D11_RENDER_TARGET_VIEW_DESC dst_view {};
            dst->GetDesc(&dst_view);
            UINT dst_mip   = 0;
            UINT dst_slice = 0;
            if (dst_view.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) {
                dst_mip = dst_view.Texture2D.MipSlice;
            } else if (dst_view.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) {
                dst_mip   = dst_view.Texture2DArray.MipSlice;
                dst_slice = dst_view.Texture2DArray.FirstArraySlice;
            } else {
                return fail(std::format("unexpected TXAA output view dimension {}",
                                        static_cast<int>(dst_view.ViewDimension)));
            }
            return run_core(ctx, msaa_tex.Get(), msaa_view.Format, dst_tex.Get(),
                            D3D11CalcSubresource(dst_mip, dst_slice, dst_desc.MipLevels), dst_view.Format, depth,
                            mvp_current, mvp_prior);
        }

        // DLAA on a colour texture (MSAA or not) into one subresource of dst.
        auto run_core(ID3D11DeviceContext      *ctx,
                      ID3D11Texture2D          *msaa_tex,
                      DXGI_FORMAT               color_fmt,
                      ID3D11Texture2D          *dst_tex,
                      UINT                      dst_sub,
                      DXGI_FORMAT               out_fmt,
                      ID3D11ShaderResourceView *depth,
                      const float              *mvp_current,
                      const float              *mvp_prior,
                      bool                      copy_depth) -> bool {
            ComPtr<ID3D11Device> device;
            ctx->GetDevice(&device);
            if (device.Get() != g_dev.device.Get()) {
                if (g_dev.device) {
                    // A new device would need NGX torn down and set up again;
                    // the game creates only one, so this is not handled.
                    return fail("the game switched D3D11 devices");
                }
                if (!init_device(device.Get())) {
                    return false;
                }
            }

            D3D11_TEXTURE2D_DESC msaa_desc {};
            msaa_tex->GetDesc(&msaa_desc);
            D3D11_TEXTURE2D_DESC dst_desc {};
            dst_tex->GetDesc(&dst_desc);
            const UINT dst_mip = dst_sub % (std::max)(1U, dst_desc.MipLevels);

            const UINT w     = msaa_desc.Width;
            const UINT h     = msaa_desc.Height;
            const UINT dst_w = (std::max)(1U, dst_desc.Width >> dst_mip);
            const UINT dst_h = (std::max)(1U, dst_desc.Height >> dst_mip);
            if (dst_w != w || dst_h != h) {
                return fail(std::format("colour is {}x{} but the output is {}x{}", w, h, dst_w, dst_h));
            }

            ComPtr<ID3D11Resource> depth_res;
            depth->GetResource(&depth_res);

            if (!ensure_sized(w, h, color_fmt, out_fmt)) {
                return false;
            }

            const auto &cfg        = games::ac::syndicate::registry().config<Tag>();
            const int   debug_view = cfg.debug_view.get();

            // Camera reprojection: current NDC -> previous clip space, on the
            // unjittered matrices so motion vectors carry no jitter.
            const Unjittered cur_u   = unjitter(mvp_current);
            const Unjittered prior_u = unjitter(mvp_prior);
            Mat4             cur_inv {};
            if (!invert(to_mat(cur_u.m.data()), cur_inv)) {
                return false; // degenerate camera this frame; let TXAA have it
            }
            const Mat4 reproj = mul(to_mat(prior_u.m.data()), cur_inv);
            // NDC offset -> pixels (+y down), the convention DLSS expects.
            const float jitter_x = cur_u.ox * static_cast<float>(w) * 0.5F *
                                   (cfg.invert_jitter_x.get() ? -1.0F : 1.0F);
            const float jitter_y = -cur_u.oy * static_cast<float>(h) * 0.5F *
                                   (cfg.invert_jitter_y.get() ? -1.0F : 1.0F);
            g_jit_width.store(w, std::memory_order_relaxed);
            g_jit_height.store(h, std::memory_order_relaxed);
            if (g_jit_logged < 8 && (jitter_x != 0.0F || jitter_y != 0.0F)) {
                ++g_jit_logged;
                log::get()->info("DLAA: jitter in frame {:+.4f}, {:+.4f} px", jitter_x, jitter_y);
            }

            std::array<float, 16> cur_copy {};
            std::memcpy(cur_copy.data(), mvp_current, sizeof(cur_copy));
            StateScope scope(ctx);

            if (debug_view == 0 && !ensure_feature(ctx, cfg.preset.get(), cfg.depth_inverted.get())) {
                return false;
            }
            // DLSS history carries over only while each frame's prior camera is
            // exactly the previous frame's current one (cuts, loads, toggles).
            const bool reset =
                !g_have_last || std::memcmp(mvp_prior, g_last_current.data(), sizeof(g_last_current)) != 0;

            if (msaa_desc.SampleDesc.Count > 1) {
                ctx->ResolveSubresource(g_sized.color.Get(), 0, msaa_tex, 0, color_fmt);
            } else {
                ctx->CopySubresourceRegion(g_sized.color.Get(), 0, 0, 0, 0, msaa_tex, 0, nullptr);
            }

            Constants k {};
            for (std::size_t i = 0; i < 16; ++i) {
                k.reproj.at(i) = static_cast<float>(reproj.at(i));
            }
            k.size        = {static_cast<float>(w), static_cast<float>(h)};
            k.depth_scale = cfg.depth_scale.get();
            k.depth_bias  = cfg.depth_bias.get();
            k.mode        = static_cast<std::uint32_t>(debug_view);
            D3D11_MAPPED_SUBRESOURCE mapped {};
            if (FAILED(ctx->Map(g_dev.constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                return fail("mapping the constant buffer failed");
            }
            std::memcpy(mapped.pData, &k, sizeof(k));
            ctx->Unmap(g_dev.constants.Get(), 0);

            const UINT groups_x = (w + 7) / 8;
            const UINT groups_y = (h + 7) / 8;
            ID3D11Buffer       *cb      = g_dev.constants.Get();
            ID3D11SamplerState *sampler = g_dev.linear.Get();
            ctx->CSSetConstantBuffers(0, 1, &cb);
            ctx->CSSetSamplers(0, 1, &sampler);

            if (copy_depth) {
                std::array<ID3D11UnorderedAccessView *, 3> uavs {nullptr, nullptr, g_sized.depth_uav.Get()};
                ctx->CSSetShader(g_dev.cs_depth.Get(), nullptr, 0);
                ctx->CSSetShaderResources(0, 1, &depth);
                ctx->CSSetUnorderedAccessViews(0, static_cast<UINT>(uavs.size()), uavs.data(), nullptr);
                ctx->Dispatch(groups_x, groups_y, 1);
                clear_cs(ctx);
                depth     = g_sized.depth_srv.Get();
                depth_res = g_sized.depth;
            }

            {
                ID3D11ShaderResourceView  *srv = depth;
                ID3D11UnorderedAccessView *uav = g_sized.mv_uav.Get();
                ctx->CSSetShader(g_dev.cs_motion.Get(), nullptr, 0);
                ctx->CSSetShaderResources(0, 1, &srv);
                ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                ctx->Dispatch(groups_x, groups_y, 1);
                clear_cs(ctx);
            }

            if (debug_view != 0) {
                std::array<ID3D11ShaderResourceView *, 4> srvs {
                    depth, g_sized.color_srv.Get(), g_sized.prev_srv.Get(), g_sized.mv_srv.Get()};
                std::array<ID3D11UnorderedAccessView *, 2> uavs {nullptr, g_sized.out_uav.Get()};
                ctx->CSSetShader(g_dev.cs_debug.Get(), nullptr, 0);
                ctx->CSSetShaderResources(0, static_cast<UINT>(srvs.size()), srvs.data());
                ctx->CSSetUnorderedAccessViews(0, static_cast<UINT>(uavs.size()), uavs.data(), nullptr);
                ctx->Dispatch(groups_x, groups_y, 1);
                clear_cs(ctx);
                ctx->CopyResource(g_sized.prev.Get(), g_sized.color.Get());
            } else {
                NVSDK_NGX_D3D11_DLSS_Eval_Params ep {};
                ep.Feature.pInColor                   = g_sized.color.Get();
                ep.Feature.pInOutput                  = g_sized.out.Get();
                ep.pInDepth                           = depth_res.Get();
                ep.pInMotionVectors                   = g_sized.mv.Get();
                ep.InJitterOffsetX                    = jitter_x;
                ep.InJitterOffsetY                    = jitter_y;
                ep.InRenderSubrectDimensions.Width    = w;
                ep.InRenderSubrectDimensions.Height   = h;
                ep.InReset                            = reset ? 1 : 0;
                ep.InMVScaleX                         = 1.0F;
                ep.InMVScaleY                         = 1.0F;
                const NVSDK_NGX_Result r =
                    NGX_D3D11_EVALUATE_DLSS_EXT(ctx, g_feature.handle, g_dev.ngx_params, &ep);
                if (ngx_failed(r)) {
                    return fail(std::format("DLSS evaluate failed ({})", ngx_str(r)));
                }
            }

            ctx->CopySubresourceRegion(dst_tex, dst_sub, 0, 0, 0, g_sized.out.Get(), 0, nullptr);

            if (debug_view != 0) {
                probe_depth(ctx, depth, mvp_current, mvp_prior, reproj, k.depth_scale, k.depth_bias);
            }

            g_last_current = cur_copy;
            g_have_last    = true;
            if (!g_announced) {
                g_announced = true;
                log::get()->info("DLAA: active, replacing TXAA at {}x{}", w, h);
            }
            return true;
        }

        auto caller_in_txaa(void *ret) -> bool {
            HMODULE mod = nullptr;
            return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                          GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      static_cast<LPCWSTR>(ret),
                                      &mod) &&
                   mod == g_txaa;
        }

        auto detour_resolve(void                     *txaa_ctx,
                            ID3D11DeviceContext      *dx_ctx,
                            ID3D11RenderTargetView   *dst,
                            ID3D11ShaderResourceView *msaa,
                            ID3D11ShaderResourceView *depth,
                            ID3D11ShaderResourceView *feed,
                            std::uint32_t             mode,
                            float                     width,
                            float                     height,
                            float                     depth1,
                            float                     depth2,
                            float                     motion1,
                            float                     motion2,
                            const float              *mvp_current,
                            const float              *mvp_prior) -> std::uint32_t {
            // TxaaOpenDX resolves a 16x16 test image through this same export.
            const bool from_txaa = caller_in_txaa(_ReturnAddress());
            if (!from_txaa) {
                // The TXAA pass read its matrix from this camera just now.
                if (void *cam = std::exchange(t_txaa_camera, nullptr); cam != nullptr) {
                    if (g_main_camera.exchange(cam) != cam) {
                        log::get()->info("DLAA: main camera is {}", cam);
                    }
                }
                g_resolve_count.fetch_add(1, std::memory_order_relaxed);
                g_last_resolve_tick.store(GetTickCount64(), std::memory_order_relaxed);
            }
            const bool ours = !from_txaa &&
                              !g_failed.load(std::memory_order_relaxed) &&
                              games::ac::syndicate::registry().enabled<Tag>();
            if (ours) {
                const std::scoped_lock lock(g_mutex);
                if (run(dx_ctx, dst, msaa, depth, mvp_current, mvp_prior)) {
                    return 0; // TXAA_RETURN_OK
                }
            } else {
                // Toggled off: start from a clean history when it comes back.
                const std::scoped_lock lock(g_mutex);
                g_have_last = false;
            }
            return g_resolve.call<std::uint32_t>(txaa_ctx,
                                                 dx_ctx,
                                                 dst,
                                                 msaa,
                                                 depth,
                                                 feed,
                                                 mode,
                                                 width,
                                                 height,
                                                 depth1,
                                                 depth2,
                                                 motion1,
                                                 motion2,
                                                 mvp_current,
                                                 mvp_prior);
        }

        // The game closes TXAA when the AA mode or resolution changes; drop the
        // size-dependent objects with it. NGX itself stays initialised.
        void detour_close(void *txaa_ctx) {
            {
                const std::scoped_lock lock(g_mutex);
                release_feature();
                release_sized();
                g_have_last = false;
            }
            g_close.call<void>(txaa_ctx);
        }

        auto arm(safetyhook::InlineHook &slot, const char *export_name, void *detour) -> bool {
            auto *target = reinterpret_cast<void *>(GetProcAddress(g_txaa, export_name));
            if (target == nullptr) {
                log::get()->error("DLAA: {} not exported", export_name);
                return false;
            }
            auto result =
                safetyhook::InlineHook::create(target, detour, safetyhook::InlineHook::StartDisabled);
            if (!result) {
                log::get()->error("DLAA: failed to hook {}", export_name);
                return false;
            }
            slot = std::move(*result);
            if (!slot.enable()) {
                slot.reset();
                log::get()->error("DLAA: failed to enable hook on {}", export_name);
                return false;
            }
            return true;
        }
        // ---- NoMsaa ---------------------------------------------------------
        // The renderer's target setup (0x141D5DEB3) reads the MSAA sample count
        // from its config and takes a no-MSAA branch when it is 1. jz -> jmp
        // takes that branch whatever the TXAA option asks for; the own pass
        // above then does the anti-aliasing.
        struct BranchPatch {
            std::uintptr_t at = 0;
            std::uint8_t   off_op = 0; // original opcode
            std::uint8_t   on_op  = 0; // patched opcode
            const char    *name   = "";
        };
        std::array<BranchPatch, 1> g_msaa_patches {{
            {0, 0x74, 0xEB, "MSAA setup"},
        }};
        bool g_msaa_ready = false; // all sites found

        void apply_no_msaa(bool on) {
            if (!g_msaa_ready) {
                return;
            }
            bool changed = false;
            for (const auto &p : g_msaa_patches) {
                const std::uint8_t want = on ? p.on_op : p.off_op;
                if (mem::read<std::uint8_t>(p.at) == want) {
                    continue;
                }
                if (!mem::write<std::uint8_t>(p.at, want)) {
                    log::get()->error("DLAA: failed to patch the {} branch", p.name);
                    return;
                }
                changed = true;
            }
            if (changed) {
                log::get()->info("DLAA: MSAA {} (applies when the game next sets up its render targets)",
                                 on ? "off" : "back to the game's setting");
            }
        }

        void find_msaa_patches(const games::game_data<games::ac::Syndicate>::ResolvedAddresses &addrs) {
            const std::array<std::optional<std::uintptr_t>, 1> sites {addrs.msaa_setup_jz};
            for (std::size_t i = 0; i < sites.size(); ++i) {
                auto &p = g_msaa_patches[i];
                if (!sites[i]) {
                    log::get()->warn("DLAA: {} pattern not found; NoMsaa unavailable", p.name);
                    return;
                }
                const auto op = mem::read<std::uint8_t>(*sites[i]);
                if (op != p.off_op && op != p.on_op) {
                    log::get()->warn("DLAA: unexpected byte {:#04x} at the {} branch; NoMsaa unavailable", op, p.name);
                    return;
                }
                p.at = *sites[i];
            }
            g_msaa_ready = true;
        }

        // ---- Own DLAA pass for NoMsaa --------------------------------------
        // Without MSAA the game never reaches TXAA: its MSAA resolve step
        // (0x141DD24D0 in v1.53, 0x141D31C30 in v1.51; v1.53 reads the sample
        // count at renderer + 0x39F4 through a getter instead of inline, so the
        // pattern differs; called once per frame with the renderer and the main
        // camera) returns at once when the sample count is 1, and the scene
        // stays in a single-sample HDR target that later passes read directly.
        // With NoMsaa on and TXAA selected, DLAA runs there instead, in place
        // on that target, with the same depth and camera matrix TXAA would get.
        safetyhook::InlineHook g_resolve_step;
        using AaModeFn = int (*)(std::uintptr_t);
        AaModeFn g_aa_mode = nullptr;

        // Reads that fail instead of faulting: the game's pointer chains are
        // followed every frame and may be null or stale. (clang only honours
        // __try around faulting loads with /EHa, so ReadProcessMemory it is.)
        template<class T>
        auto safe_read(std::uintptr_t addr) -> T {
            T      value {};
            SIZE_T got = 0;
            if (addr < 0x10000 ||
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(addr), &value, sizeof(value), // NOLINT
                                  &got) == FALSE ||
                got != sizeof(value)) {
                return T {};
            }
            return value;
        }

        auto safe_ptr(std::uintptr_t addr) -> std::uintptr_t {
            return safe_read<std::uintptr_t>(addr);
        }

        auto safe_u32(std::uintptr_t addr) -> std::uint32_t {
            return safe_read<std::uint32_t>(addr);
        }

        auto is_d3d_object(std::uintptr_t obj) -> bool {
            static const HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
            const std::uintptr_t vtbl = safe_ptr(obj);
            HMODULE              mod  = nullptr;
            return vtbl != 0 &&
                   GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                          GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      reinterpret_cast<LPCWSTR>(safe_ptr(vtbl)), // NOLINT
                                      &mod) &&
                   mod == d3d;
        }

        void own_skip(int why, std::uint64_t value = 0);

        // ---- Scene depth for NoMsaa -----------------------------------------
        // Without MSAA the game keeps no depth texture of its own that TXAA
        // would read, so the depth buffer is taken from D3D: the last
        // full-size, single-sample depth-stencil view the game bound on the
        // immediate context before the resolve step. OMSetRenderTargets* are
        // inline-hooked (not via the vtable), and only once NoMsaa is in use.
        using OmSetFn    = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, ID3D11RenderTargetView *const *,
                                                  ID3D11DepthStencilView *);
        using OmSetUavFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, ID3D11RenderTargetView *const *,
                                                     ID3D11DepthStencilView *, UINT, UINT,
                                                     ID3D11UnorderedAccessView *const *, const UINT *);
        safetyhook::InlineHook         g_om_set;
        safetyhook::InlineHook         g_om_set_uav;
        bool                           g_om_tried = false;
        ID3D11DeviceContext           *g_imm_ctx  = nullptr;
        UINT                           g_scene_w  = 0;
        UINT                           g_scene_h  = 0;
        ComPtr<ID3D11DepthStencilView> g_scene_dsv;
        ID3D11DepthStencilView        *g_dsv_checked = nullptr;
        bool                           g_dsv_ok      = false;
        // SRV on the scene depth texture, created on demand.
        ID3D11Texture2D                 *g_depth_src_tex = nullptr;
        ComPtr<ID3D11ShaderResourceView> g_depth_src_srv;

        void note_dsv(ID3D11DeviceContext *ctx, ID3D11DepthStencilView *dsv) {
            if (ctx != g_imm_ctx || dsv == nullptr || dsv == g_scene_dsv.Get()) {
                return;
            }
            if (dsv != g_dsv_checked) {
                g_dsv_checked = dsv;
                g_dsv_ok      = false;
                ComPtr<ID3D11Resource>  res;
                ComPtr<ID3D11Texture2D> tex;
                dsv->GetResource(&res);
                if (res && SUCCEEDED(res.As(&tex))) {
                    D3D11_TEXTURE2D_DESC d {};
                    tex->GetDesc(&d);
                    g_dsv_ok = d.Width == g_scene_w && d.Height == g_scene_h && d.SampleDesc.Count == 1 &&
                               (d.BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0;
                }
            }
            if (g_dsv_ok) {
                g_scene_dsv = dsv;
            }
        }

        void STDMETHODCALLTYPE detour_om_set(ID3D11DeviceContext *ctx, UINT n, ID3D11RenderTargetView *const *rtvs,
                                             ID3D11DepthStencilView *dsv) {
            note_dsv(ctx, dsv);
            g_om_set.call<void>(ctx, n, rtvs, dsv);
        }

        void STDMETHODCALLTYPE detour_om_set_uav(ID3D11DeviceContext *ctx, UINT n, ID3D11RenderTargetView *const *rtvs,
                                                 ID3D11DepthStencilView *dsv, UINT uav_start, UINT uav_n,
                                                 ID3D11UnorderedAccessView *const *uavs, const UINT *counts) {
            if (n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
                note_dsv(ctx, dsv);
            }
            g_om_set_uav.call<void>(ctx, n, rtvs, dsv, uav_start, uav_n, uavs, counts);
        }

        void install_om_hooks(ID3D11DeviceContext *ctx, UINT w, UINT h) {
            g_scene_w = w;
            g_scene_h = h;
            if (g_om_tried) {
                return;
            }
            g_om_tried = true;
            g_imm_ctx  = ctx;
            auto **vtbl = *reinterpret_cast<void ***>(ctx); // NOLINT
            // ID3D11DeviceContext vtable: OMSetRenderTargets = 33,
            // OMSetRenderTargetsAndUnorderedAccessViews = 34.
            auto a = safetyhook::InlineHook::create(vtbl[33], reinterpret_cast<void *>(&detour_om_set));     // NOLINT
            auto b = safetyhook::InlineHook::create(vtbl[34], reinterpret_cast<void *>(&detour_om_set_uav)); // NOLINT
            if (a && b) {
                g_om_set     = std::move(*a);
                g_om_set_uav = std::move(*b);
                log::get()->info("DLAA: tracking the scene depth buffer for NoMsaa");
            } else {
                log::get()->error("DLAA: hooking OMSetRenderTargets failed; NoMsaa has no depth");
            }
        }

        auto depth_srv_format(DXGI_FORMAT tex) -> DXGI_FORMAT {
            switch (tex) {
            case DXGI_FORMAT_R32_TYPELESS:
                return DXGI_FORMAT_R32_FLOAT;
            case DXGI_FORMAT_R24G8_TYPELESS:
                return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            case DXGI_FORMAT_R32G8X24_TYPELESS:
                return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
            case DXGI_FORMAT_R16_TYPELESS:
                return DXGI_FORMAT_R16_UNORM;
            default:
                return DXGI_FORMAT_UNKNOWN;
            }
        }

        // SRV on the scene depth texture, or null.
        auto scene_depth_srv(ID3D11DeviceContext *ctx) -> ID3D11ShaderResourceView * {
            if (!g_scene_dsv) {
                return nullptr;
            }
            ComPtr<ID3D11Resource>  res;
            ComPtr<ID3D11Texture2D> tex;
            g_scene_dsv->GetResource(&res);
            if (!res || FAILED(res.As(&tex))) {
                return nullptr;
            }
            if (tex.Get() == g_depth_src_tex && g_depth_src_srv) {
                return g_depth_src_srv.Get();
            }
            g_depth_src_srv.Reset();
            g_depth_src_tex = tex.Get();
            D3D11_TEXTURE2D_DESC d {};
            tex->GetDesc(&d);
            const DXGI_FORMAT fmt = depth_srv_format(d.Format);
            if (fmt == DXGI_FORMAT_UNKNOWN) {
                own_skip(12, static_cast<std::uint64_t>(d.Format));
                return nullptr;
            }
            ComPtr<ID3D11Device> device;
            ctx->GetDevice(&device);
            D3D11_SHADER_RESOURCE_VIEW_DESC vd {};
            vd.Format              = fmt;
            vd.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
            vd.Texture2D.MipLevels = 1;
            if (FAILED(device->CreateShaderResourceView(tex.Get(), &vd, &g_depth_src_srv))) {
                own_skip(13, static_cast<std::uint64_t>(d.Format));
                return nullptr;
            }
            log::get()->info("DLAA: scene depth {}x{} format {}", d.Width, d.Height, static_cast<int>(d.Format));
            return g_depth_src_srv.Get();
        }

        auto transpose(const float *m) -> std::array<float, 16> {
            std::array<float, 16> t {};
            for (std::size_t r = 0; r < 4; ++r) {
                for (std::size_t c = 0; c < 4; ++c) {
                    t[c * 4 + r] = m[r * 4 + c]; // NOLINT
                }
            }
            return t;
        }

        // Logs why the own pass skipped a frame, once per reason (diagnostics).
        void own_skip(int why, std::uint64_t value) {
            static std::array<bool, 16> seen {};
            if (why >= 0 && why < 16 && !seen[static_cast<std::size_t>(why)]) {
                seen[static_cast<std::size_t>(why)] = true;
                log::get()->info("DLAA: own pass skipped, reason {} ({:#x})", why, value);
            }
        }

        void own_pass(std::uintptr_t r, std::uintptr_t cam) {
            const auto &cfg = games::ac::syndicate::registry().config<Tag>();
            if (!cfg.no_msaa.get() || g_failed.load(std::memory_order_relaxed) ||
                !games::ac::syndicate::registry().enabled<Tag>() || g_aa_mode == nullptr || !g_cam_vp) {
                if (cfg.no_msaa.get()) {
                    own_skip(0, g_failed.load() ? 1 : 0);
                }
                return;
            }
            if (const auto n = safe_u32(r + 0x39F4); n != 1) {
                own_skip(1, n);
                return; // MSAA is on; TXAA (and the DLAA resolve) handles it
            }
            // The same checks the game makes before its TXAA pass: a frame
            // flag, then the anti-aliasing option (4 / 5 = TXAA 2x / 4x).
            const std::uintptr_t ctxw = safe_ptr(cam);
            if (ctxw == 0 || safe_u32(ctxw + 0x840) != 0) {
                own_skip(2, ctxw == 0 ? 0 : safe_u32(ctxw + 0x840));
                return;
            }
            const std::uintptr_t settings = safe_ptr(safe_ptr(r + 0x4C8) + 0x40);
            if (settings == 0) {
                own_skip(3);
                return;
            }
            const int mode = g_aa_mode(settings);
            if (mode != 4 && mode != 5) {
                own_skip(4, static_cast<std::uint64_t>(mode));
                return;
            }
            const std::uintptr_t ctxp = safe_ptr(ctxw + 0x38);
            if (!is_d3d_object(ctxp)) {
                own_skip(5, ctxp);
                return;
            }
            // Scene colour: [[[[camera+0x24F0]+0xA1]]+8]; D3D view at [[obj+8]+0x60].
            const std::uintptr_t list = safe_ptr(cam + 0x24F0);
            if (list == 0 || (safe_u32(list + 0xAB) & 0xFFFF) == 0) {
                own_skip(6, list);
                return;
            }
            const std::uintptr_t color_obj = safe_ptr(safe_ptr(safe_ptr(list + 0xA1)) + 8);
            if (safe_u32(color_obj + 0x20) != 1) {
                own_skip(7, safe_u32(color_obj + 0x20));
                return;
            }
            const std::uintptr_t color_p = safe_ptr(safe_ptr(color_obj + 8) + 0x60);
            if (!is_d3d_object(color_p)) {
                own_skip(9, color_p);
                return;
            }
            auto *ctx       = reinterpret_cast<ID3D11DeviceContext *>(ctxp);         // NOLINT
            auto *color_srv = reinterpret_cast<ID3D11ShaderResourceView *>(color_p); // NOLINT
            ComPtr<ID3D11Resource>  color_res;
            ComPtr<ID3D11Texture2D> color_tex;
            color_srv->GetResource(&color_res);
            if (FAILED(color_res.As(&color_tex))) {
                own_skip(10);
                return;
            }
            D3D11_TEXTURE2D_DESC color_desc {};
            color_tex->GetDesc(&color_desc);
            install_om_hooks(ctx, color_desc.Width, color_desc.Height);
            ID3D11ShaderResourceView *depth_srv = scene_depth_srv(ctx);
            if (depth_srv == nullptr) {
                own_skip(11);
                return;
            }

            // The matrix TXAA gets (TXAA's wrapper hands it over transposed).
            alignas(16) std::array<float, 16> vp {};
            g_cam_vp.call<void *>(reinterpret_cast<void *>(cam), vp.data(),                     // NOLINT
                                  reinterpret_cast<const void *>(cam + kTxaaVpOffset));         // NOLINT
            const std::array<float, 16> cur = transpose(vp.data());

            if (g_main_camera.exchange(reinterpret_cast<void *>(cam)) != reinterpret_cast<void *>(cam)) { // NOLINT
                log::get()->info("DLAA: main camera is {:#x}", cam);
            }
            g_resolve_count.fetch_add(1, std::memory_order_relaxed);
            g_last_resolve_tick.store(GetTickCount64(), std::memory_order_relaxed);

            D3D11_SHADER_RESOURCE_VIEW_DESC color_view {};
            color_srv->GetDesc(&color_view);

            const std::scoped_lock lock(g_mutex);
            const std::array<float, 16> prior = g_have_last ? g_last_current : cur;
            if (run_core(ctx, color_tex.Get(), color_view.Format, color_tex.Get(), 0, color_view.Format, depth_srv,
                         cur.data(), prior.data(), true)) {
                static bool announced = false;
                if (!announced) {
                    announced = true;
                    log::get()->info("DLAA: running without MSAA (own pass on the single-sample scene)");
                }
            }
        }

        void __fastcall detour_resolve_step(void *self, std::byte *renderer, std::byte *camera) {
            g_resolve_step.call<void>(self, renderer, camera);
            own_pass(reinterpret_cast<std::uintptr_t>(renderer), reinterpret_cast<std::uintptr_t>(camera)); // NOLINT
        }
    } // namespace

    void HookTraits<Tag>::on_reload(const Config &cfg) {
        apply_no_msaa(cfg.no_msaa.get());
    }

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        find_msaa_patches(addrs);
        apply_no_msaa(games::ac::syndicate::registry().config<Tag>().no_msaa.get());
        g_txaa = GetModuleHandleW(L"GFSDK_TXAA.win64.dll");
        if (g_txaa == nullptr) {
            log::get()->error("DLAA: GFSDK_TXAA.win64.dll is not loaded");
            return false;
        }
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&detour_close),
                           &g_self);

        const bool ok = arm(g_resolve, "TxaaResolveDX", reinterpret_cast<void *>(&detour_resolve)) &&
                        arm(g_close, "TxaaCloseDX", reinterpret_cast<void *>(&detour_close));
        if (!ok) {
            g_resolve.reset();
            g_close.reset();
            return false;
        }
        if (addrs.camera_set_projection && addrs.camera_vp_for_txaa) {
            auto set = safetyhook::InlineHook::create(reinterpret_cast<void *>(*addrs.camera_set_projection), // NOLINT
                                                      reinterpret_cast<void *>(&detour_cam_set_proj));         // NOLINT
            auto vp  = safetyhook::InlineHook::create(reinterpret_cast<void *>(*addrs.camera_vp_for_txaa),    // NOLINT
                                                      reinterpret_cast<void *>(&detour_cam_vp));              // NOLINT
            if (set && vp) {
                std::size_t found = 0;
                for (const auto &call : {addrs.hud_set_projection_call, addrs.hud_pass_view_proj_first,
                                         addrs.hud_pass_view_proj_second}) {
                    if (call) {
                        g_hud_proj_rets.at(found++) = *call + 5;
                    }
                }
                if (found < g_hud_proj_rets.size()) {
                    log::get()->warn("DLAA: {} of 3 HUD projection calls found; the HUD may shake with jitter", found);
                }
                g_cam_set_proj = std::move(*set);
                g_cam_vp       = std::move(*vp);
                log::get()->info("DLAA: camera jitter hooks installed");
            } else {
                log::get()->warn("DLAA: camera jitter hooks failed; running without jitter");
            }
        } else {
            log::get()->warn("DLAA: camera patterns not found; running without jitter");
        }
        if (g_msaa_ready && addrs.msaa_resolve_step && addrs.txaa_mode_call && g_cam_vp) {
            const auto call = *addrs.txaa_mode_call;
            g_aa_mode       = reinterpret_cast<AaModeFn>(call + 5 + mem::read<std::int32_t>(call + 1)); // NOLINT
            auto step = safetyhook::InlineHook::create(reinterpret_cast<void *>(*addrs.msaa_resolve_step), // NOLINT
                                                       reinterpret_cast<void *>(&detour_resolve_step));    // NOLINT
            if (step) {
                g_resolve_step = std::move(*step);
            } else {
                log::get()->warn("DLAA: failed to hook the resolve step; NoMsaa leaves the game without AA");
            }
        } else if (g_msaa_ready) {
            log::get()->warn("DLAA: resolve step patterns not found; NoMsaa leaves the game without AA");
        }
        log::get()->info("DLAA: installed; select TXAA 2x or 4x in the game to use it");
        return true;
    }
} // namespace hooks
