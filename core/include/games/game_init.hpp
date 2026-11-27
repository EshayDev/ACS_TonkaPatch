#pragma once

#include <exception>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>

#include <Windows.h>

#include <mini/ini.h>

#include "core/logger.hpp" // IWYU pragma: keep

#include "core/config/file_watcher.hpp"
#include "core/diagnostics/crash_journal.hpp"
#include "core/diagnostics/crash_logger.hpp"
#include "core/diagnostics/crash_report.hpp"
#include "core/diagnostics/minidump.hpp"
#include "core/diagnostics/unhandled_filter.hpp"
#include "core/hooks/registry/parsers.hpp"
#include "core/mem/protect.hpp"
#include "core/mem/trampoline_pool.hpp"
#include "core/patterns/signatures.hpp"
#include "core/vmp/debug_breakin.hpp"
#include "core/vmp/integrity_bypass.hpp"
#include "core/win32/pe.hpp"

#include "games/entry.hpp"
#include "games/game_data.hpp"

#include "plugin_info.hpp"

struct LogSettings {
    bool log_file      = false;
    bool crash_journal = false;
    bool crash_dumps   = false;
};

namespace detail {
    inline auto ascii_iequal_path(std::string_view a, std::string_view b) -> bool {
        return hooks::detail::ascii_iequal(a, b);
    }
} // namespace detail

// [Logging] Enabled is the master switch for the .log file. CrashJournal and
// CrashDumps are independent: each defaults to off and writes nothing unless set.
inline auto read_log_settings(const std::filesystem::path &ini_path) -> LogSettings {
    LogSettings         out;
    const mINI::INIFile file(ini_path.string());
    mINI::INIStructure  ini;
    if (!file.read(ini) || !ini.has("Logging")) {
        return out;
    }
    const auto        sec      = ini.get("Logging");
    const auto        get_bool = [&](const std::string &key) -> bool {
        return sec.has(key) && hooks::default_parser<bool> {}(sec.get(key));
    };
    out.log_file      = get_bool("Enabled");
    out.crash_journal = get_bool("CrashJournal");
    out.crash_dumps   = get_bool("CrashDumps");
    return out;
}

template<typename G, typename Registry>
void init_game(Registry                    &registry,
               const std::filesystem::path &ini_path,
               const LogSettings           &log_settings,
               const std::stop_token       &stop) {
    using Data  = games::game_data<G>;
    using Addrs = Data::ResolvedAddresses;

    if constexpr (games::game_is_vmprotect<G>) {
        // Arming happens here rather than in DllMain so it is scoped to the game
        // this plugin actually matched. The packer needs seconds to unpack and
        // spawn its integrity thread, so the few milliseconds spent reaching this
        // point cost nothing against that window.
        if (!vmp::install(GetModuleHandleW(nullptr), Data::vmp_section_prefix)) {
            log::get()->warn("VMP bypass install failed, patches may not stick");
        }
        mem::set_protect_method(mem::ProtectMethod::nt_protect);
        vmp::wait_for_unpack(stop);
        vmp::wait_for_integrity_blocked(stop);
        log::get()->info("VMP bypass active, .text writable via NtProtectVirtualMemory");

        // After the packer has run: it installs the DbgUiRemoteBreakin hook
        // during startup, so restoring earlier would simply be overwritten.
        auto breakin = vmp::restore_debug_breakin();
        log::get()->info("DbgUiRemoteBreakin: {}", vmp::breakin_state_name(breakin));
    }

    // With the journal off, open() is never called and every journal write is a no-op.
    if (log_settings.crash_journal) {
        auto journal_path =
            ini_path.parent_path() / (std::string(plugin::output_name) + ".journal");
        diagnostics::crash_journal::open(journal_path.string());
    }

    auto prev = diagnostics::crash_journal::read_previous();
    if (log_settings.crash_journal && !prev.clean && !prev.hooks_active.empty()) {
        log::get()->warn("Previous session did not shut down cleanly (started {})", prev.timestamp);
        std::string hook_list;
        for (const auto &h : prev.hooks_active) {
            if (!hook_list.empty()) {
                hook_list += ", ";
            }
            hook_list += h;
        }
        log::get()->warn("Hooks active at crash: {}", hook_list);
        log::get()->warn("Check the log file from the previous session for crash details");
    }

    diagnostics::crash_journal::write_session_start();

    const mINI::INIFile file(ini_path.string());
    mINI::INIStructure  ini;
    if (!file.read(ini)) {
        log::get()->warn("Failed to read INI, using defaults");
    }
    log::get()->trace("INI loaded from {}", ini_path.string());

    Addrs addrs;
    bool  all_found = true;
    for (const auto &entry : Data::scan_entries) {
        auto result = patterns::find_unique(entry.name, entry.bytes, entry.offset);
        if (result) {
            addrs.*(entry.field) = *result;
            log::get()->trace("Pattern {}: 0x{:X}", entry.name, *result);
        } else {
            all_found = false;
            log::get()->warn("{}", result.error());
        }
    }
    log::get()->info("Pattern scan: {}", all_found ? "all found" : "some missing");

    try {
        registry.template install_all<Data>(addrs, ini);
    } catch (const std::exception &e) {
        log::get()->critical("install_all failed: {}", e.what());
        return;
    } catch (...) {
        log::get()->critical("install_all failed: unknown exception");
        return;
    }
    log::get()->info("Hook registry initialized");

    diagnostics::crash_journal::write_init_complete();

    if constexpr (games::game_is_vmprotect<G>) {
        vmp::uninstall();
    }

    // Runs on the watcher thread, where an escaping exception would terminate the game.
    watcher() =
        std::make_unique<FileWatcher>(ini_path, [ini = ini_path.string(), &registry] -> auto {
            try {
                log::get()->info("INI change detected, reloading...");
                const mINI::INIFile f(ini);
                mINI::INIStructure  data;
                if (f.read(data)) {
                    registry.reload(data);
                } else {
                    log::get()->warn("Config reload failed: could not read INI");
                }
            } catch (const std::exception &e) {
                log::get()->error("Config reload failed: {}", e.what());
            }
        });
    log::get()->info("File watcher started for {}", ini_path.string());
}

template<typename G, typename Registry>
void game_init_impl(HMODULE hModule, const std::stop_token &stop, Registry &registry) {
    auto dll_dir  = win32::get_module_path(hModule).parent_path();
    auto exe_name = win32::get_module_path(nullptr).filename().string();

    if (!detail::ascii_iequal_path(exe_name, games::game_data<G>::exe_name)) {
        return;
    }

    auto base_name = std::string(plugin::output_name);
    auto ini_path  = dll_dir / (base_name + ".ini");

    // Read before anything is created on disk: with everything off this plugin
    // writes no .log, .journal or .dmp files at all.
    const auto log_settings = read_log_settings(ini_path);

    if (log_settings.log_file) {
        log::init((dll_dir / (base_name + ".log")).string());
    }
    diagnostics::init_log();
    diagnostics::set_minidumps_enabled(log_settings.crash_dumps);
    log::get()->info("{} v{} initializing for {}", base_name, plugin::version::string, exe_name);
    log::get()->info("Logging: log file {}, crash journal {}, crash dumps {}",
                     log_settings.log_file ? "on" : "off",
                     log_settings.crash_journal ? "on" : "off",
                     log_settings.crash_dumps ? "on" : "off");

    // The filter only writes crash reports and dumps; with both disabled there
    // is nothing for it to do, so leave the game's own handler untouched.
    if (log_settings.log_file || log_settings.crash_dumps) {
        if (diagnostics::install_unhandled_filter([](EXCEPTION_POINTERS *ep) -> void {
                diagnostics::log_crash_report(ep, "unhandled exception");
                diagnostics::write_minidump(ep);
            })) {
            log::get()->trace("Unhandled exception filter installed");
        } else {
            log::get()->warn("Unhandled exception filter: hook failed, crashes in game code get "
                             "no full report");
        }
    }

#ifdef _WIN64
    if (const auto &pool = mem::trampoline_pool::main_image_reservation()) {
        log::get()->info("Trampoline pool: {} KiB at 0x{:X}",
                         mem::trampoline_pool::k_size / 1024,
                         *pool);
    } else {
        log::get()->warn("Trampoline pool unavailable ({}); hooks at RIP-relative sites may fail",
                         pool.error());
    }
#endif

    init_game<G>(registry, ini_path, log_settings, stop);
}
