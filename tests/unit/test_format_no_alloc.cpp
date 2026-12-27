/**
 * @file
 *
 * That formatting into UTF-16 allocates nothing.
 *
 * In a program of its own, because counting means replacing malloc(), and a
 * program that has done that is one Valgrind and the sanitizers see less of.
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
#include <string>

#include "test_helpers.h"

#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) \
    && !defined(__SANITIZE_THREAD__)
#define COUNTS_ALLOCATIONS 1

static size_t allocations = 0;

extern "C" {
void * __libc_malloc(size_t size);
void * __libc_calloc(size_t count, size_t size);
void * __libc_realloc(void * block, size_t size);
void __libc_free(void * block);

void * malloc(size_t size) {
  allocations += 1;
  return __libc_malloc(size);
}
void * calloc(size_t count, size_t size) {
  allocations += 1;
  return __libc_calloc(count, size);
}
void * realloc(void * block, size_t size) {
  allocations += 1;
  return __libc_realloc(block, size);
}
void free(void * block) {
  __libc_free(block);
}
}
#else
#define COUNTS_ALLOCATIONS 0
static size_t allocations = 0;
#endif

namespace {

TEST(FormatNoAlloc, FormattingAPatternAllocatesNothing) {
  // Valgrind puts its own allocator over the counting one, so nothing is seen.
  if (RUNNING_ON_VALGRIND) {
    GTEST_SKIP() << "allocation counting cannot run under Valgrind";
  }
  gchrontest::ZoneDb db;
  const GCHRON_Zone * zone = nullptr;
  ASSERT_EQ(GCHRON_OK,
      gchron_zonedb_zone(db.get(), "America/New_York", &zone));
  // The longest pattern there may be, every kind of work in it.
  std::u16string pattern = u"y-MM-dd h:mm:ss a 'text' EEEE MMMM OOOO ";
  while (pattern.size() + 6 <= GCHRON_PATTERN_UNITS_MAX) {
    pattern += u"vvvvBw";
  }
  const uint16_t * const text =
      reinterpret_cast<const uint16_t *>(pattern.data());
  GCHRON_Instant instant{};
  ASSERT_EQ(GCHRON_OK, gchron_instant_from_unix_millis(1788635049123,
      &instant));
  static uint16_t units[8192];
  static GCHRON_FormatPart parts[GCHRON_PATTERN_UNITS_MAX];
  GCHRON_FormatOutput out{};
  out.units = units;
  out.unit_capacity = 8192;
  out.parts = parts;
  out.part_capacity = GCHRON_PATTERN_UNITS_MAX;

  size_t before = allocations;
  GCHRON_Result result = gchron_format_pattern_utf16(text, pattern.size(),
      &instant, zone, nullptr, &out, nullptr);
  size_t made = allocations - before;
  EXPECT_EQ(GCHRON_OK, result);
  EXPECT_EQ(0u, made);

  // The count does see this library allocate, when it does.
  GCHRON_Format * format = nullptr;
  before = allocations;
  result = gchron_format_compile_utf16(text, pattern.size(), nullptr, nullptr,
      &format, nullptr);
  made = allocations - before;
  ASSERT_EQ(GCHRON_OK, result);
#if COUNTS_ALLOCATIONS
  EXPECT_NE(0u, made);
#endif

  before = allocations;
  result = gchron_format_instant_utf16(format, &instant, zone, nullptr, &out,
      nullptr);
  made = allocations - before;
  EXPECT_EQ(GCHRON_OK, result);
  EXPECT_EQ(0u, made);
  gchron_format_destroy(format);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
