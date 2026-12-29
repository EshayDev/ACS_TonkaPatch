#include "hooks/outfit_tweaks.hpp"

#include "hooks/forge_patch_report.hpp"

namespace hooks {
    auto HookTraits<game::OutfitTweaksHook>::install(const Addrs & /*addrs*/) -> bool {
        // The twins' data is read when a save loads, after this runs.
        bool ok = watch_forge_patch("OutfitTweaks/NoTopHats", early::ForgePatch::NoTopHats,
                                    "top hats removed from the outfits");
        ok = watch_forge_patch("OutfitTweaks/NoCapes", early::ForgePatch::NoCapes,
                               "capes and cloaks removed from the outfits") && ok;
        ok = watch_forge_patch("OutfitTweaks/NoKukri", early::ForgePatch::NoKukri,
                               "kukri scabbard removed from the outfits") && ok;
        ok = watch_forge_patch("OutfitTweaks/HideLaunchers", early::ForgePatch::HideLaunchers,
                               "rope launcher and dart gun hidden") && ok;
        return ok;
    }
} // namespace hooks
