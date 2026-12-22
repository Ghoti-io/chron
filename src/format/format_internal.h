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
 * The compiled shape of a pattern. Private; installed with nothing.
 *
 * A pattern compiles to a flat list of items, each either a run of literal
 * text or one field with a letter count. Both pattern languages lower to the
 * same list, so everything below the compiler - the emitter, the length
 * bound, the tests - is one implementation rather than two.
 */

#ifndef GHOTI_IO_GCHRON_SRC_FORMAT_FORMAT_INTERNAL_H
#define GHOTI_IO_GCHRON_SRC_FORMAT_FORMAT_INTERNAL_H

#include <ghoti.io/chron/allocator.h>
#include <ghoti.io/chron/format.h>
#include <ghoti.io/chron/macros.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What one item of a compiled pattern produces. */
typedef enum {
  GCHRON_ITEM_LITERAL = 0,     /**< Bytes copied through unchanged. */
  GCHRON_ITEM_ERA,             /**< `G` */
  GCHRON_ITEM_YEAR,            /**< `y` */
  GCHRON_ITEM_CYCLIC_YEAR,     /**< `U` */
  GCHRON_ITEM_RELATED_YEAR,    /**< `r` */
  GCHRON_ITEM_WEEK_YEAR,       /**< `Y` */
  GCHRON_ITEM_EXTENDED_YEAR,   /**< `u` */
  GCHRON_ITEM_QUARTER,         /**< `Q`, `q` */
  GCHRON_ITEM_MONTH,           /**< `M`, `L` */
  GCHRON_ITEM_WEEK_OF_YEAR,    /**< `w` */
  GCHRON_ITEM_WEEK_OF_MONTH,   /**< `W` */
  GCHRON_ITEM_DAY,             /**< `d` */
  GCHRON_ITEM_DAY_OF_YEAR,     /**< `D` */
  GCHRON_ITEM_WEEKDAY_IN_MONTH,/**< `F` */
  GCHRON_ITEM_MODIFIED_JULIAN, /**< `g` */
  GCHRON_ITEM_WEEKDAY,         /**< `E` */
  GCHRON_ITEM_WEEKDAY_LOCAL,   /**< `e`, `c` */
  GCHRON_ITEM_DAY_PERIOD,      /**< `a` */
  GCHRON_ITEM_DAY_PERIOD_NOON, /**< `b` - with words for noon and midnight. */
  GCHRON_ITEM_DAY_PERIOD_FLEXIBLE, /**< `B` - "in the afternoon". */
  GCHRON_ITEM_HOUR_1_12,       /**< `h` */
  GCHRON_ITEM_HOUR_0_23,       /**< `H` */
  GCHRON_ITEM_HOUR_0_11,       /**< `K` */
  GCHRON_ITEM_HOUR_1_24,       /**< `k` */
  GCHRON_ITEM_MINUTE,          /**< `m` */
  GCHRON_ITEM_SECOND,          /**< `s` */
  GCHRON_ITEM_FRACTION,        /**< `S` */
  GCHRON_ITEM_MILLIS_OF_DAY,   /**< `A` */
  GCHRON_ITEM_ZONE_ABBREV,     /**< `z` */
  GCHRON_ITEM_ZONE_GENERIC,    /**< `v` */
  GCHRON_ITEM_ZONE_SHORT_ID,   /**< `V` */
  GCHRON_ITEM_ZONE_ID,         /**< `VV` */
  GCHRON_ITEM_ZONE_CITY,       /**< `VVV` */
  GCHRON_ITEM_ZONE_LOCATION,   /**< `VVVV` */
  GCHRON_ITEM_OFFSET_ISO_Z,    /**< `X` - `Z` when the offset is zero. */
  GCHRON_ITEM_OFFSET_ISO,      /**< `x` - always numeric. */
  GCHRON_ITEM_OFFSET_RFC822,   /**< `Z` */
  GCHRON_ITEM_OFFSET_LOCALISED,/**< `O` */
  GCHRON_ITEM_EPOCH_SECONDS,   /**< strftime's `%s`; no LDML letter. */

  /*
   * `strftime` has shapes LDML has no letter for: space padding instead of
   * zero, a century without its year, and two more weekday numberings. They
   * get their own items rather than being approximated with an LDML letter,
   * because `%e` really does write " 5" where `dd` writes "05", and a
   * differential against glibc notices the difference immediately.
   */
  GCHRON_ITEM_CENTURY,               /**< `%C` */
  GCHRON_ITEM_DAY_SPACE_PADDED,      /**< `%e` */
  GCHRON_ITEM_HOUR_0_23_SPACE_PADDED,/**< `%k` */
  GCHRON_ITEM_HOUR_1_12_SPACE_PADDED,/**< `%l` */
  GCHRON_ITEM_WEEKDAY_ISO_NUMBER,    /**< `%u` - Monday 1 .. Sunday 7 */
  GCHRON_ITEM_WEEKDAY_SUNDAY_ZERO,   /**< `%w` - Sunday 0 .. Saturday 6 */

  GCHRON_ITEM_COUNT
} GCHRON_ItemKind;

/**
 * The Julian Day number of 1970-01-01, which is what `g` counts from.
 *
 * TR35 calls `g` "modified" because the day turns at local midnight rather
 * than at noon UTC, and not because it is the Modified Julian Day of
 * astronomy, which counts from 1858: its own example is 2451334.
 */
#define GCHRON_LDML_JULIAN_EPOCH INT64_C(2440588)

/** One item of a compiled pattern. */
typedef struct GCHRON_FormatItem {
  GCHRON_ItemKind kind;  /**< What it produces. */
  uint16_t count;        /**< How many pattern letters; 1 for a literal. */
  char letter;           /**< The LDML letter; NUL for the rest. */
  uint32_t literal_at;   /**< Offset into the literal pool. */
  uint32_t literal_len;  /**< Bytes of literal. */
  /**
   * Offset into the pattern this item was compiled from: bytes, or code
   * units for a pattern compiled from UTF-16.
   *
   * So that a complaint about an item can point at the text a person wrote.
   * gchron_format_is_invertible() reported the item *index* before this
   * existed, in a GCHRON_Error::offset documented as a byte offset - which
   * `fuzz_scan` noticed when the number exceeded the length of the input.
   */
  uint32_t pattern_at;
} GCHRON_FormatItem;

/** A compiled pattern. */
struct GCHRON_Format {
  const GCHRON_Allocator * allocator; /**< NULL for a static format. */
  GCHRON_FormatItem * items;
  size_t item_count;
  char * literals;                    /**< All literal runs, concatenated. */
  size_t literal_bytes;
  size_t max_length;                  /**< Upper bound, the NUL included. */
  bool is_static;                     /**< A named format; never freed. */
  bool is_unicode;                    /**< The literals are valid UTF-8. */

  /**
   * The format states its own zone, so the value has to be moved into it.
   *
   * An HTTP-date is Coordinated Universal Time by definition - RFC 9110
   * section 5.6.7 - and its grammar spells the zone as the literal `GMT`.
   * A pattern has no way to say that: it prints whatever civil reading it is
   * handed, so `2026-09-20T17:30:00+02:00` came out as
   * `Sun, 20 Sep 2026 17:30:00 GMT`, two hours wrong and labelled as though
   * it were not. gchron_write_http_date() converts first and says so in its
   * documentation; this is how the named format does the same thing.
   *
   * Set by named.c and nowhere else. A pattern a caller compiles is their
   * own, and moving their value out from under them would be the surprise.
   */
  bool in_utc;
};

/**
 * Where a format writes: UTF-8 bytes, or UTF-16 code units and their parts.
 *
 * It keeps counting after it runs out of room, which is how a caller asks for
 * the length.
 */
typedef struct GCHRON_FormatSink {
  char * bytes;              /**< The UTF-8 buffer, when @ref units is unused. */
  uint16_t * units;          /**< The UTF-16 buffer. */
  size_t capacity;           /**< Of whichever one is in use. */
  size_t written;
  GCHRON_FormatPart * parts; /**< May be NULL. */
  size_t part_capacity;
  size_t part_count;
  bool is_utf16;             /**< Which buffer, and so which encoding. */
} GCHRON_FormatSink;

/**
 * Run one compiled pattern into a sink.
 *
 * @param format The compiled pattern.
 * @param dt The civil reading to format.
 * @param context Names, calendar, zone and offset; NULL means the defaults.
 * @param instant The instant, for the letters that need one; may be NULL.
 * @param sink Where to write. A sink that is too small is not an error here:
 *   compare the counts with the capacities.
 * @param err Receives the failure and the pattern offset. May be NULL.
 * @return GCHRON_OK, GCHRON_ERR_UNSUPPORTED, GCHRON_ERR_RANGE or
 *   GCHRON_ERR_INVALID.
 */
GCHRON_Result gchron_format_run(const GCHRON_Format * format,
    const GCHRON_DateTime * dt, const GCHRON_FormatContext * context,
    const GCHRON_Instant * instant, GCHRON_FormatSink * sink,
    GCHRON_Error * err);

/**
 * Ask a provider for a name, and check what it answers.
 *
 * @param scratch ::GCHRON_NAME_MAX code units.
 * @param out Receives the name; its units are NULL when there is none.
 * @return `false` when the answer cannot be used.
 */
bool gchron_name_ask(const GCHRON_Names * names,
    const GCHRON_NameQuery * query, uint16_t * scratch,
    GCHRON_NameText * out);

/** A run of code units inside a name. */
typedef struct GCHRON_NameSlice {
  const uint16_t * units;
  size_t length;
} GCHRON_NameSlice;

/**
 * The localised GMT format, taken apart.
 *
 * The writer and the reader both work from this, so that neither can spell
 * the format differently from the other.
 */
typedef struct GCHRON_GmtShape {
  uint16_t format_scratch[GCHRON_NAME_MAX];
  uint16_t hours_scratch[GCHRON_NAME_MAX];
  GCHRON_NameSlice before;    /**< Of `GMT{0}`, what precedes the offset. */
  GCHRON_NameSlice after;     /**< And what follows it. */
  GCHRON_NameSlice sign[2];   /**< Before the hours: positive, negative. */
  GCHRON_NameSlice middle[2]; /**< Between hours and minutes. */
  GCHRON_NameSlice end[2];    /**< After the minutes. */
} GCHRON_GmtShape;

/**
 * Ask a provider for its localised GMT format.
 *
 * @param query A query with the calendar and zone filled in.
 * @param out Receives the shape. Points into itself, so it is not copied.
 * @param diag Receives the reason for a failure.
 * @return `false` when the provider has none, or it cannot be read.
 */
bool gchron_gmt_shape(const GCHRON_Names * names,
    const GCHRON_NameQuery * query, GCHRON_GmtShape * out,
    GCHRON_Diag * diag);

/** Items and literal bytes that any pattern of the one-shot length needs. */
#define GCHRON_FIXED_ITEMS GCHRON_PATTERN_UNITS_MAX
#define GCHRON_FIXED_BYTES (GCHRON_PATTERN_UNITS_MAX * 3)

/**
 * Compile a UTF-16 pattern into storage the caller owns, allocating nothing.
 *
 * @param len At most ::GCHRON_PATTERN_UNITS_MAX.
 * @param items ::GCHRON_FIXED_ITEMS items.
 * @param literals ::GCHRON_FIXED_BYTES bytes.
 * @param out Receives a format over that storage. Never destroyed.
 */
GCHRON_Result gchron_format_compile_fixed(const uint16_t * pattern,
    size_t len, GCHRON_FormatItem * items, char * literals,
    GCHRON_Format * out, GCHRON_Error * err);

/**
 * Compile a pattern into an already-allocated format.
 *
 * Shared by gchron_format_compile() and the static table of named formats,
 * which is built once on first use.
 */
GCHRON_Result gchron_format_compile_into(const char * pattern, size_t len,
    GCHRON_FormatSyntax syntax, const GCHRON_Limits * limits,
    const GCHRON_Allocator * allocator, GCHRON_Format * out,
    GCHRON_Error * err);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GCHRON_SRC_FORMAT_FORMAT_INTERNAL_H
