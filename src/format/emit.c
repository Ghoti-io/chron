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
 * Running a compiled pattern: one item at a time into a sink.
 *
 * One engine writes both encodings. UTF-8 output keeps parse.h's contract - a
 * NUL-terminated string, the length reported without the NUL, and a buffer
 * too small is GCHRON_ERR_LIMIT with the needed length still set. UTF-16
 * output, in utf16.c, is counted and comes with its parts. Both are why this
 * writes through a sink that counts even when it cannot store.
 *
 * Every word written comes from the names provider and every digit from the
 * context, except in the ISO 8601 and RFC 822 offsets, which are machine
 * formats and ASCII.
 *
 * Reference: Unicode TR35 part 4, *Dates*, the Date Field Symbol Table.
 */

#include <ghoti.io/chron/calendar.h>
#include <ghoti.io/chron/civil.h>
#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/format.h>
#include <ghoti.io/chron/macros.h>
#include <string.h>

#include "../core/core_internal.h"
#include "format_internal.h"

static const uint32_t ASCII_DIGITS[10] = {
  '0', '1', '2', '3', '4', '5', '6', '7', '8', '9'
};

/** Everything one run of a pattern carries from item to item. */
typedef struct Run {
  GCHRON_FormatSink * sink;
  const GCHRON_Format * format;
  const GCHRON_DateTime * dt;
  const GCHRON_Instant * instant;    /**< May be NULL. */
  const GCHRON_FormatContext * context;
  const GCHRON_Names * names;
  const uint32_t * digits;
  GCHRON_NameZone zone;
  GCHRON_NameQuery query;            /**< Calendar and leap year filled in. */
  GCHRON_CalendarFields fields;
  const GCHRON_FormatItem * item;    /**< The item being written. */
  int64_t epoch_day;
  int weekday;
  int day_of_year;
  bool have_week;                    /**< The two below are filled in. */
  int32_t week_year;
  int week;
  GCHRON_Diag diag;                  /**< Why the item was refused. */
  uint16_t scratch[GCHRON_NAME_MAX]; /**< For the name being written. */
} Run;

/** Refuse the item being written. */
static GCHRON_Result refuse(Run * r, GCHRON_Result result, GCHRON_Diag diag) {
  r->diag = diag;
  return result;
}

/*--------------------------------------------------------------------------*
 * The sink
 *--------------------------------------------------------------------------*/

static void put_byte(GCHRON_FormatSink * s, unsigned char byte) {
  if (s->written < s->capacity) {
    s->bytes[s->written] = (char)byte;
  }
  s->written += 1;
}

static void put_unit(GCHRON_FormatSink * s, uint16_t unit) {
  if (s->written < s->capacity) {
    s->units[s->written] = unit;
  }
  s->written += 1;
}

/** Write one code point, a scalar value, in the sink's encoding. */
static void put_char(GCHRON_FormatSink * s, uint32_t cp) {
  if (s->is_utf16) {
    if (cp >= 0x10000) {
      put_unit(s, (uint16_t)(0xD800 + ((cp - 0x10000) >> 10)));
      put_unit(s, (uint16_t)(0xDC00 + ((cp - 0x10000) & 0x3FF)));
    }
    else {
      put_unit(s, (uint16_t)cp);
    }
    return;
  }
  if (cp < 0x80) {
    put_byte(s, (unsigned char)cp);
  }
  else if (cp < 0x800) {
    put_byte(s, (unsigned char)(0xC0 | (cp >> 6)));
    put_byte(s, (unsigned char)(0x80 | (cp & 0x3F)));
  }
  else if (cp < 0x10000) {
    put_byte(s, (unsigned char)(0xE0 | (cp >> 12)));
    put_byte(s, (unsigned char)(0x80 | ((cp >> 6) & 0x3F)));
    put_byte(s, (unsigned char)(0x80 | (cp & 0x3F)));
  }
  else {
    put_byte(s, (unsigned char)(0xF0 | (cp >> 18)));
    put_byte(s, (unsigned char)(0x80 | ((cp >> 12) & 0x3F)));
    put_byte(s, (unsigned char)(0x80 | ((cp >> 6) & 0x3F)));
    put_byte(s, (unsigned char)(0x80 | (cp & 0x3F)));
  }
}

/** Write part of a name. gchron_name_ask() has checked that it is whole. */
static void put_units(GCHRON_FormatSink * s, const uint16_t * units,
    size_t length) {
  size_t i;

  for (i = 0; i < length; ++i) {
    uint32_t cp = units[i];
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < length) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (units[i + 1] - 0xDC00u);
      i += 1;
    }
    put_char(s, cp);
  }
}

/**
 * Write literal text.
 *
 * To UTF-8 it goes through byte for byte, whatever the caller wrote. To
 * UTF-16 it is decoded, which gchron_format_run() has checked it can be.
 */
static void put_literal(GCHRON_FormatSink * s, const char * text,
    size_t length) {
  const unsigned char * at = (const unsigned char *)text;
  size_t i = 0;

  while (i < length) {
    uint32_t cp = at[i++];
    if (!s->is_utf16) {
      put_byte(s, (unsigned char)cp);
      continue;
    }
    if (cp >= 0xC0) {
      int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
      cp &= 0x3Fu >> more;
      while (more-- > 0 && i < length) {
        cp = (cp << 6) | (at[i++] & 0x3Fu);
      }
    }
    put_char(s, cp);
  }
}

/**
 * Record what an item wrote, if anything. Text beside text is one item, and so
 * one part, already.
 */
static void end_part(GCHRON_FormatSink * s, GCHRON_PartType type,
    size_t start) {
  if (!s->is_utf16 || s->written == start) {
    return;
  }
  if (s->part_count < s->part_capacity) {
    GCHRON_FormatPart * part = &s->parts[s->part_count];
    part->type = type;
    part->start = start;
    part->length = s->written - start;
  }
  s->part_count += 1;
}

/** Which part an item is. */
static GCHRON_PartType part_of(GCHRON_ItemKind kind) {
  switch (kind) {
    case GCHRON_ITEM_ERA: return GCHRON_PART_ERA;
    case GCHRON_ITEM_YEAR:
    case GCHRON_ITEM_EXTENDED_YEAR:
    case GCHRON_ITEM_CENTURY: return GCHRON_PART_YEAR;
    case GCHRON_ITEM_CYCLIC_YEAR: return GCHRON_PART_YEAR_NAME;
    case GCHRON_ITEM_RELATED_YEAR: return GCHRON_PART_RELATED_YEAR;
    case GCHRON_ITEM_WEEK_YEAR: return GCHRON_PART_WEEK_YEAR;
    case GCHRON_ITEM_QUARTER: return GCHRON_PART_QUARTER;
    case GCHRON_ITEM_MONTH: return GCHRON_PART_MONTH;
    case GCHRON_ITEM_WEEK_OF_YEAR:
    case GCHRON_ITEM_WEEK_OF_MONTH:
    case GCHRON_ITEM_WEEKDAY_IN_MONTH: return GCHRON_PART_WEEK;
    case GCHRON_ITEM_DAY:
    case GCHRON_ITEM_DAY_SPACE_PADDED: return GCHRON_PART_DAY;
    case GCHRON_ITEM_DAY_OF_YEAR:
    case GCHRON_ITEM_MODIFIED_JULIAN: return GCHRON_PART_DAY_COUNT;
    case GCHRON_ITEM_WEEKDAY:
    case GCHRON_ITEM_WEEKDAY_LOCAL:
    case GCHRON_ITEM_WEEKDAY_ISO_NUMBER:
    case GCHRON_ITEM_WEEKDAY_SUNDAY_ZERO: return GCHRON_PART_WEEKDAY;
    case GCHRON_ITEM_DAY_PERIOD:
    case GCHRON_ITEM_DAY_PERIOD_NOON:
    case GCHRON_ITEM_DAY_PERIOD_FLEXIBLE: return GCHRON_PART_DAY_PERIOD;
    case GCHRON_ITEM_HOUR_1_12:
    case GCHRON_ITEM_HOUR_0_23:
    case GCHRON_ITEM_HOUR_0_11:
    case GCHRON_ITEM_HOUR_1_24:
    case GCHRON_ITEM_HOUR_0_23_SPACE_PADDED:
    case GCHRON_ITEM_HOUR_1_12_SPACE_PADDED: return GCHRON_PART_HOUR;
    case GCHRON_ITEM_MINUTE: return GCHRON_PART_MINUTE;
    case GCHRON_ITEM_SECOND: return GCHRON_PART_SECOND;
    case GCHRON_ITEM_FRACTION: return GCHRON_PART_FRACTIONAL_SECOND;
    case GCHRON_ITEM_MILLIS_OF_DAY:
    case GCHRON_ITEM_EPOCH_SECONDS: return GCHRON_PART_TIME_COUNT;
    case GCHRON_ITEM_ZONE_ABBREV:
    case GCHRON_ITEM_ZONE_GENERIC:
    case GCHRON_ITEM_ZONE_SHORT_ID:
    case GCHRON_ITEM_ZONE_ID:
    case GCHRON_ITEM_ZONE_CITY:
    case GCHRON_ITEM_ZONE_LOCATION:
    case GCHRON_ITEM_OFFSET_ISO_Z:
    case GCHRON_ITEM_OFFSET_ISO:
    case GCHRON_ITEM_OFFSET_RFC822:
    case GCHRON_ITEM_OFFSET_LOCALISED: return GCHRON_PART_TIME_ZONE_NAME;
    case GCHRON_ITEM_LITERAL:
    case GCHRON_ITEM_COUNT:
    default: return GCHRON_PART_LITERAL;
  }
}

/*--------------------------------------------------------------------------*
 * Names
 *--------------------------------------------------------------------------*/

/**
 * Which name width a run of that many letters asks for.
 *
 * TR35: three letters or fewer is abbreviated, four is wide, five is narrow,
 * and six - which only the weekday letters accept - is short.
 */
static GCHRON_NameWidth width_for(int count) {
  if (count >= 6) {
    return GCHRON_NAME_SHORT;
  }
  if (count == 5) {
    return GCHRON_NAME_NARROW;
  }
  return (count == 4) ? GCHRON_NAME_WIDE : GCHRON_NAME_ABBREVIATED;
}

/** Whether the item's letter writes a name to stand alone. */
static GCHRON_NameContext context_for(const GCHRON_FormatItem * item) {
  return (item->letter == 'L' || item->letter == 'c' || item->letter == 'q')
      ? GCHRON_NAME_STANDALONE : GCHRON_NAME_FORMAT;
}

/** Ask for a name. @p out has NULL units when there is none. */
static GCHRON_Result ask(Run * r, GCHRON_NameField field,
    GCHRON_NameWidth width, int32_t index, uint16_t * scratch,
    GCHRON_NameText * out) {
  r->query.field = field;
  r->query.width = width;
  r->query.index = index;
  if (!gchron_name_ask(r->names, &r->query, scratch, out)) {
    return refuse(r, GCHRON_ERR_INVALID, GCHRON_DIAG_NAME_UNUSABLE);
  }
  return GCHRON_OK;
}

/** Write a name if the provider has it, and say whether it did. */
static GCHRON_Result try_name(Run * r, GCHRON_NameField field,
    GCHRON_NameWidth width, int32_t index, bool * out_written) {
  GCHRON_NameText name;
  GCHRON_Result result = ask(r, field, width, index, r->scratch, &name);

  *out_written = false;
  if (result == GCHRON_OK && name.units != NULL) {
    put_units(r->sink, name.units, name.length);
    *out_written = true;
  }
  return result;
}

/** Write a name the pattern cannot do without. */
static GCHRON_Result put_name(Run * r, GCHRON_NameField field,
    GCHRON_NameWidth width, int32_t index) {
  bool written;
  GCHRON_Result result = try_name(r, field, width, index, &written);

  if (result == GCHRON_OK && !written) {
    return refuse(r, GCHRON_ERR_UNSUPPORTED, GCHRON_DIAG_NAME_MISSING);
  }
  return result;
}

/*--------------------------------------------------------------------------*
 * Numbers
 *--------------------------------------------------------------------------*/

/** Write a non-negative number, padded with @p pad to at least @p width. */
static void put_digits(GCHRON_FormatSink * s, const uint32_t * digits,
    int64_t value, int width, uint32_t pad) {
  uint32_t reversed[20];
  int length = 0;
  int i;

  do {
    reversed[length++] = digits[value % 10];
    value /= 10;
  } while (value != 0);
  for (i = length; i < width; ++i) {
    put_char(s, pad);
  }
  while (length > 0) {
    put_char(s, reversed[--length]);
  }
}

/** Write a number in ASCII, for the machine formats. */
static void put_ascii(GCHRON_FormatSink * s, int64_t value, int width) {
  put_digits(s, ASCII_DIGITS, value, width, '0');
}

/**
 * The numbering system of the item being written.
 *
 * @param out_named Whether the provider is to be asked for the numeral first.
 */
static const uint32_t * digits_for(const Run * r, bool * out_named) {
  size_t i;

  *out_named = false;
  if (r->item->letter != '\0') {
    for (i = 0; i < r->context->field_digit_count; ++i) {
      if (r->context->field_digits[i].letter == r->item->letter) {
        if (r->context->field_digits[i].digits != NULL) {
          return r->context->field_digits[i].digits;
        }
        *out_named = true;
        break;
      }
    }
  }
  return r->digits;
}

/** Write a minus sign: the provider's, or else ASCII's. */
static GCHRON_Result put_minus(Run * r) {
  bool written;
  GCHRON_Result result = try_name(r, GCHRON_NAME_FIELD_MINUS_SIGN,
      GCHRON_NAME_WIDE, 0, &written);

  if (result == GCHRON_OK && !written) {
    put_char(r->sink, '-');
  }
  return result;
}

/** Write a number, zero-padded to at least @p width, a sign outside that. */
static GCHRON_Result put_number(Run * r, int64_t value, int width) {
  bool named;
  bool written;
  const uint32_t * digits = digits_for(r, &named);
  GCHRON_Result result;

  if (value < 0) {
    result = put_minus(r);
    if (result != GCHRON_OK) {
      return result;
    }
    value = -value;
  }
  if (named && value <= INT32_MAX) {
    result = try_name(r, GCHRON_NAME_FIELD_NUMERAL, GCHRON_NAME_WIDE,
        (int32_t)value, &written);
    if (result != GCHRON_OK || written) {
      return result;
    }
  }
  put_digits(r->sink, digits, value, width, digits[0]);
  return GCHRON_OK;
}

/** Write a non-negative number, space-padded. `strftime`'s `%e`. */
static GCHRON_Result put_number_spaced(Run * r, int64_t value, int width) {
  put_digits(r->sink, r->digits, value, width, ' ');
  return GCHRON_OK;
}

/** Write a year, with TR35's two-digit special case. */
static GCHRON_Result put_year(Run * r, int64_t year, int count) {
  if (count == 2) {
    /*
     * TR35: exactly two letters means the last two digits, zero-padded. This
     * is the only place a year is truncated, and it is truncated because the
     * pattern asked for it. The digits are the year's own, so a year before
     * year 0 keeps its sign: `YY` of -882 is -82, as ICU has it, and not the
     * 18 that a remainder would make of it.
     */
    if (year < 0) {
      GCHRON_Result result = put_minus(r);
      if (result != GCHRON_OK) {
        return result;
      }
      year = -year;
    }
    year %= 100;
  }
  return put_number(r, year, count);
}

/*--------------------------------------------------------------------------*
 * Offsets
 *--------------------------------------------------------------------------*/

/** An offset, split for printing. */
typedef struct Offset {
  bool zero;     /**< Known, and exactly zero. */
  bool negative; /**< Below zero, or unknown. */
  int hours;
  int minutes;
  int seconds;
} Offset;

/**
 * Split the context's offset.
 *
 * RFC 3339 section 4.3's unknown offset is a *negative zero*: the magnitude is
 * zero and the sign is what carries the meaning, which is why `int32_t` cannot
 * hold it and it arrives as a flag.
 *
 * It is written through each letter's own shape rather than as one hard-coded
 * string. Always writing `-00:00`, because that is the RFC's literal text,
 * cannot be had: `X`, `XX`, `XXXX` and `Z`..`ZZZ` are the ISO *basic* format
 * and have no colon to write. So the sign is the portable half of the
 * convention and the shape follows the pattern, which is also what the reader
 * wants: scan.c treats a negative sign with a zero magnitude as unknown
 * whatever the spelling, so every one of these reads back as what it was.
 */
static Offset split_offset(const Run * r) {
  int32_t offset_sec = r->context->offset_sec;
  int32_t magnitude = offset_sec < 0 ? -offset_sec : offset_sec;
  Offset o;

  o.negative = r->context->offset_unknown || offset_sec < 0;
  o.zero = !r->context->offset_unknown && offset_sec == 0;
  o.hours = (int)(magnitude / 3600);
  o.minutes = (int)((magnitude / 60) % 60);
  o.seconds = (int)(magnitude % 60);
  return o;
}

/**
 * Write the localised GMT format: `GMT+8`, or `GMT+08:00` when @p wide.
 *
 * A zero offset is `GMT+0` unless the provider has a form for it. It used to
 * be CLDR's `gmtZeroFormat`, which root spells `GMT`, and that is what every
 * ICU up to 76.1 wrote. CLDR 48 changed it: TR35 revision 76 added
 * `"GMT+00:00" (long)` and `"UTC+0" (short)` to the localized-GMT examples,
 * and ICU 78.3 writes the explicit form. The `gmtZeroFormat` element is still
 * in the DTD and still described in TR35's own table as how an offset of zero
 * should be represented, so the specification now says both things - but
 * design.md section 8.3 makes ICU the definition of what a pattern means, and
 * ICU has picked one.
 *
 * An unknown offset is a negative zero here as well - `GMT-0`, or `GMT-00:00`
 * - and never the provider's form for zero. A bare `GMT` is what that form
 * means and what other writers wrote for a *known* zero, so a reader could not
 * tell the two apart. It is not CLDR's `gmtUnknownFormat` either: that is for
 * a zone whose offset the formatter could not determine, where this is a
 * sender who withheld one deliberately.
 */
static GCHRON_Result put_gmt(Run * r, bool wide) {
  Offset o = split_offset(r);
  int side = o.negative ? 1 : 0;
  GCHRON_FormatSink * s = r->sink;
  GCHRON_GmtShape shape;
  GCHRON_Diag diag;
  bool written;

  if (o.zero) {
    GCHRON_Result result = try_name(r, GCHRON_NAME_FIELD_GMT_ZERO,
        wide ? GCHRON_NAME_WIDE : GCHRON_NAME_ABBREVIATED, 0, &written);
    if (result != GCHRON_OK || written) {
      return result;
    }
  }
  if (!gchron_gmt_shape(r->names, &r->query, &shape, &diag)) {
    return refuse(r, diag == GCHRON_DIAG_NAME_MISSING
        ? GCHRON_ERR_UNSUPPORTED : GCHRON_ERR_INVALID, diag);
  }

  put_units(s, shape.before.units, shape.before.length);
  put_units(s, shape.sign[side].units, shape.sign[side].length);
  put_digits(s, r->digits, o.hours, wide ? 2 : 1, r->digits[0]);
  if (wide || o.minutes != 0 || o.seconds != 0) {
    put_units(s, shape.middle[side].units, shape.middle[side].length);
    put_digits(s, r->digits, o.minutes, 2, r->digits[0]);
    if (o.seconds != 0) {
      /* The local-mean-time offsets the tzdb records to the second. */
      put_units(s, shape.middle[side].units, shape.middle[side].length);
      put_digits(s, r->digits, o.seconds, 2, r->digits[0]);
    }
    put_units(s, shape.end[side].units, shape.end[side].length);
  }
  put_units(s, shape.after.units, shape.after.length);
  return GCHRON_OK;
}

/**
 * Write an ISO 8601 or RFC 822 offset, in ASCII: `X`, `x` and `Z`.
 *
 * TR35: `X` writes `Z` for a zero offset and `x` never does - that one
 * difference is the whole reason the two letters exist - and `ZZZZZ` follows
 * `X`'s rule rather than `Z`'s. `Z` is not available for an unknown offset: it
 * states the offset is zero.
 *
 * `Z`..`ZZZ` are "the ISO 8601 basic format with hours, minutes and **optional
 * seconds** fields" - so a zone on local mean time writes `+000921` and not
 * `+0009`. Europe/Amsterdam kept +00:19:32 until 1937, and dropping the
 * seconds there is a silent error.
 */
static GCHRON_Result put_offset(Run * r, int count) {
  const GCHRON_ItemKind kind = r->item->kind;
  const Offset o = split_offset(r);
  GCHRON_FormatSink * s = r->sink;
  bool colon;
  bool minutes = true;
  bool seconds;

  if (kind == GCHRON_ITEM_OFFSET_RFC822) {
    colon = count >= 5;
    seconds = true;
  }
  else {
    colon = count == 3 || count >= 5;
    minutes = count != 1 || o.minutes != 0;
    seconds = count >= 4;
  }
  if (o.zero && (kind == GCHRON_ITEM_OFFSET_ISO_Z
          || (kind == GCHRON_ITEM_OFFSET_RFC822 && count >= 5))) {
    put_char(s, 'Z');
    return GCHRON_OK;
  }
  put_char(s, o.negative ? '-' : '+');
  put_ascii(s, o.hours, 2);
  if (minutes) {
    if (colon) {
      put_char(s, ':');
    }
    put_ascii(s, o.minutes, 2);
  }
  if (seconds && o.seconds != 0) {
    if (colon) {
      put_char(s, ':');
    }
    put_ascii(s, o.seconds, 2);
  }
  return GCHRON_OK;
}

/*--------------------------------------------------------------------------*
 * Zone names
 *--------------------------------------------------------------------------*/

/** Write a zone identifier, which is bytes and needs no name. */
static GCHRON_Result put_zone_id(Run * r) {
  size_t i;

  if (r->zone.id == NULL) {
    return refuse(r, GCHRON_ERR_UNSUPPORTED, GCHRON_DIAG_FIELD_UNAVAILABLE);
  }
  for (i = 0; r->zone.id[i] != '\0'; ++i) {
    put_char(r->sink, (unsigned char)r->zone.id[i]);
  }
  return GCHRON_OK;
}

/**
 * Write a zone's name, by TR35's fallbacks: the generic name, then the
 * location, then the localised GMT format. `V` and `VVV` end elsewhere - in
 * the identifier `unk` and in a city made from the identifier - which are not
 * names of the zone asked about, so they are refused instead.
 */
static GCHRON_Result put_zone_name(Run * r, int count) {
  const GCHRON_NameWidth width =
      count >= 4 ? GCHRON_NAME_WIDE : GCHRON_NAME_ABBREVIATED;
  bool written = false;
  GCHRON_Result result = GCHRON_OK;

  if (r->zone.id == NULL && r->zone.abbreviation == NULL) {
    /* No zone, so no name. An offset beside a value that has none would be
     * mistake M12 from the other direction. */
    return refuse(r, GCHRON_ERR_UNSUPPORTED, GCHRON_DIAG_FIELD_UNAVAILABLE);
  }
  switch (r->item->kind) {
    case GCHRON_ITEM_ZONE_SHORT_ID:
      return put_name(r, GCHRON_NAME_FIELD_ZONE_SHORT_ID, width, 0);
    case GCHRON_ITEM_ZONE_CITY:
      return put_name(r, GCHRON_NAME_FIELD_ZONE_CITY, width, 0);
    case GCHRON_ITEM_ZONE_ABBREV:
      result = try_name(r, GCHRON_NAME_FIELD_ZONE_SPECIFIC, width, 0,
          &written);
      break;
    case GCHRON_ITEM_ZONE_GENERIC:
      result = try_name(r, GCHRON_NAME_FIELD_ZONE_GENERIC, width, 0,
          &written);
      break;
    default:
      break;
  }
  if (result == GCHRON_OK && !written
      && r->item->kind != GCHRON_ITEM_ZONE_ABBREV) {
    result = try_name(r, GCHRON_NAME_FIELD_ZONE_LOCATION, width, 0, &written);
  }
  if (result != GCHRON_OK || written) {
    return result;
  }
  return put_gmt(r, count >= 4);
}

/*--------------------------------------------------------------------------*
 * Weeks
 *--------------------------------------------------------------------------*/

/** The provider's first day of the week, from 1; 1 when it makes no sense. */
static int first_day(const Run * r, int days_in_week) {
  int first = r->names->first_day_of_week;
  return (first < 1 || first > days_in_week) ? 1 : first;
}

/** The provider's minimum days in a first week; 1 when it makes no sense. */
static int minimum_days(const Run * r, int days_in_week) {
  int days = r->names->minimum_days_in_first_week;
  return (days < 1 || days > days_in_week) ? 1 : days;
}

/**
 * Where week 1 of a month or a year begins, in days from its first day.
 *
 * TR35, "Week of Year": week 1 is the first week with at least the minimum
 * number of days in the period. The week the period opens in has
 * `days_in_week - into` of them, where `into` is how far through that week
 * the first day falls. So week 1 is that week, beginning @p into days before
 * the period, or the one after it.
 */
static int week_one(const Run * r, int64_t weekday_of_first) {
  int days_in_week = r->query.calendar->days_in_week;
  int into = (int)gchron_floor_mod(
      weekday_of_first - first_day(r, days_in_week), days_in_week);

  return days_in_week - into >= minimum_days(r, days_in_week)
      ? -into : days_in_week - into;
}

/** The week of a period a day is in: 0 for one before week 1. */
static int week_in(const Run * r, int day, int weekday) {
  int64_t start = week_one(r, (int64_t)weekday - (day - 1));
  return (int)gchron_floor_div(day - 1 - start,
      r->query.calendar->days_in_week) + 1;
}

/**
 * The week of the year and the year that week belongs to, by the names
 * provider's own rules.
 *
 * TR35's `w` and `Y` are the *locale's* week, not ISO 8601's. The two differ
 * whenever `minimum_days_in_first_week` is not four or the week does not
 * start on Monday - which is true of the United States, and of what ICU's
 * root locale resolves to. gchron_names_english() ships the ISO rules,
 * because GCHRON_NAMED_ISO_WEEK has to produce an ISO week date; a provider
 * that says otherwise gets what it says.
 *
 * gchron_date_to_iso_week() is the ISO answer regardless, and is what a
 * caller who wants ISO 8601 should use rather than a pattern letter.
 */
static GCHRON_Result find_week(Run * r) {
  const GCHRON_Calendar * calendar = r->query.calendar;
  const int32_t year = r->dt->date.year;
  int day = r->day_of_year;
  int length = 0;

  if (r->have_week) {
    return GCHRON_OK;
  }
  r->week_year = year;
  r->week = week_in(r, day, r->weekday);
  if (r->week < 1) {
    /* Before week 1, so in the last week of the year before. */
    if (year <= GCHRON_YEAR_MIN
        || gchron_calendar_days_in_year(calendar, year - 1, &length)
            != GCHRON_OK) {
      return refuse(r, GCHRON_ERR_RANGE, GCHRON_DIAG_YEAR_OUT_OF_RANGE);
    }
    r->week_year = year - 1;
    r->week = week_in(r, day + length, r->weekday);
  }
  else {
    /* Or in week 1 of the next. Week 1 opens less than a week before its
     * year, so only that year's own weekday is needed to know. */
    if (gchron_calendar_days_in_year(calendar, year, &length) != GCHRON_OK) {
      return refuse(r, GCHRON_ERR_RANGE, GCHRON_DIAG_YEAR_OUT_OF_RANGE);
    }
    if (day - 1 - length
        >= week_one(r, (int64_t)r->weekday + (length - (day - 1)))) {
      if (year >= GCHRON_YEAR_MAX) {
        return refuse(r, GCHRON_ERR_RANGE, GCHRON_DIAG_YEAR_OUT_OF_RANGE);
      }
      r->week_year = year + 1;
      r->week = 1;
    }
  }
  r->have_week = true;
  return GCHRON_OK;
}

/*--------------------------------------------------------------------------*
 * Months and day periods
 *--------------------------------------------------------------------------*/

/**
 * Write a month, as a number or a name, and mark a leap month as one.
 *
 * The mark is a pattern around the month: `{0}bis`.
 */
static GCHRON_Result put_month(Run * r, int count) {
  const GCHRON_MonthForm form = r->fields.month_form;
  const bool numeric = count < 3;
  const GCHRON_NameContext context = context_for(r->item);
  uint16_t scratch[GCHRON_NAME_MAX];
  GCHRON_NameText pattern = { NULL, 0 };
  GCHRON_Result result;
  size_t at = 0;

  if (form != GCHRON_MONTH_PLAIN) {
    r->query.context = numeric ? GCHRON_NAME_NUMERIC : context;
    result = ask(r, GCHRON_NAME_FIELD_MONTH_PATTERN, width_for(count),
        (int32_t)form, scratch, &pattern);
    if (result != GCHRON_OK) {
      return result;
    }
    if (pattern.units == NULL && form != GCHRON_MONTH_AFTER_LEAP) {
      return refuse(r, GCHRON_ERR_UNSUPPORTED, GCHRON_DIAG_NAME_MISSING);
    }
  }
  if (pattern.units != NULL) {
    while (at + 3 <= pattern.length && !(pattern.units[at] == '{'
               && pattern.units[at + 1] == '0'
               && pattern.units[at + 2] == '}')) {
      at += 1;
    }
    if (at + 3 > pattern.length) {
      return refuse(r, GCHRON_ERR_INVALID, GCHRON_DIAG_NAME_UNUSABLE);
    }
    put_units(r->sink, pattern.units, at);
  }
  r->query.context = context;
  result = numeric
      ? put_number(r, r->fields.month, count)
      : put_name(r, GCHRON_NAME_FIELD_MONTH, width_for(count),
          r->fields.month);
  if (result == GCHRON_OK && pattern.units != NULL) {
    put_units(r->sink, pattern.units + at + 3, pattern.length - at - 3);
  }
  return result;
}

/**
 * Whether the time reads as exactly on the hour.
 *
 * As far as the pattern shows it: `h b` writes "12 noon" for the whole of that
 * hour, `h:mm b` for its first minute, and `h:mm:ss b` for its first second.
 */
static bool is_on_the_hour(const Run * r) {
  const GCHRON_Time * time = &r->dt->time;
  size_t i;

  for (i = 0; i < r->format->item_count; ++i) {
    switch (r->format->items[i].kind) {
      case GCHRON_ITEM_FRACTION:
        if (time->nsec != 0) {
          return false;
        }
        break;
      case GCHRON_ITEM_SECOND:
        if (time->second != 0) {
          return false;
        }
        break;
      case GCHRON_ITEM_MINUTE:
        if (time->minute != 0) {
          return false;
        }
        break;
      default:
        break;
    }
  }
  return true;
}

/** Write `a`, `b` or `B`, the last two falling back towards the first. */
static GCHRON_Result put_day_period(Run * r, int count) {
  const GCHRON_Time * time = &r->dt->time;
  const GCHRON_ItemKind kind = r->item->kind;
  const GCHRON_NameWidth width = width_for(count);
  bool written = false;
  GCHRON_Result result = GCHRON_OK;

  if (kind != GCHRON_ITEM_DAY_PERIOD && time->hour % 12 == 0
      && is_on_the_hour(r)) {
    result = try_name(r, GCHRON_NAME_FIELD_DAY_PERIOD, width,
        time->hour == 0 ? 2 : 3, &written);
  }
  if (result == GCHRON_OK && !written
      && kind == GCHRON_ITEM_DAY_PERIOD_FLEXIBLE) {
    result = try_name(r, GCHRON_NAME_FIELD_FLEXIBLE_DAY_PERIOD, width,
        time->hour * 60 + time->minute, &written);
  }
  if (result != GCHRON_OK || written) {
    return result;
  }
  return put_name(r, GCHRON_NAME_FIELD_DAY_PERIOD, width,
      time->hour < 12 ? 0 : 1);
}

/*--------------------------------------------------------------------------*
 * The pattern
 *--------------------------------------------------------------------------*/

/** The number of an hour on a twelve-hour clock that starts at @p zero. */
static int twelve_hour(int hour, int zero) {
  return hour % 12 == 0 ? zero : hour % 12;
}

/** Write one item. */
static GCHRON_Result put_item(Run * r) {
  const GCHRON_DateTime * dt = r->dt;
  const GCHRON_FormatItem * item = r->item;
  const int count = item->count;
  GCHRON_Result result;

  switch (item->kind) {
    case GCHRON_ITEM_LITERAL:
      put_literal(r->sink, r->format->literals + item->literal_at,
          item->literal_len);
      return GCHRON_OK;

    case GCHRON_ITEM_ERA:
      return put_name(r, GCHRON_NAME_FIELD_ERA, width_for(count),
          r->fields.era);

    case GCHRON_ITEM_CYCLIC_YEAR:
      if (r->fields.cyclic_year != 0) {
        bool written;
        result = try_name(r, GCHRON_NAME_FIELD_CYCLIC_YEAR, width_for(count),
            r->fields.cyclic_year, &written);
        if (result != GCHRON_OK || written) {
          return result;
        }
      }
      /* TR35: with no name for the year, `U` is written as `y` is. */
      return put_year(r, r->fields.era_year, count);

    case GCHRON_ITEM_YEAR:
      /* `y` is the year *of the era*: 1 BCE prints as 1, not as 0. */
      return put_year(r, r->fields.era_year, count);

    case GCHRON_ITEM_EXTENDED_YEAR:
      /* `u` is the astronomical year, signed, with no era. */
      return put_number(r, dt->date.year, count);

    case GCHRON_ITEM_RELATED_YEAR:
      if (!r->fields.has_related_year) {
        return refuse(r, GCHRON_ERR_RANGE, GCHRON_DIAG_YEAR_OUT_OF_RANGE);
      }
      return put_number(r, r->fields.related_year, count);

    case GCHRON_ITEM_WEEK_YEAR:
      result = find_week(r);
      return result != GCHRON_OK ? result : put_year(r, r->week_year, count);

    case GCHRON_ITEM_WEEK_OF_YEAR:
      result = find_week(r);
      return result != GCHRON_OK ? result : put_number(r, r->week, count);

    case GCHRON_ITEM_WEEK_OF_MONTH:
      /* The same counting, from the first of the month. */
      return put_number(r, week_in(r, dt->date.day, r->weekday), count);

    case GCHRON_ITEM_QUARTER: {
      int quarter = (dt->date.month - 1) / 3 + 1;
      return count >= 3
          ? put_name(r, GCHRON_NAME_FIELD_QUARTER, width_for(count), quarter)
          : put_number(r, quarter, count);
    }

    case GCHRON_ITEM_MONTH:
      return put_month(r, count);

    case GCHRON_ITEM_DAY:
      return put_number(r, dt->date.day, count);

    case GCHRON_ITEM_DAY_SPACE_PADDED:
      return put_number_spaced(r, dt->date.day, count);

    case GCHRON_ITEM_DAY_OF_YEAR:
      return put_number(r, r->day_of_year, count);

    case GCHRON_ITEM_WEEKDAY_IN_MONTH:
      return put_number(r, (dt->date.day - 1) / 7 + 1, count);

    case GCHRON_ITEM_MODIFIED_JULIAN:
      return put_number(r, r->epoch_day + GCHRON_LDML_JULIAN_EPOCH, count);

    case GCHRON_ITEM_WEEKDAY_LOCAL:
      if (count <= 2) {
        /* `e`/`c` numeric: counted from the locale's first day of week. */
        int days = r->query.calendar->days_in_week;
        return put_number(r,
            (r->weekday - first_day(r, days) + days) % days + 1, count);
      }
      return put_name(r, GCHRON_NAME_FIELD_WEEKDAY, width_for(count),
          r->weekday);

    case GCHRON_ITEM_WEEKDAY:
      return put_name(r, GCHRON_NAME_FIELD_WEEKDAY, width_for(count),
          r->weekday);

    case GCHRON_ITEM_WEEKDAY_ISO_NUMBER:
      return put_number(r, r->weekday, 1);

    case GCHRON_ITEM_WEEKDAY_SUNDAY_ZERO:
      return put_number(r, r->weekday % 7, 1);

    case GCHRON_ITEM_DAY_PERIOD:
    case GCHRON_ITEM_DAY_PERIOD_NOON:
    case GCHRON_ITEM_DAY_PERIOD_FLEXIBLE:
      return put_day_period(r, count);

    case GCHRON_ITEM_HOUR_1_12:
      return put_number(r, twelve_hour(dt->time.hour, 12), count);

    case GCHRON_ITEM_HOUR_1_12_SPACE_PADDED:
      return put_number_spaced(r, twelve_hour(dt->time.hour, 12), count);

    case GCHRON_ITEM_HOUR_0_11:
      return put_number(r, twelve_hour(dt->time.hour, 0), count);

    case GCHRON_ITEM_HOUR_0_23:
      return put_number(r, dt->time.hour, count);

    case GCHRON_ITEM_HOUR_0_23_SPACE_PADDED:
      return put_number_spaced(r, dt->time.hour, count);

    case GCHRON_ITEM_HOUR_1_24:
      return put_number(r, dt->time.hour == 0 ? 24 : dt->time.hour, count);

    case GCHRON_ITEM_CENTURY:
      return put_number(r, gchron_floor_div(dt->date.year, 100), count);

    case GCHRON_ITEM_MINUTE:
      return put_number(r, dt->time.minute, count);

    case GCHRON_ITEM_SECOND:
      return put_number(r, dt->time.second, count);

    case GCHRON_ITEM_FRACTION: {
      /*
       * TR35: the letter count is the number of digits, truncating or
       * zero-padding as needed. Truncating and never rounding, for the same
       * reason the parser never rounds: carrying into the next second would
       * change the time.
       */
      bool named;
      const uint32_t * digits = digits_for(r, &named);
      int32_t scale = 100000000;
      int digit;
      for (digit = 0; digit < count; ++digit) {
        put_char(r->sink, digits[scale == 0 ? 0 : dt->time.nsec / scale % 10]);
        scale /= 10;
      }
      return GCHRON_OK;
    }

    case GCHRON_ITEM_MILLIS_OF_DAY: {
      int64_t nanos = 0;
      if (gchron_time_to_nanos_of_day(&dt->time, &nanos) != GCHRON_OK) {
        return GCHRON_ERR_INVALID;
      }
      return put_number(r, nanos / 1000000, count);
    }

    case GCHRON_ITEM_ZONE_ID:
      return put_zone_id(r);

    case GCHRON_ITEM_ZONE_ABBREV:
    case GCHRON_ITEM_ZONE_GENERIC:
    case GCHRON_ITEM_ZONE_SHORT_ID:
    case GCHRON_ITEM_ZONE_CITY:
    case GCHRON_ITEM_ZONE_LOCATION:
      return put_zone_name(r, count);

    case GCHRON_ITEM_OFFSET_RFC822:
      /* `ZZZZ` is the long localised GMT format, which TR35 makes the same
       * format as `OOOO`. */
      return count == 4 ? put_gmt(r, true) : put_offset(r, count);

    case GCHRON_ITEM_OFFSET_ISO_Z:
    case GCHRON_ITEM_OFFSET_ISO:
      return put_offset(r, count);

    case GCHRON_ITEM_OFFSET_LOCALISED:
      return put_gmt(r, count >= 4);

    case GCHRON_ITEM_EPOCH_SECONDS:
      if (r->instant == NULL) {
        return refuse(r, GCHRON_ERR_UNSUPPORTED,
            GCHRON_DIAG_FIELD_UNAVAILABLE);
      }
      return put_number(r, r->instant->sec, 1);

    case GCHRON_ITEM_COUNT:
    default:
      return GCHRON_ERR_INTERNAL;
  }
}

/** Whether a digit set is ten characters. */
static bool digits_are_usable(const uint32_t * digits) {
  int i;
  for (i = 0; i < 10; ++i) {
    if (digits[i] > 0x10FFFF || (digits[i] >= 0xD800 && digits[i] <= 0xDFFF)) {
      return false;
    }
  }
  return true;
}

/** Whether every digit set in a context is usable. */
static bool context_digits_are_usable(const GCHRON_FormatContext * context) {
  size_t i;

  if (context->digits != NULL && !digits_are_usable(context->digits)) {
    return false;
  }
  if (context->field_digit_count > GCHRON_FIELD_DIGITS_MAX
      || (context->field_digit_count != 0 && context->field_digits == NULL)) {
    return false;
  }
  for (i = 0; i < context->field_digit_count; ++i) {
    if (context->field_digits[i].digits != NULL
        && !digits_are_usable(context->field_digits[i].digits)) {
      return false;
    }
  }
  return true;
}

GCHRON_Result gchron_format_run(const GCHRON_Format * format,
    const GCHRON_DateTime * dt, const GCHRON_FormatContext * context,
    const GCHRON_Instant * instant, GCHRON_FormatSink * sink,
    GCHRON_Error * err) {
  static const GCHRON_FormatContext DEFAULTS;
  Run r;
  size_t i;
  GCHRON_Result result;

  if (format == NULL || dt == NULL) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  if (context == NULL) {
    context = &DEFAULTS;
  }
  if (sink->is_utf16 && !format->is_unicode) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_PATTERN_ENCODING,
        0, 0);
  }
  if (!context_digits_are_usable(context)) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_DIGIT_SET, 0, 0);
  }

  r.sink = sink;
  r.format = format;
  r.dt = dt;
  r.instant = instant;
  r.context = context;
  r.names = context->names != NULL ? context->names : gchron_names_english();
  r.digits = context->digits != NULL ? context->digits : ASCII_DIGITS;
  r.have_week = false;
  memset(&r.zone, 0, sizeof(r.zone));
  memset(&r.query, 0, sizeof(r.query));
  r.query.calendar = context->calendar != NULL ? context->calendar
                                               : gchron_calendar_gregorian();
  if (gchron_calendar_to_epoch_day(r.query.calendar, &dt->date, &r.epoch_day)
          != GCHRON_OK
      || gchron_calendar_day_of_week(r.query.calendar, &dt->date, &r.weekday)
          != GCHRON_OK
      || gchron_calendar_fields(r.query.calendar, &dt->date, &r.fields)
          != GCHRON_OK
      || !gchron_time_is_valid(&dt->time)) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  r.day_of_year = 0;
  (void)gchron_calendar_day_of_year(r.query.calendar, &dt->date,
      &r.day_of_year);
  r.query.leap_year = r.fields.leap_year;
  if (context->zone != NULL) {
    r.zone.id = gchron_zone_id(context->zone);
    r.zone.canonical_id = gchron_zone_canonical_id(context->zone);
  }
  else if (context->abbreviation != NULL && instant != NULL
      && context->offset_sec == 0 && strcmp(context->abbreviation, "UTC") == 0) {
    /* What an instant read in no zone is in. */
    r.zone.id = "UTC";
    r.zone.canonical_id = "UTC";
  }
  r.zone.abbreviation = context->abbreviation;
  r.zone.offset_sec = context->offset_sec;
  r.zone.is_dst = context->is_dst;
  r.zone.unix_seconds = instant != NULL ? instant->sec
      : r.epoch_day * GCHRON_SECONDS_PER_DAY + dt->time.hour * 3600
          + dt->time.minute * 60 + dt->time.second - context->offset_sec;
  r.query.zone = &r.zone;

  for (i = 0; i < format->item_count; ++i) {
    size_t start = sink->written;
    r.item = &format->items[i];
    r.diag = GCHRON_DIAG_NONE;
    r.query.context = context_for(r.item);
    result = put_item(&r);
    if (result != GCHRON_OK) {
      return gchron_fail(err, result, r.diag, r.item->pattern_at,
          r.item->count);
    }
    end_part(sink, part_of(r.item->kind), start);
  }
  return GCHRON_OK;
}

/*--------------------------------------------------------------------------*
 * UTF-8 output
 *--------------------------------------------------------------------------*/

/** Run a format into a caller's UTF-8 buffer, NUL-terminated. */
static GCHRON_Result emit(const GCHRON_Format * format,
    const GCHRON_DateTime * dt, const GCHRON_FormatContext * context,
    const GCHRON_Instant * instant, char * buf, size_t buf_len,
    size_t * out_len) {
  GCHRON_FormatSink sink;
  GCHRON_Result result;

  if (out_len != NULL) {
    *out_len = 0;
  }
  if (buf == NULL && buf_len != 0) {
    return GCHRON_ERR_INVALID;
  }
  memset(&sink, 0, sizeof(sink));
  sink.bytes = buf;
  sink.capacity = buf_len == 0 ? 0 : buf_len - 1; /* leave room for the NUL */
  result = gchron_format_run(format, dt, context, instant, &sink, NULL);
  if (result != GCHRON_OK) {
    return result;
  }
  if (out_len != NULL) {
    *out_len = sink.written;
  }
  if (buf_len == 0 || sink.written + 1 > buf_len) {
    return GCHRON_ERR_LIMIT;
  }
  buf[sink.written] = '\0';
  return GCHRON_OK;
}

/** Copy a context, or start an empty one, to fill the zone fields in. */
static GCHRON_FormatContext copy_context(const GCHRON_FormatContext * given) {
  GCHRON_FormatContext context;
  if (given != NULL) {
    return *given;
  }
  memset(&context, 0, sizeof(context));
  return context;
}

GCHRON_Result gchron_format_datetime(const GCHRON_Format * format,
    const GCHRON_DateTime * dt, const GCHRON_FormatContext * context,
    char * buf, size_t buf_len, size_t * out_len) {
  return emit(format, dt, context, NULL, buf, buf_len, out_len);
}

GCHRON_Result gchron_format_offset(const GCHRON_Format * format,
    const GCHRON_OffsetDateTime * odt, const GCHRON_FormatContext * context,
    char * buf, size_t buf_len, size_t * out_len) {
  GCHRON_FormatContext resolved;
  GCHRON_OffsetDateTime utc;
  GCHRON_Instant instant;
  GCHRON_Result result;

  if (format == NULL || !gchron_offset_is_valid(odt)) {
    return GCHRON_ERR_INVALID;
  }
  if (format->in_utc) {
    /* The format states its own zone, so the value moves into it rather than
     * being printed beside a literal that contradicts it. */
    result = gchron_offset_with_offset(odt, 0, &utc);
    if (result != GCHRON_OK) {
      return result;
    }
    odt = &utc;
  }
  resolved = copy_context(context);
  resolved.offset_sec = odt->offset_sec;
  resolved.offset_unknown = odt->offset_unknown;
  result = gchron_offset_to_instant(odt, &instant);
  if (result != GCHRON_OK) {
    return result;
  }
  return emit(format, &odt->civil, &resolved, &instant, buf, buf_len,
      out_len);
}

GCHRON_Result gchron_format_zoned(const GCHRON_Format * format,
    const GCHRON_ZonedDateTime * zoned, const GCHRON_FormatContext * context,
    char * buf, size_t buf_len, size_t * out_len) {
  GCHRON_FormatContext resolved;
  GCHRON_DateTime civil;
  GCHRON_ZoneInfo info;
  GCHRON_Result result;

  if (format == NULL || zoned == NULL) {
    return GCHRON_ERR_INVALID;
  }
  if (format->in_utc) {
    /*
     * The same rule as gchron_format_offset(), from the zoned side: the zone
     * the value carries is not the zone the format writes, so the civil
     * reading has to be the one at UTC. The zone-naming letters are left with
     * nothing, which is right - `VV` beside a literal `GMT` would be two
     * answers to one question.
     */
    GCHRON_OffsetDateTime at_utc;
    result = gchron_offset_from_instant(&zoned->instant, 0, false, &at_utc);
    if (result != GCHRON_OK) {
      return result;
    }
    resolved = copy_context(context);
    resolved.offset_sec = 0;
    resolved.offset_unknown = false;
    return emit(format, &at_utc.civil, &resolved, &zoned->instant, buf,
        buf_len, out_len);
  }
  result = gchron_zoned_to_civil(zoned, &civil);
  if (result != GCHRON_OK) {
    return result;
  }
  result = gchron_zoned_info(zoned, &info);
  if (result != GCHRON_OK) {
    return result;
  }
  resolved = copy_context(context);
  /* Everything the zone-naming letters need, filled in from the value so
   * that a caller does not have to. */
  resolved.zone = zoned->zone;
  resolved.offset_sec = info.offset_sec;
  resolved.offset_unknown = false;
  resolved.abbreviation = info.abbreviation;
  resolved.is_dst = info.is_dst;
  return emit(format, &civil, &resolved, &zoned->instant, buf, buf_len,
      out_len);
}
