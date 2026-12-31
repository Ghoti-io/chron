# Design

This page is the design: the types, the rules, and why they are shaped
that way. The behaviour it describes is what the library implements. The
grammars are in [text-formats.md](text-formats.md).

`chron` is the suite's time library: instants, civil dates and times, time
zones, calendars, durations, and the parsing and formatting of all of them. It
exists because five libraries in this suite need time and none of them should
own it: `text` (YAML's `!!timestamp`, TOML's four date-time types, JSON
Schema's `format` keywords), `ctang` (a template language has to print and
compute dates), `compress` and `image` (gzip, zip, PNG `tIME` and EXIF all
carry timestamps in different encodings), and any game built on `cjelly`,
which will want a calendar the real world never had.

The name is the whole word. The prefix is `GCHRON_` / `gchron_`, which
collides with no prefix in the suite and is not one letter away from
`gmtime`.

---

## 1. What the library is for

The brief is a correct, cross-platform, dependency-free C library for time
that an enterprise can build on and that the rest of this suite can use
without thinking. Each word is a mechanism:

| Property | Mechanism |
| --- | --- |
| **Correct** | Absolute time and civil time are different types and the conversion between them is a function that can fail (§3). Every policy enum's zero value refuses rather than guesses (§3.7). The arithmetic is integer, checked, and returns a result code (§7). Every rule is checked against an outside reference - `zdump`, glibc's `tzset`, Python's `zoneinfo`, ICU, the published calendar tables - never against this library's own opinion (§12). |
| **Cross-platform** | Civil time, instants and the named grammars touch no operating-system API and behave identically everywhere by construction. The two places that do touch the OS - the clock and the zone-file loader - are one file each, with its Windows branch marked in the source. |
| **Dependency-free** | The only link dependency is `cutil`, for the allocator, checked size math, a mutex, path joining and whole-file reading. Time-zone data comes from the operating system's `zoneinfo` directory or from a table the build generates from the IANA source; ICU is used as an *oracle* in the tests and is never linked (§12). |
| **Enterprise-ready** | No global state: no `TZ` read the caller did not ask for, no `tzset()`, no static return buffers, no hidden "system default zone" (§3.8). "Now" is injectable, so anything that depends on it is testable (§9). The data that answered a question - the tzdata version, the leap table's expiry - is queryable, because "which rules produced this timestamp" is an audit question (§6.6). |
| **Useful** | The first consumers exist today and their exact needs are enumerated in §11. Named formats exist so that nobody types `YYYY` when they meant `yyyy` (§8.4). The encodings other systems use - `FILETIME`, NTP, Excel serials, DOS timestamps - are converted by name, each with its classic defect documented (§10). |

### 1.1 The shape is borrowed, deliberately

Joda-Time, `java.time`, Noda Time, JavaScript's Temporal and Rust's `jiff`
converged, over twenty years and several public post-mortems, on the same
small set of types and the same handful of rules. The convergence is the
design. Where this document departs from it, the departure is marked and
argued. Where it does not, the reader can assume the reason is the one those
libraries' authors gave, and the references at the end say where.

### 1.2 The threat model

Three of the inputs are untrusted:

- **A TZif file** is a binary format read from disk. A corrupt or hostile one
  must produce `GCHRON_ERR_CORRUPT` or `GCHRON_ERR_LIMIT`, never a crash and
  never a zone that silently answers wrongly. It is fuzzed.
- **A POSIX TZ string** (`EST5EDT,M3.2.0,M11.1.0`) is a small grammar that
  arrives in the footer of every modern TZif file and in the `TZ` environment
  variable. It is fuzzed.
- **A date string** from a document is the input `text` will hand this
  library thousands of times per file. Every parser here is bounded by input
  length and is fuzzed.

A fourth is untrusted in a different way: **a format pattern** is usually
written by the programmer, but in `ctang` it comes from a template, and a
template may come from a user. The format compiler is bounded and fuzzed for
the same reason `regex` bounds its pattern parser.

---

## 2. Mistakes this library exists not to repeat

The suite's convention is that a rule names the defect it prevents. Time has
a longer list of famous defects than any other domain a library here covers,
so the list comes first, and the rest of the design refers back to it by row.

| # | The mistake | Where it happened | What `chron` does instead |
| --- | --- | --- | --- |
| M1 | One type for "a point in time" and "a wall-clock reading" | C `struct tm` + `mktime`; JS `Date`; Python naive `datetime` | Separate types (§3). Converting a civil reading to an instant is a function that takes a zone and a policy and can fail with `GAP` or `AMBIGUOUS`. |
| M2 | Global mutable time-zone state | `tzset()`, `TZ`, `localtime()`; Java `TimeZone.setDefault()`; Python `time.tzset()` | No process-wide zone. Every zoned operation takes a zone handle. Reading `TZ` or `/etc/localtime` is an explicit call (§6.5). |
| M3 | A static buffer returned to the caller | `localtime()`, `gmtime()`, `asctime()`, `ctime()` | Value types written to caller-owned storage. |
| M4 | A tri-state `is_dst` flag as the disambiguator | `tm_isdst` (positive, zero, negative = "you figure it out") | An explicit `GCHRON_Resolve` policy on every civil-to-instant conversion (§6.4), and the offset itself in the result. |
| M5 | Floating-point seconds | JS `Date` (ms as double), Python `time.time()`, Ruby | `int64_t` seconds + `int32_t` nanoseconds. No `double` in any core type. A lossy `as_double` accessor exists and says so in its name. |
| M6 | 32-bit seconds | `time_t` on 32-bit ABIs; 2038 | 64-bit seconds everywhere, including the interop conversions that read 32-bit fields (§10). |
| M7 | Zero-based months, 1900-based years, Sunday-is-zero in one API and Monday-is-one in the next | Java `Date.getYear()`, JS `getMonth()`, `struct tm`, `strftime %w` vs `%u` | Months are 1-12, years are astronomical, day-of-week is ISO 8601 (Monday = 1, Sunday = 7) in every type and function. Other numberings exist only as format letters (§8). |
| M8 | Week-based year mistaken for the calendar year | Java/ICU `YYYY` vs `yyyy`; every New Year's Eve outage that resulted | The LDML letters are kept because ICU is the oracle, but the named formats (§8.4) are the recommended route and the compiler warns on `YYYY` without a week letter beside it. |
| M9 | Calendar units and exact units in one bag with no rule | ISO 8601 durations as everyone parses them | A duration carries both kinds of unit, and the *operation* decides: adding a month to an instant is `GCHRON_ERR_INVALID` (§4). |
| M10 | Silent month-end clamping, or silent rejection, with no way to choose | `Jan 31 + 1 month` in every library, differently | `GCHRON_Overflow` policy on every calendar addition; zero is `REJECT` (§4.3). |
| M11 | "Start of day" is midnight | Every `setHours(0,0,0,0)` in a zone where midnight did not exist that day (America/Sao_Paulo, 2018-11-04) | `gchron_zoned_start_of_day()` is a zone-aware function, not a field assignment (§6.4). |
| M12 | Zone abbreviations treated as identifiers | Parsing `CST` (China, Cuba, Central) or `IST` (India, Israel, Ireland) | Abbreviations are output-only. No parser here accepts one as a zone. |
| M13 | The zone name lost at serialisation | RFC 3339 carries only an offset, so `2026-03-08T01:30-05:00` cannot say it meant New York | RFC 9557's `[America/New_York]` suffix is parsed and written (§8.1). |
| M14 | `-00:00` treated as `Z` | `java.time`, most parsers | RFC 3339 §4.3 gives `-00:00` a meaning: *offset unknown*. It is preserved as a flag (§3.4). |
| M15 | Leap seconds either crash the parser or vanish | Python and `java.time` reject `:60`; Temporal clamps it silently | A `GCHRON_Leap` policy with four levels; the default refuses; the flag survives; a separate module does TAI properly (§5). |
| M16 | Comparing offset date-times by their fields | Java's `equals` vs `isEqual` confusion | Two functions with different names: `_compare` orders by instant, `_identical` compares every field (§7.4). |
| M17 | Excel's 1900 leap year, NTP's 2036 era, DOS local time, FILETIME's 1601 epoch, each rediscovered by each program | Everyone converting a file timestamp | An interop module with one function per encoding and the defect documented on each (§10). |
| M18 | "Now" called from inside the library | Two-digit-year rules in HTTP dates; "is this certificate valid"; anything untestable | `GCHRON_Clock` is a parameter (§9). Nothing in the library calls the OS clock unless handed a clock that does. |
| M19 | A calendar the library did not anticipate is impossible | ICU's closed set; `java.time`'s `Chronology` needing a JAR | `GCHRON_Calendar` is a public vtable, and a tabular calendar needs no code at all (§5). |
| M20 | Years capped at four digits | ISO 8601's basic form; many parsers | Nine-digit astronomical years, the ISO 8601 expanded representation on input and output (§3.2). |
| M21 | The proleptic Gregorian calendar applied to dates before it existed, with no way to say otherwise | Every "historical" date computed in a database | The Julian and the hybrid (cut-over) calendars, and the cut-over gap reported with the same `GAP` result as a DST gap (§5.3). |
| M22 | Precision silently truncated | Nanoseconds dropped to microseconds by a parser that could only hold six digits | A `GCHRON_Fraction` policy; zero is `REJECT`; TOML's "truncate" is a setting the TOML resolver chooses (§8.2). |
| M23 | The hidden monotonic reading | Go's `time.Time` carrying an invisible monotonic component that changes what `==` means | A monotonic reading is a `GCHRON_Tick`, not an instant, and only differences between ticks are meaningful (§9). |
| M24 | Undefined behaviour on overflow | Adding a large duration in any C library | Checked arithmetic via `cutil`'s `safemath.h`; `GCHRON_ERR_RANGE` (§7.1). |

---

## 3. The type system

The library splits by **what data a call needs**. That split is why `text`
can use this library without pulling in a single data file.

| What | Holds | Needs | Who uses it |
| --- | --- | --- | --- |
| Civil time | dates, times, day-of-week, weeks, epoch days; calendars | nothing | everyone |
| Instants and fixed offsets | instants, exact durations, fixed offsets, RFC 3339 / ISO 8601 text | nothing | `text`, `compress`, `image` |
| Named zones | DST transitions, the local zone, RFC 9557 | TZif files or the embedded table | `ctang`, applications |
| Presentation | month and day names, LDML patterns, `strftime` | a names provider (English is built in) | `ctang` |

A header that needs no data file does not include one that does, and
`make check-layering` fails the build if it does (§13).

### 3.1 Value types

All of these are plain structs, copyable, comparable through the functions
in §7.4, and allocate nothing. None contains a pointer except
`GCHRON_ZonedDateTime`, which borrows a zone (§6.3).

| Type | Fields | Invariant |
| --- | --- | --- |
| `GCHRON_Instant` | `int64_t sec; int32_t nsec` | Unix time (§5.1); `0 <= nsec < 1e9` |
| `GCHRON_Date` | `int32_t year; uint8_t month; uint8_t day` | proleptic Gregorian unless paired with a calendar (§5); a real date in that calendar |
| `GCHRON_Time` | `uint8_t hour, minute, second; int32_t nsec` | `hour < 24`, `second < 60` (§5.4 says what happens to `:60`) |
| `GCHRON_DateTime` | `GCHRON_Date date; GCHRON_Time time` | both invariants |
| `GCHRON_OffsetDateTime` | `GCHRON_DateTime civil; int32_t offset_sec; bool offset_unknown` | `-86400 < offset_sec < 86400` |
| `GCHRON_ZonedDateTime` | `GCHRON_Instant instant; const GCHRON_Zone * zone; int32_t offset_sec` | `offset_sec` is what the zone said for that instant; cached, never authoritative |
| `GCHRON_Duration` | §4 | all non-zero fields share a sign |
| `GCHRON_YearMonth`, `GCHRON_MonthDay` | as named | used for recurrence: "the 29th of February" is a `MonthDay`, not a `Date` |
| `GCHRON_Interval` | `GCHRON_Instant start, end` | half-open `[start, end)` |
| `GCHRON_Tick` | `int64_t nsec` | monotonic; §9 |

The offset is in **seconds**, not minutes, because the tzdb is: Europe/Amsterdam
kept local mean time at `+00:19:32` until 1937, and an offset type that
cannot hold that cannot round-trip the zone's own history.

`GCHRON_Instant` and `GCHRON_Duration` share their normalisation: the
nanosecond field is always in `[0, 1e9)` and the sign lives in the seconds.
`-1 ns` is `{-1, 999999999}`. This is `java.time`'s rule; it makes the
arithmetic uniform at the cost of a formatter having to think for a moment.

### 3.2 Year numbering and range

Years are **astronomical**: year 0 exists and is 1 BCE; year -1 is 2 BCE.
This is what ISO 8601 says and what every algorithm in the literature
assumes; "1 BCE" is a presentation of year 0, produced only by the era format
letters (§8).

The supported range is **years -999,999,999 to 999,999,999** in every
calendar, and `GCHRON_YEAR_MIN` / `GCHRON_YEAR_MAX` say so. Nine digits is
the ISO 8601 expanded representation with a sign, it is a few hundred times
wider than any date anyone has, and it is far inside what the arithmetic can
carry: the epoch-day count for the last supported year is about `3.7e11`, and
seconds about `3.2e16`, against an `int64_t` ceiling of `9.2e18`. The guard
band up to `INT32_MAX` is what lets `year + 1` inside a leap-year test never
overflow. The range is wide because the user who asked for it is writing a
game, and a game's calendar starts wherever it likes.

A value outside the range is `GCHRON_ERR_RANGE` at the point it would be
constructed, never a wrapped or clamped value.

### 3.3 The epoch day

The universal currency between calendars and between civil time and instants
is the **epoch day**: an `int64_t` count of days since 1970-01-01 in the
proleptic Gregorian calendar, day 0 inclusive. An instant's epoch day is
`floor(sec / 86400)`; a date's is what its calendar's `to_epoch_day` returns.

Two other day counts are conversions of it, provided because the literature
uses them and a caller porting a published algorithm should not have to
rederive the constants:

| Count | Epoch | 1970-01-01 is | Function |
| --- | --- | --- | --- |
| Julian Day Number | -4713-11-24 (proleptic Gregorian), noon | 2,440,588 | `gchron_epoch_day_to_jdn` |
| Rata Die (R.D.) | 0001-01-01, R.D. 1 | 719,163 | `gchron_epoch_day_to_rd` |

The JDN is the integer *civil* day; the astronomical Julian Date, which
starts at noon and has a fraction, is not a type here (§2 non-goals).

### 3.4 What `OffsetDateTime` remembers that `Instant` cannot

An `OffsetDateTime` is an instant plus the offset it was *written with*, and
two things about the writing are worth keeping:

- **`offset_unknown`** (M14). RFC 3339 §4.3: `-00:00` means the local offset
  is unknown; `Z` and `+00:00` mean it is known to be zero. A log line with
  `-00:00` in it is telling you something, and a library that rewrites it to
  `Z` on the way through has destroyed evidence. The flag is set by the
  parser, preserved by every operation that keeps the offset, and written
  back by the RFC 3339 formatter.
- **The offset itself**, which is why `gchron_offset_compare` orders by
  instant and `gchron_offset_identical` compares the fields too (M16).

### 3.5 What `ZonedDateTime` is

An instant and a zone. That is all it *is*; the cached `offset_sec` is a
convenience so that formatting does not re-run the transition search. The
civil reading is derived on demand. This is Temporal's model and the
opposite of Joda-Time's, where the zoned type held civil fields and the
arithmetic on them was where the DST bugs lived.

The consequence to know: **arithmetic on a zoned date-time is defined by the
unit** (§4.2). Adding one *day* keeps the wall-clock time and skips or repeats
an hour as the zone requires; adding twenty-four *hours* does not.

### 3.6 Text is not a type

There is no string-holding type. A parsed value is one of the structs above,
and the parse result carries the facts about the text that do not fit the
struct - a leap second was read, a fraction was truncated, a zone suffix
disagreed with the offset - in a `GCHRON_ParseInfo` the caller may ignore.

### 3.7 Zero is strict

Every policy enum in this library - `GCHRON_Resolve` (§6.4),
`GCHRON_Overflow` (§4.3), `GCHRON_Leap` (§5.4), `GCHRON_Fraction` (§8.2),
`GCHRON_ZoneConflict` (§8.1) - has `REJECT` as its **zero** value. An options
struct a caller zero-initialised and forgot a field of therefore *refuses*
the ambiguous case instead of guessing at it. The convenient behaviour is
always the one a caller has to ask for by name. This is the single rule that
most distinguishes a correctness-first time library from a convenient one,
and `tests/unit/test_policies.cpp` checks it for every enum by asserting that
each enum's constant named `_REJECT` is `0`.

### 3.8 No globals

The library holds no mutable process-wide state. The zone database is an
object the caller creates (§6.2). The clock is an object the caller passes
(§9). `TZ`, `TZDIR`, `/etc/localtime` and Windows' zone settings are read by
functions whose names say they read them, and by nothing else.

---

## 4. Durations

### 4.1 One type, two kinds of unit

`java.time` split calendar units (`Period`: years, months, days) from exact
units (`Duration`: seconds, nanoseconds) into two types, and the split was
correct about the semantics and wrong about the ergonomics: an ISO 8601
duration string `P1Y2M3DT4H5M6S` is neither, and every program that reads one
has to hand-combine two objects. Temporal kept the semantic distinction and
put it in the *operation* rather than the type, and that is what is adopted
here:

```c
typedef struct GCHRON_Duration {
  int64_t years, months, weeks, days;        /* calendar units */
  int64_t hours, minutes, seconds;           /* exact units    */
  int32_t nsec;
} GCHRON_Duration;
```

- **Calendar units** (`years`, `months`, `weeks`, `days`) have no fixed length.
  A day in a zone with a DST transition is 23 or 25 hours; a month is 28 to
  31 days; a year is 365 or 366. Applying one needs a calendar and, for a
  zoned value, a zone.
- **Exact units** (`hours` down to `nsec`) are SI. Applying one to an instant
  is addition.

The rules that follow (M9):

| Operation | Calendar units present? | Result |
| --- | --- | --- |
| `gchron_instant_add(instant, duration)` | yes | `GCHRON_ERR_INVALID` |
| `gchron_instant_add(instant, duration)` | no | addition |
| `gchron_datetime_add(civil, duration, calendar, overflow)` | either | calendar units first, then exact units, in civil space |
| `gchron_zoned_add(zoned, duration, resolve, overflow)` | either | calendar units in the zone's civil space, resolved by `resolve`; then exact units on the instant |

That last row is the one that matters: "tomorrow at the same time" is `+1 day`,
and "in twenty-four hours" is `+24 hours`, and on the day the clocks change
they are different instants. A library that gives the same answer to both has
picked one meaning for the caller.

**Sign.** Every non-zero field has the same sign, or the duration is invalid.
A duration of "one month minus one day" is not a duration; it is two
operations, and writing it as one is how `Jan 31 + P1M-1D` came to mean four
different things in four libraries.

### 4.2 Balancing is explicit

`90 minutes` and `1 hour 30 minutes` are the same exact duration and the
library never rewrites one as the other unless asked.
`gchron_duration_balance(d, largest_unit, relative_to)` carries fields into
larger units up to `largest_unit`, and a `largest_unit` at or above `days`
requires `relative_to` - a zoned or civil date-time - because the length of a
day is not otherwise known. Requesting `GCHRON_UNIT_DAY` with no `relative_to`
is `GCHRON_ERR_INVALID`, not "assume 24 hours".

### 4.3 Month-end overflow

`Jan 31 + 1 month` has no correct answer; it has a *chosen* one. Temporal's
two choices are adopted:

| `GCHRON_Overflow` | `Jan 31 + P1M` | `Feb 29 + P1Y` |
| --- | --- | --- |
| `GCHRON_OVERFLOW_REJECT` (0) | `GCHRON_ERR_RANGE` | `GCHRON_ERR_RANGE` |
| `GCHRON_OVERFLOW_CONSTRAIN` | Feb 28 or 29 | Feb 28 |

And the consequence is stated once, here, and again in the header:
**calendar-unit arithmetic is neither associative nor commutative.**
`Jan 31 + P1M + P1M` is Mar 28 under `CONSTRAIN`; `Jan 31 + P2M` is Mar 31. A
caller who needs a stable "same day next month" keeps the `MonthDay` and
re-derives the date.

### 4.4 Differences

`gchron_*_until(a, b, largest_unit, rounding)` produces the duration from `a`
to `b` expressed with fields no larger than `largest_unit`, and for calendar
units it walks the calendar forward from `a` - so `Jan 31 until Mar 1` in
months is `1 month 1 day`, not `1 month -2 days`, and `until(a, b)` is not the
negation of `until(b, a)`. That asymmetry is real and is documented rather than
hidden by symmetrising.

### 4.5 Text

ISO 8601 durations (`P1Y2M3DT4H5M6.5S`, `P3W`, `PT0S`), both directions, with
the fraction permitted on the smallest present unit only, as the standard
says. `-P1D` and `P-1D` are both accepted on input (the second is ISO
8601-2), and only `-P1D` is produced.

**RFC 3339 Appendix A's duration grammar is a different, stricter grammar,
and has its own function.** An earlier draft of this page said the two were
the same; the JSON-Schema-Test-Suite's vectors say otherwise, and they are
right. Appendix A permits no sign and no fraction, and its productions
*nest*:

```
dur-second = 1*DIGIT "S"
dur-minute = 1*DIGIT "M" [dur-second]
dur-hour   = 1*DIGIT "H" [dur-minute]
dur-time   = "T" (dur-hour / dur-minute / dur-second)
dur-day    = 1*DIGIT "D"
dur-week   = 1*DIGIT "W"
dur-month  = 1*DIGIT "M" [dur-day]
dur-year   = 1*DIGIT "Y" [dur-month]
dur-date   = (dur-day / dur-month / dur-year) [dur-time]
duration   = "P" (dur-date / dur-time / dur-week)
```

so `P1Y2M` and `P1M2D` are durations and `P1Y2D` is not, and `PT1M2S` is and
`PT1H2S` is not. A parser written as "read numbers and unit letters until they
run out" accepts all four, which is how a JSON Schema `format` check comes to
pass text no other implementation accepts. `gchron_parse_rfc3339_duration` is
Appendix A; `gchron_parse_iso8601_duration` will be the permissive one.

The two grammars also disagree about what a number too large to hold means.
Appendix A's `P999999999999999999999999D` *is* a duration - the suite says
it is valid - and no `int64_t` holds it, so the parser returns
`GCHRON_ERR_RANGE`, and a caller performing a `format` check treats that as a
pass while a caller wanting the value does not. That is exactly the split §7.2
gives the code, and it is why `format` and value conversion can honestly
disagree about one string.

JSON Schema's `format: duration` names Appendix A, and the
JSON-Schema-Test-Suite's optional duration vectors are the first oracle (§12).

---

## 5. Calendars, and the shape of time

### 5.1 The instant is Unix time, and that is a decision about leap seconds

`GCHRON_Instant` counts seconds since 1970-01-01T00:00:00Z **with every day
86,400 seconds long**. That is POSIX time, and it means the 27 leap seconds UTC
has inserted since 1972 are not in the count: the instant `{1483228799, 0}` is
both 2016-12-31T23:59:59Z and the leap second 23:59:60Z that followed it.

The alternatives were considered and the reasons for rejecting them are the
guidance the author asked for:

**Why not count leap seconds (TAI, or "true UTC")?**

1. *No clock you can read does.* Every operating system clock is Unix time.
   Linux repeats a second; Google and Amazon smear the leap across a day so
   nothing repeats; Windows ignores it. A library whose instant disagreed
   with `clock_gettime` by 37 seconds would be right in a way that makes every
   conversion at the OS boundary wrong.
2. *No format you will read does.* RFC 3339 timestamps are UTC labels, and
   the difference between two of them is computed by every program on earth
   as if the days between were all 86,400 seconds. A library that computed it
   differently would disagree with the file's own author.
3. *The table expires.* `leap-seconds.list` carries an expiry date, after
   which the library cannot know whether a leap second occurred. A core type
   whose meaning depends on a file that goes stale twice a year is a core
   type that cannot be trusted in a binary built last year.
4. *The problem is being retired.* The 27th CGPM resolved in November 2022 to
   discontinue leap seconds by 2035. The list will become a fixed historical
   table, which is exactly the shape of a lookup module and not of a core
   type.
5. *A negative leap second has never happened*, is being discussed, and no
   widely deployed system is known to handle one. Building the core around
   the table would mean building it around a case no oracle can check.

**What the library does about them anyway** (M15):

- The **civil types can carry the label**. A `GCHRON_ParseInfo.leap_second`
  flag records that `:60` was read; the resulting `GCHRON_Time` holds `:59`
  of the same minute with the same fraction, which is where the Linux kernel
  puts the repeated second and what Temporal does. The mapping is lossy and
  the flag is the evidence.
- **Parsing takes a `GCHRON_Leap` policy** (§5.4), whose default refuses.
- **A separate module, `leap.h`**, loads `leap-seconds.list` (present on this
  machine at `/usr/share/zoneinfo/leap-seconds.list`), exposes
  `GCHRON_TaiInstant`, converts between it and `GCHRON_Instant`, and reports
  `GCHRON_ERR_EXPIRED` for any conversion past the table's expiry. That is
  the lossless path for the metrology, astronomy and satellite users who
  need it, kept out of everyone else's binary.

### 5.2 Calendars are a labelling of the epoch day

A calendar is the function pair that turns an epoch day into
`(year, month, day)` and back, plus the facts a formatter and an arithmetic
routine need:

```c
typedef struct GCHRON_Calendar {
  const char * id;                             /* "gregory", "julian", ... */
  GCHRON_Result (*from_epoch_day)(const GCHRON_Calendar *, int64_t, GCHRON_Date *);
  GCHRON_Result (*to_epoch_day)(const GCHRON_Calendar *, const GCHRON_Date *, int64_t *);
  int (*months_in_year)(const GCHRON_Calendar *, int32_t year);
  int (*days_in_month)(const GCHRON_Calendar *, int32_t year, int month);
  int (*days_in_year)(const GCHRON_Calendar *, int32_t year);
  bool (*is_leap_year)(const GCHRON_Calendar *, int32_t year);
  int days_in_week;                            /* 7 for every real calendar */
  int64_t week_epoch_day;                      /* an epoch day that is day 1 of a week */
  void * ctx;
  GCHRON_Result (*fields)(const GCHRON_Calendar *, const GCHRON_Date *,
      GCHRON_CalendarFields *);                /* may be NULL */
} GCHRON_Calendar;
```

`fields` answers what a formatter needs and the three numbers do not say: the
era and the year within it, the year of a sixty-year cycle, the Gregorian
year the calendar's year began in, and whether a month is a leap month. No
calendar shipped here has any of the last three, so each leaves it NULL and
gets the two eras either side of year 1.

The calendar does not touch instants, offsets, zones or the time of day. The
tzdb defines its rules in Gregorian and the library evaluates them in
Gregorian; a Julian-calendar application sees Julian dates *and* the same
instants, offsets and zones as everyone else. Every function that takes a
`GCHRON_Date` accepts a calendar argument, and `NULL` means Gregorian.

### 5.3 The calendars shipped

| Calendar | `id` | Algorithm | Notes |
| --- | --- | --- | --- |
| Proleptic Gregorian | `gregory` | Hinnant's `days_from_civil` / `civil_from_days`, 64-bit | the default; the only one the instant and zone paths use |
| Proleptic Julian | `julian` | Reingold & Dershowitz | historical dates; Orthodox liturgical computation; games |
| Hybrid Julian-Gregorian | `hybrid` | Julian before a cut-over epoch day, Gregorian from it | the cut-over is a parameter: 1582-10-15 (Rome), 1752-09-14 (Britain and colonies), 1918-02-14 (Russia). The days that do not exist - 5 to 14 October 1582 in Rome - are reported with `GCHRON_ERR_GAP`, the same result a DST gap gives, and resolved with the same `GCHRON_Resolve` policy (M21) |
| ISO week date | *(a representation)* | ISO 8601 §4.1.4 | `2026-W38-7`; week 1 holds 4 January; the week-year differs from the year in the first and last days (M8) |
| Ordinal date | *(a representation)* | ISO 8601 §4.1.3 | `2026-263` |
| Tabular | `tabular:<name>` | §5.5 | any calendar with fixed month lengths and a cyclic leap rule; needs no code |

Not in the first release, and why: the **Hebrew** and **tabular Islamic**
calendars are arithmetic and will follow when a consumer asks; the
**observational Islamic** calendar depends on a sighting and is not
computable; the **Chinese** and **Persian astronomical** calendars need an
ephemeris, which is astronomy rather than arithmetic and is out of scope
(§2). The Japanese, Buddhist and Republic of China calendars are Gregorian
with a different year label and belong to the names provider (§8.5), not to
this table.

### 5.4 The leap-second policy

```c
typedef enum {
  GCHRON_LEAP_REJECT = 0,   /* ":60" is GCHRON_ERR_FORMAT                           */
  GCHRON_LEAP_CLAMP,        /* ":60" reads as ":59"; leap_second flag set            */
  GCHRON_LEAP_MINUTE,       /* as CLAMP, but only when the minute is 23:59 in UTC
                               after applying the offset; otherwise ERR_FORMAT       */
  GCHRON_LEAP_TABLE         /* as MINUTE, and only on a date the leap table lists;
                               ERR_EXPIRED past the table's expiry                   */
} GCHRON_Leap;
```

`MINUTE` exists because a real consumer needs exactly it: the
JSON-Schema-Test-Suite's optional `date-time` vectors require
`1998-12-31T23:59:60Z` and `1998-12-31T15:59:60.123-08:00` to be valid, and
`1998-12-31T23:58:60Z` ("wrong minute"), `1998-12-31T22:59:60Z` ("wrong
hour"), `1998-12-31T23:59:61Z` and `2016-12-31T24:59:60+01:00` ("hour 24 is
invalid even with a leap second") to be invalid. `TABLE` is the strict
reading that also refuses `1999-06-30T23:59:60Z`, when no leap second
occurred. The two are distinct because the suite tests the first and a
metrologist wants the second.

### 5.5 Tabular calendars, for worlds that do not exist

The user's stated need is a game. A game's calendar is usually simple in
structure and arbitrary in its constants - ten months of thirty-six days and
a five-day festival, a leap day every fourth year except every hundredth - and
what it must never require is a C compiler. So:

```c
typedef struct GCHRON_TabularCalendar {
  const char * id;
  int month_count;
  const uint16_t * month_days;         /* month_count entries, common year */
  int leap_month;                      /* 1-based month that gains leap_days, or 0 */
  int leap_days;
  GCHRON_LeapRule leap_rule;           /* {cycle_years, leap_years_in_cycle, pattern[]} */
  int64_t epoch_day_of_year_zero;      /* where year 0, month 1, day 1 falls */
  int days_in_week;
  int64_t week_epoch_day;
} GCHRON_TabularCalendar;

GCHRON_Result gchron_calendar_tabular(const GCHRON_TabularCalendar *, GCHRON_Allocator *, GCHRON_Calendar ** out);
```

A `GCHRON_LeapRule` is a cycle length and a bit pattern of which years in the
cycle are leap years, which expresses the Julian rule (`4, 0b0001`), the
Gregorian rule (`400`, 97 bits set), the 33-year Persian approximation, the
30-year tabular Islamic cycle, and anything a game designer writes down.
The Gregorian and Julian calendars shipped in §5.3 are *not* implemented
this way - Hinnant's closed-form algorithm is faster and is what the
oracles were checked against - but `tests/unit/test_calendar_tabular.cpp`
constructs both as tabular calendars and proves them identical to the
shipped ones over the whole supported year range. That is the test that
proves the tabular engine correct, and it costs nothing to write.

A custom calendar with a different *day* - a thirty-hour world - is out of
scope. `GCHRON_Time` is 24 hours of 60 minutes of 60 SI seconds, because the
instant is, and a world with a different day is a scaling the application
applies to instants before handing them to this library.

---

## 6. Time zones

### 6.1 Zones do not require ICU

`/usr/share/zoneinfo` is present on Linux, macOS and the BSDs, is maintained
by the operating system's package manager, and holds one **TZif** file per
zone. TZif is a binary format specified in **RFC 8536**: a header, a table
of transition instants, a table of local-time types (offset, DST flag,
abbreviation index), the abbreviation strings, optional leap-second
records, and - from version 2 - a footer holding a **POSIX TZ string** that
describes the rule for every instant after the last listed transition.
Reading it is a few hundred lines. Python's `zoneinfo`, Go's `time` and
Rust's `chrono-tz` do exactly this; ICU bundles a copy of the same data and
its own reader. What ICU sells beyond that is CLDR - names and formats in
three hundred locales - which is not needed to know what time it is in Paris.

This machine's copy is tzdata **2026c** in TZif version 2 files, built
`-b fat` as Debian does: the transition tables are pre-expanded to 2037.
`zic`'s default since 2020b is `-b slim`, which other distributions ship:
the tables end at the most recent rule change and the footer string carries
the rule forward. The footer parser is therefore not an optional extra;
without it every zone on a slim system stops working at the last transition
the file lists, and every zone on a fat one stops in 2037.

### 6.2 The zone database is an object

```c
GCHRON_Result gchron_zonedb_default(GCHRON_Allocator *, const GCHRON_Limits *, GCHRON_ZoneDb ** out);
GCHRON_Result gchron_zonedb_system(GCHRON_Allocator *, const GCHRON_Limits *, GCHRON_ZoneDb ** out);
GCHRON_Result gchron_zonedb_directory(const char * path, ...);
GCHRON_Result gchron_zonedb_embedded(...);
GCHRON_Result gchron_zonedb_memory(const void * blob, size_t len, ...);
void          gchron_zonedb_destroy(GCHRON_ZoneDb *);
GCHRON_ZoneSource gchron_zonedb_source(const GCHRON_ZoneDb *);   /* SYSTEM, EMBEDDED, DIRECTORY, MEMORY */

GCHRON_Result gchron_zonedb_zone(GCHRON_ZoneDb *, const char * id, const GCHRON_Zone ** out);
GCHRON_Result gchron_zonedb_fixed(GCHRON_ZoneDb *, int32_t offset_sec, const GCHRON_Zone ** out);
GCHRON_Result gchron_zonedb_utc(GCHRON_ZoneDb *, const GCHRON_Zone ** out);
GCHRON_Result gchron_zonedb_local(GCHRON_ZoneDb *, const GCHRON_Zone ** out);   /* §6.5 */
const char *  gchron_zone_restore_id(const GCHRON_Zone *);                       /* §6.7 */
GCHRON_Result gchron_zonedb_restore(GCHRON_ZoneDb *, const char * restore_id, const GCHRON_Zone ** out);
const char *  gchron_zonedb_version(const GCHRON_ZoneDb *);                     /* "2026c" */
GCHRON_Result gchron_zonedb_list(const GCHRON_ZoneDb *, ...);
```

- `_system` looks in `$TZDIR`, then the platform's directory. On Windows
  there is none, and `_system` returns `GCHRON_ERR_UNSUPPORTED` with a
  message that says to use `_embedded` or `_default`; the explicit call
  does not quietly fall back.
- `_embedded` uses a table `tools/tzdata/embed.py` generates from an IANA
  source tree at build time, carrying the tzdata version string and the
  CLDR `windowsZones.xml` mapping (§6.5). The table is a generated source
  file, never edited, and the generator fails the build rather than write a
  placeholder.
- `_default` is what an application that has no opinion calls, and it
  chooses between the two by **currency**: it reads the system database's
  version (`tzdata.zi`'s `# version` line, or the `+VERSION` file) and the
  embedded table's, and loads whichever is newer - tzdata releases are
  `YYYYx` and order lexically. A system database whose version cannot be
  determined is preferred, on the user's stated reasoning that the
  operating system's copy is the one someone is updating. Where there is no
  system database at all - Windows - the embedded table is used. Whichever
  was chosen, `gchron_zonedb_source()` and `gchron_zonedb_version()` say
  so, and `gchron_zonedb_dump()` prints both: a fallback that cannot be
  seen hides which rules answered, and this one can be seen.
  The choice is made once, for the whole database; zones are never mixed
  from two sources.
- Fixed-offset zones and UTC are zones too, so every code path is one code
  path.
- Zones are **loaded lazily and cached**, and the database is **internally
  synchronised** with a `GCU_Mutex`, so one database serves a whole process.
  A `GCHRON_Zone` once returned is immutable, borrowed from the database,
  and valid until the database is destroyed. This is the one thread-safety
  rule in the library that is stronger than the usual one, that an object is
  the caller's to synchronise, and the header says so.
- Backward-compatibility links (`US/Eastern`, `Asia/Calcutta`) resolve, and
  `gchron_zone_canonical_id()` says what they resolved to - **including when
  the directory has no file for them**, which on a default Debian install is
  all of them. `tzdata.zi` lists every link the tzdb defines and ships with
  base tzdata, so it is what both the embedded generator and a
  directory-backed database consult. Without it the two sources disagreed
  about which names existed, and `gchron_zonedb_default()` inherited the
  disagreement.

### 6.3 What a zone answers

```c
GCHRON_Result gchron_zone_offset_at(const GCHRON_Zone *, GCHRON_Instant, GCHRON_ZoneInfo * out);
GCHRON_Result gchron_zone_next_transition(const GCHRON_Zone *, GCHRON_Instant, GCHRON_Transition * out);
GCHRON_Result gchron_zone_prev_transition(const GCHRON_Zone *, GCHRON_Instant, GCHRON_Transition * out);
GCHRON_Result gchron_zone_offsets_for_civil(const GCHRON_Zone *, GCHRON_DateTime, GCHRON_CivilOffsets * out);
```

`GCHRON_ZoneInfo` is the offset, the DST flag and the abbreviation in force
at an instant. `GCHRON_CivilOffsets` is the answer to "what offsets could
this wall-clock reading have had in this zone": zero of them (a gap), one, or
two (an overlap), with both candidates. This is the primitive under §6.4,
and it is public because a scheduler or a calendar UI needs to *show* the
ambiguity, not just resolve it.

The transition functions exist for the same reason. "When does the next
change happen" is what a cron daemon, a UI countdown and a log rotator all
ask, and answering it by probing instants in a loop is how they get it wrong.

### 6.4 Civil to instant: the function that can fail

```c
typedef enum {
  GCHRON_RESOLVE_REJECT = 0,   /* gap -> ERR_GAP; overlap -> ERR_AMBIGUOUS      */
  GCHRON_RESOLVE_EARLIER,      /* overlap: the first occurrence; gap: before it  */
  GCHRON_RESOLVE_LATER,        /* overlap: the second; gap: after it            */
  GCHRON_RESOLVE_COMPATIBLE    /* overlap: earlier; gap: push forward by the gap
                                  (what java.time and legacy JS Date do)       */
} GCHRON_Resolve;

GCHRON_Result gchron_zoned_from_civil(GCHRON_DateTime, const GCHRON_Zone *, GCHRON_Resolve, GCHRON_ZonedDateTime * out);
```

On `GCHRON_ERR_GAP` and `GCHRON_ERR_AMBIGUOUS` the `out` parameter is not
written, as on every failure, and `gchron_zone_offsets_for_civil` is how
a caller who wants to ask the user gets the candidates.

`gchron_zoned_start_of_day(zoned, out)` (M11) is the reason the policy is a
parameter rather than a global: it wants `LATER` for the gap case
specifically - the first instant of that day is *after* the gap - and a
library that had a single process-wide policy could not say so.

### 6.5 The local zone, and Windows

`gchron_zonedb_local()` is the one function that reads the environment. In
order:

1. `TZ`, if set. Both forms: an IANA identifier (`Europe/Paris`, with or
   without the leading colon) and a POSIX rule string (`CET-1CEST,M3.5.0,M10.5.0/3`),
   which becomes an anonymous zone.
2. `/etc/localtime`: if a symlink, its target's path under `zoneinfo` is the
   identifier; if a regular file, it is read as an anonymous TZif zone and
   `gchron_zone_id()` returns `NULL`. Debian's `/etc/timezone` is consulted
   for the name in that case.
3. On Windows, `GetDynamicTimeZoneInformation()`. Its `TimeZoneKeyName` is a
   Windows zone name in English whatever the user's language, and CLDR's
   `windowsZones.xml` maps it to an IANA identifier. The library does not read
   the registry itself.

`TZ` is read by the same code on every platform. A value that names nothing is
UTC, as POSIX says, and nothing else is: a failure to find the zone is an error
with its own diagnostic, and running out of memory while reading `TZ` is
`GCHRON_ERR_OOM`, not a value that names nothing.

On Windows:

- **The territory decides.** One Windows name covers several IANA zones:
  "Eastern Standard Time" is `America/Toronto` in Canada. The mapping has CLDR's
  500 rows, and the user's region from `GetUserDefaultGeoName()` picks one. A
  region the name has no row for gets the name's default.
- **An unknown name is refused**, with `GCHRON_DIAG_LOCAL_ZONE_UNKNOWN`. It is a
  zone Windows added after the mapping's CLDR release. A machine that gives no
  name gets `GCHRON_DIAG_LOCAL_ZONE_ABSENT`.
- **Daylight time turned off means standard time all year.** The user can untick
  it, and Windows then reports the same zone name. A zone that still changes its
  clocks would be an hour out for half the year, so such a machine gets
  `Etc/GMT+5` and the like, or a fixed-offset zone with no identifier where the
  offset has minutes in it. Windows sets the same flag for zones that have no
  daylight time; those keep their name if their offset is the one Windows gives
  and they have no later transition.
- The C runtime's zone functions and variables are not used.

`src/zone/local.c` makes the calls and does nothing else.
`src/zone/windows_local.c` decides what the answers mean, from plain data, and is
compiled and tested on every platform.

**What has been run.** An earlier form of this branch, without the territory or
the daylight setting, gave `America/Chicago` on a Windows 11 machine set to
Central Standard Time (2026-09-23). The present form has been run under Wine
only, with the zone and the region changed between runs. Wine cannot be made to
report daylight time turned off, an unknown name or no name, so those are tested
as plain data. None of it has been run on Windows.

Nothing else in the library calls this. A `ZonedDateTime` never has an
implicit zone.

### 6.6 What the data says about itself

`gchron_zonedb_version()` returns the tzdata release (`"2026c"`) from
`tzdata.zi` or the embedded table; `gchron_leap_table_expiry()` returns the
instant after which the leap table is not trusted. Both are printed by
`gchron_zonedb_dump()`. When a timestamp in a log is disputed, the first
question is which rules produced it, and a library that cannot answer has
made the dispute unresolvable.

### 6.7 A newer release, and saving which zone was meant

Zone rules change with little notice, so a program must be able to take a new
release without being rebuilt. The data is outside the program wherever it is
a directory: the system's, or one the program's owner ships and names with
`gchron_zonedb_directory()`. A new release is taken by opening a new database;
the old one, and every zone borrowed from it, stays valid until it is
destroyed. The version is read at the open and a zone's file at the first
lookup, so a release written over the old one in place shows through an open
database for zones it had not loaded; a release installed in its own directory
does not. The embedded table is the one copy that changes only with the
library.

A program that saves a zone - in a snapshot, a schedule, a settings file -
saves which zone it meant, never the rules, so that the newer release governs
what is restored. `gchron_zone_restore_id()` gives the text and
`gchron_zonedb_restore()` reads it: an IANA identifier; `+05:30` (with
`:SS` only for an offset that has seconds) for a fixed offset; or `TZ=` and the
POSIX rule for a rule zone, which keeps the abbreviations the rule named.
`gchron_zone_id()` is NULL for the last two, and stays so: it is the name that
RFC 9557 writes and a formatter prints, and these zones have none. A local
zone read from an `/etc/localtime` that is a plain file, with no name to be
found for it, has nothing to be restored from, and says so with NULL.

---

## 7. Arithmetic, comparison and errors

### 7.1 Every operation is checked

Every function that computes returns `GCHRON_Result`. Overflow anywhere in
the computation - and adding a `GCHRON_Duration` of `INT64_MAX` seconds is a
legal call - is `GCHRON_ERR_RANGE`, detected before it happens, never observed
after.

`cutil`'s `safemath.h` is the suite's home for this and is what a `size_t`
computation here uses. It covers `size_t`, `uint32_t` and `uint64_t` only,
and every quantity in this library is a **signed** 64-bit count - where
overflow is undefined behaviour rather than a wrap a portable check could
observe after the fact. `src/core/core_internal.h` therefore carries
`gchron_add_i64`, `_sub_i64`, `_mul_i64` and `_neg_i64`, the same shape and
the same contract as `cutil`'s, plus the floor division and floor modulo that
every day and month calculation goes through. They are `static inline` and
exported by nothing; adding the signed forms to `cutil` instead would be a
reasonable convergence and has not been made. There is no signed overflow in this
library, and `make test-asan`'s UBSan half is the gate that proves it,
driven by `tests/fuzz/fuzz_arith.cpp`, which performs random sequences of
operations on random values (M24).

### 7.2 Result vocabulary

The suite's nine common codes, plus four this domain needs.
Each addition is the same shape as `regex`'s `ERR_SYNTAX`: a failure the
library exists to report, that folding into an existing code would make
indistinguishable from something else.

| Constant | Means | Why not an existing code |
| --- | --- | --- |
| `GCHRON_ERR_RANGE` | the result is not representable: overflow, or outside the supported years | `ERR_INVALID` is a wrong *argument*; this is a right argument with no answer |
| `GCHRON_ERR_GAP` | that civil time did not occur in that zone or calendar | the caller's remedy is a policy, and it must be able to tell this from `AMBIGUOUS` |
| `GCHRON_ERR_AMBIGUOUS` | that civil time occurred twice | as above |
| `GCHRON_ERR_EXPIRED` | the leap table or an explicit data validity window does not cover the instant asked about | the remedy is "update the data", which is neither `UNSUPPORTED` nor `CORRUPT` |

`GCHRON_ERR_FORMAT` is "this text is not this grammar" and `ERR_CORRUPT` is
"this TZif file is not a TZif file", the same split `text` uses.

### 7.3 Errors carry a position

`GCHRON_Error` is `{code, offset, length, diag, message}`, as `regex` grew
to. For a parser, `offset` and `length` underline the offending characters.
`diag` is an enum so that a test asserts `GCHRON_DIAG_HOUR_OUT_OF_RANGE` and
not a string. `message` is static; nothing is allocated for an error.

### 7.4 Comparison

| Function | Orders by | Exists because |
| --- | --- | --- |
| `gchron_instant_compare` | the timeline | total order |
| `gchron_date_compare`, `_time_compare`, `_datetime_compare` | the fields | total order within one calendar |
| `gchron_offset_compare`, `gchron_zoned_compare` | the **instant** | `01:30-05:00` and `06:30Z` are the same moment |
| `gchron_offset_identical`, `gchron_zoned_identical` | every field, including the offset, the flag and the zone identity | for "did this survive the round trip" |

`memcmp` on any of these structs is wrong (padding), and the header says so.

---

## 8. Text: parsing and formatting

### 8.1 The grammars, by name

Each is a named grammar with a specification, and each has its own function,
because "parse a date" with no grammar named is a heuristic, and heuristics
are how `Date.parse("2026-09-20")` came to give a different day in different
browsers.

| Grammar | Specification | Produces | Notes |
| --- | --- | --- | --- |
| RFC 3339 | RFC 3339 §5.6, with §5.7 restrictions | `OffsetDateTime`, `Date`, `Time` | the strict default. **`t` and `z` need no option**: RFC 5234 §2.3 makes ABNF string literals case-insensitive, so `1963-06-19t08:30:06z` is as conformant as the uppercase spelling, and the JSON Schema `format` vectors require it to be accepted. An earlier draft of this page had them as options; that was a misreading of the ABNF. The **space** the §5.6 *note* permits is a genuine extension and is an option, off by default. `-00:00` sets `offset_unknown` |
| RFC 9557 (IXDTF) | RFC 9557 | `ZonedDateTime` (with a zone database) or `OffsetDateTime` | RFC 3339 plus `[Europe/Paris]`, `[u-ca=hebrew]` and `[x-cal=julian]` suffixes; a `!` critical flag on an unknown suffix is `ERR_UNSUPPORTED`; offset-versus-zone disagreement is a `GCHRON_ZoneConflict` policy, zero = `REJECT` (M13); a `Z` offset cannot disagree with a zone (§3.4) |
| ISO 8601 profile | ISO 8601-1:2019 | civil types, offset, week and ordinal dates, durations, intervals | extended and basic forms, expanded years, `24:00:00` as end-of-day (an option, zero = reject), comma as fraction separator |
| YAML 1.1 timestamp | YAML 1.1 type repository | `GCHRON_YamlValue`: a date, a zoneless date-time, or one with an offset | the type repository's regular expression, which is the definition of the type: one- or two-digit month, day and hour, one or more spaces or tabs for `T`, an empty fraction, an optional offset that may omit its minutes. `t` yes and `z` **no**, which is the reverse of RFC 3339. The date-only alternative needs two digits where the one with a time does not. Deviation: whitespace before a numeric offset is accepted, following PyYAML rather than the published expression - see `documentation/text-formats.md` |
| TOML | TOML 1.0.0 | the four civil/offset types, by which fields are present | space for `T`; millisecond precision required; extra digits per `GCHRON_Fraction` |
| HTTP-date | RFC 9110 §5.6.7 | `OffsetDateTime` (always GMT) | IMF-fixdate is produced; RFC 850 and `asctime` forms are accepted, as the RFC requires. RFC 850's two-digit year uses the RFC's rule, which needs a clock (§9) |
| RFC 5322 | RFC 5322 §3.3, with §4.3 obsolete forms | `OffsetDateTime` | email; obsolete zone names map per the RFC's table, and `-0000` sets `offset_unknown` |
| ECMAScript Date strings | ECMA-262 17th edition §21.4.1.32 and §21.4.3.2, with a legacy grammar fixed here | `Instant` | the one grammar whose second half is not a published one: `Date.parse` leaves it to the implementation, so it is the part three browser engines agree on, listed in `documentation/text-formats.md`. Opt-in, through `gchron_parse_options_date_parse()` |
| Unix seconds / milliseconds / nanoseconds | - | `Instant` | integer text; a sign; no fraction |

Every parser takes the text and its length - nothing is NUL-terminated by
assumption - and refuses trailing characters unless the options say to
report where it stopped.

### 8.2 The fraction policy

```c
typedef enum {
  GCHRON_FRACTION_REJECT = 0,    /* more than nine digits is ERR_FORMAT    */
  GCHRON_FRACTION_TRUNCATE,      /* keep nine; ParseInfo.fraction_truncated */
} GCHRON_Fraction;
```

TOML says truncate, so `text`'s TOML resolver passes `TRUNCATE`. RFC 3339
does not say, so the default refuses (M22). Rounding is not offered: a
parser that rounds `23:59:59.9999999999` into the next day has changed the
date.

### 8.3 Formatting is compiled

A format pattern is compiled once into a `GCHRON_Format`, immutable and
shareable, and applied many times - the same shape as `GRX_Regex`, for the
same reason: the pattern is parsed and checked once, its errors are reported
with an offset, and a hostile pattern is bounded at compile time.

The native pattern language is **LDML** (Unicode TR35 §8, the syntax ICU,
Java and .NET share): `yyyy-MM-dd'T'HH:mm:ssXXX`. It is chosen over
`strftime` because it is the international standard, because it is the most
expressive (`VV` for a zone identifier, `xxx` versus `XXX` for offset
spelling, `B` for day periods, `G` for eras), and because ICU speaks it
natively and ICU is the oracle - a pattern's meaning is *defined* as what
`icu::SimpleDateFormat` does with it in the root locale (§12).

`strftime` is a second syntax the compiler accepts (`GCHRON_FORMAT_STRFTIME`)
and lowers to the same program; it covers C, Python, Ruby and Rust
`chrono`. A third for PHP's `date()` letters is `ctang`'s to add when it
needs it, and the compiler's syntax table is designed so that adding one is
a table, not a parser.

### 8.4 Named formats

```c
GCHRON_FORMAT_RFC3339           2026-09-20T15:30:00Z
GCHRON_FORMAT_RFC3339_NANOS     2026-09-20T15:30:00.123456789Z
GCHRON_FORMAT_RFC9557           2026-09-20T17:30:00+02:00[Europe/Paris]
GCHRON_FORMAT_ISO8601_BASIC     20260920T153000Z
GCHRON_FORMAT_ISO_WEEK          2026-W38-7
GCHRON_FORMAT_ISO_ORDINAL       2026-263
GCHRON_FORMAT_HTTP              Sun, 20 Sep 2026 15:30:00 GMT
GCHRON_FORMAT_RFC5322           Sun, 20 Sep 2026 17:30:00 +0200
GCHRON_FORMAT_ISO_DURATION      P1DT2H
```

Each is a pre-compiled `GCHRON_Format` and each has a matching parser in
§8.1, so `parse(format(x))` is an identity for every one of them, and
`tests/unit/test_roundtrip.cpp` says so. They exist so that the RFC 3339
timestamp in a log line was never typed by hand (M8): the compiler also
warns, through `GCHRON_DIAG_WEEK_YEAR_WITHOUT_WEEK`, on a pattern containing
`YYYY` and no `w`.

### 8.5 Names come from a provider

Every word a pattern can write - months, weekdays, quarters, eras, day
periods, zone names, the localised GMT format, the minus sign - and the week
rules come from a **`GCHRON_Names`**. It is one callback answering one
question, a `GCHRON_NameQuery`: which field, to stand alone or in a phrase, how
wide, and which one. A provider says nothing for what it does not have, so a
field added later is one that existing providers already decline, and the
formatter's behaviour for a missing name is written once: TR35's fallback
where it gives one, and otherwise a refusal naming the letter. It never writes
a stand-in.

Names are UTF-16, because that is what the programs with locale data hold; the
UTF-8 formatters transcode. A provider's answer is checked for length and for
lone surrogates before any of it is written.

The library ships one, `gchron_names_english()`, which is the root/C-locale
table and is what every named format uses. It never reads `LC_TIME` or any
other locale setting; `text` learned in `src/text_number.c` what a locale
does to `printf`, and a time library's exposure is a hundred times wider.

An application that has CLDR supplies a provider backed by it, through the same
seam. This is the same shape as `text`'s `GTEXT_JSON_Regex_Provider`: the
library defines the interface and ships the minimum, and the dependency
decision stays with the application. The `locale` library has one for the root
locale, and it depends on this library rather than the other way round.

**Digits are the caller's too.** `GCHRON_FormatContext::digits` is a numbering
system, and `field_digits` overrides it for a letter, as CLDR's patterns can.
The ISO 8601 and RFC 822 offsets are ASCII regardless, being machine formats.

What a pattern letter means is all here; what no letter can say is not. Choosing
the pattern for a set of wanted fields, and formatting a range of two dates,
are the business of whoever holds the locale's patterns.

### 8.6 Output contract

Formatters write into a caller buffer and report the length the output
needs, `snprintf`-style: a buffer too small is `GCHRON_ERR_LIMIT` with
`out_len` set to the required size, and the buffer's contents are
unspecified. There is no allocating variant; the longest output of any named
format is bounded and small, and a compiled custom format reports its own
maximum through `gchron_format_max_length()`.

**UTF-16 output comes with its parts.** `gchron_format_instant_utf16()` writes
counted code units and, beside them, what each stretch is: a year, a month,
literal text. They cover the output in order. The same engine writes both
encodings, so they cannot disagree.

`gchron_format_pattern_utf16()` compiles and formats in one call without
allocating, for a caller such as an ECMAScript engine that is handed a pattern
and may not allocate behind its collector's back. The pattern is limited to 256
code units so that the working storage can be on the stack, and the header
states how much: `tests/unit/test_format_utf16.cpp` measures it.

### 8.7 The same pattern, read backwards

A compiled `GCHRON_Format` also **parses**. `gchron_format_parse()` walks the
same item list the emitter walks, consuming text where the emitter
would have produced it.

This exists because `strptime` is POSIX and **is not in the Windows C
runtime at all**, so every cross-platform program that reads a timestamp out
of a log line, a CSV column or a config file either writes the scanner again
or carries a `#ifdef`. It is also nearly free here: the pattern compiler, the
item list, the names provider and the calendar plumbing were all built for
§8.3, and the parser is their inverse rather than a second subsystem.

**Parsing yields fields, not a value.** `%H:%M` names no date; `yyyy-MM` names
no day. A function returning a `GCHRON_DateTime` would have to invent the
missing parts, and inventing them is how `strptime` earns its reputation:
glibc's writes into a `struct tm` the caller supplied and leaves untouched
whatever the caller failed to initialise, so the bug is silent and the value
is plausible. `gchron_format_parse()` fills a `GCHRON_ParsedFields`, which
carries a **`present` bitmask** saying which fields the text actually
supplied. Nothing is defaulted, because §3.7 says a zeroed struct refuses
rather than guesses.

Turning fields into a value is a second, explicit call -
`gchron_parsed_to_date()`, `_to_datetime()`, `_to_offset()`, `_to_zoned()` -
and each says exactly which field it was missing when it cannot. A caller who
wants "midnight when no time was given" writes that line themselves, where a
reader can see it.

**Strict is the zero value.** `GCHRON_PATTERN_STRICT` is 0: literals match
byte for byte and a name must match a name the provider gives. ICU's own
default is far looser - it will take `2026-9-8` for `yyyy-MM-dd` - and a
lenient mode is a later addition that must be asked for by name.

**The letter count is a minimum, until another number follows.** This is
TR35's *adjacent numeric value parsing*, and the reader has to share it with
the emitter, which pads to the count as a minimum rather than a width: `uuu`
on the year 2026 writes four digits. A reader that demanded exactly three
took `202` and then failed on the `6` - so `uuu-MM-dd`, a pattern somebody
might really type, could not read what the same pattern had just written.
The count becomes an exact width only where nothing else could find the
boundary: a numeric field immediately followed by another numeric field, as
in `uuuuMMdd`.

That leaves patterns which are genuinely ambiguous - `DHu` writes `264152026`
and no rule recovers the three numbers from it - and there the reader answers
what the widths say, which is what ICU answers too. Where the text cannot be
read at all, this library refuses. ICU does not always: asked to read back its
own output for `g6` it returns a year around 62000 rather than an error, and a
silently wrong date is the worse of the two answers.

**A field read twice must agree with itself.** The same rule as the
cross-field check below, applied to a pattern naming one field more than
once: `DHDu` carries two day-of-year fields, and a later one silently
replacing an earlier one would accept text that contradicts itself. The hour
is compared within its cycle rather than across it, since `h` reads 3 where
`H` reads 15 for the same moment.

**Range is checked where the digits are read**, not only where they are
resolved. `uuuu-MM-d.'T'hH:mm` writes `2026-09-21.T315:30`; without the check
the `h` took `31`, the `H` after it took the leftover `5`, the second hour
overwrote the first, and the impossible value disappeared into a plausible
wrong time. A field never records a value it cannot hold.

**Some letters do not invert, and say so.** `z` is the zone abbreviation, and
`EST` is three different zones in two hemispheres; `v`, `V`, `VVV` and `VVVV`
are worse. Reading them requires a locale database and a policy for choosing
between the candidates, which is ICU's job and §14's non-goal. `b` and `B` say
"noon" and "in the afternoon", whose hours are the locale's; `r` and `U` do not
say which year they mean. They are refused before any text is read, with the
pattern offset of the letter, and `gchron_format_is_invertible()` asks ahead of
time. `VV` - the zone identifier - inverts exactly and is supported.

`O`, `OOOO` and `ZZZZ` invert as well. TR35 calls the localised GMT format a
localised *name*, but the provider that spelled it for the writer spells it for
the reader, so whatever this library writes there it reads. Both take the
format apart with the same function (`gchron_gmt_shape()`), and
`Format.EveryPatternThatSaysItInvertsIsOneTheScannerWillTry` sweeps every
letter and count the compiler accepts, so that "what can be read" cannot be
written down in two places and disagree.

**A two-digit year needs to know what year it is**, and takes a
`GCHRON_Clock` to find out, exactly as §8.1's RFC 850 parser does. Without
one, `yy` is `GCHRON_ERR_INVALID`: there is no safe default, and the
sliding-window constant that ICU and Java hide in a static is the kind of
global §3.8 refuses.

**Redundant fields are checked, not ignored.** A pattern carrying both `E`
and `dd` gives the parser two answers about the same day. `gchron_parsed_to_*`
reports `GCHRON_ERR_FORMAT` with `GCHRON_DIAG_FIELD_CONFLICT` when they
disagree, rather than preferring one. This is deliberately stricter than the
HTTP-date parser, which ignores the weekday because RFC 9110 tells it to.

ICU is the oracle here too: `tools/oracle/icu_format.cpp` grew a parse mode,
and the meaning of a pattern applied to text is defined as what
`icu::SimpleDateFormat::parse()` does with it in the root locale - with the
lenience turned off, since that is the mode being measured.

The differential is deliberately shaped so that both sides read *ICU's own
bytes*: ICU formats an instant, and then ICU and this library are each asked
which instant that text names. Comparing against the instant that went in
instead would report a hundred failures that are nothing but the pattern
doing its job - `HH:mm:ss` has nowhere to put a millisecond, and `XXX`
truncates Europe/Paris's 1900 offset of +00:09:21 to +00:09. Both sides lose
the same information from the same bytes, so they still agree.
`make check-oracle-ldml-parse`: 576 of 576.

The round trip is a unit test rather than a fuzz property, and that is a
decision rather than an omission. `parse(format(x)) == x` is only a theorem
for patterns whose numeric fields have boundaries; over patterns a mutator
invents it is false, and three successively weaker statements of it were
false too. `tests/fuzz/fuzz_scan.cpp` asserts what holds for every input -
the read is memory-safe, it consumes what it claims, and the field set it
produces is internally consistent and in range - and
`tests/unit/test_format_parse.cpp` asserts the identity over patterns chosen
to be unambiguous.

### 8.8 `strftime` below year 1000, where the C library is not followed

The `strftime` syntax is checked against the C library itself - every
specifier at twelve moments chosen where the answers move, then every day of
eighty years, about 1.3 million comparisons in `make test` (§12). They agree
on all of it except one class, and that class is a decision rather than a
defect.

Below year 1000 glibc writes `%Y` as a plain decimal and lets `%F` and `%G`
inherit it, so on year 1 it produces `1`, `1-06-15` and `1`. This library
writes `0001`, `0001-06-15` and `0001`, and `%C` as `00` where glibc writes
`0`.

The C standard says `%Y` is "the year as a decimal number", which is what
glibc does and is a fair reading. It also says `%F` is *equivalent to*
`%Y-%m-%d` and calls that the ISO 8601 date format - and ISO 8601 has no
variable-width year. glibc is internally consistent and produces a `%F` that
ISO 8601 does not admit; the choice here is the other one, because `%F` and
`%G` exist to produce ISO 8601 and a four-digit year is what ISO 8601 is.
`%C` follows POSIX's own `[00,99]`.

The practical case is a year like 999 in a historical dataset, where the
difference is a field that changes width and a column that stops lining up.
The cost is that a format string moved here from C produces a different
string for those years, which is why it is written down rather than left to
be discovered.

`%U` and `%W` are refused outright for a related reason: glibc answers both,
but they count weeks from the first Sunday or Monday and put the days before
it in "week 0", which is not the ISO week, has no LDML letter, and is almost
never what a caller who asked for a week number wanted. `%V` is.

The deviation is asserted from both sides in
`tests/conformance/test_strftime.cpp`: what this library writes, and that the
C library still disagrees in exactly these cases - so a libc that starts
padding fails the differential and is looked at, rather than quietly making
the deviation disappear.

---

## 9. Clocks

```c
typedef struct GCHRON_Clock {
  GCHRON_Result (*now)(void * ctx, GCHRON_Instant * out);
  void * ctx;
} GCHRON_Clock;

const GCHRON_Clock * gchron_clock_system(void);            /* CLOCK_REALTIME / GetSystemTimePreciseAsFileTime */
GCHRON_Result        gchron_clock_fixed(GCHRON_Instant, GCHRON_Clock * out);   /* for tests */
GCHRON_Result        gchron_tick_now(GCHRON_TickSource, GCHRON_Tick * out);
GCHRON_Result        gchron_clock_resolution(const GCHRON_Clock *, GCHRON_Duration * out);
```

Nothing inside the library calls `gchron_clock_system()`. The two places a
"now" is needed - RFC 850's two-digit-year rule and a caller's own `now()` -
take a `GCHRON_Clock`, so that a test can pin the date and the behaviour on
31 December 2049 can be checked in 2026 (M18).

`GCHRON_Tick` is a separate type because a monotonic reading is not a point
on any calendar: it has no epoch, it is not comparable across processes or
reboots, and only `gchron_tick_since(a, b)` - a `GCHRON_Duration` - has a
meaning (M23). `cjelly` will use it for frame timing; `cutil`'s semaphore,
which is below this library in the dependency graph, keeps its own
`clock_gettime` call.

### 9.1 There are two monotonic counters, and the caller names one

"Monotonic" answers one question - the reading never goes backwards when
somebody sets the system clock - and leaves a second one open: **does it keep
counting while the machine is suspended?** The two answers are different
clocks, and both are right for different questions.

| | `GCHRON_TICK_SUSPENDING` | `GCHRON_TICK_CONTINUOUS` |
|---|---|---|
| counts a suspend | no | yes |
| Linux | `CLOCK_MONOTONIC` | `CLOCK_BOOTTIME` |
| Windows | `QueryUnbiasedInterruptTimePrecise` | `QueryInterruptTimePrecise` |
| for | how long did this take - a frame, a benchmark | has enough time passed - a cache entry, a token, an idle timeout |

The second is the one that fails silently. A timeout measured on a counter
that stops while the machine sleeps never fires: nothing crashes, and the
check quietly stops doing its job. An hour-long expiry survives a night with
the lid closed. That is why there is no default and `GCHRON_TICK_NONE` is the
zero value (§3.7) - the caller states which question they are asking.

The source is carried **in the reading**, and `gchron_tick_since()` refuses
two that disagree. The counters have different origins and, across a suspend,
have advanced by different amounts, so the difference between one of each is
not a number with a meaning - it merely looks like one, which is the same
reason `GCHRON_Tick` is not a `GCHRON_Instant`. The tag also catches a
`GCHRON_Tick` that was declared and never read: its `nsec` of zero would
otherwise pass for a reading taken at the origin, and make an elapsed time
equal to the machine's whole uptime.

**There is no portable POSIX spelling of the second**, and a system without
`CLOCK_BOOTTIME` reports `GCHRON_ERR_UNSUPPORTED` rather than answering with
`CLOCK_MONOTONIC` under the other name. Falling back would hand a counter
that stops during sleep to the one caller who asked for a counter that does
not - the single mistake this distinction exists to prevent, delivered
silently. §3's rule: what a platform cannot do is absent, not approximated.

Windows deliberately does not use `QueryPerformanceCounter`, which is what
this function called before the pair existed and which has the finer
resolution. Microsoft specifies it as a high-resolution stamp and does not
state what it does across a sleep transition, so building the suspend
distinction on it would mean guessing at the one property being
distinguished. The interrupt-time pair states it: Windows calls the sleep
time a *bias*, interrupt time includes it, and "unbiased" interrupt time is
the same counter with it removed - which is this table's two rows, named by
the platform. The `Precise` variants are used because the plain ones advance
only on the timer tick, roughly every 15 ms, which would round a frame time
to zero or to a whole frame.

None of the Windows half has been run. Neither can the suspend behaviour be tested anywhere in CI, because
a test cannot suspend the machine it runs on: `tests/unit/test_clock.cpp`
checks the ordering, the refusals and the tagging, and **skips with a stated
reason** on a machine that has not slept since it booted. The first draft of
that test asserted only that the two readings differ, and passed on a
never-suspended machine because reading two clocks takes time - the gap was
16-39 ns where two reads of the *same* clock differed by 33-80. A gate
measuring the cost of a system call and calling it evidence (§12.3).

---

## 10. Interop

One function pair per foreign encoding, and the defect in each encoding
written in the header beside it (M17):

| Encoding | Type | Epoch, unit | The thing to know |
| --- | --- | --- | --- |
| `time_t` | `int64_t` | 1970, seconds | 32-bit on some ABIs; the conversion refuses a value that would not fit the platform's `time_t` |
| `struct timespec` | | 1970, s + ns | the same shape as `GCHRON_Instant` |
| `struct tm` | | civil | `tm_mon` is 0-based, `tm_year` is 1900-based, `tm_wday` is Sunday-0; `tm_gmtoff` is not portable, so the conversion *to* `tm` takes the offset to fill it where it exists and drops it where it does not, and says so |
| Windows `FILETIME` | `uint64_t` | 1601-01-01, 100 ns | UTC; the epoch is not Unix's |
| Windows `SYSTEMTIME` | | civil, ms | `wDayOfWeek` is Sunday-0 |
| .NET ticks | `int64_t` | 0001-01-01, 100 ns | proleptic Gregorian |
| NTP timestamp | `uint64_t` | 1900-01-01, 2^-32 s | 32-bit seconds; era 0 ends 2036-02-07; the conversion takes an era, or a pivot instant, and never guesses |
| Excel serial | `double` | 1899-12-30 | Excel believes 1900 was a leap year (a Lotus 1-2-3 compatibility bug): serial 60 is 1900-02-29, which did not occur. The conversion refuses 60, and offsets serials 61 and up by one day. The 1904 date system (Mac) is a second function |
| DOS date/time (zip) | `uint16_t` × 2 | 1980, 2 s | local time with no zone; the conversion produces a `GCHRON_DateTime`, not an instant, and a caller who wants an instant supplies the zone |
| gzip `MTIME` | `uint32_t` | 1970, seconds | `0` means "not available", not the epoch |
| Unix milliseconds | `int64_t` | 1970, ms | JavaScript's `Date.now()` |
| Apple Cocoa | `double` | 2001-01-01, s | `NSDate.timeIntervalSinceReferenceDate` |
| HFS+ | `uint32_t` | 1904-01-01, s | local time in classic HFS, UTC in HFS+ |
| Julian Day, Modified JD | `int64_t` / `double` | §3.3 | MJD = JD − 2,400,000.5 |
| PNG `tIME` | 7 bytes | civil, UTC | year is 2 bytes big-endian; `image` reads it |
| EXIF `DateTime` | 19 bytes | civil, no zone | `YYYY:MM:DD HH:MM:SS` with colons in the date; `OffsetTime` tags (EXIF 2.31) carry the offset separately |
| `struct timeval` | | 1970, s + µs | beside `timespec`, microseconds; the conversion *to* it floors, the same way `gchron_instant_to_unix_micros()` does, so the two cannot disagree |
| ASN.1 `UTCTime` | 13 bytes | civil + zone | `YYMMDDHHMMSSZ`; the two-digit year pivots, and the pivot is a parameter with RFC 5280 §4.1.2.5.1's 50 as the documented default rather than a constant |
| ASN.1 `GeneralizedTime` | ≤25 bytes | civil + zone | `YYYYMMDDHHMMSS[.fff]Z`; written DER-strict - `Z` only, seconds always, no trailing zero in a fraction and no fraction at all when it would be zero - and read looser, since BER allows a comma, absent seconds and an offset |

Every conversion *to* a narrower encoding returns `GCHRON_ERR_RANGE` when the
value does not fit, and none rounds a sub-unit fraction without being asked.

**`SYSTEMTIME` is in the table above and is not implemented.** No
`gchron_interop_to_systemtime()` or `..._from_systemtime()` exists in
`interop.h`; the row describes an encoding this library does not convert.
ASN.1 `UTCTime`, `GeneralizedTime` and `struct timeval` do. The row is left
standing because the gap it records is real; a table of encodings is not
evidence that any of them are reachable, and this one was read that way.

---

## 11. The consumers, and what each one needs

| Consumer | Uses | Notes |
| --- | --- | --- |
| `text` YAML | the YAML 1.1 timestamp grammar; `GCHRON_YamlValue`; canonical output for `!!timestamp` | replaces the `has_timestamp` side-car in `yaml_resolve.c` and `yaml_internal.h` with a `GCHRON_YamlValue` on the scalar; the public `GTEXT_YAML_Timestamp` becomes a thin view or is replaced outright, which is free while `text` has no consumers |
| `text` TOML | the TOML grammar; all four civil/offset types; `TRUNCATE` | TOML's Local Time is the one shape `yaml_resolve.c` cannot hold today |
| `text` JSON Schema | `format`: `date-time`, `date`, `time`, `duration` with `GCHRON_LEAP_MINUTE` | the JSON-Schema-Test-Suite optional vectors become passable |
| `ctang` | everything: parse, zones, arithmetic, LDML and a PHP letter table, the names provider | the first consumer of named zones and of month and day names; where an ICU-backed `GCHRON_Names` would live if `ctang` keeps ICU |
| `compress` | gzip `MTIME`, DOS date/time | via `interop.h`; `compress` currently writes these fields by hand |
| `image` | PNG `tIME`, EXIF `DateTime` and `OffsetTime`, TIFF `DateTime` | via `interop.h` |
| `cjelly` | `GCHRON_Tick` for frame timing; later, a date picker | |
| games | tabular calendars; nine-digit years; the hybrid calendar's gap semantics as a template for a world's own reform | the reason the range in §3.2 is what it is |

**`text` links `chron`** (decided 2026-09-20; §15). Civil time, instants
and the named grammars are a few thousand lines with no data and no OS calls, a provider seam would have to
expose most of their surface anyway, and `text` already depends on `cutil`,
so the DAG stays a DAG (`cutil → chron → text`). The parent `README.md`'s
dependency graph gains the edge when the first `text` commit uses a
`gchron_` symbol.

---

## 12. Correctness: oracles and tests

The principle from `regex`'s `testing.md` applies unchanged: **the oracle is
the authority, and every vector is generated from one, never written from
memory.** The lesson from this suite's own history - a corpus grown from
one's own fixes measures the fixes - applies with particular force to time,
where a person's intuition about DST is the thing under test. Every corpus
below is produced by software this library did not write.

| Claim | Oracle | Driver | On this machine |
| --- | --- | --- | --- |
| civil ↔ epoch day, Gregorian | exhaustive round trip over ±100,000 years (7.3e7 days, seconds of runtime); property check over the full nine-digit range; Python `date.toordinal()` for years 1–9999 | `tests/unit/test_civil.cpp`; `tools/oracle/ordinal.py` | yes |
| the 33 sample dates in every calendar | Reingold & Dershowitz, *Calendrical Calculations*, the sample-data appendix; the `convertdate` package, which implements their algorithms directly | `tools/oracle/calendars.py` → `tests/data/vectors/calendar/{julian,hybrid}.vec`, read by `tests/unit/test_calendar.cpp` | vectors committed; `convertdate` not installed here, so they cannot be regenerated on this machine |
| every zone's every transition | **`zdump -v`** over all zones in the system database: the UTC instant and the civil time, offset, abbreviation and DST flag on both sides of every transition, from the reference implementation of the tzdb itself. Several hundred thousand assertions, regenerated when tzdata updates | `tools/oracle/zdump.py` → `tests/data/vectors/zones/transitions.vec`, beside copies of the TZif files it was asked about in `tests/data/tzif/zoneinfo/`, which are what the test reads | `zdump` 2.41, tzdata 2026c |
| the same, independently | Python 3.13 `zoneinfo` reading the same TZif files through different code | `tools/oracle/zoneinfo_diff.py` + `tools/oracle/gchron_zone.c`, `make check-oracle-zoneinfo` | yes |
| the **embedded** table - the one a Windows build has | two references, because a generated table can be wrong in two ways. **`tzdata.zi`**, the tzdb's own declaration of what a release contains, for the population: every `Z` must be present, every `L` present *as a link to the target it names*, and nothing else present at all. Then **Python `zoneinfo`** again for the offsets, over the same host tree, with a name this distribution does not ship as a file asked under the canonical name `tzdata.zi` gives it - which is how the backward-compatibility names CLDR hands Windows get checked at all | `tools/oracle/embedded_diff.py` + `tools/oracle/gchron_zone.c --db embedded`, `make check-oracle-embedded` | yes; half independent by construction, because the table is generated from the tree the reference reads - it separates two *readers*, not two sources |
| POSIX TZ string evaluation | glibc's own `tzset` + `localtime_r` with `TZ` set to each footer string in the database, across a lattice of instants. The corpus is harvested from the system's own TZif files rather than written out | `tests/conformance/test_posixtz_tzset.cpp` - in process, because the oracle is a libc function | yes, in `make test` |
| civil → instant in a gap or overlap | Python `zoneinfo` with `fold=0` / `fold=1`, and `zdump`'s transition rows | as above | yes |
| RFC 3339, `date`, `time`, `duration` text | JSON-Schema-Test-Suite `tests/draft2020-12/optional/format/{date-time,date,time,duration}.json` | `tools/oracle/jsonschema_format.py` → `tests/data/vectors/parse/`, read by `tests/conformance/test_jsonschema_format.cpp` | fetched by `tools/corpus/fetch.sh` |
| ISO 8601 and RFC 9557 strings | **V8's Temporal**, which is what test262 exercises and whose string format *is* RFC 9557 - the `[America/New_York]` suffix was standardised for it - so asking V8 is the same authority without a corpus to fetch. `ZonedDateTime.from(s, {offset: "reject", disambiguation: "reject"})` against this library's strict defaults, over a lattice of civil times, fractions, offsets, zones and annotation forms | `tools/oracle/gchron_iso.c` + `temporal_diff.js`, `make check-oracle-temporal`. Two classes are **not compared because V8 is the one that is wrong** - it rejects the critical `!`, and rejects an unknown non-critical annotation that RFC 9557 §3.3 leaves it free to ignore - and the differ counts them so that a newer V8 dropping them to zero would be visible. Raising the pin from Node 22 to 24 did not: V8 13.6 rejects both exactly as 12.4 did. A third class is this library's own decision: §3.3 lets a reader with nothing to reconcile take the first of a duplicated key, which it does, while V8 rejects the string | node 24, Temporal behind `--harmony-temporal`; node 25 is unusable - V8 14.1 accepts the flag and leaves `Temporal` undefined |
| LDML pattern semantics | **ICU** `icu::SimpleDateFormat` in the root locale, through a small C++ driver built only when `pkg-config icu-i18n` succeeds. ICU is the definition of what a pattern means and is never linked by the library. Every row is asked of the UTF-8 formatter and of the UTF-16 one | `tools/oracle/icu_format.cpp` + `gchron_format.c` + `ldml_diff.py`, `make check-oracle-ldml` | ICU 78.3 (CLDR 48), built from source in a pinned image: every letter and count, 135 patterns in all, across 7 zones and 11 instants from 883 BCE to 10000. 10,395 of 10,395 agree. ICU's calendar is told to be Gregorian throughout, since its default is Julian before 1582, and the names provider is given root's names, since the gate measures the formatter |
| LDML patterns read backwards (§8.7) | **ICU** again, but as the *writer*: ICU formats an instant, then both sides are handed ICU's own bytes to read | `tools/oracle/ldml_parse_diff.py` + `gchron_scan.c` + `icu_format.cpp`, `make check-oracle-ldml-parse` | ICU 78.3, the same image. 684 of 684, up from 576: `O`, `OOOO` and `ZZZZ` were absent from its corpus while §8.7 refused to read them, and they now read - so ICU's own three shapes for the localized GMT format (`GMT-4`, `GMT+5:45`, `GMT+00:09:21`) are checked rather than excused |
| ECMAScript Date strings, read and written | **V8, JavaScriptCore and SpiderMonkey**, each a separate date parser. The edition's format is compared with V8; every other string accepted must be read the same way by all three, except the exact writer forms the engines misread, which are scored against the fields they name | `tools/oracle/gchron_ecmascript.c` + `ecmascript_diff.py`, `make check-oracle-ecmascript`; the example table by `ecmascript_vectors.py` → `tests/data/vectors/parse/ecmascript_date_parse.vec`, read by `tests/unit/test_ecmascript.cpp` | Node 24, WebKitGTK 2.54.0 and SpiderMonkey 158.0.1, in pinned images |
| `strftime` | the C library's own `strftime` in the C locale: every specifier at twelve chosen moments, then every day of eighty years - about 1.3 million comparisons. The one class they disagree on is asserted as a deviation rather than skipped (§8.8) | `tests/conformance/test_strftime.cpp` - in process, because the oracle is a libc function | yes, in `make test` |
| YAML 1.1 `!!timestamp` | **PyYAML**, the reference implementation of the YAML version that has a timestamp type at all, and the parser most existing 1.1 documents were written against | `tools/oracle/yaml_timestamp.py` + `gchron_yaml.c` → `tests/data/vectors/parse/yaml_timestamp.vec`, read by `tests/conformance/test_yaml_timestamp.cpp` | yes |
| HTTP-date, RFC 5322 | the RFCs' own examples | `tests/unit/test_httpdate.cpp`, which carries them inline; **no committed vectors and no outside driver**, so this row is weaker than every other one here | the examples, yes; an oracle, no |
| leap seconds | the tzdb's *other* file, `/usr/share/zoneinfo/leapseconds` - the same facts restated in zic's syntax by zic's maintainers, so it is not the file the built-in table was generated from | `tools/oracle/leapseconds.py` → `tests/data/vectors/leap/leapseconds.vec`, read by `tests/conformance/test_leapseconds.cpp` | yes; no `right/` zoneinfo on Debian |

Regeneration is `make vectors`, gated per oracle by an environment variable
as `regex` does, and the vectors are committed so that `make test` never
needs an oracle. A CI with the oracles installed regenerates and fails on a
diff; that is how a tzdata upgrade is noticed rather than absorbed.

**`make test` does not compare committed zone vectors with the machine's own
database.** tzdata revises history between releases (2026f moved rows of
America/Sao_Paulo in the 1960s and Asia/Tehran in 1979 from where 2026c had
them), so the transition vectors are read against TZif files committed with
them. The system database is checked live, by `make check-oracle-zoneinfo`.

**Skips are counted, never silent.** A run with no `zdump` says how many
vectors it could not check.

### 12.1 Properties

Beyond the vectors, four identities hold everywhere and are checked by
property tests over random inputs:

1. `to_epoch_day(from_epoch_day(d)) == d` for every calendar and every `d`
   in range.
2. `instant(zoned_from_instant(i, z)) == i` for every zone.
3. `parse(format(x)) identical x` for every named format and every `x` the
   format can represent losslessly; and where a format is lossy (RFC 3339
   drops the zone name) the loss is exactly the documented one.
4. Calendar A → epoch day → calendar B → epoch day → calendar A is the
   identity, for every pair.

### 12.2 Fuzzing

`tests/fuzz/fuzz_tzif.cpp` (the file reader), `fuzz_posix_tz.cpp` (the
footer grammar), `fuzz_parse.cpp` (every text grammar, the first byte
selecting which), `fuzz_ecmascript.cpp` (`Date.parse` over bytes and UTF-16,
which must agree, and the written forms read back), `fuzz_format.cpp` (the pattern compiler and the formatter
against it), `fuzz_duration.cpp`, `fuzz_interop.cpp` (intervals, HTTP and mail
dates, other systems' timestamps, and rounding in a zone), and `fuzz_arith.cpp` (random operation
sequences, for UBSan). Corpora are seeded from the vectors.

### 12.3 The gates are themselves tested

Every row of `regex`'s `testing.md` §9 table applies, and one is added: the
`zdump` differential must fail when a single transition in one vector file
is edited by hand. A conformance runner that cannot be made to fail is not
measuring anything.

This applies to the build gates as much as to the vector runners. A gate is
not tested until it has been *observed to fail* - not reasoned about, run -
and each one here has been.

---

## 13. Code layout

```
include/ghoti.io/chron/
  macros.h libver.h libver_gen.h namespace.h allocator.h    the common set
  core.h        GCHRON_Result (+4), GCHRON_Limits, GCHRON_Error, GCHRON_Diag, units
  civil.h       Date, Time, DateTime, YearMonth, MonthDay, epoch day, JDN, R.D.,
                ISO week, ordinal, day-of-week, nth-weekday helpers
  calendar.h    GCHRON_Calendar, gregory, julian, hybrid, tabular
  duration.h    GCHRON_Duration, balance, until, ISO 8601 duration text
  instant.h     GCHRON_Instant, Interval, exact arithmetic, rounding
  offset.h      GCHRON_OffsetDateTime
  parse.h       every grammar in §8.1 in *both* directions, GCHRON_ParseInfo,
                GCHRON_WriteOptions, the policies. RFC 9557 zones are in zoned.h
  format.h      GCHRON_Format, the compiler, named formats, GCHRON_Names
  zone.h        GCHRON_ZoneDb, GCHRON_Zone, transitions, GCHRON_Resolve
  zoned.h       GCHRON_ZonedDateTime
  ecmascript.h  Date.parse and the Date writers; over zone.h
  clock.h       GCHRON_Clock, GCHRON_Tick
  leap.h        the leap table, GCHRON_TaiInstant
  interop.h     §10
  chron.h       umbrella

src/core/       core.c allocator.c  (result strings, limits, diagnostics,
                checked arithmetic helpers)
src/civil/      civil.c gregory.c hybrid.c tabular.c week.c calendar.c
src/instant/    instant.c duration.c duration_math.c offset.c interval.c
src/parse/      options.c rfc3339.c write_rfc3339.c duration_text.c
                iso8601_duration.c toml.c yaml.c
src/format/     compile.c emit.c utf16.c scan.c named.c names.c
                names_english.c httpdate.c
src/zone/       tzif.c posixtz.c zonedb.c zone.c zoned.c local.c windows_local.c
                rfc9557.c tzdata_embedded.c windows_zones.c  (the last two
                generated)
src/ecmascript/ parse.c write.c
src/clock/      clock.c  (one #ifdef _WIN32 branch)
src/leap/       leap.c tai.c leap_builtin.c (generated)
src/interop/    interop.c
src/chron.c     version

tools/tzdata/   embed.py (IANA source tree → C table); windows_zones.py
                (CLDR → the Windows mapping); fetch-cldr.sh; CLDR_TAG
tools/leap/     embed.py (leap-seconds.list → the built-in table)
tools/oracle/   zdump.py zoneinfo_diff.py zoneinfo_ask.py
                embedded_diff.py gchron_zone.c
                icu_format.cpp ldml_diff.py gchron_format.c
                ldml_parse_diff.py gchron_scan.c
                yaml_timestamp.py gchron_yaml.c
                gchron_iso.c temporal_diff.js
                gchron_ecmascript.c ecmascript_diff.py ecmascript_ask.js
                ecmascript_vectors.py
                jsonschema_format.py ordinal.py calendars.py leapseconds.py
tools/corpus/   fetch.sh for JSON-Schema-Test-Suite; JSON_SCHEMA_COMMIT
tools/fuzz/     seed.py
tools/coverage.sh   line coverage, and the growth-path triage in §12
tests/unit/     one file per header; test_policies.cpp (§3.7); test_roundtrip.cpp
tests/conformance/  one file per differential whose oracle is on the machine
tests/data/vectors/ zones/ parse/ calendar/ leap/
tests/fuzz/     §12.2
```

The writers for the named grammars live in `parse.h` beside the parsers they
invert, so that `parse(write(x))` is one header's promise and so that a
consumer whose only use of this library is `text`'s can produce an RFC 3339
timestamp without linking the pattern compiler. `format.h`'s named
formats (§8.4) are a second route to the same text for a caller who is
already compiling patterns.

`make check-layering` greps for an include of a header that needs data from
one that does not, and fails naming the file, as `regex` does for its
engine/syntax boundary. It is written as a make macro applied once per group
rather than as a loop over a packed string: the forbidden pattern is a regular
alternation and so contains `|` itself, which a loop splitting on `|` cuts in
half - leaving a check that passes on everything, a violation included. It was
in exactly that state when first written, and §12.3's rule caught it: the gate
is verified by adding an include of `instant.h` to `src/civil/week.c` and
watching the build fail.

### 13.1 Allocation

Civil time, instants and the named grammars allocate nothing. The objects that do - `GCHRON_ZoneDb`,
`GCHRON_Zone` (owned by its database), `GCHRON_Format`, a tabular
`GCHRON_Calendar`, the leap table - take a `GCHRON_Allocator` (a typedef of
`GCU_Allocator`) at creation and free through it. Nothing is allocated for
the caller on a failing call, and the `CountingAllocator` pattern from
`regex`'s tests proves it on every failure path.

### 13.2 Limits

| Field | Enforced in | Bounds |
| --- | --- | --- |
| `max_tzif_bytes` | zone loader | size of one TZif file |
| `max_tzdata_bytes` | zone database | size of `tzdata.zi` |
| `max_transitions` | TZif reader | transition records in one zone |
| `max_zone_types` | TZif reader | local-time types in one zone |
| `max_zones` | database | zones loaded and cached; fixed offsets are not counted |
| `max_parse_length` | date and time parsers | bytes of input, or UTF-16 code units |
| `max_format_length` | format compiler | bytes of pattern, or UTF-16 code units |
| `max_format_items` | format compiler | compiled items |
| `max_leap_entries` | leap table | rows in one `leap-seconds.list` |

Zero means no limit; `gchron_limits_default()` fills them; going past one is
`ERR_LIMIT`. Every reader in the table takes a `const GCHRON_Limits *`, and
NULL means the default.

`max_leap_entries` was the exception until 2026-12-22, and it is worth keeping
the shape of the mistake. The leap-table readers took no limits argument, so
`gchron_leap_table_parse()` called `gchron_limits_default()` itself and read
`max_leap_entries` from *that* - a caller tightening the cap changed nothing,
and there was no argument it could have passed to change it either. The field
was a constant wearing a struct member's clothes, which is the failure the
paragraph below is about arriving by a different road: not a limit nothing
reads, but a limit only its own default reaches. Nothing here enforced it
against a caller's value, no test watched it fire, and the only sign was the
sentence in `core.h` saying so. The row that goes past the cap now reports
`ERR_LIMIT` with no diagnostic rather than `DIAG_LEAP_TABLE_MALFORMED`, which
claimed a line had not parsed about a line that had.

These nine fields are all that `GCHRON_Limits` carries, because it carries
only the fields something enforces. A limit nothing reads is a promise nothing keeps, and this
suite has the scar: `regex` declared table flags it never consulted, and the
mechanism they implied was designed twice before anyone noticed the field was
dead.

### 13.3 Threads

Value types are values. `GCHRON_Zone`, `GCHRON_Format` and `GCHRON_Calendar`
are immutable once created and may be shared. `GCHRON_ZoneDb` is internally
synchronised (§6.2). The leap table is immutable once loaded. There is no
other shared state.

---

## 14. Non-goals for the first stable release

- **CLDR data.** Names in any language but English come through the
  provider (§8.5). Shipping CLDR is shipping ICU's problem.
- **Astronomy.** No sunrise, no equation of time, no ΔT, no astronomical
  Julian Date with a fraction, and therefore no Chinese or astronomical
  Persian calendar. The JDN integer is arithmetic and stays.
- **Recurrence rules** (RFC 5545 `RRULE`). The primitives they need -
  nth-weekday-of-month, next transition, `MonthDay` - are here, and `RRULE`
  is a module a calendar application would add.
- **Business calendars.** Holidays and working days are policy.
- **ISO 8601-2 extended date/time (EDTF)** - uncertain and approximate
  dates, seasons, sets. Wanted by historians and possibly by games; a
  later module, and the civil types are designed not to preclude it.
- **A different length of day** (§5.5).
- **Locale-dependent behaviour of any kind.** Nothing reads `LC_*`.
- **Smearing.** The library reports the instants the OS gives it; a smeared
  clock is the OS's decision and is invisible here.
- **Waiting.** Nothing here sleeps, and no function blocks. Deadlines are
  expressible - `gchron_tick_add()`, and the milliseconds `poll()` wants -
  because that is arithmetic. Performing the wait is not; see §15 decision 8.

---

## 15. Decisions

Listed so that they were decided on purpose. The first three were put to
the author and answered on 2026-09-20; the rest stand as recommended until
someone objects.

1. **`text` links `chron`.** Decided: yes (§11).
2. **Embedded tzdata is in the first release, as a fallback.** Decided: yes,
   with the operating system's database preferred because it is the copy
   someone is updating. §6.2's `gchron_zonedb_default()` is the shape that
   came out of it: the newer of the two by version, the embedded table where
   there is no system database, and the source always queryable. The
   embedded release is pinned in the Makefile and fetched by
   `tools/tzdata/fetch.sh`.
3. **`GCHRON_` is the prefix.** Decided: yes.
4. **Unified `GCHRON_Duration` (Temporal) versus split `Period`/`Duration`
   (`java.time`).** §4.1 recommends unified, with the distinction enforced by
   the operation. The author's earlier note in conversation recommended the
   split; this document changes that recommendation, and says why.
5. **Default `GCHRON_Resolve`.** `REJECT`, by the rule in §3.7. Temporal
   defaults to `COMPATIBLE`, and a caller who wants what Temporal does
   writes the word.
6. **LDML as the native pattern syntax.** §8.3. The alternative is
   `strftime`, which cannot express a zone identifier or an era.
7. **Nine-digit years** (§3.2) rather than the full `int32_t` range. The
   guard band is what makes the overflow proofs trivial.
8. **The library does not sleep.** Recommended, not yet put to the author.
   `gchron_sleep_until(tick)` is a reasonable thing to want - it is
   cross-platform work with real edges (`EINTR` retry against an absolute
   deadline so a restarted wait does not extend it, `clock_nanosleep` with
   `TIMER_ABSTIME` where it exists, and Windows having no absolute wait at
   all) and every consumer that needs it will write it worse. Against that:
   §3.8 has no globals and §9 has no ambient clock precisely so that a test
   can pin time, and a function that genuinely blocks is the one thing in the
   library a test cannot make instant. It would also be the first call here
   that can be interrupted by a signal, which is a different contract from
   everything around it. The recommendation is that chron makes the wait
   *computable* - `gchron_tick_add()` and the saturating millisecond
   conversion - and leaves performing it to whatever already
   owns the event loop. Revisit if two consumers ask.

---


## References

- RFC 3339, *Date and Time on the Internet: Timestamps* (2002); §4.3 on
  `-00:00`, §5.6 grammar, §5.7 restrictions.
- RFC 9557, *Date and Time on the Internet: Timestamps with Additional
  Information* (2024) - the `[Zone]` and `[u-ca=]` suffixes. §3.2 registers
  keys and reserves `_`-initial ones for controlled experiments, §3.3 is
  elective versus critical consumption and the duplicate-key rule, §3.4 is
  the inconsistent-offset rule, §4.1 the ABNF, §5 the `u-ca` key.
- RFC 8536, *The Time Zone Information Format (TZif)* (2019); `tzfile(5)`
  for the version-4 additions.
- POSIX.1-2024, *Environment Variables*, `TZ` - including the extended
  −167..167 hour range for transition times.
- RFC 9110 §5.6.7, *Date/Time Formats* (HTTP); RFC 5322 §3.3 and §4.3.
- ISO 8601-1:2019 and ISO 8601-2:2019.
- TOML v1.0.0, *Offset Date-Time*, *Local Date-Time*, *Local Date*, *Local
  Time*.
- Unicode TR35 Part 4, *Dates* - the LDML pattern letters.
- Howard Hinnant, *chrono-Compatible Low-Level Date Algorithms* -
  `days_from_civil` and `civil_from_days`, with their verified ranges.
- Edward M. Reingold and Nachum Dershowitz, *Calendrical Calculations: The
  Ultimate Edition* (2018) - the calendar algorithms and the sample-date
  tables used as vectors.
- 27th CGPM (2022), Resolution 4 - on the future of leap seconds.
- The Temporal proposal (TC39) - `disambiguation`, `overflow`, the unified
  duration, the treatment of `:60`; and its authors' record of what `Date`
  got wrong.
- Stephen Colebourne, *java.time* design notes, and ThreeTen-Extra's
  `UtcInstant`/`TaiInstant` for the leap-second-aware types kept out of the
  core.
- Jon Skeet, *Noda Time* design rationale - on the separation of
  `Instant`, `LocalDateTime` and `ZonedDateTime`.
