/**
 * @file
 *
 * Zones, and the two ways a wall-clock reading can fail to name an instant.
 *
 * The zdump differential in tests/conformance checks the offset at every
 * transition of twenty zones. What is here is the behaviour no transition
 * table states directly: what happens when a caller asks about a reading that
 * never occurred, or occurred twice, and what each GCHRON_Resolve does about
 * it.
 *
 * Every expected value below came from Python's `zoneinfo` reading the same
 * TZif files - never from anybody's recollection of what a zone does, which
 * design.md section 12 names as the thing under test rather than the
 * authority.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <cstdint>
#include <cstdio>
#include <cstring>

#include <gtest/gtest.h>
#include <cstdlib>

#include <ghoti.io/chron/chron.h>

#include "test_helpers.h"

namespace {

class Zones : public ::testing::Test {
protected:
  void SetUp() override {
    // Not a skip: a machine with no zoneinfo cannot check any of this, and a
    // suite that passed anyway would be measuring nothing.
    ASSERT_EQ(GCHRON_OK, gchrontest::open_zonedb(&db_))
        << "no system zoneinfo directory";
  }
  void TearDown() override { gchron_zonedb_destroy(db_); }

  const GCHRON_Zone * zone(const char * id) {
    const GCHRON_Zone * z = nullptr;
    EXPECT_EQ(GCHRON_OK, gchron_zonedb_zone(db_, id, &z)) << id;
    return z;
  }

  GCHRON_ZoneDb * db_ = nullptr;
};

} // namespace

TEST_F(Zones, ADatabaseSaysWhereItsDataCameFromAndWhichRelease) {
#ifdef _WIN32
  // gchrontest::open_zonedb() falls back to the embedded table here.
  const char * tzdir = std::getenv("TZDIR");
  EXPECT_EQ((tzdir == nullptr || tzdir[0] == '\0')
          ? GCHRON_ZONE_SOURCE_EMBEDDED : GCHRON_ZONE_SOURCE_SYSTEM,
      gchron_zonedb_source(db_));
#else
  EXPECT_EQ(GCHRON_ZONE_SOURCE_SYSTEM, gchron_zonedb_source(db_));
#endif
  // "Which rules produced this timestamp" is an audit question, and a library
  // that cannot answer has made the dispute unresolvable (section 6.6).
  const char * version = gchron_zonedb_version(db_);
  ASSERT_NE(nullptr, version);
  EXPECT_GE(std::strlen(version), 5u) << "a tzdata release is like 2026c";
}

TEST_F(Zones, ZonesAreCachedAndIdentityIsPointerIdentity) {
  const GCHRON_Zone * a = zone("Europe/Paris");
  const GCHRON_Zone * b = zone("Europe/Paris");
  EXPECT_EQ(a, b) << "a database hands out one zone per identifier";
  EXPECT_STREQ("Europe/Paris", gchron_zone_id(a));
}

// Mistake M12: `CST` is China, Cuba and Central, and `IST` is India, Israel
// and Ireland. Abbreviations are output-only, and no lookup takes one.
TEST_F(Zones, AnAbbreviationIsNotAnIdentifier) {
  const GCHRON_Zone * z = nullptr;
  EXPECT_NE(GCHRON_OK, gchron_zonedb_zone(db_, "CST", &z));
  EXPECT_NE(GCHRON_OK, gchron_zonedb_zone(db_, "IST", &z));
  EXPECT_NE(GCHRON_OK, gchron_zonedb_zone(db_, "PDT", &z));
}

// A zone identifier reaches this library from a document - RFC 9557 puts one
// inside a timestamp - and is about to become a path.
TEST_F(Zones, AnIdentifierThatCouldEscapeTheDirectoryIsRefused) {
  const GCHRON_Zone * z = nullptr;
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_zonedb_zone(db_, "../../etc/passwd", &z));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_zone(db_, "/etc/passwd", &z));
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_zonedb_zone(db_, "Europe/../../etc/passwd", &z));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_zone(db_, "Europe//Paris", &z));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_zone(db_, "Europe/Paris/", &z));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_zone(db_, "", &z));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_zone(db_, "Europe\\Paris", &z));
  // Not an escape, but a second spelling of one file, and there is no end to
  // them: each would take another place in the cache.
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_zone(db_, "Europe/./Paris", &z));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_zone(db_, "Europe/Paris/.", &z));
  // A well-formed identifier that simply is not there is a different answer.
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
      gchron_zonedb_zone(db_, "Europe/Atlantis", &z));
}

// A document chooses its own offset. Were each one counted, a stream of them
// would leave every named zone not yet loaded refused for good.
TEST(ZoneCache, FixedOffsetsDoNotUseUpTheZoneLimit) {
  GCHRON_Limits limits;
  gchron_limits_default(&limits);
  limits.max_zones = 2;
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, &limits, &db));

  const GCHRON_Zone * z = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_zone(db, "Europe/Paris", &z));
  for (int minute = -100; minute <= 100; ++minute) {
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_fixed(db, minute * 60, &z)) << minute;
  }
  EXPECT_EQ(GCHRON_OK, gchron_zonedb_zone(db, "Asia/Tokyo", &z));
  // The limit still holds for named zones.
  EXPECT_EQ(GCHRON_ERR_LIMIT,
      gchron_zonedb_zone(db, "America/New_York", &z));
  EXPECT_EQ(GCHRON_OK, gchron_zonedb_fixed(db, 3600, &z));
  gchron_zonedb_destroy(db);
}

/*
 * A backward-compatibility link is an ordinary file in the directory - `zic`
 * writes it as a copy or a hard link - so it loads like any other zone and
 * answers the same questions as what it links to.
 *
 * Whether any are *installed* is the distribution's decision, not this
 * library's: Debian moved them to a separate `tzdata-legacy` package, so this
 * machine has 486 zones and no `US/Eastern`. The test therefore checks the
 * behaviour on whichever links the database actually has, and **says how many
 * it found** - because design.md section 12 asks that skips be counted rather
 * than silent, and a test that quietly checked nothing would look identical
 * to one that passed.
 */
TEST_F(Zones, BackwardCompatibilityLinksResolveWhereTheyAreInstalled) {
  struct Link { const char * link; const char * canonical; };
  const Link links[] = {
    { "US/Eastern", "America/New_York" },
    { "Asia/Calcutta", "Asia/Kolkata" },
    { "Europe/Kiev", "Europe/Kyiv" },
    { "Australia/Canberra", "Australia/Sydney" },
    { "GMT", "Etc/GMT" },
  };
  GCHRON_Instant midsummer{};
  ASSERT_EQ(GCHRON_OK, gchron_instant_create(1781539200, 0, &midsummer));

  size_t checked = 0;
  for (const Link & entry : links) {
    const GCHRON_Zone * via_link = nullptr;
    const GCHRON_Zone * via_name = nullptr;
    if (gchron_zonedb_zone(db_, entry.link, &via_link) != GCHRON_OK) {
      continue;
    }
    ASSERT_EQ(GCHRON_OK,
        gchron_zonedb_zone(db_, entry.canonical, &via_name))
        << entry.link << " is installed but " << entry.canonical << " is not";

    GCHRON_ZoneInfo a{};
    GCHRON_ZoneInfo b{};
    ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(via_link, midsummer, &a));
    ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(via_name, midsummer, &b));
    EXPECT_EQ(b.offset_sec, a.offset_sec) << entry.link;
    EXPECT_STREQ(b.abbreviation, a.abbreviation) << entry.link;
    // The identifier it was asked for is the identifier it reports.
    EXPECT_STREQ(entry.link, gchron_zone_id(via_link));
    ++checked;
  }
  std::printf("[          ] %zu of %zu backward links installed here\n",
      checked, sizeof(links) / sizeof(links[0]));
}

// A fixed offset is a zone too, so that every code path is one code path.
TEST_F(Zones, AFixedOffsetIsAZone) {
  const GCHRON_Zone * utc = nullptr;
  const GCHRON_Zone * plus_530 = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_utc(db_, &utc));
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_fixed(db_, 5 * 3600 + 30 * 60, &plus_530));

  EXPECT_TRUE(gchron_zone_is_fixed(utc));
  EXPECT_TRUE(gchron_zone_is_fixed(plus_530));

  GCHRON_Instant now{};
  ASSERT_EQ(GCHRON_OK, gchron_instant_create(1781539200, 0, &now));
  GCHRON_ZoneInfo info{};
  ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(plus_530, now, &info));
  EXPECT_EQ(5 * 3600 + 30 * 60, info.offset_sec);
  EXPECT_FALSE(info.is_dst);
  EXPECT_STREQ("+0530", info.abbreviation);

  // It never changes, and saying so is an answer rather than an error in the
  // data.
  GCHRON_Transition transition{};
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
      gchron_zone_next_transition(plus_530, now, &transition));

  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_fixed(db_, 86400, &plus_530));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_fixed(db_, -86400, &plus_530));
}

/*
 * The gap. On 8 March 2026 New York's clocks go from 01:59:59 to 03:00:00, so
 * 02:30 never happens - and mistake M1 is that a library which has one type
 * for both kinds of time cannot say so.
 */
TEST_F(Zones, AReadingInAGapNamesNoInstant) {
  const GCHRON_Zone * ny = zone("America/New_York");
  GCHRON_DateTime civil = gchrontest::datetime(2026, 3, 8, 2, 30, 0);
  GCHRON_CivilOffsets options{};

  // The primitive reports a gap as a count of zero and *not* as an error: a
  // calendar interface needs to show the ambiguity, not have it resolved out
  // of sight.
  ASSERT_EQ(GCHRON_OK, gchron_zone_offsets_for_civil(ny, civil, &options));
  EXPECT_EQ(0, options.count);
  EXPECT_EQ(3600, options.gap_seconds);

  GCHRON_ZonedDateTime zoned{};
  // The default refuses (design.md section 3.7), and on failure the out
  // parameter is not written.
  EXPECT_EQ(GCHRON_ERR_GAP,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_REJECT, &zoned));

  // EARLIER is the last instant before the jump; LATER the first after it.
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_LATER, &zoned));
  EXPECT_EQ(-4 * 3600, zoned.offset_sec);
  GCHRON_DateTime back{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&zoned, &back));
  EXPECT_EQ(3, back.time.hour);
  EXPECT_EQ(0, back.time.minute);

  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_EARLIER, &zoned));
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&zoned, &back));
  EXPECT_EQ(1, back.time.hour);
  EXPECT_EQ(59, back.time.minute);
  EXPECT_EQ(59, back.time.second);

  // COMPATIBLE pushes forward by the length of the gap: 02:30 becomes 03:30.
  // This is what java.time and legacy JavaScript Date do, and it is what a
  // caller has to name rather than get by default.
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_COMPATIBLE, &zoned));
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&zoned, &back));
  EXPECT_EQ(3, back.time.hour);
  EXPECT_EQ(30, back.time.minute);
}

/*
 * The overlap. On 1 November 2026 New York's clocks go back, so 01:30 happens
 * twice: once on EDT and once on EST, one hour apart.
 */
TEST_F(Zones, AReadingInAnOverlapNamesTwoInstants) {
  const GCHRON_Zone * ny = zone("America/New_York");
  GCHRON_DateTime civil = gchrontest::datetime(2026, 11, 1, 1, 30, 0);
  GCHRON_CivilOffsets options{};

  ASSERT_EQ(GCHRON_OK, gchron_zone_offsets_for_civil(ny, civil, &options));
  ASSERT_EQ(2, options.count);
  // Earliest first. Both values are Python's zoneinfo's, not recollection.
  EXPECT_EQ(1793511000, options.instants[0].sec);
  EXPECT_EQ(1793514600, options.instants[1].sec);
  EXPECT_EQ(-4 * 3600, options.options[0].offset_sec);
  EXPECT_TRUE(options.options[0].is_dst);
  EXPECT_STREQ("EDT", options.options[0].abbreviation);
  EXPECT_EQ(-5 * 3600, options.options[1].offset_sec);
  EXPECT_FALSE(options.options[1].is_dst);
  EXPECT_STREQ("EST", options.options[1].abbreviation);

  GCHRON_ZonedDateTime zoned{};
  EXPECT_EQ(GCHRON_ERR_AMBIGUOUS,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_REJECT, &zoned));

  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_EARLIER, &zoned));
  EXPECT_EQ(1793511000, zoned.instant.sec);
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_LATER, &zoned));
  EXPECT_EQ(1793514600, zoned.instant.sec);
  // Temporal's COMPATIBLE takes the first occurrence of an overlap.
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_COMPATIBLE, &zoned));
  EXPECT_EQ(1793511000, zoned.instant.sec);
}

TEST_F(Zones, AnOrdinaryReadingNamesExactlyOneInstant) {
  const GCHRON_Zone * ny = zone("America/New_York");
  GCHRON_DateTime civil = gchrontest::datetime(2026, 6, 15, 12, 0, 0);
  GCHRON_CivilOffsets options{};
  ASSERT_EQ(GCHRON_OK, gchron_zone_offsets_for_civil(ny, civil, &options));
  ASSERT_EQ(1, options.count);
  EXPECT_EQ(1781539200, options.instants[0].sec);

  // Every GCHRON_Resolve gives the same answer when there is nothing to
  // resolve, the refusing default included.
  for (int policy = 0; policy <= GCHRON_RESOLVE_COMPATIBLE; ++policy) {
    GCHRON_ZonedDateTime zoned{};
    ASSERT_EQ(GCHRON_OK,
        gchron_zoned_from_civil(civil, ny,
            static_cast<GCHRON_Resolve>(policy), &zoned))
        << "policy " << policy;
    EXPECT_EQ(1781539200, zoned.instant.sec) << "policy " << policy;
  }
}

/*
 * Mistake M11. On 4 November 2018 São Paulo's clocks went from 23:59:59
 * straight to 01:00:00, so midnight did not exist that day and
 * `setHours(0,0,0,0)` has no answer. The first instant of the day is
 * 01:00:00-02:00, which Python's zoneinfo confirms is Unix second
 * 1541300400.
 */
TEST_F(Zones, StartOfDayIsNotMidnightWhereMidnightDidNotHappen) {
  const GCHRON_Zone * sp = zone("America/Sao_Paulo");
  GCHRON_DateTime noon = gchrontest::datetime(2018, 11, 4, 12, 0, 0);
  GCHRON_ZonedDateTime zoned{};
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(noon, sp, GCHRON_RESOLVE_REJECT, &zoned));

  GCHRON_ZonedDateTime start{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_start_of_day(&zoned, &start));
  EXPECT_EQ(1541300400, start.instant.sec);

  GCHRON_DateTime civil{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&start, &civil));
  EXPECT_EQ(4, civil.date.day);
  EXPECT_EQ(1, civil.time.hour) << "midnight did not exist that day";
  EXPECT_EQ(0, civil.time.minute);

  // And on an ordinary day it is midnight.
  GCHRON_DateTime ordinary = gchrontest::datetime(2018, 11, 6, 12, 0, 0);
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(ordinary, sp, GCHRON_RESOLVE_REJECT, &zoned));
  ASSERT_EQ(GCHRON_OK, gchron_zoned_start_of_day(&zoned, &start));
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&start, &civil));
  EXPECT_EQ(0, civil.time.hour);
}

/*
 * Europe/Dublin runs Irish Standard Time in summer and marks *winter* as its
 * daylight-saving type, with a negative offset from standard. A caller that
 * inferred the offset from the flag gets Ireland backwards, which is why
 * GCHRON_ZoneInfo carries both.
 */
TEST_F(Zones, TheDaylightSavingFlagIsNotTheSignOfTheOffset) {
  const GCHRON_Zone * dublin = zone("Europe/Dublin");
  GCHRON_ZoneInfo winter{};
  GCHRON_ZoneInfo summer{};
  GCHRON_Instant january{};
  GCHRON_Instant july{};
  ASSERT_EQ(GCHRON_OK, gchron_instant_create(1768478400, 0, &january));
  ASSERT_EQ(GCHRON_OK, gchron_instant_create(1784113200, 0, &july));

  ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(dublin, january, &winter));
  ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(dublin, july, &summer));

  EXPECT_EQ(0, winter.offset_sec);
  EXPECT_STREQ("GMT", winter.abbreviation);
  EXPECT_EQ(3600, summer.offset_sec);
  EXPECT_STREQ("IST", summer.abbreviation);
  // The smaller offset is the one the zone calls daylight saving.
  EXPECT_TRUE(winter.is_dst);
  EXPECT_FALSE(summer.is_dst);
}

/*
 * Lord Howe Island shifts by thirty minutes rather than an hour, so a gap
 * there is half the length every other implementation's constant assumes.
 */
TEST_F(Zones, AGapNeedNotBeAnHourLong) {
  const GCHRON_Zone * lhi = zone("Australia/Lord_Howe");
  GCHRON_CivilOffsets options{};

  GCHRON_DateTime in_gap = gchrontest::datetime(2026, 10, 4, 2, 15, 0);
  ASSERT_EQ(GCHRON_OK, gchron_zone_offsets_for_civil(lhi, in_gap, &options));
  EXPECT_EQ(0, options.count);
  EXPECT_EQ(1800, options.gap_seconds) << "Lord Howe shifts by half an hour";

  GCHRON_DateTime in_overlap = gchrontest::datetime(2026, 4, 5, 1, 45, 0);
  ASSERT_EQ(GCHRON_OK,
      gchron_zone_offsets_for_civil(lhi, in_overlap, &options));
  ASSERT_EQ(2, options.count);
  EXPECT_EQ(1775313900, options.instants[0].sec);
  EXPECT_EQ(1775315700, options.instants[1].sec);
  EXPECT_EQ(1800, options.instants[1].sec - options.instants[0].sec);
}

/*
 * Samoa crossed the date line on 30 December 2011: the day did not happen at
 * all. A gap need not be an hour, and it need not be a day either - it is
 * whatever the two offsets differ by.
 */
TEST_F(Zones, AWholeDayCanBeMissing) {
  const GCHRON_Zone * apia = zone("Pacific/Apia");
  GCHRON_DateTime civil = gchrontest::datetime(2011, 12, 30, 12, 0, 0);
  GCHRON_CivilOffsets options{};
  ASSERT_EQ(GCHRON_OK, gchron_zone_offsets_for_civil(apia, civil, &options));
  EXPECT_EQ(0, options.count);
  EXPECT_EQ(86400, options.gap_seconds);

  GCHRON_ZonedDateTime zoned{};
  EXPECT_EQ(GCHRON_ERR_GAP,
      gchron_zoned_from_civil(civil, apia, GCHRON_RESOLVE_REJECT, &zoned));
}

// Mistake M16 again, for zoned values: two readings in different zones are
// the same moment, and are not the same value.
TEST_F(Zones, CompareOrdersByInstantAndIdenticalComparesTheZoneToo) {
  const GCHRON_Zone * ny = zone("America/New_York");
  const GCHRON_Zone * paris = zone("Europe/Paris");
  GCHRON_Instant moment{};
  ASSERT_EQ(GCHRON_OK, gchron_instant_create(1781539200, 0, &moment));

  GCHRON_ZonedDateTime a{};
  GCHRON_ZonedDateTime b{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_from_instant(moment, ny, &a));
  ASSERT_EQ(GCHRON_OK, gchron_zoned_from_instant(moment, paris, &b));

  EXPECT_EQ(0, gchron_zoned_compare(&a, &b));
  EXPECT_FALSE(gchron_zoned_identical(&a, &b));
  EXPECT_TRUE(gchron_zoned_identical(&a, &a));
  EXPECT_LT(gchron_zoned_compare(nullptr, &a), 0);
  EXPECT_EQ(0, gchron_zoned_compare(nullptr, nullptr));

  // Different readings, same moment.
  GCHRON_DateTime ca{};
  GCHRON_DateTime cb{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&a, &ca));
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&b, &cb));
  EXPECT_NE(0, gchron_datetime_compare(&ca, &cb));
}

// Section 3.5: adding twenty-four hours is not adding a day, and on the night
// the clocks change they give different readings. Exact units are all phase 1
// offers; the calendar-unit question is phase 2's.
TEST_F(Zones, TwentyFourHoursIsNotADayAcrossATransition) {
  const GCHRON_Zone * ny = zone("America/New_York");
  GCHRON_DateTime civil = gchrontest::datetime(2026, 3, 7, 12, 0, 0);
  GCHRON_ZonedDateTime before{};
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_civil(civil, ny, GCHRON_RESOLVE_REJECT, &before));

  GCHRON_Duration day{};
  day.hours = 24;
  GCHRON_ZonedDateTime after{};
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_add(&before, &day, GCHRON_RESOLVE_REJECT,
          GCHRON_OVERFLOW_REJECT, &after));

  GCHRON_DateTime reading{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&after, &reading));
  EXPECT_EQ(8, reading.date.day);
  // Twenty-four hours after noon on the 7th is 13:00 on the 8th, because the
  // clocks went forward in between.
  EXPECT_EQ(13, reading.time.hour);

  // And one *day* keeps the wall-clock time, skipping the hour the zone
  // skipped: noon on the 7th plus a day is noon on the 8th, twenty-three
  // hours later. This is the row of design.md section 4.1's table that
  // matters.
  GCHRON_Duration calendar_day{};
  calendar_day.days = 1;
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_add(&before, &calendar_day, GCHRON_RESOLVE_REJECT,
          GCHRON_OVERFLOW_REJECT, &after));
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&after, &reading));
  EXPECT_EQ(8, reading.date.day);
  EXPECT_EQ(12, reading.time.hour) << "the same wall-clock time";
  EXPECT_EQ(23 * 3600, after.instant.sec - before.instant.sec)
      << "twenty-three hours of elapsed time, not twenty-four";
}

TEST_F(Zones, TheZoneIsAskedAgainRatherThanTheCachedOffsetTrusted) {
  const GCHRON_Zone * ny = zone("America/New_York");
  GCHRON_Instant moment{};
  ASSERT_EQ(GCHRON_OK, gchron_instant_create(1781539200, 0, &moment));
  GCHRON_ZonedDateTime zoned{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_from_instant(moment, ny, &zoned));

  // What the zone itself says, asked directly.
  GCHRON_ZoneInfo truth{};
  ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(ny, moment, &truth));
  EXPECT_EQ(-4 * 3600, truth.offset_sec) << "mid-June in New York is EDT";

  GCHRON_DateTime honest{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&zoned, &honest));

  // A caller who edited the cached offset by hand still gets the zone's
  // answer: the cache is a convenience and never the authority (section 3.5).
  zoned.offset_sec = 12345;
  GCHRON_DateTime civil{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&zoned, &civil));
  EXPECT_EQ(0, gchron_datetime_compare(&honest, &civil));
  EXPECT_EQ(12, civil.time.hour) << "16:00 UTC is 12:00 EDT";
}

TEST_F(Zones, ListingADatabaseGivesEveryIdentifierSorted) {
  const char * const * ids = nullptr;
  size_t count = 0;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_list(db_, &ids, &count));
  ASSERT_GT(count, 300u) << "the tzdb has hundreds of zones";

  bool found_paris = false;
  for (size_t i = 0; i + 1 < count; ++i) {
    // Sorted, so that a listing is stable across filesystems: readdir returns
    // entries in whatever order the directory happens to hold.
    ASSERT_LT(std::strcmp(ids[i], ids[i + 1]), 0)
        << ids[i] << " then " << ids[i + 1];
    if (std::strcmp(ids[i], "Europe/Paris") == 0) {
      found_paris = true;
    }
  }
  EXPECT_TRUE(found_paris);
}

TEST_F(Zones, DumpWritesSomethingForEveryInput) {
  FILE * sink = std::tmpfile();
  ASSERT_NE(nullptr, sink);
  gchron_zonedb_dump(db_, sink);
  gchron_zonedb_dump(nullptr, sink);
  gchron_zone_dump(zone("Europe/Paris"), sink);
  gchron_zone_dump(nullptr, sink);
  GCHRON_ZonedDateTime zoned{};
  GCHRON_Instant moment{};
  ASSERT_EQ(GCHRON_OK, gchron_instant_create(1781539200, 0, &moment));
  ASSERT_EQ(GCHRON_OK,
      gchron_zoned_from_instant(moment, zone("Europe/Paris"), &zoned));
  gchron_zoned_dump(&zoned, sink);
  gchron_zoned_dump(nullptr, sink);
  EXPECT_GT(std::ftell(sink), 0);
  std::fclose(sink);
}

/*
 * A zone directory too long for the filesystem to accept is a fact about the
 * environment, not about the identifier the caller passed.
 *
 * cutil reports `ENAMETOOLONG` as GCU_FILE_ERR_INVALID, on the reasoning that
 * only the caller can change its argument - which is right at that boundary
 * and wrong when it crosses this one, because the argument *this* library's
 * caller supplied is a zone name that may be perfectly good. Passed straight
 * through it told them to fix `Europe/Paris`.
 *
 * GCHRON_ERR_UNSUPPORTED - "this database does not have that zone" - is the
 * same answer an unreadable directory gives, which is what an over-long one
 * is a case of.
 */
TEST(ZoneDb, ADirectoryTooLongForTheFilesystemIsNotTheCallersZoneName) {
  std::string dir(5000, 'a');
  dir[0] = '/';
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_directory(dir.c_str(), nullptr, nullptr, &db));

  const GCHRON_Zone * zone = nullptr;
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
      gchron_zonedb_zone(db, "Europe/Paris", &zone))
      << "an over-long directory was reported as a bad zone identifier";
  EXPECT_EQ(nullptr, zone);

  // A name the tzdb only reaches through its link table takes the same route,
  // which it can only do because the failure above is spelled GCHRON_ERR_IO
  // underneath: that is the value gating the link lookup.
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
      gchron_zonedb_zone(db, "US/Eastern", &zone));

  gchron_zonedb_destroy(db);

  // And a genuinely bad argument still says so.
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_zonedb_zone(nullptr, "Europe/Paris", &zone));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

/*
 * max_tzif_bytes says "largest TZif image the zone loader will *read*", and
 * four places honour it: the parse-time length check in tzif.c, and three
 * reads - a named zone, a link target, and /etc/localtime.
 *
 * Only the parse-time one was tested, and the three reads could all be set to
 * "unlimited" with the whole suite still green. That is invisible from a
 * return code: an oversized zone fails with GCHRON_ERR_LIMIT whether the read
 * stopped at the cap or the parse rejected a megabyte already sitting in
 * memory. The status is the same and the memory is not, and a caller setting
 * this field is bounding the memory.
 *
 * So this asserts the bound. The file is far larger than the cap, and the
 * largest single allocation has to stay near the cap rather than near the
 * file. Dropping the cap at zonedb.c's named-zone read makes this fail with
 * "largest single allocation 2097152 bytes against a 4096-byte cap".
 *
 * It covers one of the three reads. The link-target read beside it and
 * local.c's /etc/localtime read are still decided by no test: the first needs
 * a link table a directory database does not build from a fixture, and the
 * second reads an absolute system path this suite cannot point elsewhere.
 * Both are recorded here rather than left to be rediscovered, because the
 * suite passing says nothing about either.
 */
TEST(ZoneDb, AnOversizedZoneFileIsNotReadJustToBeRejected) {
  const size_t cap = 4096;

  // The largest single allocation made while refusing a zone file of the
  // given size. Returned rather than asserted so the two readings can be
  // compared with each other, which is the whole test.
  auto peak_refusing = [](size_t file_size) {
    gchrontest::TempDir dir;
    dir.write("Oversized", std::string(file_size, '\0'));

    GCHRON_Limits limits{};
    gchron_limits_default(&limits);
    limits.max_tzif_bytes = cap;

    gchrontest::RecordingAllocator recorder;
    GCHRON_ZoneDb * db = nullptr;
    EXPECT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(),
        recorder.get(), &limits, &db));

    const GCHRON_Zone * zone = nullptr;
    EXPECT_EQ(GCHRON_ERR_LIMIT, gchron_zonedb_zone(db, "Oversized", &zone));

    gchron_zonedb_destroy(db);

    /*
     * One bound beside the invariance, because invariance alone would also
     * hold for a reader that allocated a huge constant whatever the input:
     * nothing varies with the file size, so nothing moves, and the equality
     * below passes. This rules that out and is still not a number anybody
     * chose - it is the claim a caller setting max_tzif_bytes actually has,
     * which is that refusing a file does not cost holding it.
     */
    EXPECT_LT(recorder.largest(), file_size)
        << "refusing a " << file_size << "-byte file allocated "
        << recorder.largest() << " bytes in a single call";

    return recorder.largest();
  };

  const size_t small = peak_refusing(256 * 1024);
  const size_t large = peak_refusing(1024 * 1024);

  // The property, with no threshold in it: refusing a file four times the
  // size must not cost four times the memory, because the cap is what the
  // reader stops at and the cap did not change. A number to compare against
  // would need choosing, and would drift into a test of the reader's
  // buffering; this needs nothing chosen.
  EXPECT_EQ(small, large)
      << "the file was read before it was refused: refusing 256 KiB peaked at "
      << small << " bytes and refusing 1 MiB at " << large
      << ", against a " << cap << "-byte cap that did not move";
}

/*
 * The second of max_tzif_bytes' three reads: the one taken when a name is
 * not a file in the directory but the tzdb's link table says what it stands
 * for.
 *
 * The comment above says this read was decided by no test because a
 * directory database does not build a link table from a fixture. **That was
 * wrong**, and wrong in the direction that keeps a gap open: the link table
 * is built by reading `tzdata.zi` out of the database's own directory, and a
 * TempDir can write one. Nothing exotic was needed - a two-line fixture
 * reaches it.
 *
 * Refusal here is GCHRON_ERR_UNSUPPORTED rather than GCHRON_ERR_LIMIT,
 * because the link arm turns every failure into "not in this database"
 * (zonedb.c). That is defensible and it means the status says nothing at all
 * about memory, which is the whole reason this asserts the peak instead.
 */
TEST(ZoneDb, AnOversizedLinkTargetIsNotReadJustToBeRejected) {
  const size_t cap = 4096;

  auto peak_refusing = [](size_t file_size) {
    gchrontest::TempDir dir;
    dir.write("RealZone", std::string(file_size, '\0'));
    /* `L <target> <link name>` - the abbreviated form `tzdata.zi` uses. */
    dir.write("tzdata.zi", "L RealZone AliasZone\n");

    GCHRON_Limits limits{};
    gchron_limits_default(&limits);
    limits.max_tzif_bytes = cap;

    gchrontest::RecordingAllocator recorder;
    GCHRON_ZoneDb * db = nullptr;
    EXPECT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(),
        recorder.get(), &limits, &db));

    /*
     * There is no file called `AliasZone`, so this only refuses at all if the
     * link table resolved it to `RealZone` and tried that instead. A lookup
     * that never followed the link would refuse too, for the wrong reason -
     * which is what the companion test below pins down.
     */
    const GCHRON_Zone * zone = nullptr;
    EXPECT_NE(GCHRON_OK, gchron_zonedb_zone(db, "AliasZone", &zone));

    gchron_zonedb_destroy(db);

    EXPECT_LT(recorder.largest(), file_size)
        << "refusing a " << file_size << "-byte link target allocated "
        << recorder.largest() << " bytes in a single call";

    return recorder.largest();
  };

  const size_t small = peak_refusing(256 * 1024);
  const size_t large = peak_refusing(1024 * 1024);

  EXPECT_EQ(small, large)
      << "the link target was read before it was refused: refusing 256 KiB "
      << "peaked at " << small << " bytes and refusing 1 MiB at " << large
      << ", against a " << cap << "-byte cap that did not move";
}

/*
 * That the link was followed at all, which the test above assumes and cannot
 * show on its own: an unresolved name and a resolved-then-refused one both
 * come back GCHRON_ERR_UNSUPPORTED.
 *
 * `AliasZone` resolves to `RealZone`, whose contents are far too small to be
 * a TZif image - so a lookup that followed the link gets as far as the parser
 * and fails there, while one that did not follow it never opens a file. The
 * two are told apart by the bytes read, not by the result.
 */
TEST(ZoneDb, ALinkNameIsResolvedThroughTzdataZi) {
  gchrontest::TempDir dir;
  /*
   * Large on purpose. An earlier draft used 64 bytes and was **vacuous**: the
   * database's own structures - eight size_t limits plus pointers - already
   * allocate more than that, so "an allocation at least this big happened"
   * was true whether or not a file was ever opened. It survived a mutant that
   * disabled link resolution outright. The fixture has to dwarf every
   * structural allocation before its size means anything.
   */
  const std::string body(128 * 1024, 'x');
  dir.write("RealZone", body);
  dir.write("tzdata.zi", "L RealZone AliasZone\n");

  gchrontest::RecordingAllocator recorder;
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(),
      recorder.get(), nullptr, &db));

  const size_t before = recorder.largest();
  const GCHRON_Zone * zone = nullptr;
  EXPECT_NE(GCHRON_OK, gchron_zonedb_zone(db, "AliasZone", &zone));
  gchron_zonedb_destroy(db);

  EXPECT_GT(recorder.largest(), before);
  EXPECT_GE(recorder.largest(), body.size())
      << "no allocation as large as the link target's " << body.size()
      << " bytes was made, so `AliasZone` was refused without the link "
      << "table ever sending it to `RealZone` (largest before the lookup was "
      << before << ")";
}

/*
 * A zone identifier is case-sensitive; a filesystem need not be. On Windows
 * `europe/paris` opened `Europe/Paris`, and so did `Europe/Paris.`, because
 * Win32 drops a trailing dot before looking a name up - so a directory-backed
 * database accepted spellings the tzdb does not have, and cached and reported
 * the zone under them. RFC 9557's `AZoneTheDatabaseDoesNotHaveSaysSo` caught
 * it, but only when `$TZDIR` pointed the suite at a directory; this asks the
 * directory reader directly, on every platform.
 */
TEST(ZoneDb, AnIdentifierMatchesOnlyItsExactSpellingWhateverTheFilesystemDoes) {
  // A minimal version-1 TZif image: one type, UTC, no transitions.
  std::string tzif("TZif", 4);
  tzif.append(16, '\0');  // version 1, then the reserved bytes
  const unsigned char counts[24] = {
    0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  // isutcnt, isstdcnt, leapcnt
    0, 0, 0, 0,  0, 0, 0, 1,  0, 0, 0, 4,  // timecnt, typecnt, charcnt
  };
  tzif.append(reinterpret_cast<const char *>(counts), sizeof(counts));
  tzif.append(6, '\0');     // offset 0, not daylight saving, designation 0
  tzif.append("UTC", 4);    // and its terminator

  gchrontest::TempDir dir;
  dir.write("Real", tzif);
  dir.write("tzdata.zi", "L Real Alias\n");

  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(), nullptr,
      nullptr, &db));
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_zone(db, "Real", &zone))
      << "the fixture does not load, so the refusals below would mean nothing";
  EXPECT_STREQ("Real", gchron_zone_id(zone));
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_zone(db, "Alias", &zone))
      << "the fixture's link does not resolve";

  for (const char * wrong : { "real", "REAL", "Real.", "alias" }) {
    zone = nullptr;
    EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, gchron_zonedb_zone(db, wrong, &zone))
        << wrong;
    EXPECT_EQ(nullptr, zone) << wrong;
  }
  gchron_zonedb_destroy(db);
}

/*
 * `tzdata.zi` is read twice by two different functions - read_version() for
 * the `# version` line, and build_links() for the link table - and they used
 * to apply two different hardcoded caps to it, 1 MiB and 4 MiB. Nothing was
 * observable, because every real tzdata.zi is about 110 KiB and both numbers
 * are far above it. A file between them would have loaded its links and then
 * failed to report its version: a database that knows every name the tzdb
 * defines and cannot say which release it is, which no caller could make
 * sense of.
 *
 * The cap is now GCHRON_Limits::max_tzdata_bytes and both reads take it, so
 * the property to hold is not a number but an agreement - at any cap, the
 * two readers make the same decision about the same file.
 *
 * Told apart the way the link tests above are: by the bytes read. A resolved
 * link opens the 128 KiB target, and an unresolved one never opens anything.
 */
TEST(ZoneDb, TheVersionLineAndTheLinkTableAreReadUnderOneCap) {
  const std::string body(128 * 1024, 'x');
  std::string zi = "# version 2026c\nL RealZone AliasZone\n";
  zi += std::string(4096, '#');
  zi += "\n";

  auto probe = [&](size_t cap) {
    gchrontest::TempDir dir;
    dir.write("RealZone", body);
    dir.write("tzdata.zi", zi);

    GCHRON_Limits limits{};
    gchron_limits_default(&limits);
    limits.max_tzdata_bytes = cap;

    gchrontest::RecordingAllocator recorder;
    GCHRON_ZoneDb * db = nullptr;
    EXPECT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(),
        recorder.get(), &limits, &db));

    const bool has_version = (gchron_zonedb_version(db) != nullptr);

    const size_t before = recorder.largest();
    const GCHRON_Zone * zone = nullptr;
    (void)gchron_zonedb_zone(db, "AliasZone", &zone);
    const bool followed_link = recorder.largest() > before
        && recorder.largest() >= body.size();

    gchron_zonedb_destroy(db);
    return std::make_pair(has_version, followed_link);
  };

  /* Below the file: both readers must refuse it. */
  const std::pair<bool, bool> under = probe(64);
  EXPECT_FALSE(under.first)
      << "a cap of 64 bytes refused the link table but still read the "
      << "version line out of the same " << zi.size() << "-byte file";
  EXPECT_FALSE(under.second)
      << "a cap of 64 bytes refused the version line but still built the "
      << "link table out of the same " << zi.size() << "-byte file";

  /* Above it: both must read it. */
  const std::pair<bool, bool> over = probe(zi.size() + 1);
  EXPECT_TRUE(over.first);
  EXPECT_TRUE(over.second);
}

/*
 * A line `tzdata.zi` does not use, next to one it does.
 *
 * build_links() walks the file twice: once to count the link lines so the
 * two parallel arrays can be allocated at the right size, and once to carve
 * them up. The two passes have to agree about what a link line *is*, and a
 * disagreement is not a miscount - the second pass stops at `index < count`,
 * so every line it accepts that the first did not count spends a slot that
 * belonged to a real link, and the real link is dropped off the end.
 *
 * `L` is the abbreviated spelling `zishrink.awk` emits and is all a stock
 * `tzdata.zi` contains. `Link` is the spelling the tzdb's own source files
 * use, and zic accepts, so it is what a hand-assembled or unshrunk file has
 * in it. Neither pass is obliged to support it - but they are obliged to
 * make the same decision about it.
 */
TEST(ZoneDb, ALineOnlyOnePassCallsALinkDoesNotCostARealLinkItsSlot) {
  gchrontest::TempDir dir;
  const std::string body(128 * 1024, 'x');
  dir.write("RealZone", body);
  dir.write("tzdata.zi",
      "Link RealZone LongFormAlias\n"
      "L RealZone AliasZone\n");

  gchrontest::RecordingAllocator recorder;
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(),
      recorder.get(), nullptr, &db));

  const size_t before = recorder.largest();
  const GCHRON_Zone * zone = nullptr;
  EXPECT_NE(GCHRON_OK, gchron_zonedb_zone(db, "AliasZone", &zone));
  gchron_zonedb_destroy(db);

  EXPECT_GE(recorder.largest(), body.size())
      << "`AliasZone` stopped resolving because of a line above it that only "
      << "one of the two passes treats as a link: the counting pass requires "
      << "`L` and then a space, the rewriting pass requires only `L`, so "
      << "`Link ...` took the single slot the count had reserved for "
      << "`L RealZone AliasZone` (largest allocation was " << recorder.largest()
      << ", floor before the lookup " << before << ")";
}

/*
 * A directory that is a directory and holds no zones.
 *
 * Found by tests/fuzz/fuzz_zonedir.cpp on its second execution, which is
 * about as shallow as a finding gets - the input was a single newline. No
 * test had ever built a directory database over a directory with nothing in
 * it to collect, so the identifier array was never allocated and
 * gchron_zonedb_list() handed `qsort` a null base. glibc's `qsort` returns
 * immediately when the count is zero, so nothing misbehaved and nothing ever
 * would; but `qsort`'s first parameter is declared `__nonnull`, which makes
 * the call undefined regardless of the count, and UBSan says so.
 *
 * A caller reaches it by naming a path that exists and holds no zone files -
 * a mistyped configuration value, or a directory whose zones have not been
 * installed yet.
 *
 * This is a regression test for a diagnostic, so it fails only under
 * `make test-asan`. Under a plain `make test` it passes either way, and that
 * is not a reason to leave it out: the sanitiser build is a gate this suite
 * runs, and the next person to break this will break it there.
 */
TEST(ZoneDb, ADirectoryWithNoZonesListsNothingWithoutUndefinedBehaviour) {
  gchrontest::TempDir dir;
  dir.write("not-a-zone.txt", "nothing here is a TZif image\n");

  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(), nullptr,
      nullptr, &db));

  const char * const * ids = nullptr;
  size_t count = 0;
  EXPECT_EQ(GCHRON_OK, gchron_zonedb_list(db, &ids, &count));
  EXPECT_EQ(0u, count);

  // Asking twice takes the cached path, which must also not sort a null base.
  EXPECT_EQ(GCHRON_OK, gchron_zonedb_list(db, &ids, &count));
  EXPECT_EQ(0u, count);

  gchron_zonedb_destroy(db);
}

/*--------------------------------------------------------------------------*
 * Rounding a zoned date-time
 *--------------------------------------------------------------------------*/

namespace {

class ZonedRound : public Zones {
protected:
  GCHRON_ZonedDateTime At(const char * zone_id, int32_t y, int mo, int d,
      int h, int mi, int s) {
    GCHRON_DateTime civil{};
    EXPECT_EQ(GCHRON_OK, gchron_date_create(y, mo, d, &civil.date));
    civil.time.hour = static_cast<uint8_t>(h);
    civil.time.minute = static_cast<uint8_t>(mi);
    civil.time.second = static_cast<uint8_t>(s);
    civil.time.nsec = 0;

    GCHRON_ZonedDateTime z{};
    EXPECT_EQ(GCHRON_OK, gchron_zoned_from_civil(civil, zone(zone_id),
        GCHRON_RESOLVE_COMPATIBLE, &z));
    return z;
  }

  std::string Local(const GCHRON_ZonedDateTime & z) {
    GCHRON_DateTime civil{};
    EXPECT_EQ(GCHRON_OK, gchron_zoned_to_civil(&z, &civil));
    char buf[64];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d",
        civil.date.year, civil.date.month, civil.date.day, civil.time.hour,
        civil.time.minute, civil.time.second);
    return buf;
  }
};

} // namespace

/*
 * The vector the phase-5 note names. 2026-11-01 in America/New_York is the
 * fall-back: the local day runs 25 hours, because 01:00-02:00 happens twice.
 *
 * Every assertion here is about that hour. Rounding the underlying instant
 * instead of the local boundaries puts every one of them an hour out, which
 * is what the arm below the test does on purpose.
 */
TEST_F(ZonedRound, ADayIsTwentyFiveHoursOnTheAmericanFallBack) {
  const GCHRON_ZonedDateTime noon = At("America/New_York", 2026, 11, 1,
      12, 0, 0);
  GCHRON_ZonedDateTime got{};

  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&noon, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-11-01T00:00:00", Local(got))
      << "FLOOR must give the local day's own start";

  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&noon, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_CEIL, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-11-02T00:00:00", Local(got));

  /*
   * The midpoint of this day is local 11:30, not noon, and working out why is
   * the whole point of the function. The day starts at 00:00 EDT = 04:00Z and
   * ends at 00:00 EST = 05:00Z the next day, which is 25 hours; half of that
   * is 16:30Z, and by then the zone is on EST, so it reads 11:30 locally.
   *
   * The transition happens in the morning, so local noon is *thirteen* hours
   * into the day rather than twelve - past the midpoint, not short of it. The
   * first version of this test asserted the opposite, on the assumption that
   * a longer day moves its midpoint later in the local day. Checked against
   * Python's zoneinfo, which gives 2026-11-01 16:30Z for the midpoint of
   * both this day and the spring-forward one below.
   */
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&noon, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-11-02T00:00:00", Local(got))
      << "local noon is 13 hours into a 25-hour day, which is past half";

  const GCHRON_ZonedDateTime before_mid = At("America/New_York", 2026, 11, 1,
      11, 29, 0);
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&before_mid, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-11-01T00:00:00", Local(got))
      << "11:29 is a minute short of this day's midpoint";

  const GCHRON_ZonedDateTime at_mid = At("America/New_York", 2026, 11, 1,
      11, 30, 0);
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&at_mid, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-11-02T00:00:00", Local(got))
      << "11:30 is exactly the midpoint of this 25-hour day, and a tie "
      << "goes up";

  /* An ordinary 24-hour day in the same zone, for contrast. */
  const GCHRON_ZonedDateTime ordinary = At("America/New_York", 2026, 11, 8,
      12, 0, 0);
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&ordinary, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-11-09T00:00:00", Local(got))
      << "on a 24-hour day local noon is exactly half, so the tie goes up";
}

/*
 * The spring-forward day is 23 hours: 00:00 EST = 05:00Z to 00:00 EDT =
 * 04:00Z the next day. Half of that is again 16:30Z, which on EDT reads
 * 12:30 - so the shorter day's midpoint is *later* on the local clock than
 * the longer day's, which is the opposite of what the shape suggests and is
 * why both are written out rather than reasoned about.
 */
TEST_F(ZonedRound, ADayIsTwentyThreeHoursOnTheAmericanSpringForward) {
  GCHRON_ZonedDateTime got{};

  const GCHRON_ZonedDateTime before = At("America/New_York", 2026, 3, 8,
      12, 29, 0);
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&before, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-03-08T00:00:00", Local(got));

  const GCHRON_ZonedDateTime after = At("America/New_York", 2026, 3, 8,
      12, 31, 0);
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&after, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-03-09T00:00:00", Local(got))
      << "12:30 is the midpoint of this 23-hour day, so 12:31 is past it";

  /* Noon is short of the midpoint here, where on the fall-back day it is
   * past it. Same local reading, same zone, opposite answers. */
  const GCHRON_ZonedDateTime noon = At("America/New_York", 2026, 3, 8,
      12, 0, 0);
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&noon, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-03-08T00:00:00", Local(got));
}

/*
 * The first instant of a day is not always midnight. America/Sao_Paulo on
 * 2018-11-04 went from 23:59:59 to 01:00:00, so there is no 00:00 to land on
 * and a resolve policy has to say what happens - which is the same reason
 * gchron_zoned_start_of_day() exists.
 */
TEST_F(ZonedRound, AMidnightThatDoesNotExistNeedsAResolvePolicy) {
  const GCHRON_ZonedDateTime midday = At("America/Sao_Paulo", 2018, 11, 4,
      12, 0, 0);
  GCHRON_ZonedDateTime got{};

  EXPECT_EQ(GCHRON_ERR_GAP, gchron_zoned_round(&midday, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_REJECT, &got))
      << "the zero value refuses rather than guessing which midnight";

  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&midday, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_LATER, &got));
  EXPECT_EQ("2018-11-04T01:00:00", Local(got))
      << "the first instant of that day is after the gap, not before it";

  /* Which is the same answer gchron_zoned_start_of_day() gives. */
  GCHRON_ZonedDateTime start{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_start_of_day(&midday, &start));
  EXPECT_EQ(Local(start), Local(got));
}

TEST_F(ZonedRound, SubDayUnitsRoundOnTheLocalClock) {
  const GCHRON_ZonedDateTime in = At("Asia/Kathmandu", 2026, 9, 23, 14, 37,
      29);
  GCHRON_ZonedDateTime got{};

  /*
   * Kathmandu is +05:45, so its local hour and minute boundaries are not the
   * same instants as UTC's. Rounding to the hour has to land on a local hour.
   */
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_HOUR, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-09-23T14:00:00", Local(got));

  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_MINUTE, 15,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-09-23T14:30:00", Local(got));
}

TEST_F(ZonedRound, CalendarUnitsLandOnLocalCalendarBoundaries) {
  const GCHRON_ZonedDateTime in = At("Europe/Paris", 2026, 9, 23, 14, 0, 0);
  GCHRON_ZonedDateTime got{};

  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_MONTH, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-09-01T00:00:00", Local(got));

  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_YEAR, 1,
      GCHRON_ROUND_CEIL, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2027-01-01T00:00:00", Local(got));

  /* 2026-09-23 is a Wednesday; the week floors to Monday the 21st. */
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_WEEK, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ("2026-09-21T00:00:00", Local(got));
}

TEST_F(ZonedRound, IsIdempotentAcrossATransition) {
  const char * ids[] = { "America/New_York", "Europe/Paris",
      "Australia/Lord_Howe" };
  const GCHRON_Unit units[] = { GCHRON_UNIT_MINUTE, GCHRON_UNIT_HOUR,
      GCHRON_UNIT_DAY, GCHRON_UNIT_MONTH };
  const GCHRON_Rounding modes[] = { GCHRON_ROUND_FLOOR, GCHRON_ROUND_CEIL,
      GCHRON_ROUND_HALF_EXPAND, GCHRON_ROUND_HALF_EVEN };

  for (const char * id : ids) {
    for (int hour = 0; hour < 24; ++hour) {
      /* Across both 2026 transitions in the northern zones. */
      for (const auto & day : {std::make_pair(3, 8), std::make_pair(11, 1)}) {
        GCHRON_DateTime civil{};
        ASSERT_EQ(GCHRON_OK, gchron_date_create(2026, day.first, day.second,
            &civil.date));
        civil.time.hour = static_cast<uint8_t>(hour);
        civil.time.minute = 30;
        civil.time.second = 0;
        civil.time.nsec = 0;

        GCHRON_ZonedDateTime z{};
        if (gchron_zoned_from_civil(civil, zone(id),
            GCHRON_RESOLVE_COMPATIBLE, &z) != GCHRON_OK) {
          continue;
        }
        for (GCHRON_Unit unit : units) {
          for (GCHRON_Rounding mode : modes) {
            GCHRON_ZonedDateTime once{};
            GCHRON_ZonedDateTime twice{};
            if (gchron_zoned_round(&z, unit, 1, mode,
                GCHRON_RESOLVE_COMPATIBLE, &once) != GCHRON_OK) {
              continue;
            }
            ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&once, unit, 1, mode,
                GCHRON_RESOLVE_COMPATIBLE, &twice));
            EXPECT_EQ(0, gchron_instant_compare(&once.instant,
                &twice.instant))
                << id << " " << gchron_unit_string(unit) << " mode " << mode
                << " at " << Local(z) << ": " << Local(once) << " then "
                << Local(twice);
          }
        }
      }
    }
  }
}

// 2024-11-03 in New York: 01:30:30 happens at 05:30:30Z and again an hour
// later. Each pass rounds within itself.
TEST_F(ZonedRound, TheRepeatedHourRoundsOnTheSideTheValueIsOn) {
  const int64_t first = 1730611830;
  for (int pass = 0; pass < 2; ++pass) {
    GCHRON_Instant at = {first + 3600 * pass, 0};
    GCHRON_ZonedDateTime in{};
    ASSERT_EQ(GCHRON_OK,
        gchron_zoned_from_instant(at, zone("America/New_York"), &in));
    for (int resolve = GCHRON_RESOLVE_REJECT;
         resolve <= GCHRON_RESOLVE_COMPATIBLE; ++resolve) {
      GCHRON_ZonedDateTime got{};
      ASSERT_EQ(GCHRON_OK,
          gchron_zoned_round(&in, GCHRON_UNIT_SECOND, 1,
              GCHRON_ROUND_HALF_EXPAND,
              static_cast<GCHRON_Resolve>(resolve), &got))
          << pass << " " << resolve;
      EXPECT_EQ(at.sec, got.instant.sec) << pass << " " << resolve;
      ASSERT_EQ(GCHRON_OK,
          gchron_zoned_round(&in, GCHRON_UNIT_MINUTE, 1,
              GCHRON_ROUND_HALF_EXPAND,
              static_cast<GCHRON_Resolve>(resolve), &got))
          << pass << " " << resolve;
      EXPECT_EQ(at.sec + 30, got.instant.sec) << pass << " " << resolve;
    }
  }
}

TEST_F(ZonedRound, RejectsNullAndInvalidInput) {
  const GCHRON_ZonedDateTime in = At("Europe/Paris", 2026, 9, 23, 0, 0, 0);
  GCHRON_ZonedDateTime got{};

  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zoned_round(nullptr, GCHRON_UNIT_DAY,
      1, GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zoned_round(&in, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zoned_round(&in,
      GCHRON_UNIT_UNSPECIFIED, 1, GCHRON_ROUND_FLOOR,
      GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zoned_round(&in, GCHRON_UNIT_MINUTE, 7,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
}

// Rules no zone uses, which a TZ string can still spell: a change placed in the
// year before the one it belongs to, and offsets of a day.
TEST(PosixGap, ASkippedReadingResolvesNearItself) {
  struct Case { const char * rule; int year, month, day, hour; };
  const Case cases[] = {
    {"AAA0BBB,M1.1.0/-167,M6.1.0", 2023, 1, 1, 0},
    {"AAA0BBB,J1/-24,J180", 2023, 1, 1, 0},
    {"AAA-24BBB,M3.2.0,M11.1.0", 2023, 3, 12, 2},
    // Daylight time for one hour at New Year, between the two probes.
    {"gAAA2BBB,M1.1.0/-167,0", 1970, 1, 1, 0},
  };
  for (const Case & c : cases) {
    GCHRON_ZoneDb * db = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db));
    const GCHRON_Zone * z = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_posix(db, c.rule, &z)) << c.rule;
    const GCHRON_DateTime civil =
        gchrontest::datetime(c.year, c.month, c.day, c.hour, 0, 0);
    GCHRON_Instant naive{};
    ASSERT_EQ(GCHRON_OK, gchron_instant_from_utc(&civil, &naive));

    GCHRON_CivilOffsets options{};
    ASSERT_EQ(GCHRON_OK,
        gchron_zone_offsets_for_civil(z, civil, &options));
    ASSERT_EQ(0, options.count) << c.rule;
    EXPECT_EQ(3600, options.gap_seconds) << c.rule;
    EXPECT_LT(std::llabs(options.transition.sec - naive.sec), 2 * 86400)
        << c.rule;

    GCHRON_ZonedDateTime got{};
    ASSERT_EQ(GCHRON_OK, gchron_zoned_from_civil(civil, z,
        GCHRON_RESOLVE_COMPATIBLE, &got)) << c.rule;
    EXPECT_LT(std::llabs(got.instant.sec - naive.sec), 2 * 86400) << c.rule;
    gchron_zonedb_destroy(db);
  }
}

TEST(PosixGap, AYearRoundsOverASkippedNewYear) {
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db));
  const GCHRON_Zone * z = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_posix(db, "gAAA2BBB,M1.1.0/-167,0", &z));
  const GCHRON_Instant at = {17462787, 0};
  GCHRON_ZonedDateTime in{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_from_instant(at, z, &in));
  GCHRON_ZonedDateTime got{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_YEAR, 1,
      GCHRON_ROUND_TRUNCATE, GCHRON_RESOLVE_LATER, &got));
  EXPECT_EQ(7200, got.instant.sec);
  gchron_zonedb_destroy(db);
}

// `EST0EDT,0,0/0` is on daylight time for all but two hours at each new year,
// so a probe a day away can see only one of the offsets a reading has.
TEST(PosixGap, AReadingsOwnOffsetIsAmongItsCandidates) {
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db));
  const GCHRON_Zone * z = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_posix(db, "EST0EDT,0,0/0", &z));
  for (int64_t at = -3 * 86400; at <= 3 * 86400; at += 900) {
    const GCHRON_Instant instant = {at, 0};
    GCHRON_ZonedDateTime in{};
    ASSERT_EQ(GCHRON_OK, gchron_zoned_from_instant(instant, z, &in));
    GCHRON_DateTime civil{};
    ASSERT_EQ(GCHRON_OK, gchron_zoned_to_civil(&in, &civil));
    GCHRON_CivilOffsets options{};
    ASSERT_EQ(GCHRON_OK,
        gchron_zone_offsets_for_civil(z, civil, &options));
    bool found = false;
    for (int i = 0; i < options.count; ++i) {
      found = found || options.instants[i].sec == at;
    }
    EXPECT_TRUE(found) << at;
    GCHRON_ZonedDateTime got{};
    EXPECT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_NANOSECOND, 1,
        GCHRON_ROUND_REJECT, GCHRON_RESOLVE_REJECT, &got)) << at;
  }
  gchron_zonedb_destroy(db);
}

// A gap that starts before midnight and ends after it. Midnight pushed forward
// by the whole gap would be later than 00:35, which is in that day.
TEST(PosixGap, ADayStartsWhereAGapAcrossMidnightEnds) {
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db));
  const GCHRON_Zone * z = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_posix(db, "EST5EDT,M3.2.0/23:30,M11.1.0", &z));
  GCHRON_ZonedDateTime in{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_from_civil(
      gchrontest::datetime(2026, 3, 9, 0, 35, 0), z, GCHRON_RESOLVE_REJECT,
      &in));
  GCHRON_ZonedDateTime got{};
  ASSERT_EQ(GCHRON_OK, gchron_zoned_round(&in, GCHRON_UNIT_DAY, 1,
      GCHRON_ROUND_FLOOR, GCHRON_RESOLVE_COMPATIBLE, &got));
  EXPECT_EQ(in.instant.sec - 5 * 60, got.instant.sec);
  gchron_zonedb_destroy(db);
}

// Between two listed changes the offset holds, including for rules that change
// at a new year, which is not one of the two dates they name.
TEST(PosixGap, EveryChangeOfOffsetIsListed) {
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db));
  const char * rules[] = {"gAAA2BBB,M1.1.0/-167,0", "EST0EDT,0,0/0",
      "EST5EDT,M1.1.0/-167,M12.5.0/167", "EST5EDT,J365/167,J1/-167",
      "EST5EDT,0/0,J365/25", "EST5EDT,J60,59", "EST5EDT,M3.2.0,M11.1.0",
      "AEST-10AEDT,M10.1.0,M4.1.0/3"};
  const int64_t from = 1'700'000'000;
  const int64_t until = from + 9LL * 366 * 86400;
  for (const char * text : rules) {
    const GCHRON_Zone * z = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_posix(db, text, &z)) << text;
    int64_t at = from;
    int64_t listed = 0;
    bool any = false;
    GCHRON_Transition change{};
    for (int64_t t = from; t < until; t += 1800) {
      GCHRON_ZoneInfo here{};
      GCHRON_ZoneInfo there{};
      ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(z, {t, 0}, &here));
      ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(z, {t + 1800, 0}, &there));
      if (here.offset_sec == there.offset_sec) {
        continue;
      }
      ASSERT_EQ(GCHRON_OK,
          gchron_zone_next_transition(z, {at, 0}, &change)) << text << t;
      // A listed change of name alone is not one of offset.
      while (change.before.offset_sec == change.after.offset_sec) {
        ASSERT_EQ(GCHRON_OK,
            gchron_zone_next_transition(z, change.at, &change)) << text;
      }
      ASSERT_GT(change.at.sec, t) << text;
      ASSERT_LE(change.at.sec, t + 1800) << text;
      at = change.at.sec;
      if (any) {
        GCHRON_Transition back{};
        ASSERT_EQ(GCHRON_OK,
            gchron_zone_prev_transition(z, {at - 1, 0}, &back)) << text;
        ASSERT_GE(back.at.sec, listed) << text << t;
      }
      listed = at;
      any = true;
    }
    if (any) {
      ASSERT_EQ(GCHRON_OK,
          gchron_zone_next_transition(z, {at, 0}, &change)) << text;
      EXPECT_GE(change.at.sec, until) << text;
    }
  }
  gchron_zonedb_destroy(db);
}
