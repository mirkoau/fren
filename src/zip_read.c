#include "zip_read.h"
#include <stdlib.h>
#include <string.h>
#include "miniz.h"

struct ZipReader {
    mz_zip_archive zip;
    size_t produced;
    bool   over;
    char   name[512];
};

static size_t g_entry_max = ZIP_MAX_ENTRY_BYTES, g_total_max = ZIP_MAX_TOTAL_BYTES;

#ifdef FREN_TESTS
void zip_test_set_limits(size_t entry, size_t total)
{
    g_entry_max = entry ? entry : ZIP_MAX_ENTRY_BYTES;
    g_total_max = total ? total : ZIP_MAX_TOTAL_BYTES;
}
#endif

ZipReader *zip_open(const uint8_t *data, size_t len)
{
    ZipReader *z = (ZipReader *)calloc(1, sizeof(*z));
    if (!z) return NULL;
    if (!mz_zip_reader_init_mem(&z->zip, data, len, 0)) { free(z); return NULL; }
    if (mz_zip_reader_get_num_files(&z->zip) > ZIP_MAX_ENTRIES) { zip_close(z); return NULL; }
    return z;
}

void zip_close(ZipReader *z)
{
    if (!z) return;
    mz_zip_reader_end(&z->zip);
    free(z);
}

int zip_count(const ZipReader *z)
{
    return (int)mz_zip_reader_get_num_files((mz_zip_archive *)&z->zip);
}

const char *zip_name(ZipReader *z, int i)
{
    /* Returns the full size needed, terminator included. */
    mz_uint n = mz_zip_reader_get_filename(&z->zip, (mz_uint)i, NULL, 0);
    if (n == 0 || n > sizeof z->name) return "";
    mz_zip_reader_get_filename(&z->zip, (mz_uint)i, z->name, sizeof z->name);
    return z->name;
}

char *zip_read_entry(ZipReader *z, const char *name, size_t *len)
{
    int i = mz_zip_reader_locate_file(&z->zip, name, NULL, MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (i < 0) i = mz_zip_reader_locate_file(&z->zip, name, NULL, 0);
    mz_zip_archive_file_stat st;
    if (i < 0 || !mz_zip_reader_file_stat(&z->zip, (mz_uint)i, &st) || st.m_is_encrypted || !st.m_is_supported)
        return NULL;
    if (st.m_uncomp_size > g_entry_max || st.m_uncomp_size > g_total_max - z->produced) {
        z->over = true;
        return NULL;
    }
    /* The buffer has the claimed size: an entry that produces more fails to extract. */
    size_t n = (size_t)st.m_uncomp_size;
    char *buf = (char *)malloc(n + 1);
    if (!buf) return NULL;
    if (!mz_zip_reader_extract_to_mem(&z->zip, (mz_uint)i, buf, n, 0)) { free(buf); return NULL; }
    buf[n] = '\0';
    z->produced += n;
    *len = n;
    return buf;
}

bool zip_over_budget(const ZipReader *z) { return z->over; }
