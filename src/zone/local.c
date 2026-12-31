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
 * The zone this machine is set to, and the listing of a zoneinfo directory.
 *
 * **This file is the only place in the library that reads the environment.**
 * `TZ`, `/etc/localtime`, `/etc/timezone` and Windows' time zone settings are
 * consulted here and nowhere else; everything else takes a zone handle
 * (design.md, mistake M2).
 *
 * Reference: POSIX.1-2024, *Environment Variables*, `TZ`.
 */

/*
 * readlink(), opendir() and stat() are POSIX, and this library compiles with
 * -std=c17, which declares none of them. The feature-test macro goes at the
 * very top, before any header: glibc reads it when the first one is included
 * and ignores it afterwards. The suite spells it this way in cutil's
 * thread.c and in text's yaml/stream.c.
 */
#define _POSIX_C_SOURCE 200809L
/*
 * Without this a 32-bit build's readdir() and stat() fail with EOVERFLOW on a
 * filesystem whose inode numbers pass 32 bits, and the directory lists empty.
 */
#define _FILE_OFFSET_BITS 64

#include <ghoti.io/chron/core.h>
#include <ghoti.io/chron/macros.h>
#include <ghoti.io/chron/zone.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/cutil/path.h>

#include "../core/core_internal.h"
#if defined(_WIN32)
#include <ghoti.io/cutil/dir.h>
#include <ghoti.io/cutil/file.h>
#include <ghoti.io/cutil/safemath.h>
#include <windows.h>
#endif

#include "zone_internal.h"

#if !defined(_WIN32)
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/*
 * These live in zonedb.c, which owns the struct. Declared here rather than in
 * zone_internal.h because nothing outside this pair of files has any business
 * reaching into a database's cache.
 */
GCHRON_Result gchron_zonedb_intern(GCHRON_ZoneDb * db, const char * key,
    GCHRON_Zone * zone, const GCHRON_Zone ** out);
const char * gchron_zonedb_directory_of(const GCHRON_ZoneDb * db);
const GCHRON_Allocator * gchron_zonedb_allocator_of(const GCHRON_ZoneDb * db);
const GCHRON_Limits * gchron_zonedb_limits_of(const GCHRON_ZoneDb * db);
GCHRON_Result gchron_zonedb_ids_of(GCHRON_ZoneDb * db,
    const char * const ** out_ids, size_t * out_count);

/** The key a cached local zone is filed under; not a legal identifier. */
#define LOCAL_KEY "\x01local"

/**
 * Whether a `TZ` value names a rule rather than a zone.
 *
 * POSIX says a leading colon makes the rest implementation-defined - every
 * Unix reads it as a path - and that without one the value is a rule string.
 * In practice both spellings carry both kinds, because every implementation
 * accepts `TZ=Europe/Paris` with no colon. The discriminator that works is
 * the shape: a rule begins with an alphabetic abbreviation or a `<`, and
 * a zone identifier contains a `/` or names a file that exists.
 */
static bool looks_like_rule(const char * value) {
  GCHRON_PosixTz ignored;
  return gchron_posixtz_parse(value, strlen(value), &ignored) == GCHRON_OK;
}

#if !defined(_WIN32)

/** Copy an identifier if it could be one; *out is NULL if it could not. */
static GCHRON_Result copy_id(const GCHRON_Allocator * allocator,
    const char * text, char ** out) {
  size_t size;

  *out = NULL;
  if (!gchron_zone_id_is_safe(text)) {
    return GCHRON_OK;
  }
  size = strlen(text) + 1;
  *out = (char *)gcu_allocator_malloc(allocator, size);
  if (*out == NULL) {
    return GCHRON_ERR_OOM;
  }
  memcpy(*out, text, size);
  return GCHRON_OK;
}

/**
 * The identifier `/etc/localtime` points at, if it is a symlink into a
 * zoneinfo tree; NULL in @p out if it is not.
 *
 * The target is something like `/usr/share/zoneinfo/America/New_York`, and
 * the identifier is what follows the directory. Read with `readlink` rather
 * than by resolving the path, so that a relative link - Debian writes
 * `../usr/share/zoneinfo/...` - still gives up its tail.
 */
static GCHRON_Result localtime_link_id(const GCHRON_Allocator * allocator,
    char ** out) {
  char buffer[1024];
  ssize_t length;
  const char * marker = "zoneinfo/";
  char * found;

  *out = NULL;
  length = readlink("/etc/localtime", buffer, sizeof(buffer) - 1);
  if (length <= 0) {
    return GCHRON_OK;
  }
  buffer[length] = '\0';

  found = strstr(buffer, marker);
  if (found == NULL) {
    return GCHRON_OK;
  }
  return copy_id(allocator, found + strlen(marker), out);
}

/**
 * The identifier `/etc/timezone` names, if that file exists; NULL in @p out if
 * it does not.
 *
 * Debian's way of recording the name when `/etc/localtime` is a copy rather
 * than a symlink - in which case the file itself is a perfectly good zone and
 * only its *name* is missing.
 */
static GCHRON_Result etc_timezone_id(const GCHRON_Allocator * allocator,
    char ** out) {
  void * data = NULL;
  size_t len = 0;
  char * text;
  GCHRON_Result result;

  *out = NULL;
  result = gchron_zone_read_file("/etc/timezone", 1024, allocator, &data,
      &len);
  if (result != GCHRON_OK) {
    return result == GCHRON_ERR_OOM ? result : GCHRON_OK;
  }
  text = (char *)data;
  text[strcspn(text, "\r\n")] = '\0';
  result = copy_id(allocator, text, out);
  gcu_allocator_free(allocator, data);
  return result;
}

/** The zone the files under `/etc` describe. */
static GCHRON_Result system_zone(GCHRON_ZoneDb * db, const GCHRON_Zone ** out,
    GCHRON_Error * err) {
  const GCHRON_Allocator * allocator = gchron_zonedb_allocator_of(db);
  const GCHRON_Limits * limits = gchron_zonedb_limits_of(db);
  void * data = NULL;
  size_t len = 0;
  GCHRON_Result result;

  /* /etc/localtime as a symlink: the tail of its target is the name. Then
   * /etc/timezone, which names it where /etc/localtime is a copy. */
  for (int source = 0; source < 2; source++) {
    char * id = NULL;
    result = source == 0 ? localtime_link_id(allocator, &id)
                         : etc_timezone_id(allocator, &id);
    if (id != NULL) {
      result = gchron_zonedb_zone(db, id, out);
      gcu_allocator_free(allocator, id);
      if (result == GCHRON_OK) {
        return result;
      }
    }
    if (result == GCHRON_ERR_OOM) {
      return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
    }
  }

  /* /etc/localtime as a plain file: a zone with rules and no name.
   * gchron_zone_id() returns NULL for it, which is the honest answer. */
  result = gchron_zone_read_file("/etc/localtime", limits->max_tzif_bytes,
      allocator, &data, &len);
  if (result == GCHRON_OK) {
    GCHRON_Zone * zone = NULL;
    result = gchron_tzif_parse(data, len, limits, allocator, &zone);
    gcu_allocator_free(allocator, data);
    if (result == GCHRON_OK) {
      const GCHRON_Zone * kept = NULL;
      result = gchron_zonedb_intern(db, LOCAL_KEY, zone, &kept);
      if (kept != zone) {
        gchron_zone_free(zone);
      }
      if (result != GCHRON_OK) {
        return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
      }
      *out = kept;
      return GCHRON_OK;
    }
  }
  if (result == GCHRON_ERR_OOM) {
    return gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
  }
  return gchron_fail(err, GCHRON_ERR_UNSUPPORTED,
      GCHRON_DIAG_LOCAL_ZONE_ABSENT, 0, 0);
}

#else /* _WIN32 */

/**
 * The zone Windows is set to.
 *
 * Only the asking is here. What the answers mean is
 * gchron_windows_local_zone()'s to say, on any platform.
 */
static GCHRON_Result system_zone(GCHRON_ZoneDb * db, const GCHRON_Zone ** out,
    GCHRON_Error * err) {
  GCHRON_WindowsSettings settings;
  DYNAMIC_TIME_ZONE_INFORMATION info;
  WCHAR territory[GCHRON_WINDOWS_TERRITORY_UNITS];
  FILETIME now;
  ULARGE_INTEGER ticks;
  int length;

  _Static_assert(sizeof(WCHAR) == sizeof(uint16_t), "WCHAR is UTF-16");
  _Static_assert(sizeof(info.TimeZoneKeyName) == sizeof(settings.key_name),
      "TimeZoneKeyName fits");

  memset(&settings, 0, sizeof(settings));
  if (GetDynamicTimeZoneInformation(&info) == TIME_ZONE_ID_INVALID) {
    return gchron_fail(err, GCHRON_ERR_IO, GCHRON_DIAG_LOCAL_ZONE_UNREADABLE, 0,
        0);
  }
  memcpy(settings.key_name, info.TimeZoneKeyName, sizeof(settings.key_name));
  settings.standard_bias_min = (int32_t)(info.Bias + info.StandardBias);
  settings.daylight_disabled = info.DynamicDaylightTimeDisabled != 0;

  /* A user with no region set leaves this empty, and the zone name's default
   * is used. */
  length = GetUserDefaultGeoName(territory, GCHRON_WINDOWS_TERRITORY_UNITS);
  if (length > 0 && length <= GCHRON_WINDOWS_TERRITORY_UNITS) {
    memcpy(settings.territory, territory, (size_t)length * sizeof(WCHAR));
  }

  /* 100 ns ticks since 1601, which is 11644473600 seconds before 1970. */
  GetSystemTimeAsFileTime(&now);
  ticks.LowPart = now.dwLowDateTime;
  ticks.HighPart = now.dwHighDateTime;
  settings.now.sec = (int64_t)(ticks.QuadPart / 10000000u) - 11644473600;

  return gchron_windows_local_zone(db, &settings, out, err);
}

#endif /* _WIN32 */

/** The zone a set, non-empty `TZ` means. */
static GCHRON_Result tz_zone(GCHRON_ZoneDb * db, const char * tz,
    const GCHRON_Zone ** out) {
  const char * value = (tz[0] == ':') ? tz + 1 : tz;
  GCHRON_Result result;

  /*
   * An identifier is tried first, so that `TZ=GMT0` - which is both a
   * real zone file and a rule string this parser accepts - resolves to
   * the file, whose recorded transitions the rule alone cannot give.
   * Only when no such zone exists is the value read as a rule.
   *
   * `EST5EDT` is the example that comes to mind and is not one: a
   * daylight-saving abbreviation with no transition rule is refused here
   * (posixtz.c says why), so it reaches the file either way.
   *
   * Running out of memory says nothing about the value, so it is reported and
   * not read as a reason to try the next meaning.
   */
  if (gchron_zone_id_is_safe(value)) {
    result = gchron_zonedb_zone(db, value, out);
    if (result == GCHRON_OK || result == GCHRON_ERR_OOM) {
      return result;
    }
  }
  if (looks_like_rule(value)) {
    result = gchron_zonedb_posix(db, value, out);
    if (result == GCHRON_OK || result == GCHRON_ERR_OOM) {
      return result;
    }
  }
  /*
   * POSIX: an unparsable TZ means UTC. Following that rather than failing,
   * because every other implementation does and a program whose environment
   * is wrong should still be able to print a timestamp.
   *
   * What it gets is gchron_zonedb_utc(), a fixed zone at offset zero with
   * no identifier - so nothing downstream can mistake it for the machine's
   * own zone, and writing it out gives `Z` rather than a name that would
   * claim to know where the program is running.
   */
  return gchron_zonedb_utc(db, out);
}

GCHRON_Result gchron_zonedb_local(GCHRON_ZoneDb * db,
    const GCHRON_Zone ** out, GCHRON_Error * err) {
  const char * tz;
  GCHRON_Result result;

  gchron_error_clear(err);
  if (db == NULL || out == NULL) {
    return gchron_fail(err, GCHRON_ERR_INVALID, GCHRON_DIAG_NONE, 0, 0);
  }
  tz = getenv("TZ");
  if (tz == NULL || tz[0] == '\0') {
    return system_zone(db, out, err);
  }
  result = tz_zone(db, tz, out);
  return result == GCHRON_OK
      ? result
      : gchron_fail(err, result, GCHRON_DIAG_NONE, 0, 0);
}

/*--------------------------------------------------------------------------*
 * Listing a directory
 *--------------------------------------------------------------------------*/

/**
 * Whether a directory entry is one of the parallel trees rather than a zone.
 *
 * `posix/` and `right/` are whole copies of the database - the second counts
 * leap seconds, which design.md section 5.1 says this library's instant
 * deliberately does not - and listing them would double every identifier.
 *
 * The *files* zoneinfo carries beside its zones are not named here. A
 * name-based list of them is a list that goes stale: it had every one this
 * machine holds and still missed `zonenow.tab`, which tzdata added in 2023,
 * and the listing then offered it as a zone that failed to load. What a zone
 * file is, is a file that begins with `TZif` - which is a property of the
 * file rather than of the naming conventions of whoever packaged it.
 */
static bool is_parallel_tree(const char * name) {
  return strcmp(name, "posix") == 0 || strcmp(name, "right") == 0;
}

#if !defined(_WIN32)

/** Whether a file begins with the TZif magic. */
static bool is_tzif_file(const char * path) {
  FILE * handle = fopen(path, "rb");
  char magic[4];
  size_t read_bytes;

  if (handle == NULL) {
    return false;
  }
  read_bytes = fread(magic, 1, sizeof(magic), handle);
  fclose(handle);
  return read_bytes == sizeof(magic) && memcmp(magic, "TZif", 4) == 0;
}

#else /* _WIN32 */

/**
 * Whether a file begins with the TZif magic.
 *
 * Through cutil rather than fopen(), which on Windows cannot open a path whose
 * bytes are UTF-8 - and the root is wherever the caller put the tree, which
 * is commonly under a profile directory named after a person.
 */
static bool is_tzif_file(const char * path) {
  GCU_File_Handle handle;
  char magic[4];
  size_t got = 0;
  bool is_tzif;

  if (gcu_file_open(&handle, path, GCU_FILE_OPEN_READ, GCU_FILE_PERMS_DEFAULT,
          NULL) != GCU_FILE_OK) {
    gcu_file_close(&handle);
    return false;
  }
  is_tzif = gcu_file_read_bytes(&handle, magic, sizeof(magic), &got)
          == GCU_FILE_OK
      && got == sizeof(magic) && memcmp(magic, "TZif", 4) == 0;
  gcu_file_close(&handle);
  return is_tzif;
}

#endif /* _WIN32 */

/** How long a path this walk will build. */
#define WALK_PATH_MAX 1024

/**
 * Join two path components, refusing to truncate.
 *
 * A truncated path is not a cosmetic problem: it names a *different file*,
 * which would then be opened and read as a zone. cutil's join makes that
 * refusal its contract - it returns GCU_PATH_ERR_LIMIT and leaves the buffer
 * untouched rather than writing a shorter path that still looks like one - so
 * this is now a rename of that promise rather than a second implementation of
 * it.
 *
 * @return `true` when the whole path fit.
 */
static bool join_into(char * out, size_t size, const char * a,
    const char * b) {
  return gcu_path_join(GCU_PATH_NATIVE, a, b, out, size, NULL) == GCU_PATH_OK;
}

#if !defined(_WIN32)

/** Walk a directory, visiting every zone identifier under it. */
static GCHRON_Result walk(GCHRON_ZoneDb * db, const char * root,
    const char * prefix, int depth,
    GCHRON_Result (*visit)(GCHRON_ZoneDb *, const char *)) {
  char path[WALK_PATH_MAX];
  DIR * dir;
  struct dirent * entry;
  GCHRON_Result result = GCHRON_OK;

  /* Bounded, because a zoneinfo directory is a filesystem and a filesystem
   * can contain a symlink loop. Four levels is one more than the deepest real
   * identifier (`America/Argentina/Buenos_Aires`). */
  if (depth > 4) {
    return GCHRON_OK;
  }
  if (!join_into(path, sizeof(path), root, prefix)) {
    return GCHRON_OK;
  }

  dir = opendir(path);
  if (dir == NULL) {
    return GCHRON_ERR_IO;
  }
  while ((entry = readdir(dir)) != NULL && result == GCHRON_OK) {
    char child[WALK_PATH_MAX];
    char full[WALK_PATH_MAX];
    struct stat info;

    if (entry->d_name[0] == '.' || is_parallel_tree(entry->d_name)) {
      continue;
    }
    if (!join_into(child, sizeof(child), prefix, entry->d_name)) {
      continue;
    }
    if (!join_into(full, sizeof(full), root, child)) {
      continue;
    }
    if (stat(full, &info) != 0) {
      continue;
    }
    if (S_ISDIR(info.st_mode)) {
      result = walk(db, root, child, depth + 1, visit);
    }
    else if (S_ISREG(info.st_mode) && gchron_zone_id_is_safe(child)
        && is_tzif_file(full)) {
      result = visit(db, child);
    }
  }
  closedir(dir);
  return result;
}

#else /* _WIN32 */

/**
 * Walk a directory, visiting every zone identifier under it.
 *
 * The same walk as the POSIX one, through cutil's directory iterator because
 * Windows has no dirent. One difference is not cosmetic: the *identifier* is
 * joined with `/` whatever the platform, because it is a tzdb name and not a
 * path. Joined natively it would come out `America\New_York`, which
 * gchron_zone_id_is_safe() refuses, and every zone below the top level would
 * silently drop out of the listing. The path that is opened is still joined
 * natively.
 */
static GCHRON_Result walk(GCHRON_ZoneDb * db, const char * root,
    const char * prefix, int depth,
    GCHRON_Result (*visit)(GCHRON_ZoneDb *, const char *)) {
  char path[WALK_PATH_MAX];
  GCU_Dir dir;
  GCHRON_Result result = GCHRON_OK;

  /* Bounded for the same reason as the POSIX walk: a junction can loop. */
  if (depth > 4) {
    return GCHRON_OK;
  }
  if (!join_into(path, sizeof(path), root, prefix)) {
    return GCHRON_OK;
  }

  if (gcu_dir_open(&dir, path, NULL) != GCU_FILE_OK) {
    gcu_dir_close(&dir);
    return GCHRON_ERR_IO;
  }
  while (result == GCHRON_OK) {
    const char * name = NULL;
    bool done = false;
    char child[WALK_PATH_MAX];
    char full[WALK_PATH_MAX];
    GCU_File_Info info;

    /* A read error ends the walk where readdir() returning NULL would. */
    if (gcu_dir_read(&dir, &name, NULL, &done) != GCU_FILE_OK || done) {
      break;
    }
    if (name[0] == '.' || is_parallel_tree(name)) {
      continue;
    }
    if (gcu_path_join(GCU_PATH_POSIX, prefix, name, child, sizeof(child),
            NULL) != GCU_PATH_OK) {
      continue;
    }
    if (!join_into(full, sizeof(full), root, child)) {
      continue;
    }
    /* Following links, as stat() does. */
    if (gcu_file_stat(full, &info) != GCU_FILE_OK) {
      continue;
    }
    if (info.type == GCU_FILE_TYPE_DIRECTORY) {
      result = walk(db, root, child, depth + 1, visit);
    }
    else if (info.type == GCU_FILE_TYPE_REGULAR
        && gchron_zone_id_is_safe(child) && is_tzif_file(full)) {
      result = visit(db, child);
    }
  }
  gcu_dir_close(&dir);
  return result;
}

#endif /* _WIN32 */

GCHRON_Result gchron_zonedb_list(GCHRON_ZoneDb * db,
    const char * const ** out_ids, size_t * out_count) {
  if (db == NULL) {
    return GCHRON_ERR_INVALID;
  }
  return gchron_zonedb_ids_of(db, out_ids, out_count);
}

/**
 * Enumerate a database's directory into its identifier list.
 *
 * Called by zonedb.c the first time gchron_zonedb_list() is asked, so that a
 * database that is only ever used to look zones up never walks a filesystem.
 */
GCHRON_Result gchron_zonedb_walk_directory(GCHRON_ZoneDb * db,
    const char * root, GCHRON_Result (*visit)(GCHRON_ZoneDb *, const char *)) {
  return walk(db, root, "", 0, visit);
}

#if defined(_WIN32)

/**
 * Whether @p id names a file under @p root spelled exactly so.
 *
 * Windows looks a name up without regard to case, and drops trailing dots
 * from it first, so under a zoneinfo directory `europe/paris` and
 * `Europe/Paris.` both open `Europe/Paris`. A tzdb identifier is
 * case-sensitive - RFC 9557 section 3.1 says so of the annotation that
 * carries one - and a zone opened under a spelling the tzdb does not have
 * would be cached, and reported by gchron_zone_id(), under that spelling. So
 * each component is looked for by exact comparison in a listing of the
 * directory above it, which is the one place the filesystem reports the name
 * as it was written.
 *
 * Called by zonedb.c before it opens a zone file, and only on Windows.
 *
 * @return GCHRON_OK when every component matched; GCHRON_ERR_IO when one did
 *   not, which zonedb.c treats as "no such file"; GCHRON_ERR_OOM.
 */
GCHRON_Result gchron_zonedb_check_spelling(const GCHRON_Allocator * allocator,
    const char * root, const char * id) {
  size_t root_len = strlen(root);
  size_t id_len = strlen(id);
  size_t size;
  char * path;
  size_t used;
  const char * component = id;
  GCHRON_Result result = GCHRON_OK;

  if (!gcu_safe_add_size(root_len, id_len, &size)
      || !gcu_safe_add_size(size, 2, &size)) {
    return GCHRON_ERR_OOM;
  }
  path = (char *)gcu_allocator_malloc(allocator, size);
  if (path == NULL) {
    return GCHRON_ERR_OOM;
  }
  memcpy(path, root, root_len + 1);
  used = root_len;

  while (result == GCHRON_OK && *component != '\0') {
    const char * slash = strchr(component, '/');
    size_t length = (slash != NULL) ? (size_t)(slash - component)
                                    : strlen(component);
    GCU_Dir dir;
    bool found = false;

    if (gcu_dir_open(&dir, path, allocator) != GCU_FILE_OK) {
      gcu_dir_close(&dir);
      result = GCHRON_ERR_IO;
      break;
    }
    for (;;) {
      const char * name = NULL;
      bool done = false;
      if (gcu_dir_read(&dir, &name, NULL, &done) != GCU_FILE_OK || done) {
        break;
      }
      if (strlen(name) == length && memcmp(name, component, length) == 0) {
        found = true;
        break;
      }
    }
    gcu_dir_close(&dir);
    if (!found) {
      result = GCHRON_ERR_IO;
      break;
    }

    /* Descend: `path` has room for the root, every component, and one
     * separator more than the identifier has. */
    path[used++] = '/';
    memcpy(path + used, component, length);
    used += length;
    path[used] = '\0';
    component += length;
    if (*component == '/') {
      ++component;
    }
  }
  gcu_allocator_free(allocator, path);
  return result;
}

#endif /* _WIN32 */
