#ifndef IZ_CHEESE_ZIP_READER_H
#define IZ_CHEESE_ZIP_READER_H

#include "store.h"
#include <stdio.h>

typedef struct ZipReader ZipReader;
typedef struct {
    char name[257];
    uint64_t bytes;
    unsigned index;
    bool directory, launcher;
} ZipEntry;

const char *zip_sd_member(const char *member);
bool zip_sd_path(const char *relative);
bool nro_target(const Package *p, char target[STORE_PATH]);
bool zip_safe_path(const char *path);
bool zip_resource_path(const char *path, const char *launcher);
typedef bool (*ZipPreflight)(uint64_t, unsigned, void *, char message[STORE_MESSAGE]);
typedef bool (*ZipVisitor)(ZipReader *, const ZipEntry *, void *, char message[STORE_MESSAGE]);
bool zip_app_local(const char *source, const Package *package, Progress progress);
bool zip_visit(const char *source, const Package *package, const char *launcher,
               Progress progress, ZipPreflight preflight, ZipVisitor visit, void *context, char message[STORE_MESSAGE]);
bool zip_extract(ZipReader *reader, const ZipEntry *entry, DownloadSink sink, void *context, bool replay);
bool inflate_zlib(const void *source, size_t bytes, void *output, size_t output_bytes);
#endif
