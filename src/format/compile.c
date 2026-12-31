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
 * The pattern compiler: LDML and `strftime`, lowered to one item list.
 *
 * A pattern is compiled once and applied many times, the same shape as
 * `GRX_Regex` and for the same reasons - the pattern is checked once, its
 * errors carry an offset, and a hostile pattern is bounded at compile time.
 * In `ctang` a pattern comes from a template and a template may come from a
 * user, so that last one is not hypothetical.
 *
 * Reference: Unicode TR35 part 4, *Dates*, the Date Field Symbol Table;
 * `strftime(3)`.
 */

#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/format.h>
#include <ghoti.io/chron/macros.h>
#include <stdlib.h>
#include <string.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/cutil/safemath.h>
#include <ghoti.io/cutil/utf.h>

#include "../core/core_internal.h"
#include "format_internal.h"

/** A growable item list and literal pool, while compiling. */
typedef struct Builder {
  const GCHRON_Allocator * allocator;
  GCHRON_FormatItem * items;
  size_t item_count;
  size_t item_capacity;
  char * literals;
  size_t literal_bytes;
  size_t literal_capacity;
  size_t max_items;
  /** Where in the pattern the item being pushed came from. */
  size_t pattern_at;
  /** The LDML letter it came from, or NUL. */
  char letter;
  /** The arrays are the caller's and do not grow. */
  bool is_fixed;
} Builder;

/*
 * Some guards in the two functions below are deliberately unreachable from
 * any pattern, and are recorded here so that the next coverage triage does
 * not have to work it out again:
 *
 *   - the `gcu_safe_mul_size` and `gcu_safe_add_size` failures, and the
 *     `capacity > (size_t)-1 / 2` test in the doubling loop. All three
 *     need a pattern in the gigabytes. `max_format_length` caps it at 4096
 *     by default, but a caller may set that limit to 0, which means no cap,
 *     and `size_t` is 32 bits on some of the platforms this is meant to
 *     build for. They stay.
 *   - the `is_fixed` refusals. The caller's arrays hold what the longest
 *     pattern it passes can need: an item and its literal bytes take at least
 *     as many bytes of pattern.
 *   - `push_literal`'s `len == 0` return. Both call sites consume at least
 *     one byte before calling, so no pattern produces an empty run today;
 *     the guard is for the next call site rather than for this one.
 *
 * Everything else in both functions is exercised, the refused allocations
 * included - see FailingAllocator in tests/test_helpers.h. gcov reports the
 * two identical `return GCHRON_ERR_OOM;` statements in push_item as one
 * line, so the count on the first of them belongs to the second.
 */

/** Append an item, growing the list. */
static GCHRON_Result push_item(Builder * b, GCHRON_ItemKind kind, int count) {
  if (b->max_items != 0 && b->item_count >= b->max_items) {
    return GCHRON_ERR_LIMIT;
  }
  if (b->item_count == b->item_capacity) {
    size_t capacity = b->item_capacity == 0 ? 16 : b->item_capacity * 2;
    size_t bytes;
    GCHRON_FormatItem * grown;
    if (b->is_fixed) {
      return GCHRON_ERR_LIMIT;
    }
    if (!gcu_safe_mul_size(capacity, sizeof(GCHRON_FormatItem), &bytes)) {
      return GCHRON_ERR_OOM;
    }
    grown = (GCHRON_FormatItem *)gcu_allocator_realloc(b->allocator, b->items,
        bytes);
    if (grown == NULL) {
      return GCHRON_ERR_OOM;
    }
    b->items = grown;
    b->item_capacity = capacity;
  }
  b->items[b->item_count].kind = kind;
  b->items[b->item_count].count = (uint16_t)count;
  b->items[b->item_count].letter =
      kind == GCHRON_ITEM_LITERAL ? '\0' : b->letter;
  b->items[b->item_count].literal_at = 0;
  b->items[b->item_count].literal_len = 0;
  b->items[b->item_count].pattern_at = (uint32_t)b->pattern_at;
  b->item_count += 1;
  return GCHRON_OK;
}

/** Append literal bytes, merging with the previous item when it is one. */
static GCHRON_Result push_literal(Builder * b, const char * text,
    size_t len) {
  size_t needed;

  if (len == 0) {
    return GCHRON_OK;
  }
  if (!gcu_safe_add_size(b->literal_bytes, len, &needed)) {
    return GCHRON_ERR_OOM;
  }
  if (needed > b->literal_capacity) {
    size_t capacity = b->literal_capacity == 0 ? 32 : b->literal_capacity;
    char * grown;
    if (b->is_fixed) {
      return GCHRON_ERR_LIMIT;
    }
    while (capacity < needed) {
      if (capacity > (size_t)-1 / 2) {
        return GCHRON_ERR_OOM;
      }
      capacity *= 2;
    }
    grown = (char *)gcu_allocator_realloc(b->allocator, b->literals, capacity);
    if (grown == NULL) {
      return GCHRON_ERR_OOM;
    }
    b->literals = grown;
    b->literal_capacity = capacity;
  }

  /* Merging runs rather than emitting one item per character: a pattern of
   * mostly text would otherwise compile to one item per byte, which costs a
   * bounded but silly amount of memory for something a hostile caller
   * chooses. */
  if (b->item_count > 0
      && b->items[b->item_count - 1].kind == GCHRON_ITEM_LITERAL
      && (size_t)(b->items[b->item_count - 1].literal_at
              + b->items[b->item_count - 1].literal_len)
          == b->literal_bytes) {
    memcpy(b->literals + b->literal_bytes, text, len);
    b->literal_bytes += len;
    b->items[b->item_count - 1].literal_len += (uint32_t)len;
    return GCHRON_OK;
  }

  {
    GCHRON_Result result = push_item(b, GCHRON_ITEM_LITERAL, 1);
    if (result != GCHRON_OK) {
      return result;
    }
  }
  memcpy(b->literals + b->literal_bytes, text, len);
  b->items[b->item_count - 1].literal_at = (uint32_t)b->literal_bytes;
  b->items[b->item_count - 1].literal_len = (uint32_t)len;
  b->literal_bytes += len;
  return GCHRON_OK;
}

/**
 * Which item a run of an LDML pattern letter produces.
 *
 * @return The kind, -1 for an unknown letter, or -2 for a count TR35 gives no
 *   meaning to and ICU writes nothing for.
 */
static int ldml_kind(char letter, int count) {
  switch (letter) {
    case 'G': return GCHRON_ITEM_ERA;
    case 'y': return GCHRON_ITEM_YEAR;
    case 'Y': return GCHRON_ITEM_WEEK_YEAR;
    case 'u': return GCHRON_ITEM_EXTENDED_YEAR;
    case 'U': return GCHRON_ITEM_CYCLIC_YEAR;
    case 'r': return GCHRON_ITEM_RELATED_YEAR;
    case 'Q': case 'q': return GCHRON_ITEM_QUARTER;
    case 'M': case 'L': return GCHRON_ITEM_MONTH;
    case 'w': return GCHRON_ITEM_WEEK_OF_YEAR;
    case 'W': return GCHRON_ITEM_WEEK_OF_MONTH;
    case 'd': return GCHRON_ITEM_DAY;
    case 'D': return GCHRON_ITEM_DAY_OF_YEAR;
    case 'F': return GCHRON_ITEM_WEEKDAY_IN_MONTH;
    case 'g': return GCHRON_ITEM_MODIFIED_JULIAN;
    case 'E': return GCHRON_ITEM_WEEKDAY;
    case 'e': case 'c': return GCHRON_ITEM_WEEKDAY_LOCAL;
    case 'a': return GCHRON_ITEM_DAY_PERIOD;
    case 'b': return GCHRON_ITEM_DAY_PERIOD_NOON;
    case 'B': return GCHRON_ITEM_DAY_PERIOD_FLEXIBLE;
    case 'h': return GCHRON_ITEM_HOUR_1_12;
    case 'H': return GCHRON_ITEM_HOUR_0_23;
    case 'K': return GCHRON_ITEM_HOUR_0_11;
    case 'k': return GCHRON_ITEM_HOUR_1_24;
    case 'm': return GCHRON_ITEM_MINUTE;
    case 's': return GCHRON_ITEM_SECOND;
    case 'S': return GCHRON_ITEM_FRACTION;
    case 'A': return GCHRON_ITEM_MILLIS_OF_DAY;
    case 'z': return GCHRON_ITEM_ZONE_ABBREV;
    case 'v':
      return count == 1 || count == 4 ? GCHRON_ITEM_ZONE_GENERIC : -2;
    case 'V':
      switch (count) {
        case 1: return GCHRON_ITEM_ZONE_SHORT_ID;
        case 2: return GCHRON_ITEM_ZONE_ID;
        case 3: return GCHRON_ITEM_ZONE_CITY;
        case 4: return GCHRON_ITEM_ZONE_LOCATION;
        default: return -2;
      }
    case 'X': return GCHRON_ITEM_OFFSET_ISO_Z;
    case 'x': return GCHRON_ITEM_OFFSET_ISO;
    case 'Z': return GCHRON_ITEM_OFFSET_RFC822;
    case 'O': return GCHRON_ITEM_OFFSET_LOCALISED;
    default: return -1;
  }
}

/** Whether a byte is a letter TR35 reserves as a pattern character. */
static bool is_pattern_letter(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/** Compile an LDML pattern. */
static GCHRON_Result compile_ldml(Builder * b, const char * pattern,
    size_t len, GCHRON_Error * err) {
  size_t i = 0;

  while (i < len) {
    char c = pattern[i];

    if (c == '\'') {
      /*
       * TR35's quoting: text between single quotes is literal, and two
       * single quotes are one literal quote. `''` outside a quoted run is
       * also one quote, which is the case a naive reader drops.
       */
      size_t start;
      if (i + 1 < len && pattern[i + 1] == '\'') {
        GCHRON_Result result = push_literal(b, "'", 1);
        if (result != GCHRON_OK) {
          return result;
        }
        i += 2;
        continue;
      }
      i += 1;
      start = i;
      while (i < len) {
        if (pattern[i] == '\'') {
          if (i + 1 < len && pattern[i + 1] == '\'') {
            GCHRON_Result result = push_literal(b, pattern + start,
                i - start + 1);
            if (result != GCHRON_OK) {
              return result;
            }
            i += 2;
            start = i;
            continue;
          }
          break;
        }
        i += 1;
      }
      if (i >= len) {
        return gchron_fail(err, GCHRON_ERR_FORMAT,
            GCHRON_DIAG_UNTERMINATED_QUOTE, start - 1, 1);
      }
      {
        GCHRON_Result result = push_literal(b, pattern + start, i - start);
        if (result != GCHRON_OK) {
          return result;
        }
      }
      i += 1;
      continue;
    }

    if (is_pattern_letter(c)) {
      size_t start = i;
      int kind;
      int count = 0;
      while (i < len && pattern[i] == c) {
        count += 1;
        i += 1;
      }
      if (count > 16) {
        return gchron_fail(err, GCHRON_ERR_FORMAT,
            GCHRON_DIAG_PATTERN_LETTER_RUN, start, i - start);
      }
      b->pattern_at = start;
      b->letter = c;
      kind = ldml_kind(c, count);
      if (kind == -2) {
        return gchron_fail(err, GCHRON_ERR_UNSUPPORTED,
            GCHRON_DIAG_PATTERN_LETTER_RUN, start, i - start);
      }
      if (kind < 0) {
        /*
         * TR35 reserves every ASCII letter as a pattern character, so an
         * unrecognised one is a pattern this library does not implement
         * rather than a literal. Treating it as a literal is how `C` in a
         * pattern silently becomes the letter C instead of an error.
         */
        return gchron_fail(err, GCHRON_ERR_UNSUPPORTED,
            GCHRON_DIAG_PATTERN_LETTER_UNKNOWN, start, i - start);
      }
      {
        GCHRON_Result result = push_item(b, (GCHRON_ItemKind)kind, count);
        if (result != GCHRON_OK) {
          return result;
        }
      }
      continue;
    }

    {
      size_t start = i;
      while (i < len && pattern[i] != '\'' && !is_pattern_letter(pattern[i])) {
        i += 1;
      }
      {
        GCHRON_Result result = push_literal(b, pattern + start, i - start);
        if (result != GCHRON_OK) {
          return result;
        }
      }
    }
  }
  return GCHRON_OK;
}

/**
 * Lower one `strftime` specifier into items.
 *
 * The compound ones expand to the C locale's own definitions, because that is
 * what `%c`, `%x`, `%X` and `%r` mean when nothing has called `setlocale` -
 * and this library never does (design.md section 8.5).
 */
static GCHRON_Result lower_strftime(Builder * b, char specifier, size_t at,
    GCHRON_Error * err) {
  switch (specifier) {
    case '%': return push_literal(b, "%", 1);
    case 'n': return push_literal(b, "\n", 1);
    case 't': return push_literal(b, "\t", 1);

    case 'a': return push_item(b, GCHRON_ITEM_WEEKDAY, 3);
    case 'A': return push_item(b, GCHRON_ITEM_WEEKDAY, 4);
    case 'b': case 'h': return push_item(b, GCHRON_ITEM_MONTH, 3);
    case 'B': return push_item(b, GCHRON_ITEM_MONTH, 4);
    case 'C': return push_item(b, GCHRON_ITEM_CENTURY, 2);
    case 'd': return push_item(b, GCHRON_ITEM_DAY, 2);
    case 'e': return push_item(b, GCHRON_ITEM_DAY_SPACE_PADDED, 2);
    case 'H': return push_item(b, GCHRON_ITEM_HOUR_0_23, 2);
    case 'I': return push_item(b, GCHRON_ITEM_HOUR_1_12, 2);
    case 'j': return push_item(b, GCHRON_ITEM_DAY_OF_YEAR, 3);
    case 'k': return push_item(b, GCHRON_ITEM_HOUR_0_23_SPACE_PADDED, 2);
    case 'l': return push_item(b, GCHRON_ITEM_HOUR_1_12_SPACE_PADDED, 2);
    case 'm': return push_item(b, GCHRON_ITEM_MONTH, 2);
    case 'M': return push_item(b, GCHRON_ITEM_MINUTE, 2);
    case 'p': return push_item(b, GCHRON_ITEM_DAY_PERIOD, 1);
    case 'S': return push_item(b, GCHRON_ITEM_SECOND, 2);
    case 's': return push_item(b, GCHRON_ITEM_EPOCH_SECONDS, 1);
    case 'u': return push_item(b, GCHRON_ITEM_WEEKDAY_ISO_NUMBER, 1);
    case 'w': return push_item(b, GCHRON_ITEM_WEEKDAY_SUNDAY_ZERO, 1);
    case 'g': return push_item(b, GCHRON_ITEM_WEEK_YEAR, 2);
    case 'G': return push_item(b, GCHRON_ITEM_WEEK_YEAR, 4);
    case 'V': return push_item(b, GCHRON_ITEM_WEEK_OF_YEAR, 2);
    case 'y': return push_item(b, GCHRON_ITEM_YEAR, 2);
    case 'Y': return push_item(b, GCHRON_ITEM_EXTENDED_YEAR, 4);
    case 'z': return push_item(b, GCHRON_ITEM_OFFSET_RFC822, 1);
    case 'Z': return push_item(b, GCHRON_ITEM_ZONE_ABBREV, 3);

    /* The compound specifiers, as the C locale defines them. */
    case 'D': {
      GCHRON_Result r = push_item(b, GCHRON_ITEM_MONTH, 2);
      if (r == GCHRON_OK) r = push_literal(b, "/", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_DAY, 2);
      if (r == GCHRON_OK) r = push_literal(b, "/", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_YEAR, 2);
      return r;
    }
    case 'F': {
      GCHRON_Result r = push_item(b, GCHRON_ITEM_EXTENDED_YEAR, 4);
      if (r == GCHRON_OK) r = push_literal(b, "-", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_MONTH, 2);
      if (r == GCHRON_OK) r = push_literal(b, "-", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_DAY, 2);
      return r;
    }
    case 'R': {
      GCHRON_Result r = push_item(b, GCHRON_ITEM_HOUR_0_23, 2);
      if (r == GCHRON_OK) r = push_literal(b, ":", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_MINUTE, 2);
      return r;
    }
    case 'T': case 'X': {
      GCHRON_Result r = push_item(b, GCHRON_ITEM_HOUR_0_23, 2);
      if (r == GCHRON_OK) r = push_literal(b, ":", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_MINUTE, 2);
      if (r == GCHRON_OK) r = push_literal(b, ":", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_SECOND, 2);
      return r;
    }
    case 'r': {
      GCHRON_Result r = push_item(b, GCHRON_ITEM_HOUR_1_12, 2);
      if (r == GCHRON_OK) r = push_literal(b, ":", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_MINUTE, 2);
      if (r == GCHRON_OK) r = push_literal(b, ":", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_SECOND, 2);
      if (r == GCHRON_OK) r = push_literal(b, " ", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_DAY_PERIOD, 1);
      return r;
    }
    case 'x': {
      GCHRON_Result r = push_item(b, GCHRON_ITEM_MONTH, 2);
      if (r == GCHRON_OK) r = push_literal(b, "/", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_DAY, 2);
      if (r == GCHRON_OK) r = push_literal(b, "/", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_YEAR, 2);
      return r;
    }
    case 'c': {
      /* The C locale's `%a %b %e %H:%M:%S %Y`. */
      GCHRON_Result r = push_item(b, GCHRON_ITEM_WEEKDAY, 3);
      if (r == GCHRON_OK) r = push_literal(b, " ", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_MONTH, 3);
      if (r == GCHRON_OK) r = push_literal(b, " ", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_DAY_SPACE_PADDED, 2);
      if (r == GCHRON_OK) r = push_literal(b, " ", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_HOUR_0_23, 2);
      if (r == GCHRON_OK) r = push_literal(b, ":", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_MINUTE, 2);
      if (r == GCHRON_OK) r = push_literal(b, ":", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_SECOND, 2);
      if (r == GCHRON_OK) r = push_literal(b, " ", 1);
      if (r == GCHRON_OK) r = push_item(b, GCHRON_ITEM_EXTENDED_YEAR, 4);
      return r;
    }

    case 'U': case 'W':
      /*
       * Week numbers counted from the first Sunday or Monday of the year,
       * with days before it in "week 0". Neither is the ISO week, neither has
       * an LDML letter, and a caller who wants a week number almost always
       * wants `%V`. Refused rather than approximated.
       */
      return gchron_fail(err, GCHRON_ERR_UNSUPPORTED,
          GCHRON_DIAG_PATTERN_LETTER_UNKNOWN, at, 2);

    default:
      return gchron_fail(err, GCHRON_ERR_UNSUPPORTED,
          GCHRON_DIAG_PATTERN_LETTER_UNKNOWN, at, 2);
  }
}

/** Compile a `strftime` pattern. */
static GCHRON_Result compile_strftime(Builder * b, const char * pattern,
    size_t len, GCHRON_Error * err) {
  size_t i = 0;

  while (i < len) {
    if (pattern[i] != '%') {
      size_t start = i;
      while (i < len && pattern[i] != '%') {
        i += 1;
      }
      {
        GCHRON_Result result = push_literal(b, pattern + start, i - start);
        if (result != GCHRON_OK) {
          return result;
        }
      }
      continue;
    }
    if (i + 1 >= len) {
      return gchron_fail(err, GCHRON_ERR_FORMAT, GCHRON_DIAG_UNEXPECTED_END,
          i, 1);
    }
    {
      /* `%E` and `%O` are locale-alternative modifiers; in the C locale they
       * mean the unmodified specifier, so they are skipped rather than
       * refused. */
      size_t at = i;
      char specifier = pattern[i + 1];
      size_t consumed = 2;
      if ((specifier == 'E' || specifier == 'O') && i + 2 < len) {
        specifier = pattern[i + 2];
        consumed = 3;
      }
      b->pattern_at = at;
      {
        GCHRON_Result result = lower_strftime(b, specifier, at, err);
        if (result != GCHRON_OK) {
          return result;
        }
      }
      i += consumed;
    }
  }
  return GCHRON_OK;
}

/** An upper bound on what one item can produce. */
static size_t item_bound(const GCHRON_FormatItem * item) {
  switch (item->kind) {
    case GCHRON_ITEM_LITERAL: return item->literal_len;
    case GCHRON_ITEM_ERA: return 32;
    case GCHRON_ITEM_MONTH: case GCHRON_ITEM_WEEKDAY:
    case GCHRON_ITEM_WEEKDAY_LOCAL: return 32;
    case GCHRON_ITEM_ZONE_ABBREV: return 40;
    case GCHRON_ITEM_ZONE_ID: return GCHRON_ZONE_ID_MAX;
    case GCHRON_ITEM_ZONE_GENERIC: case GCHRON_ITEM_ZONE_SHORT_ID:
    case GCHRON_ITEM_ZONE_CITY: case GCHRON_ITEM_ZONE_LOCATION:
      return 40;
    case GCHRON_ITEM_YEAR: case GCHRON_ITEM_WEEK_YEAR:
    case GCHRON_ITEM_CYCLIC_YEAR: case GCHRON_ITEM_RELATED_YEAR:
    case GCHRON_ITEM_EXTENDED_YEAR:
      /*
       * The widest year is nine digits, and the count can ask for more
       * padding than that - but a negative year writes its sign *outside*
       * the padding, so the sign is one more byte on top of either. The
       * first spelling of this line took the larger of the count and
       * "9 digits + a sign", which is right until the count exceeds the
       * digits and the sign stops being covered: `uuuuuuuuuuu` on a
       * negative year needed twelve bytes and was promised eleven.
       * `fuzz_format` found it by asserting the bound really bounds.
       */
      return (item->count > 9 ? (size_t)item->count : 9) + 1;
    case GCHRON_ITEM_EPOCH_SECONDS: case GCHRON_ITEM_MODIFIED_JULIAN:
      return 24;
    case GCHRON_ITEM_OFFSET_LOCALISED: return 16;
    case GCHRON_ITEM_FRACTION:
      return item->count > 9 ? (size_t)item->count : 9;
    default:
      return item->count > 12 ? (size_t)item->count : 12;
  }
}

/** Check a request, and run the compiler it names over @p b. */
static GCHRON_Result compile_with(Builder * b, const char * pattern,
    size_t len, GCHRON_FormatSyntax syntax, const GCHRON_Limits * limits,
    GCHRON_Format * out, GCHRON_Error * err) {
  GCHRON_Result result;
  size_t bound = 1; /* the terminating NUL */
  size_t i;

  if (limits->max_format_length != 0 && len > limits->max_format_length) {
    return gchron_fail(err, GCHRON_ERR_LIMIT, GCHRON_DIAG_INPUT_TOO_LONG,
        limits->max_format_length, 0);
  }
  b->max_items = limits->max_format_items;
  result = (syntax == GCHRON_FORMAT_STRFTIME)
      ? compile_strftime(b, pattern, len, err)
      : compile_ldml(b, pattern, len, err);
  if (result != GCHRON_OK) {
    return result;
  }
  for (i = 0; i < b->item_count; ++i) {
    if (!gcu_safe_add_size(bound, item_bound(&b->items[i]), &bound)) {
      return GCHRON_ERR_LIMIT;
    }
  }

  out->allocator = b->allocator;
  out->items = b->items;
  out->item_count = b->item_count;
  out->literals = b->literals;
  out->literal_bytes = b->literal_bytes;
  out->max_length = bound;
  out->is_static = false;
  /* Literal by literal: two halves of a character with a field between them
   * would be well-formed taken together. */
  out->is_unicode = true;
  for (i = 0; i < b->item_count; ++i) {
    const GCHRON_FormatItem * item = &b->items[i];
    if (item->kind == GCHRON_ITEM_LITERAL
        && gcu_utf8_to_utf16_n(b->literals + item->literal_at,
               item->literal_len, NULL, 0, GCU_UTF_REFUSE, NULL, NULL)
            != GCU_UTF_OK) {
      out->is_unicode = false;
    }
  }
  out->in_utc = false;
  return GCHRON_OK;
}

GCHRON_Result gchron_format_compile_into(const char * pattern, size_t len,
    GCHRON_FormatSyntax syntax, const GCHRON_Limits * limits,
    const GCHRON_Allocator * allocator, GCHRON_Format * out,
    GCHRON_Error * err) {
  Builder b;
  GCHRON_Limits defaults;
  GCHRON_Result result;

  if (pattern == NULL || out == NULL) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  if (limits == NULL) {
    gchron_limits_default(&defaults);
    limits = &defaults;
  }
  memset(&b, 0, sizeof(b));
  b.allocator = allocator;
  result = compile_with(&b, pattern, len, syntax, limits, out, err);
  if (result != GCHRON_OK) {
    gcu_allocator_free(allocator, b.items);
    gcu_allocator_free(allocator, b.literals);
  }
  return result;
}

/*--------------------------------------------------------------------------*
 * Patterns in UTF-16
 *--------------------------------------------------------------------------*/

/** Code units of UTF-16 in the first @p bytes of some valid UTF-8. */
static size_t units_in(const char * text, size_t bytes) {
  size_t units = 0;
  size_t i;

  for (i = 0; i < bytes; ++i) {
    unsigned char c = (unsigned char)text[i];
    units += (c & 0xC0) != 0x80 ? 1 : 0;
    units += c >= 0xF0 ? 1 : 0;
  }
  return units;
}

/** Restate an error and the items' positions in code units. */
static void to_units(const char * text, GCHRON_FormatItem * items,
    size_t item_count, GCHRON_Error * err) {
  size_t bytes = 0;
  size_t units = 0;
  size_t i;

  /* The items are in pattern order, so one pass over the text does. */
  for (i = 0; i < item_count; ++i) {
    size_t at = items[i].pattern_at;
    if (at > bytes) {
      units += units_in(text + bytes, at - bytes);
      bytes = at;
    }
    items[i].pattern_at = (uint32_t)units;
  }
  if (err != NULL) {
    /* Only letters and quotes are complained of, and those are ASCII, so the
     * length is the same in both. */
    err->offset = units_in(text, err->offset);
  }
}

/** Convert a pattern into @p text, or say where it is not Unicode. */
static GCHRON_Result pattern_to_utf8(const uint16_t * pattern, size_t len,
    char * text, size_t capacity, size_t * out_bytes, GCHRON_Error * err) {
  size_t at = 0;

  if (gcu_utf16_to_utf8_n(pattern, len, text, capacity, GCU_UTF_REFUSE,
          out_bytes, &at) != GCU_UTF_OK) {
    return gchron_fail(err, GCHRON_ERR_FORMAT, GCHRON_DIAG_PATTERN_ENCODING,
        at, 1);
  }
  return GCHRON_OK;
}

GCHRON_Result gchron_format_compile_utf16(const uint16_t * pattern,
    size_t len, const GCHRON_Limits * limits,
    const GCHRON_Allocator * allocator, GCHRON_Format ** out,
    GCHRON_Error * err) {
  GCHRON_Limits effective;
  GCHRON_Error failure;
  GCHRON_Format * format = NULL;
  char * text;
  size_t bytes = 0;
  size_t capacity;
  GCHRON_Result result;

  gchron_error_clear(err);
  gchron_error_clear(&failure);
  if (out == NULL || (pattern == NULL && len != 0)) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  if (limits != NULL) {
    effective = *limits;
  }
  else {
    gchron_limits_default(&effective);
  }
  if (effective.max_format_length != 0 && len > effective.max_format_length) {
    return gchron_fail(err, GCHRON_ERR_LIMIT, GCHRON_DIAG_INPUT_TOO_LONG,
        effective.max_format_length, 0);
  }
  if (!gcu_safe_mul_size(len, 3, &capacity)
      || !gcu_safe_add_size(capacity, 1, &capacity)) {
    return GCHRON_ERR_LIMIT;
  }
  if (allocator == NULL) {
    allocator = gchron_allocator_default();
  }
  text = (char *)gcu_allocator_malloc(allocator, capacity);
  if (text == NULL) {
    return gchron_fail(err, GCHRON_ERR_OOM, GCHRON_DIAG_NONE, 0, 0);
  }
  result = pattern_to_utf8(pattern, len, text, capacity, &bytes, err);
  if (result == GCHRON_OK) {
    effective.max_format_length = 0; /* checked above, in code units */
    result = gchron_format_compile(text, bytes, GCHRON_FORMAT_LDML,
        &effective, allocator, &format, &failure);
    to_units(text, format != NULL ? format->items : NULL,
        format != NULL ? format->item_count : 0, &failure);
    if (result == GCHRON_OK) {
      *out = format;
    }
    else {
      (void)gchron_fail(err, result, failure.diag, failure.offset,
          failure.length);
    }
  }
  gcu_allocator_free(allocator, text);
  return result;
}

GCHRON_Result gchron_format_compile_fixed(const uint16_t * pattern,
    size_t len, GCHRON_FormatItem * items, char * literals,
    GCHRON_Format * out, GCHRON_Error * err) {
  char text[GCHRON_FIXED_BYTES];
  GCHRON_Limits limits;
  GCHRON_Error failure;
  Builder b;
  size_t bytes = 0;
  GCHRON_Result result;

  result = pattern_to_utf8(pattern, len, text, sizeof(text), &bytes, err);
  if (result != GCHRON_OK) {
    return result;
  }
  memset(&limits, 0, sizeof(limits)); /* the arrays are the limit */
  gchron_error_clear(&failure);
  memset(&b, 0, sizeof(b));
  b.items = items;
  b.item_capacity = GCHRON_FIXED_ITEMS;
  b.literals = literals;
  b.literal_capacity = GCHRON_FIXED_BYTES;
  b.is_fixed = true;
  result = compile_with(&b, text, bytes, GCHRON_FORMAT_LDML, &limits, out,
      &failure);
  to_units(text, items, b.item_count, &failure);
  if (result != GCHRON_OK) {
    return gchron_fail(err, result, failure.diag, failure.offset,
        failure.length);
  }
  return GCHRON_OK;
}

GCHRON_Result gchron_format_compile(const char * pattern, size_t len,
    GCHRON_FormatSyntax syntax, const GCHRON_Limits * limits,
    const GCHRON_Allocator * allocator, GCHRON_Format ** out,
    GCHRON_Error * err) {
  GCHRON_Format * format;
  GCHRON_Result result;

  gchron_error_clear(err);
  if (out == NULL) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  if (allocator == NULL) {
    allocator = gchron_allocator_default();
  }
  format = (GCHRON_Format *)gcu_allocator_calloc(allocator, 1,
      sizeof(GCHRON_Format));
  if (format == NULL) {
    return GCHRON_ERR_OOM;
  }
  result = gchron_format_compile_into(pattern, len, syntax, limits, allocator,
      format, err);
  if (result != GCHRON_OK) {
    gcu_allocator_free(allocator, format);
    return result;
  }
  *out = format;
  return GCHRON_OK;
}

void gchron_format_destroy(GCHRON_Format * format) {
  if (format == NULL || format->is_static) {
    /* A named format is static, and a caller holding "whichever format was
     * chosen" should not have to remember which kind it is. */
    return;
  }
  gcu_allocator_free(format->allocator, format->items);
  gcu_allocator_free(format->allocator, format->literals);
  gcu_allocator_free(format->allocator, format);
}

GCHRON_Result gchron_format_max_length(const GCHRON_Format * format,
    size_t * out) {
  if (format == NULL || out == NULL) {
    return GCHRON_ERR_INVALID;
  }
  *out = format->max_length;
  return GCHRON_OK;
}
