/**
 * @file
 *
 * ECMAScript's Date.parse, over bytes and over UTF-16, and the writers.
 *
 * The first byte selects the options and the zone; the rest is the text. Two
 * properties are checked besides memory safety: the same text as UTF-16 code
 * units answers the same, and an accepted value is a time value whose written
 * forms read back.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <ghoti.io/chron/chron.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  static GCHRON_ZoneDb * db = nullptr;
  static const GCHRON_Zone * zones[3] = {nullptr, nullptr, nullptr};
  if (db == nullptr) {
    if (gchron_zonedb_embedded(nullptr, nullptr, &db) != GCHRON_OK
        || gchron_zonedb_zone(db, "America/New_York", &zones[1]) != GCHRON_OK
        || gchron_zonedb_zone(db, "Australia/Lord_Howe", &zones[2])
            != GCHRON_OK) {
      abort();
    }
  }
  if (size < 1) {
    return 0;
  }

  const uint8_t options = data[0];
  const GCHRON_Zone * zone = zones[(options >> 1) % 3];
  const char * text = reinterpret_cast<const char *>(data + 1);
  const size_t len = size - 1;

  GCHRON_ParseOptions opts;
  gchron_parse_options_default(&opts);
  if (options & 0x01) {
    gchron_parse_options_date_parse(&opts);
  }

  GCHRON_Instant out = {};
  GCHRON_Result result = gchron_parse_ecmascript(
      text, len, zone, &opts, &out, nullptr);

  std::vector<uint16_t> units(data + 1, data + size);
  units.reserve(len ? len : 1);
  GCHRON_Instant wide = {};
  GCHRON_Result wide_result = gchron_parse_ecmascript_utf16(
      units.data(), units.size(), zone, &opts, &wide, nullptr);
  if (len != 0
      && (wide_result != result
          || (result == GCHRON_OK
              && (wide.sec != out.sec || wide.nsec != out.nsec)))) {
    abort();
  }
  if (result != GCHRON_OK) {
    return 0;
  }

  char buf[GCHRON_ECMASCRIPT_STRING_MAX];
  size_t written = 0;
  GCHRON_Instant back = {};
  gchron_parse_options_date_parse(&opts);
  if (gchron_write_ecmascript_iso(&out, buf, sizeof(buf), &written)
          != GCHRON_OK
      || gchron_parse_ecmascript(buf, written, zone, &opts, &back, nullptr)
          != GCHRON_OK
      || back.sec != out.sec || back.nsec != out.nsec) {
    abort();
  }
  if (gchron_write_ecmascript_string(
          &out, zone, nullptr, buf, sizeof(buf), &written) != GCHRON_OK
      || gchron_parse_ecmascript(buf, written, zone, &opts, &back, nullptr)
          != GCHRON_OK
      || back.sec != out.sec) {
    abort();
  }
  if (gchron_write_ecmascript_utc_string(&out, buf, sizeof(buf), &written)
          != GCHRON_OK
      || gchron_parse_ecmascript(buf, written, zone, &opts, &back, nullptr)
          != GCHRON_OK
      || back.sec != out.sec) {
    abort();
  }
  return 0;
}
