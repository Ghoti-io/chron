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
 * Formatting into UTF-16, with the parts of what was written.
 *
 * The engine is emit.c's. What is here is the interface a program that holds
 * its text in UTF-16 calls, an ECMAScript engine above all, whose kernels may
 * neither allocate nor run for an unbounded time.
 */

#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/format.h>
#include <ghoti.io/chron/macros.h>
#include <ghoti.io/chron/offset.h>
#include <ghoti.io/chron/zone.h>
#include <string.h>

#include "../core/core_internal.h"
#include "format_internal.h"

/** Check an output, and zero the counts it reports. */
static bool prepare(GCHRON_FormatOutput * out) {
  if (out == NULL) {
    return false;
  }
  out->unit_count = 0;
  out->part_count = 0;
  return (out->units != NULL || out->unit_capacity == 0)
      && (out->parts != NULL || out->part_capacity == 0);
}

/** Run a format into an output that prepare() accepted. */
static GCHRON_Result emit(const GCHRON_Format * format,
    const GCHRON_DateTime * dt, const GCHRON_FormatContext * context,
    const GCHRON_Instant * instant, GCHRON_FormatOutput * out,
    GCHRON_Error * err) {
  GCHRON_FormatSink sink;
  GCHRON_Result result;

  memset(&sink, 0, sizeof(sink));
  sink.is_utf16 = true;
  sink.units = out->units;
  sink.capacity = out->unit_capacity;
  sink.parts = out->parts;
  sink.part_capacity = out->part_capacity;
  result = gchron_format_run(format, dt, context, instant, &sink, err);
  if (result != GCHRON_OK) {
    return result;
  }
  out->unit_count = sink.written;
  out->part_count = sink.part_count;
  if (sink.written > out->unit_capacity
      || (out->parts != NULL && sink.part_count > out->part_capacity)) {
    return gchron_fail(err, GCHRON_ERR_LIMIT, GCHRON_DIAG_BUFFER_TOO_SMALL,
        0, 0);
  }
  return GCHRON_OK;
}

GCHRON_Result gchron_format_datetime_utf16(const GCHRON_Format * format,
    const GCHRON_DateTime * dt, const GCHRON_FormatContext * context,
    GCHRON_FormatOutput * out, GCHRON_Error * err) {
  gchron_error_clear(err);
  if (!prepare(out) || format == NULL || dt == NULL) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  return emit(format, dt, context, NULL, out, err);
}

GCHRON_Result gchron_format_instant_utf16(const GCHRON_Format * format,
    const GCHRON_Instant * instant, const GCHRON_Zone * zone,
    const GCHRON_FormatContext * context, GCHRON_FormatOutput * out,
    GCHRON_Error * err) {
  GCHRON_FormatContext resolved;
  GCHRON_OffsetDateTime local;
  GCHRON_ZoneInfo info = { 0, false, "UTC" };
  GCHRON_Date labelled;
  GCHRON_Result result;

  gchron_error_clear(err);
  if (!prepare(out) || format == NULL || instant == NULL) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  if (format->in_utc) {
    zone = NULL;
  }
  if (zone != NULL) {
    result = gchron_zone_offset_at(zone, *instant, &info);
    if (result != GCHRON_OK) {
      return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
    }
  }
  result = gchron_offset_from_instant(instant, info.offset_sec, false, &local);
  if (result != GCHRON_OK) {
    return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
  }
  if (context != NULL) {
    resolved = *context;
  }
  else {
    memset(&resolved, 0, sizeof(resolved));
  }
  if (resolved.calendar != NULL) {
    /* The instant has no calendar; the date is read in the caller's. */
    result = gchron_calendar_convert(NULL, &local.civil.date,
        resolved.calendar, &labelled);
    if (result != GCHRON_OK) {
      return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
    }
    local.civil.date = labelled;
  }
  resolved.zone = zone;
  resolved.offset_sec = info.offset_sec;
  resolved.offset_unknown = false;
  resolved.abbreviation = info.abbreviation;
  resolved.is_dst = info.is_dst;
  return emit(format, &local.civil, &resolved, instant, out, err);
}

GCHRON_Result gchron_format_pattern_utf16(const uint16_t * pattern,
    size_t len, const GCHRON_Instant * instant, const GCHRON_Zone * zone,
    const GCHRON_FormatContext * context, GCHRON_FormatOutput * out,
    GCHRON_Error * err) {
  GCHRON_FormatItem items[GCHRON_FIXED_ITEMS];
  char literals[GCHRON_FIXED_BYTES];
  GCHRON_Format format;
  GCHRON_Result result;

  gchron_error_clear(err);
  if (!prepare(out) || (pattern == NULL && len != 0) || instant == NULL) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  if (len > GCHRON_PATTERN_UNITS_MAX) {
    return gchron_fail(err, GCHRON_ERR_LIMIT, GCHRON_DIAG_INPUT_TOO_LONG,
        GCHRON_PATTERN_UNITS_MAX, 0);
  }
  result = gchron_format_compile_fixed(pattern, len, items, literals, &format,
      err);
  if (result != GCHRON_OK) {
    return result;
  }
  return gchron_format_instant_utf16(&format, instant, zone, context, out,
      err);
}
