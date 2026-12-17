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
 * The date and time text of ECMAScript: the Date Time String Format of
 * ECMA-262 17th edition section 21.4.1.32, the strings `Date.prototype.toString`,
 * `toDateString`, `toTimeString` and `toUTCString` write (sections 21.4.4.35
 * to 21.4.4.43), and a fixed grammar for what `Date.parse` accepts besides.
 *
 * Everything here works on a **time value**: a count of milliseconds from the
 * epoch, within 8.64e15 either side of it. It is passed as a GCHRON_Instant
 * whose sub-millisecond part is dropped by the writers and always zero from
 * the parsers.
 *
 * Local time is whatever zone the caller passes; NULL is UTC. Nothing here
 * reads the machine's zone, `TZ`, the locale or the clock.
 *
 * The grammars are listed in `documentation/text-formats.md`.
 */

#ifndef GHOTI_IO_GCHRON_ECMASCRIPT_H
#define GHOTI_IO_GCHRON_ECMASCRIPT_H

#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/instant.h>
#include <ghoti.io/chron/macros.h>
#include <ghoti.io/chron/parse.h>
#include <ghoti.io/chron/zone.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The largest magnitude of a time value, in milliseconds (section 21.4.1.1). */
#define GCHRON_ECMASCRIPT_TIME_MAX_MS INT64_C(8640000000000000)

/**
 * Bytes that hold anything the writers below produce, the NUL included, for a
 * zone name of at most GCHRON_ZONE_ID_MAX bytes.
 */
#define GCHRON_ECMASCRIPT_STRING_MAX ((size_t)192)

/**
 * @brief Parse a date and time as ECMAScript's `Date.parse` does.
 *
 * With @p opts NULL or left at gchron_parse_options_default(), the grammar is
 * the edition's Date Time String Format and nothing else: `YYYY`, `YYYY-MM`,
 * `YYYY-MM-DD`, each optionally followed by `THH:mm`, `THH:mm:ss` or
 * `THH:mm:ss.sss` and then optionally by `Z` or `+HH:mm`; a year outside
 * 0000 to 9999 is a sign and six digits. A date alone is UTC; a date and time
 * with no offset is local time in @p zone.
 *
 * With gchron_parse_options_date_parse(), the fixed legacy grammar is
 * accepted as well, including the exact output of the `toString` and
 * `toUTCString` writers below.
 *
 * Only GCHRON_ParseOptions::limits and
 * GCHRON_ParseOptions::allow_date_parse_legacy are read: this grammar fixes
 * its own fraction, separator and leap-second rules. Note that the default
 * GCHRON_Limits::max_parse_length is 4096; a caller which must accept longer
 * text (a long parenthesized comment) passes its own limits.
 *
 * A local time that a zone repeats is taken at its earlier instant, and one
 * it skips is read with the offset in force before the transition, as section
 * 21.4.1.26 requires (GCHRON_RESOLVE_COMPATIBLE).
 *
 * The work is linear in @p len and nothing is allocated here.
 *
 * @param text The input, as bytes. Not assumed to be NUL-terminated. Bytes
 *   above 0x7F can be part of a parenthesized comment and of nothing else.
 * @param len Bytes of input.
 * @param zone The zone local time means. NULL is UTC.
 * @param opts Options. NULL means gchron_parse_options_default().
 * @param out Receives the instant on success; untouched on failure.
 * @param err Receives the failure and its position. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_FORMAT when the text is not the grammar;
 *   GCHRON_ERR_RANGE when it is, but names no time value;
 *   GCHRON_ERR_LIMIT past GCHRON_Limits::max_parse_length;
 *   GCHRON_ERR_INVALID for a NULL @p text or @p out. `Date.parse` returns NaN
 *   for every one of the first two.
 */
GCHRON_API GCHRON_Result gchron_parse_ecmascript(const char * text, size_t len,
    const GCHRON_Zone * zone, const GCHRON_ParseOptions * opts,
    GCHRON_Instant * out, GCHRON_Error * err);

/**
 * @brief gchron_parse_ecmascript() over UTF-16 code units.
 *
 * The same grammar, for a caller whose strings are UTF-16 and who must not
 * allocate to read one. A code unit above 0x7F can be part of a parenthesized
 * comment and of nothing else.
 *
 * @param text The input, as code units. Not assumed to be NUL-terminated.
 * @param len Code units of input. GCHRON_Limits::max_parse_length counts
 *   these.
 * @param zone The zone local time means. NULL is UTC.
 * @param opts Options. NULL means gchron_parse_options_default().
 * @param out Receives the instant on success; untouched on failure.
 * @param err Receives the failure; its position counts code units.
 * @return As gchron_parse_ecmascript().
 */
GCHRON_API GCHRON_Result gchron_parse_ecmascript_utf16(const uint16_t * text,
    size_t len, const GCHRON_Zone * zone, const GCHRON_ParseOptions * opts,
    GCHRON_Instant * out, GCHRON_Error * err);

/**
 * @brief Write the Date Time String Format, as `Date.prototype.toISOString`.
 *
 * `2025-06-03T10:20:30.000Z`, or `+275760-09-13T00:00:00.000Z` for a year
 * outside 0000 to 9999. Always UTC, always with milliseconds.
 *
 * @param instant The time value. Sub-millisecond digits are rounded down.
 * @param buf Where to write; may be NULL when @p buf_len is 0.
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length needed, without the NUL. May be NULL.
 * @return GCHRON_OK; GCHRON_ERR_LIMIT when @p buf is too small, with nothing
 *   written; GCHRON_ERR_RANGE when @p instant is not a time value;
 *   GCHRON_ERR_INVALID.
 */
GCHRON_API GCHRON_Result gchron_write_ecmascript_iso(
    const GCHRON_Instant * instant, char * buf, size_t buf_len,
    size_t * out_len);

/**
 * @brief Write what `Date.prototype.toString` returns for a time value.
 *
 * `Tue Jun 03 2025 06:20:30 GMT-0400 (EDT)`. A negative year is a `-` and at
 * least four digits (`-0001`, `-271821`). The offset is the zone's, cut to
 * whole minutes toward zero.
 *
 * The edition leaves the parenthesized name to the implementation. NULL
 * @p zone_name is the zone's own abbreviation at that instant, `UTC` when
 * @p zone is NULL, so that the same zone and database release give the same
 * name on every machine; a caller with names of its own passes one, and an
 * empty string leaves the parentheses out.
 *
 * @param instant The time value.
 * @param zone The zone local time means. NULL is UTC.
 * @param zone_name NULL, or a name of at most GCHRON_ZONE_ID_MAX bytes whose
 *   parentheses balance.
 * @param buf Where to write; may be NULL when @p buf_len is 0.
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length needed, without the NUL. May be NULL.
 * @return As gchron_write_ecmascript_iso(), and GCHRON_ERR_INVALID for a
 *   @p zone_name that is too long or unbalanced.
 */
GCHRON_API GCHRON_Result gchron_write_ecmascript_string(
    const GCHRON_Instant * instant, const GCHRON_Zone * zone,
    const char * zone_name, char * buf, size_t buf_len, size_t * out_len);

/**
 * @brief Write what `Date.prototype.toDateString` returns: `Tue Jun 03 2025`.
 *
 * @param instant The time value.
 * @param zone The zone local time means. NULL is UTC.
 * @param buf Where to write; may be NULL when @p buf_len is 0.
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length needed, without the NUL. May be NULL.
 * @return As gchron_write_ecmascript_iso().
 */
GCHRON_API GCHRON_Result gchron_write_ecmascript_date_string(
    const GCHRON_Instant * instant, const GCHRON_Zone * zone, char * buf,
    size_t buf_len, size_t * out_len);

/**
 * @brief Write what `Date.prototype.toTimeString` returns:
 * `06:20:30 GMT-0400 (EDT)`.
 *
 * @param instant The time value.
 * @param zone The zone local time means. NULL is UTC.
 * @param zone_name As for gchron_write_ecmascript_string().
 * @param buf Where to write; may be NULL when @p buf_len is 0.
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length needed, without the NUL. May be NULL.
 * @return As gchron_write_ecmascript_string().
 */
GCHRON_API GCHRON_Result gchron_write_ecmascript_time_string(
    const GCHRON_Instant * instant, const GCHRON_Zone * zone,
    const char * zone_name, char * buf, size_t buf_len, size_t * out_len);

/**
 * @brief Write what `Date.prototype.toUTCString` returns:
 * `Tue, 03 Jun 2025 10:20:30 GMT`.
 *
 * @param instant The time value.
 * @param buf Where to write; may be NULL when @p buf_len is 0.
 * @param buf_len Bytes available at @p buf.
 * @param out_len Receives the length needed, without the NUL. May be NULL.
 * @return As gchron_write_ecmascript_iso().
 */
GCHRON_API GCHRON_Result gchron_write_ecmascript_utc_string(
    const GCHRON_Instant * instant, char * buf, size_t buf_len,
    size_t * out_len);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GCHRON_ECMASCRIPT_H
