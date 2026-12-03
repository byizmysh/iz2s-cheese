#include "zip-reader.h"
#include "name-order.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Reader only. Callbacks stream both compressed input and expanded output on SD. */
#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ARCHIVE_WRITING_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_MALLOC
#define NDEBUG
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "vendor/miniz.c"
#pragma GCC diagnostic pop

bool inflate_zlib(const void *source, size_t bytes, void *output, size_t output_bytes) {
    return tinfl_decompress_mem_to_mem(output,output_bytes,source,bytes,TINFL_FLAG_PARSE_ZLIB_HEADER) == output_bytes;
}

struct ZipReader {
    mz_zip_archive archive;
    FILE *source, *output;
    Progress progress;
    uint64_t completed, total, remaining;
};

static bool fail(char *out, const char *reason) {
    snprintf(out,STORE_MESSAGE,"%s",reason);
    return false;
}

static bool omit_document(const char *name) {
    const char *leaf = strrchr(name,'/');
    leaf = leaf ? leaf + 1 : name;
    return !strncasecmp(leaf,"readme",6) || !strncasecmp(leaf,"license",7) ||
           !strncasecmp(leaf,"copying",7) || !strcmp(leaf,".DS_Store") ||
           !strncmp(name,"__MACOSX/",9);
}

bool zip_safe_path(const char *path) {
    if (!*path || strlen(path) >= 256) return false;
    unsigned depth = 0;
    for (const char *part = path; *part;) {
        size_t n = strcspn(part,"/");
        if (!n || ++depth > 24 || part[n-1] == '.' || part[n-1] == ' ') return false;
        for (size_t i = 0; i < n; ++i) {
            unsigned char ch = part[i];
            if (ch < 32 || ch >= 127 || strchr("\\:*?\"<>|~",ch)) return false;
        }
        size_t stem = strcspn(part,"./");
        if ((stem == 3 && (!strncasecmp(part,"con",3) || !strncasecmp(part,"aux",3) ||
                           !strncasecmp(part,"prn",3) || !strncasecmp(part,"nul",3))) ||
            (stem == 4 && (!strncasecmp(part,"com",3) || !strncasecmp(part,"lpt",3)) &&
             part[3] >= '0' && part[3] <= '9')) return false;
        if (!part[n]) return true;
        part += n+1;
    }
    return false;
}

bool zip_resource_path(const char *path, const char *launcher) {
    size_t top = strcspn(path,"/");
    return zip_safe_path(path) && strncasecmp(path,".izstore",8) &&
           strncasecmp(path,".izcheese",9) && strncasecmp(path,".store-",7) &&
           !(top == strlen(launcher) && !strncasecmp(path,launcher,top)) &&
           !(top == 12 && (!strncasecmp(path,"launcher.nro",top) || !strncasecmp(path,"launcher.iza",top)));
}

static void *zip_alloc(void *opaque, size_t count, size_t unit) {
    (void)opaque;
    return unit && count <= 16u*1024u*1024u/unit ? malloc(count*unit) : NULL;
}
static void zip_free(void *opaque, void *memory) { (void)opaque; free(memory); }
static void *zip_resize(void *opaque, void *memory, size_t count, size_t unit) {
    (void)opaque;
    return unit && count <= 16u*1024u*1024u/unit ? realloc(memory,count*unit) : NULL;
}
static size_t read_zip(void *opaque, mz_uint64 offset, void *buffer, size_t bytes) {
    ZipReader *reader = opaque;
    if ((reader->progress.cancel && atomic_load(reader->progress.cancel)) ||
        fseek(reader->source,(long)offset,SEEK_SET)) return 0;
    return fread(buffer,1,bytes,reader->source);
}
static size_t write_member(void *opaque, mz_uint64 offset, const void *buffer, size_t bytes) {
    ZipReader *reader = opaque;
    (void)offset;
    if ((reader->progress.cancel && atomic_load(reader->progress.cancel)) ||
        bytes > reader->remaining || fwrite(buffer,1,bytes,reader->output) != bytes) return 0;
    reader->remaining -= bytes;
    reader->completed += bytes;
    if (reader->progress.report)
        reader->progress.report(reader->progress.context,reader->total+reader->completed,2*reader->total);
    return bytes;
}
bool zip_extract(ZipReader *reader, const ZipEntry *entry, FILE *destination) {
    reader->output = destination;
    reader->remaining = entry->bytes;
    return mz_zip_reader_extract_to_callback(&reader->archive,entry->index,write_member,reader,0) &&
           !reader->remaining;
}

static int entry_order(const void *a, const void *b) {
    return compare_file_names(((const ZipEntry *)a)->name, ((const ZipEntry *)b)->name, true);
}

static bool collect_members(ZipReader *reader, const Package *p, const char *launcher,
                            ZipEntry *entries, unsigned *count, char *out) {
    const char *slash = strrchr(p->zip_member,'/');
    size_t prefix = slash ? (size_t)(slash+1-p->zip_member) : 0;
    unsigned launchers = 0;
    for (unsigned i=0; i<reader->archive.m_total_files; ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&reader->archive,i,&stat) ||
            mz_zip_reader_get_filename(&reader->archive,i,NULL,0) != strlen(stat.m_filename)+1)
            return fail(out,"Invalid ZIP filename.");
        char *name = stat.m_filename;
        size_t n = strlen(name);
        if (stat.m_is_directory && n && name[n-1]=='/') name[--n]=0;
        /* ZIP tools may prefix a relative name with ./ */
        while (!strncmp(name,"./",2)) name+=2;
        if (stat.m_is_directory && !strcmp(name,".")) continue;
        unsigned type = (stat.m_external_attr >> 16) & 0170000;
        if (!zip_safe_path(name) || (type && type != (stat.m_is_directory ? 0040000u : 0100000u)) ||
            stat.m_is_encrypted || !stat.m_is_supported || stat.m_uncomp_size > RELEASE_MAX_FILE_BYTES)
            return fail(out,"Unsafe path, unsupported entry or file over 512 MiB in ZIP.");
        if (strncmp(name,p->zip_member,prefix)) {
            if (stat.m_is_directory || omit_document(name)) continue;
            return fail(out,"ZIP contains resources outside the app folder.");
        }
        const char *relative = name+prefix;
        if (!strncmp(relative,"__MACOSX/",9) || !strcmp(relative,"__MACOSX") || !strcmp(relative,".DS_Store")) continue;
        bool main = !strcmp(name,p->zip_member);
        if (main) {
            if (stat.m_is_directory || stat.m_uncomp_size != p->files[0].bytes)
                return fail(out,"The NRO size does not match the catalog.");
            ++launchers;
        } else if (!zip_resource_path(relative,launcher))
            return fail(out,"ZIP conflicts with the application launcher or store metadata.");
        ZipEntry *entry = &entries[(*count)++];
        strcpy(entry->name,main ? launcher : relative);
        entry->launcher=main; entry->index=i; entry->bytes=stat.m_uncomp_size;
        entry->directory=stat.m_is_directory;
        reader->total+=entry->bytes;
    }
    if (launchers!=1) return fail(out,"The selected NRO must occur exactly once in the ZIP.");
    qsort(entries,*count,sizeof *entries,entry_order);
    for (unsigned i=1;i<*count;++i)
        if (!entry_order(&entries[i-1],&entries[i])) return fail(out,"Duplicate paths in ZIP.");
    for (unsigned i=0;i<*count;++i) {
        ZipEntry parent;
        strcpy(parent.name,entries[i].name);
        for (char *s=parent.name; (s=strchr(s,'/')); ++s) {
            *s=0;
            unsigned lo=0, hi=*count;
            while (lo<hi) {
                unsigned mid=lo+(hi-lo)/2;
                int order=entry_order(&entries[mid],&parent);
                if (order<0) lo=mid+1; else hi=mid;
            }
            if (lo<*count && !entry_order(&entries[lo],&parent) && !entries[lo].directory)
                return fail(out,"A file is also used as a directory in the ZIP.");
            *s='/';
        }
    }
    return true;
}

bool zip_visit(const char *source, const Package *p, const char *launcher,
               Progress progress, ZipVisitor visit, void *context, char out[STORE_MESSAGE]) {
    ZipReader reader={.progress=progress};
    reader.source=fopen(source,"rb");
    if (!reader.source) return fail(out,"Could not open the ZIP on SD.");
    reader.archive.m_pRead=read_zip; reader.archive.m_pIO_opaque=&reader;
    reader.archive.m_pAlloc=zip_alloc; reader.archive.m_pFree=zip_free; reader.archive.m_pRealloc=zip_resize;
    bool ok=mz_zip_reader_init(&reader.archive,p->zip_bytes,MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY);
    unsigned count=0, files=reader.archive.m_total_files;
    ZipEntry *entries=ok && files && files<=32768 ? calloc(files,sizeof *entries) : NULL;
    if (!entries) ok=fail(out,"Invalid ZIP or ZIP directory too large.");
    if (ok) ok=collect_members(&reader,p,launcher,entries,&count,out);
    for (unsigned i=0;ok && i<count;++i) ok=visit(&reader,&entries[i],context,out);
    if (progress.cancel && atomic_load(progress.cancel)) ok=fail(out,"Installation cancelled.");
    mz_zip_reader_end(&reader.archive);
    free(entries);
    fclose(reader.source);
    return ok;
}
