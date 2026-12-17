#!/usr/bin/env python3
"""Write the example table of the legacy `Date.parse` grammar as vectors.

    ecmascript_vectors.py --out tests/data/vectors/parse

The rows are chosen here; the values are the engines'. A row the grammar
accepts is written only if V8, JavaScriptCore and SpiderMonkey give one time
value for it, and a row outside the grammar is written as NaN, with what the
engines made of it left out. Local time is UTC.
"""

import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import oracle_env

ASK = os.path.join(HERE, "ecmascript_ask.js")

ACCEPTED = [
    # RFC 2822 and RFC 1123.
    ("Tue, 03 Jun 2025 10:00:00 GMT", "RFC 1123"),
    ("Tue, 3 Jun 2025 10:00:00 +0530", "RFC 2822 numeric zone"),
    ("Tue, 03 Jun 2025 10:00:00 -08:00", "numeric zone with a colon"),
    ("Tue, 03 Jun 2025 10:00 UT", "UT, no seconds"),
    ("Tue, 03 Jun 2025 10:00:00 UTC", "UTC"),
    ("Tue, 03 Jun 2025 10:00:00 EST", "US zone"),
    ("Tue, 03 Jun 2025 10:00:00 EDT", "US zone"),
    ("Tue, 03 Jun 2025 10:00:00 CST", "US zone"),
    ("Tue, 03 Jun 2025 10:00:00 CDT", "US zone"),
    ("Tue, 03 Jun 2025 10:00:00 MST", "US zone"),
    ("Tue, 03 Jun 2025 10:00:00 MDT", "US zone"),
    ("Tue, 03 Jun 2025 10:00:00 PST", "US zone"),
    ("Tue, 03 Jun 2025 10:00:00 pdt", "US zone, any case"),
    ("Tuesday, 03 Jun 2025 10:00:00 GMT+0200", "full weekday, GMT offset"),
    ("Mon, 03 Jun 2025", "a wrong weekday is ignored"),
    ("Tue,03 June 2025", "no space after the comma before a digit"),
    ("3 Jun 2025", "D Mon YYYY"),
    ("3 Jun, 2025 23:59:59", "D Mon, YYYY"),
    ("03 Jun 25", "two-digit year"),
    # Mon D, YYYY.
    ("Jun 3, 2025", "Mon D, YYYY"),
    ("June 3 2025", "full month, no comma"),
    ("JUN 3 , 2025 10:00", "any case, space before the comma"),
    ("Jun 3,2025, 10:00:05", "comma before the time"),
    ("Jun 3, 2025 10:00 PM", "PM"),
    ("Jun 3, 2025 12:00 AM", "midnight"),
    ("Jun 3, 2025 12:00 PM", "noon"),
    ("Jun 3, 2025 10:00:00+0100", "zone touching the seconds"),
    ("Jun 3, 2025 10:00 pm+0100", "zone touching PM"),
    ("Jun 3, 2025 10:00 +0100", "zone after a space"),
    ("Jun 3, 2025 GMT", "zone with no time"),
    ("Jun 3, 2025, EST", "zone after a comma"),
    ("Jun 3, 2025 GMT-08:00", "GMT offset with no time"),
    ("Jun 31, 2025", "a day past the month's end rolls over"),
    ("Jun 3, 49", "a year below 50 is 20xx"),
    ("Jun 3, 50", "a year from 50 to 99 is 19xx"),
    ("Jun 3, 0099", "the window is by value, not width"),
    ("Jun 3, 100", "year 100"),
    ("Jun 3, 12345", "five-digit year"),
    ("Sep 13 275760 GMT", "the last time value"),
    ("  Jun\t3\n2025  ", "ASCII white space"),
    ("Jun 3 2025 10:00 GMT (a (b) c)", "a nested comment"),
    ("Jun 3 2025 10:00 GMT(x)", "a comment touching a zone name"),
    # M/D/YYYY.
    ("6/3/2025", "M/D/YYYY"),
    ("06/03/2025 10:00:00", "with a time"),
    ("6/3/2025 1:00 PM", "with PM"),
    ("6/3/25, 10:00", "two-digit year and a comma"),
    ("Tue 6/3/2025", "with a weekday"),
    ("2/30/2025", "rolls over"),
    # YYYY/M/D.
    ("2025/6/3", "YYYY/M/D"),
    ("2025/06/03 10:00 GMT", "with a time and zone"),
    # The spaced and short forms of the Date Time String Format.
    ("2025-06-03 10:00", "a space for the T"),
    ("2025-06-03 10:00:00.123", "with a fraction"),
    ("2025-06-03T10:00:00.5Z", "one fraction digit"),
    ("2025-06-03T10:00:00.12+05:30", "two fraction digits"),
    # What toString, toDateString and toUTCString write.
    ("Tue Jun 03 2025 10:00:00 GMT+0000 (Coordinated Universal Time)",
     "toString with a name"),
    ("Tue Jun 03 2025 10:00:00 GMT-0700", "toString"),
    ("Tue Jun 03 2025", "toDateString"),
    ("Tue, 03 Jun 2025 10:00:00 GMT", "toUTCString"),
]

REFUSED = [
    ("Jun 3, 2025 10:00:00 Z", "Z"),
    ("2025-06-03 10:00:00Z", "a zone after the spaced form"),
    ("2025-06-03 GMT", "a zone after a dashed date"),
    ("2025-06-03Z", "Z with no time"),
    ("2025-06-03t10:00:00z", "lower case"),
    ("2025-06-03T10:00:00.1234Z", "four fraction digits"),
    ("2025-6-3", "unpadded dashed date"),
    ("2025-02-30 10:00", "no such day, spaced form"),
    ("0099-06-03 10:00", "spaced form below year 100"),
    ("Jun 3, 2025 10:00:00.5", "a fraction outside the dashed forms"),
    ("Jun 3, 2025 24:00", "hour 24"),
    ("Jun 3, 2025 13:00 PM", "hour past 12 with PM"),
    ("Jun 3, 2025 10:60", "minute 60"),
    ("Jun 3, 2025 10", "an hour alone"),
    ("Jun 3, 2025 10:00PM", "PM touching the time"),
    ("Jun 3, 2025 10:00+0100", "a zone touching H:MM"),
    ("Jun 3, 2025 +0100", "a numeric zone with no time"),
    ("Jun 3, 2025 10:00 +0030", "an offset under an hour"),
    ("Jun 3, 2025 10:00 +1", "a short zone"),
    ("Jun 3, 2025 10:00 CET", "another zone name"),
    ("Jun 3, 2025 10:00GMT", "a name touching the time"),
    ("4 Jun , 2025", "space before the comma after D Mon"),
    ("Tue\t3 Jun 2025", "a tab after the weekday"),
    ("Tue,Jun 3 2025", "a month touching the comma"),
    ("Jun 32, 2025", "day 32"),
    ("13/3/2025", "month 13"),
    ("0012/6/3", "a first number that is a month"),
    ("6-3-2025", "dashes"),
    ("6.3.2025", "dots"),
    ("Jun 2025", "no day"),
    ("Jun 3", "no year"),
    ("Jun 3, 2025 x", "trailing word"),
    ("Jun 3, -000001", "a negative year"),
    ("Jun 3, 2025 ", "a no-break space"),
    ("Sep 14 275760", "past the last time value"),
]


def ask(name, tool, lines):
    finished = subprocess.run(
        oracle_env.command(name, [tool, ASK], env={"TZ": "UTC"}),
        input="".join(l + "\n" for l in lines), capture_output=True,
        text=True, env=dict(os.environ, TZ="UTC"))
    if finished.returncode != 0:
        sys.stderr.write(finished.stderr)
        raise SystemExit("%s failed" % name)
    return finished.stdout.split("\n")[:-1]


def escape(text):
    out = ""
    for byte in text.encode("utf-8"):
        out += chr(byte) if 32 <= byte < 127 and byte != 92 else "\\x%02x" % byte
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()

    lines = ["p " + t.encode("utf-8").hex() for t, _ in ACCEPTED]
    answers = [ask(n, t, lines) for n, t in
               (("node", "node"), ("jsc", "jsc"), ("spidermonkey", "js"))]
    rows = []
    for index, (text, what) in enumerate(ACCEPTED):
        values = {a[index] for a in answers}
        if len(values) != 1 or "NaN" in values:
            sys.stderr.write("the engines do not agree on %r: %s\n"
                             % (text, [a[index] for a in answers]))
            return 1
        rows.append("%s\t%s\t%s" % (values.pop(), escape(text), what))
    rows += ["NaN\t%s\t%s" % (escape(t), what) for t, what in REFUSED]

    path = os.path.join(args.out, "ecmascript_date_parse.vec")
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(
            "# The legacy Date.parse grammar: example strings.\n"
            "# Values are those of V8, JavaScriptCore and SpiderMonkey with\n"
            "# local time as UTC; NaN marks a string outside the grammar.\n"
            "# Generated by tools/oracle/ecmascript_vectors.py; do not edit.\n"
            "# time-value|NaN <TAB> escaped-text <TAB> description\n")
        handle.write("".join(r + "\n" for r in rows))
    print("%d rows written to %s" % (len(rows), path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
