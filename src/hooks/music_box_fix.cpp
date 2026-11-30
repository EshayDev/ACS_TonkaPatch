#include "hooks/music_box_fix.hpp"

#include <cstdint>

#include <algorithm>
#include <array>
#include <atomic>
#include <string_view>
#include <utility>

#include "logger.hpp" // IWYU pragma: keep

#include "mem/hook.hpp"

#include "hooks/hooks.hpp"

namespace hooks {
    namespace {
        using Tag = game::MusicBoxFixHook;

        // Wwise event IDs of the music box tunes (sounds_sfx_music.pck): all 8 play
        // events under the music box parent node 383788394. The tracks they play
        // are the music box themes and the wind-up sound.
        constexpr auto k_music_box_events = std::to_array<std::uint32_t>({
            2958770727,
            2990751982,
            3107062274,
            3207728009,
            3358035141,
            3476022806,
            3562617869,
            3626476937,
        });

        // Events that set the loading state group (3123524046). The game posts
        // them as it goes in and out of loading screens, so the last one seen
        // says whether a load is running.
        constexpr auto k_loading_events = std::to_array<std::uint32_t>({
            2223765353, // -> loading
            3334317505, // -> loading
            4132639517, // -> loading
            3016790889, // -> loading world
            1032746062, // -> loading world
            2021761376, // -> loading world
            2032099367, // -> 1768235945 (start of the first load)
        });
        constexpr auto k_ingame_events = std::to_array<std::uint32_t>({
            1369907882, // load finished, player spawned
            1276610067,
            1811031565,
            3899942643,
        });

        // SoundEvent: Wwise event ID at +0x10.
        constexpr std::uintptr_t k_event_id_offset = 0x10;
        // Length of the call instruction at the graph post site.
        constexpr std::uintptr_t k_call_size = 5;

        std::atomic<bool>          g_loading {false};
        // Instruction after the graph's post call; a dropped post resumes there.
        std::atomic<std::uintptr_t> g_call_return {0};

        auto contains(const auto &ids, std::uint32_t id) -> bool {
            return std::ranges::find(ids, id) != ids.end();
        }

        auto event_id(std::uintptr_t sound_event) -> std::uint32_t {
            return *reinterpret_cast<const std::uint32_t *>(sound_event + k_event_id_offset);
        }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wexit-time-destructors"
#pragma clang diagnostic ignored "-Wglobal-constructors"
        std::array<mem::MidHook, 2> g_hooks;
#pragma clang diagnostic pop

        // Anvil SoundEvent post body: tracks the loading state from the
        // events that set it. Runs whether or not the fix is enabled.
        struct TrackLoading {
            [[maybe_unused]] static constexpr std::string_view name = "MusicBoxFix/TrackLoading";

            [[maybe_unused]] static void operator()(mem::Registers &regs) {
                if (regs.rcx == 0) {
                    return;
                }
                const auto id = event_id(regs.rcx);
                if (contains(k_loading_events, id)) {
                    g_loading.store(true, std::memory_order_relaxed);
                } else if (contains(k_ingame_events, id)) {
                    g_loading.store(false, std::memory_order_relaxed);
                }
            }
        };

        // The state graph's call that posts one SoundEvent (rcx). Skipping the
        // call drops that post; the step goes on with the next entry.
        struct GraphPost {
            [[maybe_unused]] static constexpr std::string_view name = "MusicBoxFix/GraphPost";

            [[maybe_unused]] static void operator()(mem::Registers &regs) {
                if (regs.rcx == 0 || !g_loading.load(std::memory_order_relaxed) ||
                    !hooks::registry().enabled<Tag>()) {
                    return;
                }
                const auto id = event_id(regs.rcx);
                if (!contains(k_music_box_events, id)) {
                    return;
                }
                log::get()->info("Syndicate MusicBoxFixHook: dropped music box event {} during load", id);
                regs.rip = g_call_return.load(std::memory_order_relaxed);
            }
        };
    } // namespace

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate MusicBoxFixHook: installing");

        const auto post_site = addrs.anvil_sound_event_post.value();
        const auto call_site = addrs.graph_sound_post_call.value();

        g_call_return.store(call_site + k_call_size, std::memory_order_relaxed);

        auto track = mem::make_hook<TrackLoading>(post_site);
        if (!track) {
            log::get()->error("Syndicate MusicBoxFixHook: post hook failed: {}", track.error());
            return false;
        }
        auto graph = mem::make_hook<GraphPost>(call_site);
        if (!graph) {
            log::get()->error("Syndicate MusicBoxFixHook: graph hook failed: {}", graph.error());
            return false;
        }
        g_hooks.at(0) = std::move(*track);
        g_hooks.at(1) = std::move(*graph);

        log::get()->info("Syndicate MusicBoxFixHook: installed at 0x{:X} and 0x{:X}", post_site, call_site);
        return true;
    }
} // namespace hooks
