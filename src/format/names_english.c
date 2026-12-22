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
 * The names this library ships: the root locale, in English.
 *
 * **Nothing here reads `LC_TIME`, or any other locale setting.** `text`
 * learned in `src/text_number.c` what a locale does to `printf` - a comma
 * decimal separator turning valid JSON into invalid JSON - and a time
 * library's exposure is a hundred times wider: month names, day names, the
 * first day of the week, the era, and the day period all move under a library
 * that consults one (design.md section 8.5).
 *
 * An application that wants other languages supplies a GCHRON_Names backed by
 * CLDR, through the same seam `text`'s `GTEXT_JSON_Regex_Provider` uses: the
 * library defines the interface and ships the minimum, and the dependency
 * decision stays with the application.
 */

#include <ghoti.io/chron/format.h>
#include <ghoti.io/chron/macros.h>
#include <stddef.h>
#include <stdint.h>

/** A name, with its length counted by the compiler. */
#define NAME(text) { u"" text, sizeof(u"" text) / sizeof(uint16_t) - 1 }
#define NO_NAME { NULL, 0 }

/** Month names, indexed 1..12. */
static const GCHRON_NameText MONTH_WIDE[13] = {
  NO_NAME, NAME("January"), NAME("February"), NAME("March"), NAME("April"),
  NAME("May"), NAME("June"), NAME("July"), NAME("August"), NAME("September"),
  NAME("October"), NAME("November"), NAME("December")
};

static const GCHRON_NameText MONTH_ABBREVIATED[13] = {
  NO_NAME, NAME("Jan"), NAME("Feb"), NAME("Mar"), NAME("Apr"), NAME("May"),
  NAME("Jun"), NAME("Jul"), NAME("Aug"), NAME("Sep"), NAME("Oct"),
  NAME("Nov"), NAME("Dec")
};

/*
 * Narrow names are **not unique** - January, June and July are all "J" - and
 * exist for a calendar grid's column headings and nothing else. A caller that
 * parses them back cannot; no parser in this library accepts one.
 */
static const GCHRON_NameText MONTH_NARROW[13] = {
  NO_NAME, NAME("J"), NAME("F"), NAME("M"), NAME("A"), NAME("M"), NAME("J"),
  NAME("J"), NAME("A"), NAME("S"), NAME("O"), NAME("N"), NAME("D")
};

/** Day names, ISO-indexed: 1 is Monday, 7 is Sunday. */
static const GCHRON_NameText WEEKDAY_WIDE[8] = {
  NO_NAME, NAME("Monday"), NAME("Tuesday"), NAME("Wednesday"),
  NAME("Thursday"), NAME("Friday"), NAME("Saturday"), NAME("Sunday")
};

static const GCHRON_NameText WEEKDAY_ABBREVIATED[8] = {
  NO_NAME, NAME("Mon"), NAME("Tue"), NAME("Wed"), NAME("Thu"), NAME("Fri"),
  NAME("Sat"), NAME("Sun")
};

static const GCHRON_NameText WEEKDAY_NARROW[8] = {
  NO_NAME, NAME("M"), NAME("T"), NAME("W"), NAME("T"), NAME("F"), NAME("S"),
  NAME("S")
};

/** TR35's short width, which English CLDR spells with two letters. */
static const GCHRON_NameText WEEKDAY_SHORT[8] = {
  NO_NAME, NAME("Mo"), NAME("Tu"), NAME("We"), NAME("Th"), NAME("Fr"),
  NAME("Sa"), NAME("Su")
};

/*
 * "BCE" and "CE" rather than "BC" and "AD", because this library numbers
 * years astronomically - year 0 exists and is 1 BCE - and the common-era
 * spelling is the one that pairs with that numbering without implying a claim
 * the arithmetic does not make.
 */
static const GCHRON_NameText ERA_WIDE[2] = {
  NAME("Before Common Era"), NAME("Common Era")
};

static const GCHRON_NameText ERA_ABBREVIATED[2] = { NAME("BCE"), NAME("CE") };
static const GCHRON_NameText ERA_NARROW[2] = { NAME("B"), NAME("C") };

/** Quarters, indexed 1..4, as the root locale has them at every length. */
static const GCHRON_NameText QUARTER[5] = {
  NO_NAME, NAME("Q1"), NAME("Q2"), NAME("Q3"), NAME("Q4")
};

static const GCHRON_NameText QUARTER_NARROW[5] = {
  NO_NAME, NAME("1"), NAME("2"), NAME("3"), NAME("4")
};

/* AM and PM only: this table has no words for noon and midnight, so `b`
 * writes what `a` does. */
static const GCHRON_NameText PERIOD_WIDE[2] = { NAME("AM"), NAME("PM") };
static const GCHRON_NameText PERIOD_NARROW[2] = { NAME("a"), NAME("p") };

/* CLDR's root formats. There is no form for a zero offset; see
 * GCHRON_NAME_FIELD_GMT_ZERO. */
static const GCHRON_NameText GMT_FORMAT = NAME("GMT{0}");
static const GCHRON_NameText GMT_HOURS = NAME("+HH:mm;-HH:mm");

/** Pick from a table whose valid indexes are low..high. */
static bool pick(const GCHRON_NameText * table, int32_t low, int32_t high,
    int32_t index, GCHRON_NameText * out) {
  if (index < low || index > high) {
    return false;
  }
  *out = table[index];
  return true;
}

/** The table for a width, of the four a field can have. */
static const GCHRON_NameText * by_width(GCHRON_NameWidth width,
    const GCHRON_NameText * wide, const GCHRON_NameText * abbreviated,
    const GCHRON_NameText * narrow, const GCHRON_NameText * brief) {
  switch (width) {
    case GCHRON_NAME_WIDE: return wide;
    case GCHRON_NAME_NARROW: return narrow;
    case GCHRON_NAME_SHORT: return brief;
    case GCHRON_NAME_ABBREVIATED:
    default: return abbreviated;
  }
}

static bool english_name(const GCHRON_Names * self,
    const GCHRON_NameQuery * query, uint16_t * scratch,
    GCHRON_NameText * out) {
  (void)self;
  switch (query->field) {
    case GCHRON_NAME_FIELD_MONTH:
      /* Months have no short width in TR35; the abbreviated one is what a
       * provider falls back to. */
      return pick(by_width(query->width, MONTH_WIDE, MONTH_ABBREVIATED,
          MONTH_NARROW, MONTH_ABBREVIATED), 1, 12, query->index, out);

    case GCHRON_NAME_FIELD_WEEKDAY:
      return pick(by_width(query->width, WEEKDAY_WIDE, WEEKDAY_ABBREVIATED,
          WEEKDAY_NARROW, WEEKDAY_SHORT), 1, 7, query->index, out);

    case GCHRON_NAME_FIELD_ERA:
      return pick(by_width(query->width, ERA_WIDE, ERA_ABBREVIATED,
          ERA_NARROW, ERA_ABBREVIATED), 0, 1, query->index, out);

    case GCHRON_NAME_FIELD_QUARTER:
      return pick(by_width(query->width, QUARTER, QUARTER, QUARTER_NARROW,
          QUARTER), 1, 4, query->index, out);

    case GCHRON_NAME_FIELD_DAY_PERIOD:
      return pick(by_width(query->width, PERIOD_WIDE, PERIOD_WIDE,
          PERIOD_NARROW, PERIOD_WIDE), 0, 1, query->index, out);

    case GCHRON_NAME_FIELD_ZONE_SPECIFIC: {
      /* The database's own abbreviation, which is English where it is a word
       * at all. It is what `date` prints and what a log line wants. */
      const char * from = query->zone->abbreviation;
      size_t i = 0;
      if (from == NULL) {
        return false;
      }
      for (; from[i] != '\0'; ++i) {
        if (i >= GCHRON_NAME_MAX) {
          return false;
        }
        scratch[i] = (uint16_t)(unsigned char)from[i];
      }
      out->units = scratch;
      out->length = i;
      return true;
    }

    case GCHRON_NAME_FIELD_GMT_FORMAT:
      *out = GMT_FORMAT;
      return true;

    case GCHRON_NAME_FIELD_GMT_HOURS:
      *out = GMT_HOURS;
      return true;

    default:
      return false;
  }
}

static const GCHRON_Names ENGLISH = {
  "root",
  english_name,
  /* ISO 8601's week: Monday first, and week 1 is the one holding four days
   * of the new year. The root locale is the ISO one; a CLDR-backed provider
   * says something different for the United States, which is precisely the
   * kind of thing that belongs behind this seam rather than in a constant. */
  1,
  4,
  NULL
};

const GCHRON_Names * gchron_names_english(void) {
  return &ENGLISH;
}
