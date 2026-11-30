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

// Lets you hold A to boost the carriage instead of mashing it.
//
// The carriage boost (action 137) only counts the frame the button goes down,
// and the boost itself is on a cooldown, so mashing faster gains nothing but
// holding does nothing at all. While the boost action is held, this gives the
// carriage input step single-frame "just pressed" pulses timed like good
// mashing: one as soon as no boost is running (which chains the next boost),
// and one late in each boost to keep the momentum streak alive across the
// gap. A pulse is one frame, like a real press: a flag held every frame breaks
// the carriage.
namespace game {
    struct HoldToBoostHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::HoldToBoostHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name    = "HoldToBoost";
        static constexpr std::string_view section = "Hold To Boost";

        static constexpr auto required_patterns = std::array<PatternField, 2> {
            &Addrs::carriage_boost_pressed,
            &Addrs::input_action_held,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        // Switched live by `Enabled` in its section; the callback checks the flag.
        struct Config : config_base<Config> {
            ini_field<int> interval_ms {"Hold To Boost", "IntervalMs", 250};
            ini_field<int> keep_alive_ms {"Hold To Boost", "KeepAliveMs", 2500};

            static constexpr std::size_t field_count = 2;
            static constexpr auto        field_ptrs  = std::tuple {&Config::interval_ms, &Config::keep_alive_ms};
        };

        static void on_reload(const Config &cfg);
        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
