#pragma once

#include <cstddef>
#include <cstdint>

#include <optional>
#include <vector>

#include "game/addresses.hpp"

// Shared pieces of the ACS Fixes ports (Running Quickshot, Assassination
// Priority, Eagle Vision While Sprinting): the player character's animation
// graph, the game's callback descriptor tables, and the player's input.
//
// Character layout (1.53):
//   Human object  +0x000  vtable (game::character::human_vtable())
//                 +0x4A8  callback cache lock, +0x4AC cache array, +0x4B6 its size
//                 +0x6E0  entity; entity+0xC0 & 7 = role (1 = player, 2 = NPC)
//                 +0x6E8  animation holder; holder+0xE0 = graph
//   Graph         +0x380  variable values
//                 +0x440  dirty bits, +0x4AC/+0x4B0 dirty index range
//                 +0x4D8  descriptor; desc+0xD0 = variable -> value offset, desc+0xDA = count
namespace game::character {
    inline constexpr std::uintptr_t k_human_entity      = 0x6E0;
    inline constexpr std::uintptr_t k_human_anim_holder = 0x6E8;
    inline constexpr std::uintptr_t k_entity_role       = 0xC0;
    inline constexpr std::uint32_t  k_role_player       = 1;
    inline constexpr std::uint32_t  k_role_npc          = 2;

    // Graph variables used by the ports, with the value offsets the 1.53 graph
    // gives them. graph_of() checks the descriptor still maps them this way.
    inline constexpr std::uint32_t k_var_running    = 362; // byte, 0x5F9
    inline constexpr std::uint32_t k_var_ground     = 324; // int, 0x584 (5 = normal ground)
    inline constexpr std::uint32_t k_var_reflexshot = 601; // byte, 0x9A4
    inline constexpr std::uint32_t k_var_sneak      = 656; // byte, 0xA60
    inline constexpr std::uintptr_t k_off_running    = 0x5F9;
    inline constexpr std::uintptr_t k_off_ground     = 0x584;
    inline constexpr std::uintptr_t k_off_reflexshot = 0x9A4;
    inline constexpr std::uintptr_t k_off_sneak      = 0xA60;

    struct Graph {
        std::uint8_t *graph  = nullptr;
        std::uint8_t *values = nullptr;
    };

    // Target of a RIP-relative instruction (`lea reg,[rip+disp]` is 7 bytes, disp at +3).
    auto rip_target(std::uintptr_t insn, std::size_t disp_offset = 3, std::size_t length = 7)
        -> std::uintptr_t;

    // Resolves the Human vtable and the entity -> Human lookup. Call from install().
    auto resolve(const Addresses &addrs) -> bool;
    auto human_vtable() -> std::uintptr_t;
    // Entity -> its Human object (the game's own lookup), or 0.
    auto human_of(std::uintptr_t entity) -> std::uintptr_t;

    // Role of a Human object's entity, or 0 if it is not a Human.
    auto role(std::uintptr_t human) -> std::uint32_t;
    // The Human's animation graph, checked against the variable layout above.
    auto graph_of(std::uintptr_t human) -> std::optional<Graph>;
    // Sets the dirty bit for a variable just written, the way the game does.
    void mark_dirty(const Graph &g, std::uint32_t var);

    // Callback descriptors in the image's .data: { u32 hash, u32 index, u32 nested, u32, fn* }.
    // `nested` < 0 matches any.
    auto find_descriptors(std::uint32_t hash, std::uint32_t index, int nested, std::uintptr_t fn)
        -> std::vector<std::uintptr_t>;
    // Swaps the function of each descriptor from `from` to `to`; all or none.
    auto swap_descriptors(const std::vector<std::uintptr_t> &descs, std::uintptr_t from, std::uintptr_t to)
        -> bool;
    // Characters cache the callbacks of each index; drop the caches for `index`
    // so they pick up swapped descriptors. Returns how many were dropped.
    auto invalidate_callback_caches(std::uint32_t index, bool players_only) -> unsigned;

    // Key bound to a game control in AC.ini [KeyboardMouse DefaultBindings]
    // ControlType_<n> (DirectInput scan code, 256+ for mouse buttons), as a VK.
    auto bound_key(int control, int default_code) -> int;
    auto game_window_active() -> bool;
    auto key_down(int vk) -> bool;

    // First connected XInput pad, polled at most every few ms.
    struct Pad {
        std::uint16_t buttons       = 0;
        std::uint8_t  right_trigger = 0;
    };
    auto pad() -> Pad;
} // namespace game::character
