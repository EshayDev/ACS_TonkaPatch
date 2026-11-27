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
#include "core/hooks/registry/parsers.hpp"

#include "games/ac/syndicate/game_data.hpp"

namespace games::ac::syndicate {
    struct CpuTweaksHook {};
} // namespace games::ac::syndicate

namespace hooks {
    template<>
    struct HookTraits<games::ac::syndicate::CpuTweaksHook> {
        using Addrs        = games::game_data<games::ac::Syndicate>::ResolvedAddresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "CpuTweaks";
        static constexpr std::string_view section = "";

        using hard_deps = dep_list<>;
        using soft_deps = dep_list<>;

        // OS-level process tweaks: nothing in the game binary is touched.
        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            // Every tweak is applied once, after the delay in [Core 0 Fix].
            ini_field<bool>          core0 {"Core 0 Fix", "Enabled", true};
            ini_field<int>           core0_mode {"Core 0 Fix", "Mode", 1};
            ini_field<int>           init_delay_ms {"Core 0 Fix", "DelayMs", 8000};
            ini_field<bool>          soft_affinity {"Core 0 Fix", "SoftAffinity", false};
            ini_field<bool>          custom_mask_on {"Custom Affinity", "Enabled", false};
            ini_field<std::uint64_t> custom_mask {"Custom Affinity", "Mask", 0};
            ini_field<bool>          priority_on {"Process Priority", "Enabled", true};
            ini_field<int>           priority {"Process Priority", "Level", 1};
            ini_field<bool>          watchdog {"Process Priority", "Watchdog", true};
            ini_field<bool>          disable_ecoqos {"Disable Power Throttling", "Enabled", true};
            ini_field<bool>          timer {"High Precision Timer", "Enabled", true};

            static constexpr std::size_t field_count = 11;
            static constexpr auto        field_ptrs  = std::tuple {&Config::core0,
                                                                   &Config::core0_mode,
                                                                   &Config::init_delay_ms,
                                                                   &Config::soft_affinity,
                                                                   &Config::custom_mask_on,
                                                                   &Config::custom_mask,
                                                                   &Config::priority_on,
                                                                   &Config::priority,
                                                                   &Config::watchdog,
                                                                   &Config::disable_ecoqos,
                                                                   &Config::timer};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
