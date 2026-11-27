#pragma once

#include <cctype>
#include <cstdint>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>

#include "core/hooks/registry/config_base.hpp"
#include "core/hooks/registry/dep_list.hpp"
#include "core/hooks/registry/hook_traits.hpp"
#include "core/hooks/registry/ini_field.hpp"

#include "games/ac/syndicate/game_data.hpp"

// Phase 1 of docs/dlaa-plan.md: replaces the game's TXAA resolve with NVIDIA
// DLSS in DLAA mode. Only takes effect with TXAA 2x or 4x selected in the
// game; if DLSS cannot run, the original TXAA resolve is used instead.
namespace games::ac::syndicate {
    struct DlaaHook {};
} // namespace games::ac::syndicate

namespace hooks {
    // DLSS render preset: a letter (J, K, ...) or the NGX enum value; 0 lets DLSS choose.
    struct dlss_preset_parser {
        static auto operator()(const std::string &s) -> int {
            const std::string_view sv = detail::trim(s);
            if (sv.size() == 1 && std::isalpha(static_cast<unsigned char>(sv[0])) != 0) {
                return std::toupper(static_cast<unsigned char>(sv[0])) - 'A' + 1;
            }
            if (detail::ascii_iequal(sv, "default")) {
                return 0;
            }
            return default_parser<int> {}(s);
        }
    };

    template<>
    struct HookTraits<games::ac::syndicate::DlaaHook> {
        using Addrs        = games::game_data<games::ac::Syndicate>::ResolvedAddresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "DLAA";
        static constexpr std::string_view section            = "DLAA";
        static constexpr bool             enabled_by_default = true;

        using hard_deps = dep_list<>;
        using soft_deps = dep_list<>;

        // The resolve itself hooks exports of the unprotected TXAA DLL. The
        // camera hooks for sub-pixel jitter are optional: without them DLAA runs
        // unjittered.
        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns =
            std::array<PatternField, 8> {&Addrs::camera_set_projection, &Addrs::camera_vp_for_txaa,
                                         &Addrs::msaa_setup_jz, &Addrs::txaa_mode_call,
                                         &Addrs::msaa_resolve_step, &Addrs::hud_set_projection_call,
                                         &Addrs::hud_pass_view_proj_first, &Addrs::hud_pass_view_proj_second};

        struct Config : config_base<Config> {
            // DLSS render preset letter: K (transformer, default) or J.
            ini_field<int, dlss_preset_parser> preset {"DLAA", "Preset", 11};
            // 0 = off, 1 = motion vectors, 2 = reprojection error.
            ini_field<int> debug_view {"DLAA", "DebugView", 0};
            // The game's depth buffer is reversed (near = 1).
            ini_field<bool> depth_inverted {"DLAA", "DepthInverted", true};
            // Depth to NDC z for the camera matrices TXAA is given: z = d * scale + bias.
            ini_field<float> depth_scale {"DLAA", "DepthScale", 1.0F};
            ini_field<float> depth_bias {"DLAA", "DepthBias", 0.0F};
            // Sub-pixel camera jitter (Halton 2,3), so DLAA can resolve detail
            // finer than a pixel. Live toggle.
            ini_field<bool> jitter {"DLAA", "Jitter", true};
            // Length of the jitter sequence; DLSS wants at least 8 for DLAA.
            ini_field<int> jitter_phases {"DLAA", "JitterPhases", 16};
            // Flip the sign of the jitter DLSS is told about (testing aid).
            ini_field<bool> invert_jitter_x {"DLAA", "InvertJitterX", false};
            ini_field<bool> invert_jitter_y {"DLAA", "InvertJitterY", false};

            // Jitter amplitude multiplier (testing aid, live).
            ini_field<float> jitter_scale {"DLAA", "JitterScale", 1.0F};

            // Render without MSAA while TXAA is selected, leaving all anti-aliasing
            // to DLAA (run by an own pass, since the game skips TXAA without
            // MSAA). Live toggle.
            ini_field<bool> no_msaa {"DLAA", "NoMsaa", false};


            static constexpr std::size_t field_count = 11;
            static constexpr auto        field_ptrs  = std::tuple {&Config::preset,
                                                                   &Config::debug_view,
                                                                   &Config::depth_inverted,
                                                                   &Config::depth_scale,
                                                                   &Config::depth_bias,
                                                                   &Config::jitter,
                                                                   &Config::jitter_phases,
                                                                   &Config::invert_jitter_x,
                                                                   &Config::invert_jitter_y,
                                                                   &Config::jitter_scale,
                                                                   &Config::no_msaa};
        };

        static void on_reload(const Config &cfg);
        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
