#include <algorithm>
#include <string>

#include <Windows.h>

#include <mini/ini.h>

#include "core/hooks/registry/parsers.hpp"
#include "core/win32/pe.hpp"

#include "games/ac/syndicate/early/early.hpp"
#include "games/ac/syndicate/game_data.hpp"
#include "games/entry.hpp"

#include "plugin_info.hpp"

// Runs inside DllMain. Only reads the INI and arms in-process API hooks; the
// logger does not exist yet, so results are reported later by the CpuLimiter
// and ClothPhysics entries in the hook registry.
void game_early_init(HMODULE hModule) {
    namespace early = games::ac::syndicate::early;

    const auto exe = win32::get_module_path(nullptr).filename().string();
    if (!hooks::detail::ascii_iequal(exe, games::game_data<games::ac::Syndicate>::exe_name)) {
        return;
    }

    const auto ini_path = win32::get_module_path(hModule).parent_path() /
                          (std::string(plugin::output_name) + ".ini");
    const mINI::INIFile file(ini_path.string());
    mINI::INIStructure  ini;
    file.read(ini); // a missing INI leaves the defaults below

    const auto value = [&](const char *section, const char *key, const char *fallback) {
        const auto sec = ini.get(section);
        return sec.has(key) ? sec.get(key) : std::string(fallback);
    };

    // CpuLimiter's ac_syndicate branch shipped with 24; that remains the default.
    const bool limit_on = hooks::default_parser<bool> {}(value("CPU Core Limit", "Enabled", "true"));
    const int  max_cores =
        std::clamp(hooks::default_parser<int> {}(value("CPU Core Limit", "MaxCores", "24")), 0, 64);
    early::install_cpu_limiter(limit_on ? static_cast<unsigned>(max_cores) : 0U);

    if (hooks::default_parser<bool> {}(value("Cloth Physics Framerate", "Enabled", "true"))) {
        early::install_cloth_override();
    }

    if (hooks::default_parser<bool> {}(value("Flip Model", "Enabled", "true"))) {
        early::FlipModelSettings flip;
        flip.allow_tearing  = hooks::default_parser<bool> {}(value("Flip Model", "AllowTearing", "true"));
        flip.buffer_count   = hooks::default_parser<int> {}(value("Flip Model", "BufferCount", "0"));
        flip.rebind_targets = hooks::default_parser<bool> {}(value("Flip Model", "RebindRenderTargets", "true"));
        early::install_flip_model(flip);
    }
}
