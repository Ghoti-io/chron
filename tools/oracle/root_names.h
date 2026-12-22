/**
 * @file
 *
 * CLDR's own root locale, as a GCHRON_Names, for the LDML differentials.
 *
 * They exist to measure the *formatter*, not the name tables, so the names
 * have to be held equal on both sides. ICU's root locale has no real month or
 * day names - it falls back to "M06" and to abbreviated weekdays at every
 * width. gchron_names_english() is English at the wide width and ISO 8601 in
 * its weeks; this provider is what root actually says, and using it here is
 * the provider seam of design.md section 8.5 doing the job it exists for.
 *
 * Not part of the library.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#ifndef GHOTI_IO_GCHRON_TOOLS_ROOT_NAMES_H
#define GHOTI_IO_GCHRON_TOOLS_ROOT_NAMES_H

#include <ghoti.io/chron/format.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/** Answer with ASCII text. */
static bool root_answer(const char * text, uint16_t * scratch,
    GCHRON_NameText * out) {
  size_t i;
  for (i = 0; text[i] != '\0' && i < GCHRON_NAME_MAX; ++i) {
    scratch[i] = (uint16_t)(unsigned char)text[i];
  }
  out->units = scratch;
  out->length = i;
  return true;
}

static bool root_name(const GCHRON_Names * self,
    const GCHRON_NameQuery * query, uint16_t * scratch,
    GCHRON_NameText * out) {
  /* Root has abbreviated and narrow weekday names and nothing else, so the
   * wide and short widths are the abbreviated one: `EEEEEE` prints "Mon". */
  static const char * const DAYS[8] = {
    "", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"
  };
  /* CLDR's BCP 47 identifier and its location, for the zones the gates ask
   * about. Root names no country, so a zone with a country to itself is
   * located by that country's code, and one that shares it by its city. */
  static const struct {
    const char * id;
    const char * short_id;
    const char * location;
  } ZONES[] = {
    { "UTC", "utc", NULL },
    { "America/New_York", "usnyc", "New York" },
    { "Europe/Paris", "frpar", "FR" },
    { "Asia/Kathmandu", "npktm", "NP" },
    { "Australia/Lord_Howe", "auldh", "Lord Howe" },
    { "Pacific/Chatham", "nzcht", "Chatham" },
    { "Europe/Dublin", "iedub", "IE" },
  };
  const bool narrow = query->width == GCHRON_NAME_NARROW;
  char buffer[GCHRON_NAME_MAX];
  int i;

  (void)self;
  switch (query->field) {
    case GCHRON_NAME_FIELD_MONTH:
      snprintf(buffer, sizeof(buffer), narrow ? "%d" : "M%02d",
          (int)query->index);
      return root_answer(buffer, scratch, out);

    case GCHRON_NAME_FIELD_QUARTER:
      snprintf(buffer, sizeof(buffer), narrow ? "%d" : "Q%d",
          (int)query->index);
      return root_answer(buffer, scratch, out);

    case GCHRON_NAME_FIELD_WEEKDAY:
      if (query->index < 1 || query->index > 7) {
        return false;
      }
      snprintf(buffer, sizeof(buffer), "%.*s", narrow ? 1 : 3,
          DAYS[query->index]);
      return root_answer(buffer, scratch, out);

    case GCHRON_NAME_FIELD_ERA:
      return query->index >= 0 && query->index <= 1
          && root_answer(query->index == 1 ? "CE" : "BCE", scratch, out);

    case GCHRON_NAME_FIELD_DAY_PERIOD:
      /* No words for midnight and noon. */
      return query->index >= 0 && query->index <= 1
          && root_answer(query->index == 1 ? "PM" : "AM", scratch, out);

    case GCHRON_NAME_FIELD_ZONE_SPECIFIC:
      /* The only zone root names is UTC, and only at the short length. */
      return query->width == GCHRON_NAME_ABBREVIATED
          && query->zone->id != NULL && strcmp(query->zone->id, "UTC") == 0
          && root_answer("UTC", scratch, out);

    case GCHRON_NAME_FIELD_ZONE_LOCATION:
    case GCHRON_NAME_FIELD_ZONE_SHORT_ID:
      for (i = 0; i < (int)(sizeof(ZONES) / sizeof(ZONES[0])); ++i) {
        if (query->zone->id != NULL
            && strcmp(query->zone->id, ZONES[i].id) == 0) {
          const char * text = query->field == GCHRON_NAME_FIELD_ZONE_SHORT_ID
              ? ZONES[i].short_id : ZONES[i].location;
          return text != NULL && root_answer(text, scratch, out);
        }
      }
      return false;

    case GCHRON_NAME_FIELD_ZONE_CITY:
      /* TR35: with no exemplar city, the last field of the identifier, its
       * underscores turned into spaces; and for a zone that is nowhere, the
       * city of the unknown zone. */
      if (query->zone->id == NULL) {
        return false;
      }
      if (strcmp(query->zone->id, "UTC") == 0) {
        return root_answer("Unknown", scratch, out);
      }
      snprintf(buffer, sizeof(buffer), "%s",
          strrchr(query->zone->id, '/') != NULL
              ? strrchr(query->zone->id, '/') + 1 : query->zone->id);
      for (i = 0; buffer[i] != '\0'; ++i) {
        buffer[i] = buffer[i] == '_' ? ' ' : buffer[i];
      }
      return root_answer(buffer, scratch, out);

    case GCHRON_NAME_FIELD_GMT_FORMAT:
      return root_answer("GMT{0}", scratch, out);

    case GCHRON_NAME_FIELD_GMT_HOURS:
      return root_answer("+HH:mm;-HH:mm", scratch, out);

    default:
      return false;
  }
}

/*
 * Sunday-first, one day in the first week. Not CLDR's "001" default, which is
 * Monday-first: ICU resolves an empty root locale through likely subtags to
 * `en_Latn_US` and takes its week data from the United States. The numbers
 * here are what ICU actually uses, which is what a differential needs -
 * discovered by watching `e` report 2 for a Monday and working backwards.
 */
static const GCHRON_Names ROOT_NAMES = { "root", root_name, 7, 1, NULL };

#endif /* GHOTI_IO_GCHRON_TOOLS_ROOT_NAMES_H */
