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
 * Taking a newer zone-database release without rebuilding, and saving which
 * zone was meant so that the newer release governs what is restored.
 */

#include "../test_helpers.h"

#include <ghoti.io/chron/chron.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

/* Where the TZif images the releases are built from come from. */
#ifdef GCHRON_TEST_ZONEINFO
const char * const kZoneinfo = GCHRON_TEST_ZONEINFO;
#else
const char * const kZoneinfo = "/usr/share/zoneinfo";
#endif

/* 2026-06-15T12:00:00Z. */
constexpr int64_t kProbe = 1781524800;

std::string image(const char * name) {
  std::string path = std::string(kZoneinfo) + "/" + name;
  std::string bytes;
  std::FILE * f = std::fopen(path.c_str(), "rb");
  EXPECT_NE(nullptr, f) << path;
  if (f != nullptr) {
    char chunk[4096];
    size_t got;
    while ((got = std::fread(chunk, 1, sizeof(chunk), f)) > 0) {
      bytes.append(chunk, got);
    }
    std::fclose(f);
  }
  return bytes;
}

GCHRON_ZoneInfo info_of(const GCHRON_Zone * zone) {
  GCHRON_Instant at{};
  GCHRON_ZoneInfo info{};
  EXPECT_EQ(GCHRON_OK, gchron_instant_create(kProbe, 0, &at));
  EXPECT_EQ(GCHRON_OK, gchron_zone_offset_at(zone, at, &info));
  return info;
}

struct Db {
  GCHRON_ZoneDb * db = nullptr;
  Db() = default;
  Db(const Db &) = delete;
  Db & operator=(const Db &) = delete;
  ~Db() { gchron_zonedb_destroy(db); }
};

/*
 * A release is a directory: a version, and a file per zone. One says `Japan`
 * is at +09:00 and a later one that it is at +10:00.
 */
void release(gchrontest::TempDir & dir, const char * version,
    const char * japan) {
  dir.write("+VERSION", std::string(version) + "\n");
  dir.write("Japan", image(japan));
}

void open(Db & out, const gchrontest::TempDir & dir) {
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_directory(dir.path().c_str(), nullptr,
      nullptr, &out.db));
}

TEST(ZoneDbRelease, ASecondReleaseIsSeenAsAChangedOffset) {
  gchrontest::TempDir first_dir;
  gchrontest::TempDir second_dir;
  release(first_dir, "2098a", "Etc/GMT-9");
  release(second_dir, "2099b", "Etc/GMT-10");

  Db first;
  open(first, first_dir);
  EXPECT_STREQ("2098a", gchron_zonedb_version(first.db));
  const GCHRON_Zone * before = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_zone(first.db, "Japan", &before));
  EXPECT_EQ(9 * 3600, info_of(before).offset_sec);
  ASSERT_STREQ("Japan", gchron_zone_restore_id(before));
  const std::string saved = gchron_zone_restore_id(before);

  Db second;
  open(second, second_dir);
  EXPECT_STREQ("2099b", gchron_zonedb_version(second.db));
  const GCHRON_Zone * after = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_restore(second.db, saved.c_str(), &after));
  EXPECT_EQ(10 * 3600, info_of(after).offset_sec);
  EXPECT_STREQ(saved.c_str(), gchron_zone_restore_id(after));

  // The first database is still the first release.
  EXPECT_EQ(9 * 3600, info_of(before).offset_sec);
  EXPECT_STREQ("2098a", gchron_zonedb_version(first.db));
}

TEST(ZoneDbRelease, ANewDatabaseSeesAReleaseInstalledInPlace) {
  gchrontest::TempDir dir;
  release(dir, "2098a", "Etc/GMT-9");
  Db first;
  open(first, dir);
  const GCHRON_Zone * before = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_zone(first.db, "Japan", &before));

  release(dir, "2099b", "Etc/GMT-10");
  Db second;
  open(second, dir);
  EXPECT_STREQ("2099b", gchron_zonedb_version(second.db));
  const GCHRON_Zone * after = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_zone(second.db, "Japan", &after));
  EXPECT_EQ(10 * 3600, info_of(after).offset_sec);
  // A zone already loaded keeps the rules it was loaded with.
  EXPECT_EQ(9 * 3600, info_of(before).offset_sec);
}

TEST(ZoneDbRelease, AReleaseShippedAsADirectoryReplacesTheEmbeddedOne) {
  Db embedded;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_embedded(nullptr, nullptr, &embedded.db));
  ASSERT_NE(nullptr, gchron_zonedb_version(embedded.db));
  const GCHRON_Zone * built_in = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(embedded.db, "Japan", &built_in));
  EXPECT_EQ(9 * 3600, info_of(built_in).offset_sec);

  gchrontest::TempDir dir;
  release(dir, "2099b", "Etc/GMT-10");
  Db shipped;
  open(shipped, dir);
  EXPECT_STREQ("2099b", gchron_zonedb_version(shipped.db));
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_restore(shipped.db,
      gchron_zone_restore_id(built_in), &zone));
  EXPECT_EQ(10 * 3600, info_of(zone).offset_sec);
}

TEST(ZoneDbRelease, ANameTheOtherReleaseLacksIsRefused) {
  gchrontest::TempDir dir;
  dir.write("+VERSION", "2099b\n");
  Db db;
  open(db, dir);
  const GCHRON_Zone * zone = nullptr;
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
      gchron_zonedb_restore(db.db, "Japan", &zone));
  EXPECT_EQ(nullptr, zone);
}

/*
 * The forms that need no zone data, carried from one database to another. The
 * second is over an empty directory, to show that they need none.
 */
TEST(ZoneDbRelease, OffsetsRestoreWithNoZoneData) {
  Db from;
  ASSERT_EQ(GCHRON_OK, gchrontest::open_zonedb(&from.db));
  gchrontest::TempDir empty;
  Db to;
  open(to, empty);

  const struct {
    int32_t offset;
    const char * id;
  } offsets[] = {
    { 0, "+00:00" },
    { 19800, "+05:30" },
    { -28800, "-08:00" },
    { 1172, "+00:19:32" },
    { -1, "-00:00:01" },
    { 86399, "+23:59:59" },
    { -86399, "-23:59:59" },
  };
  for (const auto & row : offsets) {
    const GCHRON_Zone * zone = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_fixed(from.db, row.offset, &zone));
    EXPECT_EQ(nullptr, gchron_zone_id(zone));
    ASSERT_STREQ(row.id, gchron_zone_restore_id(zone));
    const GCHRON_Zone * restored = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_restore(to.db, row.id, &restored))
        << row.id;
    EXPECT_EQ(row.offset, info_of(restored).offset_sec) << row.id;
    EXPECT_TRUE(gchron_zone_is_fixed(restored)) << row.id;
  }

  const GCHRON_Zone * utc = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_utc(from.db, &utc));
  EXPECT_STREQ("+00:00", gchron_zone_restore_id(utc));
}

/* A rule keeps the abbreviations it named, with and without a changeover. */
TEST(ZoneDbRelease, RulesRestoreWithNoZoneData) {
  Db from;
  ASSERT_EQ(GCHRON_OK, gchrontest::open_zonedb(&from.db));
  gchrontest::TempDir empty;
  Db to;
  open(to, empty);

  const struct {
    const char * rule;
    int32_t offset;
    const char * abbreviation;
  } rules[] = {
    { "CET-1CEST,M3.5.0,M10.5.0/3", 7200, "CEST" },
    { "MST7", -25200, "MST" },
    { "<+0330>-3:30", 12600, "+0330" },
  };
  for (const auto & row : rules) {
    const GCHRON_Zone * zone = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_posix(from.db, row.rule, &zone));
    const std::string expected = std::string("TZ=") + row.rule;
    ASSERT_STREQ(expected.c_str(), gchron_zone_restore_id(zone));
    const GCHRON_Zone * restored = nullptr;
    ASSERT_EQ(GCHRON_OK,
        gchron_zonedb_restore(to.db, expected.c_str(), &restored));
    EXPECT_EQ(row.offset, info_of(restored).offset_sec) << row.rule;
    EXPECT_STREQ(row.abbreviation, info_of(restored).abbreviation)
        << row.rule;
  }
}

/*
 * A memory database has one zone and one way to it, so a label a lookup would
 * refuse is refused at the door rather than filed where nothing can ask for it.
 */
TEST(ZoneDbRelease, AMemoryZoneIsNamedSoThatItCanBeRestored) {
  EXPECT_EQ(nullptr, gchron_zone_restore_id(nullptr));

  const std::string tzif = image("Etc/GMT-9");
  for (const char * label : { static_cast<const char *>(nullptr), "",
           "not a zone name", "+09:00", "TZ=JST-9" }) {
    GCHRON_ZoneDb * db = nullptr;
    EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_memory(tzif.data(),
        tzif.size(), label, nullptr, nullptr, &db))
        << (label == nullptr ? "NULL" : label);
    EXPECT_EQ(nullptr, db);
    gchron_zonedb_destroy(db);
  }

  Db named;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_memory(tzif.data(), tzif.size(),
      "Asia/Elsewhere", nullptr, nullptr, &named.db));
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_restore(named.db, "Asia/Elsewhere", &zone));
  EXPECT_STREQ("Asia/Elsewhere", gchron_zone_restore_id(zone));
}

TEST(ZoneDbRelease, TextThatIsNoneOfTheFormsIsRefused) {
  Db db;
  ASSERT_EQ(GCHRON_OK, gchrontest::open_zonedb(&db.db));
  const GCHRON_Zone * zone = nullptr;

  for (const char * text : { "+24:00", "+05:60", "+05:30:60", "-00:00",
           "+05:30:00", "+5:30", "+05:3a", "../x", "/UTC" }) {
    EXPECT_EQ(GCHRON_ERR_INVALID,
        gchron_zonedb_restore(db.db, text, &zone)) << "'" << text << "'";
    EXPECT_EQ(nullptr, zone) << text;
  }
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_restore(db.db, "", &zone));
  // With no `:` it could be a zone's name, so it is looked up and not found.
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
      gchron_zonedb_restore(db.db, "+05-30", &zone));
  EXPECT_EQ(GCHRON_ERR_FORMAT,
      gchron_zonedb_restore(db.db, "TZ=nonsense", &zone));
  EXPECT_EQ(GCHRON_ERR_FORMAT, gchron_zonedb_restore(db.db, "TZ=", &zone));
  EXPECT_EQ(nullptr, zone);

  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_zonedb_restore(nullptr, "+00:00", &zone));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_zonedb_restore(db.db, nullptr, &zone));
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_zonedb_restore(db.db, "+00:00", nullptr));
}

/*
 * Each allocation on the way to a zone, refused: with every one after it, and
 * alone, which is what reaches a result nobody checked.
 */
TEST(ZoneDbRelease, ARefusedAllocationLeavesNoZone) {
  for (bool once : { false, true }) {
    for (const char * text :
        { "+05:30", "TZ=MST7", "TZ=EST5EDT,M3.2.0,M11.1.0" }) {
      bool finished = false;
      for (int grants = 0; grants < 64 && !finished; ++grants) {
        gchrontest::FailingAllocator failing(grants, once);
        Db db;
        if (gchron_zonedb_directory("unused", failing.get(), nullptr, &db.db)
            != GCHRON_OK) {
          continue;
        }
        const GCHRON_Zone * zone = nullptr;
        const GCHRON_Result result = gchron_zonedb_restore(db.db, text, &zone);
        finished = !failing.refused();
        if (result == GCHRON_OK) {
          EXPECT_STREQ(text, gchron_zone_restore_id(zone)) << grants;
        }
        else {
          EXPECT_EQ(GCHRON_ERR_OOM, result) << text << " " << grants;
          EXPECT_EQ(nullptr, zone) << text << " " << grants;
        }
      }
      EXPECT_TRUE(finished) << text;
    }
  }
}

/*
 * A listing or a link that failed for want of memory has to be right the next
 * time it is asked for. The link table used to be marked as read before it was,
 * and a listing kept the names it had collected and collected them again.
 */
TEST(ZoneDbMemory, AFailedListingOrLinkIsRightWhenAskedAgain) {
  gchrontest::TempDir dir;
  // A listing looks only at the magic number.
  dir.write("Alpha", "TZif");
  dir.write("Beta", "TZif");
  dir.write("tzdata.zi", "# version 2026a\nL Alpha Gamma\nL Beta Delta\n");
  const std::vector<std::string> expected = { "Alpha", "Beta", "Delta",
    "Gamma" };
  bool finished = false;
  size_t refused = 0;
  for (int grants = 0; !finished; ++grants) {
    ASSERT_LT(grants, 200);
    gchrontest::FailingAllocator failing(grants, true);
    GCHRON_ZoneDb * db = nullptr;
    if (gchron_zonedb_directory(dir.path().c_str(), failing.get(), nullptr,
            &db) != GCHRON_OK) {
      continue;
    }
    const bool opened_whole = !failing.refused();
    const char * const * ids = nullptr;
    size_t count = 0;
    const GCHRON_Result first = gchron_zonedb_list(db, &ids, &count);
    if (first != GCHRON_OK) {
      ++refused;
      EXPECT_EQ(GCHRON_ERR_OOM, first) << grants;
      EXPECT_EQ(GCHRON_OK, gchron_zonedb_list(db, &ids, &count)) << grants;
    }
    EXPECT_EQ(expected, std::vector<std::string>(ids, ids + count)) << grants;
    finished = opened_whole && !failing.refused();
    gchron_zonedb_destroy(db);
  }
  EXPECT_GT(refused, 8u);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
