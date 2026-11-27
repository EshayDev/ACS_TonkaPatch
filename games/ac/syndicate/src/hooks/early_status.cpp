#include "games/ac/syndicate/hooks/early_status.hpp"

#include <chrono>
#include <thread>

#include "core/logger.hpp" // IWYU pragma: keep

#include "games/ac/syndicate/early/early.hpp"

namespace hooks {
    namespace early = games::ac::syndicate::early;

    auto HookTraits<games::ac::syndicate::CpuLimiterHook>::install(const Addrs & /*addrs*/) -> bool {
        const auto &st = early::cpu_limiter_state();
        if (!st.configured) {
            log::get()->info("CpuLimiter: disabled, {} CPUs visible", st.system_cpus);
        } else if (!st.armed && st.hooks_failed == 0) {
            log::get()->info("CpuLimiter: {} CPUs present, within the limit, nothing to do",
                             st.system_cpus);
        } else {
            log::get()->info("CpuLimiter: {} CPUs present, game sees {} (mask 0x{:X}); {} hooks, "
                             "{} failed",
                             st.system_cpus,
                             st.limit,
                             st.mask,
                             st.hooks_ok,
                             st.hooks_failed);
        }
        return true;
    }

    auto HookTraits<games::ac::syndicate::ClothPhysicsHook>::install(const Addrs & /*addrs*/)
        -> bool {
        auto &st = early::cloth_state();
        if (!st.configured) {
            log::get()->info("ClothPhysics: disabled");
            return true;
        }
        if (!st.armed) {
            log::get()->error("ClothPhysics: could not hook the profile APIs");
            return false;
        }
        log::get()->info("ClothPhysics: armed ({} hooks), forcing FlexibleMotionSimulationFPS=1",
                         st.hooks_ok);

        // AC.ini is read early in startup; report what was seen a little later so
        // a log shows whether the game read the key through these APIs at all.
        std::thread([] -> void {
            std::this_thread::sleep_for(std::chrono::seconds(30));
            const auto &s = early::cloth_state();
            const auto  n = s.overrides.load(std::memory_order_relaxed);
            const auto  r = s.ini_reads.load(std::memory_order_relaxed);
            if (n > 0) {
                log::get()->info("ClothPhysics: answered {} read(s) of the cloth option", n);
            } else {
                log::get()->warn("ClothPhysics: the cloth option was not read through the profile "
                                 "APIs ({} AC.ini read(s) seen); the override had no effect",
                                 r);
            }
        }).detach();
        return true;
    }
} // namespace hooks
