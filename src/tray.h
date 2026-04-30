#ifndef TRAY_H
#define TRAY_H

#include <windows.h>
#include <stdbool.h>
#include "resource.h"

void tray_create(HWND hwnd, HINSTANCE hInstance);
void tray_destroy(void);
void tray_set_visible(bool visible);
void tray_show_menu(HWND hwnd);

#endif
