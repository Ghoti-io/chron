/**
 * @file
 *
 * The zone a Windows machine is set to.
 *
 * What Windows is asked is in local.c and needs Windows. What its answers mean
 * is a function of plain data, and is tested here on every platform against the
 * embedded database, which is the one a Windows machine uses.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

#include <ghoti.io/chron/chron.h>

#include "../../src/zone/zone_internal.h"
#include "../test_helpers.h"

namespace {

constexpr int64_t kNow = 1789918200; // 2026-09-20T15:30:00Z

GCHRON_WindowsSettings settings(const std::u16string & name,
    const std::u16string & territory = u"", int32_t standard_bias_min = 0,
    bool daylight_disabled = false) {
  GCHRON_WindowsSettings s{};
  name.copy(reinterpret_cast<char16_t *>(s.key_name),
      GCHRON_WINDOWS_NAME_UNITS);
  territory.copy(reinterpret_cast<char16_t *>(s.territory),
      GCHRON_WINDOWS_TERRITORY_UNITS);
  s.standard_bias_min = standard_bias_min;
  s.daylight_disabled = daylight_disabled;
  s.now.sec = kNow;
  return s;
}

class WindowsLocal : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db_));
  }
  void TearDown() override { gchron_zonedb_destroy(db_); }

  // The identifier the settings give, or what went wrong.
  std::string id(const GCHRON_WindowsSettings & s) {
    zone_ = nullptr;
    error_ = {};
    result_ = gchron_windows_local_zone(db_, &s, &zone_, &error_);
    if (result_ != GCHRON_OK) {
      EXPECT_EQ(result_, error_.code);
      EXPECT_EQ(nullptr, zone_) << "touched on failure";
      return gchron_diag_string(error_.diag);
    }
    const char * text = gchron_zone_id(zone_);
    return text == nullptr ? "(no identifier)" : text;
  }

  int32_t offset_at(int64_t sec) {
    GCHRON_ZoneInfo info{};
    EXPECT_EQ(GCHRON_OK, gchron_zone_offset_at(zone_, {sec, 0}, &info));
    return info.offset_sec;
  }

  GCHRON_ZoneDb * db_ = nullptr;
  const GCHRON_Zone * zone_ = nullptr;
  GCHRON_Result result_ = GCHRON_OK;
  GCHRON_Error error_{};
};

TEST_F(WindowsLocal, ANameIsTheZoneItsTerritoryHas) {
  EXPECT_EQ("America/Los_Angeles", id(settings(u"Pacific Standard Time")));
  EXPECT_EQ("America/Los_Angeles",
      id(settings(u"Pacific Standard Time", u"US")));
  EXPECT_EQ("America/Vancouver",
      id(settings(u"Pacific Standard Time", u"CA")));
  // CLDR lists several for Canada, and the first is the one to use.
  EXPECT_EQ("America/Toronto", id(settings(u"Eastern Standard Time", u"CA")));
  EXPECT_EQ("Europe/Paris", id(settings(u"Romance Standard Time", u"FR")));
  EXPECT_EQ("Europe/Madrid", id(settings(u"Romance Standard Time", u"ES")));
  EXPECT_EQ("Etc/UTC", id(settings(u"UTC", u"GB")));
}

TEST_F(WindowsLocal, ATerritoryTheNameHasNoRowForGivesTheDefault) {
  const std::u16string unterminated(GCHRON_WINDOWS_TERRITORY_UNITS, u'C');
  for (const std::u16string & territory :
      {std::u16string(u"JP"), std::u16string(u"419"), std::u16string(u"ca"),
          std::u16string(u"C"), std::u16string(u"\u0421\u0410"),
          std::u16string(1, char16_t(0xD800)), unterminated}) {
    EXPECT_EQ("America/New_York",
        id(settings(u"Eastern Standard Time", territory)));
  }
}

TEST_F(WindowsLocal, ANameTheMappingDoesNotHaveIsItsOwnError) {
  const std::string unknown =
      gchron_diag_string(GCHRON_DIAG_LOCAL_ZONE_UNKNOWN);
  const std::u16string unterminated(GCHRON_WINDOWS_NAME_UNITS, u'A');
  for (const std::u16string & name :
      {std::u16string(u"No Such Standard Time"),
          std::u16string(u"pacific standard time"),
          std::u16string(u"Pacific Standard Time "),
          // A display name, which is in the user's language.
          std::u16string(u"Heure d\u2019\u00e9t\u00e9 du Pacifique"),
          // Each unit's low byte alone would spell a name that is there.
          std::u16string(u"\u0155\u0154\u0143"),
          std::u16string(1, char16_t(0xDC00)), unterminated}) {
    for (bool disabled : {false, true}) {
      EXPECT_EQ(unknown, id(settings(name, u"US", 0, disabled)));
      EXPECT_EQ(GCHRON_ERR_RANGE, result_);
    }
  }
}

TEST_F(WindowsLocal, NoNameAtAllIsAnotherError) {
  EXPECT_EQ(gchron_diag_string(GCHRON_DIAG_LOCAL_ZONE_ABSENT),
      id(settings(u"", u"US", 480)));
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, result_);
}

TEST_F(WindowsLocal, AZoneTheDatabaseLacksIsAThirdError) {
  gchrontest::TempDir empty;
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_directory(empty.path().c_str(), nullptr, nullptr, &db));
  const GCHRON_WindowsSettings s = settings(u"Pacific Standard Time");
  const GCHRON_Zone * zone = nullptr;
  GCHRON_Error err{};
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
      gchron_windows_local_zone(db, &s, &zone, &err));
  EXPECT_EQ(GCHRON_DIAG_ZONE_NOT_FOUND, err.diag);
  gchron_zonedb_destroy(db);
}

TEST_F(WindowsLocal, DaylightTimeTurnedOffIsStandardTimeAllYear) {
  const int64_t january = 1768478400;
  const int64_t july = 1784116800;
  struct {
    const char16_t * name;
    int32_t bias;
    const char * id;
  } const rows[] = {
      {u"Eastern Standard Time", 300, "Etc/GMT+5"},
      {u"GMT Standard Time", 0, "Etc/GMT"},
      {u"W. Europe Standard Time", -60, "Etc/GMT-1"},
      {u"New Zealand Standard Time", -720, "Etc/GMT-12"},
      // The tzdb has no zone for an offset with minutes in it.
      {u"Newfoundland Standard Time", 210, "(no identifier)"},
      {u"Cen. Australia Standard Time", -570, "(no identifier)"},
  };
  for (const auto & row : rows) {
    EXPECT_EQ(row.id, id(settings(row.name, u"", row.bias, true)));
    EXPECT_EQ(-row.bias * 60, offset_at(january)) << row.id;
    EXPECT_EQ(-row.bias * 60, offset_at(july)) << row.id;
    // The flag is what does it.
    id(settings(row.name, u"", row.bias, false));
    EXPECT_NE(offset_at(january), offset_at(july)) << row.id;
  }
}

TEST_F(WindowsLocal, AZoneWithNoDaylightTimeKeepsItsNameWhenItIsTurnedOff) {
  EXPECT_EQ("America/Phoenix",
      id(settings(u"US Mountain Standard Time", u"US", 420, true)));
  EXPECT_EQ("Asia/Calcutta",
      id(settings(u"India Standard Time", u"IN", -330, true)));
  EXPECT_EQ("Etc/UTC", id(settings(u"UTC", u"US", 0, true)));
  // Unless Windows and the tzdb do not agree on where it is.
  EXPECT_EQ("Etc/GMT+8",
      id(settings(u"US Mountain Standard Time", u"US", 480, true)));
}

TEST_F(WindowsLocal, AnOffsetNoZoneCanHaveIsRefused) {
  for (int32_t bias : {1440, -1440, INT32_MAX, INT32_MIN}) {
    EXPECT_EQ(gchron_diag_string(GCHRON_DIAG_LOCAL_ZONE_UNREADABLE),
        id(settings(u"Eastern Standard Time", u"US", bias, true)));
    EXPECT_EQ(GCHRON_ERR_IO, result_);
  }
}

TEST_F(WindowsLocal, AFailedAllocationIsReported) {
  for (const GCHRON_WindowsSettings & s :
      {settings(u"Eastern Standard Time", u"CA"),
          settings(u"Eastern Standard Time", u"CA", 300, true),
          settings(u"Newfoundland Standard Time", u"CA", 210, true)}) {
    const std::string expected = id(s);
    bool finished = false;
    size_t refused = 0;
    for (int grants = 0; !finished; ++grants) {
      ASSERT_LT(grants, 1000);
      gchrontest::FailingAllocator failing(grants, true);
      GCHRON_ZoneDb * db = nullptr;
      if (gchron_zonedb_embedded(failing.get(), nullptr, &db) != GCHRON_OK) {
        continue;
      }
      const GCHRON_Zone * zone = nullptr;
      GCHRON_Error err{};
      const GCHRON_Result result =
          gchron_windows_local_zone(db, &s, &zone, &err);
      if (result == GCHRON_OK) {
        const char * text = gchron_zone_id(zone);
        EXPECT_EQ(expected, text == nullptr ? "(no identifier)" : text);
        finished = !failing.refused();
      }
      else {
        ++refused;
        EXPECT_EQ(GCHRON_ERR_OOM, result);
        EXPECT_EQ(result, err.code);
      }
      gchron_zonedb_destroy(db);
    }
    EXPECT_GT(refused, 2u);
  }
}

#ifdef _WIN32
/*
 * The one call the tests above cannot make. The script that runs this sets the
 * machine's zone first and says in these variables what the answer must be; run
 * by hand, it checks only that this machine has an answer.
 */
TEST(WindowsMachine, ItsOwnZoneIsTheOneItIsSetTo) {
  gchrontest::unset_env("TZ");
  GCHRON_ZoneDb * db = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_zonedb_embedded(nullptr, nullptr, &db));
  const GCHRON_Zone * zone = nullptr;
  GCHRON_Error err{};
  const GCHRON_Result result = gchron_zonedb_local(db, &zone, &err);
  std::string answer = gchron_diag_string(err.diag);
  if (result == GCHRON_OK) {
    GCHRON_ZoneInfo info{};
    ASSERT_EQ(GCHRON_OK, gchron_zone_offset_at(zone, {kNow, 0}, &info));
    const char * id = gchron_zone_id(zone);
    answer = (id == nullptr ? "(no identifier)" : id);
    answer += " " + std::to_string(info.offset_sec);
  }
  std::printf("this machine: %s\n", answer.c_str());
  const char * expected = std::getenv("GCHRON_TEST_WINDOWS_ZONE");
  if (expected != nullptr) {
    EXPECT_EQ(std::string(expected), answer);
  }
  else {
    EXPECT_EQ(GCHRON_OK, result) << answer;
  }
  gchron_zonedb_destroy(db);
}
#endif

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
