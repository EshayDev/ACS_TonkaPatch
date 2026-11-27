#include "games/ac/syndicate/hooks/online_wait.hpp"

#include <atomic>
#include <cstdint>

#include <Windows.h>

#include <safetyhook/mid_hook.hpp>

#include "core/logger.hpp" // IWYU pragma: keep

#include "games/ac/syndicate/registry.hpp"

namespace hooks {
    namespace {
        // Timeout given to the offline SystemConnectionOperation instead of 30 s.
        constexpr std::uintptr_t k_offline_timeout_ms = 100;

        using IsInOfflineModeFn = int(__cdecl *)();

        safetyhook::MidHook g_timeout_hook;
        IsInOfflineModeFn   g_is_offline = nullptr;
        std::atomic<int>    g_shortened {0};

        // Runs in SystemConnectionOperation's constructor, after
        // "mov edx, 30000" and before the call that stores it at op+0x10.
        void on_set_timeout(safetyhook::Context &ctx) {
            if (g_is_offline == nullptr || g_is_offline() == 0) {
                return; // online: the operation really connects, keep its timeout
            }
            const auto original = ctx.rdx & 0xFFFFFFFFU;
            ctx.rdx             = k_offline_timeout_ms;
            if (g_shortened.fetch_add(1) == 0) {
                log::get()->info("OnlineWait: Uplay is offline; system connection timeout {} ms -> {} ms", original,
                                 k_offline_timeout_ms);
            }
        }
    } // namespace

    auto HookTraits<games::ac::syndicate::OnlineWaitHook>::install(const Addrs &addrs) -> bool {
        HMODULE uplay = GetModuleHandleW(L"uplay_r1_loader64.dll");
        if (uplay == nullptr) {
            log::get()->warn("OnlineWait: uplay_r1_loader64.dll not loaded");
            return false;
        }
        g_is_offline =
            reinterpret_cast<IsInOfflineModeFn>(GetProcAddress(uplay, "UPLAY_USER_IsInOfflineMode")); // NOLINT
        if (g_is_offline == nullptr) {
            log::get()->warn("OnlineWait: UPLAY_USER_IsInOfflineMode not exported");
            return false;
        }
        auto hook = safetyhook::MidHook::create(reinterpret_cast<void *>(*addrs.system_connection_timeout), // NOLINT
                                                &on_set_timeout);
        if (!hook) {
            log::get()->error("OnlineWait: failed to hook the system connection timeout");
            return false;
        }
        g_timeout_hook = std::move(*hook);
        log::get()->info("OnlineWait: installed (Uplay offline mode: {})", g_is_offline() != 0);
        return true;
    }
} // namespace hooks
