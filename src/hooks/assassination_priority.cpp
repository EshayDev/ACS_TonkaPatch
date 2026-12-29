#include "hooks/assassination_priority.hpp"

#include <cstdint>

#include <atomic>
#include <string_view>
#include <vector>

#include <Windows.h>

#include "logger.hpp" // IWYU pragma: keep

#include "game/character.hpp"

#include "hooks/hooks.hpp"

namespace hooks {
    namespace {
        using Tag = game::AssassinationPriorityHook;
        namespace chr = game::character;

        // Condition descriptors: hash, callback index; any nesting level.
        constexpr std::uint32_t k_cond_hash  = 0xAE8412B6;
        constexpr std::uint32_t k_cond_index = 91;
        constexpr std::int32_t  k_ground_normal = 5;
        // Frames to walk up from the callback looking for the dispatcher.
        constexpr unsigned k_max_frames = 12;

        using ConditionFn = void (*)(void *node, std::uint8_t *out, bool flag, unsigned type);

        ConditionFn    g_original      = nullptr;
        std::uintptr_t g_dispatch_ret  = 0;
        std::uintptr_t g_check_ret_a   = 0;
        std::uintptr_t g_check_ret_b   = 0;
        std::atomic<bool> g_reported {false};

        // The Human the condition node belongs to: the node itself, or one of its parents.
        auto owner_of(std::uintptr_t node) -> std::uintptr_t {
            if (chr::role(node) != 0) {
                return node;
            }
            const auto *parents = *reinterpret_cast<std::uintptr_t *const *>(node + 0x28);
            const auto  count   = *reinterpret_cast<const std::uint16_t *>(node + 0x32);
            if (parents == nullptr || count > 64) {
                return 0;
            }
            for (std::uint16_t i = 0; i < count; ++i) {
                if (chr::role(parents[i]) != 0) { // NOLINT
                    return parents[i];             // NOLINT
                }
            }
            return 0;
        }

        auto on_normal_ground(std::uintptr_t human, std::uint32_t role) -> bool {
            if (chr::role(human) != role) {
                return false;
            }
            const auto g = chr::graph_of(human);
            return g && *reinterpret_cast<const std::int32_t *>(g->values + chr::k_off_ground) == k_ground_normal;
        }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wlanguage-extension-token"
        // Walks the stack: was this asked by the dispatcher (whose frame holds the
        // attacking entity in r14) on behalf of an assassination check?
        auto assassination_attacker() -> std::uintptr_t {
            CONTEXT ctx {};
            RtlCaptureContext(&ctx);
            std::uintptr_t attacker      = 0;
            bool           dispatcher    = false;
            bool           assassination = false;
            __try {
                for (unsigned frame = 0; frame < k_max_frames && ctx.Rip != 0 && ctx.Rsp != 0; ++frame) {
                    if (ctx.Rip == g_dispatch_ret) {
                        dispatcher = true;
                        attacker   = ctx.R14;
                    }
                    assassination |= ctx.Rip == g_check_ret_a || ctx.Rip == g_check_ret_b;
                    DWORD64 image_base = 0;
                    if (auto *entry = RtlLookupFunctionEntry(ctx.Rip, &image_base, nullptr); entry != nullptr) {
                        PVOID   handler_data = nullptr;
                        DWORD64 establisher  = 0;
                        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, ctx.Rip, entry, &ctx, &handler_data,
                                         &establisher, nullptr);
                    } else {
                        ctx.Rip = *reinterpret_cast<DWORD64 *>(ctx.Rsp);
                        ctx.Rsp += 8;
                    }
                }
                if (attacker != 0 &&
                    (*reinterpret_cast<const std::uint32_t *>(attacker + chr::k_entity_role) & 7U) != chr::k_role_player) {
                    attacker = 0;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                attacker = 0;
            }
            return dispatcher && assassination ? attacker : 0;
        }

        auto owner_of_guarded(std::uintptr_t node) -> std::uintptr_t {
            __try {
                return owner_of(node);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return 0;
            }
        }
#pragma clang diagnostic pop

        void condition(void *node, std::uint8_t *out, bool flag, unsigned type) {
            g_original(node, out, flag, type);
            if (type != 1 || flag || !hooks::registry().enabled<Tag>()) {
                return;
            }
            const auto attacker = assassination_attacker();
            if (attacker == 0) {
                return;
            }
            const auto player = chr::human_of(attacker);
            const auto target = owner_of_guarded(reinterpret_cast<std::uintptr_t>(node));
            if (on_normal_ground(player, chr::k_role_player) && on_normal_ground(target, chr::k_role_npc)) {
                *out = 0;
                if (!g_reported.exchange(true, std::memory_order_relaxed)) {
                    log::get()->info("Syndicate AssassinationPriorityHook: assassination given priority");
                }
            }
        }
    } // namespace

    auto HookTraits<Tag>::install(const Addrs &addrs) -> bool {
        log::get()->trace("Syndicate AssassinationPriorityHook: installing");
        if (!chr::resolve(addrs)) {
            return false;
        }
        const auto fn  = addrs.condition_true.value();
        g_original     = reinterpret_cast<ConditionFn>(fn);
        g_dispatch_ret = addrs.assassin_dispatch_ret.value();
        g_check_ret_a  = addrs.assassin_check_ret_a.value();
        g_check_ret_b  = addrs.assassin_check_ret_b.value();

        const auto descs = chr::find_descriptors(k_cond_hash, k_cond_index, -1, fn);
        if (descs.empty()) {
            log::get()->error("Syndicate AssassinationPriorityHook: no condition descriptors found");
            return false;
        }
        if (!chr::swap_descriptors(descs, fn, reinterpret_cast<std::uintptr_t>(&condition))) {
            log::get()->error("Syndicate AssassinationPriorityHook: a descriptor changed under us, rolled back");
            return false;
        }
        const auto dropped = chr::invalidate_callback_caches(k_cond_index, false);
        log::get()->info("Syndicate AssassinationPriorityHook: {} condition descriptors, {} caches refreshed",
                         descs.size(),
                         dropped);
        return true;
    }
} // namespace hooks
