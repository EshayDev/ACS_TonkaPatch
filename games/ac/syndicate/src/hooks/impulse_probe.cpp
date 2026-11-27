#include "games/ac/syndicate/hooks/impulse_probe.hpp"

#include <cstdint>
#include <cstring>

#include <array>
#include <map>
#include <mutex>
#include <string_view>
#include <utility>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/mem/hook.hpp"

#include "games/ac/syndicate/registry.hpp"

namespace hooks {
    namespace {
        using Tag = games::ac::syndicate::ImpulseProbeHook;

        // Pointer to the pad's float[4] motor strengths (unaligned field).
        constexpr std::uintptr_t k_motor_ptr_offset = 0x284;
        // Requests logged in full per caller and channel before only counting.
        constexpr std::uint32_t k_full_logs = 5;
        constexpr std::uint32_t k_count_every = 200;

        struct Key {
            std::uintptr_t caller;
            std::uint32_t  channel;
            auto operator<=>(const Key &) const = default;
        };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        std::array<mem::MidHook, 2>        g_hooks;
        std::mutex                         g_mutex;
        std::map<Key, std::uint32_t>       g_calls;
        std::map<std::uintptr_t, std::array<float, 2>> g_last_triggers;
#pragma clang diagnostic pop

        std::uintptr_t g_base = 0;

        auto rva(std::uintptr_t addr) -> std::uintptr_t {
            return addr - g_base + 0x140000000;
        }

        // Pad rumble vfunc entry: (pad rcx, channel edx, strength xmm2, time xmm3).
        struct RumbleRequest {
            [[maybe_unused]] static constexpr std::string_view name = "ImpulseProbe/RumbleRequest";

            [[maybe_unused]] static void operator()(mem::Registers &regs) {
                if (!games::ac::syndicate::registry().enabled<Tag>()) {
                    return;
                }
                const auto  channel  = static_cast<std::uint32_t>(regs.rdx);
                const float strength = regs.xmm2.f32[0];
                const float time     = regs.xmm3.f32[0];
                std::uintptr_t ret = 0;
                std::memcpy(&ret, reinterpret_cast<const void *>(regs.rsp), sizeof(ret));

                std::uint32_t n = 0;
                {
                    const std::scoped_lock lock(g_mutex);
                    n = ++g_calls[Key {.caller = ret, .channel = channel}];
                }
                if (n <= k_full_logs || n % k_count_every == 0) {
                    log::get()->info(
                        "ImpulseProbe: request ch={} strength={:.3f} time={:.3f} caller=0x{:X} pad=0x{:X} (#{})",
                        channel, strength, time, rva(ret), regs.rcx, n);
                }
            }
        };

        // Pad update, right after the motors were rebuilt from the requests (rbx = pad).
        struct MotorUpdate {
            [[maybe_unused]] static constexpr std::string_view name = "ImpulseProbe/MotorUpdate";

            [[maybe_unused]] static void operator()(mem::Registers &regs) {
                if (regs.rbx == 0 || !games::ac::syndicate::registry().enabled<Tag>()) {
                    return;
                }
                std::uintptr_t motors_addr = 0;
                std::memcpy(&motors_addr, reinterpret_cast<const void *>(regs.rbx + k_motor_ptr_offset),
                            sizeof(motors_addr));
                if (motors_addr == 0) {
                    return;
                }
                std::array<float, 4> m {};
                std::memcpy(m.data(), reinterpret_cast<const void *>(motors_addr), sizeof(m));

                bool changed = false;
                {
                    const std::scoped_lock lock(g_mutex);
                    auto &last = g_last_triggers[regs.rbx];
                    if (last[0] != m[2] || last[1] != m[3]) {
                        last    = {m[2], m[3]};
                        changed = true;
                    }
                }
                if (changed) {
                    log::get()->info("ImpulseProbe: motors pad=0x{:X} L={:.3f} R={:.3f} LT={:.3f} RT={:.3f}",
                                     regs.rbx, m[0], m[1], m[2], m[3]);
                }
            }
        };
    } // namespace

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate ImpulseProbeHook: installing");

        const auto request_site = addrs.pad_rumble_request.value();
        const auto update_site  = addrs.pad_xinput_update.value();
        // Both sites sit at fixed image RVAs in 1.53; log callers as IDA addresses.
        g_base = request_site - 0x2343270;

        auto request = mem::make_hook<RumbleRequest>(request_site);
        if (!request) {
            log::get()->error("Syndicate ImpulseProbeHook: request hook failed: {}", request.error());
            return false;
        }
        auto update = mem::make_hook<MotorUpdate>(update_site);
        if (!update) {
            log::get()->error("Syndicate ImpulseProbeHook: update hook failed: {}", update.error());
            return false;
        }
        g_hooks.at(0) = std::move(*request);
        g_hooks.at(1) = std::move(*update);

        log::get()->info("Syndicate ImpulseProbeHook: installed at 0x{:X} and 0x{:X}", request_site, update_site);
        return true;
    }
} // namespace hooks
