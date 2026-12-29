// Edits to forge data, applied to the file bytes as ReadFile returns them.
//
// Several mods change values stored in the .forge archives. Instead of
// repacking the archives, each change here is a list of sites: a range of a
// vanilla ACS 1.53 forge file, its original bytes and the bytes to put there.
// A site has the same length as what it replaces, so offsets, the forge index
// and the chunk tables stay as they are. The game ignores the chunk checksums.
// Nothing on disk changes.
//
// Most of this data is read long before the pattern-based hooks install (the
// bootstrap settings load during the VMProtect unpack), so the file APIs are
// hooked straight from DllMain.
//
// Patch sets:
//  - AegisLook: in the LZO stream the Aegis tag and the 22 bytes after it are
//    one copy of an earlier record with the same tag (Jacob's Outdoorsman). The
//    Simply Evie tag, followed by the same 22 bytes, also sits earlier in that
//    block, so pointing the copy there makes the change at the same compressed
//    size: two bytes, the distance of one M3 instruction.
//  - QuickLoot: RequiredLootTime in "GamePlay Settings", from Syndicate
//    Gameplay Tweaks by JohnnyBlade. It sits inside LZO copies, so the site is
//    a whole chunk re-encoded with the new value at its original compressed
//    size (re/ACS/new_mods_re/gen_forge_patch.py makes it).
//  - NoChameleonInvisibility: from Chameleon Ability Fix by Tsukina. The mod
//    deletes FX_ACVI_Chameleon from Evie's data (DataPC_14_dlc.forge), leaving
//    Playable_FXPack.ChameleonSkillFX pointing nowhere; here that reference is
//    made null instead, a 10-byte change re-encoded the same way.
//  - NoTopHats, NoCapes: from No Top Hats and No Capes by Welo, as two
//    toggles. The mod deletes the hat and cape properties from Jacob's and
//    Evie's outfit build tables (and Evie's Cloak table from her builder).
//    Deleting shifts the data, so each deleted property is overwritten with a
//    copy of another property of its row, which leaves that column unset the
//    same way. Evie's Cloak rows are rebuilt as the no-cloak row.
//  - NoKukri: the same for the kukri scabbard on both twins' outfits, in
//    place of the mod that swaps the scabbard mesh for an empty one.
//  - HideLaunchers: in place of Hide the Grappling Hook and Dart Launcher by
//    xmooniee, which moves the gadget meshes out of sight. Jacob's gadget rows
//    get a null mesh; Evie's (a Handle, with no null of the same size) get a
//    tag nothing asks for, so her table stays on its empty default row.
// One LZO chunk can hold edits of several sets (Jacob's outfit table has hats,
// capes and the kukri), so a site carries a variant for every combination.

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include <Windows.h>

#include <safetyhook/inline_hook.hpp>

#include "early/early.hpp"

namespace early {
    namespace {
        // Distinct forge files a site may be in.
        constexpr std::array<std::wstring_view, 3> k_files = {L"DataPC.forge", L"DataPC_14_dlc.forge",
                                                              L"DataPC_11_dlc.forge"};

        constexpr auto file_index(std::wstring_view f) -> std::size_t {
            for (std::size_t i = 0; i < k_files.size(); ++i) {
                if (k_files[i] == f) {
                    return i;
                }
            }
            return k_files.size();
        }

        constexpr auto bit(ForgePatch p) -> std::uint32_t {
            return 1U << static_cast<unsigned>(p);
        }
        static_assert(static_cast<unsigned>(ForgePatch::Count) <= 32);

        // The bytes for one combination of the patch sets that edit a site.
        struct SiteVariant {
            std::uint32_t       mask;
            const std::uint8_t *bytes;
        };

        // A range of a vanilla forge file and its replacements. Several sets may
        // edit the same LZO chunk, so a site has one variant for every
        // combination of `sets` (the generator emits them all).
        struct ForgeSite {
            std::size_t                  file; // index into k_files
            std::uint64_t                offset;
            const std::uint8_t          *old_bytes;
            std::size_t                  size;
            std::uint32_t                sets;
            std::span<const SiteVariant> variants;
        };

#include "early/generated/forge_patches.inc"

        // ACS 1.53 DataPC.forge. The copy instruction "38 1D 64" (M3, length 26,
        // distance 6408) sits at offset 0x1ACF1C0; its distance becomes 4348.
        constexpr auto k_aegis_old = std::to_array<std::uint8_t>(
            {0x09, 0x2E, 0x25, 0x07, 0x70, 0x39, 0x24, 0x07, 0x38, 0x1D, 0x64, 0xE6, 0xC4, 0x10, 0x79, 0x15});
        constexpr auto k_aegis_new = std::to_array<std::uint8_t>(
            {0x09, 0x2E, 0x25, 0x07, 0x70, 0x39, 0x24, 0x07, 0x38, 0xED, 0x43, 0xE6, 0xC4, 0x10, 0x79, 0x15});
        static_assert((((k_aegis_new[9] | (k_aegis_new[10] << 8)) >> 2) + 1) == 4348);
        static_assert((((k_aegis_old[9] | (k_aegis_old[10] << 8)) >> 2) + 1) == 6408);
        static_assert((k_aegis_new[9] & 3) == (k_aegis_old[9] & 3)); // literal-count bits kept
        constexpr SiteVariant k_aegis_variants[] = {{bit(ForgePatch::AegisLook), k_aegis_new.data()}};
        constexpr ForgeSite   k_hand_sites[]     = {
            {file_index(L"DataPC.forge"), 0x1ACF1B8, k_aegis_old.data(), k_aegis_old.size(),
             bit(ForgePatch::AegisLook), k_aegis_variants},
        };

        constexpr std::array<std::span<const ForgeSite>, 2> k_site_lists = {k_hand_sites, k_generated_sites};

        static_assert([] {
            for (const auto list : k_site_lists) {
                for (const auto &site : list) {
                    if (site.file >= k_files.size()) {
                        return false;
                    }
                    // one variant per non-empty subset of the site's sets
                    if (site.variants.size() != (1U << std::popcount(site.sets)) - 1) {
                        return false;
                    }
                }
            }
            return true;
        }(), "every site must be in a listed forge and have all its variants");

        enum Api : std::size_t { Read, Create2, CreateW, ApiCount };
        constexpr std::array<const char *, ApiCount> k_names = {"ReadFile", "CreateFile2", "CreateFileW"};

        constexpr std::size_t k_max_handles = 16;

        struct Tracked {
            std::atomic<HANDLE>      handle {nullptr};
            std::atomic<std::size_t> file {0};
        };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        ForgePatchHooks                                                g_hooks_state;
        std::array<ForgePatchState, static_cast<std::size_t>(ForgePatch::Count)> g_states;
        // [api][0] = kernelbase export, [api][1] = kernel32 export.
        std::array<std::array<safetyhook::InlineHook, 2>, ApiCount> g_hooks;
        // Forge handles. Stale entries after a close are harmless: a reused
        // handle value only costs a position query, and the bytes are checked.
        std::array<Tracked, k_max_handles> g_handles {};
        std::atomic<std::size_t>           g_next_slot {0};
        // Per file: the byte range covering every enabled site, for a quick reject.
        std::array<std::uint64_t, k_files.size()> g_lo {};
        std::array<std::uint64_t, k_files.size()> g_hi {};
        std::atomic<bool>                         g_any {false};
        std::uint32_t                             g_enabled = 0; // set before the hooks arm
#pragma clang diagnostic pop

        auto original(Api api) -> safetyhook::InlineHook & {
            return g_hooks[api][0] ? g_hooks[api][0] : g_hooks[api][1];
        }

        auto lower(wchar_t c) -> wchar_t {
            return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c;
        }

        auto path_is(std::wstring_view p, std::wstring_view file) -> bool {
            if (p.size() < file.size()) {
                return false;
            }
            if (p.size() > file.size()) {
                const auto sep = p[p.size() - file.size() - 1];
                if (sep != L'\\' && sep != L'/') {
                    return false;
                }
            }
            p.remove_prefix(p.size() - file.size());
            for (std::size_t i = 0; i < p.size(); ++i) {
                if (lower(p[i]) != lower(file[i])) {
                    return false;
                }
            }
            return true;
        }

        void remember(HANDLE h, LPCWSTR path) {
            if (h == INVALID_HANDLE_VALUE || h == nullptr || path == nullptr) {
                return;
            }
            const std::wstring_view p(path);
            for (std::size_t f = 0; f < k_files.size(); ++f) {
                if (g_hi[f] == 0 || !path_is(p, k_files[f])) {
                    continue;
                }
                auto &slot = g_handles[g_next_slot.fetch_add(1, std::memory_order_relaxed) % k_max_handles];
                slot.handle.store(nullptr, std::memory_order_release);
                slot.file.store(f, std::memory_order_relaxed);
                slot.handle.store(h, std::memory_order_release);
                g_hooks_state.forge_opens.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }

        // Index into k_files, or k_files.size() for a handle that is not tracked.
        auto file_of(HANDLE h) -> std::size_t {
            for (const auto &slot : g_handles) {
                if (slot.handle.load(std::memory_order_acquire) == h) {
                    return slot.file.load(std::memory_order_relaxed);
                }
            }
            return k_files.size();
        }

        // `buf` holds `len` bytes of file `f` from offset `start`. A read may
        // cover only part of a site; each part is checked and patched on its own.
        void patch(std::size_t f, void *buf, std::uint64_t start, std::uint64_t len) {
            const std::uint64_t end = start + len;
            // Adds one to the counter `field` of every set in `mask`.
            const auto count = [](std::uint32_t mask, std::atomic<std::uint32_t> ForgePatchState::*field) {
                for (std::size_t s = 0; s < g_states.size(); ++s) {
                    if ((mask & (1U << s)) != 0) {
                        (g_states[s].*field).fetch_add(1, std::memory_order_relaxed);
                    }
                }
            };
            for (const auto list : k_site_lists) {
                for (const auto &site : list) {
                    const std::uint32_t mask = site.sets & g_enabled;
                    if (site.file != f || mask == 0) {
                        continue;
                    }
                    const std::uint64_t lo = site.offset > start ? site.offset : start;
                    const std::uint64_t hi = site.offset + site.size < end ? site.offset + site.size : end;
                    if (lo >= hi) {
                        continue;
                    }
                    const SiteVariant *variant = nullptr;
                    for (const auto &v : site.variants) {
                        if (v.mask == mask) {
                            variant = &v;
                            break;
                        }
                    }
                    if (variant == nullptr) {
                        continue; // cannot happen: the static_assert checks every subset is there
                    }
                    count(mask, &ForgePatchState::covering_reads);
                    auto *const       dst = static_cast<std::uint8_t *>(buf) + (lo - start);
                    const std::size_t at  = static_cast<std::size_t>(lo - site.offset);
                    const std::size_t n   = static_cast<std::size_t>(hi - lo);
                    if (std::memcmp(dst, site.old_bytes + at, n) != 0) {
                        count(mask, &ForgePatchState::mismatched);
                        continue;
                    }
                    std::memcpy(dst, variant->bytes + at, n);
                    count(mask, &ForgePatchState::patched);
                }
            }
        }

        auto WINAPI hk_read(HANDLE h, LPVOID buf, DWORD len, LPDWORD read, LPOVERLAPPED ov) -> BOOL {
            auto &orig = original(Read);
            if (buf == nullptr || len == 0 || !g_any.load(std::memory_order_relaxed)) {
                return orig.call<BOOL>(h, buf, len, read, ov);
            }
            const std::size_t f = file_of(h);
            if (f == k_files.size()) {
                return orig.call<BOOL>(h, buf, len, read, ov);
            }

            std::uint64_t start = 0;
            if (ov != nullptr) {
                start = (static_cast<std::uint64_t>(ov->OffsetHigh) << 32U) | ov->Offset;
            } else {
                LARGE_INTEGER pos {};
                if (SetFilePointerEx(h, LARGE_INTEGER {}, &pos, FILE_CURRENT) == FALSE) {
                    return orig.call<BOOL>(h, buf, len, read, ov);
                }
                start = static_cast<std::uint64_t>(pos.QuadPart);
            }
            if (start >= g_hi[f] || start + len <= g_lo[f]) {
                return orig.call<BOOL>(h, buf, len, read, ov);
            }

            const BOOL ok = orig.call<BOOL>(h, buf, len, read, ov);
            if (ok != FALSE) {
                const DWORD got = read != nullptr ? *read
                                  : ov != nullptr ? static_cast<DWORD>(ov->InternalHigh)
                                                  : 0;
                patch(f, buf, start, got);
                return ok;
            }
            if (ov != nullptr && GetLastError() == ERROR_IO_PENDING) {
                // Wait for this one read so its data is patched before the caller
                // learns it completed, then report it pending as the game expects.
                g_hooks_state.pending_reads.fetch_add(1, std::memory_order_relaxed);
                DWORD got = 0;
                if (GetOverlappedResult(h, ov, &got, TRUE) != FALSE) {
                    patch(f, buf, start, got);
                }
                SetLastError(ERROR_IO_PENDING);
            }
            return ok;
        }

        auto WINAPI hk_create2(LPCWSTR path, DWORD access, DWORD share, DWORD disp,
                               LPCREATEFILE2_EXTENDED_PARAMETERS ext) -> HANDLE {
            auto *h = original(Create2).call<HANDLE>(path, access, share, disp, ext);
            remember(h, path);
            return h;
        }

        auto WINAPI hk_create_w(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                DWORD disp, DWORD flags, HANDLE tmpl) -> HANDLE {
            auto *h = original(CreateW).call<HANDLE>(path, access, share, sa, disp, flags, tmpl);
            remember(h, path);
            return h;
        }

        constexpr std::array<void *(*)(), ApiCount> k_detours = {
            [] -> void * { return reinterpret_cast<void *>(&hk_read); },
            [] -> void * { return reinterpret_cast<void *>(&hk_create2); },
            [] -> void * { return reinterpret_cast<void *>(&hk_create_w); },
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

    auto forge_patch_state(ForgePatch set) -> ForgePatchState & {
        return g_states[static_cast<std::size_t>(set)];
    }

    auto forge_patch_hooks() -> const ForgePatchHooks & {
        return g_hooks_state;
    }

    void enable_forge_patch(ForgePatch set) {
        g_states[static_cast<std::size_t>(set)].configured = true;
        g_enabled |= bit(set);
        for (const auto list : k_site_lists) {
            for (const auto &site : list) {
                if ((site.sets & bit(set)) == 0) {
                    continue;
                }
                const auto f = site.file;
                if (g_hi[f] == 0 || site.offset < g_lo[f]) {
                    g_lo[f] = site.offset;
                }
                if (site.offset + site.size > g_hi[f]) {
                    g_hi[f] = site.offset + site.size;
                }
            }
        }
    }

    void install_forge_patches() {
        bool any = false;
        for (const auto &st : g_states) {
            any = any || st.configured;
        }
        if (!any) {
            return;
        }
        g_hooks_state.configured = true;
        // ReadFile first, so no forge handle is remembered before reads are watched.
        for (std::size_t i = 0; i < ApiCount; ++i) {
            auto *kb  = export_of(L"kernelbase.dll", k_names[i]);
            auto *k32 = export_of(L"kernel32.dll", k_names[i]);
            if (arm_at(g_hooks[i][0], kb, k_detours[i]())) {
                ++g_hooks_state.hooks_ok;
            }
            if (k32 != kb && arm_at(g_hooks[i][1], k32, k_detours[i]())) {
                ++g_hooks_state.hooks_ok;
            }
        }
        g_hooks_state.armed = static_cast<bool>(original(Read)) &&
                              (static_cast<bool>(original(Create2)) || static_cast<bool>(original(CreateW)));
        g_any.store(g_hooks_state.armed, std::memory_order_release);
    }
} // namespace early
