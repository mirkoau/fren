#ifndef FREN_STEAM_APPINFO_H
#define FREN_STEAM_APPINFO_H

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

/* Pure parser (no I/O, no Win32 icon calls) — unit-testable with a synthetic
 * buffer. Scans an in-memory v29 appinfo.vdf image for `appid` and, if found,
 * writes the ASCII hash values of its common.clienticon / common.icon fields
 * (empty string if a field is absent). Returns true iff the appid was found
 * and its KeyValues blob parsed without hitting truncation or an unsupported
 * field type; false on any malformed/unrecognised input (fail-soft — callers
 * fall back to other icon sources). */
bool steam_appinfo_find_icons(const char *buf, size_t size, unsigned appid,
                              char *clienticon_hash, size_t ci_cap,
                              char *icon_hash, size_t ic_cap);

/* Resolve a ready-to-use 48x48 HICON for a Steam appid from Steam's own icon
 * caches (steam\games\<clienticon-hash>.ico, falling back to the
 * appcache\librarycache jpg). Caller OWNS the returned HICON (DestroyIcon).
 * Returns NULL if Steam isn't installed or nothing resolves. Lazily parses
 * appinfo.vdf once into a compact appid->hash table (raw file freed); safe to
 * call from multiple threads (one-time init via InitOnceExecuteOnce). */
HICON steam_appinfo_icon(unsigned appid);

/* True iff one of the files steam_appinfo_icon would try exists on disk.
 * Cheap (no image decoding); used at index time to decide whether the UI can
 * rely on steam_appinfo_icon or needs a fallback icon_src. */
bool steam_appinfo_has_icon(unsigned appid);

/* True iff one of the files steam_appinfo_icon would try exists on disk.
 * Cheap (no image decoding); used at index time to decide whether the UI can
 * rely on steam_appinfo_icon or needs a fallback icon_src. */
bool steam_appinfo_has_icon(unsigned appid);

/* Run the one-time appinfo.vdf parse now. The indexer calls this off the UI
 * thread so the first icon rehydration during paint doesn't pay for it. */
void steam_appinfo_prewarm(void);

/* Extract the appid from a "steam://rungameid/<id>" path (the exact format
 * steam.c's add_game_entry emits). Returns 0 if `path` doesn't match that
 * scheme exactly. */
unsigned steam_appinfo_appid_from_uri(const wchar_t *path);

#endif
