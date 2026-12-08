// Ante-Millennium Operating System - antem_inttypes
// Copyright (C) 2026  Alberto Sanfelice

// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; version 2
// of the License.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program; if not, see
// <https://www.gnu.org/licenses/>.


// Tipi interi a grandezza fissa (Standard C99)

#ifndef _ANTEM_INTTYPES_H
#define _ANTEM_INTTYPES_H

// --- Interi esatti a 8-bit ---
typedef __INT8_TYPE__ int8_t;
typedef __UINT8_TYPE__ uint8_t;

// --- Interi esatti a 16-bit ---
typedef __INT16_TYPE__ int16_t;
typedef __UINT16_TYPE__ uint16_t;

// --- Interi esatti a 32-bit ---
typedef __INT32_TYPE__ int32_t;
// Nota: Abbiamo già definito uint32_t in stdio.h in passato. 
// Per evitare conflitti se includiamo entrambi, GCC ci perdona 
// la doppia definizione solo se è identica.
typedef __UINT32_TYPE__ uint32_t; // stesso tipo del <stdint.h> di gcc: cosi' le app possono includere gfx.h

// --- Interi esatti a 64-bit ---
typedef __INT64_TYPE__ int64_t;
typedef __UINT64_TYPE__ uint64_t;

// --- Interi grandi quanto un puntatore in memoria (32-bit per noi) ---
typedef __INTPTR_TYPE__ intptr_t;
typedef __UINTPTR_TYPE__ uintptr_t;

#endif