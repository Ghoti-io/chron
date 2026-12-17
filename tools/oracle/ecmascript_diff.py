#!/usr/bin/env python3
"""ECMAScript's Date strings against V8, JavaScriptCore and SpiderMonkey.

    ecmascript_diff.py --driver <path to gchron_ecmascript>

Three claims, over generated strings and time values:

  * A string in the edition's Date Time String Format gives V8's answer, a
    time value or NaN.
  * Any other string the library accepts gives that same time value in all
    three engines. A string it refuses and the engines accept is outside the
    grammar, which is the library's to choose; it is counted, not a failure.
  * The five writers give what all three engines' methods give, the zone name
    aside.

The one class where the library does not follow the engines is the exact
output of `toString` and `toUTCString` which an engine does not read back: a
year below 100 or below zero, or an offset under an hour. The edition requires
it to read back (section 21.4.3.2), so it is scored against the time value its
fields name, computed here, and counted.

Everything is run twice, with local time as UTC and as America/New_York; the
second population stays in years where the engines' zone data and the
system's describe the same rules.
"""

import argparse
import os
import random
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import oracle_env

ASK = os.path.join(HERE, "ecmascript_ask.js")
ENGINES = (("node", "node"), ("jsc", "jsc"), ("spidermonkey", "js"))
MAX_MS = 8640000000000000

WEEKDAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun", "Monday",
            "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
            "Sunday", "tue", "SAT"]
MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep",
          "Oct", "Nov", "Dec"]
LONG_MONTHS = ["January", "February", "March", "April", "May", "June",
               "July", "August", "September", "October", "November",
               "December"]
ZONES = ["GMT", "gmt", "UT", "UTC", "utc", "EST", "EDT", "CST", "CDT", "MST",
         "MDT", "PST", "PDT", "pst"]
SPACE = [" ", " ", " ", " ", "  ", "\t", "\n", "\r\n", "\f", "\v"]
NOISE = list("0123456789 :/-+.,()TZzAPMGUCESDadnouyJ\t") + ["\u00a0", "\u00e9"]

ISO = re.compile(
    r"(\d{4}|[+-]\d{6})(-\d\d(-\d\d)?)?"
    r"(T\d\d:\d\d(:\d\d(\.\d{3})?)?(Z|[+-]\d\d:\d\d)?)?\Z", re.ASCII)
DAY_NAME = "(?:Mon|Tue|Wed|Thu|Fri|Sat|Sun)"
MONTH_NAME = "(?:%s)" % "|".join(MONTHS)
YEAR = r"(-?(?:\d{4}|[1-9]\d{4,5}))"
EXACT = re.compile(
    "(?:" + DAY_NAME + " " + MONTH_NAME + r" \d\d " + YEAR
    + r" \d\d:\d\d:\d\d GMT[+-]\d{4}(?: \([^()]*\))?|" + DAY_NAME + r", \d\d "
    + MONTH_NAME + " " + YEAR + r" \d\d:\d\d:\d\d GMT)\Z", re.ASCII)


def days_from_civil(year, month, day):
    """Days from 1970-01-01 in the proleptic Gregorian calendar."""
    year -= month <= 2
    era = year // 400
    of_era = year - era * 400
    of_year = (153 * ((month + 9) % 12) + 2) // 5 + day - 1
    return (era * 146097 + of_era * 365 + of_era // 4 - of_era // 100
            + of_year - 719468)


def expected(text):
    """What an exact toString or toUTCString shape names, as Date.parse's
    answer: the time value, or NaN."""
    match = re.match(r"\w{3} (\w{3}) (\d\d) (-?\d+) (\d\d):(\d\d):(\d\d) "
                     r"GMT([+-])(\d\d)(\d\d)", text)
    if match:
        month, day, year, hour, minute, second, sign, oh, om = match.groups()
    else:
        day, month, year, hour, minute, second = re.match(
            r"\w{3}, (\d\d) (\w{3}) (-?\d+) (\d\d):(\d\d):(\d\d)",
            text).groups()
        sign, oh, om = "+", "0", "0"
    seconds = (days_from_civil(int(year), MONTHS.index(month) + 1, int(day))
               * 86400 + int(hour) * 3600 + int(minute) * 60 + int(second))
    seconds -= (-1 if sign == "-" else 1) * (int(oh) * 3600 + int(om) * 60)
    millis = seconds * 1000
    return str(millis) if abs(millis) <= MAX_MS else "NaN"


def in_range(text):
    """Whether an exact shape's fields are ones the writers could have meant:
    a day the month has and a time of day."""
    words = text.replace(",", "").split()
    if words[1] in MONTHS:
        month, day, year, time = words[1], words[2], words[3], words[4]
    else:
        day, month, year, time = words[1], words[2], words[3], words[4]
    length = [31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31]
    year = int(year)
    leap = year % 4 == 0 and (year % 100 != 0 or year % 400 == 0)
    index = MONTHS.index(month)
    hour, minute, second = (int(x) for x in time.split(":"))
    offset = re.search(r"GMT[+-](\d\d)(\d\d)", text)
    if offset and (int(offset.group(1)) > 23 or int(offset.group(2)) > 59):
        return False
    return (1 <= int(day) <= length[index] - (index == 1 and not leap)
            and hour <= 23 and minute <= 59 and second <= 59
            and words[3] != "-0000")


def the_editions(text):
    """Whether an exact writer shape is one the engines read back wrongly: a
    year below 100, which they window or refuse, or an offset under an hour,
    whose minutes one of them reads as hours. The edition requires both to
    read back, so these are scored against the fields and not the engines."""
    match = EXACT.match(text)
    if not match or not in_range(text):
        return False
    offset = re.search(r"GMT[+-](\d\d)(\d\d)", text)
    return (int(match.group(1) or match.group(2)) < 100
            or bool(offset) and offset.group(1) == "00"
            and offset.group(2) != "00")


def valid_iso(text):
    """Whether a string shaped like the format is an instance of it."""
    match = ISO.match(text)
    if not match or text.startswith("-000000"):
        return False
    month = int(match.group(2)[1:3]) if match.group(2) else 1
    day = int(match.group(3)[1:3]) if match.group(3) else 1
    if not (1 <= month <= 12 and 1 <= day <= 31):
        return False
    if match.group(4):
        hour, minute = int(match.group(4)[1:3]), int(match.group(4)[4:6])
        second = int(match.group(5)[1:3]) if match.group(5) else 0
        if hour > 24 or minute > 59 or second > 59:
            return False
        if hour == 24 and (minute or second
                           or int((match.group(6) or ".0")[1:])):
            return False
    zone = match.group(7)
    if zone and zone != "Z" and (int(zone[1:3]) > 23 or int(zone[4:]) > 59):
        return False
    return True


def number(rng, low, high, width=2):
    value = rng.randint(low, high)
    return str(value) if rng.random() < 0.4 else str(value).zfill(width)


def year(rng, modern):
    if modern:
        return str(rng.randint(1970, 2036))
    pick = rng.random()
    if pick < 0.6:
        return str(rng.randint(1900, 2100))
    if pick < 0.7:
        return str(rng.randint(0, 120)).zfill(rng.choice([2, 4, 6]))
    if pick < 0.8:
        return str(rng.randint(100, 1899))
    if pick < 0.9:
        return str(rng.randint(2101, 275000))
    return str(rng.choice([1, 9, 275760, 275761, 999999, 1000000, 49, 50]))


def clock(rng):
    out = "%s:%s" % (number(rng, 0, 25), str(rng.randint(0, 61)).zfill(2))
    if rng.random() < 0.6:
        out += ":" + str(rng.randint(0, 61)).zfill(2)
    return out


def offset(rng):
    return "%s%02d%s%02d" % (rng.choice("+-"), rng.randint(0, 24),
                             rng.choice(["", ":"]), rng.randint(0, 60))


def legacy(rng, modern):
    space = lambda: rng.choice(SPACE)
    out = space() if rng.random() < 0.05 else ""
    if rng.random() < 0.4:
        out += rng.choice(WEEKDAYS) + rng.choice([", ", " ", ",", " , "])
    month = rng.randint(1, 12)
    name = rng.choice([MONTHS[month - 1], LONG_MONTHS[month - 1],
                       MONTHS[month - 1].upper(), MONTHS[month - 1].lower()])
    day = number(rng, 0, 32)
    comma = lambda: rng.choice([space(), space(), ", ", ",", " , "])
    form = rng.randrange(4)
    if form == 0:
        out += name + space() + day + comma() + year(rng, modern)
    elif form == 1:
        out += day + space() + name + comma() + year(rng, modern)
    elif form == 2:
        out += "%s/%s/%s" % (number(rng, 0, 13), day, year(rng, modern))
    else:
        out += "%s/%s/%s" % (year(rng, modern).zfill(4), number(rng, 0, 13),
                             day)
    if rng.random() < 0.7:
        out += rng.choice([space(), space(), ", ", ","]) + clock(rng)
        if rng.random() < 0.3:
            out += space() + rng.choice(["AM", "PM", "am", "pm"])
    if rng.random() < 0.5:
        pick = rng.random()
        if pick < 0.45:
            out += space() + rng.choice(ZONES)
        elif pick < 0.75:
            out += rng.choice([space(), ""]) + offset(rng)
        else:
            out += space() + rng.choice(["GMT", "UTC", "gmt"]) + offset(rng)
    if rng.random() < 0.15:
        out += rng.choice([" ", " ", ""]) + rng.choice(
            ["(x)", "()", "(a (b) c)", "(Central European Summer Time)",
             "(\u00e9)", "(a", "a)"])
    if rng.random() < 0.05:
        out += space()
    return out


def iso(rng, modern):
    if not modern and rng.random() < 0.15:
        out = rng.choice("+-") + str(rng.choice(
            [0, 1, 2025, 271821, 275760, 275761,
             rng.randint(0, 999999)])).zfill(6)
    else:
        out = year(rng, modern).zfill(4)[-4:]
    parts = rng.choice([0, 1, 2, 2, 2])
    if parts >= 1:
        out += "-%02d" % rng.randint(0, 13)
    if parts >= 2:
        out += "-%02d" % rng.randint(0, 32)
    if rng.random() < 0.7:
        out += "T%02d:%02d" % (rng.randint(0, 25), rng.randint(0, 60))
        if rng.random() < 0.7:
            out += ":%02d" % rng.randint(0, 60)
            if rng.random() < 0.6:
                digits = rng.choice([3, 3, 3, 1, 1, 2, 2, 4, 6, 9])
                out += "." + "".join(rng.choice("0123456789")
                                     for _ in range(digits))
        if rng.random() < 0.6:
            out += rng.choice(["Z", offset(rng), offset(rng)])
    if rng.random() < 0.15:
        out = out.replace("T", " ")
    return out


def written(rng, modern):
    """The shapes toString and toUTCString write, over every year."""
    if modern:
        value = rng.randint(1970, 2036)
    else:
        value = rng.choice([rng.randint(-99, 99), rng.randint(100, 9999),
                            rng.randint(-271820, 275759)])
    shown = ("-" if value < 0 else "") + str(abs(value)).zfill(4)
    month = rng.choice(MONTHS)
    day = "%02d" % rng.randint(1, 28)
    time = "%02d:%02d:%02d" % (rng.randint(0, 23), rng.randint(0, 59),
                               rng.randint(0, 59))
    if rng.random() < 0.5:
        return "%s, %s %s %s %s GMT" % (rng.choice(WEEKDAYS[:7]), day, month,
                                        shown, time)
    zone = "%s%02d%02d" % (rng.choice("+-"), rng.randint(0, 14),
                           rng.choice([0, 30, 45]))
    return "%s %s %s %s %s GMT%s%s" % (
        rng.choice(WEEKDAYS[:7]), month, day, shown, time, zone,
        rng.choice(["", " (x)"]))


def mutate(rng, text):
    chars = list(text)
    for _ in range(rng.choice([1, 1, 2])):
        at = rng.randrange(len(chars) + 1)
        pick = rng.randrange(3)
        if pick == 0:
            chars.insert(at, rng.choice(NOISE))
        elif chars:
            at = min(at, len(chars) - 1)
            if pick == 1:
                del chars[at]
            else:
                chars[at] = rng.choice(NOISE)
    return "".join(chars)


# DST edges, and the strings a reader of the grammar would try first.
FIXED = [
    "2025-03-09T02:30:00", "2025-11-02T01:30:00", "March 9 2025 2:30",
    "November 2 2025 1:30", "3/9/2025 2:00 AM", "11/2/2025 1:00 AM",
    "2025-03-09 02:30", "2025-11-02T24:00", "Sep 13 275760 GMT",
    "Sep 13 275760 00:00:01 GMT", "+275760-09-13T00:00:00.000Z",
    "-271821-04-20T00:00:00.000Z", "-271821-04-19T23:59:59.999Z",
    "Sun, 06 Nov 1994 08:49:37 GMT", "Sun Nov  6 08:49:37 1994",
    "Sunday, 06-Nov-94 08:49:37 GMT", "Tue Jun 03 0099",
]


def strings(rng, modern, count):
    out = list(FIXED)
    for index in range(count):
        make = (iso, legacy, legacy, written)[index % 4]
        text = make(rng, modern)
        if rng.random() < 0.2:
            text = mutate(rng, text)
        if text and "\0" not in text:
            out.append(text)
    return out


def times(rng, modern, count):
    if modern:
        low, high = 0, 2114380800000
        out = [rng.randint(low, high) for _ in range(count)]
        # Before 1883 the zone keeps local mean time, an offset with seconds.
        out += [-5000000000000, -2717650800000, -2717650800001, -1]
    else:
        out = [rng.randint(-MAX_MS, MAX_MS) for _ in range(count)]
        out += [rng.randint(-70000000000000, 260000000000000)
                for _ in range(count)]
        out += [0, -1, 1, MAX_MS, -MAX_MS, -62167219200000,
                -62167219200001, 253402300799999, 253402300800000]
    return out


def ask(command, lines, env=None):
    finished = subprocess.run(command, input="".join(l + "\n" for l in lines),
                              capture_output=True, text=True, env=env)
    if finished.returncode != 0:
        sys.stderr.write(finished.stderr)
        raise SystemExit("ecmascript_diff: %s failed" % command[0])
    out = finished.stdout.split("\n")[:-1]
    if len(out) != len(lines):
        raise SystemExit("ecmascript_diff: %s answered %d of %d"
                         % (command[0], len(out), len(lines)))
    return out


def library(driver, zone, lines):
    return ask([driver] + ([zone] if zone != "UTC" else []), lines)


def engine(name, tool, zone, lines):
    env = dict(os.environ, TZ=zone)
    return ask(oracle_env.command(name, [tool, ASK], env={"TZ": zone}), lines,
               env)


def p(text):
    return "p " + text.encode("utf-8").hex()


def run_zone(driver, zone, seed, count, failures, counts):
    rng = random.Random(seed)
    modern = zone != "UTC"
    texts = strings(rng, modern, count)
    lines = [p(t) for t in texts]
    ours = library(driver, zone, lines)
    theirs = {n: engine(n, t, zone, lines) for n, t in ENGINES}

    round_trip = []
    for index, text in enumerate(texts):
        mine = ours[index]
        three = [theirs[n][index] for n, _ in ENGINES]
        if valid_iso(text):
            counts["iso"] += 1
            counts["accepted"] += mine != "NaN"
            if mine != three[0]:
                failures.append("%s iso %r: library %s, V8 %s"
                                % (zone, text, mine, three[0]))
        elif the_editions(text):
            counts["edition"] += 1
            round_trip.append((text, mine))
        elif mine != "NaN":
            counts["accepted"] += 1
            counts["agreed"] += 1
            if set(three) != {mine}:
                failures.append("%s %r: library %s, engines %s"
                                % (zone, text, mine, " ".join(three)))
        elif len(set(three)) == 1 and three[0] != "NaN":
            counts["outside_agreed"] += 1
        else:
            counts["outside"] += 1

    # An exact writer string must read as the time value its fields name,
    # computed here without the library.
    for text, value in round_trip:
        want = expected(text)
        if value != want:
            failures.append("%s %r: read as %s, not %s"
                            % (zone, text, value, want))

    values = times(rng, modern, count // 10)
    lines = ["w %d" % v for v in values]
    ours = library(driver, zone, lines)
    for n, t in ENGINES:
        other = engine(n, t, zone, lines)
        for value, mine, theirs_line in zip(values, ours, other):
            counts["writes"] += 1
            if mine != theirs_line:
                failures.append("%s write %d: library %r, %s %r"
                                % (zone, value, mine, n, theirs_line))

    # And what the writers wrote reads back, to the second.
    back = []
    for value, line in zip(values, ours):
        out = line.split("\t")
        second = value // 1000 * 1000
        back += [(value, p(out[0]), value), (value, p(out[1]), second),
                 (value, p(out[4]), second)]
    answers = library(driver, zone, [b[1] for b in back])
    for (value, line, want), got in zip(back, answers):
        counts["round_trips"] += 1
        if got != str(want):
            failures.append("%s round trip %d: %s read %s, not %d"
                            % (zone, value, bytes.fromhex(line[2:]), got,
                               want))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--driver", required=True)
    parser.add_argument("--seed", type=int, default=262)
    parser.add_argument("--count", type=int, default=60000)
    args = parser.parse_args()

    failures = []
    counts = dict.fromkeys(("iso", "accepted", "agreed", "edition", "outside",
                            "outside_agreed", "writes", "round_trips"), 0)
    for zone in ("UTC", "America/New_York"):
        run_zone(args.driver, zone, args.seed, args.count, failures, counts)

    for line in failures[:40]:
        print(line)
    print("ecmascript: %(iso)d Date Time String Format strings against V8; "
          "%(agreed)d others accepted and asked of three engines; %(edition)d "
          "exact writer forms the engines misread; %(outside)d refused that the "
          "engines do not agree on; %(outside_agreed)d refused that they do; "
          "%(writes)d written rows; %(round_trips)d round trips" % counts)
    if not counts["agreed"] or not counts["iso"] or not counts["writes"]:
        print("ecmascript: a population was empty")
        return 1
    print("ecmascript: %d disagreements" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
