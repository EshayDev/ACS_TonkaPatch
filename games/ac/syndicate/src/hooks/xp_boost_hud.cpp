#include "games/ac/syndicate/hooks/xp_boost_hud.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include <atomic>
#include <optional>
#include <string_view>
#include <thread>

#include <Windows.h>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/mem/write.hpp"
#include "core/win32/pe.hpp"

#include "games/ac/syndicate/registry.hpp"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wlanguage-extension-token"

namespace hooks {
    namespace {
        // Reflection data, the same in v1.51 and v1.53:
        //   descriptor+0x00  const char *name ("XPBoostModule")
        //   descriptor+0x48  factory(obj)
        // factory: push rbx / sub rsp,20h / mov rbx,rcx / call base
        //          +0x0E lea rax,[vtable]   +0x15 mov [rbx],rax
        //          +0x18 lea rax,[empty link] ... mov [rbx+100h],rax
        // vtable slot 2 serializes the +0x100 link (field hash 0x0984415E).
        constexpr std::string_view k_class_name     = "XPBoostModule";
        constexpr std::size_t      k_factory_slot   = 0x48;
        constexpr std::size_t      k_link_offset    = 0x100;
        constexpr std::size_t      k_serialize_slot = 2;
        constexpr std::uint32_t    k_link_field     = 0x0984415E;

        using SerializeFn = void(__fastcall *)(void *self, void *serializer);

        std::uintptr_t           g_vtable     = 0;
        std::uintptr_t           g_empty_link = 0;
        SerializeFn              g_serialize  = nullptr;
        std::atomic<std::uint32_t> g_cleared {0};

        auto rel32_target(std::uintptr_t insn, std::size_t disp_at, std::size_t len) -> std::uintptr_t {
            const auto disp = mem::read<std::int32_t>(insn + disp_at);
            return insn + len + static_cast<std::intptr_t>(disp);
        }

        auto bytes_at(std::uintptr_t addr, std::initializer_list<std::uint8_t> want) -> bool {
            std::size_t i = 0;
            for (const auto b : want) {
                if (mem::read<std::uint8_t>(addr + i++) != b) {
                    return false;
                }
            }
            return true;
        }

        // Points one module's link at the empty link. The old link keeps the
        // reference the module held; dropping it would need the engine's
        // release path, and one small handle left alive is harmless.
        void clear_link(std::uintptr_t module) {
            auto *slot = reinterpret_cast<std::uintptr_t *>(module + k_link_offset); // NOLINT
            const std::uintptr_t old = *slot;
            if (old == 0 || old == g_empty_link) {
                return;
            }
            // Strong count of the empty link (+0x0C), balanced by the module's destructor.
            InterlockedIncrement(reinterpret_cast<volatile LONG *>(g_empty_link + 0x0C)); // NOLINT
            *slot = g_empty_link;
            const auto n = g_cleared.fetch_add(1) + 1;
            log::get()->info("XpBoostHud: cleared the timer link on module {:#x} ({} so far)", module, n);
        }

        void __fastcall detour_serialize(void *self, void *serializer) {
            g_serialize(self, serializer);
            clear_link(reinterpret_cast<std::uintptr_t>(self));
        }

        // ---- finding the class ------------------------------------------------
        auto find_in(const win32::SectionInfo &s, const void *needle, std::size_t len, std::size_t align)
            -> std::optional<std::uintptr_t> {
            const auto *p = reinterpret_cast<const std::uint8_t *>(s.base); // NOLINT
            for (std::size_t i = 0; i + len <= s.size; i += align) {
                if (std::memcmp(p + i, needle, len) == 0) {
                    return s.base + i;
                }
            }
            return std::nullopt;
        }

        auto find_class() -> bool {
            const auto sections = win32::enumerate_sections(nullptr);
            std::optional<std::uintptr_t> name;
            for (const auto &s : sections) {
                if (s.name == ".rdata") {
                    // Include the terminator so "XPBoostModuleX" can't match.
                    name = find_in(s, k_class_name.data(), k_class_name.size() + 1, 1);
                    if (name) {
                        break;
                    }
                }
            }
            if (!name) {
                log::get()->warn("XpBoostHud: class name not found");
                return false;
            }
            std::optional<std::uintptr_t> desc;
            for (const auto &s : sections) {
                if (s.name == ".data") {
                    desc = find_in(s, &*name, sizeof(std::uintptr_t), sizeof(std::uintptr_t));
                    if (desc) {
                        break;
                    }
                }
            }
            if (!desc) {
                log::get()->warn("XpBoostHud: class descriptor not found");
                return false;
            }
            const auto factory = mem::read<std::uintptr_t>(*desc + k_factory_slot);
            if (!bytes_at(factory, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0xE8}) ||
                !bytes_at(factory + 0x0E, {0x48, 0x8D, 0x05}) || !bytes_at(factory + 0x15, {0x48, 0x89, 0x03}) ||
                !bytes_at(factory + 0x18, {0x48, 0x8D, 0x05}) ||
                !bytes_at(factory + 0x1F, {0x48, 0x8B, 0xCB, 0x48, 0x89, 0x83, 0x00, 0x01, 0x00, 0x00})) {
                log::get()->warn("XpBoostHud: unexpected factory code at {:#x}", factory);
                return false;
            }
            g_vtable     = rel32_target(factory + 0x0E, 3, 7);
            g_empty_link = rel32_target(factory + 0x18, 3, 7);

            // Slot 2 must be the serialize that reads the +0x100 link.
            const auto ser = mem::read<std::uintptr_t>(g_vtable + k_serialize_slot * sizeof(std::uintptr_t));
            if (!bytes_at(ser, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20}) ||
                !bytes_at(ser + 0x1C, {0x4C, 0x8D, 0x83, 0x00, 0x01, 0x00, 0x00, 0xBA}) ||
                mem::read<std::uint32_t>(ser + 0x24) != k_link_field) {
                log::get()->warn("XpBoostHud: unexpected serialize code at {:#x}", ser);
                return false;
            }
            g_serialize = reinterpret_cast<SerializeFn>(ser); // NOLINT
            log::get()->debug("XpBoostHud: descriptor {:#x}, vtable {:#x}, empty link {:#x}, serialize {:#x}",
                              *desc, g_vtable, g_empty_link, ser);
            return true;
        }

        // ---- modules already loaded -------------------------------------------
        // Scans the process's private read-write memory for objects whose vtable
        // is XPBoostModule's. Regions can be freed while this runs, so each one
        // is read under SEH and skipped if it faults.
        auto scan_region(const std::uintptr_t *p, std::size_t count, std::uintptr_t vt, std::uintptr_t *hits,
                         std::size_t max_hits) -> std::size_t {
            std::size_t n = 0;
            __try {
                for (std::size_t i = 0; i < count && n < max_hits; ++i) {
                    if (p[i] == vt) { // NOLINT
                        hits[n++] = reinterpret_cast<std::uintptr_t>(p + i); // NOLINT
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            return n;
        }

        auto read_safe(std::uintptr_t addr, void *out, std::size_t len) -> bool {
            SIZE_T got = 0;
            return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(addr), out, len, &got) != // NOLINT
                       0 &&
                   got == len;
        }

        // A stray copy of the vtable pointer (a stack slot, a register spill)
        // must not be taken for a module, so the object has to look like one:
        // heap-aligned, with a link at +0x100 whose counts are sane
        // (+0x08 weak, +0x0C strong in the low 24 bits).
        auto looks_like_module(std::uintptr_t module) -> bool {
            if ((module & 0xF) != 0) {
                return false;
            }
            std::uintptr_t link = 0;
            if (!read_safe(module + k_link_offset, &link, sizeof(link)) || link < 0x10000 || (link & 0x7) != 0) {
                return false;
            }
            std::uint32_t counts[2] {};
            if (!read_safe(link + 8, counts, sizeof(counts))) {
                return false;
            }
            const std::uint32_t strong = counts[1] & 0xFFFFFFU;
            return link == g_empty_link || (strong >= 1 && strong < 0x100000U && counts[0] < 0x100000U);
        }

        void scan_loaded() {
            std::uintptr_t           addr = 0x10000;
            MEMORY_BASIC_INFORMATION mbi {};
            std::uintptr_t           hits[16] {};
            std::size_t              found = 0;
            ULONG_PTR                stack_lo = 0;
            ULONG_PTR                stack_hi = 0;
            GetCurrentThreadStackLimits(&stack_lo, &stack_hi);
            while (VirtualQuery(reinterpret_cast<const void *>(addr), &mbi, sizeof(mbi)) != 0) { // NOLINT
                const auto base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
                const bool own_stack = base < stack_hi && base + mbi.RegionSize > stack_lo;
                if (!own_stack && mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                    mbi.Protect == PAGE_READWRITE) {
                    const std::size_t n =
                        scan_region(reinterpret_cast<const std::uintptr_t *>(base), mbi.RegionSize / 8, g_vtable, // NOLINT
                                    hits, std::size(hits));
                    for (std::size_t i = 0; i < n; ++i) {
                        if (looks_like_module(hits[i])) {
                            clear_link(hits[i]);
                            ++found;
                        }
                    }
                }
                const auto next = base + mbi.RegionSize;
                if (next <= addr) {
                    break;
                }
                addr = next;
            }
            log::get()->info("XpBoostHud: {} module(s) already loaded", found);
        }
    } // namespace

    auto HookTraits<games::ac::syndicate::XpBoostHudHook>::install(const Addrs & /*addrs*/) -> bool {
        if (!find_class()) {
            return false;
        }
        const auto slot = g_vtable + k_serialize_slot * sizeof(std::uintptr_t);
        if (!mem::write<std::uintptr_t>(slot, reinterpret_cast<std::uintptr_t>(&detour_serialize))) { // NOLINT
            log::get()->error("XpBoostHud: failed to patch the vtable");
            return false;
        }
        std::thread(scan_loaded).detach();
        log::get()->info("XpBoostHud: installed; the XP boost icon and timer are hidden");
        return true;
    }
} // namespace hooks

#pragma clang diagnostic pop
