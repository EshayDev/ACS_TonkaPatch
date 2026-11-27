// Core 0 bottleneck fix and process tweaks.
//
// Ported from ProcessorOptimizer by DevourerPi,
// https://github.com/DevourerPi/ProcessorOptimizer, MIT License.
// Ported: the affinity "shake-up", custom affinity mask, soft (CPU set) affinity,
// process priority with its watchdog, EcoQoS opt-out and the 1 ms timer.
// Not ported: the experimental working-set trimmer (off by default upstream).
//
// Engines like this one pin heavy threads to core 0 at startup. Briefly removing
// a core from the process affinity and putting it back makes the scheduler
// redistribute those threads; nothing in the game itself is modified.

#include "games/ac/syndicate/hooks/cpu_tweaks.hpp"

#include <cstdint>

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <Windows.h>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/win32/timer_resolution.hpp"

#include "games/ac/syndicate/registry.hpp"

namespace hooks {
    namespace {
        using Tag = games::ac::syndicate::CpuTweaksHook;

        struct Settings {
            int           init_delay_ms;
            int           affinity_fix;
            bool          soft_affinity;
            std::uint64_t custom_mask;
            int           priority;
            bool          watchdog;
            bool          disable_ecoqos;
            bool          timer;
        };

        auto apply_soft_affinity(DWORD_PTR mask) -> bool {
            HANDLE process = GetCurrentProcess();
            ULONG  size    = 0;
            GetSystemCpuSetInformation(nullptr, 0, &size, process, 0);
            if (size == 0) {
                return false;
            }
            std::vector<std::uint8_t> buf(size);
            if (GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()),
                                           size,
                                           &size,
                                           process,
                                           0) == FALSE) {
                return false;
            }

            std::vector<ULONG> ids;
            std::size_t        offset = 0;
            while (offset < size) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
                const auto *info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION *>(&buf[offset]);
#pragma clang diagnostic pop
                if (info->Size == 0) {
                    break;
                }
                if (info->Type == CpuSetInformation && info->CpuSet.Group == 0 &&
                    info->CpuSet.LogicalProcessorIndex < 64 &&
                    (mask & (DWORD_PTR {1} << info->CpuSet.LogicalProcessorIndex)) != 0) {
                    ids.push_back(info->CpuSet.Id);
                }
                offset += info->Size;
            }
            return SetProcessDefaultCpuSets(process, ids.data(), static_cast<ULONG>(ids.size())) !=
                   FALSE;
        }

        // Goes through the public APIs on purpose: with the CPU limiter active
        // they are clipped to the CPUs the game was told about.
        auto apply_mask(DWORD_PTR mask, bool soft, const std::string &what) -> bool {
            if (mask == 0) {
                return false;
            }
            if (soft) {
                if (apply_soft_affinity(mask)) {
                    log::get()->trace("CpuTweaks: {} (CPU sets)", what);
                    return true;
                }
                log::get()->warn("CpuTweaks: {} via CPU sets failed, using hard affinity", what);
            }
            if (SetProcessAffinityMask(GetCurrentProcess(), mask) != FALSE) {
                log::get()->trace("CpuTweaks: {}", what);
                return true;
            }
            log::get()->warn("CpuTweaks: {} failed (error {})", what, GetLastError());
            return false;
        }

        void shake_up(const Settings &s) {
            DWORD_PTR process_mask = 0;
            DWORD_PTR system_mask  = 0;
            if (GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask) == FALSE) {
                log::get()->warn("CpuTweaks: could not read process affinity (error {})",
                                 GetLastError());
                return;
            }

            constexpr auto k_pause = std::chrono::milliseconds(50);
            if (s.affinity_fix == 1) {
                if (apply_mask(process_mask & ~DWORD_PTR {1}, s.soft_affinity, "unbind core 0")) {
                    std::this_thread::sleep_for(k_pause);
                    apply_mask(process_mask, s.soft_affinity, "restore core 0");
                }
                log::get()->info("CpuTweaks: core 0 threads redistributed");
            } else if (s.affinity_fix == 2) {
                for (unsigned i = 0; i < sizeof(DWORD_PTR) * 8; ++i) {
                    const DWORD_PTR bit = DWORD_PTR {1} << i;
                    if ((process_mask & bit) == 0 || (process_mask & ~bit) == 0) {
                        continue;
                    }
                    if (apply_mask(process_mask & ~bit,
                                   s.soft_affinity,
                                   "unbind core " + std::to_string(i))) {
                        std::this_thread::sleep_for(k_pause);
                        apply_mask(process_mask, s.soft_affinity, "restore core " + std::to_string(i));
                        std::this_thread::sleep_for(k_pause);
                    }
                }
                log::get()->info("CpuTweaks: threads redistributed across all cores");
            }

            if (s.custom_mask != 0) {
                if (apply_mask(static_cast<DWORD_PTR>(s.custom_mask), s.soft_affinity, "custom mask")) {
                    log::get()->info("CpuTweaks: custom affinity mask 0x{:X} applied", s.custom_mask);
                }
            }
        }

        auto priority_class(int level) -> DWORD {
            switch (level) {
                case 1:
                    return HIGH_PRIORITY_CLASS;
                case 2:
                    return ABOVE_NORMAL_PRIORITY_CLASS;
                case 3:
                    return REALTIME_PRIORITY_CLASS;
                default:
                    return 0;
            }
        }

        void apply_priority(const Settings &s) {
            const DWORD cls = priority_class(s.priority);
            if (cls == 0) {
                return;
            }
            if (SetPriorityClass(GetCurrentProcess(), cls) == FALSE) {
                log::get()->warn("CpuTweaks: could not set priority (error {})", GetLastError());
                return;
            }
            log::get()->info("CpuTweaks: process priority level {} applied", s.priority);
            if (s.priority == 3) {
                log::get()->warn("CpuTweaks: realtime priority can starve input and audio");
            }

            if (s.watchdog) {
                // Some engine paths reset the priority class; put it back every 5 s.
                std::thread([cls] -> void {
                    for (;;) {
                        std::this_thread::sleep_for(std::chrono::seconds(5));
                        if (GetPriorityClass(GetCurrentProcess()) != cls &&
                            SetPriorityClass(GetCurrentProcess(), cls) != FALSE) {
                            log::get()->info("CpuTweaks: priority was reset, restored");
                        }
                    }
                }).detach();
            }
        }

        void disable_power_throttling() {
            PROCESS_POWER_THROTTLING_STATE state {};
            state.Version     = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
            state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
            state.StateMask   = 0; // control the bit, leave it clear: throttling off
            if (SetProcessInformation(GetCurrentProcess(),
                                      ProcessPowerThrottling,
                                      &state,
                                      sizeof(state)) != FALSE) {
                log::get()->info("CpuTweaks: EcoQoS / power throttling disabled");
            } else {
                log::get()->warn("CpuTweaks: could not disable power throttling (error {})",
                                 GetLastError());
            }
        }

        // Milliseconds since this process was created, so the delay counts from
        // game start rather than from the end of the VMProtect wait.
        auto ms_since_start() -> long long {
            FILETIME created {};
            FILETIME exited {};
            FILETIME kernel {};
            FILETIME user {};
            if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) == FALSE) {
                return 0;
            }
            FILETIME now {};
            GetSystemTimeAsFileTime(&now);
            const auto to_u64 = [](FILETIME ft) -> std::uint64_t {
                return (std::uint64_t {ft.dwHighDateTime} << 32U) | ft.dwLowDateTime;
            };
            return static_cast<long long>((to_u64(now) - to_u64(created)) / 10000U);
        }

        void run(Settings s) {
            const long long wait = std::max<long long>(0, s.init_delay_ms - ms_since_start());
            if (wait > 0) {
                log::get()->trace("CpuTweaks: waiting {} ms for the engine threads", wait);
                std::this_thread::sleep_for(std::chrono::milliseconds(wait));
            }

            if (s.disable_ecoqos) {
                disable_power_throttling();
            }
            if (s.timer) {
                if (win32::raise_timer_resolution()) {
                    log::get()->info("CpuTweaks: timer resolution raised to 1 ms");
                } else {
                    log::get()->warn("CpuTweaks: could not raise timer resolution");
                }
            }
            apply_priority(s);
            if (s.affinity_fix != 0 || s.custom_mask != 0) {
                shake_up(s);
            }
            log::get()->info("CpuTweaks: done");
        }
    } // namespace

    auto HookTraits<Tag>::install(const Addrs & /*addrs*/) -> bool {
        const auto &cfg = games::ac::syndicate::registry().config<Tag>();
        Settings    s {
               .init_delay_ms  = std::clamp(cfg.init_delay_ms.get(), 0, 600000),
               .affinity_fix   = cfg.core0.get() ? std::clamp(cfg.core0_mode.get(), 1, 2) : 0,
               .soft_affinity  = cfg.soft_affinity.get(),
               .custom_mask    = cfg.custom_mask_on.get() ? cfg.custom_mask.get() : 0,
               .priority       = cfg.priority_on.get() ? std::clamp(cfg.priority.get(), 0, 3) : 0,
               .watchdog       = cfg.watchdog.get(),
               .disable_ecoqos = cfg.disable_ecoqos.get(),
               .timer          = cfg.timer.get(),
        };

        // Applied once, off the init thread, after the engine has spawned its workers.
        std::thread([s] -> void { run(s); }).detach();

        log::get()->info("CpuTweaks: scheduled (affinity fix {}, priority {}, delay {} ms)",
                         s.affinity_fix,
                         s.priority,
                         s.init_delay_ms);
        return true;
    }
} // namespace hooks
