#pragma once

#include <memory>
#include <stop_token>

#include <Windows.h>

#include "core/config/file_watcher.hpp"

auto watcher() -> std::unique_ptr<FileWatcher> &;

/// Defined once per plugin by the game's own sources.
/// Runs synchronously inside DllMain(DLL_PROCESS_ATTACH), before the game's own
/// startup code: the place for OS API hooks that must exist before the game
/// first queries them. Must not wait on other threads or load libraries.
void game_early_init(HMODULE hModule);

void game_init(HMODULE hModule, const std::stop_token &stop);
