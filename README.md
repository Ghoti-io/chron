# Ghoti.io Chron

Dates, times, time zones and durations for C. Read a timestamp, show it in
another time zone, add a month, find the last Friday, or turn a time from
Excel, ZIP or Windows into something you can use. When a question has no single
answer, such as a time that the clocks skipped, Chron says so instead of
guessing.

It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

**Contents:** [A first look](#a-first-look) · [Get it](#get-it) · [Which type do I want?](#which-type-do-i-want) · [What's in the box](#whats-in-the-box) · [More examples](#more-examples) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Chron](#working-on-chron)

## A first look

This program, `show.c`, reads a timestamp and prints when that is in Tokyo:

```c
#include <ghoti.io/chron/chron.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  const char * text = "2026-03-08T18:30:00Z";
  const char * pattern = "EEEE, d MMMM uuuu 'at' HH:mm";

  GCHRON_OffsetDateTime parsed;
  GCHRON_Error error = {0};
  if (gchron_parse_rfc3339_date_time(text, strlen(text), NULL, &parsed, NULL,
          &error) != GCHRON_OK) {
    fprintf(stderr, "%s at byte %zu\n", error.message, error.offset);
    return 1;
  }

  GCHRON_ZoneDb * zones = NULL;      // Owns every zone you get from it.
  const GCHRON_Zone * tokyo = NULL;
  GCHRON_Format * format = NULL;
  GCHRON_Instant instant;
  GCHRON_ZonedDateTime there;
  char out[64];

  GCHRON_Result result = gchron_zonedb_default(NULL, NULL, &zones);
  if (result == GCHRON_OK) {
    result = gchron_zonedb_zone(zones, "Asia/Tokyo", &tokyo);
  }
  if (result == GCHRON_OK) {
    result = gchron_offset_to_instant(&parsed, &instant);
  }
  if (result == GCHRON_OK) {
    result = gchron_zoned_from_instant(instant, tokyo, &there);
  }
  if (result == GCHRON_OK) {
    result = gchron_format_compile(pattern, strlen(pattern),
        GCHRON_FORMAT_LDML, NULL, NULL, &format, NULL);
  }
  if (result == GCHRON_OK) {
    size_t length = 0;
    result = gchron_format_zoned(format, &there, NULL, out, sizeof(out),
        &length);
  }

  if (result == GCHRON_OK) {
    printf("%s\n", out);
  }
  else {
    fprintf(stderr, "%s\n", gchron_result_string(result));
  }

  gchron_format_destroy(format);
  gchron_zonedb_destroy(zones);
  return result == GCHRON_OK ? 0 : 1;
}
```

It prints `Monday, 9 March 2026 at 03:30`.

## Get it

Chron comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries, then compile your program with:

```bash
cc -o show show.c $(pkg-config --cflags --libs ghoti.io-chron-0)
```

The suite's "Use a library in your program" section covers the setup this
command needs.

## Which type do I want?

| Type | What it holds | Use it for |
| --- | --- | --- |
| `GCHRON_Instant` | A moment, the same everywhere: seconds and nanoseconds since 1970 | Logs, "created at", comparing |
| `GCHRON_Date`, `GCHRON_Time`, `GCHRON_DateTime` | What a calendar and a wall clock show, with no place attached | Birthdays, opening hours |
| `GCHRON_OffsetDateTime` | A date and time with its offset, such as `-05:00` | What a timestamp says |
| `GCHRON_ZonedDateTime` | A moment in a named place | Meetings, calendars |
| `GCHRON_Duration` | An amount of time: "1 month and 3 days" | Adding and subtracting |

The types are different on purpose. To turn a wall-clock time into a moment you
must say where the clock is.

## What's in the box

The headers live under `<ghoti.io/chron/...>`.
[`chron.h`](include/ghoti.io/chron/chron.h) includes them all.

| I want to... | Header |
| --- | --- |
| Work with dates: leap years, weekdays, week numbers, "third Tuesday" | [`civil.h`](include/ghoti.io/chron/civil.h) |
| Add months or days, or find the time between two dates | [`duration.h`](include/ghoti.io/chron/duration.h) |
| Work with moments and Unix time | [`instant.h`](include/ghoti.io/chron/instant.h) |
| Find out what time it is, or time something | [`clock.h`](include/ghoti.io/chron/clock.h) |
| Read and write RFC 3339, ISO 8601 durations and intervals, TOML and YAML dates | [`parse.h`](include/ghoti.io/chron/parse.h) |
| Look up a time zone and when its clocks change | [`zone.h`](include/ghoti.io/chron/zone.h) |
| Do arithmetic in a time zone | [`zoned.h`](include/ghoti.io/chron/zoned.h) |
| Print or read dates with a pattern, `strftime` codes, or HTTP and email dates | [`format.h`](include/ghoti.io/chron/format.h) |
| Read and write dates the way JavaScript's `Date` does | [`ecmascript.h`](include/ghoti.io/chron/ecmascript.h) |
| Convert Excel, ZIP, NTP, Windows and other timestamps | [`interop.h`](include/ghoti.io/chron/interop.h) |
| Use the Julian calendar, or define my own | [`calendar.h`](include/ghoti.io/chron/calendar.h) |
| Count leap seconds | [`leap.h`](include/ghoti.io/chron/leap.h) |

## More examples

### Add a month

January 31 plus one month has no exact answer. You choose: refuse, or use the
last day of the month.

```c
#include <ghoti.io/chron/duration.h>
#include <stdio.h>

int main(void) {
  GCHRON_Date start = {.year = 2026, .month = 1, .day = 31};
  GCHRON_Duration month = {.months = 1};
  GCHRON_Date due;

  // NULL is the ordinary (Gregorian) calendar.
  if (gchron_date_add(&start, &month, NULL, GCHRON_OVERFLOW_CONSTRAIN, &due)
      != GCHRON_OK) {
    return 1;
  }

  printf("%d-%02d-%02d\n", (int)due.year, due.month, due.day);
  return 0;
}
```

It prints `2026-02-28`. With `GCHRON_OVERFLOW_REJECT` the call would fail.

### Handle a time that never happened

In New York, the clocks jumped from 02:00 to 03:00 on March 8, 2026.

```c
#include <ghoti.io/chron/zoned.h>
#include <stdio.h>

int main(void) {
  GCHRON_ZoneDb * zones = NULL;
  const GCHRON_Zone * new_york = NULL;
  if (gchron_zonedb_default(NULL, NULL, &zones) != GCHRON_OK) {
    return 1;
  }
  if (gchron_zonedb_zone(zones, "America/New_York", &new_york) != GCHRON_OK) {
    gchron_zonedb_destroy(zones);
    return 1;
  }

  GCHRON_DateTime wall = {{2026, 3, 8}, {2, 30, 0, 0}};
  GCHRON_ZonedDateTime when;
  GCHRON_Result result =
      gchron_zoned_from_civil(wall, new_york, GCHRON_RESOLVE_REJECT, &when);
  if (result == GCHRON_ERR_GAP) {
    printf("02:30 was skipped\n");

    // Move it forward by the hour that was skipped.
    GCHRON_DateTime moved;
    if (gchron_zoned_from_civil(wall, new_york, GCHRON_RESOLVE_COMPATIBLE,
            &when) == GCHRON_OK
        && gchron_zoned_to_civil(&when, &moved) == GCHRON_OK) {
      printf("using %02d:%02d\n", moved.time.hour, moved.time.minute);
    }
  }

  gchron_zonedb_destroy(zones);
  return 0;
}
```

It prints `02:30 was skipped`, then `using 03:30`. A time that happens twice, when
the clocks go back, is `GCHRON_ERR_AMBIGUOUS`.

[`examples/timestamp.c`](examples/timestamp.c) prints everything Chron knows
about one timestamp.

## Good to know

- **`NULL` options are strict.** A leap second (`23:59:60`) and a fraction finer
  than a nanosecond are errors until you choose another rule in
  `GCHRON_ParseOptions`.
- **The zone database owns its zones.** Create it once, keep it, and destroy it
  last. Threads can share it.
- **You supply the output buffer.** If it is too small you get
  `GCHRON_ERR_LIMIT` and the length the text needs. Headers define the sizes for
  the standard formats, such as `GCHRON_RFC3339_DATE_TIME_MAX`.
- **Errors need no freeing.** They carry a message and the position in the text.
- **Years count from 0 and Monday is day 1.** Year 0 is 1 BCE. Months are 1 to
  12.
- **Moments ignore leap seconds,** just as Unix time does: every day is 86,400
  seconds. Only `leap.h` counts them.
- **Patterns print English names.** For other languages, supply your own names
  through `GCHRON_Names`.

## Learn more

- [Text formats](documentation/text-formats.md): exactly what each format
  accepts and writes
- [Design](documentation/design.md): how time zones, calendars and durations
  work here, and why

For the full reference, run `make docs` and open `docs/html/index.html`.

## Platforms and status

Chron has not had its first release, so its API can still change.

| Platform | State |
| --- | --- |
| Linux | The main platform, tested with every change |
| Windows | Has run on Windows 11, built with MinGW; tested less often than Linux. Finding the computer's own time zone has since been rewritten, and that part has only been run under Wine |
| macOS | Has build support, but no confirmed test results |

Time zones come from the operating system. Chron also carries a copy, which it
uses where the system has none, as on Windows, or where its own copy is newer.

## Working on Chron

Chron needs [CUtil](https://github.com/Ghoti-io/cutil), for memory allocation,
locks and files. The suite installs it for you. The build also needs Python 3
and the system's time zone files, to make the built-in copy. The tests need
[GoogleTest](https://github.com/google/googletest), and the fuzzers need Clang.

From the directory that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
make -C libs/chron test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests |
| `make test-asan` | Runs them with memory and undefined-behavior checks |
| `make check-oracles` | Compares the results with ICU, Python and JavaScript engines |
| `make embed-tzdata` | Rebuilds the built-in time zones from this machine's files |
| `make fuzz` | Builds and runs the fuzzers |
| `make help` | Lists everything else |

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
