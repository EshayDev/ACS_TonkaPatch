// CPU topology limiter.
//
// Ported from CpuLimiter by Joshua Kriegshauser (ac_syndicate branch),
// https://github.com/jkriegshauser/CpuLimiter, Apache License 2.0.
// Changes from the original: Detours replaced by safetyhook, the CPU count is
// configurable instead of fixed at 24, the logging-only hooks and the disabled
// Bink override are left out, and nothing is hooked on systems that already
// have no more than the configured number of logical processors.
//
// The game builds per-core tables sized from the CPU count it is told about and
// crashes at startup on machines with more than 24 logical processors. Every API
// it uses to learn the topology is hooked here to report at most `limit` CPUs,
// and every affinity it sets is clipped to those CPUs, so what it is told and
// where its threads run stay consistent.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <Windows.h>

#include <safetyhook/inline_hook.hpp>

#include "api_hook.hpp"
#include "games/ac/syndicate/early/early.hpp"

namespace games::ac::syndicate::early {
    namespace {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        CpuLimiterState g_state;

        safetyhook::InlineHook g_get_system_info;
        safetyhook::InlineHook g_get_native_system_info;
        safetyhook::InlineHook g_get_process_affinity;
        safetyhook::InlineHook g_set_process_affinity;
        safetyhook::InlineHook g_set_thread_affinity;
        safetyhook::InlineHook g_set_thread_ideal;
        safetyhook::InlineHook g_get_lpi;
        safetyhook::InlineHook g_get_lpi_ex;

        // GetLogicalProcessorInformation never changes, so it is filtered once.
        // The Ex variant depends on the requested relationship and is cached per
        // relationship; g_lock guards both caches.
        SRWLOCK                                      g_lock = SRWLOCK_INIT;
        std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> g_lpi;
        bool                                         g_lpi_cached = false;
        LOGICAL_PROCESSOR_RELATIONSHIP               g_lpi_ex_relationship {};
        std::vector<std::uint8_t>                    g_lpi_ex;
        bool                                         g_lpi_ex_cached = false;
#pragma clang diagnostic pop

        auto limit() -> DWORD { return g_state.limit; }
        auto mask() -> KAFFINITY { return static_cast<KAFFINITY>(g_state.mask); }

        void WINAPI hk_get_system_info(LPSYSTEM_INFO info) {
            g_get_system_info.call<void>(info);
            if (info != nullptr) {
                info->dwNumberOfProcessors = std::min(info->dwNumberOfProcessors, limit());
                info->dwActiveProcessorMask &= mask();
            }
        }

        void WINAPI hk_get_native_system_info(LPSYSTEM_INFO info) {
            g_get_native_system_info.call<void>(info);
            if (info != nullptr) {
                info->dwNumberOfProcessors = std::min(info->dwNumberOfProcessors, limit());
                info->dwActiveProcessorMask &= mask();
            }
        }

        auto WINAPI hk_get_process_affinity(HANDLE process, PDWORD_PTR proc_mask, PDWORD_PTR sys_mask)
            -> BOOL {
            const BOOL ok = g_get_process_affinity.call<BOOL>(process, proc_mask, sys_mask);
            if (ok != FALSE) {
                if (proc_mask != nullptr) {
                    *proc_mask &= mask();
                }
                if (sys_mask != nullptr) {
                    *sys_mask &= mask();
                }
            }
            return ok;
        }

        auto WINAPI hk_set_process_affinity(HANDLE process, DWORD_PTR proc_mask) -> BOOL {
            return g_set_process_affinity.call<BOOL>(process, proc_mask & mask());
        }

        auto WINAPI hk_set_thread_affinity(HANDLE thread, DWORD_PTR thread_mask) -> DWORD_PTR {
            const DWORD_PTR prev = g_set_thread_affinity.call<DWORD_PTR>(thread, thread_mask & mask());
            return prev & mask();
        }

        auto WINAPI hk_set_thread_ideal(HANDLE thread, DWORD ideal) -> DWORD {
            if (ideal >= limit() && ideal != MAXIMUM_PROCESSORS) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return static_cast<DWORD>(-1);
            }
            const DWORD prev = g_set_thread_ideal.call<DWORD>(thread, ideal);
            if (prev == static_cast<DWORD>(-1)) {
                return prev;
            }
            return prev % limit();
        }

        // Keeps only entries about CPUs inside the mask, trimmed to the mask.
        auto cache_lpi_locked() -> bool {
            DWORD length = 0;
            if (g_get_lpi.call<BOOL>(nullptr, &length) != FALSE ||
                GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
                return false;
            }
            std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> buf(
                length / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) + 1);
            length = static_cast<DWORD>(buf.size() * sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
            if (g_get_lpi.call<BOOL>(buf.data(), &length) == FALSE) {
                return false;
            }
            buf.resize(length / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));

            g_lpi.clear();
            for (auto entry : buf) {
                if ((entry.ProcessorMask & mask()) != 0) {
                    entry.ProcessorMask &= mask();
                    g_lpi.push_back(entry);
                }
            }
            g_lpi_cached = true;
            return true;
        }

        auto WINAPI hk_get_lpi(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION buffer, PDWORD returned) -> BOOL {
            if (returned == nullptr) {
                return g_get_lpi.call<BOOL>(buffer, returned);
            }
            AcquireSRWLockExclusive(&g_lock);
            if (!g_lpi_cached && !cache_lpi_locked()) {
                ReleaseSRWLockExclusive(&g_lock);
                return FALSE;
            }
            const auto bytes =
                static_cast<DWORD>(g_lpi.size() * sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
            if (buffer == nullptr || *returned < bytes) {
                *returned = bytes;
                ReleaseSRWLockExclusive(&g_lock);
                SetLastError(ERROR_INSUFFICIENT_BUFFER);
                return FALSE;
            }
            std::memcpy(buffer, g_lpi.data(), bytes);
            *returned = bytes;
            ReleaseSRWLockExclusive(&g_lock);
            return TRUE;
        }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
        // Keeps only the first processor group, trimmed to the mask; entries about
        // CPUs outside it are dropped and unknown relationship types are skipped.
        auto cache_lpi_ex_locked(LOGICAL_PROCESSOR_RELATIONSHIP relationship) -> bool {
            g_lpi_ex_cached = false;
            g_lpi_ex.clear();

            DWORD length = 0;
            if (g_get_lpi_ex.call<BOOL>(relationship, nullptr, &length) != FALSE ||
                GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
                return false;
            }
            std::vector<std::uint8_t> buf(length);
            if (g_get_lpi_ex.call<BOOL>(relationship,
                                        reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(
                                            buf.data()),
                                        &length) == FALSE) {
                return false;
            }

            std::vector<std::uint8_t> out;
            out.reserve(length);
            std::size_t offset = 0;
            while (offset < length) {
                auto *rec  = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(&buf[offset]);
                const auto rec_size = rec->Size;
                if (rec_size == 0) {
                    break;
                }
                offset += rec_size;

                auto *base = reinterpret_cast<std::uint8_t *>(rec);
                std::size_t keep = 0;
                switch (rec->Relationship) {
                    case RelationProcessorCore:
                    case RelationProcessorDie:
                    case RelationProcessorModule:
                    case RelationProcessorPackage:
                        if (rec->Processor.GroupCount == 0 ||
                            (rec->Processor.GroupMask[0].Mask & mask()) == 0) {
                            continue;
                        }
                        rec->Processor.GroupCount = 1;
                        rec->Processor.GroupMask[0].Mask &= mask();
                        keep = static_cast<std::size_t>(
                            reinterpret_cast<std::uint8_t *>(&rec->Processor.GroupMask[1]) - base);
                        break;

                    case RelationNumaNode:
                    case RelationNumaNodeEx:
                        if ((rec->NumaNode.GroupMask.Mask & mask()) == 0) {
                            continue;
                        }
                        if (rec->NumaNode.GroupCount > 1) {
                            rec->NumaNode.GroupCount = 1;
                        }
                        rec->NumaNode.GroupMask.Mask &= mask();
                        keep = static_cast<std::size_t>(
                            reinterpret_cast<std::uint8_t *>(&rec->NumaNode.GroupMasks[1]) - base);
                        break;

                    case RelationCache:
                        if ((rec->Cache.GroupMask.Mask & mask()) == 0) {
                            continue;
                        }
                        if (rec->Cache.GroupCount > 1) {
                            rec->Cache.GroupCount = 1;
                        }
                        rec->Cache.GroupMask.Mask &= mask();
                        keep = static_cast<std::size_t>(
                            reinterpret_cast<std::uint8_t *>(&rec->Cache.GroupMasks[1]) - base);
                        break;

                    case RelationGroup: {
                        if (rec->Group.ActiveGroupCount == 0) {
                            continue;
                        }
                        rec->Group.MaximumGroupCount = 1;
                        rec->Group.ActiveGroupCount  = 1;
                        auto &info                   = rec->Group.GroupInfo[0];
                        info.ActiveProcessorCount =
                            static_cast<BYTE>(std::min<DWORD>(info.ActiveProcessorCount, limit()));
                        info.MaximumProcessorCount =
                            static_cast<BYTE>(std::min<DWORD>(info.MaximumProcessorCount, limit()));
                        info.ActiveProcessorMask &= mask();
                        keep = static_cast<std::size_t>(
                            reinterpret_cast<std::uint8_t *>(&rec->Group.GroupInfo[1]) - base);
                        break;
                    }

                    default:
                        continue;
                }

                keep = std::min<std::size_t>(keep, rec_size);
                rec->Size = static_cast<DWORD>(keep);
                out.insert(out.end(), base, base + keep);
            }

            g_lpi_ex              = std::move(out);
            g_lpi_ex_relationship = relationship;
            g_lpi_ex_cached       = true;
            return true;
        }
#pragma clang diagnostic pop

        auto WINAPI hk_get_lpi_ex(LOGICAL_PROCESSOR_RELATIONSHIP           relationship,
                                  PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buffer,
                                  PDWORD                                   returned) -> BOOL {
            if (returned == nullptr) {
                return g_get_lpi_ex.call<BOOL>(relationship, buffer, returned);
            }
            AcquireSRWLockExclusive(&g_lock);
            if ((!g_lpi_ex_cached || g_lpi_ex_relationship != relationship) &&
                !cache_lpi_ex_locked(relationship)) {
                ReleaseSRWLockExclusive(&g_lock);
                return FALSE;
            }
            const auto bytes = static_cast<DWORD>(g_lpi_ex.size());
            if (buffer == nullptr || *returned < bytes) {
                *returned = bytes;
                ReleaseSRWLockExclusive(&g_lock);
                SetLastError(ERROR_INSUFFICIENT_BUFFER);
                return FALSE;
            }
            std::memcpy(buffer, g_lpi_ex.data(), bytes);
            *returned = bytes;
            ReleaseSRWLockExclusive(&g_lock);
            return TRUE;
        }

        void arm(safetyhook::InlineHook &slot, const char *name, void *detour) {
            if (detail::arm(slot, name, detour)) {
                ++g_state.hooks_ok;
            } else {
                ++g_state.hooks_failed;
            }
        }
    } // namespace

    auto cpu_limiter_state() -> const CpuLimiterState & {
        return g_state;
    }

    void install_cpu_limiter(unsigned max_cores) {
        g_state.configured  = max_cores > 0;
        g_state.system_cpus = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);

        // Affinity masks are 64 bits wide; a limit at or above that, or one the
        // system is already within, leaves nothing to fix.
        if (!g_state.configured || max_cores >= 64 || g_state.system_cpus <= max_cores) {
            g_state.limit = g_state.system_cpus;
            return;
        }

        g_state.limit = max_cores;
        g_state.mask  = (std::uint64_t {1} << max_cores) - 1;

        arm(g_get_system_info, "GetSystemInfo", reinterpret_cast<void *>(&hk_get_system_info));
        arm(g_get_native_system_info,
            "GetNativeSystemInfo",
            reinterpret_cast<void *>(&hk_get_native_system_info));
        arm(g_get_process_affinity,
            "GetProcessAffinityMask",
            reinterpret_cast<void *>(&hk_get_process_affinity));
        arm(g_set_process_affinity,
            "SetProcessAffinityMask",
            reinterpret_cast<void *>(&hk_set_process_affinity));
        arm(g_set_thread_affinity,
            "SetThreadAffinityMask",
            reinterpret_cast<void *>(&hk_set_thread_affinity));
        arm(g_set_thread_ideal,
            "SetThreadIdealProcessor",
            reinterpret_cast<void *>(&hk_set_thread_ideal));
        arm(g_get_lpi, "GetLogicalProcessorInformation", reinterpret_cast<void *>(&hk_get_lpi));
        arm(g_get_lpi_ex,
            "GetLogicalProcessorInformationEx",
            reinterpret_cast<void *>(&hk_get_lpi_ex));

        g_state.armed = g_state.hooks_ok > 0;
    }
} // namespace games::ac::syndicate::early
