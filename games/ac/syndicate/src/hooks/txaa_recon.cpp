#include "games/ac/syndicate/hooks/txaa_recon.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <Windows.h>
#include <d3d11.h>
#include <intrin.h>

#include <safetyhook/inline_hook.hpp>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/win32/pe.hpp"

#include "games/ac/syndicate/registry.hpp"

// TXAA 2.x API, confirmed by disassembling the GFSDK_TXAA.win64.dll the game
// ships (TxaaResolveDX binds dst/msaa/depth/feedback, sets a width x height
// viewport, selects pixel shader ctx[mode + 1], builds a reprojection matrix
// from inverse(mvpCurrent) * mvpPrior and draws one fullscreen triangle):
//
//   TxaaRetCode TxaaOpenDX(TxaaCtxDX *ctx, ID3D11Device *dev, ID3D11DeviceContext *dxCtx);
//   void        TxaaCloseDX(TxaaCtxDX *ctx);
//   TxaaRetCode TxaaResolveDX(TxaaCtxDX *ctx, ID3D11DeviceContext *dxCtx,
//                             ID3D11RenderTargetView *dst, ID3D11ShaderResourceView *msaa,
//                             ID3D11ShaderResourceView *depth, ID3D11ShaderResourceView *feed,
//                             TxaaU4 mode, TxaaF4 width, TxaaF4 height,
//                             TxaaF4 depth1, TxaaF4 depth2,
//                             TxaaF4 motionLimitPixels1, TxaaF4 motionLimitPixels2,
//                             const TxaaF4 *mvpCurrent, const TxaaF4 *mvpPrior);
//
// Everything here only observes: every call is forwarded unchanged.

namespace hooks {
    namespace {
        using Tag = games::ac::syndicate::TxaaReconHook;

        using OpenFn  = std::uint32_t (*)(void *, ID3D11Device *, ID3D11DeviceContext *);
        using CloseFn = void (*)(void *);

        safetyhook::InlineHook g_open;
        safetyhook::InlineHook g_close;
        safetyhook::InlineHook g_resolve;

        std::uintptr_t g_game_base  = 0;
        std::uintptr_t g_game_end   = 0;
        HMODULE        g_txaa       = nullptr;
        HMODULE        g_self       = nullptr;

        // The engine submits from job-system workers: a different thread calls
        // almost every frame (always on the immediate context), so the
        // bookkeeping that spans calls is serialised.
        std::mutex g_state_mutex;

        struct CallShape {
            std::uintptr_t caller {};
            std::uint32_t  mode {};
            float          width {};
            float          height {};
            void          *dst {};
            void          *msaa {};
            void          *depth {};
            void          *feed {};

            auto operator==(const CallShape &) const -> bool = default;
        };

        struct ReconState {
            CallShape             last_shape {};
            bool                  have_shape = false;
            std::array<float, 16> last_current {};
            bool                  have_current = false;
            std::uint64_t         calls        = 0;
            std::uint64_t         prior_matches_last_current = 0;
            std::uint64_t         prior_differs_from_last    = 0;
            std::uint64_t         identical_cur_prior        = 0;
            DWORD                 thread  = 0;
            std::uint64_t         thread_switches = 0;
            bool                  dumped  = false;
        };

        ReconState                 g_state;
        std::atomic<std::uint64_t> g_calls_window {0};

        auto describe_caller(std::uintptr_t addr) -> std::string {
            if (addr >= g_game_base && addr < g_game_end) {
                return std::format("ACS.exe+0x{:X}", addr - g_game_base);
            }
            HMODULE mod = nullptr;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(addr),
                                   &mod) &&
                mod != nullptr) {
                return std::format("{}+0x{:X}",
                                   win32::get_module_path(mod).filename().string(),
                                   addr - reinterpret_cast<std::uintptr_t>(mod));
            }
            return std::format("0x{:X}", addr);
        }

        auto context_type_name(ID3D11DeviceContext *ctx) -> const char * {
            if (ctx == nullptr) {
                return "null";
            }
            return ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE ? "immediate" : "DEFERRED";
        }

        auto describe_resource(ID3D11Resource *res) -> std::string {
            if (res == nullptr) {
                return "no resource";
            }
            D3D11_RESOURCE_DIMENSION dim {};
            res->GetType(&dim);
            if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
                return std::format("resource dimension {}", static_cast<int>(dim));
            }
            D3D11_TEXTURE2D_DESC td {};
            static_cast<ID3D11Texture2D *>(res)->GetDesc(&td);
            return std::format("tex2d {}x{} fmt={} mips={} array={} samples={}/q{} usage={} "
                               "bind=0x{:X} misc=0x{:X}",
                               td.Width,
                               td.Height,
                               static_cast<int>(td.Format),
                               td.MipLevels,
                               td.ArraySize,
                               td.SampleDesc.Count,
                               td.SampleDesc.Quality,
                               static_cast<int>(td.Usage),
                               td.BindFlags,
                               td.MiscFlags);
        }

        auto describe_srv(ID3D11ShaderResourceView *srv) -> std::string {
            if (srv == nullptr) {
                return "null";
            }
            D3D11_SHADER_RESOURCE_VIEW_DESC vd {};
            srv->GetDesc(&vd);
            ID3D11Resource *res = nullptr;
            srv->GetResource(&res);
            auto out = std::format("view fmt={} dim={} | {}",
                                   static_cast<int>(vd.Format),
                                   static_cast<int>(vd.ViewDimension),
                                   describe_resource(res));
            if (res != nullptr) {
                res->Release();
            }
            return out;
        }

        auto describe_rtv(ID3D11RenderTargetView *rtv) -> std::string {
            if (rtv == nullptr) {
                return "null";
            }
            D3D11_RENDER_TARGET_VIEW_DESC vd {};
            rtv->GetDesc(&vd);
            ID3D11Resource *res = nullptr;
            rtv->GetResource(&res);
            auto out = std::format("view fmt={} dim={} | {}",
                                   static_cast<int>(vd.Format),
                                   static_cast<int>(vd.ViewDimension),
                                   describe_resource(res));
            if (res != nullptr) {
                res->Release();
            }
            return out;
        }

        auto format_matrix(const float *m) -> std::string {
            if (m == nullptr) {
                return "null";
            }
            return std::format("[{: .6f} {: .6f} {: .6f} {: .6f} | {: .6f} {: .6f} {: .6f} {: .6f} | "
                               "{: .6f} {: .6f} {: .6f} {: .6f} | {: .6f} {: .6f} {: .6f} {: .6f}]",
                               m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                               m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
        }

        // Writes the mapped, unpacked ACS.exe image with every section's raw
        // offset set equal to its RVA, which IDA loads like a normal PE. The
        // file on disk is packed (.text is empty), so this is the only way to
        // analyse the TXAA call site and the camera code statically.
        void dump_game_image() {
            const auto base = g_game_base;
            const auto size = g_game_end - g_game_base;
            std::vector<std::uint8_t> image(size, 0);

            std::size_t copied  = 0;
            std::size_t skipped = 0;
            for (std::uintptr_t addr = base; addr < base + size;) {
                MEMORY_BASIC_INFORMATION mbi {};
                if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) {
                    break;
                }
                const auto region_end =
                    std::min(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize,
                             base + size);
                const auto len      = region_end - addr;
                const bool readable = mbi.State == MEM_COMMIT &&
                                      (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
                SIZE_T     got      = 0;
                if (readable &&
                    ReadProcessMemory(GetCurrentProcess(),
                                      reinterpret_cast<LPCVOID>(addr),
                                      image.data() + (addr - base),
                                      len,
                                      &got) != 0) {
                    copied += got;
                } else {
                    skipped += len;
                }
                addr = region_end;
            }

            auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(image.data());
            if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
                log::get()->error("TxaaRecon: image dump has no DOS header, not written");
                return;
            }
            auto *nt = reinterpret_cast<IMAGE_NT_HEADERS64 *>(image.data() + dos->e_lfanew);
            nt->OptionalHeader.FileAlignment = nt->OptionalHeader.SectionAlignment;
            // Record the base the dump was taken at so absolute pointers in
            // .data line up in IDA without rebasing.
            nt->OptionalHeader.ImageBase = base;
            auto *sec                    = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
                sec->PointerToRawData = sec->VirtualAddress;
                sec->SizeOfRawData    = sec->Misc.VirtualSize;
            }

            const auto path = win32::get_module_path(g_self).parent_path() / "ACS_unpacked.exe";
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char *>(image.data()),
                      static_cast<std::streamsize>(image.size()));
            if (!out) {
                log::get()->error("TxaaRecon: failed to write {}", path.string());
                return;
            }
            log::get()->info("TxaaRecon: wrote {} ({} MiB, {} bytes unreadable and zeroed, base 0x{:X})",
                             path.string(),
                             image.size() >> 20U,
                             skipped,
                             base);
            (void)copied;
        }

        std::uint32_t detour_open(void *ctx, ID3D11Device *dev, ID3D11DeviceContext *dxCtx) {
            const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            const auto ret    = g_open.call<std::uint32_t>(ctx, dev, dxCtx);
            D3D_FEATURE_LEVEL fl = dev != nullptr ? dev->GetFeatureLevel() : D3D_FEATURE_LEVEL {};
            log::get()->info("TxaaRecon: TxaaOpenDX from {} ctx={} device={} (FL 0x{:X}) "
                             "context={} ({}) -> {}",
                             describe_caller(caller),
                             ctx,
                             static_cast<void *>(dev),
                             static_cast<unsigned>(fl),
                             static_cast<void *>(dxCtx),
                             context_type_name(dxCtx),
                             ret);
            return ret;
        }

        void detour_close(void *ctx) {
            const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            log::get()->info("TxaaRecon: TxaaCloseDX from {} ctx={}", describe_caller(caller), ctx);
            g_close.call<void>(ctx);
        }

        std::uint32_t detour_resolve(void                     *ctx,
                                     ID3D11DeviceContext      *dxCtx,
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
                                     const float              *mvp_prior) {
            const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());

            // TxaaOpenDX runs a 16x16 self-test resolve through this export;
            // that call is TXAA talking to itself, not the game.
            const bool from_txaa = g_txaa != nullptr &&
                                   caller >= reinterpret_cast<std::uintptr_t>(g_txaa) &&
                                   caller < reinterpret_cast<std::uintptr_t>(g_txaa) + 0x100000;
            if (!from_txaa) {
                g_calls_window.fetch_add(1, std::memory_order_relaxed);

                bool want_dump = false;
                {
                    const std::scoped_lock lock(g_state_mutex);
                    auto                  &st = g_state;
                    ++st.calls;
                    const auto detailed =
                        static_cast<std::uint64_t>(std::max(0, games::ac::syndicate::registry()
                                                                   .config<Tag>()
                                                                   .detailed_calls.get()));

                    const CallShape shape {caller, mode, width, height, dst, msaa, depth, feed};
                    const auto      tid = GetCurrentThreadId();
                    if (st.have_shape && st.thread != tid) {
                        ++st.thread_switches;
                    }
                    st.thread = tid;
                    if (!st.have_shape || !(shape == st.last_shape)) {
                        log::get()->info("TxaaRecon: resolve #{} from {} thread={} context={} ({}) "
                                         "mode={} size={}x{} depth1={} depth2={} "
                                         "motionLimit={}/{}",
                                         st.calls,
                                         describe_caller(caller),
                                         tid,
                                         static_cast<void *>(dxCtx),
                                         context_type_name(dxCtx),
                                         mode,
                                         width,
                                         height,
                                         depth1,
                                         depth2,
                                         motion1,
                                         motion2);
                        // Views are only described when they change: GetDesc and
                        // GetResource are cheap, but this runs every frame.
                        if (!st.have_shape || st.last_shape.dst != dst) {
                            log::get()->info("TxaaRecon:   dst   {}", describe_rtv(dst));
                        }
                        if (!st.have_shape || st.last_shape.msaa != msaa) {
                            log::get()->info("TxaaRecon:   msaa  {}", describe_srv(msaa));
                        }
                        if (!st.have_shape || st.last_shape.depth != depth) {
                            log::get()->info("TxaaRecon:   depth {}", describe_srv(depth));
                        }
                        if (!st.have_shape || st.last_shape.feed != feed) {
                            log::get()->info("TxaaRecon:   feed  {}", describe_srv(feed));
                        }
                        st.last_shape = shape;
                        st.have_shape = true;
                    }

                    if (mvp_current != nullptr && mvp_prior != nullptr) {
                        if (std::memcmp(mvp_current, mvp_prior, sizeof(float) * 16) == 0) {
                            ++st.identical_cur_prior;
                        }
                        if (st.have_current) {
                            if (std::memcmp(st.last_current.data(),
                                            mvp_prior,
                                            sizeof(float) * 16) == 0) {
                                ++st.prior_matches_last_current;
                            } else {
                                ++st.prior_differs_from_last;
                            }
                        }
                        if (st.calls <= detailed) {
                            float max_delta = 0.0F;
                            for (std::size_t i = 0; i < 16; ++i) {
                                max_delta =
                                    std::max(max_delta, std::fabs(mvp_current[i] - mvp_prior[i]));
                            }
                            log::get()->info("TxaaRecon:   #{} mvpCurrent {}",
                                             st.calls,
                                             format_matrix(mvp_current));
                            log::get()->info("TxaaRecon:   #{} mvpPrior   {}",
                                             st.calls,
                                             format_matrix(mvp_prior));
                            log::get()->info("TxaaRecon:   #{} max|cur-prior| = {:.9f}",
                                             st.calls,
                                             max_delta);
                        }
                        std::memcpy(st.last_current.data(), mvp_current, sizeof(float) * 16);
                        st.have_current = true;
                    }

                    if (!st.dumped &&
                        games::ac::syndicate::registry().config<Tag>().dump_image.get()) {
                        st.dumped = true;
                        want_dump = true;
                    }
                }

                if (want_dump) {
                    // By the first game resolve the packer has long finished, so
                    // .text is decrypted. Dumping off-thread keeps the frame moving.
                    std::thread(dump_game_image).detach();
                }
            }

            return g_resolve.call<std::uint32_t>(ctx,
                                                 dxCtx,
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

        auto arm(safetyhook::InlineHook &slot, const char *export_name, void *detour) -> bool {
            auto *target = reinterpret_cast<void *>(GetProcAddress(g_txaa, export_name));
            if (target == nullptr) {
                log::get()->error("TxaaRecon: {} not exported", export_name);
                return false;
            }
            auto result =
                safetyhook::InlineHook::create(target, detour, safetyhook::InlineHook::StartDisabled);
            if (!result) {
                log::get()->error("TxaaRecon: failed to hook {}", export_name);
                return false;
            }
            slot = std::move(*result);
            if (!slot.enable()) {
                slot.reset();
                log::get()->error("TxaaRecon: failed to enable hook on {}", export_name);
                return false;
            }
            return true;
        }

        void summary_loop() {
            using namespace std::chrono_literals;
            constexpr auto k_window = 10s;
            for (;;) {
                std::this_thread::sleep_for(k_window);
                const auto n = g_calls_window.exchange(0, std::memory_order_relaxed);
                if (n == 0) {
                    continue;
                }
                const std::scoped_lock lock(g_state_mutex);
                log::get()->info("TxaaRecon: {:.1f} resolves/s; total {}; prior==last current {}, "
                                 "differs {}; current==prior {}; calling thread changed {} times",
                                 static_cast<double>(n) / 10.0,
                                 g_state.calls,
                                 g_state.prior_matches_last_current,
                                 g_state.prior_differs_from_last,
                                 g_state.identical_cur_prior,
                                 g_state.thread_switches);
            }
        }
    } // namespace

    auto HookTraits<Tag>::install(const Addrs & /*addrs*/) -> bool {
        // Both hooks detour TxaaResolveDX; DLAA replaces the call, so there is
        // nothing left for recon to observe.
        if (games::ac::syndicate::registry().enabled<games::ac::syndicate::DlaaHook>()) {
            log::get()->info("TxaaRecon: skipped, [DLAA] is enabled and owns the TXAA hooks");
            return true;
        }
        g_txaa = GetModuleHandleW(L"GFSDK_TXAA.win64.dll");
        if (g_txaa == nullptr) {
            log::get()->error("TxaaRecon: GFSDK_TXAA.win64.dll is not loaded");
            return false;
        }

        auto *game  = GetModuleHandleW(nullptr);
        g_game_base = reinterpret_cast<std::uintptr_t>(game);
        {
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(game);
            const auto *nt  = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(
                reinterpret_cast<const std::uint8_t *>(game) + dos->e_lfanew);
            g_game_end = g_game_base + nt->OptionalHeader.SizeOfImage;
        }
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&summary_loop),
                           &g_self);

        const bool ok = arm(g_resolve, "TxaaResolveDX", reinterpret_cast<void *>(&detour_resolve)) &&
                        arm(g_open, "TxaaOpenDX", reinterpret_cast<void *>(&detour_open)) &&
                        arm(g_close, "TxaaCloseDX", reinterpret_cast<void *>(&detour_close));
        if (!ok) {
            g_resolve.reset();
            g_open.reset();
            g_close.reset();
            return false;
        }

        std::thread(summary_loop).detach();
        log::get()->info("TxaaRecon: installed, observing GFSDK_TXAA.win64.dll at 0x{:X}",
                         reinterpret_cast<std::uintptr_t>(g_txaa));
        return true;
    }
} // namespace hooks
