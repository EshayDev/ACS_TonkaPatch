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

// Dev probe for leftover impulse trigger support. Off by default.
//
// The pad keeps four motor strengths each frame. On the Xbox order these are
// left motor, right motor, left trigger, right trigger. The PC XInput path only
// sends the first two. The probe logs every rumble request (channel, strength,
// time and caller) and every change in the trigger motors, to see what the game
// would send to the triggers.
namespace game {
    struct ImpulseProbeHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::ImpulseProbeHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "ImpulseProbe";
        static constexpr std::string_view section            = "Impulse Probe";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 2> {
            &Addrs::pad_rumble_request,
            &Addrs::pad_xinput_update,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            static constexpr std::size_t field_count = 0;
            static constexpr auto        field_ptrs  = std::tuple {};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
