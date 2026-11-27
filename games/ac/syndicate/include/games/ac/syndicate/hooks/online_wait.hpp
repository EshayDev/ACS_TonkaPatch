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

// Skips the "Initializing online services..." wait after the title screen
// when Uplay is in offline mode (about 15-30 s).
//
// Measured on v1.53: the game runs a SystemConnectionOperation with a 30 s
// timeout. Its start function does nothing in Uplay offline mode, so the
// operation can only end by timing out, and the spinner stays up until it
// does. This shortens that timeout when Uplay reports offline mode; online,
// nothing changes.
namespace games::ac::syndicate {
    struct OnlineWaitHook {};
} // namespace games::ac::syndicate

namespace hooks {
    template<>
    struct HookTraits<games::ac::syndicate::OnlineWaitHook> {
        using Addrs        = games::game_data<games::ac::Syndicate>::ResolvedAddresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "OnlineWait";
        static constexpr std::string_view section            = "Skip Online Wait";
        static constexpr bool             enabled_by_default = false;

        using hard_deps = dep_list<>;
        using soft_deps = dep_list<>;

        static constexpr auto required_patterns = std::array<PatternField, 1> {&Addrs::system_connection_timeout};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            static constexpr std::size_t field_count = 0;
            static constexpr auto        field_ptrs  = std::tuple {};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
