/**
 * @file
 *
 * What the other harnesses do not reach: intervals, the date formats of HTTP
 * and mail, the conversions from other systems' timestamps, and rounding in a
 * zone. The first byte selects which.
 *
 * Beyond surviving, a rounding of a valid value never reports an internal
 * error, and a skipped reading names a change of offset near itself.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <ghoti.io/chron/chron.h>

namespace {

template <typename T> T take(const uint8_t *& data, size_t & size) {
  T value{};
  if (size >= sizeof(T)) {
    std::memcpy(&value, data, sizeof(T));
    data += sizeof(T);
    size -= sizeof(T);
  }
  return value;
}

void parsers(const char * text, size_t len) {
  GCHRON_Error err{};
  GCHRON_IntervalSpec interval{};
  gchron_parse_iso8601_interval(text, len, nullptr, &interval, nullptr, &err);

  GCHRON_FixedClock clock;
  const GCHRON_Instant now = {1700000000, 0};
  gchron_clock_fixed(now, &clock);
  GCHRON_OffsetDateTime odt{};
  gchron_parse_http_date(text, len, &clock.clock, nullptr, &odt, nullptr,
      &err);
  gchron_parse_rfc5322(text, len, nullptr, nullptr, &odt, nullptr, &err);

  GCHRON_Instant at{};
  GCHRON_DateTime civil{};
  gchron_interop_from_asn1_utctime(text, len, 50, &at);
  gchron_interop_from_asn1_gentime(text, len, &at);
  gchron_interop_from_exif(text, len, &civil);
}

void numbers(const uint8_t * data, size_t size) {
  GCHRON_Instant at{};
  GCHRON_Instant other{};
  GCHRON_DateTime civil{};
  double value = 0;

  const double serial = take<double>(data, size);
  gchron_interop_from_excel_1900(serial, &civil);
  gchron_interop_from_excel_1904(serial, &civil);
  gchron_interop_from_mjd(serial, &at);
  gchron_interop_from_cocoa(serial, &at);

  at.sec = take<int64_t>(data, size);
  at.nsec = static_cast<int32_t>(take<uint32_t>(data, size) % 1000000000u);
  gchron_interop_to_mjd(&at, &value);
  gchron_interop_to_cocoa(&at, &value);
  uint32_t hfs = 0;
  gchron_interop_to_hfs_plus(&at, &hfs);
  char gentime[GCHRON_ASN1_GENTIME_BYTES];
  gchron_interop_to_asn1_gentime(&at, gentime);

  gchron_interop_from_filetime(take<uint64_t>(data, size), &other);
  gchron_interop_from_dotnet_ticks(take<int64_t>(data, size), &other);
  const uint64_t ntp = take<uint64_t>(data, size);
  gchron_interop_from_ntp(ntp, take<int32_t>(data, size), &other);
  const uint16_t dos_date = take<uint16_t>(data, size);
  gchron_interop_from_dos(dos_date, take<uint16_t>(data, size), &civil);
}

void rounding(const uint8_t * data, size_t size) {
  const uint8_t unit_byte = take<uint8_t>(data, size);
  const uint8_t mode_byte = take<uint8_t>(data, size);
  const int64_t seconds = static_cast<int64_t>(take<uint32_t>(data, size));
  const std::string rule(reinterpret_cast<const char *>(data), size);

  GCHRON_ZoneDb * db = nullptr;
  if (gchron_zonedb_embedded(nullptr, nullptr, &db) != GCHRON_OK) {
    return;
  }
  const GCHRON_Zone * zone = nullptr;
  GCHRON_ZonedDateTime in{};
  const GCHRON_Instant at = {seconds, 0};
  if (gchron_zonedb_posix(db, rule.c_str(), &zone) == GCHRON_OK
      && gchron_zoned_from_instant(at, zone, &in) == GCHRON_OK) {
    const GCHRON_Unit unit = static_cast<GCHRON_Unit>(
        GCHRON_UNIT_NANOSECOND + unit_byte % (GCHRON_UNIT_COUNT - 1));
    GCHRON_ZonedDateTime out{};
    const GCHRON_Result result = gchron_zoned_round(&in, unit, 1,
        static_cast<GCHRON_Rounding>(mode_byte % 6),
        static_cast<GCHRON_Resolve>(mode_byte / 6 % 4), &out);
    assert(result != GCHRON_ERR_INTERNAL);

    GCHRON_DateTime civil{};
    GCHRON_CivilOffsets options{};
    if (gchron_instant_to_utc(&at, &civil) == GCHRON_OK
        && gchron_zone_offsets_for_civil(zone, civil, &options) == GCHRON_OK
        && options.count == 0) {
      assert(options.gap_seconds > 0);
      assert(std::llabs(options.transition.sec - seconds) <= 4 * 86400);
    }
  }
  gchron_zonedb_destroy(db);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  if (size == 0) {
    return 0;
  }
  const uint8_t selector = data[0] % 3;
  data += 1;
  size -= 1;
  if (selector == 0) {
    parsers(reinterpret_cast<const char *>(data), size);
  }
  else if (selector == 1) {
    numbers(data, size);
  }
  else {
    rounding(data, size);
  }
  return 0;
}
