#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>
#include <tuple>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"
#include "registry/ini_field.hpp"

#include "game/addresses.hpp"

namespace game {
    struct LanguageUnlockHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::LanguageUnlockHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "LanguageUnlock";
        static constexpr std::string_view section = "Language Unlock";

        static constexpr auto required_patterns = std::array<PatternField, 1> {
            &Addrs::lang_setup,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 1> {
            &Addrs::lang_bf_write,
        };

        struct Config : config_base<Config> {
            ini_field<bool> unlock_all {"Language Unlock", "Enabled", true};
            ini_field<bool> include_loctest {"Language Unlock", "IncludeLocTest", false};

            static constexpr std::size_t field_count = 2;
            static constexpr auto        field_ptrs =
                std::tuple {&Config::unlock_all, &Config::include_loctest};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
