// Smooth cloth physics, forced in memory.
//
// The game has a native option, [Options] FlexibleMotionSimulationFPS in
// Documents\Assassin's Creed Syndicate\AC.ini, that runs cloth simulation at the
// render frame rate instead of a fixed low rate. ACSFixes turned it on by
// rewriting AC.ini. Here the file is never opened or changed: the profile-API
// reads of that one key are answered with 1 while the game runs, and every other
// read goes through untouched.
//
// Both the kernel32 and the kernelbase exports are hooked when they are distinct,
// because which one a call lands on depends on how the game resolved it. Answering
// the same read twice is harmless.

#include <array>
#include <cstddef>
#include <type_traits>
#include <utility>
#include <string_view>

#include <Windows.h>

#include <safetyhook/inline_hook.hpp>

#include "api_hook.hpp"
#include "games/ac/syndicate/early/early.hpp"

namespace games::ac::syndicate::early {
    namespace {
        constexpr std::wstring_view k_key_w  = L"FlexibleMotionSimulationFPS";
        constexpr std::string_view  k_key_a  = "FlexibleMotionSimulationFPS";
        constexpr std::wstring_view k_file_w = L"AC.ini";
        constexpr std::string_view  k_file_a = "AC.ini";

        enum Api : std::size_t { StringW, StringA, IntW, IntA, ApiCount };
        constexpr std::array<const char *, ApiCount> k_names = {
            "GetPrivateProfileStringW",
            "GetPrivateProfileStringA",
            "GetPrivateProfileIntW",
            "GetPrivateProfileIntA",
        };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        ClothState g_state;
        // [api][0] = kernelbase export, [api][1] = kernel32 export.
        std::array<std::array<safetyhook::InlineHook, 2>, ApiCount> g_hooks;
#pragma clang diagnostic pop

        // The innermost hook is the one whose trampoline reaches the real code.
        // When both exports are hooked, the kernel32 stub jumps into the hooked
        // kernelbase body, so either trampoline is valid to call.
        auto original(Api api) -> safetyhook::InlineHook & {
            return g_hooks[api][0] ? g_hooks[api][0] : g_hooks[api][1];
        }

        template<typename Char>
        auto lower(Char c) -> Char {
            return (c >= 'A' && c <= 'Z') ? static_cast<Char>(c - 'A' + 'a') : c;
        }

        template<typename Char>
        auto iequal(std::basic_string_view<Char> a, std::basic_string_view<Char> b) -> bool {
            if (a.size() != b.size()) {
                return false;
            }
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (lower(a[i]) != lower(b[i])) {
                    return false;
                }
            }
            return true;
        }

        template<typename Char>
        auto is_ac_ini(const Char *file, std::basic_string_view<Char> want) -> bool {
            if (file == nullptr) {
                return false;
            }
            std::basic_string_view<Char> path(file);
            for (std::size_t i = path.size(); i > 0; --i) {
                if (path[i - 1] == Char('\\') || path[i - 1] == Char('/')) {
                    path.remove_prefix(i);
                    break;
                }
            }
            return iequal(path, want);
        }

        template<typename Char>
        auto matches(const Char                  *key,
                     const Char                  *file,
                     std::basic_string_view<Char> want_key,
                     std::basic_string_view<Char> want_file) -> bool {
            if (!is_ac_ini(file, want_file)) {
                return false;
            }
            g_state.ini_reads.fetch_add(1, std::memory_order_relaxed);
            if (key == nullptr || !iequal(std::basic_string_view<Char>(key), want_key)) {
                return false;
            }
            g_state.overrides.fetch_add(1, std::memory_order_relaxed);
            return true;
        }

        auto WINAPI hk_string_w(LPCWSTR app, LPCWSTR key, LPCWSTR def, LPWSTR out, DWORD size, LPCWSTR file)
            -> DWORD {
            if (out != nullptr && size >= 2 && matches(key, file, k_key_w, k_file_w)) {
                out[0] = L'1';
                out[1] = L'\0';
                return 1;
            }
            return original(StringW).call<DWORD>(app, key, def, out, size, file);
        }

        auto WINAPI hk_string_a(LPCSTR app, LPCSTR key, LPCSTR def, LPSTR out, DWORD size, LPCSTR file)
            -> DWORD {
            if (out != nullptr && size >= 2 && matches(key, file, k_key_a, k_file_a)) {
                out[0] = '1';
                out[1] = '\0';
                return 1;
            }
            return original(StringA).call<DWORD>(app, key, def, out, size, file);
        }

        auto WINAPI hk_int_w(LPCWSTR app, LPCWSTR key, INT def, LPCWSTR file) -> UINT {
            if (matches(key, file, k_key_w, k_file_w)) {
                return 1;
            }
            return original(IntW).call<UINT>(app, key, def, file);
        }

        auto WINAPI hk_int_a(LPCSTR app, LPCSTR key, INT def, LPCSTR file) -> UINT {
            if (matches(key, file, k_key_a, k_file_a)) {
                return 1;
            }
            return original(IntA).call<UINT>(app, key, def, file);
        }

        constexpr std::array<void *(*)(), ApiCount> k_detours = {
            [] -> void * { return reinterpret_cast<void *>(&hk_string_w); },
            [] -> void * { return reinterpret_cast<void *>(&hk_string_a); },
            [] -> void * { return reinterpret_cast<void *>(&hk_int_w); },
            [] -> void * { return reinterpret_cast<void *>(&hk_int_a); },
        };

        auto export_of(const wchar_t *module, const char *name) -> void * {
            auto *h = GetModuleHandleW(module);
            return h != nullptr ? reinterpret_cast<void *>(GetProcAddress(h, name)) : nullptr;
        }

        auto arm_at(safetyhook::InlineHook &slot, void *target, void *detour) -> bool {
            if (target == nullptr) {
                return false;
            }
            auto result =
                safetyhook::InlineHook::create(target, detour, safetyhook::InlineHook::StartDisabled);
            if (!result) {
                return false;
            }
            slot = std::move(*result);
            if (!slot.enable()) {
                slot.reset();
                return false;
            }
            return true;
        }
    } // namespace

    auto cloth_state() -> ClothState & {
        return g_state;
    }

    void install_cloth_override() {
        g_state.configured = true;
        for (std::size_t i = 0; i < ApiCount; ++i) {
            auto *kb  = export_of(L"kernelbase.dll", k_names[i]);
            auto *k32 = export_of(L"kernel32.dll", k_names[i]);
            if (arm_at(g_hooks[i][0], kb, k_detours[i]())) {
                ++g_state.hooks_ok;
            }
            if (k32 != kb && arm_at(g_hooks[i][1], k32, k_detours[i]())) {
                ++g_state.hooks_ok;
            }
        }
        g_state.armed = g_state.hooks_ok > 0;
    }
} // namespace games::ac::syndicate::early
