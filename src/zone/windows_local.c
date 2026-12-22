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
 * The zone a Windows machine's settings mean.
 *
 * Built and tested on every platform: local.c asks Windows, and everything that
 * can be decided without asking is here.
 */

#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/macros.h>
#include <ghoti.io/chron/zone.h>
#include <stdio.h>

#include "../core/core_internal.h"
#include "zone_internal.h"

/**
 * Copy UTF-16 that ought to be ASCII. The mapping's names and territories all
 * are, so text that is not, or has no end, is in no row of it.
 *
 * @return Whether the whole of it was ASCII and terminated.
 */
static bool to_ascii(const uint16_t * units, size_t capacity, char * out) {
  for (size_t i = 0; i < capacity; i++) {
    if (units[i] > 0x7F) {
      return false;
    }
    out[i] = (char)units[i];
    if (units[i] == 0) {
      return true;
    }
  }
  return false;
}

/** The zone that is at one offset for ever, named where the tzdb names it. */
static GCHRON_Result standard_time_zone(GCHRON_ZoneDb * db, int32_t offset_sec,
    const GCHRON_Zone ** out) {
  /* The tzdb's names count hours to the west, from Etc/GMT-14 to Etc/GMT+12. */
  if (offset_sec % 3600 == 0 && offset_sec >= -12 * 3600
      && offset_sec <= 14 * 3600) {
    char id[16];
    GCHRON_Result result;
    if (offset_sec == 0) {
      snprintf(id, sizeof(id), "Etc/GMT");
    }
    else {
      snprintf(id, sizeof(id), "Etc/GMT%+d", (int)(-offset_sec / 3600));
    }
    result = gchron_zonedb_zone(db, id, out);
    if (result != GCHRON_ERR_UNSUPPORTED) {
      return result;
    }
  }
  return gchron_zonedb_fixed(db, offset_sec, out);
}

GCHRON_Result gchron_windows_local_zone(GCHRON_ZoneDb * db,
    const GCHRON_WindowsSettings * settings, const GCHRON_Zone ** out,
    GCHRON_Error * err) {
  char name[GCHRON_WINDOWS_NAME_UNITS];
  char territory[GCHRON_WINDOWS_TERRITORY_UNITS];
  const char * id = NULL;
  const GCHRON_Zone * zone = NULL;
  GCHRON_Result result;

  if (settings->key_name[0] == 0) {
    return gchron_fail(err, GCHRON_ERR_UNSUPPORTED,
        GCHRON_DIAG_LOCAL_ZONE_ABSENT, 0, 0);
  }
  if (to_ascii(settings->key_name, GCHRON_WINDOWS_NAME_UNITS, name)) {
    id = gchron_windows_zones_lookup(name,
        to_ascii(settings->territory, GCHRON_WINDOWS_TERRITORY_UNITS, territory)
            ? territory
            : NULL);
  }
  if (id == NULL) {
    return gchron_fail(err, GCHRON_ERR_RANGE, GCHRON_DIAG_LOCAL_ZONE_UNKNOWN, 0,
        0);
  }
  result = gchron_zonedb_zone(db, id, &zone);
  if (result != GCHRON_OK) {
    return gchron_fail(err, result,
        result == GCHRON_ERR_UNSUPPORTED ? GCHRON_DIAG_ZONE_NOT_FOUND
                                         : GCHRON_DIAG_NONE,
        0, 0);
  }

  if (settings->daylight_disabled) {
    const int64_t offset = -(int64_t)settings->standard_bias_min * 60;
    GCHRON_ZoneInfo info;
    GCHRON_Transition next;
    /* Windows sets the flag for zones with no daylight time too, and those are
     * better kept: they have a name and a history. */
    const bool settled = gchron_zone_offset_at(zone, settings->now, &info)
            == GCHRON_OK
        && info.offset_sec == offset
        && gchron_zone_next_transition(zone, settings->now, &next)
            == GCHRON_ERR_UNSUPPORTED;
    if (!settled) {
      if (offset <= -86400 || offset >= 86400) {
        return gchron_fail(err, GCHRON_ERR_IO,
            GCHRON_DIAG_LOCAL_ZONE_UNREADABLE, 0, 0);
      }
      result = standard_time_zone(db, (int32_t)offset, &zone);
      if (result != GCHRON_OK) {
        return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
      }
    }
  }
  *out = zone;
  return GCHRON_OK;
}
