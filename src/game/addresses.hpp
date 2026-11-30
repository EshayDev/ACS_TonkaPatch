#pragma once

#include <cstddef>
#include <cstdint>

#include <array>
#include <optional>
#include <string_view>

namespace game {
    inline constexpr std::string_view exe_name = "ACS.exe";

    // ACS.exe is packed with VMProtect; its sections carry this name prefix.
    inline constexpr std::string_view vmp_section_prefix = ".UBX";

    struct Addresses {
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
        std::optional<std::uintptr_t> pad_vibration_enabled;
        std::optional<std::uintptr_t> pad_xinput_set_state_call;
        std::optional<std::uintptr_t> carriage_boost_pressed;
        std::optional<std::uintptr_t> input_action_held;
    };

    struct ScanEntry {
        std::string_view                         name;
        std::optional<std::uintptr_t> Addresses::*field;
        std::ptrdiff_t                           offset {};
        std::string_view                         bytes;
    };

    // clang-format off
    inline constexpr auto scan_entries = std::to_array<ScanEntry>({
        {.name="LANG_SETUP",             .field=&Addresses::lang_setup,             .offset=0x00, .bytes="40 55 53 48 8B EC 48 83 EC 48 45 33 C9 48 89 74 24 40 48 8D 15"},
        {.name="LANG_BF_WRITE",          .field=&Addresses::lang_bf_write,          .offset=0x00, .bytes="89 3D ? ? ? ? 89 1D ? ? ? ? 89 05"},
        {.name="MODE_INSERT",            .field=&Addresses::mode_insert,            .offset=0x00, .bytes="4C 8B DC 49 89 5B ? 57 48 83 EC ? 4C 8B 41 ? 48 8B 41 ? 48 8B DA 48 8B F9 4C 3B C0 0F 82 ? ? ? ? 4D 85 C0 0F 84 ? ? ? ? 48 8B 49 ? 48 3B D1 0F 82 ? ? ? ? 48 8D 04 40"},
        {.name="DS4_TYPE_CLASSIFY",      .field=&Addresses::ds4_type_classify,      .offset=0x00, .bytes="B9 C4 05 00 00 66 3B C1 75 ? C7 83 90 07 00 00 0B 00 00 00"},
        {.name="SPECS_ENUM_MODES",       .field=&Addresses::specs_enumerate_modes,  .offset=0x00, .bytes="48 8B C4 55 48 8D 68 ? 48 81 EC ? ? ? ? 48 89 58 ? 48 89 70 ? 48 89 78 ? 4C 89 60 ? 45 33 E4"},
        {.name="GET_ACTIVE_DEVICE_TYPE", .field=&Addresses::get_active_device_type, .offset=0x00, .bytes="48 8B 41 ? 48 8B 50 ? 8B 8A ? ? ? ? 48 8B 82"},
        {.name="CAMERA_SMOOTHING_JNZ",   .field=&Addresses::camera_smoothing_jnz,   .offset=0x00, .bytes="75 ? 80 7D ? ? 75 ? 48 8B D9"},
        {.name="FPS_SLEEP_BRANCH",       .field=&Addresses::fps_sleep_branch,       .offset=0x0E, .bytes="48 89 43 78 0F 84 ? ? ? ? 48 3B 43 70 73"},
        {.name="FPS_FRAME_TIME",         .field=&Addresses::fps_frame_time,         .offset=0x1C, .bytes="48 03 F8 48 8B 05 ? ? ? ? F3 48 0F 2A C0 48 85 C0 79 08 F3 0F 58 05 ? ? ? ? F3 0F 59 05"},
        {.name="ASPECT_RECOMPUTE",       .field=&Addresses::aspect_recompute,       .offset=0x00, .bytes="48 8B 0D ? ? ? ? 48 8B 01 80 B8 ? ? ? ? ? 74 ? 44 8B C7 8B D6 48 8B CB E8 ? ? ? ? 48 8B 0D"},
        {.name="CAMERA_VP_FOR_TXAA",     .field=&Addresses::camera_vp_for_txaa,     .offset=0x00, .bytes="48 83 EC 68 80 B9 C0 03 00 00 00 75 ? 41 0F 28 00 48 8B C2 0F 29 02"},
        {.name="CAMERA_SET_PROJECTION",  .field=&Addresses::camera_set_projection,  .offset=0x00, .bytes="48 89 5C 24 08 48 89 7C 24 10 55 48 8D 6C 24 E0 48 81 EC 20 01 00 00 0F 28 02 48 8B F9 0F 29 41 60"},
        {.name="MSAA_SETUP_JZ",          .field=&Addresses::msaa_setup_jz,          .offset=0x09, .bytes="8B 86 E8 00 00 00 83 F8 01 74 ? 80 BF EC 04 00 00 00 75 ? 83 F8 02 74"},
        {.name="TXAA_MODE_CALL",         .field=&Addresses::txaa_mode_call,         .offset=0x00, .bytes="E8 ? ? ? ? 4C 8B 03 41 83 B8 40 08 00 00 00 75 ? 83 C0 FC"},
        {.name="MSAA_RESOLVE_STEP",      .field=&Addresses::msaa_resolve_step,      .offset=0x00, .bytes="48 89 74 24 18 4C 89 74 24 20 41 57 48 83 EC 30 48 8B CA 4D 8B F8 48 8B F2 E8 ? ? ? ? 48 8B CE 4C 8B F0 E8 ? ? ? ? 83 78 04 01 74"},
        {.name="HUD_SET_PROJECTION_CALL", .field=&Addresses::hud_set_projection_call, .offset=0x0F, .bytes="E8 ? ? ? ? 49 8D 95 B0 1B 00 00 48 8B CE E8"},
        {.name="HUD_VIEW_PROJ_FIRST",    .field=&Addresses::hud_pass_view_proj_first,  .offset=0x1E, .bytes="0F 29 45 E0 0F 29 4D C0 E8 ? ? ? ? 49 8B 95 D0 04 00 00 48 8B CE 48 81 C2 20 03 00 00 E8"},
        {.name="HUD_VIEW_PROJ_SECOND",   .field=&Addresses::hud_pass_view_proj_second, .offset=0x1E, .bytes="0F 29 4D E0 0F 29 45 D0 E8 ? ? ? ? 49 8B 95 D0 04 00 00 48 8B CE 48 81 C2 20 03 00 00 E8"},
        // SystemConnectionOperation constructor: mov edx,30000 (timeout ms) / mov rcx,r14 <- here / call set_timeout
        {.name="SYSTEM_CONNECTION_TIMEOUT", .field=&Addresses::system_connection_timeout, .offset=0x12, .bytes="49 89 46 40 49 89 76 38 E8 ? ? ? ? BA 30 75 00 00 49 8B CE E8"},
        // Carriage physics velocity: min(1/dt, 70.0) just picked into xmm2 / lea rsi,[rdi+1150h] <- here.
        {.name="CARRIAGE_INV_DT_CLAMP",  .field=&Addresses::carriage_inv_dt_clamp,  .offset=0x1A, .bytes="F3 0F 10 40 1C F3 0F 10 15 ? ? ? ? 0F 2F C2 76 05 EB 06 0F 57 C0 0F 28 D0 48 8D B7 50 11 00 00 4C 8D 8F 40 11 00 00"},
        // Anvil SoundEvent post body (SoundEvent* rcx, event ID at [rcx+0x10]); both post entry points reach it.
        {.name="ANVIL_SOUND_EVENT_POST", .field=&Addresses::anvil_sound_event_post, .offset=0x00, .bytes="4C 89 4C 24 20 56 57 41 54 41 56 48 83 EC 78 80 3D ? ? ? ? 00 49 8B F9 4D 8B F0 4C 8B E2 48"},
        // State-graph "play sounds" step: call that posts one SoundEvent of its list (next insn steps rbx by 0x30).
        {.name="GRAPH_SOUND_POST_CALL",  .field=&Addresses::graph_sound_post_call,  .offset=0x08, .bytes="4C 89 BC 24 40 01 00 00 E8 ? ? ? ? 48 83 C3 30 48 3B DF"},
        // XInput pad update, vibration on: mov rcx,[rbx+284h] (motor array) <- here / pack motors 0 and 1.
        {.name="PAD_VIBRATION_ENABLED",  .field=&Addresses::pad_vibration_enabled,  .offset=0x00, .bytes="48 8B 8B 84 02 00 00 F3 0F 10 01 F3 0F 59 05 ? ? ? ? F3 48 0F 2C C0 66 89 44 24 50"},
        // XInput pad update: call XInputSetState(userIndex, &vibration) thunk.
        {.name="PAD_XINPUT_SET_STATE",   .field=&Addresses::pad_xinput_set_state_call, .offset=0x0B, .bytes="8B 8B 80 02 00 00 48 8D 54 24 50 E8 ? ? ? ? 48 8B CB E8"},
        // Pad "button just pressed" (pad rcx, button edx): prev[+0x18] == 0 && cur[+0x38] != 0.
        // Input "action just pressed" query (1.53 only: anchored on its call to the pad press check, as two
        // sibling queries share the rest). Hook its shared tail: mov r15,[rsp+78h], 0x110 bytes on.
        // Carriage input step: call "action just pressed"(input rbp, 137 = boost) / mov r8,r15 <- here / ... / mov [r14+11h],al.
        {.name="CARRIAGE_BOOST_PRESSED", .field=&Addresses::carriage_boost_pressed, .offset=0x11, .bytes="BA 89 00 00 00 48 8B CD 41 88 46 10 E8 ? ? ? ? 4D 8B C7 48 8B D5 49 8B CE 41 88 46 11"},
        // Input "action held" query (input rcx, action edx, min hold seconds xmm2, check context r9b, record prompt [rsp+28h]).
        {.name="INPUT_ACTION_HELD",      .field=&Addresses::input_action_held,      .offset=0x00, .bytes="40 57 41 56 48 83 EC 58 0F 29 74 24 30 8B FA 4C 8B F1 0F 28 F2 85 D2 0F 84"},
    });
    // clang-format on
} // namespace game
