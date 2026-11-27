#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>

#include "games/game_data.hpp"

namespace games::ac {
    struct Syndicate {};
} // namespace games::ac

namespace games {
    template<>
    struct game_data<ac::Syndicate> {
        static constexpr std::string_view name     = "Syndicate";
        static constexpr std::string_view exe_name = "ACS.exe";

        static constexpr bool             vmprotect          = true;
        static constexpr std::string_view vmp_section_prefix = ".UBX";

        struct ResolvedAddresses {
            std::optional<std::uintptr_t> lang_setup;
            std::optional<std::uintptr_t> lang_bf_write;
            std::optional<std::uintptr_t> mode_insert;
            std::optional<std::uintptr_t> ds4_type_classify;
            std::optional<std::uintptr_t> specs_enumerate_modes;
            std::optional<std::uintptr_t> get_active_device_type;
            std::optional<std::uintptr_t> camera_smoothing_jnz;
            std::optional<std::uintptr_t> fps_sleep_branch;
            std::optional<std::uintptr_t> fps_frame_time;
            std::optional<std::uintptr_t> aspect_recompute;
            std::optional<std::uintptr_t> camera_vp_for_txaa;
            std::optional<std::uintptr_t> camera_set_projection;
            std::optional<std::uintptr_t> msaa_setup_jz;
            std::optional<std::uintptr_t> txaa_mode_call;
            std::optional<std::uintptr_t> msaa_resolve_step;
            std::optional<std::uintptr_t> hud_set_projection_call;
            std::optional<std::uintptr_t> hud_pass_view_proj_first;
            std::optional<std::uintptr_t> hud_pass_view_proj_second;
            std::optional<std::uintptr_t> system_connection_timeout;
            std::optional<std::uintptr_t> carriage_inv_dt_clamp;
            std::optional<std::uintptr_t> anvil_sound_event_post;
            std::optional<std::uintptr_t> graph_sound_post_call;
            std::optional<std::uintptr_t> pad_rumble_request;
            std::optional<std::uintptr_t> pad_xinput_update;
            std::optional<std::uintptr_t> pad_vibration_enabled;
            std::optional<std::uintptr_t> pad_xinput_set_state_call;
        };

        // clang-format off
        static constexpr auto scan_entries = std::to_array<ScanEntry<ResolvedAddresses>>({
            {.name="LANG_SETUP",             .field=&ResolvedAddresses::lang_setup,             .offset=0x00, .bytes="40 55 53 48 8B EC 48 83 EC 48 45 33 C9 48 89 74 24 40 48 8D 15"},
            {.name="LANG_BF_WRITE",          .field=&ResolvedAddresses::lang_bf_write,          .offset=0x00, .bytes="89 3D ? ? ? ? 89 1D ? ? ? ? 89 05"},
            {.name="MODE_INSERT",            .field=&ResolvedAddresses::mode_insert,            .offset=0x00, .bytes="4C 8B DC 49 89 5B ? 57 48 83 EC ? 4C 8B 41 ? 48 8B 41 ? 48 8B DA 48 8B F9 4C 3B C0 0F 82 ? ? ? ? 4D 85 C0 0F 84 ? ? ? ? 48 8B 49 ? 48 3B D1 0F 82 ? ? ? ? 48 8D 04 40"},
            {.name="DS4_TYPE_CLASSIFY",      .field=&ResolvedAddresses::ds4_type_classify,      .offset=0x00, .bytes="B9 C4 05 00 00 66 3B C1 75 ? C7 83 90 07 00 00 0B 00 00 00"},
            {.name="SPECS_ENUM_MODES",       .field=&ResolvedAddresses::specs_enumerate_modes,  .offset=0x00, .bytes="48 8B C4 55 48 8D 68 ? 48 81 EC ? ? ? ? 48 89 58 ? 48 89 70 ? 48 89 78 ? 4C 89 60 ? 45 33 E4"},
            {.name="GET_ACTIVE_DEVICE_TYPE", .field=&ResolvedAddresses::get_active_device_type, .offset=0x00, .bytes="48 8B 41 ? 48 8B 50 ? 8B 8A ? ? ? ? 48 8B 82"},
            {.name="CAMERA_SMOOTHING_JNZ",   .field=&ResolvedAddresses::camera_smoothing_jnz,   .offset=0x00, .bytes="75 ? 80 7D ? ? 75 ? 48 8B D9"},
            {.name="FPS_SLEEP_BRANCH",       .field=&ResolvedAddresses::fps_sleep_branch,       .offset=0x0E, .bytes="48 89 43 78 0F 84 ? ? ? ? 48 3B 43 70 73"},
            {.name="FPS_FRAME_TIME",         .field=&ResolvedAddresses::fps_frame_time,         .offset=0x1C, .bytes="48 03 F8 48 8B 05 ? ? ? ? F3 48 0F 2A C0 48 85 C0 79 08 F3 0F 58 05 ? ? ? ? F3 0F 59 05"},
            {.name="ASPECT_RECOMPUTE",       .field=&ResolvedAddresses::aspect_recompute,       .offset=0x00, .bytes="48 8B 0D ? ? ? ? 48 8B 01 80 B8 ? ? ? ? ? 74 ? 44 8B C7 8B D6 48 8B CB E8 ? ? ? ? 48 8B 0D"},
            {.name="CAMERA_VP_FOR_TXAA",     .field=&ResolvedAddresses::camera_vp_for_txaa,     .offset=0x00, .bytes="48 83 EC 68 80 B9 C0 03 00 00 00 75 ? 41 0F 28 00 48 8B C2 0F 29 02"},
            {.name="CAMERA_SET_PROJECTION",  .field=&ResolvedAddresses::camera_set_projection,  .offset=0x00, .bytes="48 89 5C 24 08 48 89 7C 24 10 55 48 8D 6C 24 E0 48 81 EC 20 01 00 00 0F 28 02 48 8B F9 0F 29 41 60"},
            {.name="MSAA_SETUP_JZ",          .field=&ResolvedAddresses::msaa_setup_jz,          .offset=0x09, .bytes="8B 86 E8 00 00 00 83 F8 01 74 ? 80 BF EC 04 00 00 00 75 ? 83 F8 02 74"},
            {.name="TXAA_MODE_CALL",         .field=&ResolvedAddresses::txaa_mode_call,         .offset=0x00, .bytes="E8 ? ? ? ? 4C 8B 03 41 83 B8 40 08 00 00 00 75 ? 83 C0 FC"},
            {.name="MSAA_RESOLVE_STEP",      .field=&ResolvedAddresses::msaa_resolve_step,      .offset=0x00, .bytes="48 89 74 24 18 4C 89 74 24 20 41 57 48 83 EC 30 48 8B CA 4D 8B F8 48 8B F2 E8 ? ? ? ? 48 8B CE 4C 8B F0 E8 ? ? ? ? 83 78 04 01 74"},
            {.name="HUD_SET_PROJECTION_CALL", .field=&ResolvedAddresses::hud_set_projection_call, .offset=0x0F, .bytes="E8 ? ? ? ? 49 8D 95 B0 1B 00 00 48 8B CE E8"},
            {.name="HUD_VIEW_PROJ_FIRST",    .field=&ResolvedAddresses::hud_pass_view_proj_first,  .offset=0x1E, .bytes="0F 29 45 E0 0F 29 4D C0 E8 ? ? ? ? 49 8B 95 D0 04 00 00 48 8B CE 48 81 C2 20 03 00 00 E8"},
            {.name="HUD_VIEW_PROJ_SECOND",   .field=&ResolvedAddresses::hud_pass_view_proj_second, .offset=0x1E, .bytes="0F 29 4D E0 0F 29 45 D0 E8 ? ? ? ? 49 8B 95 D0 04 00 00 48 8B CE 48 81 C2 20 03 00 00 E8"},
            // SystemConnectionOperation constructor: mov edx,30000 (timeout ms) / mov rcx,r14 <- here / call set_timeout
            {.name="SYSTEM_CONNECTION_TIMEOUT", .field=&ResolvedAddresses::system_connection_timeout, .offset=0x12, .bytes="49 89 46 40 49 89 76 38 E8 ? ? ? ? BA 30 75 00 00 49 8B CE E8"},
            // Carriage physics velocity: min(1/dt, 70.0) just picked into xmm2 / lea rsi,[rdi+1150h] <- here.
            {.name="CARRIAGE_INV_DT_CLAMP",  .field=&ResolvedAddresses::carriage_inv_dt_clamp,  .offset=0x1A, .bytes="F3 0F 10 40 1C F3 0F 10 15 ? ? ? ? 0F 2F C2 76 05 EB 06 0F 57 C0 0F 28 D0 48 8D B7 50 11 00 00 4C 8D 8F 40 11 00 00"},
            // Anvil SoundEvent post body (SoundEvent* rcx, event ID at [rcx+0x10]); both post entry points reach it.
            {.name="ANVIL_SOUND_EVENT_POST", .field=&ResolvedAddresses::anvil_sound_event_post, .offset=0x00, .bytes="4C 89 4C 24 20 56 57 41 54 41 56 48 83 EC 78 80 3D ? ? ? ? 00 49 8B F9 4D 8B F0 4C 8B E2 48"},
            // State-graph "play sounds" step: call that posts one SoundEvent of its list (next insn steps rbx by 0x30).
            {.name="GRAPH_SOUND_POST_CALL",  .field=&ResolvedAddresses::graph_sound_post_call,  .offset=0x08, .bytes="4C 89 BC 24 40 01 00 00 E8 ? ? ? ? 48 83 C3 30 48 3B DF"},
            // Pad rumble vfunc (slot +0x108): pad rcx, channel edx, strength xmm2, time xmm3.
            {.name="PAD_RUMBLE_REQUEST",     .field=&ResolvedAddresses::pad_rumble_request,     .offset=0x00, .bytes="48 8B C4 89 50 10 53 41 54 41 57 48 81 EC D0 00 00 00 48 8B 1D ? ? ? ? 44 0F 29 40 A8"},
            // XInput pad update: call that rebuilds the motors from the requests / mov rax,[rbx+38h] <- here.
            {.name="PAD_XINPUT_UPDATE",      .field=&ResolvedAddresses::pad_xinput_update,      .offset=0x10, .bytes="40 53 56 57 48 83 EC 30 48 8B D9 E8 ? ? ? ? 48 8B 43 38 48 89 43 18"},
            // XInput pad update, vibration on: mov rcx,[rbx+284h] (motor array) <- here / pack motors 0 and 1.
            {.name="PAD_VIBRATION_ENABLED",  .field=&ResolvedAddresses::pad_vibration_enabled,  .offset=0x00, .bytes="48 8B 8B 84 02 00 00 F3 0F 10 01 F3 0F 59 05 ? ? ? ? F3 48 0F 2C C0 66 89 44 24 50"},
            // XInput pad update: call XInputSetState(userIndex, &vibration) thunk.
            {.name="PAD_XINPUT_SET_STATE",   .field=&ResolvedAddresses::pad_xinput_set_state_call, .offset=0x0B, .bytes="8B 8B 80 02 00 00 48 8D 54 24 50 E8 ? ? ? ? 48 8B CB E8"},
        });
        // clang-format on
    };

    static_assert(ValidGameData<ac::Syndicate>);
    static_assert(HasVmprotect<ac::Syndicate>);
} // namespace games
