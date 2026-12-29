#include "hooks/eagle_sprint.hpp"

#include <cstdint>

#include <atomic>
#include <string_view>

#include <Windows.h>

#include <Xinput.h>

#include "logger.hpp" // IWYU pragma: keep

#include "mem/write.hpp"

#include "game/character.hpp"

#include "hooks/hooks.hpp"

namespace hooks {
    namespace {
        using Tag = game::EagleSprintHook;
        namespace chr = game::character;

        constexpr std::uintptr_t k_update_slot      = 72 * 8;
        constexpr std::uintptr_t k_should_stop_slot = 0x238;
        // Component +0x18 = entity; entity +0x70 = controller; controller +0x990 = EagleVisionManager.
        constexpr std::uintptr_t k_comp_entity  = 0x18;
        constexpr std::uintptr_t k_entity_ctl   = 0x70;
        constexpr std::uintptr_t k_ctl_manager  = 0x990;
        constexpr std::uintptr_t k_manager_flags = 0x50;
        constexpr std::uint16_t  k_flag_on       = 1;
        // AC.ini Eagle Vision control, V by default.
        constexpr int k_eagle_control = 20;
        constexpr int k_eagle_default = 47;

        using UpdateFn     = std::uintptr_t (*)(void *comp, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c);
        using ShouldStopFn = bool (*)(void *comp);
        using SwitchFn     = void (*)(void *manager, bool on);
        using CanTurnOnFn  = bool (*)(void *manager);

        UpdateFn       g_update      = nullptr;
        ShouldStopFn   g_should_stop = nullptr;
        SwitchFn       g_switch_off  = nullptr;
        SwitchFn       g_switch_on   = nullptr;
        CanTurnOnFn    g_can_turn_on = nullptr;
        std::uintptr_t g_manager_vt  = 0;
        int            g_eagle_vk    = 'V';

        // Manager whose "on" flag is hidden right now (an update is running).
        std::atomic<std::uintptr_t> g_hidden_manager {0};
        std::atomic<bool>           g_reported {false};

        // Button edge state per manager (two twins).
        std::uintptr_t g_key_manager[2] {};
        bool           g_key_prev[2] {};

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wlanguage-extension-token"
        template<typename T>
        auto at(std::uintptr_t p) -> T {
            return *reinterpret_cast<const T *>(p);
        }

        auto manager_of(void *comp) -> std::uintptr_t {
            __try {
                const auto entity = at<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(comp) + k_comp_entity);
                const auto ctl    = entity != 0 ? at<std::uintptr_t>(entity + k_entity_ctl) : 0;
                return ctl != 0 ? at<std::uintptr_t>(ctl + k_ctl_manager) : 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return 0;
            }
        }

        // The player's EagleVisionManager flags, or null for anyone else.
        auto player_flags(void *comp) -> std::uint16_t * {
            __try {
                const auto entity = at<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(comp) + k_comp_entity);
                if (entity == 0 || (at<std::uint32_t>(entity + chr::k_entity_role) & 7U) != chr::k_role_player) {
                    return nullptr;
                }
                const auto ctl = at<std::uintptr_t>(entity + k_entity_ctl);
                const auto mgr = ctl != 0 ? at<std::uintptr_t>(ctl + k_ctl_manager) : 0;
                if (mgr == 0 || at<std::uintptr_t>(mgr) != g_manager_vt) {
                    return nullptr;
                }
                return reinterpret_cast<std::uint16_t *>(mgr + k_manager_flags);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return nullptr;
            }
        }

        auto player_running(void *comp) -> bool {
            __try {
                const auto entity = at<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(comp) + k_comp_entity);
                const auto g      = chr::graph_of(chr::human_of(entity));
                return g && g->values[chr::k_off_running] != 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        void switch_eagle(std::uintptr_t mgr, bool on) {
            __try {
                if (!on) {
                    g_switch_off(reinterpret_cast<void *>(mgr), false);
                } else if (g_can_turn_on(reinterpret_cast<void *>(mgr))) {
                    g_switch_on(reinterpret_cast<void *>(mgr), true);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
#pragma clang diagnostic pop

        auto eagle_button_down() -> bool {
            return chr::game_window_active() &&
                   (chr::key_down(g_eagle_vk) || (chr::pad().buttons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0);
        }

        // While sprinting the game ignores the Eagle Vision button; a press the
        // game did not act on this update is handled here.
        void button_while_running(void *comp, std::uint16_t *flags, bool game_handled) {
            const auto mgr  = reinterpret_cast<std::uintptr_t>(flags) - k_manager_flags;
            int        slot = g_key_manager[0] == mgr ? 0 : g_key_manager[1] == mgr ? 1 : (g_key_manager[0] != 0 ? 1 : 0);
            if (g_key_manager[slot] != mgr) {
                g_key_manager[slot] = mgr;
                g_key_prev[slot]    = true;
            }
            const bool down    = eagle_button_down();
            const bool pressed = down && !g_key_prev[slot];
            g_key_prev[slot]   = down;
            if (!pressed || game_handled || !player_running(comp)) {
                return;
            }
            switch_eagle(mgr, (*flags & k_flag_on) == 0);
        }

        auto update(void *comp, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c) -> std::uintptr_t {
            std::uint16_t *flags = hooks::registry().enabled<Tag>() ? player_flags(comp) : nullptr;
            if (flags == nullptr) {
                return g_update(comp, a, b, c);
            }
            auto      *atomic_flags = reinterpret_cast<volatile SHORT *>(flags);
            const auto mgr          = reinterpret_cast<std::uintptr_t>(flags) - k_manager_flags;
            bool       hidden       = false;
            if ((*flags & k_flag_on) != 0) {
                g_hidden_manager.store(mgr);
                InterlockedAnd16(atomic_flags, static_cast<SHORT>(~k_flag_on));
                hidden = true;
            }
            const std::uint16_t before = *flags;
            const auto          result = g_update(comp, a, b, c);
            const bool          game_handled = ((*flags ^ before) & k_flag_on) != 0;
            if (hidden) {
                // Hidden, the game thinks Eagle Vision is off; if it switched it on
                // during this update, the button was pressed: the player wants it off.
                const bool toggled = (*flags & k_flag_on) != 0;
                InterlockedOr16(atomic_flags, static_cast<SHORT>(k_flag_on));
                g_hidden_manager.store(0);
                if (toggled) {
                    switch_eagle(mgr, false);
                } else if (player_running(comp) && !g_reported.exchange(true, std::memory_order_relaxed)) {
                    log::get()->info("Syndicate EagleSprintHook: Eagle Vision kept on while sprinting");
                }
            }
            button_while_running(comp, flags, game_handled);
            return result;
        }

        // "Stop" only because the update above hides the flag right now (maybe on
        // another thread): ignore it. Every other reason to stop is kept.
        auto should_stop(void *comp) -> bool {
            if (!g_should_stop(comp)) {
                return false;
            }
            const auto hidden = g_hidden_manager.load();
            return hidden == 0 || manager_of(comp) != hidden;
        }

        auto patch_slot(std::uintptr_t vtable, std::uintptr_t slot, std::uintptr_t expected, std::uintptr_t fn)
            -> bool {
            if (at<std::uintptr_t>(vtable + slot) != expected) {
                return false;
            }
            return mem::write(vtable + slot, fn);
        }
    } // namespace

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate EagleSprintHook: installing");
        if (!chr::resolve(addrs)) {
            return false;
        }
        g_update      = reinterpret_cast<UpdateFn>(addrs.eagle_behaviour_update.value());
        g_should_stop = reinterpret_cast<ShouldStopFn>(addrs.eagle_should_stop.value());
        g_switch_off  = reinterpret_cast<SwitchFn>(addrs.eagle_switch_off.value());
        g_switch_on   = reinterpret_cast<SwitchFn>(addrs.eagle_switch_on.value());
        g_can_turn_on = reinterpret_cast<CanTurnOnFn>(addrs.eagle_can_turn_on.value());
        g_manager_vt  = chr::rip_target(addrs.eagle_manager_vtable_lea.value());
        const auto behaviour_vt = chr::rip_target(addrs.eagle_behaviour_vtable_lea.value());
        const auto component_vt = chr::rip_target(addrs.eagle_component_vtable_lea.value());

        if (at<std::uintptr_t>(behaviour_vt + k_update_slot) != reinterpret_cast<std::uintptr_t>(g_update) ||
            at<std::uintptr_t>(component_vt + k_should_stop_slot) != reinterpret_cast<std::uintptr_t>(g_should_stop)) {
            log::get()->error("Syndicate EagleSprintHook: vtables at 0x{:X}/0x{:X} do not hold the expected functions",
                              behaviour_vt,
                              component_vt);
            return false;
        }
        g_eagle_vk = chr::bound_key(k_eagle_control, k_eagle_default);

        if (!patch_slot(component_vt, k_should_stop_slot, reinterpret_cast<std::uintptr_t>(g_should_stop),
                        reinterpret_cast<std::uintptr_t>(&should_stop))) {
            log::get()->error("Syndicate EagleSprintHook: component vtable write failed");
            return false;
        }
        if (!patch_slot(behaviour_vt, k_update_slot, reinterpret_cast<std::uintptr_t>(g_update),
                        reinterpret_cast<std::uintptr_t>(&update))) {
            (void)mem::write(component_vt + k_should_stop_slot, reinterpret_cast<std::uintptr_t>(g_should_stop));
            log::get()->error("Syndicate EagleSprintHook: behaviour vtable write failed");
            return false;
        }
        log::get()->info("Syndicate EagleSprintHook: behaviour vtable 0x{:X}, component vtable 0x{:X}, "
                         "Eagle Vision key VK 0x{:02X} or right stick",
                         behaviour_vt,
                         component_vt,
                         g_eagle_vk);
        return true;
    }
} // namespace hooks
