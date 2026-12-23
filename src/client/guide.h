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

/*The guide of the first steps: what to do now, how, and where. It walks a
 * new player through moving, trading, descending and fighting, then keeps
 * showing the current objective and the way to it.*/
#ifndef GUIDE_H
#define GUIDE_H

#include "client_state.h"

void guide_begin(bool new_hero);         /*a hero entered the world*/
void guide_event(const ClientEvent *e);
void guide_draw(float x, float y, float w);
/*Where the golden arrow points (tile), false = nowhere.*/
bool guide_target(int *x, int *y);
void guide_go(void);                     /*walk to the target*/
void guide_restart(void);
/*Where the hero's belongings lie since the last fall; false = nowhere.*/
bool guide_tomb(int *x, int *y, int *floor);
bool guide_running(void);                /*still in the first steps*/

#endif
