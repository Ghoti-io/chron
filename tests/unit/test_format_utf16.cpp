/**
 * @file
 *
 * The names provider, and formatting into UTF-16 with typed parts.
 *
 * What ICU does with each letter is checked against ICU (design.md section
 * 12). This file is about the contract: where every character of the output
 * comes from, what is refused and how, and what a call may use.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <ghoti.io/chron/chron.h>
#if __has_include(<valgrind/valgrind.h>)
#include <valgrind/valgrind.h>
#else
#define RUNNING_ON_VALGRIND 0
#endif

#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#endif

#include "test_helpers.h"

namespace {

using Text = std::u16string;

const uint16_t * units(const Text & text) {
  return reinterpret_cast<const uint16_t *>(text.data());
}

/** A provider that is a function from a question to an answer. */
struct Provider {
  using Answer = std::function<bool(const GCHRON_NameQuery &, Text &)>;

  explicit Provider(Answer answer, int first = 1, int minimum = 4)
      : answer_(std::move(answer)) {
    names.id = "test";
    names.name = [](const GCHRON_Names * self, const GCHRON_NameQuery * query,
        uint16_t * scratch, GCHRON_NameText * out) {
      Text text;
      const Provider * provider = static_cast<const Provider *>(self->ctx);
      if (!provider->answer_(*query, text)) {
        return false;
      }
      for (size_t i = 0; i < text.size() && i < GCHRON_NAME_MAX; ++i) {
        scratch[i] = static_cast<uint16_t>(text[i]);
      }
      out->units = scratch;
      out->length = text.size();
      return true;
    };
    names.first_day_of_week = first;
    names.minimum_days_in_first_week = minimum;
    names.ctx = this;
  }
  Provider(const Provider &) = delete;
  Provider & operator=(const Provider &) = delete;

  GCHRON_Names names{};

private:
  Answer answer_;
};

/** The built-in English answer to a question, for a provider to defer to. */
bool english(const GCHRON_NameQuery & query, Text & out) {
  uint16_t scratch[GCHRON_NAME_MAX];
  GCHRON_NameText text{};
  const GCHRON_Names * names = gchron_names_english();
  if (!names->name(names, &query, scratch, &text)) {
    return false;
  }
  out.assign(text.units, text.units + text.length);
  return true;
}

struct Written {
  GCHRON_Result result = GCHRON_ERR_INTERNAL;
  GCHRON_Error err{};
  Text text;
  std::vector<GCHRON_FormatPart> parts;
};

GCHRON_Instant at_millis(int64_t millis) {
  GCHRON_Instant instant{};
  EXPECT_EQ(GCHRON_OK, gchron_instant_from_unix_millis(millis, &instant));
  return instant;
}

/** Format an instant through a pattern, in one call. */
Written write(const Text & pattern, const GCHRON_Instant & instant,
    const GCHRON_Zone * zone = nullptr,
    const GCHRON_FormatContext * context = nullptr) {
  std::vector<uint16_t> buffer(8192);
  std::vector<GCHRON_FormatPart> parts(512);
  GCHRON_FormatOutput out{};
  Written w;
  out.units = buffer.data();
  out.unit_capacity = buffer.size();
  out.parts = parts.data();
  out.part_capacity = parts.size();
  w.result = gchron_format_pattern_utf16(units(pattern), pattern.size(),
      &instant, zone, context, &out, &w.err);
  w.text.assign(buffer.begin(), buffer.begin()
      + static_cast<std::ptrdiff_t>(out.unit_count));
  w.parts.assign(parts.begin(), parts.begin()
      + static_cast<std::ptrdiff_t>(out.part_count));
  return w;
}

/** The same, for a civil value and what its context says of its zone. */
Written write_civil(const Text & pattern, const GCHRON_DateTime & dt,
    const GCHRON_FormatContext * context) {
  std::vector<uint16_t> buffer(8192);
  GCHRON_Format * format = nullptr;
  GCHRON_FormatOutput out{};
  Written w;
  w.result = gchron_format_compile_utf16(units(pattern), pattern.size(),
      nullptr, nullptr, &format, &w.err);
  if (w.result != GCHRON_OK) {
    return w;
  }
  out.units = buffer.data();
  out.unit_capacity = buffer.size();
  w.result = gchron_format_datetime_utf16(format, &dt, context, &out, &w.err);
  w.text.assign(buffer.begin(), buffer.begin()
      + static_cast<std::ptrdiff_t>(out.unit_count));
  gchron_format_destroy(format);
  return w;
}

/** For a failure message. */
std::string narrow(const Text & text) {
  std::string out;
  for (char16_t unit : text) {
    out += unit < 0x80 ? static_cast<char>(unit) : '?';
  }
  return out;
}

/** 2026-09-05T19:04:09.123Z, a Saturday; 15:04:09 in New York. */
constexpr int64_t SAMPLE = 1788635049123;

/*--------------------------------------------------------------------------*
 * The three default formats, over the range of an ECMAScript time value
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, TheRootDefaultsCoverTheWholeTimeValueRange) {
  // CLDR 48.2's root patterns for the three sets of default fields.
  static const Text DATE = u"y-MM-dd";
  static const Text TIME = u"h:mm:ss a";
  static const Text BOTH = u"y-MM-dd h:mm:ss a";
  struct Row {
    int64_t millis;
    const char16_t * date;
    const char16_t * time;
  };
  static const Row rows[] = {
    { 0, u"1970-01-01", u"12:00:00 AM" },
    { -1, u"1969-12-31", u"11:59:59 PM" },
    { SAMPLE, u"2026-09-05", u"7:04:09 PM" },
    // The ends, a six-digit year at one and 271822 BCE at the other. `y` is
    // the year of the era and these patterns have no `G` to say which.
    { 8640000000000000, u"275760-09-13", u"12:00:00 AM" },
    { -8640000000000000, u"271822-04-20", u"12:00:00 AM" },
    // Either side of the change of era: year 0 is 1 BCE.
    { -62135596800000, u"1-01-01", u"12:00:00 AM" },
    { -62135596800001, u"1-12-31", u"11:59:59 PM" },
    { -62198755200000, u"2-01-01", u"12:00:00 AM" },
    { 253402300800000, u"10000-01-01", u"12:00:00 AM" },
  };
  for (const Row & row : rows) {
    const GCHRON_Instant instant = at_millis(row.millis);
    EXPECT_EQ(Text(row.date), write(DATE, instant).text) << row.millis;
    EXPECT_EQ(Text(row.time), write(TIME, instant).text) << row.millis;
    EXPECT_EQ(Text(row.date) + u" " + row.time, write(BOTH, instant).text)
        << row.millis;
  }
}

TEST(FormatUtf16, TheEndsOfTheRangeFormatInEveryZone) {
  gchrontest::ZoneDb db;
  for (const char * id : { "Pacific/Kiritimati", "Pacific/Niue",
           "America/New_York", "Asia/Kathmandu" }) {
    const GCHRON_Zone * zone = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_zonedb_zone(db.get(), id, &zone));
    for (int64_t millis : { INT64_C(8640000000000000),
             INT64_C(-8640000000000000) }) {
      EXPECT_EQ(GCHRON_OK,
          write(u"y-MM-dd h:mm:ss a", at_millis(millis), zone).result) << id;
    }
  }
}

/*--------------------------------------------------------------------------*
 * Parts
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, ThePartsSayWhatEachStretchIsAndCoverTheOutput) {
  const Written w = write(u"y-MM-dd h:mm:ss a", at_millis(SAMPLE));
  ASSERT_EQ(GCHRON_OK, w.result);
  static const std::pair<GCHRON_PartType, const char16_t *> want[] = {
    { GCHRON_PART_YEAR, u"2026" }, { GCHRON_PART_LITERAL, u"-" },
    { GCHRON_PART_MONTH, u"09" }, { GCHRON_PART_LITERAL, u"-" },
    { GCHRON_PART_DAY, u"05" }, { GCHRON_PART_LITERAL, u" " },
    { GCHRON_PART_HOUR, u"7" }, { GCHRON_PART_LITERAL, u":" },
    { GCHRON_PART_MINUTE, u"04" }, { GCHRON_PART_LITERAL, u":" },
    { GCHRON_PART_SECOND, u"09" }, { GCHRON_PART_LITERAL, u" " },
    { GCHRON_PART_DAY_PERIOD, u"PM" },
  };
  ASSERT_EQ(std::size(want), w.parts.size());
  size_t at = 0;
  for (size_t i = 0; i < w.parts.size(); ++i) {
    EXPECT_EQ(want[i].first, w.parts[i].type) << i;
    EXPECT_EQ(at, w.parts[i].start) << i;
    EXPECT_EQ(Text(want[i].second),
        w.text.substr(w.parts[i].start, w.parts[i].length)) << i;
    at += w.parts[i].length;
  }
  EXPECT_EQ(w.text.size(), at);
}

TEST(FormatUtf16, EveryLetterHasItsPart) {
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  static const std::map<char16_t, GCHRON_PartType> want = {
    { u'G', GCHRON_PART_ERA }, { u'y', GCHRON_PART_YEAR },
    { u'u', GCHRON_PART_YEAR }, { u'U', GCHRON_PART_YEAR_NAME },
    { u'r', GCHRON_PART_RELATED_YEAR }, { u'Y', GCHRON_PART_WEEK_YEAR },
    { u'Q', GCHRON_PART_QUARTER }, { u'q', GCHRON_PART_QUARTER },
    { u'M', GCHRON_PART_MONTH }, { u'L', GCHRON_PART_MONTH },
    { u'w', GCHRON_PART_WEEK }, { u'W', GCHRON_PART_WEEK },
    { u'F', GCHRON_PART_WEEK }, { u'd', GCHRON_PART_DAY },
    { u'D', GCHRON_PART_DAY_COUNT }, { u'g', GCHRON_PART_DAY_COUNT },
    { u'E', GCHRON_PART_WEEKDAY }, { u'e', GCHRON_PART_WEEKDAY },
    { u'c', GCHRON_PART_WEEKDAY }, { u'a', GCHRON_PART_DAY_PERIOD },
    { u'b', GCHRON_PART_DAY_PERIOD }, { u'B', GCHRON_PART_DAY_PERIOD },
    { u'h', GCHRON_PART_HOUR }, { u'H', GCHRON_PART_HOUR },
    { u'K', GCHRON_PART_HOUR }, { u'k', GCHRON_PART_HOUR },
    { u'm', GCHRON_PART_MINUTE }, { u's', GCHRON_PART_SECOND },
    { u'S', GCHRON_PART_FRACTIONAL_SECOND }, { u'A', GCHRON_PART_TIME_COUNT },
    { u'z', GCHRON_PART_TIME_ZONE_NAME }, { u'v', GCHRON_PART_TIME_ZONE_NAME },
    { u'V', GCHRON_PART_TIME_ZONE_NAME }, { u'O', GCHRON_PART_TIME_ZONE_NAME },
    { u'Z', GCHRON_PART_TIME_ZONE_NAME }, { u'X', GCHRON_PART_TIME_ZONE_NAME },
    { u'x', GCHRON_PART_TIME_ZONE_NAME },
  };
  Provider all([](const GCHRON_NameQuery & query, Text & out) {
    out = u"n";
    return english(query, out) || query.field != GCHRON_NAME_FIELD_GMT_ZERO;
  });
  GCHRON_FormatContext context{};
  context.names = &all.names;
  size_t seen = 0;
  for (char16_t letter = u'A'; letter <= u'z'; ++letter) {
    if (letter > u'Z' && letter < u'a') {
      continue;
    }
    const Written w = write(Text(1, letter), at_millis(SAMPLE), zone,
        &context);
    const auto found = want.find(letter);
    if (found == want.end()) {
      // TR35 reserves every ASCII letter, so one with no meaning here is
      // refused and never written as itself.
      EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, w.result) << char(letter);
      EXPECT_EQ(GCHRON_DIAG_PATTERN_LETTER_UNKNOWN, w.err.diag)
          << char(letter);
      continue;
    }
    seen += 1;
    ASSERT_EQ(GCHRON_OK, w.result) << char(letter);
    ASSERT_EQ(1u, w.parts.size()) << char(letter);
    EXPECT_EQ(found->second, w.parts[0].type) << char(letter);
  }
  EXPECT_EQ(want.size(), seen);
}

TEST(FormatUtf16, TextBesideTextIsOnePart) {
  const Written w = write(u"'a'' b' \u5E74'c'y'd'", at_millis(0));
  EXPECT_EQ(Text(u"a' b \u5E74c1970d"), w.text);
  ASSERT_EQ(3u, w.parts.size());
  EXPECT_EQ(7u, w.parts[0].length);
  EXPECT_EQ(GCHRON_PART_YEAR, w.parts[1].type);
}

/*--------------------------------------------------------------------------*
 * Every word comes from the provider
 *--------------------------------------------------------------------------*/

/** Mathematical bold digits: outside the BMP, and unlike anything else. */
const uint32_t BOLD[10] = { 0x1D7CE, 0x1D7CF, 0x1D7D0, 0x1D7D1, 0x1D7D2,
  0x1D7D3, 0x1D7D4, 0x1D7D5, 0x1D7D6, 0x1D7D7 };

/** A name that says which question it answers, in brackets nothing writes. */
Text marked(const GCHRON_NameQuery & query) {
  std::string said = std::to_string(int(query.field)) + "."
      + std::to_string(int(query.context)) + "."
      + std::to_string(int(query.width)) + "." + std::to_string(query.index);
  return u"\u27E6" + Text(said.begin(), said.end()) + u"\u27E7";
}

/**
 * Take away the marked names and the digits the caller chose, and return what
 * is left: whatever the library wrote of its own.
 */
Text unexplained(const Text & text, size_t * out_names) {
  Text left;
  *out_names = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == u'\u27E6') {
      while (i < text.size() && text[i] != u'\u27E7') {
        ++i;
      }
      *out_names += 1;
    }
    else if (text[i] == 0xD835 && i + 1 < text.size()
        && text[i + 1] >= 0xDFCE && text[i + 1] <= 0xDFD7) {
      ++i;
    }
    else {
      left += text[i];
    }
  }
  return left;
}

TEST(FormatUtf16, EveryNameAndEveryDigitIsTheCallers) {
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  // The GMT format has to be a format, so it is one made of marks.
  Provider all([](const GCHRON_NameQuery & query, Text & out) {
    switch (query.field) {
      case GCHRON_NAME_FIELD_GMT_FORMAT: out = u"\u27E6g\u27E7{0}"; break;
      case GCHRON_NAME_FIELD_GMT_HOURS:
        out = u"\u27E6p\u27E7HH\u27E6c\u27E7mm;\u27E6n\u27E7HH\u27E6c\u27E7mm";
        break;
      default: out = marked(query);
    }
    return true;
  });
  GCHRON_FormatContext context{};
  context.names = &all.names;
  context.digits = BOLD;

  size_t patterns = 0;
  size_t with_names = 0;
  for (char16_t letter = u'A'; letter <= u'z'; ++letter) {
    for (size_t count = 1; count <= 6; ++count) {
      for (int64_t millis : { SAMPLE, INT64_C(-90000000000000) }) {
        const Text pattern(count, letter);
        const Written w = write(pattern, at_millis(millis), zone, &context);
        if (w.result != GCHRON_OK) {
          continue;
        }
        size_t names = 0;
        const Text left = unexplained(w.text, &names);
        patterns += 1;
        with_names += names != 0 ? 1 : 0;
        // The machine-readable offsets and the zone identifier are the only
        // text this library has of its own.
        const bool machine = letter == u'X' || letter == u'x'
            || (letter == u'Z' && count != 4) || (letter == u'V' && count == 2)
            || (letter > u'Z' && letter < u'a');
        if (!machine) {
          EXPECT_EQ(Text(), left)
              << narrow(pattern) << " wrote " << narrow(w.text);
        }
      }
    }
  }
  EXPECT_GT(patterns, 200u);
  EXPECT_GT(with_names, 90u);
}

TEST(FormatUtf16, EachLetterAsksTheQuestionItMeans) {
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  struct Row {
    const char16_t * pattern;
    GCHRON_NameField field;
    GCHRON_NameContext context;
    GCHRON_NameWidth width;
    int32_t index;
  };
  static const Row rows[] = {
    { u"G", GCHRON_NAME_FIELD_ERA, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 1 },
    { u"GGGG", GCHRON_NAME_FIELD_ERA, GCHRON_NAME_FORMAT, GCHRON_NAME_WIDE,
        1 },
    { u"GGGGG", GCHRON_NAME_FIELD_ERA, GCHRON_NAME_FORMAT,
        GCHRON_NAME_NARROW, 1 },
    { u"MMM", GCHRON_NAME_FIELD_MONTH, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 9 },
    { u"LLLL", GCHRON_NAME_FIELD_MONTH, GCHRON_NAME_STANDALONE,
        GCHRON_NAME_WIDE, 9 },
    { u"QQQ", GCHRON_NAME_FIELD_QUARTER, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 3 },
    { u"qqqqq", GCHRON_NAME_FIELD_QUARTER, GCHRON_NAME_STANDALONE,
        GCHRON_NAME_NARROW, 3 },
    { u"E", GCHRON_NAME_FIELD_WEEKDAY, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 6 },
    { u"eeee", GCHRON_NAME_FIELD_WEEKDAY, GCHRON_NAME_FORMAT,
        GCHRON_NAME_WIDE, 6 },
    { u"cccccc", GCHRON_NAME_FIELD_WEEKDAY, GCHRON_NAME_STANDALONE,
        GCHRON_NAME_SHORT, 6 },
    { u"aaaa", GCHRON_NAME_FIELD_DAY_PERIOD, GCHRON_NAME_FORMAT,
        GCHRON_NAME_WIDE, 1 },
    { u"b", GCHRON_NAME_FIELD_DAY_PERIOD, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 1 },
    { u"BBBBB", GCHRON_NAME_FIELD_FLEXIBLE_DAY_PERIOD, GCHRON_NAME_FORMAT,
        GCHRON_NAME_NARROW, 15 * 60 + 4 },
    { u"z", GCHRON_NAME_FIELD_ZONE_SPECIFIC, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 0 },
    { u"zzzz", GCHRON_NAME_FIELD_ZONE_SPECIFIC, GCHRON_NAME_FORMAT,
        GCHRON_NAME_WIDE, 0 },
    { u"v", GCHRON_NAME_FIELD_ZONE_GENERIC, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 0 },
    { u"vvvv", GCHRON_NAME_FIELD_ZONE_GENERIC, GCHRON_NAME_FORMAT,
        GCHRON_NAME_WIDE, 0 },
    { u"V", GCHRON_NAME_FIELD_ZONE_SHORT_ID, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 0 },
    { u"VVV", GCHRON_NAME_FIELD_ZONE_CITY, GCHRON_NAME_FORMAT,
        GCHRON_NAME_ABBREVIATED, 0 },
    { u"VVVV", GCHRON_NAME_FIELD_ZONE_LOCATION, GCHRON_NAME_FORMAT,
        GCHRON_NAME_WIDE, 0 },
  };
  Provider all([](const GCHRON_NameQuery & query, Text & out) {
    EXPECT_NE(nullptr, query.calendar);
    EXPECT_STREQ("America/New_York", query.zone->id);
    EXPECT_STREQ("EDT", query.zone->abbreviation);
    EXPECT_EQ(-4 * 3600, query.zone->offset_sec);
    EXPECT_TRUE(query.zone->is_dst);
    EXPECT_EQ(SAMPLE / 1000, query.zone->unix_seconds);
    EXPECT_FALSE(query.leap_year);
    out = marked(query);
    return true;
  });
  GCHRON_FormatContext context{};
  context.names = &all.names;
  for (const Row & row : rows) {
    GCHRON_NameQuery want{};
    want.field = row.field;
    want.context = row.context;
    want.width = row.width;
    want.index = row.index;
    EXPECT_EQ(narrow(marked(want)), narrow(write(row.pattern,
        at_millis(SAMPLE), zone, &context).text)) << narrow(row.pattern);
  }
}

TEST(FormatUtf16, ANameTheProviderLacksIsRefusedAndNeverInvented) {
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  Provider none([](const GCHRON_NameQuery &, Text &) { return false; });
  GCHRON_Names silent{};
  silent.id = "silent";
  for (const GCHRON_Names * names : { &none.names, &silent }) {
    GCHRON_FormatContext context{};
    context.names = names;
    for (const char16_t * letters : { u"G", u"MMM", u"LLLL", u"QQQ", u"EEEE",
             u"ccc", u"a", u"b", u"B", u"V", u"VVV", u"O", u"ZZZZ", u"z",
             u"v", u"VVVV" }) {
      const Text pattern = Text(u"y ") + letters;
      const Written w = write(pattern, at_millis(SAMPLE), zone, &context);
      EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, w.result) << narrow(pattern);
      EXPECT_EQ(GCHRON_DIAG_NAME_MISSING, w.err.diag) << narrow(pattern);
      EXPECT_EQ(2u, w.err.offset) << narrow(pattern);
      EXPECT_EQ(Text(letters).size(), w.err.length) << narrow(pattern);
      EXPECT_TRUE(w.text.empty()) << narrow(pattern);
      EXPECT_TRUE(w.parts.empty()) << narrow(pattern);
    }
    // Numbers need nobody.
    EXPECT_EQ(Text(u"2026-09-05 15"),
        write(u"y-MM-dd HH", at_millis(SAMPLE), zone, &context).text);
  }
}

TEST(FormatUtf16, AnAnswerThatCannotBeUsedFailsTheCall) {
  static const Text answers[] = {
    Text(GCHRON_NAME_MAX + 1, u'x'), Text(1, char16_t(0xD800)),
    Text(1, char16_t(0xDC00)), Text{ char16_t(0xD835), u'x' },
  };
  for (const Text & answer : answers) {
    Provider bad([&answer](const GCHRON_NameQuery &, Text & out) {
      out = answer;
      return true;
    });
    GCHRON_FormatContext context{};
    context.names = &bad.names;
    for (const char16_t * pattern : { u"MMM", u"O", u"a" }) {
      const Written w = write(pattern, at_millis(SAMPLE), nullptr, &context);
      EXPECT_EQ(GCHRON_ERR_INVALID, w.result);
      EXPECT_EQ(GCHRON_DIAG_NAME_UNUSABLE, w.err.diag);
    }
  }
  // The longest that is allowed is allowed, and an empty name is a name.
  for (size_t length : { size_t(0), GCHRON_NAME_MAX }) {
    Provider good([length](const GCHRON_NameQuery &, Text & out) {
      out = Text(length, u'x');
      return true;
    });
    GCHRON_FormatContext context{};
    context.names = &good.names;
    const Written w = write(u"MMM", at_millis(SAMPLE), nullptr, &context);
    EXPECT_EQ(GCHRON_OK, w.result);
    EXPECT_EQ(length, w.text.size());
    EXPECT_EQ(length == 0 ? 0u : 1u, w.parts.size());
  }
}

/*--------------------------------------------------------------------------*
 * Digits
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, NumbersAreWrittenInTheDigitsGiven) {
  static const uint32_t ARABIC[10] = { 0x660, 0x661, 0x662, 0x663, 0x664,
    0x665, 0x666, 0x667, 0x668, 0x669 };
  GCHRON_FormatContext context{};
  context.digits = ARABIC;
  EXPECT_EQ(Text(u"\u0662\u0660\u0662\u0666-\u0660\u0669 .\u0661\u0662\u0663"),
      write(u"y-MM .SSS", at_millis(SAMPLE), nullptr, &context).text);
  // A localised offset is a localised number; the ISO one is not.
  EXPECT_EQ(Text(u"GMT+\u0660 +00:00 Z"),
      write(u"O xxx X", at_millis(SAMPLE), nullptr, &context).text);
  context.digits = BOLD;
  EXPECT_EQ(Text(u"\U0001D7D7"),
      write(u"M", at_millis(SAMPLE), nullptr, &context).text);

  // And the same digits come out of the UTF-8 formatter.
  GCHRON_Format * format = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_format_compile("M", 1, GCHRON_FORMAT_LDML,
      nullptr, nullptr, &format, nullptr));
  const GCHRON_DateTime dt = gchrontest::datetime(2026, 9, 5, 0, 0, 0);
  char buffer[16];
  size_t length = 0;
  ASSERT_EQ(GCHRON_OK, gchron_format_datetime(format, &dt, &context, buffer,
      sizeof(buffer), &length));
  EXPECT_EQ("\xF0\x9D\x9F\x97", std::string(buffer, length));
  gchron_format_destroy(format);
}

TEST(FormatUtf16, OneLetterCanHaveDigitsOrNumeralsOfItsOwn) {
  Provider first([](const GCHRON_NameQuery & query, Text & out) {
    if (query.field == GCHRON_NAME_FIELD_NUMERAL && query.index == 5) {
      out = u"\u5143"; /* the word for a first year, on a day here */
      return true;
    }
    return false;
  });
  const GCHRON_FieldDigits field_digits[] = { { 'M', BOLD }, { 'd', nullptr } };
  GCHRON_FormatContext context{};
  context.names = &first.names;
  context.field_digits = field_digits;
  context.field_digit_count = 2;
  EXPECT_EQ(Text(u"2026 \U0001D7CE\U0001D7D7 \u5143"),
      write(u"y MM dd", at_millis(SAMPLE), nullptr, &context).text);
  // Where the provider has no numeral for the number, it is in digits.
  EXPECT_EQ(Text(u"06"),
      write(u"dd", at_millis(SAMPLE + 86400000), nullptr, &context).text);
}

TEST(FormatUtf16, ADigitSetThatIsNotTenCharactersIsRefused) {
  uint32_t surrogate[10] = { '0', '1', '2', '3', '4', '5', '6', '7', '8',
    0xD800 };
  uint32_t beyond[10] = { 0x110000, '1', '2', '3', '4', '5', '6', '7', '8',
    '9' };
  for (const uint32_t * bad : { surrogate, beyond }) {
    const GCHRON_FieldDigits field{ 'y', bad };
    GCHRON_FormatContext whole{};
    whole.digits = bad;
    GCHRON_FormatContext one{};
    one.field_digits = &field;
    one.field_digit_count = 1;
    for (const GCHRON_FormatContext * context : { &whole, &one }) {
      const Written w = write(u"M", at_millis(SAMPLE), nullptr, context);
      EXPECT_EQ(GCHRON_ERR_INVALID, w.result);
      EXPECT_EQ(GCHRON_DIAG_DIGIT_SET, w.err.diag);
    }
  }
  std::vector<GCHRON_FieldDigits> many(GCHRON_FIELD_DIGITS_MAX + 1,
      GCHRON_FieldDigits{ 'y', BOLD });
  GCHRON_FormatContext context{};
  context.field_digits = many.data();
  context.field_digit_count = many.size();
  EXPECT_EQ(GCHRON_ERR_INVALID,
      write(u"M", at_millis(SAMPLE), nullptr, &context).result);
  context.field_digit_count -= 1;
  EXPECT_EQ(GCHRON_OK,
      write(u"M", at_millis(SAMPLE), nullptr, &context).result);
}

/*--------------------------------------------------------------------------*
 * Calendars with eras, cycles and leap months
 *--------------------------------------------------------------------------*/

GCHRON_CalendarFields lunar_fields;

/** The Gregorian days, described as a lunisolar calendar would. */
GCHRON_Calendar lunar_calendar() {
  GCHRON_Calendar calendar = *gchron_calendar_gregorian();
  calendar.id = "lunar";
  calendar.fields = [](const GCHRON_Calendar *, const GCHRON_Date *,
      GCHRON_CalendarFields * out) {
    *out = lunar_fields;
    return GCHRON_OK;
  };
  return calendar;
}

TEST(FormatUtf16, ALunisolarYearAndItsLeapMonthHaveTheirPlaces) {
  const GCHRON_Calendar calendar = lunar_calendar();
  lunar_fields = {};
  lunar_fields.era = 78;
  lunar_fields.era_year = 43;
  lunar_fields.has_related_year = true;
  lunar_fields.related_year = 2026;
  lunar_fields.cyclic_year = 43;
  lunar_fields.month = 6;
  lunar_fields.leap_year = true;

  bool has_after = false;
  Provider names([&has_after](const GCHRON_NameQuery & query, Text & out) {
    EXPECT_STREQ("lunar", query.calendar->id);
    EXPECT_TRUE(query.leap_year);
    switch (query.field) {
      case GCHRON_NAME_FIELD_CYCLIC_YEAR:
        EXPECT_EQ(43, query.index);
        out = u"bing-wu";
        return true;
      case GCHRON_NAME_FIELD_MONTH_PATTERN:
        if (query.index == GCHRON_MONTH_LEAP) {
          out = query.context == GCHRON_NAME_NUMERIC ? u"{0}bis"
                                                     : u"leap {0}!";
          return true;
        }
        out = u"{0} after";
        return has_after && query.index == GCHRON_MONTH_AFTER_LEAP;
      case GCHRON_NAME_FIELD_MONTH:
        out = u"Sixth";
        return true;
      default:
        return false;
    }
  });
  GCHRON_FormatContext context{};
  context.calendar = &calendar;
  context.names = &names.names;
  const GCHRON_Instant instant = at_millis(SAMPLE);

  EXPECT_EQ(Text(u"2026(bing-wu) 43"),
      write(u"r(U) y", instant, nullptr, &context).text);
  EXPECT_EQ(Text(u"6 06 Sixth"),
      write(u"M MM MMM", instant, nullptr, &context).text);
  lunar_fields.month_form = GCHRON_MONTH_LEAP;
  const Written leap = write(u"M MM MMMM", instant, nullptr, &context);
  EXPECT_EQ(Text(u"6bis 06bis leap Sixth!"), leap.text);
  EXPECT_EQ(5u, leap.parts.size()); // the mark is part of the month

  // After a leap month a plain month is still itself; two in one is not.
  lunar_fields.month_form = GCHRON_MONTH_AFTER_LEAP;
  EXPECT_EQ(Text(u"6"), write(u"M", instant, nullptr, &context).text);
  has_after = true;
  EXPECT_EQ(Text(u"6 after"), write(u"M", instant, nullptr, &context).text);
  lunar_fields.month_form = GCHRON_MONTH_COMBINED;
  Written w = write(u"y M", instant, nullptr, &context);
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, w.result);
  EXPECT_EQ(GCHRON_DIAG_NAME_MISSING, w.err.diag);
  EXPECT_EQ(2u, w.err.offset);

  // A year past the end of the Gregorian range has no related year.
  lunar_fields.has_related_year = false;
  EXPECT_EQ(GCHRON_ERR_RANGE,
      write(u"r", instant, nullptr, &context).result);
  // Without a cycle `U` is the year.
  lunar_fields.cyclic_year = 0;
  EXPECT_EQ(Text(u"43"), write(u"U", instant, nullptr, &context).text);
}

TEST(FormatUtf16, AMonthPatternWithNowhereToPutTheMonthIsRefused) {
  const GCHRON_Calendar calendar = lunar_calendar();
  lunar_fields = {};
  lunar_fields.month = 6;
  lunar_fields.month_form = GCHRON_MONTH_LEAP;
  Provider names([](const GCHRON_NameQuery &, Text & out) {
    out = u"bis{1}";
    return true;
  });
  GCHRON_FormatContext context{};
  context.calendar = &calendar;
  context.names = &names.names;
  const Written w = write(u"M", at_millis(0), nullptr, &context);
  EXPECT_EQ(GCHRON_ERR_INVALID, w.result);
  EXPECT_EQ(GCHRON_DIAG_NAME_UNUSABLE, w.err.diag);
}

TEST(FormatUtf16, ACalendarWithoutFieldsHasTwoErasAndARelatedYear) {
  GCHRON_CalendarFields fields{};
  GCHRON_Date date = gchrontest::date(-5, 3, 1);
  ASSERT_EQ(GCHRON_OK, gchron_calendar_fields(nullptr, &date, &fields));
  EXPECT_EQ(0, fields.era);
  EXPECT_EQ(6, fields.era_year);
  EXPECT_EQ(-5, fields.related_year);
  EXPECT_EQ(3, fields.month);
  EXPECT_FALSE(fields.leap_year);

  // The Julian year 1500 opened on 10 January 1500 in Gregorian, and the
  // Julian year 45000 after the Gregorian one had.
  date = gchrontest::date(1500, 1, 1);
  ASSERT_EQ(GCHRON_OK, gchron_calendar_fields(gchron_calendar_julian(), &date,
      &fields));
  EXPECT_TRUE(fields.leap_year); // Julian, and not Gregorian
  EXPECT_EQ(1500, fields.related_year);
  date.year = 60000;
  ASSERT_EQ(GCHRON_OK, gchron_calendar_fields(gchron_calendar_julian(), &date,
      &fields));
  EXPECT_EQ(60001, fields.related_year);

  // At the far end the related year runs out, and the rest does not.
  date.year = GCHRON_YEAR_MAX;
  GCHRON_Result result = gchron_calendar_fields(gchron_calendar_julian(),
      &date, &fields);
  if (result == GCHRON_OK) {
    EXPECT_FALSE(fields.has_related_year);
    EXPECT_EQ(GCHRON_YEAR_MAX, fields.era_year);
  }

  date.month = 13;
  EXPECT_NE(GCHRON_OK, gchron_calendar_fields(nullptr, &date, &fields));
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_calendar_fields(nullptr, nullptr, &fields));
}

/*--------------------------------------------------------------------------*
 * Day periods
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, NoonIsNoonAsFarAsThePatternShows) {
  bool has_midnight = false;
  Provider names([&has_midnight](const GCHRON_NameQuery & query, Text & out) {
    if (query.field == GCHRON_NAME_FIELD_DAY_PERIOD) {
      static const char16_t * const WORDS[] = { u"AM", u"PM", u"midnight",
        u"noon" };
      out = WORDS[query.index];
      return query.index != 2 || has_midnight;
    }
    if (query.field == GCHRON_NAME_FIELD_FLEXIBLE_DAY_PERIOD) {
      out = query.index < 720 ? u"in the morning" : u"in the afternoon";
      return true;
    }
    return false;
  });
  GCHRON_FormatContext context{};
  context.names = &names.names;
  struct Row { const char16_t * pattern; int64_t second; const char16_t * want; };
  static const Row rows[] = {
    { u"h b", 43200, u"12 noon" }, { u"h b", 45000, u"12 noon" },
    { u"h:mm b", 43230, u"12:00 noon" }, { u"h:mm b", 43260, u"12:01 PM" },
    { u"h:mm:ss b", 43230, u"12:00:30 PM" },
    { u"h:mm:ss b", 43200, u"12:00:00 noon" },
    { u"h b", 39600, u"11 AM" }, { u"h a", 43200, u"12 PM" },
    { u"h b", 0, u"12 AM" },
    { u"h B", 43200, u"12 noon" }, { u"h:mm B", 43260, u"12:01 in the afternoon" },
    { u"h B", 3600, u"1 in the morning" },
  };
  for (const Row & row : rows) {
    EXPECT_EQ(Text(row.want), write(row.pattern, at_millis(row.second * 1000),
        nullptr, &context).text) << narrow(row.pattern) << row.second;
  }
  has_midnight = true;
  EXPECT_EQ(Text(u"12 midnight"),
      write(u"h b", at_millis(0), nullptr, &context).text);
  EXPECT_EQ(Text(u"12:01 AM"),
      write(u"h:mm b", at_millis(60000), nullptr, &context).text);
}

/*--------------------------------------------------------------------------*
 * Zones and offsets
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, AZoneNameFallsBackAsTr35Says) {
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  // The built-in names have the database's abbreviation and nothing else.
  EXPECT_EQ(Text(u"EDT EDT GMT-4 GMT-04:00 GMT-04:00 America/New_York"),
      write(u"z zzzz v vvvv VVVV VV", at_millis(SAMPLE), zone).text);
  // The generic name falls back to the location first.
  Provider located([](const GCHRON_NameQuery & query, Text & out) {
    out = u"New York Time";
    return query.field == GCHRON_NAME_FIELD_ZONE_LOCATION
        || english(query, out);
  });
  GCHRON_FormatContext context{};
  context.names = &located.names;
  EXPECT_EQ(Text(u"New York Time"),
      write(u"v", at_millis(SAMPLE), zone, &context).text);

  // No zone at all is UTC here, which is a zone with a name.
  EXPECT_EQ(Text(u"UTC GMT+0 UTC"),
      write(u"z v VV", at_millis(SAMPLE)).text);

  // A civil value is in none, and is not given one.
  const GCHRON_DateTime dt = gchrontest::datetime(2026, 9, 5, 0, 0, 0);
  for (const char16_t * pattern : { u"z", u"v", u"V", u"VV", u"VVV",
           u"VVVV" }) {
    const Written w = write_civil(pattern, dt, nullptr);
    EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, w.result) << narrow(pattern);
    EXPECT_EQ(GCHRON_DIAG_FIELD_UNAVAILABLE, w.err.diag) << narrow(pattern);
  }
}

TEST(FormatUtf16, TheRunsOfVThatMeanNothingAreRefused) {
  for (const char16_t * pattern : { u"vv", u"vvv", u"vvvvv", u"VVVVV" }) {
    const Written w = write(pattern, at_millis(SAMPLE));
    EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, w.result) << narrow(pattern);
    EXPECT_EQ(GCHRON_DIAG_PATTERN_LETTER_RUN, w.err.diag) << narrow(pattern);
  }
}

TEST(FormatUtf16, TheGmtFormatIsTheProvidersAndReadsBack) {
  // French writes UTC, Unicode's minus, and Finnish a full stop; the rest is
  // made up to put text everywhere the format can hold some.
  struct Row {
    const char16_t * format;
    const char16_t * hours;
    const char16_t * zero; // nullptr for none
    int32_t offset;
    const char16_t * brief;
    const char16_t * wide;
  };
  static const Row rows[] = {
    { u"UTC{0}", u"+HH:mm;\u2212HH:mm", u"UTC", 0, u"UTC", u"UTC" },
    { u"UTC{0}", u"+HH:mm;\u2212HH:mm", u"UTC", -12600, u"UTC\u22123:30",
        u"UTC\u221203:30" },
    { u"UTC{0}", u"+H.mm;-H.mm", nullptr, 7200, u"UTC+2", u"UTC+02.00" },
    { u"[{0}]", u"+HHhmmm;-HHhmmm", nullptr, 1172, u"[+0h19h32]",
        u"[+00h19h32]" },
    { u"[{0}]", u"+HHhmm';-HHhmm'", nullptr, 7200, u"[+2]", u"[+02h00']" },
    { u"[{0}]", u"+HHhmm';-HHhmm'", nullptr, -5400, u"[-1h30']",
        u"[-01h30']" },
  };
  for (const Row & row : rows) {
    Provider names([&row](const GCHRON_NameQuery & query, Text & out) {
      switch (query.field) {
        case GCHRON_NAME_FIELD_GMT_FORMAT: out = row.format; return true;
        case GCHRON_NAME_FIELD_GMT_HOURS: out = row.hours; return true;
        case GCHRON_NAME_FIELD_GMT_ZERO:
          if (row.zero != nullptr) {
            out = row.zero;
          }
          return row.zero != nullptr;
        default: return false;
      }
    });
    GCHRON_FormatContext context{};
    context.names = &names.names;
    context.offset_sec = row.offset;
    const GCHRON_DateTime dt = gchrontest::datetime(1900, 1, 1, 0, 0, 0);
    EXPECT_EQ(narrow(row.brief), narrow(write_civil(u"O", dt, &context).text));
    EXPECT_EQ(narrow(row.wide),
        narrow(write_civil(u"OOOO", dt, &context).text));

    GCHRON_PatternContext reading{};
    reading.names = &names.names;
    for (const char * pattern : { "O", "OOOO", "ZZZZ" }) {
      GCHRON_Format * format = nullptr;
      ASSERT_EQ(GCHRON_OK, gchron_format_compile(pattern, strlen(pattern),
          GCHRON_FORMAT_LDML, nullptr, nullptr, &format, nullptr));
      char buffer[64];
      size_t length = 0;
      GCHRON_ParsedFields fields{};
      ASSERT_EQ(GCHRON_OK, gchron_format_datetime(format, &dt, &context,
          buffer, sizeof(buffer), &length));
      EXPECT_EQ(GCHRON_OK, gchron_format_parse(format, buffer, length,
          &reading, &fields, nullptr)) << std::string(buffer, length);
      EXPECT_EQ(row.offset, fields.offset_sec) << std::string(buffer, length);
      EXPECT_FALSE(fields.offset_unknown);
      gchron_format_destroy(format);
    }
  }
}

TEST(FormatUtf16, AGmtFormatThatIsNotOneIsRefused) {
  static const std::pair<const char16_t *, const char16_t *> bad[] = {
    { u"GMT", u"+HH:mm;-HH:mm" }, { u"GMT{0}", u"+HH:mm" },
    { u"GMT{0}", u"+HH;-HH" }, { u"GMT{0}", u"+mm;-mm" },
    { u"GMT{0}", u"" }, { u"", u"+HH:mm;-HH:mm" },
  };
  for (const auto & [format, hours] : bad) {
    Provider names([format, hours](const GCHRON_NameQuery & query,
        Text & out) {
      out = query.field == GCHRON_NAME_FIELD_GMT_FORMAT ? format : hours;
      return query.field != GCHRON_NAME_FIELD_GMT_ZERO;
    });
    GCHRON_FormatContext context{};
    context.names = &names.names;
    const Written w = write(u"O", at_millis(0), nullptr, &context);
    EXPECT_EQ(GCHRON_ERR_INVALID, w.result) << narrow(format) << narrow(hours);
    EXPECT_EQ(GCHRON_DIAG_NAME_UNUSABLE, w.err.diag);
  }
}

/*--------------------------------------------------------------------------*
 * Weeks
 *--------------------------------------------------------------------------*/

/*
 * Every rule a locale can have, over eighty years, against the definition
 * applied day by day: a week belongs to the later of the two years it touches
 * when it has the minimum number of days in it.
 */
TEST(FormatUtf16, TheWeekOfTheYearIsTr35sForEveryRule) {
  GCHRON_Format * format = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_format_compile("Y w", 3, GCHRON_FORMAT_LDML,
      nullptr, nullptr, &format, nullptr));
  int64_t start = 0;
  int64_t end = 0;
  const GCHRON_Date from = gchrontest::date(1960, 1, 1);
  const GCHRON_Date to = gchrontest::date(2040, 1, 1);
  ASSERT_EQ(GCHRON_OK, gchron_date_to_epoch_day(&from, &start));
  ASSERT_EQ(GCHRON_OK, gchron_date_to_epoch_day(&to, &end));
  for (int first = 1; first <= 7; ++first) {
    for (int minimum = 1; minimum <= 7; ++minimum) {
      GCHRON_Names names = *gchron_names_english();
      names.first_day_of_week = first;
      names.minimum_days_in_first_week = minimum;
      GCHRON_FormatContext context{};
      context.names = &names;
      int week_year = 0;
      int week = 0;
      for (int64_t day = start - 14; day < end; ++day) {
        GCHRON_DateTime dt{};
        ASSERT_EQ(GCHRON_OK, gchron_date_from_epoch_day(day, &dt.date));
        // 1970-01-01 was a Thursday, day 4.
        const int weekday = int(((day + 3) % 7 + 7) % 7) + 1;
        if (weekday == first) {
          GCHRON_Date last{};
          ASSERT_EQ(GCHRON_OK, gchron_date_from_epoch_day(day + 6, &last));
          const int belongs = last.year == dt.date.year || last.day >= minimum
              ? last.year : dt.date.year;
          week = belongs == week_year ? week + 1 : 1;
          week_year = belongs;
        }
        if (day < start || (dt.date.year == 1960)) {
          continue; // the counter has not seen a whole year yet
        }
        char buffer[32];
        ASSERT_EQ(GCHRON_OK, gchron_format_datetime(format, &dt, &context,
            buffer, sizeof(buffer), nullptr));
        ASSERT_EQ(std::to_string(week_year) + " " + std::to_string(week),
            buffer) << dt.date.year << "-" << int(dt.date.month) << "-"
                    << int(dt.date.day) << " first " << first << " minimum "
                    << minimum;
      }
    }
  }
  gchron_format_destroy(format);
}

/*--------------------------------------------------------------------------*
 * Buffers, and refusals
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, ABufferTooSmallSaysWhatIsNeededAndIsNotOverrun) {
  const Text pattern = u"y-MM-dd h:mm:ss a";
  const GCHRON_Instant instant = at_millis(SAMPLE);
  const Written whole = write(pattern, instant);
  ASSERT_EQ(GCHRON_OK, whole.result);
  for (size_t capacity = 0; capacity <= whole.text.size(); ++capacity) {
    for (size_t part_capacity = 0; part_capacity <= whole.parts.size();
         ++part_capacity) {
      std::vector<uint16_t> buffer(whole.text.size() + 1, 0xABCD);
      const GCHRON_FormatPart guard{ GCHRON_PART_COUNT, 77, 77 };
      std::vector<GCHRON_FormatPart> parts(whole.parts.size() + 1, guard);
      GCHRON_FormatOutput out{};
      GCHRON_Error err{};
      out.units = buffer.data();
      out.unit_capacity = capacity;
      out.parts = parts.data();
      out.part_capacity = part_capacity;
      const GCHRON_Result result = gchron_format_pattern_utf16(units(pattern),
          pattern.size(), &instant, nullptr, nullptr, &out, &err);
      const bool fits = capacity == whole.text.size()
          && part_capacity == whole.parts.size();
      EXPECT_EQ(fits ? GCHRON_OK : GCHRON_ERR_LIMIT, result);
      EXPECT_EQ(fits ? GCHRON_DIAG_NONE : GCHRON_DIAG_BUFFER_TOO_SMALL,
          err.diag);
      EXPECT_EQ(whole.text.size(), out.unit_count);
      EXPECT_EQ(whole.parts.size(), out.part_count);
      EXPECT_EQ(0xABCD, buffer[capacity]);
      EXPECT_EQ(GCHRON_PART_COUNT, parts[part_capacity].type);
    }
  }
  // Nobody has to take the parts.
  std::vector<uint16_t> buffer(whole.text.size());
  GCHRON_FormatOutput out{};
  out.units = buffer.data();
  out.unit_capacity = buffer.size();
  EXPECT_EQ(GCHRON_OK, gchron_format_pattern_utf16(units(pattern),
      pattern.size(), &instant, nullptr, nullptr, &out, nullptr));
  EXPECT_EQ(whole.parts.size(), out.part_count);
}

TEST(FormatUtf16, AnErrorsPlaceIsInCodeUnits) {
  // Three units of text ahead of the letter: seven bytes of UTF-8.
  const Text pattern = u"\u5E74\U0001F600C";
  const GCHRON_Instant instant = at_millis(0);
  Written w = write(pattern, instant);
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, w.result);
  EXPECT_EQ(3u, w.err.offset);
  w = write_civil(pattern, gchrontest::datetime(1970, 1, 1, 0, 0, 0), nullptr);
  EXPECT_EQ(GCHRON_ERR_UNSUPPORTED, w.result);
  EXPECT_EQ(3u, w.err.offset);
  EXPECT_EQ(1u, w.err.length);
  // And for a failure found while formatting.
  w = write(u"\u5E74\U0001F600VVV", instant);
  EXPECT_EQ(GCHRON_DIAG_NAME_MISSING, w.err.diag);
  EXPECT_EQ(3u, w.err.offset);
  EXPECT_EQ(3u, w.err.length);
  w = write(u"y'\u5E74", instant);
  EXPECT_EQ(GCHRON_DIAG_UNTERMINATED_QUOTE, w.err.diag);
  EXPECT_EQ(1u, w.err.offset);
}

TEST(FormatUtf16, APatternThatIsNotUnicodeIsRefusedByUtf16) {
  const Text lone{ u'y', char16_t(0xD800), u'M' };
  Written w = write(lone, at_millis(0));
  EXPECT_EQ(GCHRON_ERR_FORMAT, w.result);
  EXPECT_EQ(GCHRON_DIAG_PATTERN_ENCODING, w.err.diag);
  EXPECT_EQ(1u, w.err.offset);
  w = write_civil(lone, gchrontest::datetime(1970, 1, 1, 0, 0, 0), nullptr);
  EXPECT_EQ(GCHRON_DIAG_PATTERN_ENCODING, w.err.diag);

  // Bytes that are not UTF-8 pass through to bytes, and cannot reach UTF-16.
  GCHRON_Format * format = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_format_compile("y\xFF", 2, GCHRON_FORMAT_LDML,
      nullptr, nullptr, &format, nullptr));
  const GCHRON_DateTime dt = gchrontest::datetime(1970, 1, 1, 0, 0, 0);
  char bytes[16];
  EXPECT_EQ(GCHRON_OK, gchron_format_datetime(format, &dt, nullptr, bytes,
      sizeof(bytes), nullptr));
  EXPECT_STREQ("1970\xFF", bytes);
  uint16_t buffer[16];
  GCHRON_FormatOutput out{};
  GCHRON_Error err{};
  out.units = buffer;
  out.unit_capacity = 16;
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_format_datetime_utf16(format, &dt, nullptr, &out, &err));
  EXPECT_EQ(GCHRON_DIAG_PATTERN_ENCODING, err.diag);
  gchron_format_destroy(format);

  // Nor can a character with a field in the middle of it, though its bytes
  // are well-formed when only the text is looked at.
  ASSERT_EQ(GCHRON_OK, gchron_format_compile("\xE5" "y\xB9\xB4", 4,
      GCHRON_FORMAT_LDML, nullptr, nullptr, &format, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID,
      gchron_format_datetime_utf16(format, &dt, nullptr, &out, &err));
  EXPECT_EQ(GCHRON_DIAG_PATTERN_ENCODING, err.diag);
  gchron_format_destroy(format);
}

TEST(FormatUtf16, TheOneShotPatternHasALength) {
  const GCHRON_Instant instant = at_millis(0);
  // The worst patterns for the fixed storage: every unit an item, and every
  // unit three bytes of UTF-8.
  Text items;
  while (items.size() < GCHRON_PATTERN_UNITS_MAX) {
    items += items.size() % 2 == 0 ? u'd' : u'M';
  }
  Written w = write(items, instant);
  EXPECT_EQ(GCHRON_OK, w.result);
  EXPECT_EQ(GCHRON_PATTERN_UNITS_MAX, w.parts.size());
  const Text wide(GCHRON_PATTERN_UNITS_MAX, u'\u5E74');
  EXPECT_EQ(wide, write(wide, instant).text);

  w = write(items + u"d", instant);
  EXPECT_EQ(GCHRON_ERR_LIMIT, w.result);
  EXPECT_EQ(GCHRON_DIAG_INPUT_TOO_LONG, w.err.diag);
  EXPECT_TRUE(w.text.empty());
  EXPECT_TRUE(write(u"", instant).text.empty());
  EXPECT_EQ(GCHRON_OK, write(u"", instant).result);

  // Compiled, the limit is GCHRON_Limits', counted in code units.
  GCHRON_Limits limits;
  gchron_limits_default(&limits);
  limits.max_format_length = 4;
  GCHRON_Format * format = nullptr;
  const Text four = u"\u5E74\u5E74\u5E74\u5E74";
  EXPECT_EQ(GCHRON_OK, gchron_format_compile_utf16(units(four), 4, &limits,
      nullptr, &format, nullptr));
  gchron_format_destroy(format);
  format = nullptr;
  const Text five = four + u"y";
  EXPECT_EQ(GCHRON_ERR_LIMIT, gchron_format_compile_utf16(units(five), 5,
      &limits, nullptr, &format, nullptr));
  EXPECT_EQ(nullptr, format);
}

TEST(FormatUtf16, MissingArgumentsAreRefused) {
  const GCHRON_Instant instant = at_millis(0);
  const Text pattern = u"y";
  uint16_t buffer[8];
  GCHRON_FormatOutput out{};
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_format_pattern_utf16(units(pattern), 1,
      &instant, nullptr, nullptr, nullptr, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_format_pattern_utf16(units(pattern), 1,
      nullptr, nullptr, nullptr, &out, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_format_pattern_utf16(nullptr, 1,
      &instant, nullptr, nullptr, &out, nullptr));
  out.unit_capacity = 8; // and no buffer
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_format_pattern_utf16(units(pattern), 1,
      &instant, nullptr, nullptr, &out, nullptr));
  out.units = buffer;
  out.part_capacity = 1;
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_format_pattern_utf16(units(pattern), 1,
      &instant, nullptr, nullptr, &out, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_format_instant_utf16(nullptr, &instant,
      nullptr, nullptr, &out, nullptr));
  EXPECT_EQ(GCHRON_ERR_INVALID, gchron_format_compile_utf16(units(pattern), 1,
      nullptr, nullptr, nullptr, nullptr));
}

TEST(FormatUtf16, ANamedFormatInUtcIsWrittenInUtc) {
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  const GCHRON_Instant instant = at_millis(SAMPLE);
  uint16_t buffer[64];
  GCHRON_FormatOutput out{};
  out.units = buffer;
  out.unit_capacity = 64;
  ASSERT_EQ(GCHRON_OK, gchron_format_instant_utf16(
      gchron_format_named(GCHRON_NAMED_HTTP), &instant, zone, nullptr, &out,
      nullptr));
  EXPECT_EQ(Text(u"Sat, 05 Sep 2026 19:04:09 GMT"),
      Text(buffer, buffer + out.unit_count));
}

/*--------------------------------------------------------------------------*
 * What a call uses
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, CompilingSurvivesEveryAllocationFailing) {
  const Text pattern = u"y-MM-dd '\u5E74' h:mm:ss a EEEE MMMM z O 'text'";
  int failures = 0;
  for (int grants = 0; grants < 64; ++grants) {
    gchrontest::FailingAllocator allocator(grants);
    GCHRON_Format * format = nullptr;
    const GCHRON_Result result = gchron_format_compile_utf16(units(pattern),
        pattern.size(), nullptr, allocator.get(), &format, nullptr);
    if (!allocator.refused()) {
      EXPECT_EQ(GCHRON_OK, result);
      gchron_format_destroy(format);
      EXPECT_GE(failures, 3);
      return;
    }
    failures += 1;
    EXPECT_EQ(GCHRON_ERR_OOM, result) << grants;
    EXPECT_EQ(nullptr, format);
  }
  FAIL() << "the pattern never compiled";
}

#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) \
    && !defined(__SANITIZE_THREAD__)

/** Everything a pattern can ask for that needs work, at the longest it goes. */
Text heavy_pattern() {
  Text pattern;
  while (pattern.size() + 6 <= GCHRON_PATTERN_UNITS_MAX) {
    pattern += u"vvvvBw";
  }
  return pattern;
}

/**
 * Run something on a painted stack, and say how far below its caller's frame
 * it reached. The thread's own start and end are deeper than nothing, so an
 * empty function measures those.
 */
size_t stack_used(const std::function<void()> & work) {
  struct Job {
    const std::function<void()> * work;
    unsigned char * entered;
  } job{ &work, nullptr };
  constexpr size_t SIZE = 1u << 20;
  std::vector<unsigned char> memory(SIZE + 4096);
  unsigned char * base = memory.data()
      + (4096 - reinterpret_cast<uintptr_t>(memory.data()) % 4096);
  std::memset(base, 0xA5, SIZE);
  pthread_attr_t attr;
  pthread_t thread;
  EXPECT_EQ(0, pthread_attr_init(&attr));
  EXPECT_EQ(0, pthread_attr_setstack(&attr, base, SIZE));
  EXPECT_EQ(0, pthread_create(&thread, &attr, [](void * arg) -> void * {
    Job * self = static_cast<Job *>(arg);
    self->entered = static_cast<unsigned char *>(__builtin_frame_address(0));
    (*self->work)();
    return nullptr;
  }, &job));
  EXPECT_EQ(0, pthread_join(thread, nullptr));
  pthread_attr_destroy(&attr);
  size_t untouched = 0;
  while (untouched < SIZE && base[untouched] == 0xA5) {
    ++untouched;
  }
  return static_cast<size_t>(job.entered - (base + untouched));
}

TEST(FormatUtf16, TheStackUsedIsWhatTheHeaderSays) {
  // The measure reads the whole of a stack it painted, which Valgrind reports
  // as reads below the stack pointer.
  if (RUNNING_ON_VALGRIND) {
    GTEST_SKIP() << "stack painting cannot run under Valgrind";
  }
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  const Text pattern = heavy_pattern();
  const GCHRON_Instant instant = at_millis(SAMPLE);
  const GCHRON_Calendar calendar = lunar_calendar();
  lunar_fields = {};
  lunar_fields.month = 6;
  lunar_fields.month_form = GCHRON_MONTH_LEAP;
  // A provider with no frame to speak of, so that the library's is measured,
  // and that fills the scratch space it is given, so that all of it is.
  GCHRON_Names filling = *gchron_names_english();
  filling.name = [](const GCHRON_Names *, const GCHRON_NameQuery * query,
      uint16_t * scratch, GCHRON_NameText * answer) {
    static const uint16_t HOURS[] = { '+', 'H', ':', 'm', ';', '-', 'H', ':',
      'm' };
    std::memset(scratch, 0, GCHRON_NAME_MAX * sizeof(*scratch));
    scratch[0] = '{';
    scratch[1] = '0';
    scratch[2] = '}';
    answer->units = scratch;
    answer->length = 3;
    if (query->field == GCHRON_NAME_FIELD_GMT_HOURS) {
      answer->units = HOURS;
      answer->length = 9;
    }
    return query->field == GCHRON_NAME_FIELD_GMT_FORMAT
        || query->field == GCHRON_NAME_FIELD_GMT_HOURS
        || query->field == GCHRON_NAME_FIELD_MONTH
        || query->field == GCHRON_NAME_FIELD_MONTH_PATTERN
        || query->field == GCHRON_NAME_FIELD_DAY_PERIOD;
  };
  GCHRON_FormatContext leaping{};
  leaping.names = &filling;
  leaping.calendar = &calendar;
  const Text months(5, u'M');
  std::vector<uint16_t> buffer(8192);
  GCHRON_FormatOutput out{};
  out.units = buffer.data();
  out.unit_capacity = buffer.size();
  GCHRON_Format * format = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_format_compile_utf16(units(pattern),
      pattern.size(), nullptr, nullptr, &format, nullptr));

  // Resolve every symbol before measuring; the dynamic linker's own frames
  // are not this library's.
  GCHRON_Result compiled = GCHRON_ERR_INTERNAL;
  GCHRON_Result one_shot = GCHRON_ERR_INTERNAL;
  const auto run_compiled = [&] {
    compiled = gchron_format_instant_utf16(format, &instant, zone, &leaping,
        &out, nullptr);
  };
  const auto run_one_shot = [&] {
    one_shot = gchron_format_pattern_utf16(units(pattern), pattern.size(),
        &instant, zone, &leaping, &out, nullptr);
  };
  GCHRON_Result leap_month = GCHRON_ERR_INTERNAL;
  const auto run_leap_month = [&] {
    leap_month = gchron_format_pattern_utf16(units(months), months.size(),
        &instant, zone, &leaping, &out, nullptr);
  };
  run_compiled();
  run_one_shot();
  run_leap_month();
  const size_t idle = stack_used([] {});
  const size_t for_compiled = stack_used(run_compiled);
  const size_t for_one_shot = stack_used(run_one_shot);
  const size_t for_leap_month = stack_used(run_leap_month);
  EXPECT_EQ(GCHRON_OK, compiled);
  EXPECT_EQ(GCHRON_OK, one_shot);
  EXPECT_EQ(GCHRON_OK, leap_month);
  EXPECT_LT(for_leap_month, 12288u);
  EXPECT_GT(for_compiled, idle); // it measured something
  EXPECT_LT(for_compiled, 4096u);
  EXPECT_LT(for_one_shot, 12288u);
  std::printf("stack: %zu compiled, %zu one-shot, %zu a leap month, %zu "
      "nothing\n", for_compiled, for_one_shot, for_leap_month, idle);
  gchron_format_destroy(format);
}

#endif

/*--------------------------------------------------------------------------*
 * Reading, with a provider
 *--------------------------------------------------------------------------*/

TEST(FormatUtf16, NamesOutsideAsciiReadBack) {
  Provider names([](const GCHRON_NameQuery & query, Text & out) {
    static const char16_t * const MONTHS[] = { u"", u"\u044F\u043D\u0432",
      u"\u0444\u0435\u0432", u"\u043C\u0430\u0440", u"\u0430\u043F\u0440" };
    if (query.field == GCHRON_NAME_FIELD_MONTH && query.index <= 4) {
      out = MONTHS[query.index];
      if (query.context == GCHRON_NAME_FORMAT) {
        out += u"\U0001F600"; // the two contexts differ, and one is astral
      }
      return true;
    }
    return false;
  });
  GCHRON_FormatContext context{};
  context.names = &names.names;
  GCHRON_PatternContext reading{};
  reading.names = &names.names;
  const GCHRON_DateTime dt = gchrontest::datetime(2026, 3, 9, 0, 0, 0);
  for (const char * pattern : { "d MMM y", "d LLLL y" }) {
    GCHRON_Format * format = nullptr;
    ASSERT_EQ(GCHRON_OK, gchron_format_compile(pattern, strlen(pattern),
        GCHRON_FORMAT_LDML, nullptr, nullptr, &format, nullptr));
    char buffer[64];
    size_t length = 0;
    GCHRON_ParsedFields fields{};
    ASSERT_EQ(GCHRON_OK, gchron_format_datetime(format, &dt, &context, buffer,
        sizeof(buffer), &length));
    EXPECT_EQ(GCHRON_OK, gchron_format_parse(format, buffer, length, &reading,
        &fields, nullptr)) << pattern;
    EXPECT_EQ(3, fields.month) << pattern;
    EXPECT_EQ(2026, fields.year) << pattern;
    gchron_format_destroy(format);
  }
}

TEST(FormatUtf16, ALetterThatDoesNotNameOneValueIsNotReadBack) {
  for (const char * pattern : { "z", "v", "V", "VVV", "VVVV", "b", "B", "r",
           "U" }) {
    GCHRON_Format * format = nullptr;
    GCHRON_Error err{};
    ASSERT_EQ(GCHRON_OK, gchron_format_compile(pattern, strlen(pattern),
        GCHRON_FORMAT_LDML, nullptr, nullptr, &format, nullptr));
    EXPECT_EQ(GCHRON_ERR_UNSUPPORTED,
        gchron_format_is_invertible(format, &err)) << pattern;
    EXPECT_EQ(GCHRON_DIAG_PATTERN_NOT_INVERTIBLE, err.diag) << pattern;
    gchron_format_destroy(format);
  }
}

/** `g` counts as TR35's example does, and is read back as it is written. */
TEST(FormatUtf16, TheJulianDayNumberTurnsAtLocalMidnight) {
  EXPECT_EQ(Text(u"2440588"), write(u"g", at_millis(0)).text);
  EXPECT_EQ(Text(u"2440587"), write(u"g", at_millis(-1)).text);
  EXPECT_EQ(Text(u"2461289"), write(u"g", at_millis(SAMPLE)).text);
  GCHRON_Format * format = nullptr;
  ASSERT_EQ(GCHRON_OK, gchron_format_compile("g", 1, GCHRON_FORMAT_LDML,
      nullptr, nullptr, &format, nullptr));
  GCHRON_ParsedFields fields{};
  GCHRON_PatternContext reading{};
  GCHRON_Date date{};
  // TR35's example number.
  ASSERT_EQ(GCHRON_OK, gchron_format_parse(format, "2451334", 7, &reading,
      &fields, nullptr));
  ASSERT_EQ(GCHRON_OK,
      gchron_parsed_to_date(&fields, &reading, &date, nullptr));
  EXPECT_EQ(1999, date.year);
  EXPECT_EQ(6, date.month);
  EXPECT_EQ(4, date.day);
  gchron_format_destroy(format);
}

/** A year before year 0 keeps its own last two digits, and its sign. */
TEST(FormatUtf16, TwoDigitsOfANegativeWeekYearAreItsOwn) {
  EXPECT_EQ(Text(u"-82 1"),
      write(u"YY w", at_millis(-90000000000000)).text);
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
