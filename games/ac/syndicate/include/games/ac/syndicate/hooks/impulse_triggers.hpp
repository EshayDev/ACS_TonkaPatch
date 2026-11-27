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

// Restores the impulse trigger rumble the PC version computes and then drops.
//
// The pad keeps four motor strengths each frame: left and right motor, then left
// and right trigger (the Xbox order). The PC XInput path only sends the first
// two, and XInput can't reach the trigger motors anyway. This hook sends all
// four through Windows.Gaming.Input instead, which can, and skips the XInput
// call while a Windows.Gaming.Input gamepad is connected. Without one (a DS4, or
// no Xbox pad) the game's own XInput call runs as before.
//
// The game's only trigger effect left on PC is a right-trigger kick (0.4 for
// 0.2 s), probably on gunshots. The game's vibration setting still applies.
namespace games::ac::syndicate {
    struct ImpulseTriggersHook {};
} // namespace games::ac::syndicate

namespace hooks {
    template<>
    struct HookTraits<games::ac::syndicate::ImpulseTriggersHook> {
        using Addrs        = games::game_data<games::ac::Syndicate>::ResolvedAddresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name    = "ImpulseTriggers";
        static constexpr std::string_view section = "Impulse Triggers";

        using hard_deps = dep_list<>;
        using soft_deps = dep_list<>;

        static constexpr auto required_patterns = std::array<PatternField, 2> {
            &Addrs::pad_vibration_enabled,
            &Addrs::pad_xinput_set_state_call,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            // Multiplier for the trigger motors, clamped to 0..1 after scaling.
            ini_field<float> trigger_strength {"Impulse Triggers", "TriggerStrength", 1.0F};

            static constexpr std::size_t field_count = 1;
            static constexpr auto        field_ptrs  = std::tuple {&Config::trigger_strength};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
