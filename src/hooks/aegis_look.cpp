#include "hooks/aegis_look.hpp"

#include "hooks/forge_patch_report.hpp"

namespace hooks {
    auto HookTraits<game::AegisLookHook>::install(const Addrs & /*addrs*/) -> bool {
        return report_forge_patch("AegisLook", early::ForgePatch::AegisLook,
                                  "Aegis now uses the Simply Evie model");
    }
} // namespace hooks
