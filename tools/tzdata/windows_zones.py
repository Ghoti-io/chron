#!/usr/bin/env python3
"""Generate src/zone/windows_zones.c from CLDR's windowsZones.xml.

Windows does not name its time zones the way the rest of the world does. It
says "Pacific Standard Time" where the tzdb says `America/Los_Angeles`, and
`GetDynamicTimeZoneInformation()` returns the former. CLDR publishes the
mapping between them, and this turns it into a table.

**The XML is not committed and not fetched by the build.** It is somebody
else's data, it is reproducible from a URL and a tag, and a copy here would be
a snapshot that quietly stops matching what Windows and CLDR agree on - the
same reasoning tools/corpus/fetch.sh gives for the JSON Schema suite. Get it
with:

    tools/tzdata/fetch-cldr.sh

and then run this. Without it there is no table, and gchron_zone_id_from_windows()
is not built: design.md's rule is that what a phase cannot do is absent rather
than stubbed, and a mapping table with no rows would answer every lookup
"unknown" and look exactly like one that was asked about a zone Windows has
since added.

Usage:
    tools/tzdata/windows_zones.py [windowsZones.xml] [-o output]
"""

import argparse
import os
import pathlib
import sys
import xml.etree.ElementTree as ElementTree

DEFAULT_PATHS = [
    "third_party/cldr/windowsZones.xml",
    "/usr/share/unicode/cldr/common/supplemental/windowsZones.xml",
]


def parse(path):
    """Return [(windows_name, territory, [iana ids])], and the CLDR version."""
    tree = ElementTree.parse(path)
    root = tree.getroot()

    # CLDR records two versions on <mapTimezones>, and neither is the CLDR
    # release: `typeVersion` is the tzdata release the IANA identifiers were
    # taken from, and `otherVersion` is Microsoft's own. The <version> element
    # holds an unexpanded "$Revision$" and says nothing.
    #
    # What matters for auditing is which release of *this file* was used, so
    # the CLDR tag is read from tools/tzdata/CLDR_TAG - the same tag
    # fetch-cldr.sh downloaded by - and the tzdata version is carried beside
    # it, because a mapping generated against a years-old tzdata may name
    # zones the tzdb has since renamed.
    node = root.find(".//mapTimezones")
    type_version = node.get("typeVersion") if node is not None else None

    tag = None
    tag_file = pathlib.Path(__file__).resolve().parent / "CLDR_TAG"
    if tag_file.exists():
        tag = tag_file.read_text().strip() or None

    if tag and type_version:
        version = "%s (tzdata %s)" % (tag, type_version)
    else:
        version = tag or type_version

    rows = []
    for zone in root.findall(".//mapZone"):
        other = zone.get("other")
        territory = zone.get("territory")
        ids = (zone.get("type") or "").split()
        if not other or not ids:
            continue
        rows.append((other, territory or "001", ids))

    if not rows:
        raise SystemExit("%s contains no <mapZone> elements" % path)
    return rows, version


def render(rows, version, source):
    # Every row, keyed by name and territory. An identifier list names several
    # zones of one territory, and CLDR puts the one to use first.
    #
    # Territory "001" is the default for a name, so every name must have one: a
    # lookup whose territory has no row of its own answers with it.
    table = {}
    for other, territory, ids in rows:
        if (other, territory) in table:
            raise SystemExit("two rows for %s in %s" % (other, territory))
        table[other, territory] = ids[0]
    names = {other for other, _, _ in rows}
    missing = sorted(n for n in names if (n, "001") not in table)
    if missing:
        raise SystemExit(
            "no territory=\"001\" row for: %s\n"
            "Every Windows zone name must have a default, or a lookup by name "
            "alone has no answer to give." % ", ".join(missing))

    # Sorted as strcmp() sorts, which "001" puts before every letter.
    entries = "\n".join(
        '  { "%s", "%s", "%s" },' % (name, territory, table[name, territory])
        for name, territory in sorted(table))

    return TEMPLATE % {
        "source": source,
        "version": version or "unknown",
        "names": len(names),
        "count": len(table),
        "entries": entries,
    }


# Every generated source carries the same licence notice as a hand-written
# one. It is emitted here rather than added afterwards, so that regenerating
# does not quietly drop it.
LICENSE_NOTICE = """\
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
"""


TEMPLATE = LICENSE_NOTICE + "\n" + '''/**
 * @file
 *
 * Windows time-zone names, mapped to IANA identifiers.
 *
 * GENERATED by tools/tzdata/windows_zones.py from %(source)s
 * (CLDR %(version)s). Do not edit: regenerate it.
 *
 * %(names)d names in %(count)d rows. Windows reports "Pacific Standard Time"
 * where the tzdb says `America/Los_Angeles`, and
 * GetDynamicTimeZoneInformation() reports the former (design.md section 6.5).
 *
 * One Windows name covers several IANA zones: "Eastern Standard Time" is
 * Toronto in Canada and New York in the United States. CLDR gives a row for each
 * territory it knows, and a row for "001", the world, for every other one.
 */

#include <ghoti.io/chron/macros.h>
#include <stddef.h>
#include <string.h>

#include "zone_internal.h"

/** The CLDR release this was generated from. */
static const char CLDR_VERSION[] = "%(version)s";

/** Sorted by the Windows name and then the territory. */
static const GCHRON_WindowsZone ZONES[] = {
%(entries)s
};

const char * gchron_windows_zones_version(void) {
  return CLDR_VERSION;
}

size_t gchron_windows_zones_count(void) {
  return sizeof(ZONES) / sizeof(ZONES[0]);
}

const GCHRON_WindowsZone * gchron_windows_zones_at(size_t index) {
  if (index >= gchron_windows_zones_count()) {
    return NULL;
  }
  return &ZONES[index];
}

const char * gchron_windows_zones_lookup(const char * windows_name,
    const char * territory) {
  size_t low = 0;
  size_t high = gchron_windows_zones_count();

  if (windows_name == NULL) {
    return NULL;
  }
  while (low < high) {
    size_t mid = low + (high - low) / 2;
    if (strcmp(ZONES[mid].windows_name, windows_name) < 0) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  if (low == gchron_windows_zones_count()
      || strcmp(ZONES[low].windows_name, windows_name) != 0) {
    return NULL;
  }
  /* `low` is the first row of that name, which is the default. */
  if (territory != NULL) {
    for (size_t i = low; i < gchron_windows_zones_count()
         && strcmp(ZONES[i].windows_name, windows_name) == 0;
         i++) {
      if (strcmp(ZONES[i].territory, territory) == 0) {
        return ZONES[i].iana_id;
      }
    }
  }
  return ZONES[low].iana_id;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="?", default=None)
    parser.add_argument("-o", "--output", default="src/zone/windows_zones.c")
    args = parser.parse_args()

    source = args.source
    if source is None:
        for candidate in DEFAULT_PATHS:
            if os.path.exists(candidate):
                source = candidate
                break
    if source is None or not os.path.exists(source):
        raise SystemExit(
            "no windowsZones.xml found (looked in %s).\n"
            "Fetch it with tools/tzdata/fetch-cldr.sh, or pass a path."
            % ", ".join(DEFAULT_PATHS))

    rows, version = parse(source)
    if version is None:
        raise SystemExit(
            "%s carries no version, and tools/tzdata/CLDR_TAG is missing or "
            "empty.\nThe mapping must be able to say which release it came "
            "from - gchron_zone_windows_mapping_version() reports it, and a "
            "name this table does not carry is only explicable against a "
            "release." % source)
    output = pathlib.Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(render(rows, version, source))

    print("%s: CLDR %s, %d Windows zone names"
          % (args.output, version,
             len({other for other, t, _ in rows if t == "001"})))
    return 0


if __name__ == "__main__":
    sys.exit(main())
