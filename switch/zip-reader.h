#ifndef IZ_CHEESE_ZIP_READER_H
#define IZ_CHEESE_ZIP_READER_H

#include "store.h"
#include <stdio.h>

typedef struct ZipReader ZipReader;
typedef struct {
    char name[256];
    uint64_t bytes;
    unsigned index;
    bool directory, launcher;
} ZipEntry;

bool zip_safe_path(const char *path);
bool zip_resource_path(const char *path, const char *launcher);
typedef bool (*ZipVisitor)(ZipReader *, const ZipEntry *, void *, char message[STORE_MESSAGE]);
bool zip_visit(const char *source, const Package *package, const char *launcher,
               Progress progress, ZipVisitor visit, void *context, char message[STORE_MESSAGE]);
bool zip_extract(ZipReader *reader, const ZipEntry *entry, FILE *destination);
bool inflate_zlib(const void *source, size_t bytes, void *output, size_t output_bytes);
#endif
