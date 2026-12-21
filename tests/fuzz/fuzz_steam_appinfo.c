#include "fuzz.h"
#include "steam_appinfo.h"

static void lookup(const char *buf, size_t size, unsigned appid)
{
    char ci[256], ic[256], ci_small[8], ic_small[8];
    memset(ci, 'x', sizeof(ci)); memset(ic, 'x', sizeof(ic));
    memset(ci_small, 'x', sizeof(ci_small)); memset(ic_small, 'x', sizeof(ic_small));

    bool a = steam_appinfo_find_icons(buf, size, appid, ci, sizeof(ci), ic, sizeof(ic));
    bool b = steam_appinfo_find_icons(buf, size, appid, ci_small, sizeof(ci_small), ic_small, sizeof(ic_small));
    CHECK(strnlen(ci, sizeof(ci)) < sizeof(ci) && strnlen(ic, sizeof(ic)) < sizeof(ic));
    CHECK(strnlen(ci_small, 8) < 8 && strnlen(ic_small, 8) < 8);
    /* The output capacity only truncates: it never changes what is found. */
    CHECK(a == b);
    CHECK(strncmp(ci, ci_small, 7) == 0 && strncmp(ic, ic_small, 7) == 0);
    CHECK(steam_appinfo_find_icons(buf, size, appid, NULL, 0, NULL, 0) == a);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    unsigned first = 0;
    if (size >= 20) memcpy(&first, data + 16, 4);   /* the first app entry's id */
    lookup((const char *)data, size, first);
    lookup((const char *)data, size, 1000002);      /* the second app in the seeds */
    return 0;
}
