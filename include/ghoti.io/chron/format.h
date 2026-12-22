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
 * Formatting: turning a value into text a person reads.
 *
 * This is the part that needs data beyond the value itself: month names,
 * day names and era names. Include this header to get them.
 *
 * A pattern is **compiled once** into a GCHRON_Format, immutable and
 * shareable, and applied many times - the same shape as `GRX_Regex` and for
 * the same reasons: the pattern is checked once, its errors are reported with
 * an offset, and a hostile pattern is bounded at compile time. In `ctang` a
 * pattern comes from a template and a template may come from a user, which is
 * why that matters here as much as it does in `regex`.
 *
 * Reference: Unicode TR35 part 4, *Dates* - the LDML pattern letters;
 * `strftime(3)`; RFC 9110 section 5.6.7 (HTTP-date); RFC 5322 sections 3.3
 * and 4.3.
 */

#ifndef GHOTI_IO_GCHRON_FORMAT_H
#define GHOTI_IO_GCHRON_FORMAT_H

#include <ghoti.io/chron/allocator.h>
#include <ghoti.io/chron/calendar.h>
#include <ghoti.io/chron/civil.h>
#include <ghoti.io/chron/clock.h>
#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/instant.h>
#include <ghoti.io/chron/macros.h>
#include <ghoti.io/chron/offset.h>
#include <ghoti.io/chron/parse.h>
#include <ghoti.io/chron/zoned.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*--------------------------------------------------------------------------*
 * Names
 *--------------------------------------------------------------------------*/

/** Forward declaration, so the vtable can name its own type. */
typedef struct GCHRON_Names GCHRON_Names;

/** The longest name a provider may answer with, in UTF-16 code units. */
#define GCHRON_NAME_MAX ((size_t)256)

/**
 * @brief How long a name a caller is asking for.
 *
 * TR35's four widths. A provider that has no name at a given width should
 * fall back to the abbreviated one rather than answer with nothing - CLDR's
 * own root locale has no wide or short weekday names and does exactly that.
 */
typedef enum {
  GCHRON_NAME_WIDE = 0,       ///< `January`, `Monday`. LDML `MMMM`, `EEEE`.
  GCHRON_NAME_ABBREVIATED,    ///< `Jan`, `Mon`. LDML `MMM`, `EEE`.
  GCHRON_NAME_NARROW,         ///< `J`, `M`. Not unique, and only for a grid.
  GCHRON_NAME_SHORT           ///< `Mo`, `Tu`. LDML `EEEEEE`; weekdays only.
} GCHRON_NameWidth;

/** @brief Where a name will stand, which some languages inflect it for. */
typedef enum {
  GCHRON_NAME_FORMAT = 0,     ///< Inside a date: `M`, `E`, `Q`, `a`.
  GCHRON_NAME_STANDALONE,     ///< By itself, as a heading: `L`, `c`, `q`.
  GCHRON_NAME_NUMERIC         ///< Beside a number; only for a month pattern.
} GCHRON_NameContext;

/** @brief What a name names, and so what GCHRON_NameQuery::index counts. */
typedef enum {
  /** An era, numbered by the calendar. 0 is BCE and 1 is CE. */
  GCHRON_NAME_FIELD_ERA = 0,
  /** A year of the sexagenary cycle, 1..60. */
  GCHRON_NAME_FIELD_CYCLIC_YEAR,
  /** A quarter, 1..4. */
  GCHRON_NAME_FIELD_QUARTER,
  /** A month, 1..12, or further for a calendar with more. */
  GCHRON_NAME_FIELD_MONTH,
  /**
   * What a leap month does to the month's name or number: a pattern holding
   * `{0}`. The index is a ::GCHRON_MonthForm. Nothing for a month *after* a
   * leap month means it is written plainly; nothing for a leap month is a
   * refusal, since the two months would read the same.
   */
  GCHRON_NAME_FIELD_MONTH_PATTERN,
  /** A day of the week, ISO-numbered: 1 is Monday, 7 is Sunday. */
  GCHRON_NAME_FIELD_WEEKDAY,
  /**
   * 0 is AM and 1 is PM, which every provider has. 2 is midnight and 3 is
   * noon, asked for by `b` and `B` when the time is exactly that; nothing
   * means the locale does not use the word, and AM or PM is written.
   */
  GCHRON_NAME_FIELD_DAY_PERIOD,
  /**
   * The part of the day, for `B`: "in the afternoon". The index is the minute
   * of the day, 0..1439, because which minutes make up which part is the
   * locale's. Nothing means it has no such rules, and AM or PM is written.
   */
  GCHRON_NAME_FIELD_FLEXIBLE_DAY_PERIOD,
  /** "Pacific Daylight Time": `z`, `zzzz`. Nothing: the offset is written. */
  GCHRON_NAME_FIELD_ZONE_SPECIFIC,
  /** "Pacific Time": `v`, `vvvv`. Nothing: as `VVVV`. */
  GCHRON_NAME_FIELD_ZONE_GENERIC,
  /** "Los Angeles Time": `VVVV`. Nothing: the offset is written. */
  GCHRON_NAME_FIELD_ZONE_LOCATION,
  /** "Los Angeles": `VVV`. Nothing is a refusal. */
  GCHRON_NAME_FIELD_ZONE_CITY,
  /** The zone's CLDR short identifier, "uslax": `V`. Nothing is a refusal. */
  GCHRON_NAME_FIELD_ZONE_SHORT_ID,
  /** The localised GMT format, `GMT{0}`. Nothing is a refusal. */
  GCHRON_NAME_FIELD_GMT_FORMAT,
  /**
   * The localised GMT format of a zero offset. Nothing means it is written as
   * every other offset is, `GMT+0`, which is what ICU does since CLDR 48.
   */
  GCHRON_NAME_FIELD_GMT_ZERO,
  /** CLDR's hourFormat, `+HH:mm;-HH:mm`. Nothing is a refusal. */
  GCHRON_NAME_FIELD_GMT_HOURS,
  /** The sign of a negative number. Nothing means `-`. */
  GCHRON_NAME_FIELD_MINUS_SIGN,
  /**
   * The number itself, in a numbering system that is not ten digits: Hebrew
   * numerals, or the first year of a Japanese era. Asked for only where
   * GCHRON_FieldDigits says so. The index is the number, never negative, and
   * nothing means it is written in digits.
   */
  GCHRON_NAME_FIELD_NUMERAL,
  GCHRON_NAME_FIELD_COUNT ///< Closes the enum.
} GCHRON_NameField;

/** @brief The zone a zone name is wanted for. */
typedef struct GCHRON_NameZone {
  const char * id;            ///< As asked for, or NULL for a nameless zone.
  const char * canonical_id;  ///< What a link resolved to, or NULL.
  const char * abbreviation;  ///< The database's own, or NULL.
  int64_t unix_seconds;       ///< When; a zone's names change over time.
  int32_t offset_sec;         ///< Seconds ahead of UTC then.
  bool is_dst;                ///< Whether that was daylight-saving time.
} GCHRON_NameZone;

/**
 * @brief One question to a names provider.
 *
 * A provider answers the fields it knows and nothing for the rest, so a field
 * added later is one it already declines.
 */
typedef struct GCHRON_NameQuery {
  GCHRON_NameField field;       ///< What is to be named.
  GCHRON_NameContext context;   ///< Where the name will stand.
  GCHRON_NameWidth width;       ///< How long it may be.
  int32_t index;                ///< Which one; see ::GCHRON_NameField.
  bool leap_year;               ///< The date's year is a leap year.
  const GCHRON_Calendar * calendar; ///< Whose months and eras. Never NULL.
  const GCHRON_NameZone * zone; ///< Which zone, and when. Never NULL.
} GCHRON_NameQuery;

/** @brief A name: UTF-16 code units, counted and not terminated. */
typedef struct GCHRON_NameText {
  const uint16_t * units; ///< Well-formed UTF-16.
  size_t length;          ///< Code units, at most ::GCHRON_NAME_MAX.
} GCHRON_NameText;

/**
 * @brief Where every word in a formatted date comes from.
 *
 * The library ships one, gchron_names_english(), which is the root/C-locale
 * table and is what every named format uses. **It never reads `LC_TIME` or
 * any other locale setting** - a time library's exposure to one is far wider
 * than `printf`'s (design.md section 8.5).
 *
 * An application that has CLDR supplies a provider backed by it. The library
 * defines the interface and ships the minimum; the dependency decision stays
 * with the application.
 */
struct GCHRON_Names {
  /** An identifier for the locale this provider speaks, e.g. `"root"`. */
  const char * id;

  /**
   * Answer one question.
   *
   * Called a bounded number of times for each field written. It must not
   * call back into the format in progress, and must be safe to call from
   * every thread that shares the provider.
   *
   * @param self This provider.
   * @param query What is wanted.
   * @param scratch ::GCHRON_NAME_MAX code units the provider may compose an
   *   answer in, so that it needs neither an allocation nor a static buffer.
   * @param out Receives the name: @p scratch, or storage that outlives the
   *   formatting call.
   * @return `true` with @p out set, or `false` for no such name. A name that
   *   is too long or is not well-formed UTF-16 fails the call with
   *   ::GCHRON_DIAG_NAME_UNUSABLE.
   */
  bool (*name)(const GCHRON_Names * self, const GCHRON_NameQuery * query,
      uint16_t * scratch, GCHRON_NameText * out);

  /** Which day the week starts on, ISO-numbered. 1 for the root locale. */
  int first_day_of_week;

  /** How many days of the new year week 1 must contain. 4 for ISO 8601. */
  int minimum_days_in_first_week;

  /** Whatever the implementation needs. Ignored by this library. */
  const void * ctx;
};

/**
 * @brief The names this library ships: the root locale, in English.
 *
 * @return A borrowed, immutable provider that lives for the life of the
 *   program. Never freed.
 */
GCHRON_API const GCHRON_Names * gchron_names_english(void);

/*--------------------------------------------------------------------------*
 * Compiling a pattern
 *--------------------------------------------------------------------------*/

/** Which pattern language a string is written in. */
typedef enum {
  /**
   * Unicode TR35's letters: `yyyy-MM-dd'T'HH:mm:ssXXX`.
   *
   * Zero, because it is the native one. Chosen over `strftime` because it is
   * the international standard, because it is the most expressive - `VV` for
   * a zone identifier, `xxx` versus `XXX` for offset spelling, `G` for eras -
   * and because ICU speaks it natively and **ICU is the oracle**: a pattern's
   * meaning is defined as what `icu::SimpleDateFormat` does with it in the
   * root locale (design.md section 8.3).
   */
  GCHRON_FORMAT_LDML = 0,

  /**
   * C's `strftime` letters: `%Y-%m-%dT%H:%M:%S%z`.
   *
   * Lowered to the same compiled program, so that everything below the
   * compiler is one implementation. Covers C, Python, Ruby and Rust
   * `chrono`.
   */
  GCHRON_FORMAT_STRFTIME
} GCHRON_FormatSyntax;

/**
 * @brief A compiled pattern.
 *
 * Immutable once created and safe to share between threads. Created with
 * gchron_format_compile(), destroyed with gchron_format_destroy().
 */
typedef struct GCHRON_Format GCHRON_Format;

/**
 * @brief Compile a pattern.
 *
 * @param pattern The pattern. Not assumed to be NUL-terminated, and **may
 *   contain a NUL**, which becomes a literal NUL in the output - so a caller
 *   measuring that output with `strlen` would stop early. The reported length
 *   is the authority, as it is for every writer in this library.
 * @param len Bytes of pattern.
 * @param syntax Which pattern language it is written in.
 * @param limits Caps on the pattern. NULL means gchron_limits_default().
 * @param allocator Allocator. NULL means gchron_allocator_default().
 * @param out Receives the compiled pattern; untouched on failure.
 * @param err Receives the failure and the offset into @p pattern that caused
 *   it. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT for a pattern that is not this
 *   syntax; GCHRON_ERR_UNSUPPORTED for a letter this library does not
 *   implement; GCHRON_ERR_LIMIT; GCHRON_ERR_OOM.
 */
GCHRON_API GCHRON_Result gchron_format_compile(const char * pattern,
    size_t len, GCHRON_FormatSyntax syntax, const GCHRON_Limits * limits,
    const GCHRON_Allocator * allocator, GCHRON_Format ** out,
    GCHRON_Error * err);

/**
 * @brief Destroy a compiled pattern.
 *
 * A named format from gchron_format_named() is static, and passing one here
 * is ignored - so a caller holding "whichever format was chosen" need not
 * remember which kind it is.
 *
 * @param format The format. NULL is ignored.
 */
GCHRON_API void gchron_format_destroy(GCHRON_Format * format);

/**
 * @brief The longest output this format can produce, the NUL included.
 *
 * design.md section 8.6: there is no allocating variant, so a caller needs a
 * bound. This is an upper bound and not a promise of exactness. It is for
 * gchron_names_english() and ASCII digits; with a provider or digits of your
 * own, ask the formatter for the length with an empty buffer.
 *
 * @param format A compiled format.
 * @param out Receives the bound on success; untouched on failure.
 * @return GCHRON_OK, or GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_format_max_length(
    const GCHRON_Format * format, size_t * out);

/*--------------------------------------------------------------------------*
 * Named formats
 *--------------------------------------------------------------------------*/

/**
 * @brief The formats that have names, so that nobody types them by hand.
 *
 * Mistake M8 is `YYYY` where `yyyy` was meant - the week-based year, which is
 * right for fifty-one weeks a year and wrong over New Year. A named format is
 * a timestamp somebody has already got right.
 *
 * All but one print the value they are given. ::GCHRON_NAMED_HTTP moves it
 * into UTC first, because an HTTP-date *is* UTC - RFC 9110 section 5.6.7 -
 * and its grammar says so with a literal `GMT` that a pattern has no way to
 * honour on its own. It is the same conversion gchron_write_http_date()
 * performs, so the two agree for any offset.
 */
typedef enum {
  GCHRON_NAMED_RFC3339 = 0,     ///< `2026-09-20T15:30:00Z`
  GCHRON_NAMED_RFC3339_NANOS,   ///< `2026-09-20T15:30:00.123456789Z`
  GCHRON_NAMED_RFC9557,         ///< `2026-09-20T17:30:00+02:00[Europe/Paris]`
  GCHRON_NAMED_ISO8601_BASIC,   ///< `20260920T153000Z`
  GCHRON_NAMED_ISO_WEEK,        ///< `2026-W38-7`
  GCHRON_NAMED_ISO_ORDINAL,     ///< `2026-263`
  GCHRON_NAMED_HTTP,            ///< `Sun, 20 Sep 2026 15:30:00 GMT`
  GCHRON_NAMED_RFC5322,         ///< `Sun, 20 Sep 2026 17:30:00 +0200`
  GCHRON_NAMED_COUNT
} GCHRON_NamedFormat;

/**
 * @brief A pre-compiled named format.
 *
 * Every one has a matching parser, and `tests/unit/test_format.cpp` puts all
 * of them through `parse(write(x))`. What comes back is the instant, in every
 * case. What else comes back depends on what the format can hold, and
 * design.md section 12.1 property 3 asks for the loss to be the documented
 * one rather than a discovered one:
 *
 * - ::GCHRON_NAMED_ISO_WEEK and ::GCHRON_NAMED_ISO_ORDINAL write a date and
 *   no time of day, so they read back through gchron_parsed_to_date() and
 *   gchron_parsed_to_datetime() refuses them.
 * - ::GCHRON_NAMED_HTTP is GMT and says nothing about where the sender was,
 *   so a value at `+02:00` reads back as the same instant at `+00:00`.
 * - The other five lose nothing.
 *
 * ::GCHRON_NAMED_RFC9557 needs gchron_format_zoned(): `VV` names a zone, and
 * an offset is not one. For a zone that has no name it is
 * ::GCHRON_ERR_UNSUPPORTED, per GCHRON_FormatContext::zone - where
 * gchron_write_rfc9557() writes plain RFC 3339 instead, which is valid RFC
 * 9557 and loses nothing because there was no name to lose. Reach for the
 * writer when the zone may be a fixed offset or a `TZ` rule, and for this
 * when a missing identifier should be an error.
 *
 * @param named Which one.
 * @return A borrowed, immutable format, or NULL for a value outside the enum.
 *   Never freed; passing it to gchron_format_destroy() is ignored.
 */
GCHRON_API const GCHRON_Format * gchron_format_named(
    GCHRON_NamedFormat named);

/*--------------------------------------------------------------------------*
 * Applying a format
 *--------------------------------------------------------------------------*/

/** The most entries GCHRON_FormatContext::field_digits may have. */
#define GCHRON_FIELD_DIGITS_MAX ((size_t)32)

/**
 * @brief A numbering system for one pattern letter.
 *
 * CLDR gives some patterns one: `d` in Chinese numerals beside a year in
 * ASCII digits, or `y` as Japan writes the first year of an era.
 */
typedef struct GCHRON_FieldDigits {
  char letter;             ///< The LDML letter, such as `y`.
  /** Ten code points, or NULL to ask for ::GCHRON_NAME_FIELD_NUMERAL. */
  const uint32_t * digits;
} GCHRON_FieldDigits;

/**
 * @brief Everything a format might need beyond the value itself.
 *
 * A zero-initialised struct means the English names, the Gregorian calendar
 * and no zone, which is what a civil value formatted with a civil pattern
 * needs.
 */
typedef struct GCHRON_FormatContext {
  /** Month, day and era names. NULL means gchron_names_english(). */
  const GCHRON_Names * names;

  /** The calendar the value is written in. NULL means Gregorian. */
  const GCHRON_Calendar * calendar;

  /**
   * The zone, for the pattern letters that name one.
   *
   * NULL when there is none, and then the letters that name a zone report
   * GCHRON_ERR_UNSUPPORTED rather than inventing a name. With a zone, a name
   * the provider does not have is written as the localised GMT offset, by
   * TR35's fallbacks; `V` and `VVV` have none, and are refused.
   */
  const GCHRON_Zone * zone;

  /** The offset to print, in seconds ahead of UTC. */
  int32_t offset_sec;

  /** Whether the offset is RFC 3339 section 4.3's *unknown*. */
  bool offset_unknown;

  /**
   * What the zone called this moment, e.g. `"EST"`. May be NULL. With no zone
   * and a zero offset, an instant's `"UTC"` is that zone, by that identifier.
   */
  const char * abbreviation;

  /** Whether the zone considered this daylight-saving time. */
  bool is_dst;

  /**
   * The ten digits to write numbers in, zero first, as code points. NULL
   * means ASCII. The ISO 8601 and RFC 822 offsets (`X`, `x`, `Z`) are ASCII
   * whatever this says; they are machine formats.
   */
  const uint32_t * digits;

  /** Letters whose numbers are written otherwise. May be NULL. */
  const GCHRON_FieldDigits * field_digits;

  /** Entries at @ref field_digits, at most ::GCHRON_FIELD_DIGITS_MAX. */
  size_t field_digit_count;
} GCHRON_FormatContext;

/**
 * @brief Format a civil date-time.
 *
 * The output contract is parse.h's: the buffer receives a NUL-terminated
 * string, @p out_len is its length without the NUL, and a buffer too small is
 * GCHRON_ERR_LIMIT with @p out_len set to the length the output would have
 * had - so a zero-length buffer asks for the length alone.
 *
 * @param format A compiled format.
 * @param dt A valid civil date-time.
 * @param context Names, calendar and zone. NULL means the defaults.
 * @param buf Where to write. May be NULL only when @p buf_len is 0.
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length written, without the NUL. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_LIMIT; GCHRON_ERR_UNSUPPORTED when a letter
 *   needs something the context does not carry; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_format_datetime(const GCHRON_Format * format,
    const GCHRON_DateTime * dt, const GCHRON_FormatContext * context,
    char * buf, size_t buf_len, size_t * out_len);

/**
 * @brief Format an offset date-time.
 *
 * Fills the context's offset from the value, so a caller need not.
 *
 * **An unknown offset is written as a negative zero**, in the shape the letter
 * uses for an offset it knows. `GCHRON_OffsetDateTime::offset_unknown` is RFC
 * 3339 §4.3's *offset unknown*, whose canonical text is `-00:00` - but `X`,
 * `XX`, `XXXX` and `Z`..`ZZZ` are the ISO 8601 *basic* format and have no colon
 * to write, so the sign is the portable half of the convention and the shape
 * follows the pattern: `X` writes `-00`, `XX` and `XXXX` write `-0000`, `XXX`
 * and `XXXXX` write `-00:00`, and `x`..`xxxxx` write the same as their
 * uppercase counterparts, never `Z`. gchron_format_parse() reads any of them
 * back as unknown, because what it keys on is a negative sign with a zero
 * magnitude rather than one spelling.
 *
 * `O` writes `GMT-0` and `OOOO` and `ZZZZ` write `GMT-00:00`, so the rule has no
 * exception. A bare `GMT` would be the obvious alternative and is the wrong one:
 * it is what CLDR's `gmtZeroFormat` means and what every ICU up to 76.1 wrote
 * for a *known* zero offset, which this library still has to accept on input -
 * so writing it for an unknown offset would produce text no reader can tell
 * apart from another writer's known zero. None of these is CLDR's
 * `gmtUnknownFormat`, which answers a different question: a zone whose offset
 * the formatter could not determine, rather than a sender who withheld one.
 *
 * The interop encoders are unaffected and keep writing `-00:00` exactly, which
 * their own grammars require; see parse.h.
 *
 * @param format A compiled format.
 * @param odt A valid offset date-time.
 * @param context Names and calendar. NULL means the defaults.
 * @param buf Where to write; see gchron_format_datetime().
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length written, without the NUL. May be NULL.
 * @return As gchron_format_datetime().
 */
GCHRON_API GCHRON_Result gchron_format_offset(const GCHRON_Format * format,
    const GCHRON_OffsetDateTime * odt, const GCHRON_FormatContext * context,
    char * buf, size_t buf_len, size_t * out_len);

/**
 * @brief Format a zoned date-time.
 *
 * Fills the context's zone, offset, abbreviation and daylight-saving flag
 * from the value, so that every pattern letter that names a zone works.
 *
 * @param format A compiled format.
 * @param zoned A valid zoned date-time.
 * @param context Names and calendar. NULL means the defaults.
 * @param buf Where to write; see gchron_format_datetime().
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length written, without the NUL. May be NULL.
 * @return As gchron_format_datetime().
 */
GCHRON_API GCHRON_Result gchron_format_zoned(const GCHRON_Format * format,
    const GCHRON_ZonedDateTime * zoned, const GCHRON_FormatContext * context,
    char * buf, size_t buf_len, size_t * out_len);

/*--------------------------------------------------------------------------*
 * UTF-16, and the parts of the output
 *--------------------------------------------------------------------------*/

/**
 * @brief What a stretch of formatted output is.
 *
 * The names in quotation marks are ECMA-402's, section 11.5. The rest are
 * fields its options cannot ask for.
 */
typedef enum {
  GCHRON_PART_LITERAL = 0,       ///< "literal": the pattern's own text.
  GCHRON_PART_ERA,               ///< "era".
  GCHRON_PART_YEAR,              ///< "year".
  GCHRON_PART_YEAR_NAME,         ///< "yearName".
  GCHRON_PART_RELATED_YEAR,      ///< "relatedYear".
  GCHRON_PART_MONTH,             ///< "month".
  GCHRON_PART_WEEKDAY,           ///< "weekday".
  GCHRON_PART_DAY,               ///< "day".
  GCHRON_PART_DAY_PERIOD,        ///< "dayPeriod".
  GCHRON_PART_HOUR,              ///< "hour".
  GCHRON_PART_MINUTE,            ///< "minute".
  GCHRON_PART_SECOND,            ///< "second".
  GCHRON_PART_FRACTIONAL_SECOND, ///< "fractionalSecond".
  GCHRON_PART_TIME_ZONE_NAME,    ///< "timeZoneName": every zone letter.
  GCHRON_PART_QUARTER,           ///< `Q`, `q`.
  GCHRON_PART_WEEK,              ///< `w`, `W`, `F`.
  GCHRON_PART_WEEK_YEAR,         ///< `Y`.
  GCHRON_PART_DAY_COUNT,         ///< `D`, `g`.
  GCHRON_PART_TIME_COUNT,        ///< `A`, and `strftime`'s `%s`.
  GCHRON_PART_COUNT              ///< Closes the enum.
} GCHRON_PartType;

/** @brief One part: the code units `[start, start + length)`. */
typedef struct GCHRON_FormatPart {
  GCHRON_PartType type; ///< What it is.
  size_t start;         ///< Its first code unit.
  size_t length;        ///< How many it has; never 0.
} GCHRON_FormatPart;

/**
 * @brief Where the UTF-16 formatters write.
 *
 * The caller sets the buffers and their capacities; the call sets the counts.
 * The parts are in order, none is empty, and together they cover the output.
 */
typedef struct GCHRON_FormatOutput {
  uint16_t * units;          ///< May be NULL when @ref unit_capacity is 0.
  size_t unit_capacity;      ///< Code units available.
  GCHRON_FormatPart * parts; ///< NULL when the parts are not wanted.
  size_t part_capacity;      ///< Parts available; 0 when it is NULL.
  size_t unit_count;         ///< Code units written, or needed.
  size_t part_count;         ///< Parts written, or needed.
} GCHRON_FormatOutput;

/** The longest pattern gchron_format_pattern_utf16() takes, in code units. */
#define GCHRON_PATTERN_UNITS_MAX ((size_t)256)

/**
 * @brief Compile an LDML pattern that is in UTF-16.
 *
 * As gchron_format_compile(), with offsets and lengths, those in @p err
 * included, in code units. The result can be used with every formatter here.
 *
 * @param pattern The pattern.
 * @param len Code units of pattern.
 * @param limits Caps on the pattern. NULL means gchron_limits_default().
 * @param allocator Allocator. NULL means gchron_allocator_default().
 * @param out Receives the compiled pattern; untouched on failure.
 * @param err Receives the failure and its offset. May be NULL.
 * @return As gchron_format_compile(); GCHRON_ERR_FORMAT also for a lone
 *   surrogate.
 */
GCHRON_API GCHRON_Result gchron_format_compile_utf16(
    const uint16_t * pattern, size_t len, const GCHRON_Limits * limits,
    const GCHRON_Allocator * allocator, GCHRON_Format ** out,
    GCHRON_Error * err);

/**
 * @brief Format an instant, as read in a zone, into UTF-16 and typed parts.
 *
 * The output is counted; no terminator is written. When either buffer is too
 * small the result is GCHRON_ERR_LIMIT with ::GCHRON_DIAG_BUFFER_TOO_SMALL,
 * both counts say what is needed, and the buffers' contents are unspecified;
 * so empty buffers ask for the sizes. On any other failure both counts are 0.
 *
 * **Bounded, and allocates nothing.** The work is proportional to the
 * pattern: each item writes at most three names of ::GCHRON_NAME_MAX units
 * and asks the provider at most five questions, and the zone is asked once,
 * which is a binary search of its transitions. The stack used is under 4 KiB,
 * the provider's own aside.
 *
 * @param format A compiled format.
 * @param instant Any instant whose local date is in range, which every
 *   ECMAScript time value is.
 * @param zone The zone to read it in. NULL is UTC.
 * @param context Names, calendar and digits; the zone fields are filled in
 *   from @p zone. NULL means the defaults.
 * @param out The buffers.
 * @param err Receives the failure and the offset into the pattern of the
 *   letter that caused it. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_LIMIT; GCHRON_ERR_UNSUPPORTED when a letter
 *   needs a name the provider does not have (::GCHRON_DIAG_NAME_MISSING) or
 *   something the value does not carry (::GCHRON_DIAG_FIELD_UNAVAILABLE);
 *   GCHRON_ERR_RANGE; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_format_instant_utf16(
    const GCHRON_Format * format, const GCHRON_Instant * instant,
    const GCHRON_Zone * zone, const GCHRON_FormatContext * context,
    GCHRON_FormatOutput * out, GCHRON_Error * err);

/**
 * @brief Format a civil date-time into UTF-16 and typed parts.
 *
 * As gchron_format_instant_utf16(), for a value that is in no zone. The zone
 * letters use what @p context carries, as gchron_format_datetime() does.
 *
 * @param format A compiled format.
 * @param dt A valid civil date-time, in the context's calendar.
 * @param context Names, calendar, digits and zone. NULL means the defaults.
 * @param out The buffers.
 * @param err Receives the failure. May be NULL.
 * @return As gchron_format_instant_utf16().
 */
GCHRON_API GCHRON_Result gchron_format_datetime_utf16(
    const GCHRON_Format * format, const GCHRON_DateTime * dt,
    const GCHRON_FormatContext * context, GCHRON_FormatOutput * out,
    GCHRON_Error * err);

/**
 * @brief Format an instant through a pattern that is not compiled first.
 *
 * What gchron_format_compile_utf16() and gchron_format_instant_utf16() do
 * together, for a caller that holds a pattern and no place to keep a compiled
 * one. **It allocates nothing**, so it cannot fail for want of memory; the
 * pattern is limited to ::GCHRON_PATTERN_UNITS_MAX code units instead, and
 * the stack used is under 12 KiB. Bounded as gchron_format_instant_utf16()
 * is.
 *
 * With a locale's names, its digits, and the pattern its data gives for a set
 * of fields, this is ECMA-402's FormatDateTimePattern (section 11.5.6).
 *
 * @param pattern An LDML pattern.
 * @param len Code units of pattern.
 * @param instant The instant.
 * @param zone The zone to read it in. NULL is UTC.
 * @param context Names, calendar and digits. NULL means the defaults.
 * @param out The buffers; see gchron_format_instant_utf16().
 * @param err Receives the failure and its offset into @p pattern, in code
 *   units. May be NULL.
 * @return As the two functions. GCHRON_ERR_LIMIT for a pattern that is too
 *   long is ::GCHRON_DIAG_INPUT_TOO_LONG, with both counts 0.
 */
GCHRON_API GCHRON_Result gchron_format_pattern_utf16(
    const uint16_t * pattern, size_t len, const GCHRON_Instant * instant,
    const GCHRON_Zone * zone, const GCHRON_FormatContext * context,
    GCHRON_FormatOutput * out, GCHRON_Error * err);

/*--------------------------------------------------------------------------*
 * Reading text back through a pattern
 *--------------------------------------------------------------------------*/

/**
 * @brief Which fields a parse found, as bits in GCHRON_ParsedFields::present.
 *
 * A pattern need not name a whole date-time - `HH:mm` names no date at all -
 * so what a parse produces is the set of fields the text actually supplied,
 * and this says which those were. Nothing is defaulted (design.md 3.7).
 */
typedef enum {
  GCHRON_FIELD_ERA              = 1u << 0,  ///< `G`
  GCHRON_FIELD_YEAR             = 1u << 1,  ///< `y`, `u`, `%Y`
  GCHRON_FIELD_WEEK_YEAR        = 1u << 2,  ///< `Y`, `%G`
  GCHRON_FIELD_QUARTER          = 1u << 3,  ///< `Q`, `q`
  GCHRON_FIELD_MONTH            = 1u << 4,  ///< `M`, `L`, `%m`, `%b`
  GCHRON_FIELD_WEEK_OF_YEAR     = 1u << 5,  ///< `w`
  GCHRON_FIELD_WEEK_OF_MONTH    = 1u << 6,  ///< `W`
  GCHRON_FIELD_DAY              = 1u << 7,  ///< `d`, `%d`, `%e`
  GCHRON_FIELD_DAY_OF_YEAR      = 1u << 8,  ///< `D`, `%j`
  GCHRON_FIELD_WEEKDAY          = 1u << 9,  ///< `E`, `e`, `c`, `%a`, `%u`
  GCHRON_FIELD_WEEKDAY_IN_MONTH = 1u << 10, ///< `F`
  GCHRON_FIELD_MODIFIED_JULIAN  = 1u << 11, ///< `g`
  GCHRON_FIELD_DAY_PERIOD       = 1u << 12, ///< `a`, `%p`
  GCHRON_FIELD_HOUR             = 1u << 13, ///< `H`, `h`, `K`, `k`
  GCHRON_FIELD_MINUTE           = 1u << 14, ///< `m`, `%M`
  GCHRON_FIELD_SECOND           = 1u << 15, ///< `s`, `%S`
  GCHRON_FIELD_FRACTION         = 1u << 16, ///< `S`
  GCHRON_FIELD_MILLIS_OF_DAY    = 1u << 17, ///< `A`
  GCHRON_FIELD_OFFSET           = 1u << 18, ///< `X`, `x`, `Z`, `%z`
  GCHRON_FIELD_ZONE_ID          = 1u << 19, ///< `VV`
  GCHRON_FIELD_EPOCH_SECONDS    = 1u << 20, ///< `%s`
  GCHRON_FIELD_CENTURY          = 1u << 21  ///< `%C`
} GCHRON_Field;

/**
 * @brief Which of the four hour cycles GCHRON_ParsedFields::hour is written in.
 *
 * The number 11 means four different times of day depending on the letter
 * that read it, and two of those four are only half an answer until a day
 * period arrives. Keeping the cycle rather than normalising at parse time is
 * what lets `gchron_parsed_to_time()` say *which* field was missing.
 */
typedef enum {
  GCHRON_HOUR_0_23 = 0, ///< `H`, `%H`. Complete on its own.
  GCHRON_HOUR_1_24,     ///< `k`. Complete on its own; 24 is midnight.
  GCHRON_HOUR_1_12,     ///< `h`, `%I`. Needs a day period.
  GCHRON_HOUR_0_11      ///< `K`. Needs a day period.
} GCHRON_HourCycle;

/**
 * @brief Everything a parse read out of the text.
 *
 * Every field is meaningful only when its bit is set in `present`; the
 * rest are zero and mean nothing. This is the whole reason the struct exists
 * rather than a `GCHRON_DateTime`: `strptime` writes into a `struct tm` the
 * caller supplied and leaves untouched whatever the caller did not
 * initialise, so a missing field is invisible and the value is plausible.
 */
typedef struct GCHRON_ParsedFields {
  /** Bits from ::GCHRON_Field. Zero means the text supplied nothing. */
  uint32_t present;

  /** Bytes of @p text the pattern consumed. */
  size_t consumed;

  int32_t era;                ///< 0 BCE, 1 CE.
  int64_t year;               ///< Proleptic and sign-bearing, as `u` writes it.
  int64_t week_year;          ///< The week-based year; pairs with @ref week_of_year.
  int32_t century;            ///< `%C`, without its year.
  int32_t quarter;            ///< 1..4.
  int32_t month;              ///< 1..12, or further in a calendar with more.
  int32_t week_of_year;       ///< 1..53.
  int32_t week_of_month;      ///< 0..5.
  int32_t day;                ///< 1..31.
  int32_t day_of_year;        ///< 1..366.
  int32_t weekday;            ///< ISO: 1 Monday .. 7 Sunday.
  int32_t weekday_in_month;   ///< `F`: the nth such weekday of the month.
  int64_t modified_julian;    ///< `g`: a Julian Day number, from local midnight.
  int32_t day_period;         ///< 0 AM, 1 PM.
  int32_t hour;               ///< As written; see @ref hour_cycle.
  GCHRON_HourCycle hour_cycle;///< Which cycle @ref hour is in.
  int32_t minute;             ///< 0..59.
  int32_t second;             ///< 0..60; 60 is a leap second the text claimed.
  int32_t nsec;               ///< 0..999999999, from `S`.
  int64_t millis_of_day;      ///< `A`.
  int32_t offset_sec;         ///< Seconds ahead of UTC.
  bool offset_unknown;        ///< The offset was RFC 3339 4.3's `-00:00`.
  int64_t epoch_seconds;      ///< `%s`.

  /**
   * The `VV` zone identifier, NUL-terminated, or empty.
   *
   * **Copied, not borrowed**, for the reason GCHRON_ParseInfo::calendar gives:
   * a pointer into the caller's text dangles the first time somebody parses
   * out of a temporary.
   */
  char zone_id[GCHRON_ZONE_ID_MAX + 1];
} GCHRON_ParsedFields;

/**
 * @brief How closely the text must match the pattern.
 */
typedef enum {
  /**
   * Literals match byte for byte, a field of *n* letters reads at most *n*
   * digits, and a name must be one the provider gives.
   *
   * Zero, because §3.7 says the zero value is the strict one. ICU's own
   * default is far looser - it takes `2026-9-8` for `yyyy-MM-dd` - and a
   * caller who wants that has to say so.
   */
  GCHRON_PATTERN_STRICT = 0
} GCHRON_PatternLenience;

/**
 * @brief Everything a parse needs beyond the text and the pattern.
 *
 * A zero-initialised struct means the English names, the Gregorian calendar,
 * strict matching and no clock - which is everything a four-digit-year
 * pattern needs.
 */
typedef struct GCHRON_PatternContext {
  /** Month, day, era and day-period names. NULL means gchron_names_english(). */
  const GCHRON_Names * names;

  /** The calendar the text is written in. NULL means Gregorian. */
  const GCHRON_Calendar * calendar;

  /**
   * Where "what year is it now" comes from, for a two-digit year.
   *
   * `yy` reads `26` and has to decide whether that is 2026 or 1926. The
   * answer depends on the current year, so it is asked for rather than
   * assumed: with no clock here, a two-digit year is GCHRON_ERR_INVALID with
   * ::GCHRON_DIAG_PATTERN_NEEDS_CLOCK. The sliding window ICU and Java keep
   * in a static is the kind of global §3.8 refuses, and gchron_parse_http_date()
   * already takes a clock for the same question.
   */
  const GCHRON_Clock * clock;

  /** How closely the text must match. Zero is strict. */
  GCHRON_PatternLenience lenience;
} GCHRON_PatternContext;

/**
 * @brief Read text through a compiled pattern.
 *
 * Walks the same item list gchron_format_datetime() walks, consuming text
 * where the emitter would have produced it. `strptime` is POSIX and is not
 * in the Windows C runtime at all, which is most of why this is here.
 *
 * The whole of @p text must be consumed: text left over when the pattern is
 * satisfied is ::GCHRON_DIAG_PATTERN_TRAILING, because a parser that stops
 * early turns `2026-09-20xyz` into a valid date. A caller scanning a longer
 * string reads GCHRON_ParsedFields::consumed from a pattern that ends where
 * the value does.
 *
 * The zone-name letters cannot be read back: `z`, `v` and every `V` but `VV`
 * name a zone loosely - `EST` is three different zones in two hemispheres -
 * and choosing between the candidates needs CLDR, which §14 declines to ship.
 * Nor can `b` and `B`, whose words overlap, or `r` and `U`, which do not say
 * which year they mean. A format containing one is refused here with
 * ::GCHRON_DIAG_PATTERN_NOT_INVERTIBLE rather than guessing.
 *
 * Everything else inverts, `VV`, `O`, `OOOO` and `ZZZZ` included, through the
 * same provider that wrote it. Digits are read as ASCII only.
 *
 * @param format A compiled pattern.
 * @param text The text to read. Not assumed to be NUL-terminated.
 * @param len Bytes of text.
 * @param context Names, calendar, clock and lenience. NULL means the defaults.
 * @param out Receives the fields. **Cleared first**, so a caller cannot
 *   inherit a stale field from a previous parse; untouched on failure only in
 *   the sense that what it holds then is that cleared state.
 * @param err Receives the failure and the offset into @p text that caused it.
 *   May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT when the text does not match;
 *   GCHRON_ERR_UNSUPPORTED for a letter that cannot be read back;
 *   GCHRON_ERR_INVALID; GCHRON_ERR_RANGE.
 */
GCHRON_API GCHRON_Result gchron_format_parse(const GCHRON_Format * format,
    const char * text, size_t len, const GCHRON_PatternContext * context,
    GCHRON_ParsedFields * out, GCHRON_Error * err);

/**
 * @brief Whether a compiled pattern can be read back at all.
 *
 * Every letter of it inverts. Worth asking once, when a pattern arrives from
 * a template or a configuration file, rather than on the first line of input.
 *
 * gchron_format_parse() calls this before reading anything, so a caller who
 * skips it gets the same refusal on the first line of input rather than a
 * different answer. Asking first is about *when* you find out.
 *
 * @param format A compiled pattern.
 * @param err Receives the offending letter's offset into the pattern. May be
 *   NULL.
 * @return GCHRON_OK, GCHRON_ERR_UNSUPPORTED or GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_format_is_invertible(
    const GCHRON_Format * format, GCHRON_Error * err);

/**
 * @brief Resolve parsed fields into a date.
 *
 * Accepts any of the four ways a date can be written - year with month and
 * day, year with day-of-year, week-year with week and weekday, or a Julian
 * Day number - and reports ::GCHRON_DIAG_PATTERN_FIELD_MISSING naming what it
 * wanted when none of them is complete.
 *
 * **Redundant fields are checked rather than ignored.** A pattern carrying
 * both `E` and `dd` gives two answers about the same day; when they disagree
 * this is ::GCHRON_DIAG_PATTERN_FIELD_CONFLICT, not a preference. That is
 * deliberately stricter than gchron_parse_http_date(), which ignores the
 * weekday because RFC 9110 tells it to.
 *
 * @param fields What a parse produced.
 * @param context The calendar and names. NULL means the defaults.
 * @param out Receives the date on success; untouched on failure.
 * @param err Receives the failure. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT; GCHRON_ERR_RANGE; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_parsed_to_date(
    const GCHRON_ParsedFields * fields, const GCHRON_PatternContext * context,
    GCHRON_Date * out, GCHRON_Error * err);

/**
 * @brief Resolve parsed fields into a time of day.
 *
 * An `h` or `K` hour with no day period beside it is
 * ::GCHRON_DIAG_PATTERN_FIELD_MISSING: twelve-hour time is half an answer,
 * and the half that is missing is the one that matters.
 *
 * A minute or second the text did not carry is zero *here* - a time is a
 * complete value and `15:30` means `15:30:00` in every notation this library
 * reads. An hour it did not carry is not defaulted, because that would make
 * an empty parse into midnight.
 *
 * @param fields What a parse produced.
 * @param context Unused today; taken for symmetry and for what comes later.
 * @param out Receives the time on success; untouched on failure.
 * @param err Receives the failure. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT; GCHRON_ERR_RANGE; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_parsed_to_time(
    const GCHRON_ParsedFields * fields, const GCHRON_PatternContext * context,
    GCHRON_Time * out, GCHRON_Error * err);

/**
 * @brief Resolve parsed fields into a civil date-time.
 *
 * Both halves must be present: a pattern that named no time does not become
 * midnight, because a caller who wants that can say so in a line a reader can
 * see, and a caller who did not want it would never find out.
 *
 * @param fields What a parse produced.
 * @param context The calendar and names. NULL means the defaults.
 * @param out Receives the date-time on success; untouched on failure.
 * @param err Receives the failure. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT; GCHRON_ERR_RANGE; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_parsed_to_datetime(
    const GCHRON_ParsedFields * fields, const GCHRON_PatternContext * context,
    GCHRON_DateTime * out, GCHRON_Error * err);

/**
 * @brief Resolve parsed fields into an offset date-time.
 *
 * As gchron_parsed_to_datetime(), and the text must also have carried an
 * offset. It is not defaulted to UTC: a timestamp with no zone information is
 * a civil date-time, and calling it UTC is how a log line from Adelaide
 * becomes wrong by nine and a half hours.
 *
 * There is deliberately no `_to_zoned()`. `VV` gives
 * GCHRON_ParsedFields::zone_id, and turning a name and a civil time into a
 * GCHRON_ZonedDateTime needs a database and a policy for the hour that
 * repeats and the hour that does not exist - which is gchron_zoned_from_civil()'s
 * question and already has an options struct of its own (section 6.4).
 *
 * @param fields What a parse produced.
 * @param context The calendar and names. NULL means the defaults.
 * @param out Receives the value on success; untouched on failure.
 * @param err Receives the failure. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT; GCHRON_ERR_RANGE; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_parsed_to_offset(
    const GCHRON_ParsedFields * fields, const GCHRON_PatternContext * context,
    GCHRON_OffsetDateTime * out, GCHRON_Error * err);

/*--------------------------------------------------------------------------*
 * HTTP-date and RFC 5322
 *--------------------------------------------------------------------------*/

/**
 * @brief Parse an HTTP-date.
 *
 * RFC 9110 section 5.6.7. IMF-fixdate is what a server should send
 * (`Sun, 06 Nov 1994 08:49:37 GMT`), and a recipient **must** also accept the
 * obsolete RFC 850 form (`Sunday, 06-Nov-94 08:49:37 GMT`) and the `asctime`
 * form (`Sun Nov  6 08:49:37 1994`).
 *
 * **RFC 850's year is two digits**, and the RFC's rule for expanding it -
 * "recipients of a timestamp value in rfc850-date format, which uses a
 * two-digit year, MUST interpret a timestamp that appears to be more than 50
 * years in the future as representing the most recent year in the past that
 * had the same last two digits" - needs to know what year it is now. That is
 * why this takes a clock, and why nothing in this library calls the system
 * clock on its own (mistake M18).
 *
 * @param text The input. Not assumed to be NUL-terminated.
 * @param len Bytes of input.
 * @param clock What year it is, for the RFC 850 rule. NULL is
 *   GCHRON_ERR_INVALID when the text needs one, and fine when it does not.
 * @param opts Options. NULL means gchron_parse_options_default().
 * @param out Receives the value on success; untouched on failure. Always
 *   GMT, which is the only zone an HTTP-date has.
 * @param info Receives what the text said. May be NULL.
 * @param err Receives the failure and its position. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_parse_http_date(const char * text, size_t len,
    const GCHRON_Clock * clock, const GCHRON_ParseOptions * opts,
    GCHRON_OffsetDateTime * out, GCHRON_ParseInfo * info, GCHRON_Error * err);

/** Bytes an IMF-fixdate needs, the terminating NUL included. */
#define GCHRON_HTTP_DATE_MAX ((size_t)30)

/**
 * @brief Write an HTTP-date.
 *
 * Always IMF-fixdate, always GMT, as RFC 9110 requires of a sender. The value
 * is converted to GMT first, so a caller may pass one with any offset.
 *
 * @param odt A valid offset date-time whose year is 0..9999.
 * @param buf Where to write; see gchron_format_datetime().
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length written, without the NUL. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_LIMIT; GCHRON_ERR_RANGE; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_write_http_date(
    const GCHRON_OffsetDateTime * odt, char * buf, size_t buf_len,
    size_t * out_len);

/**
 * @brief Parse an RFC 5322 date-time.
 *
 * The `Date:` header of an email. Section 3.3's grammar, and section 4.3's
 * obsolete forms: a two-digit year, folding whitespace, comments in
 * parentheses, and the obsolete zone names.
 *
 * **`-0000` means the offset is unknown**, exactly as RFC 3339's `-00:00`
 * does, and sets GCHRON_OffsetDateTime::offset_unknown (mistake M14).
 *
 * The obsolete alphabetic zones map per section 4.3's own table: `UT` and
 * `GMT` are +0000, `EST` is -0500 and so on, and **every other single letter
 * is +0000 with the offset marked unknown**, which is what the RFC says to do
 * with military zones because they were widely got wrong.
 *
 * @param text The input. Not assumed to be NUL-terminated.
 * @param len Bytes of input.
 * @param clock What year it is, for the two-digit-year rule. May be NULL when
 *   the text carries four digits.
 * @param opts Options. NULL means gchron_parse_options_default().
 * @param out Receives the value on success; untouched on failure.
 * @param info Receives what the text said. May be NULL.
 * @param err Receives the failure and its position. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_parse_rfc5322(const char * text, size_t len,
    const GCHRON_Clock * clock, const GCHRON_ParseOptions * opts,
    GCHRON_OffsetDateTime * out, GCHRON_ParseInfo * info, GCHRON_Error * err);

/** Bytes an RFC 5322 date-time needs, the terminating NUL included. */
#define GCHRON_RFC5322_MAX ((size_t)32)

/**
 * @brief Write an RFC 5322 date-time.
 *
 * `Sun, 20 Sep 2026 17:30:00 +0200`. An unknown offset writes `-0000`.
 *
 * @param odt A valid offset date-time whose year is 0..9999.
 * @param buf Where to write; see gchron_format_datetime().
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length written, without the NUL. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_LIMIT; GCHRON_ERR_RANGE; GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_write_rfc5322(
    const GCHRON_OffsetDateTime * odt, char * buf, size_t buf_len,
    size_t * out_len);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GCHRON_FORMAT_H
