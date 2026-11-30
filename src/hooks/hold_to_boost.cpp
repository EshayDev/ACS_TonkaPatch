#include "hooks/hold_to_boost.hpp"

#include <cstdint>
#include <cstring>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string_view>
#include <utility>

#include "logger.hpp" // IWYU pragma: keep

#include "mem/hook.hpp"

#include "hooks/hooks.hpp"

namespace hooks {
    namespace {
        using Tag = game::HoldToBoostHook;

        // Input action for the carriage boost (A on a pad).
        constexpr std::uint32_t k_boost_action = 137;

        // Input "action held" query: (input, action, min hold seconds, check context, record prompt).
        using ActionHeldFn = bool (*)(std::uintptr_t input, std::uint32_t action, float min_hold, bool check_context,
                                      bool record_prompt);

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        mem::MidHook g_hook;
#pragma clang diagnostic pop

        ActionHeldFn g_action_held = nullptr;

        using Clock = std::chrono::steady_clock;

        constexpr int k_min_interval_ms = 30;
        constexpr int k_max_interval_ms = 2000;
        constexpr int k_max_keep_alive  = 2900; // the boost and its momentum both last ~3 s from a press

        std::atomic<int> g_interval_ms {250};
        std::atomic<int> g_keep_alive_ms {2500};

        // Carriage boost state, from the carriage object's own queries (the
        // input step calls the same ones every frame):
        //   vtable +0xD8: boost phase; 0 = no boost running, 2 = boosting. A
        //                 boost runs ~3 s from the press that started it, and
        //                 presses while boosting don't start another.
        //   vtable +0xB0: momentum (the blur streak); on ~3 s from the last
        //                 press, any press, even one made while boosting. A
        //                 press while it's still on after the boost ends chains
        //                 a new boost without the streak dropping.
        //   vtable +0x168: the driver can use the boost at all.
        constexpr std::uintptr_t k_vt_phase  = 0xD8;
        constexpr std::uintptr_t k_vt_usable = 0x168;
        constexpr std::uint64_t  k_phase_idle = 0;
        constexpr std::uint64_t  k_phase_boosting = 2;

        using QueryFn = std::uint64_t (*)(std::uintptr_t self);

        auto vcall(std::uintptr_t self, std::uintptr_t offset) -> std::uint64_t {
            std::uintptr_t vtbl = 0;
            std::memcpy(&vtbl, reinterpret_cast<const void *>(self), sizeof(vtbl));
            std::uintptr_t fn = 0;
            std::memcpy(&fn, reinterpret_cast<const void *>(vtbl + offset), sizeof(fn));
            return reinterpret_cast<QueryFn>(fn)(self);
        }

        // Time of the last press the step saw, real or ours. Only touched on
        // the game thread that runs the carriage input step.
        Clock::time_point g_last_press {};
        // Whether that press came while no boost was running, i.e. a chain
        // press that may need a retry. A keep-alive press doesn't delay the
        // chain press that follows it.
        bool g_last_idle = false;

        // Right after the carriage input step asked whether the boost action was
        // just pressed: al = that result, rbp = the input object it asked, rbx =
        // the carriage object (or 0). The next instructions store al into the
        // command's boost flag, which the game reads as a one-frame pulse.
        //
        // While A is held this presses the way good mashing does:
        //   - no boost running: press now (retrying every `IntervalMs` if it
        //     didn't take), which also chains straight into the next boost;
        //   - boosting: one press `KeepAliveMs` after the last, so the momentum
        //     outlasts the boost and the streak doesn't drop between boosts.
        struct BoostPressed {
            [[maybe_unused]] static constexpr std::string_view name = "HoldToBoost/BoostPressed";

            [[maybe_unused]] static void operator()(mem::Registers &regs) {
                const auto car = static_cast<std::uintptr_t>(regs.rbx);
                if (regs.rbp == 0 || car == 0 || !hooks::registry().enabled<Tag>()) {
                    return;
                }
                const auto now   = Clock::now();
                const auto phase = vcall(car, k_vt_phase) & 0xFFFFFFFF;
                if ((regs.rax & 0xFF) != 0) {
                    g_last_press = now; // real press
                    g_last_idle  = phase == k_phase_idle;
                    return;
                }
                if ((vcall(car, k_vt_usable) & 0xFF) == 0) {
                    return;
                }

                int wait_ms = 0;
                if (phase == k_phase_idle) {
                    wait_ms = g_last_idle ? g_interval_ms.load(std::memory_order_relaxed) : 0;
                } else if (phase == k_phase_boosting) {
                    wait_ms = g_keep_alive_ms.load(std::memory_order_relaxed);
                    if (wait_ms <= 0) {
                        return;
                    }
                } else {
                    return;
                }
                if (now - g_last_press < std::chrono::milliseconds {wait_ms}) {
                    return;
                }
                // Same context check the original query used; no prompt bookkeeping.
                if (g_action_held(regs.rbp, k_boost_action, 0.0F, true, false)) {
                    regs.rax     = (regs.rax & ~std::uintptr_t {0xFF}) | 1U;
                    g_last_press = now;
                    g_last_idle  = phase == k_phase_idle;
                }
            }
        };
    } // namespace

    void HookTraits<Tag>::on_reload(const Config &cfg) {
        g_interval_ms.store(std::clamp(cfg.interval_ms.get(), k_min_interval_ms, k_max_interval_ms),
                            std::memory_order_relaxed);
        const auto keep = cfg.keep_alive_ms.get();
        g_keep_alive_ms.store(keep <= 0 ? 0 : std::clamp(keep, k_min_interval_ms, k_max_keep_alive),
                              std::memory_order_relaxed);
    }

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate HoldToBoostHook: installing");

        on_reload(hooks::registry().config<Tag>());

        g_action_held = reinterpret_cast<ActionHeldFn>(addrs.input_action_held.value());

        auto site = addrs.carriage_boost_pressed.value();
        auto hook = mem::make_hook<BoostPressed>(site);
        if (!hook) {
            log::get()->error("Syndicate HoldToBoostHook: hook failed: {}", hook.error());
            return false;
        }
        g_hook = std::move(*hook);

        log::get()->info("Syndicate HoldToBoostHook: installed at 0x{:X}", site);
        return true;
    }
} // namespace hooks
