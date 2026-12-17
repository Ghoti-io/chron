/**
 * @file
 *
 * ECMAScript's Date strings: the Date Time String Format, the legacy
 * `Date.parse` grammar and the five writers.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "../test_helpers.h"

namespace {

constexpr int64_t kMax = GCHRON_ECMASCRIPT_TIME_MAX_MS;

struct Zones {
  GCHRON_ZoneDb * db = nullptr;
  Zones() {
    EXPECT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db));
  }
  ~Zones() {
    gchron_zonedb_destroy(db);
  }
  const GCHRON_Zone * zone(const char * id) {
    const GCHRON_Zone * z = nullptr;
    EXPECT_EQ(GCHRON_OK, gchron_zonedb_zone(db, id, &z)) << id;
    return z;
  }
};

GCHRON_ParseOptions legacy() {
  GCHRON_ParseOptions opts;
  gchron_parse_options_date_parse(&opts);
  return opts;
}

GCHRON_Instant at(int64_t millis) {
  GCHRON_Instant instant;
  EXPECT_EQ(GCHRON_OK, gchron_instant_from_unix_millis(millis, &instant));
  return instant;
}

/** The time value, or "NaN", as Date.parse would answer. */
std::string parse(const std::string & text, const GCHRON_Zone * zone = nullptr,
    bool use_legacy = true) {
  GCHRON_ParseOptions opts;
  gchron_parse_options_default(&opts);
  if (use_legacy) {
    gchron_parse_options_date_parse(&opts);
  }
  GCHRON_Instant out = {};
  GCHRON_Result result = gchron_parse_ecmascript(
      text.data(), text.size(), zone, &opts, &out, nullptr);
  if (result != GCHRON_OK) {
    EXPECT_TRUE(result == GCHRON_ERR_FORMAT || result == GCHRON_ERR_RANGE)
        << text;
    return "NaN";
  }
  return std::to_string(out.sec * 1000 + out.nsec / 1000000);
}

std::string ms(int64_t value) {
  return std::to_string(value);
}

enum Form { ISO, STRING, DATE, TIME, UTC };

std::string write(Form form, int64_t millis, const GCHRON_Zone * zone,
    const char * name = nullptr) {
  char buf[GCHRON_ECMASCRIPT_STRING_MAX];
  size_t len = 0;
  GCHRON_Instant i = at(millis);
  GCHRON_Result result = GCHRON_ERR_INTERNAL;
  switch (form) {
    case ISO:
      result = gchron_write_ecmascript_iso(&i, buf, sizeof(buf), &len);
      break;
    case STRING:
      result = gchron_write_ecmascript_string(
          &i, zone, name, buf, sizeof(buf), &len);
      break;
    case DATE:
      result = gchron_write_ecmascript_date_string(
          &i, zone, buf, sizeof(buf), &len);
      break;
    case TIME:
      result = gchron_write_ecmascript_time_string(
          &i, zone, name, buf, sizeof(buf), &len);
      break;
    case UTC:
      result = gchron_write_ecmascript_utc_string(&i, buf, sizeof(buf), &len);
      break;
  }
  EXPECT_EQ(GCHRON_OK, result) << millis;
  if (result != GCHRON_OK) {
    return std::string();
  }
  EXPECT_EQ(std::string(buf).size(), len);
  return std::string(buf);
}

int hex(char c) {
  return c <= '9' ? c - '0' : c - 'a' + 10;
}

std::string unescape(const std::string & text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\\') {
      out += static_cast<char>(hex(text[i + 2]) * 16 + hex(text[i + 3]));
      i += 3;
    }
    else {
      out += text[i];
    }
  }
  return out;
}

TEST(EcmaScriptFormat, TheEditionsFormatAlone) {
  const struct {
    const char * text;
    int64_t value;
  } rows[] = {
    {"1970", 0},
    {"1970-01", 0},
    {"1970-01-01", 0},
    {"1970-01-02T00:00", 86400000},
    {"1970-01-01T00:00:01", 1000},
    {"1970-01-01T00:00:00.001", 1},
    {"1969-12-31T23:59:59.999Z", -1},
    {"1970-01-01T05:30+05:30", 0},
    {"1970-01-01T00:00:00-08:00", 28800000},
    {"1970-01-01T24:00", 86400000},
    {"1970-01-01T24:00:00.000Z", 86400000},
    {"+001970-01-01T00:00Z", 0},
    {"+000000-01-01T00:00:00Z", INT64_C(-62167219200000)},
    {"-000001-01-01", INT64_C(-62198755200000)},
    {"+275760-09-13T00:00:00.000Z", kMax},
    {"-271821-04-20T00:00:00.000Z", -kMax},
    {"+275760-09-13T01:00:00+01:00", kMax},
    /* A day the month lacks is within the format's bounds and rolls on. */
    {"2025-02-30", 1740873600000},
  };
  for (const auto & row : rows) {
    EXPECT_EQ(ms(row.value), parse(row.text, nullptr, false)) << row.text;
    EXPECT_EQ(ms(row.value), parse(row.text, nullptr, true)) << row.text;
  }
}

TEST(EcmaScriptFormat, WhatIsNotTheFormat) {
  const char * rows[] = {
    "", "197", "19700", "1970-1", "1970-01-1", "1970-13", "1970-00",
    "1970-01-32", "1970-01-00", "-000000-01-01", "+01970-01-01",
    "1970-01-01T", "1970-01-01T00", "1970-01-01T0:00", "1970-01-01T25:00",
    "1970-01-01T24:01", "1970-01-01T24:00:00.001", "1970-01-01T00:60",
    "1970-01-01T00:00:60", "1970-01-01T00:00:00.", "1970-01-01T00:00:00.00",
    "1970-01-01T00:00:00.0000", "1970-01-01T00:00+24:00",
    "1970-01-01T00:00+00:60", "1970-01-01T00:00+0100", "1970-01-01Z",
    "1970-01-01t00:00z", "1970-01-01 00:00", "1970-01-01T00:00Zx",
    " 1970", "1970 ", "+275760-09-13T00:00:00.001Z",
    "-271821-04-19T23:59:59.999Z", "+999999-01-01",
  };
  for (const char * row : rows) {
    EXPECT_EQ("NaN", parse(row, nullptr, false)) << row;
  }
}

TEST(EcmaScriptFormat, TheLegacyGrammarIsOptIn) {
  EXPECT_EQ("NaN", parse("Jun 3, 2025", nullptr, false));
  EXPECT_NE("NaN", parse("Jun 3, 2025", nullptr, true));
  GCHRON_Instant out = {};
  EXPECT_EQ(GCHRON_ERR_FORMAT,
      gchron_parse_ecmascript("Jun 3 2025", 10, nullptr, nullptr, &out,
          nullptr));
}

TEST(EcmaScriptFormat, TheExampleTable) {
  std::ifstream in(gchrontest::data_dir()
      + "/vectors/parse/ecmascript_date_parse.vec");
  ASSERT_TRUE(in.good());
  std::string line;
  int accepted = 0;
  int refused = 0;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') {
      continue;
    }
    size_t first = line.find('\t');
    size_t second = line.find('\t', first + 1);
    ASSERT_NE(std::string::npos, second) << line;
    std::string want = line.substr(0, first);
    std::string text = unescape(line.substr(first + 1, second - first - 1));
    EXPECT_EQ(want, parse(text)) << line;
    (want == "NaN" ? refused : accepted) += 1;
  }
  EXPECT_EQ(58, accepted);
  EXPECT_EQ(35, refused);
}

TEST(EcmaScriptFormat, LocalTimeIsTheZoneGivenAndNothingElse) {
  Zones zones;
  const GCHRON_Zone * ny = zones.zone("America/New_York");
  gchrontest::set_env("TZ", "Asia/Tokyo");
  /* Winter is five hours behind, summer four. */
  EXPECT_EQ(ms(1735707600000), parse("2025-01-01T00:00", ny));
  EXPECT_EQ(ms(1751342400000), parse("Jul 1, 2025", ny));
  /* A date alone in the format is UTC, a legacy date is local. */
  EXPECT_EQ(ms(1751328000000), parse("2025-07-01", ny));
  EXPECT_EQ(ms(1751328000000), parse("2025-07-01", nullptr));
  EXPECT_EQ(ms(1751328000000), parse("Jul 1, 2025", nullptr));
  /* A written offset wins over the zone. */
  EXPECT_EQ(ms(1751328000000), parse("Jul 1, 2025 GMT", ny));
  gchrontest::unset_env("TZ");
}

TEST(EcmaScriptFormat, GapsAndOverlapsTakeTheOffsetBefore) {
  Zones zones;
  const GCHRON_Zone * ny = zones.zone("America/New_York");
  /* 2:30 on 9 March 2025 did not happen: it is read at -05:00. */
  EXPECT_EQ(ms(1741505400000), parse("2025-03-09T02:30", ny));
  EXPECT_EQ(ms(1741505400000), parse("3/9/2025 2:30", ny));
  /* 1:30 on 2 November happened twice: the earlier, at -04:00. */
  EXPECT_EQ(ms(1762061400000), parse("2025-11-02T01:30", ny));
  EXPECT_EQ(ms(1762061400000), parse("2025-11-02 01:30", ny));
}

TEST(EcmaScriptFormat, WritersMatchTheEdition) {
  Zones zones;
  const GCHRON_Zone * ny = zones.zone("America/New_York");
  const int64_t t = 1748946030123;
  EXPECT_EQ("2025-06-03T10:20:30.123Z", write(ISO, t, nullptr));
  EXPECT_EQ("Tue Jun 03 2025 10:20:30 GMT+0000 (UTC)",
      write(STRING, t, nullptr));
  EXPECT_EQ("Tue Jun 03 2025 06:20:30 GMT-0400 (EDT)", write(STRING, t, ny));
  EXPECT_EQ("Tue Jun 03 2025", write(DATE, t, ny));
  EXPECT_EQ("06:20:30 GMT-0400 (EDT)", write(TIME, t, ny));
  EXPECT_EQ("Tue, 03 Jun 2025 10:20:30 GMT", write(UTC, t, ny));
  EXPECT_EQ("06:20:30 GMT-0400", write(TIME, t, ny, ""));
  EXPECT_EQ("06:20:30 GMT-0400 (Eastern (x))",
      write(TIME, t, ny, "Eastern (x)"));
  /* Milliseconds are dropped downward on both sides of the epoch. */
  EXPECT_EQ("Wed, 31 Dec 1969 23:59:59 GMT", write(UTC, -1, nullptr));
  EXPECT_EQ("1969-12-31T23:59:59.999Z", write(ISO, -1, nullptr));
}

TEST(EcmaScriptFormat, WritersOverTheWholeRange) {
  EXPECT_EQ("+275760-09-13T00:00:00.000Z", write(ISO, kMax, nullptr));
  EXPECT_EQ("-271821-04-20T00:00:00.000Z", write(ISO, -kMax, nullptr));
  EXPECT_EQ("Sat, 13 Sep 275760 00:00:00 GMT", write(UTC, kMax, nullptr));
  EXPECT_EQ("Tue, 20 Apr -271821 00:00:00 GMT", write(UTC, -kMax, nullptr));
  EXPECT_EQ("Sat Sep 13 275760", write(DATE, kMax, nullptr));
  EXPECT_EQ("Tue Apr 20 -271821", write(DATE, -kMax, nullptr));
  EXPECT_EQ("Fri, 01 Jan -0001 00:00:00 GMT",
      write(UTC, INT64_C(-62198755200000), nullptr));
  EXPECT_EQ("Sat, 01 Jan 0000 00:00:00 GMT",
      write(UTC, INT64_C(-62167219200000), nullptr));
  EXPECT_EQ("9999-12-31T23:59:59.999Z",
      write(ISO, INT64_C(253402300799999), nullptr));
  EXPECT_EQ("+010000-01-01T00:00:00.000Z",
      write(ISO, INT64_C(253402300800000), nullptr));
}

/** Date.parse(x.toString()) and friends give x, to the second. */
TEST(EcmaScriptFormat, TheWritersReadBack) {
  Zones zones;
  const GCHRON_Zone * list[] = {
    nullptr,
    zones.zone("America/New_York"),
    zones.zone("Asia/Kolkata"),
    zones.zone("Europe/London"),
    zones.zone("Africa/Monrovia"),
    zones.zone("Australia/Lord_Howe"),
    zones.zone("Pacific/Kiritimati"),
  };
  std::vector<int64_t> values = {kMax, -kMax, kMax - 999, -kMax + 999, 0, -1,
    INT64_C(-62167219200000), INT64_C(-62198755200000),
    INT64_C(-59011459200000), INT64_C(-2717650800000),
    INT64_C(-2717650800001), INT64_C(-1500000000000)};
  /* A fixed stride over the whole range, and a finer one near the present. */
  for (int64_t v = -kMax; v <= kMax; v += INT64_C(8640000000000000) / 997) {
    values.push_back(v);
  }
  for (int64_t v = INT64_C(-5000000000000); v < INT64_C(4000000000000);
       v += INT64_C(3000000017)) {
    values.push_back(v);
  }
  for (const GCHRON_Zone * zone : list) {
    for (int64_t value : values) {
      std::string second = ms((value >= 0 ? value / 1000
                                          : -((-value + 999) / 1000))
          * 1000);
      std::string iso = write(ISO, value, zone);
      std::string local = write(STRING, value, zone);
      std::string utc = write(UTC, value, zone);
      ASSERT_EQ(ms(value), parse(iso, zone)) << iso;
      ASSERT_EQ(second, parse(utc, zone)) << utc;
      ASSERT_EQ(second, parse(local, zone))
          << local << " in " << (zone ? gchron_zone_id(zone) : "UTC");
    }
  }
}

/** A zone offset with seconds is cut to minutes when written, and restored. */
TEST(EcmaScriptFormat, AnOffsetWithSecondsReadsBack) {
  Zones zones;
  const GCHRON_Zone * ny = zones.zone("America/New_York");
  const int64_t t = INT64_C(-5000000000000);
  std::string text = write(STRING, t, ny);
  EXPECT_NE(std::string::npos, text.find("GMT-0456 (LMT)")) << text;
  EXPECT_EQ(ms(t), parse(text, ny));
  /* With no zone there is nothing to restore it from. */
  EXPECT_EQ(ms(t - 2000), parse(text, nullptr));
  /* And an offset the zone does not have is taken as written. */
  EXPECT_EQ(ms(1748946030000),
      parse("Tue Jun 03 2025 10:20:30 GMT+0000", ny));
}

/** The engines misread years below 100 in their own output. */
TEST(EcmaScriptFormat, ExactFormsKeepTheirYear) {
  EXPECT_EQ(ms(INT64_C(-59029776000000)),
      parse("Wed Jun 03 0099 00:00:00 GMT+0000"));
  EXPECT_EQ(ms(INT64_C(-59029776000000)),
      parse("Wed, 03 Jun 0099 00:00:00 GMT"));
  /* toDateString's shape is not one of the two, and follows the engines. */
  EXPECT_EQ(ms(928368000000), parse("Wed Jun 03 0099"));
  /* A shape with a day the month lacks was written by nobody. */
  EXPECT_EQ("NaN", parse("Wed, 31 Jun -0099 00:00:00 GMT"));
  EXPECT_EQ("NaN", parse("Wed, 03 Jun -0000 00:00:00 GMT"));
  EXPECT_EQ("NaN", parse("Wed, 03 Jun 010000 00:00:00 GMT-"));
}

TEST(EcmaScriptFormat, Utf16ReadsTheSameText) {
  GCHRON_ParseOptions opts = legacy();
  const std::u16string text = u"Jun 3, 2025 10:00 GMT (中)";
  GCHRON_Instant out = {};
  ASSERT_EQ(GCHRON_OK,
      gchron_parse_ecmascript_utf16(
          reinterpret_cast<const uint16_t *>(text.data()), text.size(),
          nullptr, &opts, &out, nullptr));
  EXPECT_EQ(1748944800, out.sec);
  /* A unit whose low byte is a digit is not a digit. */
  const std::u16string odd = u"Ĳ025";
  EXPECT_EQ(GCHRON_ERR_FORMAT,
      gchron_parse_ecmascript_utf16(
          reinterpret_cast<const uint16_t *>(odd.data()), odd.size(), nullptr,
          &opts, &out, nullptr));
}

/** The input is not NUL-terminated, and every prefix of it must be safe. */
TEST(EcmaScriptFormat, EveryPrefixIsReadWithinItsLength) {
  GCHRON_ParseOptions opts = legacy();
  const std::string texts[] = {
    "Tue, 03 Jun 2025 10:20:30 GMT", "Tue Jun 03 2025 10:20:30 GMT+0000 (x)",
    "+275760-09-13T00:00:00.000+00:00", "6/3/2025 1:00 pm +01:00",
  };
  for (const std::string & text : texts) {
    for (size_t n = 0; n <= text.size(); ++n) {
      std::vector<char> exact(text.begin(), text.begin() + n);
      exact.reserve(n ? n : 1);
      GCHRON_Instant out = {};
      GCHRON_Result result = gchron_parse_ecmascript(
          exact.data(), n, nullptr, &opts, &out, nullptr);
      if (n == text.size()) {
        EXPECT_EQ(GCHRON_OK, result) << text;
      }
    }
  }
}

TEST(EcmaScriptFormat, ArgumentsAndLimits) {
  GCHRON_Instant out = {42, 7};
  GCHRON_Error err = {};
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_parse_ecmascript(nullptr, 0, nullptr, nullptr, &out, &err));
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_parse_ecmascript("1970", 4, nullptr, nullptr, nullptr, &err));
  EXPECT_EQ(GCHRON_ERR_FORMAT,
      gchron_parse_ecmascript("x", 1, nullptr, nullptr, &out, &err));
  EXPECT_EQ(42, out.sec) << "untouched on failure";
  std::string longer = "1970 (" + std::string(5000, 'x') + ")";
  EXPECT_EQ(GCHRON_ERR_LIMIT,
      gchron_parse_ecmascript(longer.data(), longer.size(), nullptr, nullptr,
          &out, &err));
  GCHRON_Limits limits;
  gchron_limits_default(&limits);
  limits.max_parse_length = 0;
  GCHRON_ParseOptions opts = legacy();
  opts.limits = &limits;
  std::string commented
      = "Jun 3 2025 (" + std::string(100000, 'x') + ")";
  EXPECT_EQ(GCHRON_OK,
      gchron_parse_ecmascript(commented.data(), commented.size(), nullptr,
          &opts, &out, &err));

  char buf[GCHRON_ECMASCRIPT_STRING_MAX] = "kept";
  size_t len = 0;
  GCHRON_Instant zero = at(0);
  EXPECT_EQ(GCHRON_ERR_LIMIT,
      gchron_write_ecmascript_iso(&zero, nullptr, 0, &len));
  EXPECT_EQ(24u, len);
  EXPECT_EQ(GCHRON_ERR_LIMIT,
      gchron_write_ecmascript_iso(&zero, buf, len, nullptr));
  EXPECT_STREQ("kept", buf);
  EXPECT_EQ(GCHRON_OK,
      gchron_write_ecmascript_iso(&zero, buf, len + 1, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_write_ecmascript_iso(&zero, nullptr, 10, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_write_ecmascript_iso(nullptr, buf, sizeof(buf), nullptr));
  GCHRON_Instant past = at(kMax + 1);
  GCHRON_Instant before = at(-kMax - 1);
  EXPECT_EQ(GCHRON_ERR_RANGE,
      gchron_write_ecmascript_iso(&past, buf, sizeof(buf), nullptr));
  EXPECT_EQ(GCHRON_ERR_RANGE,
      gchron_write_ecmascript_utc_string(&before, buf, sizeof(buf), nullptr));
  EXPECT_EQ(GCHRON_ERR_RANGE,
      gchron_write_ecmascript_string(
          &past, nullptr, nullptr, buf, sizeof(buf), nullptr));
  std::string longest(GCHRON_ZONE_ID_MAX, 'n');
  EXPECT_EQ(GCHRON_OK,
      gchron_write_ecmascript_string(
          &zero, nullptr, longest.c_str(), buf, sizeof(buf), nullptr));
  std::string too_long(GCHRON_ZONE_ID_MAX + 1, 'n');
  for (const char * name : {too_long.c_str(), "a)", "(a", ")("}) {
    EXPECT_EQ(GCHRON_ERR_INVALID,
        gchron_write_ecmascript_time_string(
            &zero, nullptr, name, buf, sizeof(buf), nullptr))
        << name;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
