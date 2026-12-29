#include "game/character.hpp"

#include <cstdint>
#include <cstring>

#include <algorithm>
#include <atomic>
#include <optional>
#include <vector>

#include <Windows.h>

#include <ShlObj.h>
#include <Xinput.h>

#include "win32/pe.hpp"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wlanguage-extension-token"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

namespace game::character {
    namespace {
        std::uintptr_t g_human_vtable = 0;
        using HumanOfFn               = std::uintptr_t (*)(std::uintptr_t entity);
        HumanOfFn g_human_of          = nullptr;

        template<typename T>
        auto at(std::uintptr_t p) -> T {
            T v;
            std::memcpy(&v, reinterpret_cast<const void *>(p), sizeof(T));
            return v;
        }

        // Human object fields.
        constexpr std::uintptr_t k_cache_lock  = 0x4A8;
        constexpr std::uintptr_t k_cache_array = 0x4AC;
        constexpr std::uintptr_t k_cache_size  = 0x4B6;
        constexpr std::uintptr_t k_human_size  = 0x700;
        // Graph fields.
        constexpr std::uintptr_t k_graph_values    = 0x380;
        constexpr std::uintptr_t k_graph_dirty     = 0x440;
        constexpr std::uintptr_t k_graph_dirty_min = 0x4AC;
        constexpr std::uintptr_t k_graph_dirty_max = 0x4B0;
        constexpr std::uintptr_t k_graph_desc      = 0x4D8;
        constexpr std::uintptr_t k_desc_offsets    = 0xD0;
        constexpr std::uintptr_t k_desc_count      = 0xDA;
        constexpr std::uintptr_t k_holder_graph    = 0xE0;

        auto graph_of_impl(std::uintptr_t human, Graph &out) -> bool {
            __try {
                if (human == 0 || at<std::uintptr_t>(human) != g_human_vtable) {
                    return false;
                }
                const auto holder = at<std::uintptr_t>(human + k_human_anim_holder);
                if (holder == 0) {
                    return false;
                }
                const auto graph = at<std::uintptr_t>(holder + k_holder_graph);
                if (graph == 0) {
                    return false;
                }
                const auto desc = at<std::uintptr_t>(graph + k_graph_desc);
                if (desc == 0 || at<std::uint16_t>(desc + k_desc_count) <= k_var_sneak) {
                    return false;
                }
                const auto offs = at<std::uintptr_t>(desc + k_desc_offsets);
                if (offs == 0) {
                    return false;
                }
                const auto off = [&](std::uint32_t var) { return at<std::uint32_t>(offs + var * 4); };
                if (off(k_var_running) != k_off_running || off(k_var_ground) != k_off_ground ||
                    off(k_var_reflexshot) != k_off_reflexshot || off(k_var_sneak) != k_off_sneak) {
                    return false;
                }
                const auto values = at<std::uintptr_t>(graph + k_graph_values);
                if (values == 0) {
                    return false;
                }
                out.graph  = reinterpret_cast<std::uint8_t *>(graph);
                out.values = reinterpret_cast<std::uint8_t *>(values);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        auto human_of_impl(std::uintptr_t entity) -> std::uintptr_t {
            __try {
                return entity != 0 && g_human_of != nullptr ? g_human_of(entity) : 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return 0;
            }
        }

        auto role_impl(std::uintptr_t human) -> std::uint32_t {
            __try {
                if (human == 0 || at<std::uintptr_t>(human) != g_human_vtable) {
                    return 0;
                }
                const auto entity = at<std::uintptr_t>(human + k_human_entity);
                return entity != 0 ? (at<std::uint32_t>(entity + k_entity_role) & 7U) : 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return 0;
            }
        }

        auto scan_descriptors(std::uintptr_t begin, std::uintptr_t end, std::uint32_t hash, std::uint32_t index,
                              int nested, std::uintptr_t fn, std::uintptr_t *hits, std::size_t max_hits)
            -> std::size_t {
            std::size_t n = 0;
            __try {
                for (std::uintptr_t p = begin; p + 24 <= end && n < max_hits; p += 8) {
                    if (at<std::uint32_t>(p) != hash || at<std::uint32_t>(p + 4) != index) {
                        continue;
                    }
                    if (nested >= 0 && at<std::uint32_t>(p + 8) != static_cast<std::uint32_t>(nested)) {
                        continue;
                    }
                    if (at<std::uintptr_t>(p + 16) == fn) {
                        hits[n++] = p;
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            return n;
        }

        auto drop_cache(std::uintptr_t p, std::uint32_t index, bool players_only) -> bool {
            __try {
                if (at<std::uintptr_t>(p) != g_human_vtable) {
                    return false;
                }
                const auto entity = at<std::uintptr_t>(p + k_human_entity);
                if (entity == 0) {
                    return false;
                }
                const auto r = at<std::uint32_t>(entity + k_entity_role) & 7U;
                if (r != k_role_player && (players_only || r != k_role_npc)) {
                    return false;
                }
                auto *lock = reinterpret_cast<volatile LONG *>(p + k_cache_lock);
                if (InterlockedCompareExchange(lock, 0x100000, 0) != 0) {
                    return false;
                }
                bool dropped = false;
                __try {
                    const unsigned n     = at<std::uint16_t>(p + k_cache_size);
                    const auto     array = at<std::uintptr_t>(p + k_cache_array);
                    if (n > index && n < 1600 && array != 0) {
                        const auto bag = at<std::uintptr_t>(array + index * 8);
                        if (bag != 0) {
                            InterlockedExchange(reinterpret_cast<volatile LONG *>(bag), -1);
                            dropped = true;
                        }
                    }
                } __finally {
                    InterlockedExchange(lock, 0);
                }
                return dropped;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        auto scan_humans(std::uintptr_t begin, std::uintptr_t end, std::uint32_t index, bool players_only)
            -> unsigned {
            unsigned count = 0;
            for (std::uintptr_t p = (begin + 63) & ~std::uintptr_t {63}; p + k_human_size <= end; p += 64) {
                bool hit = false;
                __try {
                    hit = at<std::uintptr_t>(p) == g_human_vtable;
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    return count;
                }
                if (hit && drop_cache(p, index, players_only)) {
                    ++count;
                }
            }
            return count;
        }

        auto scan_to_vk(int code) -> int {
            switch (code) {
            case 256: return VK_LBUTTON;
            case 257: return VK_RBUTTON;
            case 258: return VK_MBUTTON;
            case 259: return VK_XBUTTON1;
            case 260: return VK_XBUTTON2;
            default: break;
            }
            if (code <= 0 || code > 0xFF) {
                return 0;
            }
            UINT scan = static_cast<UINT>(code) & 0x7FU;
            if ((code & 0x80) != 0) {
                scan |= 0xE000U; // DirectInput codes >= 0x80 are extended keys
            }
            return static_cast<int>(MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX));
        }

        // XInput, loaded on first use.
        using XInputGetStateFn = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
        std::atomic<XInputGetStateFn> g_get_state {nullptr};
        std::atomic<bool>             g_xinput_tried {false};
        SRWLOCK                       g_pad_lock = SRWLOCK_INIT;
        std::atomic<std::uint32_t>    g_pad_packed {0};
        std::atomic<ULONGLONG>        g_pad_polled {0};
        ULONGLONG                     g_pad_probed  = 0;
        int                           g_pad_index   = -1;

        auto xinput() -> XInputGetStateFn {
            if (!g_xinput_tried.exchange(true)) {
                for (const auto *dll : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
                    if (HMODULE m = LoadLibraryW(dll); m != nullptr) {
                        g_get_state.store(reinterpret_cast<XInputGetStateFn>(
                            reinterpret_cast<void *>(GetProcAddress(m, "XInputGetState"))));
                        break;
                    }
                }
            }
            return g_get_state.load();
        }
    } // namespace

    auto rip_target(std::uintptr_t insn, std::size_t disp_offset, std::size_t length) -> std::uintptr_t {
        std::int32_t disp = 0;
        std::memcpy(&disp, reinterpret_cast<const void *>(insn + disp_offset), sizeof(disp));
        return insn + length + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(disp));
    }

    auto resolve(const Addresses &addrs) -> bool {
        if (!addrs.human_vtable_lea || !addrs.human_of) {
            return false;
        }
        g_human_vtable = rip_target(*addrs.human_vtable_lea);
        g_human_of     = reinterpret_cast<HumanOfFn>(*addrs.human_of);
        return true;
    }

    auto human_vtable() -> std::uintptr_t { return g_human_vtable; }

    auto human_of(std::uintptr_t entity) -> std::uintptr_t { return human_of_impl(entity); }

    auto role(std::uintptr_t human) -> std::uint32_t { return role_impl(human); }

    auto graph_of(std::uintptr_t human) -> std::optional<Graph> {
        Graph g;
        if (!graph_of_impl(human, g)) {
            return std::nullopt;
        }
        return g;
    }

    void mark_dirty(const Graph &g, std::uint32_t var) {
        auto *dirty = at<std::uint8_t *>(reinterpret_cast<std::uintptr_t>(g.graph) + k_graph_dirty);
        if (dirty == nullptr) {
            return;
        }
        dirty[var >> 3] |= static_cast<std::uint8_t>(1U << (var & 7U));
        auto *mn = reinterpret_cast<std::uint32_t *>(g.graph + k_graph_dirty_min);
        auto *mx = reinterpret_cast<std::uint32_t *>(g.graph + k_graph_dirty_max);
        if (*mn > var) {
            *mn = var;
        }
        if (*mx < var) {
            *mx = var;
        }
    }

    auto find_descriptors(std::uint32_t hash, std::uint32_t index, int nested, std::uintptr_t fn)
        -> std::vector<std::uintptr_t> {
        std::vector<std::uintptr_t> out;
        const auto                  data = win32::find_section(nullptr, ".data");
        if (!data) {
            return out;
        }
        constexpr std::size_t       k_max = 4096;
        std::vector<std::uintptr_t> hits(k_max);
        // Scan page runs that are committed and readable, so one bad page does not end the scan.
        std::uintptr_t           addr = data->base;
        MEMORY_BASIC_INFORMATION mbi;
        while (addr < data->end() && VirtualQuery(reinterpret_cast<const void *>(addr), &mbi, sizeof(mbi)) != 0) {
            const auto region_end = std::min(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize,
                                             data->end());
            if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_READONLY)) != 0) {
                const auto n = scan_descriptors(addr, region_end, hash, index, nested, fn, hits.data(), k_max);
                out.insert(out.end(), hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(n));
            }
            addr = region_end;
        }
        return out;
    }

    auto swap_descriptors(const std::vector<std::uintptr_t> &descs, std::uintptr_t from, std::uintptr_t to)
        -> bool {
        std::size_t done = 0;
        for (const auto d : descs) {
            auto *slot = reinterpret_cast<PVOID volatile *>(d + 16);
            if (InterlockedCompareExchangePointer(slot, reinterpret_cast<PVOID>(to), reinterpret_cast<PVOID>(from)) !=
                reinterpret_cast<PVOID>(from)) {
                break;
            }
            ++done;
        }
        if (done == descs.size()) {
            return true;
        }
        for (std::size_t i = 0; i < done; ++i) {
            InterlockedCompareExchangePointer(reinterpret_cast<PVOID volatile *>(descs[i] + 16),
                                              reinterpret_cast<PVOID>(from),
                                              reinterpret_cast<PVOID>(to));
        }
        return false;
    }

    auto invalidate_callback_caches(std::uint32_t index, bool players_only) -> unsigned {
        unsigned                 count = 0;
        std::uintptr_t           addr  = 0x10000;
        MEMORY_BASIC_INFORMATION mbi;
        while (VirtualQuery(reinterpret_cast<const void *>(addr), &mbi, sizeof(mbi)) != 0) {
            const auto end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
            if (end <= addr) {
                break;
            }
            if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && mbi.Protect == PAGE_READWRITE) {
                count += scan_humans(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress), end, index, players_only);
            }
            addr = end;
        }
        return count;
    }

    auto bound_key(int control, int default_code) -> int {
        int   code      = default_code;
        PWSTR documents = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
            wchar_t path[MAX_PATH * 4];
            wchar_t key[32];
            if (swprintf_s(path, L"%s\\Assassin's Creed Syndicate\\AC.ini", documents) > 0 &&
                swprintf_s(key, L"ControlType_%d", control) > 0) {
                code = static_cast<int>(
                    GetPrivateProfileIntW(L"KeyboardMouse DefaultBindings", key, default_code, path));
            }
            CoTaskMemFree(documents);
        }
        const int vk = scan_to_vk(code);
        return vk != 0 ? vk : scan_to_vk(default_code);
    }

    auto game_window_active() -> bool {
        HWND  w   = GetForegroundWindow();
        DWORD pid = 0;
        if (w == nullptr) {
            return false;
        }
        GetWindowThreadProcessId(w, &pid);
        return pid == GetCurrentProcessId();
    }

    auto key_down(int vk) -> bool { return vk != 0 && (GetAsyncKeyState(vk) & 0x8000) != 0; }

    // XInputGetState on an empty slot is slow, so empty slots are probed every
    // 2 s and the connected pad is read at most every 4 ms; callers in between
    // get the last reading.
    auto pad() -> Pad {
        const auto now = GetTickCount64();
        if (now - g_pad_polled.load(std::memory_order_relaxed) >= 4 && TryAcquireSRWLockExclusive(&g_pad_lock)) {
            if (const auto get = xinput(); get != nullptr) {
                XINPUT_STATE st {};
                bool         ok = g_pad_index >= 0 && get(static_cast<DWORD>(g_pad_index), &st) == ERROR_SUCCESS;
                if (!ok && now - g_pad_probed >= 2000) {
                    g_pad_probed = now;
                    g_pad_index  = -1;
                    for (DWORD i = 0; i < XUSER_MAX_COUNT && !ok; ++i) {
                        if (get(i, &st) == ERROR_SUCCESS) {
                            g_pad_index = static_cast<int>(i);
                            ok          = true;
                        }
                    }
                }
                g_pad_packed.store(ok ? (static_cast<std::uint32_t>(st.Gamepad.wButtons) |
                                         (static_cast<std::uint32_t>(st.Gamepad.bRightTrigger) << 16))
                                      : 0);
            }
            g_pad_polled.store(now, std::memory_order_relaxed);
            ReleaseSRWLockExclusive(&g_pad_lock);
        }
        const auto packed = g_pad_packed.load();
        return {.buttons       = static_cast<std::uint16_t>(packed & 0xFFFFU),
                .right_trigger = static_cast<std::uint8_t>(packed >> 16)};
    }
} // namespace game::character

#pragma clang diagnostic pop
