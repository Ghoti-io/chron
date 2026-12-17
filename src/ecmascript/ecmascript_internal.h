/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Chron.
 *
 * Ghoti.io Chron is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Chron is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * What the ECMAScript parser and writers share: the names and the offset cut
 * to minutes.
 */

#ifndef GHOTI_IO_GCHRON_SRC_ECMASCRIPT_INTERNAL_H
#define GHOTI_IO_GCHRON_SRC_ECMASCRIPT_INTERNAL_H

#include <ghoti.io/chron/macros.h>
#include <stdint.h>

/** Weekday names, ISO-indexed from 1 = Monday. */
static const char * const GCHRON_ES_DAYS[8] = {
  "", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"
};

/** Month names, indexed from 1. */
static const char * const GCHRON_ES_MONTHS[13] = {
  "", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct",
  "Nov", "Dec"
};

/**
 * The offset TimeZoneString writes: whole minutes, cut toward zero. A
 * negative offset under a minute is zero minutes and still negative.
 */
static inline int32_t gchron_es_offset_minutes(int32_t offset_sec) {
  return offset_sec / 60;
}

#endif // GHOTI_IO_GCHRON_SRC_ECMASCRIPT_INTERNAL_H
