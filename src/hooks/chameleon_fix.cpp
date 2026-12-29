#include "hooks/chameleon_fix.hpp"

#include "hooks/forge_patch_report.hpp"

namespace hooks {
    auto HookTraits<game::ChameleonFixHook>::install(const Addrs & /*addrs*/) -> bool {
        // Evie's data is read when a save loads, after this runs.
        return watch_forge_patch("ChameleonFix", early::ForgePatch::NoChameleonInvisibility,
                                  "Chameleon no longer turns Evie invisible");
    }
} // namespace hooks
