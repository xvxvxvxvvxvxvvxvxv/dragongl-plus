/*
 * DRAGON GL - 3D ARCANE ENGINE
 * Copyright (C) 2026 Nicola Taibi
 * License: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "guide.h"
#include "app.h"
#include "ui.h"
#include "scene.h"
#include "audio.h"
#include "hud_internal.h"
#include "settings.h"
#include "platform.h"
#include "map.h"
#include "protocol_plus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ST_WALK, ST_LOOK, ST_BAG, ST_SHOP, ST_STAIRS, ST_FIGHT, ST_DEEPER, ST_COUNT };
#define ST_ALL ((1u << ST_COUNT) - 1u)

static const struct { const char *title, *how; } STEPS[ST_COUNT] = {
    [ST_WALK] = {"Take a few steps", "Press ^8W A S D^0, or click on the ground where you want to go."},
    [ST_LOOK] = {"Look around", "Hold the ^8right mouse button^0 and move the mouse to turn the view. The ^8wheel^0 zooms."},
    [ST_BAG] = {"Open your bag", "Press ^8I^0. Point at a thing to see what it does; click it to use it or put it on. Press ^8I^0 again to close."},
    [ST_SHOP] = {"Visit a shop", "Follow the ^8golden arrow^0 to the potion shop and walk up to the shopkeeper. You have gold to spend: healing potions save lives."},
    [ST_STAIRS] = {"Go down the stairs", "The adventure is below the village. Follow the arrow to the stairs in the square and walk onto them."},
    [ST_FIGHT] = {"Defeat a monster", "^8Click a monster^0: you walk up to it and keep attacking. ^8Space^0 attacks the nearest one."},
    [ST_DEEPER] = {"Find the way down", "Every floor has one staircase down. Look for its ^8beam of golden light^0 in the dark."},
};

static unsigned g_done = ST_ALL;
static double g_done_time = -100;   /*when the last step was completed*/
static int g_last_done = -1;
static int g_from_x, g_from_y;
static float g_look_yaw;
static bool g_look_armed, g_walk_armed;
static char g_owner[32];
static int g_tomb_x, g_tomb_y, g_tomb_floor; /*floor 0 = no tombstone*/

static void guide_path(char *out, size_t cap) {
    char dir[900];
    if (!plat_user_dir(dir, sizeof(dir))) snprintf(dir, sizeof(dir), ".");
    snprintf(out, cap, "%s/guide_%s.txt", dir, g_owner);
}

static void guide_save(void) {
    char p[1000];
    guide_path(p, sizeof(p));
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%u %d %d %d\n", g_done, g_tomb_floor, g_tomb_x, g_tomb_y);
    fclose(f);
}

void guide_begin(bool new_hero) {
    snprintf(g_owner, sizeof(g_owner), "%s", g_my_name);
    g_walk_armed = g_look_armed = false;
    g_last_done = -1;
    g_done = ST_ALL;
    g_tomb_floor = 0;
    if (new_hero) {
        g_done = 0;
        guide_save();
        return;
    }
    char p[1000];
    guide_path(p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f) return; /*a hero from before the guide knows the ropes*/
    if (fscanf(f, "%u %d %d %d", &g_done, &g_tomb_floor, &g_tomb_x, &g_tomb_y) != 4) {
        g_done = ST_ALL;
        g_tomb_floor = 0;
    }
    fclose(f);
    g_done &= ST_ALL;
}

void guide_restart(void) {
    g_done = 0;
    g_last_done = -1;
    g_walk_armed = g_look_armed = false;
    g_settings.show_hints = true;
    guide_save();
}

bool guide_tomb(int *x, int *y, int *floor) {
    if (g_tomb_floor <= 0) return false;
    if (x) *x = g_tomb_x;
    if (y) *y = g_tomb_y;
    if (floor) *floor = g_tomb_floor;
    return true;
}

bool guide_running(void) { return g_settings.show_hints && g_done != ST_ALL; }

static int current(void) {
    if (!guide_running()) return -1;
    for (int i = 0; i < ST_COUNT; i++)
        if (!(g_done & (1u << i))) return i;
    return -1;
}

static void complete(int step) {
    if (g_done & (1u << step)) return;
    bool shown = current() == step;
    g_done |= 1u << step;
    guide_save();
    if (!shown) return;
    g_last_done = step;
    g_done_time = g_app.time;
    audio_sfx(SFX_PICKUP, 0.7f, 0);
    if (g_done == ST_ALL) ui_toast("You know the basics now. The rest is up to you! (H opens the guide)", COL_GOLD);
}

void guide_event(const ClientEvent *e) {
    if (e->kind == CEV_SHOP_OPEN) complete(ST_SHOP);
    else if (e->kind == CEV_FLOOR_CHANGE && e->value > 0) {
        /*whoever is down here has seen the village*/
        for (int i = 0; i <= ST_STAIRS; i++) complete(i);
        if (e->value > 1) complete(ST_DEEPER);
    } else if (e->kind == CEV_SERVER && e->ev.type == GEV_KILL && e->ev.src_id == g_app.snap->my_entity_id)
        complete(ST_FIGHT);
    else if (e->kind == CEV_SERVER && e->ev.type == GEV_PLAYER_DIED && e->ev.dst_id == g_app.snap->my_entity_id) {
        g_tomb_floor = e->ev.value;
        g_tomb_x = e->ev.x;
        g_tomb_y = e->ev.y;
        guide_save();
    }
}

/*The tombstone is gone once the hero stands where it was and sees none.*/
static void watch_tomb(void) {
    const FrameSnapshot *s = g_app.snap;
    static double since;
    bool here = g_tomb_floor > 0 && s->my_floor == g_tomb_floor && abs(s->my_x - g_tomb_x) <= 3 && abs(s->my_y - g_tomb_y) <= 3;
    for (int i = 0; here && i < CLIENT_MAX_ENTITIES; i++) {
        const Entity *e = &s->entities[i];
        if (e->active && e->is_tombstone && abs(e->x - g_tomb_x) <= 1 && abs(e->y - g_tomb_y) <= 1) here = false;
    }
    if (!here) since = g_app.time;
    else if (g_app.time - since > 1.5) {
        g_tomb_floor = 0;
        guide_save();
    }
}

static void watch(void) {
    watch_tomb();
    const FrameSnapshot *s = g_app.snap;
    int st = current();
    if (st == ST_WALK) {
        if (!g_walk_armed) { g_walk_armed = true; g_from_x = s->my_x; g_from_y = s->my_y; }
        if (abs(s->my_x - g_from_x) + abs(s->my_y - g_from_y) >= 3) complete(ST_WALK);
    } else if (st == ST_LOOK) {
        if (!g_look_armed) { g_look_armed = true; g_look_yaw = scene_cam_yaw(); }
        if (fabsf(scene_cam_yaw() - g_look_yaw) > 0.35f || ui_input()->wheel != 0) complete(ST_LOOK);
    } else if (st == ST_BAG && (g_app.windows & WIN_INVENTORY)) complete(ST_BAG);
}

/*The stairs down of this floor, if the hero has seen them or their light.*/
static bool stairs_down(int *x, int *y) {
    const FrameSnapshot *s = g_app.snap;
    static int cx = -1, cy = -1, floor = -1;
    static uint32_t ver;
    if (floor != s->my_floor || ver != s->map_version) {
        floor = s->my_floor;
        ver = s->map_version;
        cx = cy = -1;
        for (int j = 0; j < MAP_HEIGHT && cx < 0; j++)
            for (int i = 0; i < MAP_WIDTH; i++)
                if (s->map[j][i] == VOXEL_STAIRS_DOWN) { cx = i; cy = j; break; }
    }
    if (cx < 0) return false;
    int dx = cx - s->my_x, dy = cy - s->my_y;
    if (!scene_tile_explored(cx, cy) && dx * dx + dy * dy > 46 * 46) return false;
    *x = cx;
    *y = cy;
    return true;
}

static bool nearest_foe(int *x, int *y) {
    const FrameSnapshot *s = g_app.snap;
    int best = 1 << 30;
    for (int i = 0; i < CLIENT_MAX_ENTITIES; i++) {
        const Entity *e = &s->entities[i];
        if (!e->active || e->id == s->my_entity_id || e->is_player || e->is_merchant || e->is_tombstone || e->kind == KIND_CHEST || e->kind == KIND_GOLD) continue;
        int dx = e->x - s->my_x, dy = e->y - s->my_y, d = dx * dx + dy * dy;
        if (d < best) { best = d; *x = e->x; *y = e->y; }
    }
    return best < 1 << 30;
}


static bool guardian_alive(int f) { return f > 0 && f % 10 == 0 && !(g_bosses_defeated & (1u << (f / 10 - 1))); }

bool guide_target(int *x, int *y) {
    if (!g_settings.show_hints || g_app.dead) return false;
    int st = current(), f = g_app.snap->my_floor;
    if (g_tomb_floor > 0 && f == g_tomb_floor) {
        *x = g_tomb_x;
        *y = g_tomb_y;
        return true;
    }
    if (g_tomb_floor > f && !guardian_alive(f)) return stairs_down(x, y);
    if (st == ST_SHOP && f == 0) {
        CityBuilding b = city_building(1); /*The Bubbling Cauldron: potions*/
        *x = b.x + b.size / 2;
        *y = b.y + b.size / 2;
        return true;
    }
    if (st == ST_FIGHT && f > 0 && nearest_foe(x, y)) return true;
    if (st >= 0 && st < ST_STAIRS) return false;
    if (st < 0 && f == 0 && g_max_floor > 0) return false; /*at home: no hurry*/
    if (guardian_alive(f)) return false;
    return stairs_down(x, y);
}

void guide_go(void) {
    int x, y;
    if (guide_target(&x, &y) && app_walk_to(x, y)) return;
    if (g_app.snap->my_floor > 0) app_explore();
    else ui_toast("Nowhere to go right now.", COL_TEXT_DIM);
}

/*What to do now, once the first steps are behind.*/
static void objective(char *line, size_t cap) {
    int f = g_app.snap->my_floor;
    if (guardian_alive(f)) snprintf(line, cap, "A powerful Guardian blocks the stairs of floor %d. Defeat it to go on.", f);
    else if (g_status_icons & (1u << 11)) snprintf(line, cap, "You can learn new spells: take your books to the temple of your class, in the village.");
    else if (f == 0 && g_max_floor == 0) snprintf(line, cap, "Buy what you need in the shops, then take the stairs in the village square.");
    else if (f == 0) snprintf(line, cap, "Rest and trade. The stairs in the square lead back down: your deepest floor is %d.", g_max_floor);
    else snprintf(line, cap, "Find the stairs down to floor %d: look for the beam of golden light.", f + 1);
}

void guide_draw(float x, float y, float w) {
    watch();
    char line[256], head[48];
    const char *title = NULL;
    int st = current();
    float flash = clampf(1.0f - (float)(g_app.time - g_done_time) * 0.55f, 0, 1);
    const FrameSnapshot *s = g_app.snap;
    bool hurt = s->max_hp > 0 && s->hp > 0 && s->hp * 100 < s->max_hp * 40 && s->my_floor > 0;
    if (hurt && g_settings.show_hints) { /*nothing matters more*/
        int slot = hud_potion_slot();
        snprintf(head, sizeof(head), "You are hurt!");
        title = "Heal before you fight on";
        if (slot >= 0) snprintf(line, sizeof(line), "Press ^8%d^0 to drink the healing potion on your belt.", slot + 1);
        else snprintf(line, sizeof(line), "No potion on your belt. Press ^8F^0 to pray when your health is very low, press ^8R^0 to rest, or go back up to the village.");
    } else if (g_tomb_floor > 0) {
        snprintf(head, sizeof(head), "Get your things back");
        if (s->my_floor == g_tomb_floor)
            snprintf(line, sizeof(line), "Your tombstone is on this floor and your ghost guards it. Get next to the ghost and press ^8F^0.");
        else snprintf(line, sizeof(line), "Your things lie on ^8floor %d^0, where you fell. They wait there for one day.", g_tomb_floor);
        st = -1;
    } else if (st >= 0) {
        int n = 0;
        for (int i = 0; i < ST_COUNT; i++) n += (g_done >> i) & 1;
        snprintf(head, sizeof(head), "First steps  %d / %d", n + 1, ST_COUNT);
        title = STEPS[st].title;
        snprintf(line, sizeof(line), "%s", STEPS[st].how);
    } else {
        snprintf(head, sizeof(head), "What to do");
        objective(line, sizeof(line));
    }
    int tx, ty;
    bool there = !hurt && guide_target(&tx, &ty) && scene_tile_explored(tx, ty) && (abs(tx - s->my_x) > 2 || abs(ty - s->my_y) > 2 || (tx == s->my_x && ty == s->my_y));
    bool go = there || (!hurt && s->my_floor > 0 && g_settings.show_hints);
    float th = ui_text_wrap_height(FONT_BODY, 16, w - 28, line, 21);
    float h = 36 + (title ? 26 : 0) + th + (st >= 0 && !hurt ? 18 : 6) + (go ? 40 : 0);
    ui_block(x, y, w, h);
    ui_rrect_grad(x, y, w, h, 9, UIC(26, 22, 30, 224), UIC(12, 10, 14, 214));
    uint32_t edge = hurt ? COL_RED : ui_lerp_color(UIC(176, 138, 70, 220), UIC(140, 240, 150, 255), flash);
    ui_rrect_line(x, y, w, h, 9, 1.3f + flash * 1.5f, edge);
    ui_text(FONT_TITLE, 15, x + 14, y + 9, head, hurt ? COL_RED : COL_GOLD, ALIGN_LEFT);
    if (st >= 0 && !hurt) {
        bool hov = ui_hover(x + w - 58, y + 6, 48, 20);
        ui_text(FONT_BODY, 14, x + w - 14, y + 9, "Skip", hov ? COL_TEXT : COL_TEXT_FAINT, ALIGN_RIGHT);
        if (hov) ui_tooltip("Skip the first steps", "You can start them again from the settings.");
        if (ui_clicked(x + w - 58, y + 6, 48, 20, 0)) { g_done = ST_ALL; guide_save(); }
    }
    float cy = y + 34;
    if (title) {
        ui_text(FONT_BOLD, 18, x + 14, cy, title, COL_TEXT, ALIGN_LEFT);
        cy += 26;
    }
    ui_text_wrap(FONT_BODY, 16, x + 14, cy, w - 28, line, COL_TEXT_DIM, 21);
    cy += th;
    if (go) {
        if (ui_button(g_app.exploring ? "Exploring... (any key stops)" : there ? "Take me there  (V)" : "Explore for me  (V)", x + 14, cy + 6, w - 28, 30, BTN_NORMAL)) guide_go();
        cy += 40;
    }
    if (st >= 0 && !hurt)
        for (int i = 0; i < ST_COUNT; i++) {
            float dx = x + 20 + (float)i * 17;
            bool done = (g_done >> i) & 1;
            ui_circle(dx, cy + 9, i == st ? 5.0f : 4.0f, done ? COL_GREEN : i == st ? COL_GOLD : UIC(80, 72, 66, 255));
        }
}
