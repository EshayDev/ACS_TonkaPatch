#include "hooks/forge_patch_report.hpp"

#include <chrono>
#include <string>
#include <thread>

#include "logger.hpp" // IWYU pragma: keep

namespace hooks {
    auto report_forge_patch(std::string_view name, early::ForgePatch set, std::string_view what) -> bool {
        const auto &hk = early::forge_patch_hooks();
        const auto &st = early::forge_patch_state(set);
        if (!st.configured) {
            log::get()->info("{}: disabled", name);
            return true;
        }
        if (!hk.armed) {
            log::get()->error("{}: could not hook the file APIs ({} hooks)", name, hk.hooks_ok);
            return false;
        }

        const auto opens   = hk.forge_opens.load(std::memory_order_relaxed);
        const auto covered = st.covering_reads.load(std::memory_order_relaxed);
        const auto patched = st.patched.load(std::memory_order_relaxed);
        const auto other   = st.mismatched.load(std::memory_order_relaxed);
        if (patched > 0 && other == 0) {
            log::get()->info("{}: {} ({} read(s) patched)", name, what, patched);
        } else if (patched > 0) {
            log::get()->warn("{}: {} read(s) patched, {} read(s) of other data left alone; the forge "
                             "may be modded",
                             name,
                             patched,
                             other);
        } else if (other > 0) {
            log::get()->warn("{}: the forge differs from vanilla ACS 1.53 at the patch site (modded "
                             "or another version); nothing changed",
                             name);
        } else {
            log::get()->warn("{}: the data was not seen ({} forge open(s), {} covering read(s)); "
                             "nothing changed",
                             name,
                             opens,
                             covered);
        }
        return true;
    }

    auto watch_forge_patch(std::string_view name, early::ForgePatch set, std::string_view what) -> bool {
        const auto &hk = early::forge_patch_hooks();
        const auto &st = early::forge_patch_state(set);
        if (!st.configured || !hk.armed) {
            return report_forge_patch(name, set, what);
        }
        log::get()->info("{}: armed, waiting for the data to load", name);
        std::thread([n = std::string(name), set, w = std::string(what)] -> void {
            const auto &s = early::forge_patch_state(set);
            for (int i = 0; i < 60 * 60; ++i) { // an hour, checking every second
                if (s.patched.load(std::memory_order_relaxed) > 0 ||
                    s.mismatched.load(std::memory_order_relaxed) > 0) {
                    std::this_thread::sleep_for(std::chrono::seconds(2)); // let the read finish
                    break;
                }
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
            report_forge_patch(n, set, w);
        }).detach();
        return true;
    }
} // namespace hooks
