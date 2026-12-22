/**
 * @file
 *
 * The chron side of the LDML differential: the same line protocol as
 * tools/oracle/icu_format.cpp, answered by this library.
 *
 * Built by `make tools`; not installed, and not part of the library.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <ghoti.io/chron/chron.h>
#include <ghoti.io/chron/format.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ghoti.io/cutil/utf.h>

#include "root_names.h"

/**
 * Whether the UTF-16 one-shot writes the same text as the UTF-8 formatter.
 *
 * Every row is asked both ways, so the comparison with ICU covers both.
 */
static bool utf16_agrees(const char * pattern, const GCHRON_Instant * instant,
    const GCHRON_Zone * zone, const GCHRON_FormatContext * context,
    const char * text) {
  uint16_t wide[GCHRON_PATTERN_UNITS_MAX];
  uint16_t units[512];
  char back[2048];
  GCHRON_FormatOutput out;
  size_t length = 0;

  memset(&out, 0, sizeof(out));
  out.units = units;
  out.unit_capacity = sizeof(units) / sizeof(units[0]);
  if (gcu_utf8_to_utf16_n(pattern, strlen(pattern), wide,
          sizeof(wide) / sizeof(wide[0]), GCU_UTF_REFUSE, &length, NULL)
          != GCU_UTF_OK
      || gchron_format_pattern_utf16(wide, length, instant, zone, context,
             &out, NULL) != GCHRON_OK
      || gcu_utf16_to_utf8_n(units, out.unit_count, back, sizeof(back),
             GCU_UTF_REFUSE, &length, NULL) != GCU_UTF_OK) {
    return false;
  }
  return length == strlen(text) && memcmp(back, text, length) == 0;
}

int main(void) {
  GCHRON_ZoneDb * db = NULL;
  GCHRON_FormatContext context;
  char line[1024];

  memset(&context, 0, sizeof(context));
  context.names = &ROOT_NAMES;

  if (gchron_zonedb_system(NULL, NULL, &db) != GCHRON_OK) {
    fprintf(stderr, "gchron_format: no system zone database\n");
    return 2;
  }

  while (fgets(line, sizeof(line), stdin) != NULL) {
    char * first = strchr(line, '\t');
    char * second;
    char * newline;
    const GCHRON_Zone * zone = NULL;
    GCHRON_Format * format = NULL;
    GCHRON_Instant instant;
    GCHRON_ZonedDateTime zoned;
    char out[512];
    size_t length = 0;
    double millis;

    if (first == NULL) {
      continue;
    }
    *first = '\0';
    second = strchr(first + 1, '\t');
    if (second == NULL) {
      continue;
    }
    *second = '\0';
    newline = strchr(second + 1, '\n');
    if (newline != NULL) {
      *newline = '\0';
    }
    millis = strtod(second + 1, NULL);

    if (gchron_format_compile(line, strlen(line), GCHRON_FORMAT_LDML, NULL,
            NULL, &format, NULL) != GCHRON_OK) {
      printf("%s\t%s\t%.0f\tERR\n", line, first + 1, millis);
      continue;
    }
    if (gchron_zonedb_zone(db, first + 1, &zone) != GCHRON_OK
        || gchron_instant_from_unix_millis((int64_t)millis, &instant)
            != GCHRON_OK
        || gchron_zoned_from_instant(instant, zone, &zoned) != GCHRON_OK
        || gchron_format_zoned(format, &zoned, &context, out, sizeof(out),
               &length) != GCHRON_OK) {
      printf("%s\t%s\t%.0f\tERR\n", line, first + 1, millis);
      gchron_format_destroy(format);
      continue;
    }
    printf("%s\t%s\t%.0f\t%s%s\n", line, first + 1, millis, out,
        utf16_agrees(line, &instant, zone, &context, out)
            ? "" : " (UTF-16 differs)");
    gchron_format_destroy(format);
  }

  gchron_zonedb_destroy(db);
  return 0;
}
