// language: C++, file: ragebot.hpp, target: Windows 11 / MSVC
#pragma once
#define NOMINMAX
#include <windows.h>
#include <vector>
#include <cmath>
#include <algorithm>
#include "../sdk/entity.hpp"
#include "../sdk/players.hpp"
#include "../sdk/math.hpp"
#include "../sdk/input.hpp"
#include "../sdk/log.hpp"
#include "../config.hpp"

namespace features {

struct target_t {
    entity_t ent;
    vec3 aim_pos{};
    float fov = 999.f;
    float dist = 999999.f;
};

inline bool is_visible(const vec3& from, const vec3& to) {
    (void)from; (void)to;
    return true;
}

inline vec3 get_eye_pos(const entity_t& local) {
    const vec3 o = local.origin();
    if (o.length_sqr() < 1.f) return {};
    return o + local.eye_offset();
}

// Refresh the expensive controller/pawn enumeration at 50 Hz; bone positions
// are still read fresh on every aim iteration.
inline const std::vector<player_t>& get_aim_player_cache(const entity_t& local) {
    static std::vector<player_t> players;
    static ULONGLONG last_refresh = 0;
    const ULONGLONG now = GetTickCount64();
    if (players.empty() || now - last_refresh >= 20) {
        players = collect_players(local);
        last_refresh = now;
    }
    return players;
}

inline target_t evaluate_target(const entity_t& local, const qangle& view,
                                const vec3& shoot_from, const std::vector<player_t>& players,
                                float* out_closest = nullptr) {
    target_t best{};
    if (out_closest) *out_closest = 999.f;

    for (const auto& p : players) {
        const entity_t& ent = p.pawn;
        if (!ent.valid() || ent.base == local.base) continue;
        if (g_cfg.team_check && !ent.is_enemy(local)) continue;
        if (!ent.alive()) continue;

        const vec3 head = ent.aim_head_pos();
        if (head.length_sqr() < 1.f) continue;
        if (g_cfg.visible_only && !is_visible(shoot_from, head)) continue;

        const float dist = (ent.origin() - local.origin()).length();
        const float fov = get_fov(view, calc_angle(shoot_from, head));
        if (out_closest && fov < *out_closest) *out_closest = fov;
        if (fov > g_cfg.rage_fov) continue; // hard acquisition boundary

        const bool better = !best.ent.valid() ||
            (g_cfg.closest_first ? dist < best.dist : fov < best.fov);
        if (better) {
            best.ent = ent;
            best.aim_pos = head; // retain this exact sample; do not re-read below
            best.fov = fov;
            best.dist = dist;
        }
    }
    return best;
}

inline void run_ragebot() {
    static uintptr_t locked_target = 0;
    static DWORD last_log = 0;

    if (!g_cfg.rage_enabled || !input::is_held(g_cfg.aim_key)) {
        locked_target = 0;
        return;
    }

    const entity_t local = get_local_player();
    if (!local.valid() || !local.alive()) {
        locked_target = 0;
        return;
    }

    const vec3 shoot_from = get_eye_pos(local);
    if (shoot_from.length_sqr() < 1.f) {
        locked_target = 0;
        return;
    }

    const qangle view = g_mem.get_view_angles();
    const auto& players = get_aim_player_cache(local);
    target_t target{};

    // Keep the current pawn while it remains valid and inside the configured FOV.
    // This prevents nearest-target recalculation from bouncing between players.
    if (locked_target) {
        for (const auto& p : players) {
            if (p.pawn.base != locked_target) continue;
            const entity_t& ent = p.pawn;
            if (!ent.valid() || !ent.alive() ||
                (g_cfg.team_check && !ent.is_enemy(local))) break;

            const vec3 head = ent.aim_head_pos();
            if (head.length_sqr() < 1.f) break;
            if (g_cfg.visible_only && !is_visible(shoot_from, head)) break;

            const float fov = get_fov(view, calc_angle(shoot_from, head));
            if (fov <= g_cfg.rage_fov) {
                target.ent = ent;
                target.aim_pos = head;
                target.fov = fov;
                target.dist = (ent.origin() - local.origin()).length();
            }
            break;
        }
    }

    // Acquire only when there is no valid lock. FOV remains a hard limit.
    if (!target.ent.valid()) {
        locked_target = 0;
        float closest = 999.f;
        target = evaluate_target(local, view, shoot_from, players, &closest);
        if (!target.ent.valid()) {
            const DWORD now = GetTickCount();
            if (now - last_log > 1000) {
                last_log = now;
                char buf[128];
                sprintf_s(buf, "aim held: no target inside fov=%.1f closest=%.1f", g_cfg.rage_fov, closest);
                LOG(buf);
            }
            return;
        }
        locked_target = target.ent.base;
    }

    // Use the same head sample used for FOV validation and target selection.
    qangle aim = calc_angle(shoot_from, target.aim_pos);
    aim.normalize();
    const bool wrote = g_mem.set_view_angles(aim);

    const DWORD now = GetTickCount();
    if (now - last_log > 1000) {
        last_log = now;
        char buf[192];
        sprintf_s(buf, "aim lock=0x%llX wrote=%d fov=%.2f head=(%.1f,%.1f,%.1f)",
            (unsigned long long)locked_target, wrote ? 1 : 0, target.fov,
            target.aim_pos.x, target.aim_pos.y, target.aim_pos.z);
        LOG(buf);
    }
}

} // namespace features
