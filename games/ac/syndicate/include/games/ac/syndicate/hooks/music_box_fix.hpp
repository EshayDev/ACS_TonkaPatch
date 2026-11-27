#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>
#include <tuple>

#include "core/hooks/registry/config_base.hpp"
#include "core/hooks/registry/dep_list.hpp"
#include "core/hooks/registry/hook_traits.hpp"
#include "core/hooks/registry/ini_field.hpp"

#include "games/ac/syndicate/game_data.hpp"

// Fixes a Secrets of London music box tune playing on the player after a load
// or fast travel, once music boxes have been turned in at the vault.
//
// While the world loads, a state graph's "play sounds" step posts the vault's
// music box events (one per tune). On some loads (the first spawn, then every
// second fast travel) the sound object it resolves is the global one instead of
// the music box's own emitter, so Wwise plays the tune at the listener. The
// music bus is held during the load screen, so it is heard once the player
// spawns. On the other loads the same events go to the boxes' own emitters,
// far from the player, as intended.
//
// The fix drops those music box posts from that step while the game is loading.
// The boxes' own emitters and every other sound are untouched.
namespace games::ac::syndicate {
    struct MusicBoxFixHook {};
} // namespace games::ac::syndicate

namespace hooks {
    template<>
    struct HookTraits<games::ac::syndicate::MusicBoxFixHook> {
        using Addrs        = games::game_data<games::ac::Syndicate>::ResolvedAddresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name    = "MusicBoxFix";
        static constexpr std::string_view section = "Music Box Fix";

        using hard_deps = dep_list<>;
        using soft_deps = dep_list<>;

        static constexpr auto required_patterns = std::array<PatternField, 2> {
            &Addrs::anvil_sound_event_post,
            &Addrs::graph_sound_post_call,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        // Switched live by `Enabled` in its section; the callbacks check the flag.
        struct Config : config_base<Config> {
            static constexpr std::size_t field_count = 0;
            static constexpr auto        field_ptrs  = std::tuple {};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
