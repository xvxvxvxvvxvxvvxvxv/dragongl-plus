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
/*Props of the world (scene_props.c), placed by scene_world.c.*/
#ifndef SCENE_PROPS_H
#define SCENE_PROPS_H

#include "scene_internal.h"

void prop_tree(Mesh *m, float x, float z, uint32_t seed, bool detail);
void prop_pine(Mesh *m, float x, float z, uint32_t seed, bool detail);
void prop_bush(Mesh *m, float x, float z, uint32_t seed, uint32_t col);
void prop_grass(Mesh *m, float x, float z, uint32_t seed, int cards, float height, uint32_t tint);
void prop_flowers(Mesh *m, float x, float z, uint32_t seed);
void prop_mushrooms(Mesh *m, float x, float z, uint32_t seed);
/*n stones, the first of radius size*/
void prop_rocks(Mesh *m, float x, float z, uint32_t seed, float size, int n, int layer, uint32_t col, bool moss);
void prop_column(Mesh *m, float x, float z, float h, int layer, uint32_t col, int flags);
void prop_crystal(Mesh *m, float x, float z, uint32_t seed, uint32_t col, float size);
/*Both return where the flame is. A torch hangs from a wall whose normal is
 * (nx, nz).*/
v3 prop_lamp(Mesh *m, float x, float z, float yaw);
v3 prop_torch(Mesh *m, v3 wall, float nx, float nz);
void prop_banner(Mesh *m, v3 wall, float nx, float nz, uint32_t col, float w, float h, float top, int flags);
void prop_barrel(Mesh *m, float x, float z, uint32_t seed);
void prop_crate(Mesh *m, float x, float y, float z, uint32_t seed);
void prop_bench(Mesh *m, float x, float z, float yaw);
void prop_bones(Mesh *m, float x, float z, uint32_t seed);
void prop_door(Mesh *m, float x, float z, bool ns, bool closed, bool arch);
void prop_stairs(Mesh *m, float x, float z, int dir, bool down);
void prop_building(Mesh *m, const CityBuilding *b, uint32_t seed, bool door_closed);
void prop_roof(Mesh *m, const CityBuilding *b, uint32_t seed, float alpha);

#endif
