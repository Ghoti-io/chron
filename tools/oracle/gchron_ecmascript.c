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
 * The ECMAScript grammars and writers, for ecmascript_diff.py.
 *
 *     gchron_ecmascript [zone]
 *
 * Each input line is `p <hex bytes>`, answered with the time value
 * `Date.parse` would return or `NaN`, or `w <time value>`, answered with the
 * toISOString, toString, toDateString, toTimeString and toUTCString results
 * separated by tabs, the zone names left out. With no zone, local time is UTC.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ghoti.io/chron/chron.h>

static int hex_value(int c) {
  return (c >= '0' && c <= '9') ? c - '0' : c - 'a' + 10;
}

static void do_parse(const char * hex, const GCHRON_Zone * zone,
    const GCHRON_ParseOptions * opts) {
  static char text[4096];
  size_t len = 0;
  GCHRON_Instant instant;

  while (hex[0] != '\0' && hex[1] != '\0' && len < sizeof(text)) {
    text[len++] = (char)(hex_value(hex[0]) * 16 + hex_value(hex[1]));
    hex += 2;
  }
  if (gchron_parse_ecmascript(text, len, zone, opts, &instant, NULL)
      != GCHRON_OK) {
    puts("NaN");
    return;
  }
  printf("%lld\n", (long long)instant.sec * 1000 + instant.nsec / 1000000);
}

static void do_write(long long millis, const GCHRON_Zone * zone) {
  char out[5][GCHRON_ECMASCRIPT_STRING_MAX];
  GCHRON_Instant instant;
  int i;

  if (gchron_instant_from_unix_millis(millis, &instant) != GCHRON_OK
      || gchron_write_ecmascript_iso(&instant, out[0], sizeof(out[0]), NULL)
          != GCHRON_OK
      || gchron_write_ecmascript_string(&instant, zone, "", out[1],
             sizeof(out[1]), NULL) != GCHRON_OK
      || gchron_write_ecmascript_date_string(&instant, zone, out[2],
             sizeof(out[2]), NULL) != GCHRON_OK
      || gchron_write_ecmascript_time_string(&instant, zone, "", out[3],
             sizeof(out[3]), NULL) != GCHRON_OK
      || gchron_write_ecmascript_utc_string(&instant, out[4],
             sizeof(out[4]), NULL) != GCHRON_OK) {
    puts("ERROR");
    return;
  }
  for (i = 0; i < 5; ++i) {
    printf("%s%c", out[i], i == 4 ? '\n' : '\t');
  }
}

int main(int argc, char ** argv) {
  static char line[8300];
  GCHRON_ZoneDb * db = NULL;
  const GCHRON_Zone * zone = NULL;
  GCHRON_ParseOptions opts;

  gchron_parse_options_date_parse(&opts);
  if (argc > 1) {
    if (gchron_zonedb_default(NULL, NULL, &db) != GCHRON_OK
        || gchron_zonedb_zone(db, argv[1], &zone) != GCHRON_OK) {
      fprintf(stderr, "gchron_ecmascript: no zone %s\n", argv[1]);
      return 2;
    }
  }
  while (fgets(line, sizeof(line), stdin) != NULL) {
    line[strcspn(line, "\n")] = '\0';
    if (line[0] == 'p') {
      do_parse(line + 2, zone, &opts);
    }
    else if (line[0] == 'w') {
      do_write(strtoll(line + 2, NULL, 10), zone);
    }
  }
  gchron_zonedb_destroy(db);
  return 0;
}
