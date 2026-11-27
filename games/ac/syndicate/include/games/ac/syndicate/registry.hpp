#pragma once

#include "core/hooks/registry/registry.hpp"

#include "games/ac/syndicate/hooks/aspect_ratio_fix.hpp"
#include "games/ac/syndicate/hooks/camera_smoothing.hpp"
#include "games/ac/syndicate/hooks/carriage_velocity_fix.hpp"
#include "games/ac/syndicate/hooks/cpu_tweaks.hpp"
#include "games/ac/syndicate/hooks/dlaa.hpp"
#include "games/ac/syndicate/hooks/ds4v2_fix.hpp"
#include "games/ac/syndicate/hooks/early_status.hpp"
#include "games/ac/syndicate/hooks/flip_model.hpp"
#include "games/ac/syndicate/hooks/fps_unlock.hpp"
#include "games/ac/syndicate/hooks/impulse_probe.hpp"
#include "games/ac/syndicate/hooks/impulse_triggers.hpp"
#include "games/ac/syndicate/hooks/language_unlock.hpp"
#include "games/ac/syndicate/hooks/music_box_fix.hpp"
#include "games/ac/syndicate/hooks/online_wait.hpp"
#include "games/ac/syndicate/hooks/platform_specs_fix.hpp"
#include "games/ac/syndicate/hooks/prompt_override.hpp"
#include "games/ac/syndicate/hooks/resolution_fix.hpp"
#include "games/ac/syndicate/hooks/txaa_recon.hpp"
#include "games/ac/syndicate/hooks/xp_boost_hud.hpp"

namespace games::ac::syndicate {
    using AllHooks = hooks::hook_list<CpuLimiterHook,
                                      ClothPhysicsHook,
                                      CpuTweaksHook,
                                      PlatformSpecsFixHook,
                                      ResolutionFixHook,
                                      AspectRatioFixHook,
                                      DS4v2FixHook,
                                      PromptOverrideHook,
                                      CameraSmoothingHook,
                                      CarriageVelocityFixHook,
                                      MusicBoxFixHook,
                                      ImpulseProbeHook,
                                      ImpulseTriggersHook,
                                      FPSUnlockHook,
                                      LanguageUnlockHook,
                                      XpBoostHudHook,
                                      OnlineWaitHook,
                                      FlipModelHook,
                                      DlaaHook,
                                      TxaaReconHook>;

    using SyndicateRegistry = hooks::Registry<AllHooks>;

    auto registry() -> SyndicateRegistry &;
} // namespace games::ac::syndicate
