#pragma once

#include "registry/registry.hpp"

#include "hooks/aspect_ratio_fix.hpp"
#include "hooks/camera_smoothing.hpp"
#include "hooks/carriage_velocity_fix.hpp"
#include "hooks/cpu_tweaks.hpp"
#include "hooks/dlaa.hpp"
#include "hooks/ds4v2_fix.hpp"
#include "hooks/early_status.hpp"
#include "hooks/flip_model.hpp"
#include "hooks/fps_unlock.hpp"
#include "hooks/impulse_probe.hpp"
#include "hooks/impulse_triggers.hpp"
#include "hooks/language_unlock.hpp"
#include "hooks/music_box_fix.hpp"
#include "hooks/online_wait.hpp"
#include "hooks/platform_specs_fix.hpp"
#include "hooks/prompt_override.hpp"
#include "hooks/resolution_fix.hpp"
#include "hooks/txaa_recon.hpp"
#include "hooks/xp_boost_hud.hpp"

namespace hooks {
    // Install order: hooks are installed, and their INI sections read, in this order.
    using AllHooks = hook_list<game::CpuLimiterHook,
                               game::ClothPhysicsHook,
                               game::CpuTweaksHook,
                               game::PlatformSpecsFixHook,
                               game::ResolutionFixHook,
                               game::AspectRatioFixHook,
                               game::DS4v2FixHook,
                               game::PromptOverrideHook,
                               game::CameraSmoothingHook,
                               game::CarriageVelocityFixHook,
                               game::MusicBoxFixHook,
                               game::ImpulseProbeHook,
                               game::ImpulseTriggersHook,
                               game::FPSUnlockHook,
                               game::LanguageUnlockHook,
                               game::XpBoostHudHook,
                               game::OnlineWaitHook,
                               game::FlipModelHook,
                               game::DlaaHook,
                               game::TxaaReconHook>;

    auto registry() -> Registry<AllHooks> &;
} // namespace hooks
