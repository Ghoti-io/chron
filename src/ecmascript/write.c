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
 * The strings ECMAScript's Date writes, over the whole time-value range.
 *
 * Reference: ECMA-262 17th edition sections 21.4.4.35 to 21.4.4.43.
 */

#include <ghoti.io/chron/civil.h>
#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/ecmascript.h>
#include <ghoti.io/chron/instant.h>
#include <ghoti.io/chron/macros.h>
#include <ghoti.io/chron/zone.h>
#include <stdio.h>
#include <string.h>

#include "../core/core_internal.h"
#include "ecmascript_internal.h"

/** A time value split into the fields the strings are made of. */
typedef struct Fields {
  GCHRON_Date date;
  int weekday;
  int hour;
  int minute;
  int second;
  int millis;
} Fields;

/** The milliseconds of @p instant, rounded down, if it is a time value. */
static GCHRON_Result time_value(const GCHRON_Instant * instant,
    int64_t * out) {
  const int64_t max_sec = GCHRON_ECMASCRIPT_TIME_MAX_MS / 1000;
  int64_t millis;

  if (!gchron_instant_is_valid(instant)) {
    return GCHRON_ERR_INVALID;
  }
  if (instant->sec > max_sec || instant->sec < -max_sec - 1) {
    return GCHRON_ERR_RANGE;
  }
  millis = instant->sec * 1000 + instant->nsec / 1000000;
  if (millis > GCHRON_ECMASCRIPT_TIME_MAX_MS
      || millis < -GCHRON_ECMASCRIPT_TIME_MAX_MS) {
    return GCHRON_ERR_RANGE;
  }
  *out = millis;
  return GCHRON_OK;
}

static GCHRON_Result split(int64_t millis, Fields * f) {
  int64_t sec = gchron_floor_div(millis, 1000);
  int64_t of_day = gchron_floor_mod(sec, GCHRON_SECONDS_PER_DAY);
  GCHRON_Result result;

  result = gchron_date_from_epoch_day(
      gchron_floor_div(sec, GCHRON_SECONDS_PER_DAY), &f->date);
  if (result != GCHRON_OK) {
    return result;
  }
  f->hour = (int)(of_day / 3600);
  f->minute = (int)(of_day / 60 % 60);
  f->second = (int)(of_day % 60);
  f->millis = (int)gchron_floor_mod(millis, 1000);
  return gchron_date_day_of_week(&f->date, &f->weekday);
}

/** Copy a finished string out, or say how much room it needs. */
static GCHRON_Result emit(const char * text, int length, char * buf,
    size_t buf_len, size_t * out_len) {
  if (length < 0) {
    return GCHRON_ERR_INTERNAL;
  }
  if (out_len != NULL) {
    *out_len = (size_t)length;
  }
  if (buf_len < (size_t)length + 1) {
    return GCHRON_ERR_LIMIT;
  }
  memcpy(buf, text, (size_t)length + 1);
  return GCHRON_OK;
}

/** DateString's year: a sign only when negative, padded to four digits. */
#define YEAR_FORMAT "%s%04ld"
#define YEAR_ARGS(year) \
  ((year) < 0 ? "-" : ""), (long)((year) < 0 ? -(long)(year) : (long)(year))

GCHRON_Result gchron_write_ecmascript_iso(const GCHRON_Instant * instant,
    char * buf, size_t buf_len, size_t * out_len) {
  char text[GCHRON_ECMASCRIPT_STRING_MAX];
  char year[16];
  int64_t millis = 0;
  Fields f;
  GCHRON_Result result;

  if (buf == NULL && buf_len != 0) {
    return GCHRON_ERR_INVALID;
  }
  result = time_value(instant, &millis);
  if (result == GCHRON_OK) {
    result = split(millis, &f);
  }
  if (result != GCHRON_OK) {
    return result;
  }
  if (f.date.year >= 0 && f.date.year <= 9999) {
    snprintf(year, sizeof(year), "%04ld", (long)f.date.year);
  }
  else {
    snprintf(year, sizeof(year), "%+07ld", (long)f.date.year);
  }
  return emit(text, snprintf(text, sizeof(text),
      "%s-%02u-%02uT%02d:%02d:%02d.%03dZ", year, (unsigned)f.date.month,
      (unsigned)f.date.day, f.hour, f.minute, f.second, f.millis),
      buf, buf_len, out_len);
}

GCHRON_Result gchron_write_ecmascript_utc_string(
    const GCHRON_Instant * instant, char * buf, size_t buf_len,
    size_t * out_len) {
  char text[GCHRON_ECMASCRIPT_STRING_MAX];
  int64_t millis = 0;
  Fields f;
  GCHRON_Result result;

  if (buf == NULL && buf_len != 0) {
    return GCHRON_ERR_INVALID;
  }
  result = time_value(instant, &millis);
  if (result == GCHRON_OK) {
    result = split(millis, &f);
  }
  if (result != GCHRON_OK) {
    return result;
  }
  return emit(text, snprintf(text, sizeof(text),
      "%s, %02u %s " YEAR_FORMAT " %02d:%02d:%02d GMT",
      GCHRON_ES_DAYS[f.weekday], (unsigned)f.date.day,
      GCHRON_ES_MONTHS[f.date.month], YEAR_ARGS(f.date.year), f.hour,
      f.minute, f.second), buf, buf_len, out_len);
}

/** Whether a zone name can stand inside the parentheses and be read back. */
static bool name_is_usable(const char * name) {
  size_t depth = 0;
  size_t i;

  for (i = 0; name[i] != '\0'; ++i) {
    if (i >= GCHRON_ZONE_ID_MAX) {
      return false;
    }
    if (name[i] == '(') {
      depth += 1;
    }
    else if (name[i] == ')') {
      if (depth == 0) {
        return false;
      }
      depth -= 1;
    }
  }
  return depth == 0;
}

/**
 * The local forms. @p date and @p time choose the halves: toDateString is the
 * date alone, toTimeString the time and zone, toString both.
 */
static GCHRON_Result write_local(const GCHRON_Instant * instant,
    const GCHRON_Zone * zone, const char * zone_name, bool date, bool time,
    char * buf, size_t buf_len, size_t * out_len) {
  char text[GCHRON_ECMASCRIPT_STRING_MAX];
  GCHRON_ZoneInfo info = {0, false, "UTC"};
  int64_t millis = 0;
  int32_t minutes;
  int32_t magnitude;
  size_t length = 0;
  Fields f;
  GCHRON_Result result;

  if ((buf == NULL && buf_len != 0)
      || (zone_name != NULL && !name_is_usable(zone_name))) {
    return GCHRON_ERR_INVALID;
  }
  result = time_value(instant, &millis);
  if (result != GCHRON_OK) {
    return result;
  }
  if (zone != NULL) {
    result = gchron_zone_offset_at(zone, *instant, &info);
    if (result != GCHRON_OK) {
      return result;
    }
  }
  result = split(millis + (int64_t)info.offset_sec * 1000, &f);
  if (result != GCHRON_OK) {
    return result;
  }

  if (date) {
    length = (size_t)snprintf(text, sizeof(text), "%s %s %02u " YEAR_FORMAT,
        GCHRON_ES_DAYS[f.weekday], GCHRON_ES_MONTHS[f.date.month],
        (unsigned)f.date.day, YEAR_ARGS(f.date.year));
  }
  if (time) {
    if (zone_name == NULL) {
      zone_name = (info.abbreviation != NULL) ? info.abbreviation : "";
    }
    minutes = gchron_es_offset_minutes(info.offset_sec);
    magnitude = minutes < 0 ? -minutes : minutes;
    length += (size_t)snprintf(text + length, sizeof(text) - length,
        "%s%02d:%02d:%02d GMT%c%02d%02d%s%.*s%s", date ? " " : "", f.hour,
        f.minute, f.second, info.offset_sec < 0 ? '-' : '+',
        (int)(magnitude / 60), (int)(magnitude % 60),
        zone_name[0] != '\0' ? " (" : "", (int)GCHRON_ZONE_ID_MAX, zone_name,
        zone_name[0] != '\0' ? ")" : "");
  }
  return emit(text, (int)length, buf, buf_len, out_len);
}

GCHRON_Result gchron_write_ecmascript_string(const GCHRON_Instant * instant,
    const GCHRON_Zone * zone, const char * zone_name, char * buf,
    size_t buf_len, size_t * out_len) {
  return write_local(instant, zone, zone_name, true, true, buf, buf_len,
      out_len);
}

GCHRON_Result gchron_write_ecmascript_date_string(
    const GCHRON_Instant * instant, const GCHRON_Zone * zone, char * buf,
    size_t buf_len, size_t * out_len) {
  return write_local(instant, zone, NULL, true, false, buf, buf_len, out_len);
}

GCHRON_Result gchron_write_ecmascript_time_string(
    const GCHRON_Instant * instant, const GCHRON_Zone * zone,
    const char * zone_name, char * buf, size_t buf_len, size_t * out_len) {
  return write_local(instant, zone, zone_name, false, true, buf, buf_len,
      out_len);
}
