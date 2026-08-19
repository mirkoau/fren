#ifndef FREN_SYSTEM_SHORTCUTS_H
#define FREN_SYSTEM_SHORTCUTS_H

#include "indexer.h"
#include "dedup.h"

/* Appends curated Windows settings pages, Control Panel applets, and system
   tools as ENTRY_SOURCE_SPECULATIVE index entries. Files missing on this
   Windows edition (e.g. gpedit.msc on Home) are skipped; ms-settings: URIs
   are virtual and always added. */
void system_shortcuts_scan(Index *idx, DedupSet *dedup);

#endif
