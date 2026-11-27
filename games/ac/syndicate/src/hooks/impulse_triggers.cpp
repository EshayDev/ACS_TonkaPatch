#include "games/ac/syndicate/hooks/impulse_triggers.hpp"

#include <cstdint>
#include <cstring>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

#include <windows.h>

#include <roapi.h>
#include <windows.gaming.input.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/mem/hook.hpp"

#include "games/ac/syndicate/registry.hpp"

#pragma comment(lib, "runtimeobject.lib")

namespace hooks {
    namespace {
        using Tag = games::ac::syndicate::ImpulseTriggersHook;
        namespace wgi = ABI::Windows::Gaming::Input;
        using Microsoft::WRL::ComPtr;

        // Pointer to the pad's float[4] motor strengths (unaligned field).
        constexpr std::uintptr_t k_motor_ptr_offset = 0x284;
        constexpr std::uintptr_t k_call_size        = 5;
        constexpr std::int64_t   k_no_owner         = -1;

        constexpr auto k_rescan_interval = std::chrono::seconds(1);
        constexpr auto k_resend_interval = std::chrono::milliseconds(100);
        constexpr auto k_wait_interval   = std::chrono::milliseconds(50);

        using Motors = std::array<float, 4>; // left, right, left trigger, right trigger

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        std::array<mem::MidHook, 2> g_hooks;
        std::mutex                  g_mutex;
        std::condition_variable     g_wake;
        Motors                      g_motors {};
#pragma clang diagnostic pop

        std::uint64_t              g_motors_serial = 0; // guarded by g_mutex
        std::atomic<bool>          g_have_gamepad {false};
        std::atomic<bool>          g_vibration_on {false};
        std::atomic<bool>          g_active {false};
        std::atomic<std::int64_t>  g_owner {k_no_owner};
        std::atomic<std::uintptr_t> g_call_return {0};

        void publish(const Motors &m) {
            {
                const std::scoped_lock lock(g_mutex);
                if (m == g_motors) {
                    return;
                }
                g_motors = m;
                ++g_motors_serial;
            }
            g_wake.notify_one();
        }

        auto first_gamepad(wgi::IGamepadStatics &statics) -> ComPtr<wgi::IGamepad> {
            ComPtr<ABI::Windows::Foundation::Collections::IVectorView<wgi::Gamepad *>> pads;
            if (FAILED(statics.get_Gamepads(&pads)) || !pads) {
                return nullptr;
            }
            unsigned int count = 0;
            if (FAILED(pads->get_Size(&count)) || count == 0) {
                return nullptr;
            }
            ComPtr<wgi::IGamepad> pad;
            if (FAILED(pads->GetAt(0, &pad))) {
                return nullptr;
            }
            return pad;
        }

        // Owns all Windows.Gaming.Input calls, on its own MTA thread so the game
        // thread never waits on WinRT.
        void worker() {
            if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
                log::get()->error("Syndicate ImpulseTriggersHook: RoInitialize failed");
                return;
            }
            ComPtr<wgi::IGamepadStatics> statics;
            const Microsoft::WRL::Wrappers::HStringReference cls(RuntimeClass_Windows_Gaming_Input_Gamepad);
            if (FAILED(RoGetActivationFactory(cls.Get(), IID_PPV_ARGS(&statics)))) {
                log::get()->error("Syndicate ImpulseTriggersHook: no Windows.Gaming.Input");
                return;
            }

            ComPtr<wgi::IGamepad> pad;
            auto          last_scan = std::chrono::steady_clock::now() - k_rescan_interval;
            auto          last_send = last_scan;
            std::uint64_t sent      = 0;
            Motors        current {};

            while (true) {
                const auto now = std::chrono::steady_clock::now();
                if (now - last_scan >= k_rescan_interval) {
                    last_scan     = now;
                    auto found    = first_gamepad(*statics.Get());
                    const bool had = pad != nullptr;
                    if ((found != nullptr) != had) {
                        log::get()->info("Syndicate ImpulseTriggersHook: Windows.Gaming.Input gamepad {}",
                                         found ? "connected" : "gone");
                    }
                    pad = std::move(found);
                    g_have_gamepad.store(pad != nullptr, std::memory_order_relaxed);
                    if (!pad) {
                        g_owner.store(k_no_owner, std::memory_order_relaxed);
                    }
                    sent = 0; // resend to a new pad
                }

                {
                    std::unique_lock lock(g_mutex);
                    g_wake.wait_for(lock, k_wait_interval, [&] { return g_motors_serial != sent; });
                    if (g_motors_serial != sent) {
                        current = g_motors;
                        sent    = g_motors_serial;
                        last_send = {}; // force a send
                    }
                }

                if (!pad) {
                    continue;
                }
                const bool idle = std::ranges::all_of(current, [](float v) { return v == 0.0F; });
                const auto t    = std::chrono::steady_clock::now();
                if (t - last_send < k_resend_interval || (idle && last_send != decltype(last_send) {})) {
                    continue;
                }
                last_send = t;
                const wgi::GamepadVibration vib {
                    .LeftMotor    = current[0],
                    .RightMotor   = current[1],
                    .LeftTrigger  = current[2],
                    .RightTrigger = current[3],
                };
                if (FAILED(pad->put_Vibration(vib))) {
                    pad.Reset();
                    g_have_gamepad.store(false, std::memory_order_relaxed);
                }
            }
        }

        // Start of the branch that packs the motors when vibration is on
        // (the vibration option and the game's own gates all passed).
        struct VibrationEnabled {
            [[maybe_unused]] static constexpr std::string_view name = "ImpulseTriggers/VibrationEnabled";

            [[maybe_unused]] static void operator()(mem::Registers & /*regs*/) {
                g_vibration_on.store(true, std::memory_order_relaxed);
            }
        };

        // XInputSetState(userIndex ecx, &vibration rdx), pad in rbx. Sends all
        // four motors through Windows.Gaming.Input instead and skips the call.
        struct SetState {
            [[maybe_unused]] static constexpr std::string_view name = "ImpulseTriggers/SetState";

            [[maybe_unused]] static void operator()(mem::Registers &regs) {
                const bool vibration_on = g_vibration_on.exchange(false, std::memory_order_relaxed);

                if (!games::ac::syndicate::registry().enabled<Tag>() ||
                    !g_have_gamepad.load(std::memory_order_relaxed) || regs.rbx == 0) {
                    if (g_active.exchange(false, std::memory_order_relaxed)) {
                        publish({});
                    }
                    return;
                }

                // With several XInput pads connected, only the first one that
                // reaches here drives the Windows.Gaming.Input gamepad.
                const auto user  = static_cast<std::int64_t>(regs.rcx & 0xFFFFFFFF);
                auto       owner = k_no_owner;
                if (!g_owner.compare_exchange_strong(owner, user, std::memory_order_relaxed) && owner != user) {
                    return;
                }

                Motors m {};
                if (vibration_on) {
                    std::uintptr_t motors_addr = 0;
                    std::memcpy(&motors_addr, reinterpret_cast<const void *>(regs.rbx + k_motor_ptr_offset),
                                sizeof(motors_addr));
                    if (motors_addr != 0) {
                        std::memcpy(m.data(), reinterpret_cast<const void *>(motors_addr), sizeof(m));
                    }
                    const float scale =
                        games::ac::syndicate::registry().config<Tag>().trigger_strength.get();
                    m[2] *= scale;
                    m[3] *= scale;
                    for (auto &v : m) {
                        v = std::clamp(v, 0.0F, 1.0F);
                    }
                }
                g_active.store(true, std::memory_order_relaxed);
                publish(m);

                regs.rax = ERROR_SUCCESS;
                regs.rip = g_call_return.load(std::memory_order_relaxed);
            }
        };
    } // namespace

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate ImpulseTriggersHook: installing");

        const auto enabled_site = addrs.pad_vibration_enabled.value();
        const auto call_site    = addrs.pad_xinput_set_state_call.value();
        g_call_return.store(call_site + k_call_size, std::memory_order_relaxed);

        auto enabled = mem::make_hook<VibrationEnabled>(enabled_site);
        if (!enabled) {
            log::get()->error("Syndicate ImpulseTriggersHook: enabled hook failed: {}", enabled.error());
            return false;
        }
        auto set_state = mem::make_hook<SetState>(call_site);
        if (!set_state) {
            log::get()->error("Syndicate ImpulseTriggersHook: set state hook failed: {}", set_state.error());
            return false;
        }
        g_hooks.at(0) = std::move(*enabled);
        g_hooks.at(1) = std::move(*set_state);

        std::thread(worker).detach();

        log::get()->info("Syndicate ImpulseTriggersHook: installed at 0x{:X} and 0x{:X}", enabled_site, call_site);
        return true;
    }
} // namespace hooks
