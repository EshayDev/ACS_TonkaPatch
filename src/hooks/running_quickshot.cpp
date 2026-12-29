#include "hooks/running_quickshot.hpp"

#include <cstdint>

#include <array>
#include <string_view>
#include <vector>

#include <Windows.h>

#include <Xinput.h>

#include "logger.hpp" // IWYU pragma: keep

#include "game/character.hpp"

#include "hooks/hooks.hpp"

namespace hooks {
    namespace {
        using Tag = game::RunningQuickshotHook;
        namespace chr = game::character;

        // Navigation callback descriptors: hash, callback index, nested level 0.
        constexpr std::uint32_t k_nav_hash  = 0x7FD1FAE1;
        constexpr std::uint32_t k_nav_index = 142;
        // AC.ini sprint control, Left Shift by default.
        constexpr int k_sprint_control = 176;
        constexpr int k_sprint_default = 42;
        // Right trigger past XInput's own dead zone.
        constexpr std::uint8_t k_trigger_down = XINPUT_GAMEPAD_TRIGGER_THRESHOLD;
        constexpr std::int32_t k_ground_normal = 5;

        using NavFn = void (*)(std::uint8_t *node, void *direction, float speed, bool high_profile,
                               std::uint8_t *handled);

        std::array<NavFn, 3> g_original {};
        int                  g_sprint_vk = VK_LSHIFT;

        // Game thread only: the last player and the speed it last ran at.
        std::uintptr_t g_run_human = 0;
        float          g_run_speed = 0.0F;

        auto sprint_held() -> bool {
            if (!chr::game_window_active()) {
                return false;
            }
            return chr::key_down(g_sprint_vk) || chr::pad().right_trigger > k_trigger_down;
        }

        // The player's Human among the node's parents, with its graph.
        auto player_of(std::uint8_t *node, std::uintptr_t &human, chr::Graph &g) -> bool {
            const auto *parents = *reinterpret_cast<std::uintptr_t *const *>(node + 0x28);
            const auto  count   = *reinterpret_cast<const std::uint16_t *>(node + 0x32);
            if (parents == nullptr || count == 0 || count > 32) {
                return false;
            }
            for (std::uint16_t i = 0; i < count; ++i) {
                const auto h = parents[i]; // NOLINT
                if (chr::role(h) != chr::k_role_player) {
                    continue;
                }
                if (auto graph = chr::graph_of(h)) {
                    human = h;
                    g     = *graph;
                    return true;
                }
            }
            return false;
        }

        auto on_normal_ground(const chr::Graph &g) -> bool {
            return *reinterpret_cast<const std::int32_t *>(g.values + chr::k_off_ground) == k_ground_normal &&
                   g.values[chr::k_off_sneak] == 0;
        }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wlanguage-extension-token"
        auto player_of_guarded(std::uint8_t *node, std::uintptr_t &human, chr::Graph &g) -> bool {
            __try {
                return player_of(node, human, g);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        void keep_running(std::uint8_t *node, std::uintptr_t human) {
            __try {
                std::uintptr_t h = 0;
                chr::Graph     g;
                if (player_of(node, h, g) && h == human && g.values[chr::k_off_reflexshot] != 0 &&
                    on_normal_ground(g) && g.values[chr::k_off_running] == 0) {
                    g.values[chr::k_off_running] = 1;
                    chr::mark_dirty(g, chr::k_var_running);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
#pragma clang diagnostic pop

        template<std::size_t I>
        void navigate(std::uint8_t *node, void *direction, float speed, bool high_profile, std::uint8_t *handled) {
            const auto     original = g_original[I];
            std::uintptr_t human    = 0;
            chr::Graph     g;
            if (!hooks::registry().enabled<Tag>() || !player_of_guarded(node, human, g)) {
                original(node, direction, speed, high_profile, handled);
                return;
            }
            const bool reflex_shot = g.values[chr::k_off_reflexshot] != 0;
            if (g_run_human != human) {
                g_run_human = human;
                g_run_speed = 0.0F;
            }
            if (!reflex_shot && high_profile && speed > 0.01F && speed < 20.0F) {
                g_run_speed = speed;
            }
            const bool keep = reflex_shot && on_normal_ground(g) && speed > 0.01F && g_run_speed > 0.01F &&
                              sprint_held();
            if (keep) {
                speed        = g_run_speed;
                high_profile = true;
            }
            original(node, direction, speed, high_profile, handled);
            // The quickshot state's enter clears "running" after navigation asked
            // for high profile; set it again on the game thread.
            if (keep) {
                keep_running(node, human);
            }
        }

        struct Site {
            std::uintptr_t            fn;
            NavFn                     replacement;
            std::string_view          name;
            std::vector<std::uintptr_t> descs;
        };
    } // namespace

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate RunningQuickshotHook: installing");
        if (!chr::resolve(addrs)) {
            return false;
        }

        std::array<Site, 3> sites {{
            {.fn = addrs.nav_walk.value(), .replacement = &navigate<0>, .name = "walk", .descs = {}},
            {.fn = addrs.nav_run.value(), .replacement = &navigate<1>, .name = "run", .descs = {}},
            {.fn = addrs.nav_quickshot.value(), .replacement = &navigate<2>, .name = "quickshot", .descs = {}},
        }};
        for (std::size_t i = 0; i < sites.size(); ++i) {
            auto &s       = sites.at(i);
            g_original.at(i) = reinterpret_cast<NavFn>(s.fn);
            s.descs       = chr::find_descriptors(k_nav_hash, k_nav_index, 0, s.fn);
            if (s.descs.size() != 1) {
                log::get()->error("Syndicate RunningQuickshotHook: {} navigation callback: {} descriptors, expected 1",
                                  s.name,
                                  s.descs.size());
                return false;
            }
        }
        std::size_t swapped = 0;
        for (; swapped < sites.size(); ++swapped) {
            const auto &s = sites.at(swapped);
            if (!chr::swap_descriptors(s.descs, s.fn, reinterpret_cast<std::uintptr_t>(s.replacement))) {
                break;
            }
        }
        if (swapped != sites.size()) {
            for (std::size_t i = 0; i < swapped; ++i) {
                const auto &s = sites.at(i);
                chr::swap_descriptors(s.descs, reinterpret_cast<std::uintptr_t>(s.replacement), s.fn);
            }
            log::get()->error("Syndicate RunningQuickshotHook: a descriptor changed under us, rolled back");
            return false;
        }

        g_sprint_vk = chr::bound_key(k_sprint_control, k_sprint_default);
        const auto dropped = chr::invalidate_callback_caches(k_nav_index, true);
        log::get()->info("Syndicate RunningQuickshotHook: walk/run/quickshot navigation at 0x{:X}/0x{:X}/0x{:X}, "
                         "sprint key VK 0x{:02X} or right trigger, {} caches refreshed",
                         sites[0].descs[0],
                         sites[1].descs[0],
                         sites[2].descs[0],
                         g_sprint_vk,
                         dropped);
        return true;
    }
} // namespace hooks
