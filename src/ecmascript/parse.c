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
 * Date.parse: the Date Time String Format, the two exact writer forms and the
 * legacy grammar, tried in that order.
 *
 * Each of the three reads the whole input or fails, so a string is never
 * half read by one and finished by another.
 *
 * Reference: ECMA-262 17th edition sections 21.4.1.32 and 21.4.3.2.
 */

#include <ghoti.io/chron/civil.h>
#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/ecmascript.h>
#include <ghoti.io/chron/instant.h>
#include <ghoti.io/chron/macros.h>
#include <ghoti.io/chron/parse.h>
#include <ghoti.io/chron/zone.h>
#include <ghoti.io/chron/zoned.h>
#include <stdbool.h>
#include <string.h>

#include "../core/core_internal.h"
#include "ecmascript_internal.h"

/** A cursor over bytes or over UTF-16 code units. */
typedef struct Text {
  const unsigned char * bytes; /**< NULL when the input is UTF-16. */
  const uint16_t * units;      /**< NULL when the input is bytes. */
  size_t len;
  size_t pos;
} Text;

/** What the text said, before it becomes an instant. */
typedef struct Parts {
  int32_t year;
  int month;
  int day; /**< 1..31; a day past the month's end rolls into the next. */
  int hour;
  int minute;
  int second;
  int millis;
  bool has_offset;
  int32_t offset_min; /**< Minutes ahead of UTC. */
  bool offset_negative;
  /** The exact toString form, whose offset may be a cut-off zone offset. */
  bool from_to_string;
} Parts;

/** The unit @p ahead of the cursor, or -1 past the end. */
static int32_t peek(const Text * t, size_t ahead) {
  if (ahead >= t->len - t->pos) {
    return -1;
  }
  return (t->bytes != NULL) ? (int32_t)t->bytes[t->pos + ahead]
                            : (int32_t)t->units[t->pos + ahead];
}

/** The unit just read. Only asked after something was. */
static int32_t before(const Text * t) {
  return (t->bytes != NULL) ? (int32_t)t->bytes[t->pos - 1]
                            : (int32_t)t->units[t->pos - 1];
}

static bool at_end(const Text * t) {
  return t->pos >= t->len;
}

static bool is_digit(int32_t c) {
  return c >= '0' && c <= '9';
}

static bool is_alpha(int32_t c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/** The white space of the legacy grammar: ASCII's, and no other. */
static bool is_space(int32_t c) {
  return c == ' ' || (c >= '\t' && c <= '\r');
}

static bool take(Text * t, char c) {
  if (peek(t, 0) != (unsigned char)c) {
    return false;
  }
  t->pos += 1;
  return true;
}

/** Consume white space; say whether there was any. */
static bool skip_space(Text * t) {
  bool any = false;
  while (is_space(peek(t, 0))) {
    t->pos += 1;
    any = true;
  }
  return any;
}

/**
 * Read a run of digits whose length is within @p min..@p max. A longer run is
 * a failure rather than a split.
 */
static bool take_number(Text * t, int min, int max, int * out, int * count) {
  int value = 0;
  int n = 0;

  while (n <= max && is_digit(peek(t, (size_t)n))) {
    if (n < max) {
      value = value * 10 + (int)(peek(t, (size_t)n) - '0');
    }
    n += 1;
  }
  if (n < min || n > max) {
    return false;
  }
  t->pos += (size_t)n;
  *out = value;
  if (count != NULL) {
    *count = n;
  }
  return true;
}

/** Read exactly @p digits digits. */
static bool take_fixed(Text * t, int digits, int * out) {
  int value = 0;
  int i;

  for (i = 0; i < digits; ++i) {
    int32_t c = peek(t, (size_t)i);
    if (!is_digit(c)) {
      return false;
    }
    value = value * 10 + (int)(c - '0');
  }
  t->pos += (size_t)digits;
  *out = value;
  return true;
}

/** Match an exact, case-sensitive literal. */
static bool take_exact(Text * t, const char * literal) {
  size_t i;
  for (i = 0; literal[i] != '\0'; ++i) {
    if (peek(t, i) != (unsigned char)literal[i]) {
      return false;
    }
  }
  t->pos += i;
  return true;
}

/**
 * Read a run of ASCII letters into @p word in lower case. A run too long to be
 * any word of the grammar is a failure.
 */
static bool take_word(Text * t, char word[12]) {
  size_t n = 0;

  while (is_alpha(peek(t, n))) {
    if (n >= 11) {
      return false;
    }
    word[n] = (char)(peek(t, n) | 0x20);
    n += 1;
  }
  if (n == 0) {
    return false;
  }
  word[n] = '\0';
  t->pos += n;
  return true;
}

/** The month a full or three-letter English name means, or 0. */
static int month_of(const char * word) {
  static const char * const names[12] = {
    "january", "february", "march", "april", "may", "june", "july", "august",
    "september", "october", "november", "december"
  };
  int i;
  for (i = 0; i < 12; ++i) {
    if (strcmp(word, names[i]) == 0
        || (strlen(word) == 3 && strncmp(word, names[i], 3) == 0)) {
      return i + 1;
    }
  }
  return 0;
}

static bool is_weekday(const char * word) {
  static const char * const names[7] = {
    "monday", "tuesday", "wednesday", "thursday", "friday", "saturday",
    "sunday"
  };
  int i;
  for (i = 0; i < 7; ++i) {
    if (strcmp(word, names[i]) == 0
        || (strlen(word) == 3 && strncmp(word, names[i], 3) == 0)) {
      return true;
    }
  }
  return false;
}

/** A written date must be one the calendar holds. */
static bool written_date_exists(const Parts * p) {
  int days = 0;
  return gchron_date_days_in_month(p->year, p->month, &days) == GCHRON_OK
      && p->day >= 1 && p->day <= days;
}

/*--------------------------------------------------------------------------*
 * The Date Time String Format
 *--------------------------------------------------------------------------*/

/** `HH:mm` of an offset: a time zone offset's hours and minutes. */
static bool take_hh_mm(Text * t, bool colon, int32_t * out_min) {
  int hours = 0;
  int minutes = 0;

  if (!take_fixed(t, 2, &hours) || (colon && !take(t, ':'))
      || !take_fixed(t, 2, &minutes) || hours > 23 || minutes > 59) {
    return false;
  }
  *out_min = hours * 60 + minutes;
  return true;
}

/**
 * The fraction after a `.`: with @p short_forms, one to three digits;
 * otherwise exactly three. @p nonzero records a digit other than zero.
 *
 * A fourth digit is refused: one engine rounds it and two cut it.
 */
static bool take_millis(Text * t, bool short_forms, int * millis,
    bool * nonzero) {
  int value = 0;
  int digits = 0;

  if (!take_number(t, short_forms ? 1 : 3, 3, &value, &digits)) {
    return false;
  }
  *nonzero = value != 0;
  for (; digits < 3; ++digits) {
    value *= 10;
  }
  *millis = value;
  return true;
}

/** `HH:mm[:ss[.f]]` with 24:00 meaning the midnight that ends the day. */
static bool take_iso_time(Text * t, bool short_fraction, Parts * p,
    bool * not_the_format) {
  bool nonzero = false;

  if (!take_fixed(t, 2, &p->hour) || !take(t, ':')
      || !take_fixed(t, 2, &p->minute)) {
    return false;
  }
  if (take(t, ':')) {
    if (!take_fixed(t, 2, &p->second)) {
      return false;
    }
    if (take(t, '.')) {
      size_t mark = t->pos;
      if (!take_millis(t, short_fraction, &p->millis, &nonzero)) {
        return false;
      }
      *not_the_format = t->pos - mark != 3;
    }
  }
  if (p->hour > 24 || p->minute > 59 || p->second > 59) {
    return false;
  }
  return p->hour < 24 || (p->minute == 0 && p->second == 0 && !nonzero);
}

/**
 * The edition's format; with @p legacy, also a fraction of one or two digits,
 * and a space in place of the `T` when no offset follows, the year is from
 * 0100 to 9999 and the day is one the month has. Outside those bounds the
 * engines read the spaced form differently, or not at all.
 */
static bool parse_iso(Text * t, bool legacy, Parts * p) {
  int32_t first = peek(t, 0);
  bool space = false;
  bool short_fraction = false;

  p->month = 1;
  p->day = 1;
  if (first == '+' || first == '-') {
    int year = 0;
    t->pos += 1;
    if (!take_fixed(t, 6, &year) || (first == '-' && year == 0)) {
      return false;
    }
    p->year = (first == '-') ? -year : year;
  }
  else {
    int year = 0;
    if (!take_fixed(t, 4, &year)) {
      return false;
    }
    p->year = year;
  }
  if (take(t, '-')) {
    if (!take_fixed(t, 2, &p->month)) {
      return false;
    }
    if (take(t, '-') && !take_fixed(t, 2, &p->day)) {
      return false;
    }
  }
  if (p->month < 1 || p->month > 12 || p->day < 1 || p->day > 31) {
    return false;
  }
  if (at_end(t)) {
    /* A date alone is UTC. */
    p->has_offset = true;
    return true;
  }
  if (legacy && first != '+' && first != '-' && t->pos == 10 && p->year >= 100
      && written_date_exists(p) && take(t, ' ')) {
    space = true;
  }
  else if (!take(t, 'T')) {
    return false;
  }
  if (!take_iso_time(t, legacy, p, &short_fraction)
      || (short_fraction && !written_date_exists(p))) {
    return false;
  }
  if (!space) {
    int32_t sign = peek(t, 0);
    if (take(t, 'Z')) {
      p->has_offset = true;
    }
    else if (sign == '+' || sign == '-') {
      t->pos += 1;
      if (!take_hh_mm(t, true, &p->offset_min)) {
        return false;
      }
      p->has_offset = true;
      p->offset_negative = sign == '-';
    }
  }
  return at_end(t);
}

/*--------------------------------------------------------------------------*
 * The exact output of toString and toUTCString
 *--------------------------------------------------------------------------*/

/** A year as DateString pads it: four digits, or more with no leading zero. */
static bool take_written_year(Text * t, int32_t * out) {
  bool negative = take(t, '-');
  int32_t first = peek(t, 0);
  int year = 0;
  int count = 0;

  if (!take_number(t, 4, 6, &year, &count) || (count > 4 && first == '0')
      || (negative && year == 0)) {
    return false;
  }
  *out = negative ? -year : year;
  return true;
}

/** One of the three-letter names, case-sensitive; its index or 0. */
static int take_written_name(Text * t, const char * const * names, int count) {
  int i;
  for (i = 1; i < count; ++i) {
    if (take_exact(t, names[i])) {
      return i;
    }
  }
  return 0;
}

static bool take_written_time(Text * t, Parts * p) {
  return take_fixed(t, 2, &p->hour) && take(t, ':')
      && take_fixed(t, 2, &p->minute) && take(t, ':')
      && take_fixed(t, 2, &p->second) && p->hour <= 23 && p->minute <= 59
      && p->second <= 59;
}

/** Consume a parenthesized comment whose parentheses balance. */
static bool take_comment(Text * t) {
  size_t depth = 0;

  if (peek(t, 0) != '(') {
    return false;
  }
  do {
    if (at_end(t)) {
      return false;
    }
    if (peek(t, 0) == '(') {
      depth += 1;
    }
    else if (peek(t, 0) == ')') {
      depth -= 1;
    }
    t->pos += 1;
  } while (depth != 0);
  return true;
}

/** `Tue Jun 03 2025 10:20:30 GMT+0000 (name)`. */
static bool parse_to_string(Text * t, Parts * p) {
  int32_t sign;

  if (take_written_name(t, GCHRON_ES_DAYS, 8) == 0 || !take(t, ' ')) {
    return false;
  }
  p->month = take_written_name(t, GCHRON_ES_MONTHS, 13);
  if (p->month == 0 || !take(t, ' ') || !take_fixed(t, 2, &p->day)
      || !take(t, ' ') || !take_written_year(t, &p->year) || !take(t, ' ')
      || !take_written_time(t, p) || !take_exact(t, " GMT")) {
    return false;
  }
  sign = peek(t, 0);
  if (sign != '+' && sign != '-') {
    return false;
  }
  t->pos += 1;
  if (!take_hh_mm(t, false, &p->offset_min)) {
    return false;
  }
  p->has_offset = true;
  p->offset_negative = sign == '-';
  p->from_to_string = true;
  if (take(t, ' ') && !take_comment(t)) {
    return false;
  }
  return at_end(t) && written_date_exists(p);
}

/** `Tue, 03 Jun 2025 10:20:30 GMT`. */
static bool parse_to_utc_string(Text * t, Parts * p) {
  if (take_written_name(t, GCHRON_ES_DAYS, 8) == 0 || !take_exact(t, ", ")
      || !take_fixed(t, 2, &p->day) || !take(t, ' ')) {
    return false;
  }
  p->month = take_written_name(t, GCHRON_ES_MONTHS, 13);
  if (p->month == 0 || !take(t, ' ') || !take_written_year(t, &p->year)
      || !take(t, ' ') || !take_written_time(t, p)
      || !take_exact(t, " GMT")) {
    return false;
  }
  p->has_offset = true;
  return at_end(t) && written_date_exists(p);
}

/*--------------------------------------------------------------------------*
 * The legacy grammar
 *--------------------------------------------------------------------------*/

/** A year of the legacy grammar: two to @p max digits, below 100 windowed. */
static bool take_legacy_year(Text * t, int min, int32_t * out) {
  int year = 0;

  if (!take_number(t, min, 6, &year, NULL)) {
    return false;
  }
  /* By value and not by width, so `0099` is 1999 as `99` is: what the three
   * browser engines do. */
  if (year < 50) {
    year += 2000;
  }
  else if (year < 100) {
    year += 1900;
  }
  *out = year;
  return true;
}

/** `,` with optional space after it, or space. No space before a comma. */
static bool take_separator(Text * t) {
  if (take(t, ',')) {
    (void)skip_space(t);
    return true;
  }
  return skip_space(t);
}

/** The separator before a year, where space may precede the comma. */
static bool take_year_separator(Text * t) {
  bool space = skip_space(t);
  if (take(t, ',')) {
    (void)skip_space(t);
    return true;
  }
  return space;
}

static bool take_legacy_date(Text * t, Parts * p) {
  char word[12];

  if (is_alpha(peek(t, 0))) {
    /* Mon D[,] Y */
    if (!take_word(t, word)) {
      return false;
    }
    p->month = month_of(word);
    return p->month != 0 && skip_space(t)
        && take_number(t, 1, 2, &p->day, NULL) && take_year_separator(t)
        && take_legacy_year(t, 2, &p->year);
  }
  {
    int first = 0;
    int count = 0;

    if (!take_number(t, 1, 6, &first, &count)) {
      return false;
    }
    if (take(t, '/')) {
      if (count >= 4) {
        /* Y/M/D. A first number below 32 is a month to the engines, or
         * nothing. */
        if (first < 32) {
          return false;
        }
        p->year = first < 50 ? first + 2000
                             : (first < 100 ? first + 1900 : first);
        return take_number(t, 1, 2, &p->month, NULL) && take(t, '/')
            && take_number(t, 1, 2, &p->day, NULL);
      }
      /* M/D/Y */
      if (count > 2) {
        return false;
      }
      p->month = first;
      return take_number(t, 1, 2, &p->day, NULL) && take(t, '/')
          && take_legacy_year(t, 1, &p->year);
    }
    /* D Mon[,] Y */
    if (count > 2 || !skip_space(t) || !take_word(t, word)) {
      return false;
    }
    p->day = first;
    p->month = month_of(word);
    return p->month != 0 && take_separator(t)
        && take_legacy_year(t, 2, &p->year);
  }
}

/**
 * `H:MM[:SS] [AM|PM]`. @p zone_may_touch says whether a numeric zone may
 * follow with no space: after seconds or AM and PM, not after a bare `H:MM`.
 */
static bool take_legacy_time(Text * t, Parts * p, bool * zone_may_touch) {
  size_t mark;
  char word[12];

  if (!take_number(t, 1, 2, &p->hour, NULL) || !take(t, ':')
      || !take_fixed(t, 2, &p->minute)) {
    return false;
  }
  *zone_may_touch = false;
  if (take(t, ':')) {
    if (!take_fixed(t, 2, &p->second)) {
      return false;
    }
    *zone_may_touch = true;
  }
  if (is_digit(peek(t, 0)) || p->minute > 59 || p->second > 59
      || p->hour > 23) {
    return false;
  }
  mark = t->pos;
  if (skip_space(t) && take_word(t, word)
      && (strcmp(word, "am") == 0 || strcmp(word, "pm") == 0)) {
    if (p->hour > 12) {
      return false;
    }
    p->hour %= 12;
    if (word[0] == 'p') {
      p->hour += 12;
    }
    *zone_may_touch = true;
  }
  else {
    t->pos = mark;
  }
  return true;
}

/** A sign, then `HHMM` or `HH:MM`. */
static bool take_numeric_zone(Text * t, Parts * p) {
  int32_t sign = peek(t, 0);
  bool colon;

  if (sign != '+' && sign != '-') {
    return false;
  }
  t->pos += 1;
  colon = peek(t, 2) == ':';
  if (!take_hh_mm(t, colon, &p->offset_min) || is_digit(peek(t, 0))
      || (p->offset_min > 0 && p->offset_min < 60)) {
    return false;
  }
  p->has_offset = true;
  p->offset_negative = sign == '-';
  return true;
}

/** `GMT`, `UT`, `UTC`, a United States zone, or `GMT`/`UTC` and a number. */
static bool take_named_zone(Text * t, Parts * p) {
  static const struct {
    const char * name;
    int hours_behind;
  } us[] = {
    {"est", 5}, {"edt", 4}, {"cst", 6}, {"cdt", 5}, {"mst", 7}, {"mdt", 6},
    {"pst", 8}, {"pdt", 7}
  };
  char word[12];
  size_t i;

  if (!take_word(t, word)) {
    return false;
  }
  if (strcmp(word, "gmt") == 0 || strcmp(word, "utc") == 0) {
    p->has_offset = true;
    if (peek(t, 0) == '+' || peek(t, 0) == '-') {
      return take_numeric_zone(t, p);
    }
    return true;
  }
  if (strcmp(word, "ut") == 0) {
    p->has_offset = true;
    return true;
  }
  for (i = 0; i < sizeof(us) / sizeof(us[0]); ++i) {
    if (strcmp(word, us[i].name) == 0) {
      p->has_offset = true;
      p->offset_negative = true;
      p->offset_min = us[i].hours_behind * 60;
      return true;
    }
  }
  return false;
}

/**
 * `[weekday] date [time] [zone] [(comment)]`, with ASCII white space around
 * and between the parts.
 */
static bool parse_legacy(Text * t, Parts * p) {
  char word[12];
  size_t mark;
  bool timed = false;
  bool indented; /* White space other than a space came first. */
  bool zone_may_touch = false;
  bool named = false; /* A zone name was the last thing read. */

  while (take(t, ' ')) {
  }
  indented = skip_space(t);
  mark = t->pos;
  if (is_alpha(peek(t, 0))) {
    if (!take_word(t, word)) {
      return false;
    }
    if (is_weekday(word)) {
      /* The day named is not checked against the date. */
      bool space;
      if (indented || (peek(t, 0) != ' ' && peek(t, 0) != ',')) {
        return false;
      }
      space = skip_space(t);
      if (take(t, ',')) {
        space = skip_space(t);
      }
      if (!space && is_alpha(peek(t, 0))) {
        return false;
      }
    }
    else {
      t->pos = mark;
    }
  }
  if (!take_legacy_date(t, p) || p->month < 1 || p->month > 12 || p->day < 1
      || p->day > 31) {
    return false;
  }

  mark = t->pos;
  if (take_separator(t) && is_digit(peek(t, 0))) {
    if (!take_legacy_time(t, p, &zone_may_touch)) {
      return false;
    }
    timed = true;
  }
  else {
    t->pos = mark;
  }

  /* The zone. A numeric one follows a time only, and may touch it. */
  mark = t->pos;
  if (timed) {
    bool space = skip_space(t);
    if ((space || zone_may_touch)
        && (peek(t, 0) == '+' || peek(t, 0) == '-')) {
      if (!take_numeric_zone(t, p)) {
        return false;
      }
    }
    else {
      t->pos = mark;
      if (skip_space(t) && is_alpha(peek(t, 0))) {
        if (!take_named_zone(t, p)) {
          return false;
        }
        named = is_alpha(before(t));
      }
      else {
        t->pos = mark;
      }
    }
  }
  else if (take_separator(t) && is_alpha(peek(t, 0))) {
    if (!take_named_zone(t, p)) {
      return false;
    }
    named = is_alpha(before(t));
  }
  else {
    t->pos = mark;
  }

  /* A comment, after space; it may touch a zone name and nothing else. */
  mark = t->pos;
  if (!skip_space(t) && !named) {
    t->pos = mark;
  }
  else if (peek(t, 0) != '(') {
    t->pos = mark;
  }
  else if (!take_comment(t)) {
    return false;
  }
  (void)skip_space(t);
  return at_end(t);
}

/*--------------------------------------------------------------------------*
 * The instant
 *--------------------------------------------------------------------------*/

/**
 * The toString form writes a zone's offset cut to whole minutes, so for a
 * zone offset with seconds (local mean time) the text is short by them. When
 * the written offset is the cut form of an offset the zone has at that local
 * time, the zone's is used and the string reads back as the value it was
 * written from.
 */
static int64_t whole_zone_offset(const GCHRON_Zone * zone,
    GCHRON_DateTime local, int64_t local_sec, const Parts * p) {
  int32_t written = p->offset_negative ? -p->offset_min : p->offset_min;
  GCHRON_CivilOffsets offsets;
  int i;

  if (gchron_zone_offsets_for_civil(zone, local, &offsets) == GCHRON_OK) {
    for (i = 0; i < offsets.count; ++i) {
      int32_t offset = offsets.options[i].offset_sec;
      if (gchron_es_offset_minutes(offset) == written
          && (offset >= 0 || p->offset_negative)) {
        return local_sec - offset;
      }
    }
  }
  return local_sec - (int64_t)written * 60;
}

/** Turn what the text said into a time value. */
static GCHRON_Result resolve(const Parts * p, const GCHRON_Zone * zone,
    GCHRON_Instant * out) {
  /* Past any offset or zone rule, so that what follows cannot overflow. */
  const int64_t limit_sec = GCHRON_ECMASCRIPT_TIME_MAX_MS / 1000
      + 3 * GCHRON_SECONDS_PER_DAY;
  GCHRON_Date date = {p->year, (uint8_t)p->month, 1};
  GCHRON_DateTime local;
  GCHRON_Result result;
  int64_t day = 0;
  int64_t local_sec;
  int64_t sec;
  int64_t millis;

  result = gchron_date_to_epoch_day(&date, &day);
  if (result != GCHRON_OK) {
    return result;
  }
  day += p->day - 1;
  local_sec = day * GCHRON_SECONDS_PER_DAY + (int64_t)p->hour * 3600
      + (int64_t)p->minute * 60 + p->second;
  if (local_sec > limit_sec || local_sec < -limit_sec) {
    return GCHRON_ERR_RANGE;
  }

  if (p->has_offset && !(p->from_to_string && zone != NULL)) {
    int32_t offset = p->offset_negative ? -p->offset_min : p->offset_min;
    sec = local_sec - (int64_t)offset * 60;
  }
  else if (zone == NULL) {
    sec = local_sec;
  }
  else {
    /* 24:00 and a day past the month's end are already folded into
     * local_sec, so read the civil value back from it. */
    int64_t of_day = gchron_floor_mod(local_sec, GCHRON_SECONDS_PER_DAY);
    result = gchron_date_from_epoch_day(
        gchron_floor_div(local_sec, GCHRON_SECONDS_PER_DAY), &local.date);
    if (result != GCHRON_OK) {
      return result;
    }
    local.time.hour = (uint8_t)(of_day / 3600);
    local.time.minute = (uint8_t)(of_day / 60 % 60);
    local.time.second = (uint8_t)(of_day % 60);
    local.time.nsec = 0;
    if (p->has_offset) {
      sec = whole_zone_offset(zone, local, local_sec, p);
    }
    else {
      GCHRON_ZonedDateTime zoned;
      result = gchron_zoned_from_civil(local, zone, GCHRON_RESOLVE_COMPATIBLE,
          &zoned);
      if (result != GCHRON_OK) {
        return result;
      }
      sec = zoned.instant.sec;
    }
  }

  if (sec > limit_sec || sec < -limit_sec) {
    return GCHRON_ERR_RANGE;
  }
  millis = sec * 1000 + p->millis;
  if (millis > GCHRON_ECMASCRIPT_TIME_MAX_MS
      || millis < -GCHRON_ECMASCRIPT_TIME_MAX_MS) {
    return GCHRON_ERR_RANGE;
  }
  out->sec = sec;
  out->nsec = p->millis * 1000000;
  return GCHRON_OK;
}

static GCHRON_Result parse_text(Text * t, const GCHRON_Zone * zone,
    const GCHRON_ParseOptions * opts, GCHRON_Instant * out,
    GCHRON_Error * err) {
  const GCHRON_Limits * limits;
  GCHRON_Limits defaults;
  GCHRON_Result result;
  GCHRON_Instant instant;
  bool legacy = opts != NULL && opts->allow_date_parse_legacy;
  bool matched;
  Parts parts;

  gchron_limits_default(&defaults);
  limits = (opts != NULL && opts->limits != NULL) ? opts->limits : &defaults;
  if (limits->max_parse_length != 0 && t->len > limits->max_parse_length) {
    return gchron_fail(err, GCHRON_ERR_LIMIT, GCHRON_DIAG_INPUT_TOO_LONG,
        limits->max_parse_length, 0);
  }

  memset(&parts, 0, sizeof(parts));
  matched = parse_iso(t, legacy, &parts);
  if (!matched && legacy) {
    t->pos = 0;
    memset(&parts, 0, sizeof(parts));
    matched = parse_to_string(t, &parts);
    if (!matched) {
      t->pos = 0;
      memset(&parts, 0, sizeof(parts));
      matched = parse_to_utc_string(t, &parts);
    }
    if (!matched) {
      t->pos = 0;
      memset(&parts, 0, sizeof(parts));
      matched = parse_legacy(t, &parts);
    }
  }
  if (!matched) {
    return gchron_fail(err, GCHRON_ERR_FORMAT, GCHRON_DIAG_NONE, t->pos, 0);
  }

  result = resolve(&parts, zone, &instant);
  if (result != GCHRON_OK) {
    return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, t->len);
  }
  *out = instant;
  return GCHRON_OK;
}

GCHRON_Result gchron_parse_ecmascript(const char * text, size_t len,
    const GCHRON_Zone * zone, const GCHRON_ParseOptions * opts,
    GCHRON_Instant * out, GCHRON_Error * err) {
  Text t = {(const unsigned char *)text, NULL, len, 0};

  if (text == NULL || out == NULL) {
    return GCHRON_ERR_INVALID;
  }
  return parse_text(&t, zone, opts, out, err);
}

GCHRON_Result gchron_parse_ecmascript_utf16(const uint16_t * text, size_t len,
    const GCHRON_Zone * zone, const GCHRON_ParseOptions * opts,
    GCHRON_Instant * out, GCHRON_Error * err) {
  Text t = {NULL, text, len, 0};

  if (text == NULL || out == NULL) {
    return GCHRON_ERR_INVALID;
  }
  return parse_text(&t, zone, opts, out, err);
}
