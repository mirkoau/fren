#ifndef SETTINGS_H
#define SETTINGS_H

#include <windows.h>
#include "config.h"
#include "aliases.h"

void settings_show(HWND parent, HINSTANCE hInstance,
                   FrenConfig *cfg, AliasData *aliases);

#endif
