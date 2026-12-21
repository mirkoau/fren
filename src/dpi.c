#include "dpi.h"
#include <shellscalingapi.h>

UINT dpi_for_monitor(HMONITOR mon)
{
    UINT x = 0, y = 0;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y)) || !x) return DPI_BASE;
    return x;
}
