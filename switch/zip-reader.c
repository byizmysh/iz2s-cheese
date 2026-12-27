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
    FILE *source;
    DownloadSink sink;
    void *sink_context;
    uint64_t source_offset;
    Progress progress;
    uint64_t completed, total, remaining;
    bool replay;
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

/* A leading slash is an internal SD-relative destination. Archive names
 * themselves must always be relative. Keep metadata and system trees private. */
bool zip_sd_path(const char *name) {
    static const char reserved[][32] = {
        "Nintendo","Nintendo Album","atmosphere","bootloader","emuMMC","config","sept",
        "iz2s","kaihen","boot","hekate","switch/iz2s-cheese","switch/iz2s-cheese.nro","switch/iz2s"
    };
    if (!zip_safe_path(name)) return false;
    for (unsigned i=0;i<sizeof reserved/sizeof *reserved;++i) {
        size_t n=strlen(reserved[i]);
        if (!strncasecmp(name,reserved[i],n) && (!name[n] || name[n]=='/')) return false;
    }
    for (const char *part=name;part; ) {
        if (*part=='.' && (strncasecmp(part,".gitignore",10) || (part[10] && part[10]!='/'))) return false;
        part=strchr(part,'/');
        if (part) ++part;
    }
    return true;
}

static bool below(const char *name, const char *dir) {
    size_t n=strlen(dir);
    return n && !strncasecmp(name,dir,n) && name[n]=='/';
}

/* Canonicalize destinations in the standalone receipt folder so changing
 * layouts never queues a removal and a replacement for the same file. */
static bool sd_name(const Package *p, const char *name, char out[257]) {
    if (!zip_sd_path(name) || !strchr(name,'/')) return false;
#ifdef IZ_STORE_STANDALONE
    char home[64];
    snprintf(home,sizeof home,"switch/%s",p->id);
    if (below(name,home)) {
        strcpy(out,name+strlen(home)+1);
        return true;
    }
#else
    (void)p;
#endif
    out[0]='/';
    strcpy(out+1,name);
    if (!strncasecmp(name,"switch/",7)) memcpy(out+1,"switch/",7);
    return true;
}

/* The catalog selects the exact executable, including any platform wrapper.
 * Match a complete directory component, never a substring like "myswitch/". */
const char *zip_sd_member(const char *member) {
    for (const char *part=member; part; ) {
        if (!strncasecmp(part,"switch/",7)) return part;
        part=strchr(part,'/');
        if (part) ++part;
    }
    return NULL;
}

bool nro_target(const Package *p, char target[STORE_PATH]) {
    const char *file=p->files[0].name;
    char dest[STORE_PATH];
    bool custom=strcmp(file,"launcher.nro")!=0;
    if (p->sd_layout) {
        const char *member=zip_sd_member(p->zip_member);
        if (!member) return false;
        const char *leaf=strrchr(member,'/')+1;
        snprintf(dest,sizeof dest,"%.*s%s",(int)(leaf-member),member,custom ? file : leaf);
    } else if (custom) {
        snprintf(dest,sizeof dest,"switch/%s/%s",p->id,file);
    } else {
#ifdef IZ_STORE_STANDALONE
        snprintf(target,STORE_PATH,"%s.nro",p->id);
#else
        strcpy(target,"launcher.nro");
#endif
        return true;
    }
    return sd_name(p,dest,target);
}

/* Never grant a ZIP access to the whole SD card. In addition to the
 * program folder, recognize app-specific directories such as /retroarch/
 * or /switch/kodi/ beside a flat /switch/kodi.nro. */
static bool data_allowed(const Package *p, const char *name) {
    const char *member=zip_sd_member(p->zip_member);
    if (!member) return false;
    const char *first=member+7, *slash=strrchr(member,'/');
    const char *leaf=slash+1, *ext=strrchr(leaf,'.');
    if (!ext) return false;
    if (slash>first && !strncasecmp(member,name,(size_t)(slash-member)+1)) return true;
    /* A flat NRO may ship with a data/ directory beside it. */
    if (slash==first-1 && below(name,"switch/data")) return true;
    const char *data=!strncasecmp(name,"switch/",7) ? name+7 : name;
    size_t n=strcspn(data,"/");
    if (!n || !data[n]) return false;
    return below(data,p->id) ||
           (n==(size_t)(ext-leaf) && !strncasecmp(data,leaf,n)) ||
           (slash>first && n==strcspn(first,"/") && !strncasecmp(data,first,n));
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
        (offset != reader->source_offset && fseek(reader->source,(long)offset,SEEK_SET))) return 0;
    size_t read = fread(buffer,1,bytes,reader->source);
    reader->source_offset = offset + read;
    return read;
}
static size_t write_member(void *opaque, mz_uint64 offset, const void *buffer, size_t bytes) {
    ZipReader *reader = opaque;
    (void)offset;
    if ((reader->progress.cancel && atomic_load(reader->progress.cancel)) ||
        bytes > reader->remaining || !reader->sink(reader->sink_context,buffer,bytes)) return 0;
    reader->remaining -= bytes;
    if (reader->replay) return bytes;
    reader->completed += bytes;
    if (reader->progress.report)
        reader->progress.report(reader->progress.context,reader->total+reader->completed,2*reader->total);
    return bytes;
}
bool zip_extract(ZipReader *reader, const ZipEntry *entry, DownloadSink sink, void *context, bool replay) {
    reader->replay = replay;
    reader->sink = sink;
    reader->sink_context = context;
    reader->remaining = entry->bytes;
    return mz_zip_reader_extract_to_callback(&reader->archive,entry->index,write_member,reader,0) &&
           !reader->remaining;
}

static int entry_order(const void *a, const void *b) {
    return compare_file_names(((const ZipEntry *)a)->name, ((const ZipEntry *)b)->name, true);
}

/* Only the explicit sdcard/switch/... shorthand permits a publisher
 * wrapper. An exact path always wins, and two possible wrappers are ambiguous. */
static bool sd_selection(ZipReader *reader, const char *requested, char selected[256], char *out) {
    strcpy(selected,requested);
    if (strncmp(requested,"sdcard/switch/",14)) return true;
    unsigned matches=0;
    for (unsigned i=0;i<reader->archive.m_total_files;++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&reader->archive,i,&stat)) return fail(out,"Invalid ZIP entry.");
        if (stat.m_is_directory) continue;
        const char *name=stat.m_filename;
        while (!strncmp(name,"./",2)) name+=2;
        if (!strcmp(name,requested)) {
            strcpy(selected,requested);
            return true;
        }
        const char *slash=strchr(name,'/');
        if (slash && !strcmp(slash+1,requested) && zip_safe_path(name)) {
            strcpy(selected,name);
            ++matches;
        }
    }
    return matches<=1 || fail(out,"Multiple sdcard folders match. Specify the full NRO path in the catalog.");
}

/* Preserve publisher notices alongside the receipt, never in shared SD
 * folders. Do not treat arbitrary assets or programs as documentation. */
static bool package_notice(const char *relative, char dest[257]) {
    const char *leaf=strrchr(relative,'/');
    if (!leaf || !zip_sd_path(relative)) return false;
    ++leaf;
    const char *ext=strrchr(leaf,'.');
    if (ext && strcasecmp(ext,".txt") && strcasecmp(ext,".md") && strcasecmp(ext,".rst")) return false;
    bool license=below(relative,"licenses") || below(relative,"license");
    if (!license && below(relative,"assets")) {
        for (const char *s=leaf;*s;++s)
            if (!strncasecmp(s,"license",7) || !strncasecmp(s,"notice",6) || !strncasecmp(s,"copying",7))
                license=true;
    }
    if (!license) return false;
    int len=snprintf(dest,257,"notices/%s",relative);
    return len>0 && len<256 && zip_safe_path(dest);
}

static bool package_preview(const char *relative) {
    const char *ext=strrchr(relative,'.');
    return ext && (below(relative,"previews") || below(relative,"screenshots")) &&
           (!strcasecmp(ext,".png") || !strcasecmp(ext,".jpg") ||
            !strcasecmp(ext,".jpeg") || !strcasecmp(ext,".webp"));
}

static bool collect_members(ZipReader *reader, const Package *p, const char *launcher,
                            ZipEntry *entries, unsigned *count, char *out) {
    const char *slash = strrchr(p->zip_member,'/');
    size_t prefix = slash ? (size_t)(slash+1-p->zip_member) : 0;
    bool sd=p->sd_layout;
    char selected[sizeof p->zip_member];
    const char *wanted=p->zip_member;
    if (sd) {
        if (!sd_selection(reader,wanted,selected,out)) return false;
        wanted=selected;
        const char *member=zip_sd_member(wanted);
        if (!member) return fail(out,"Missing switch folder in the selected ZIP path.");
        prefix=(size_t)(member-wanted);
    }
    unsigned launchers = 0;
    for (unsigned i=0; i<reader->archive.m_total_files; ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&reader->archive,i,&stat) ||
            mz_zip_reader_get_filename(&reader->archive,i,NULL,0) != strlen(stat.m_filename)+1)
            return fail(out,"Invalid ZIP filename.");
        /* file_stat resolves ZIP64 markers for sizes and offsets separately.
         * Every local record must fit before the central directory. */
        uint64_t end=reader->archive.m_central_directory_file_ofs;
        if (stat.m_local_header_ofs>end || end-stat.m_local_header_ofs<MZ_ZIP_LOCAL_DIR_HEADER_SIZE ||
            stat.m_comp_size>end-stat.m_local_header_ofs-MZ_ZIP_LOCAL_DIR_HEADER_SIZE)
            return fail(out,"Invalid ZIP entry offset or compressed size.");
        char *name = stat.m_filename;
        size_t n = strlen(name);
        if (stat.m_is_directory && n && name[n-1]=='/') name[--n]=0;
        /* ZIP tools may prefix a relative name with ./ */
        while (!strncmp(name,"./",2)) name+=2;
        if (stat.m_is_directory && !strcmp(name,".")) continue;
        unsigned type = (stat.m_external_attr >> 16) & 0170000;
        if (!zip_safe_path(name) || (type && type != (stat.m_is_directory ? 0040000u : 0100000u)) ||
            stat.m_is_encrypted || !stat.m_is_supported || stat.m_uncomp_size > RELEASE_MAX_FILE_BYTES)
            return fail(out,"Unsafe path, unsupported entry or file over 4294967295 bytes in ZIP.");
        if (strncmp(name,wanted,prefix)) {
            if (sd || stat.m_is_directory || omit_document(name)) continue;
            return fail(out,"ZIP contains resources outside the app folder.");
        }
        const char *relative = name+prefix;
        if (!strncmp(relative,"__MACOSX/",9) || !strcmp(relative,"__MACOSX") || !strcmp(relative,".DS_Store")) continue;
        if (sd && stat.m_is_directory && !data_allowed(p,relative)) continue;
        /* SD-layout packages may include PC tools and instructions beside
         * switch/. Only members inside the app's SD directories are installed. */
        if (sd && !strchr(relative,'/')) continue;
        bool main = !strcmp(name,wanted);
        if (sd && !main && !data_allowed(p,relative) && package_preview(relative)) continue;
        if (main) {
            if (stat.m_is_directory || !stat.m_uncomp_size ||
                (p->files[0].bytes && stat.m_uncomp_size != p->files[0].bytes))
                return fail(out,"The NRO size does not match the catalog.");
            ++launchers;
        }
        ZipEntry *entry = &entries[(*count)++];
        if (main) strcpy(entry->name,launcher);
        else if (sd) {
            if (data_allowed(p,relative) ? !sd_name(p,relative,entry->name) :
                !package_notice(relative,entry->name)) {
                snprintf(out,STORE_MESSAGE,"ZIP path outside recognized app folders: %.108s",relative);
                return false;
            }
        } else {
            if (!zip_resource_path(relative,launcher))
                return fail(out,"ZIP conflicts with the application launcher or store metadata.");
            const char *end=strrchr(launcher,'/');
            int len=snprintf(entry->name,sizeof entry->name,"%.*s%s",end ? (int)(end-launcher+1) : 0,launcher,relative);
            if (len<0 || len>=(int)sizeof entry->name ||
                (entry->name[0]=='/' && !zip_sd_path(entry->name+1)))
                return fail(out,"Unsafe or overly long ZIP resource path.");
        }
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

static bool open_directory(ZipReader *reader, uint64_t bytes) {
    reader->archive.m_pRead=read_zip;
    reader->archive.m_pIO_opaque=reader;
    reader->archive.m_pAlloc=zip_alloc;
    reader->archive.m_pFree=zip_free;
    reader->archive.m_pRealloc=zip_resize;
    return mz_zip_reader_init(&reader->archive,bytes,MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY)
           && reader->archive.m_total_files<=32768;
}

/* Only needed when updating an existing 0.9.x installation. Keep its
 * folder (and nearby saves) if every payload still fits beside the NRO.
 * The normal extraction pass always performs the full safety checks. */
bool zip_app_local(const char *source, const Package *p, Progress progress) {
    const char *slash=strrchr(p->zip_member,'/');
    if (!slash) return false;
    size_t prefix=(size_t)(slash+1-p->zip_member);
    ZipReader reader={.progress=progress};
    reader.source=fopen(source,"rb");
    if (!reader.source) return false;
    bool local=open_directory(&reader,p->zip_bytes);
    for (unsigned i=0;local && i<reader.archive.m_total_files;++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&reader.archive,i,&stat)) { local=false; break; }
        const char *name=stat.m_filename;
        while (!strncmp(name,"./",2)) name+=2;
        local=stat.m_is_directory || !strncmp(name,p->zip_member,prefix) || omit_document(name);
    }
    mz_zip_reader_end(&reader.archive);
    fclose(reader.source);
    return local;
}

bool zip_visit(const char *source, const Package *p, const char *launcher,
               Progress progress, ZipPreflight preflight, ZipVisitor visit, void *context, char out[STORE_MESSAGE]) {
    ZipReader reader={.progress=progress};
    reader.source=fopen(source,"rb");
    if (!reader.source) return fail(out,"Could not open the ZIP on SD.");
    bool ok=open_directory(&reader,p->zip_bytes);
    unsigned count=0, files=reader.archive.m_total_files;
    ZipEntry *entries=ok && files ? calloc(files,sizeof *entries) : NULL;
    if (!entries) ok=fail(out,"Invalid ZIP or ZIP directory too large.");
    if (ok) ok=collect_members(&reader,p,launcher,entries,&count,out);
    if (ok && preflight) ok=preflight(reader.total,count,context,out);
    for (unsigned i=0;ok && i<count;++i) ok=visit(&reader,&entries[i],context,out);
    if (progress.cancel && atomic_load(progress.cancel)) ok=fail(out,"Installation cancelled.");
    mz_zip_reader_end(&reader.archive);
    free(entries);
    fclose(reader.source);
    return ok;
}
