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

// Phase 0 of the DLAA work (docs/dlaa-plan.md): observe the game's calls into
// GFSDK_TXAA.win64.dll without changing anything they do, and log what DLAA
// would be given. Off by default; only useful with [Logging] Enabled = true.
namespace games::ac::syndicate {
    struct TxaaReconHook {};
} // namespace games::ac::syndicate

namespace hooks {
    template<>
    struct HookTraits<games::ac::syndicate::TxaaReconHook> {
        using Addrs        = games::game_data<games::ac::Syndicate>::ResolvedAddresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "TxaaRecon";
        static constexpr std::string_view section            = "TXAA Recon";
        static constexpr bool             enabled_by_default = false;

        using hard_deps = dep_list<>;
        using soft_deps = dep_list<>;

        // The hook targets an export of the unprotected TXAA DLL, so nothing in
        // the game binary has to be pattern-matched.
        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            ini_field<int>  detailed_calls {"TXAA Recon", "DetailedCalls", 8};
            ini_field<bool> dump_image {"TXAA Recon", "DumpImage", false};

            static constexpr std::size_t field_count = 2;
            static constexpr auto        field_ptrs =
                std::tuple {&Config::detailed_calls, &Config::dump_image};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
