#pragma once

#include <string_view>

#include "early/early.hpp"

namespace hooks {
    // Logs what a forge patch set did. The data it patches is read before the
    // registry installs, so the outcome is already known by then. `what` says
    // what the patch changes, for the success line.
    auto report_forge_patch(std::string_view name, early::ForgePatch set, std::string_view what) -> bool;

    // For data read later (when a save loads): logs that the patch is armed, then
    // reports from a background thread once the data has been read.
    auto watch_forge_patch(std::string_view name, early::ForgePatch set, std::string_view what) -> bool;
} // namespace hooks
