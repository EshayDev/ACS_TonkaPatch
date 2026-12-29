#include "hooks/gameplay_tweaks.hpp"

#include "hooks/forge_patch_report.hpp"

namespace hooks {
    auto HookTraits<game::GameplayTweaksHook>::install(const Addrs & /*addrs*/) -> bool {
        return report_forge_patch("GameplayTweaks/QuickLoot", early::ForgePatch::QuickLoot,
                                  "looting bodies takes 0.5 s");
    }
} // namespace hooks
