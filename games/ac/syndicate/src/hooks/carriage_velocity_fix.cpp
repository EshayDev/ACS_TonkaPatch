#include "games/ac/syndicate/hooks/carriage_velocity_fix.hpp"

#include <cstdint>

#include <algorithm>
#include <string_view>
#include <utility>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/mem/hook.hpp"

#include "games/ac/syndicate/registry.hpp"

namespace hooks {
    namespace {
        using Tag = games::ac::syndicate::CarriageVelocityFixHook;

        // At the hook site the game has just picked the velocity scale:
        //   xmm0 = clock 1/dt (0 when there is no clock)
        //   xmm2 = min(xmm0, 70.0)
        // and goes on to compute velocity = (new_pos - old_pos) * xmm2 into
        // [component+0x1140]. Using 1/dt itself makes the velocity correct at
        // any framerate; below 70 FPS nothing changes.
        //
        // Frames shorter than 1 ms still get clamped so a hitch cannot blow
        // the velocity up.
        constexpr float k_max_inv_dt = 1000.0F;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        mem::MidHook g_hook;
#pragma clang diagnostic pop

        struct InvDtUnclamp {
            [[maybe_unused]] static constexpr std::string_view name = "CarriageVelocityFix/InvDt";

            [[maybe_unused]] static void operator()(mem::Registers &regs) {
                if (!games::ac::syndicate::registry().enabled<Tag>()) {
                    return;
                }
                const float inv_dt = regs.xmm0.f32[0];
                if (inv_dt > regs.xmm2.f32[0]) {
                    regs.xmm2.f32[0] = std::min(inv_dt, k_max_inv_dt);
                }
            }
        };
    } // namespace

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate CarriageVelocityFixHook: installing");

        auto site = addrs.carriage_inv_dt_clamp.value();
        auto hook = mem::make_hook<InvDtUnclamp>(site);
        if (!hook) {
            log::get()->error("Syndicate CarriageVelocityFixHook: hook failed: {}", hook.error());
            return false;
        }
        g_hook = std::move(*hook);

        log::get()->info("Syndicate CarriageVelocityFixHook: installed at 0x{:X}", site);
        return true;
    }
} // namespace hooks
