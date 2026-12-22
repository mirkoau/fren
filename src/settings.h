#ifndef SETTINGS_H
#define SETTINGS_H

#include <windows.h>
#include <stdbool.h>
#include "config.h"
#include "aliases.h"
#include "blocklist.h"

/* What the user asked for that main.c does once the dialog is closed. */
typedef struct {
    bool rebuild_index, delete_index;   /* of text search */
} SettingsActions;

SettingsActions settings_show(HWND parent, HINSTANCE hInstance,
                   FrenConfig *cfg, AliasData *aliases, BlockList *blocklist);

#endif
