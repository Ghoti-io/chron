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
 * Asking a names provider, and checking what it says.
 *
 * A provider is a caller's code, often over data nobody here has seen, so its
 * answers are bounded and validated in this one place. The writer and the
 * pattern reader both come through here.
 */

#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/format.h>
#include <ghoti.io/chron/macros.h>
#include <string.h>

#include "format_internal.h"

/** Whether every surrogate in a run of code units is half of a pair. */
static bool is_well_formed(const uint16_t * units, size_t length) {
  size_t i;

  for (i = 0; i < length; ++i) {
    if (units[i] >= 0xD800 && units[i] <= 0xDFFF) {
      if (units[i] >= 0xDC00 || i + 1 >= length || units[i + 1] < 0xDC00
          || units[i + 1] > 0xDFFF) {
        return false;
      }
      i += 1;
    }
  }
  return true;
}

bool gchron_name_ask(const GCHRON_Names * names,
    const GCHRON_NameQuery * query, uint16_t * scratch,
    GCHRON_NameText * out) {
  GCHRON_NameText answer = { NULL, 0 };

  out->units = NULL;
  out->length = 0;
  if (names->name == NULL
      || !names->name(names, query, scratch, &answer)) {
    return true;
  }
  if (answer.units == NULL || answer.length > GCHRON_NAME_MAX
      || !is_well_formed(answer.units, answer.length)) {
    return false;
  }
  *out = answer;
  return true;
}

/** The first of a code unit in a slice, or its length. */
static size_t find(GCHRON_NameSlice in, uint16_t unit) {
  size_t i = 0;
  while (i < in.length && in.units[i] != unit) {
    i += 1;
  }
  return i;
}

/** Cut the first @p count code units off a slice and return them. */
static GCHRON_NameSlice cut(GCHRON_NameSlice * from, size_t count) {
  GCHRON_NameSlice head;
  head.units = from->units;
  head.length = count;
  from->units += count;
  from->length -= count;
  return head;
}

/** Skip every leading occurrence of a letter; `false` when there is none. */
static bool skip_run(GCHRON_NameSlice * from, uint16_t letter) {
  size_t count = 0;
  while (count < from->length && from->units[count] == letter) {
    count += 1;
  }
  (void)cut(from, count);
  return count != 0;
}

/** Take one half of an hourFormat apart: `+HH:mm`. */
static bool split_hours(GCHRON_NameSlice half, GCHRON_NameSlice * sign,
    GCHRON_NameSlice * middle, GCHRON_NameSlice * end) {
  *sign = cut(&half, find(half, 'H'));
  if (!skip_run(&half, 'H')) {
    return false;
  }
  *middle = cut(&half, find(half, 'm'));
  if (!skip_run(&half, 'm')) {
    return false;
  }
  *end = half;
  return true;
}

bool gchron_gmt_shape(const GCHRON_Names * names,
    const GCHRON_NameQuery * query, GCHRON_GmtShape * out,
    GCHRON_Diag * diag) {
  static const uint16_t PLACEHOLDER[3] = { '{', '0', '}' };
  GCHRON_NameQuery ask = *query;
  GCHRON_NameText format;
  GCHRON_NameText hours;
  GCHRON_NameSlice rest;
  GCHRON_NameSlice positive;
  size_t at = 0;

  *diag = GCHRON_DIAG_NAME_UNUSABLE;
  ask.context = GCHRON_NAME_FORMAT;
  ask.width = GCHRON_NAME_WIDE;
  ask.index = 0;
  ask.field = GCHRON_NAME_FIELD_GMT_FORMAT;
  if (!gchron_name_ask(names, &ask, out->format_scratch, &format)) {
    return false;
  }
  ask.field = GCHRON_NAME_FIELD_GMT_HOURS;
  if (!gchron_name_ask(names, &ask, out->hours_scratch, &hours)) {
    return false;
  }
  if (format.units == NULL || hours.units == NULL) {
    *diag = GCHRON_DIAG_NAME_MISSING;
    return false;
  }

  while (at + 3 <= format.length
      && memcmp(format.units + at, PLACEHOLDER, sizeof(PLACEHOLDER)) != 0) {
    at += 1;
  }
  if (at + 3 > format.length) {
    return false;
  }
  rest.units = format.units;
  rest.length = format.length;
  out->before = cut(&rest, at);
  (void)cut(&rest, 3);
  out->after = rest;

  rest.units = hours.units;
  rest.length = hours.length;
  positive = cut(&rest, find(rest, ';'));
  if (rest.length == 0) {
    return false;
  }
  (void)cut(&rest, 1);
  return split_hours(positive, &out->sign[0], &out->middle[0], &out->end[0])
      && split_hours(rest, &out->sign[1], &out->middle[1], &out->end[1]);
}
