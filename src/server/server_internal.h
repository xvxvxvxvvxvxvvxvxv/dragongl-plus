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

#ifndef SERVER_INTERNAL_H
#define SERVER_INTERNAL_H

#include "net.h"
#include "server_entities.h"
#include "server_net.h"
#include "server_world.h"
#include "server.h"
#include "items.h"
#include "rules.h"
#include "combat_log.h"
#include "game.h"
#include "protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

/*The world runs in real time: there is no global tick. Every creature,
 * character and cloud has its own clocks (server_world.c, "Real time"),
 * and what one does is told to the clients the moment it happens.
 *
 * BEAT_MS only gives the unit of the durations written in the data and in
 * the rules ("3 rounds"): a round is 200 ms, counted by each creature from
 * its own start. A game day is 1440 rounds = 4.8 minutes.*/
#define BEAT_MS            200LL
/*A duration of the rules in real time, for the messages to the players.*/
#define beats_text(buf, cap, rounds) duration_text((buf), (cap), (long long)(rounds) * BEAT_MS)
#define BEATS_TEXT(rounds)           beats_text((char[32]){0}, 32, (rounds))
/*The world never jumps ahead by more than this after a stall.*/
#define MAX_CATCHUP_MS     1000LL
/*How often the main loop lets time pass: well under a frame of a client,
 * so nothing a creature does waits for a visible moment.*/
#define WORLD_STEP_MS      10

// Global constants
/*Population/respawn tuning, defined only here: do not redefine them
 * anywhere else.*/
#define RESPAWN_TICKS       120 //rounds: 24 s
#define DENSITY_CHECK       50  //every N global rounds
#define DENSITY_MIN_PCT     40  //emergency spawn if < 40% active
#define RESPAWN_TRAPS_TICKS 300 //rounds: 1 min
/*% chance that a kill will generate a loot item*/
#define LOOT_DROP_CHANCE 60

// Tombstone system
Tombstone *tombstone_create(Game *game, Client *c);
void tombstone_list(Game *game, Client *c);
bool tombstone_pickup(Game *game, Client *c);
/*'retrieve': what the player's own tombstone on his floor holds, wherever
 * it lies; false (and nothing said) if he has none there.*/
bool tombstone_recover_own(Game *game, Client *c);
/*cmd_items.c: the player's own ghost (by its name), and laying it to rest
 * with what the tombstone holds ('retrieve', or a step into it).*/
bool ghost_is_of(const NPC *n, const Client *c);
void ghost_retrieve(Game *game, Client *c, NPC *ghost);
void tombstone_save(const Tombstone *t);
void tombstone_load_all(Game *game);

/*Queue a MSG_AUTH_FAIL for the client on `sock`.*/
void send_auth_fail(int sock, const char *reason);
/*Structured events for the floating combat text (CombatEventKind).*/
void send_combat_event(int sock, int kind, int entity_id, int amount);
bool send_welcome(int sock, const MsgWelcome *m);
void send_time_sync(int sock, const MsgTimeSync *m);
void send_tombstone_remove(int sock, int entity_id);
void print_merchant_inventory(Client *c, const MerchantData *shop);
void handle_boss_death(Game *game, Client *c, NPC *boss);
/*NULL-safe display name for NPC messages/logs: custom_name (ghosts,
 * summons, dominated) > template name > archetype fallback. NEVER
 * dereference n->template->name directly: gold piles, chests and
 * summoned elementals have template==NULL and crashed the server.*/
const char *npc_name(const NPC *n);
/*Respawn a dead player in town (floor 0, next to center): clears the
 * old floor's grid cell, registers the new one, and re-syncs the
 * client (state + map chunk + nearby entities). Use at EVERY death
 * site instead of setting hp/floor_id/x/y by hand (which leaked the
 * entity_grid and left the client showing the dungeon).*/
void player_respawn_town(Game *game, Client *c);

#endif // SERVER_INTERNAL_H
