#define _POSIX_C_SOURCE 200809L
#include "store.h"
#include "installed-artwork.h"
#include "name-order.h"
#include "zip-reader.h"
#include <errno.h>
#ifndef IZ_STORE_MODULE
#include <dirent.h>
#endif
#include <sys/statvfs.h>
#ifdef IZ_STORE_MODULE
#include "iza/native-state.h"
#endif
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __SWITCH2__
#include <switch.h>
typedef Sha256Context Hash;
static bool hash_open(Hash *hash) { sha256ContextCreate(hash); return true; }
static bool hash_write(Hash *hash, const void *bytes, size_t size) {
    sha256ContextUpdate(hash, bytes, size);
    return true;
}
static bool hash_close(Hash *hash, uint8_t *digest) { sha256ContextGetHash(hash, digest); return true; }
#else
#include <openssl/evp.h>
typedef EVP_MD_CTX *Hash;
static bool hash_open(Hash *hash) {
    *hash = EVP_MD_CTX_new();
    if (*hash && EVP_DigestInit_ex(*hash, EVP_sha256(), NULL) == 1) return true;
    EVP_MD_CTX_free(*hash);
    return false;
}
static bool hash_write(Hash *hash, const void *bytes, size_t size) {
    return EVP_DigestUpdate(*hash, bytes, size) == 1;
}
static bool hash_close(Hash *hash, uint8_t *digest) {
    bool ok = EVP_DigestFinal_ex(*hash, digest, NULL) == 1;
    EVP_MD_CTX_free(*hash);
    return ok;
}
#endif

static const char signature[] = "IZSTORE1";
enum {
    BLOCK_SIZE = 128 * 1024,
    CATALOG_DOWNLOAD_LIMIT = 8 * 1024 * 1024,
    ARTWORK_DOWNLOAD_LIMIT = 512 * 1024 * 1024
};
enum { ICON_BYTES = STORE_ICON_SIZE * STORE_ICON_SIZE * 4, ICON_ID_BYTES = 48 };
typedef struct ArtworkOffset {
    uint32_t count, item;
    unsigned catalog;
} ArtworkOffset;
enum { LOCAL_CATALOG = STORE_MAX_CATALOGS };
typedef enum { ABSENT, REGULAR, OTHER } FileState;

#ifdef IZ_STORE_STANDALONE
#define INSTALL_DIR "/switch"
#else
#define INSTALL_DIR MODULE_DIR
#endif

static bool path(char out[STORE_PATH], const char *pattern, ...) {
    va_list args;
    va_start(args, pattern);
    int size = vsnprintf(out, STORE_PATH, pattern, args);
    va_end(args);
    return size >= 0 && size < STORE_PATH;
}

static bool message(char out[STORE_MESSAGE], const char *text) {
    snprintf(out, STORE_MESSAGE, "%s", text);
    return false;
}

/* ZIP staging and its final destination use the same mounted SD filesystem.
 * If an older launcher cannot report capacity, actual writes still detect it. */
static bool check_space(const char *directory, uint64_t bytes, unsigned files, char out[STORE_MESSAGE]) {
    struct statvfs info;
    uint64_t block=0, free_bytes=0;
    bool known=statvfs(directory,&info)==0;
    if (known) {
        block=info.f_frsize ? info.f_frsize : info.f_bsize;
        known=block && (uint64_t)info.f_bavail<=UINT64_MAX/block;
        if (known) free_bytes=(uint64_t)info.f_bavail*block;
    }
    uint64_t needed=bytes;
    if (block && files && block<=UINT64_MAX/files && needed<=UINT64_MAX-block*files)
        needed+=block*files;
#ifdef IZ_STORE_MODULE
    if (!known) {
        int result=store_probe_space(needed);
        if (result<0) return message(out,"Could not verify available SD space. Check the SD card.");
        if (!result) {
            snprintf(out,STORE_MESSAGE,"Not enough free SD space for this step (needs %.1f MiB).",
                     (double)needed/(1024.0*1024.0));
            return false;
        }
    }
#endif
    if (!known || needed<=free_bytes) return true;
    snprintf(out,STORE_MESSAGE,"Not enough SD space. Need %.1f MiB, available %.1f MiB.",
             (double)needed/(1024.0*1024.0),(double)free_bytes/(1024.0*1024.0));
    return false;
}

static FileState inspect_file(const char *name, struct stat *st) {
    if (lstat(name, st) == 0) return S_ISREG(st->st_mode) ? REGULAR : OTHER;
    return errno == ENOENT ? ABSENT : OTHER;
}

static FileState file_state(const char *name) {
    struct stat st;
    return inspect_file(name,&st);
}

static bool folder(const char *name) {
    struct stat st;
    if (lstat(name,&st)==0) return S_ISDIR(st.st_mode);
    if (errno!=ENOENT) return false;
    if (mkdir(name, 0755) == 0) return true;
    return errno == EEXIST && lstat(name, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool commit(const char *directory) {
#ifdef __SWITCH2__
    (void)directory;
    return R_SUCCEEDED(fsdevCommitDevice("sdmc"));
#else
    int fd = open(directory, O_RDONLY);
    if (fd < 0) return false;
    bool ok = fsync(fd) == 0;
    return close(fd) == 0 && ok;
#endif
}

static bool flush(FILE *file) { return fflush(file) == 0 && fsync(fileno(file)) == 0; }


const char *store_extension(PackageKind kind) { return kind == PACKAGE_IZM ? "iza" : "nro"; }

static const char *kind_field(PackageKind kind) {
    if (kind == PACKAGE_ZIP_NRO) return "nro-zip";
    if (kind == PACKAGE_NRO) return "nro";
    return kind == PACKAGE_IZM_NRO ? "izm-nro" : "izm";
}

static bool identifier(const char *id) {
    size_t size = strlen(id);
    if (!size || size >= 48 || *id == '-') return false;
    for (; *id; ++id)
        if (!((*id >= 'a' && *id <= 'z') || (*id >= '0' && *id <= '9') || *id == '-')) return false;
    return true;
}

static bool hexadecimal(const char *value) {
    return strlen(value) == 64 && strspn(value, "0123456789abcdef") == 64;
}

static bool field(char *out, size_t capacity, const char *value) {
    size_t size = strlen(value);
    if (!size || size >= capacity) return false;
    for (const unsigned char *ch = (const unsigned char *)value; *ch; ++ch)
        if (*ch < 32 || *ch == 127) return false;
    memcpy(out, value, size + 1);
    return true;
}

static bool repository_url(const char *url) {
    if (strncmp(url, "https://", 8) || strlen(url) >= RELEASE_URL_MAX) return false;
    const char *host = url + 8, *slash = strchr(host, '/');
    if (!slash || slash == host || !slash[1]) return false;
    for (const unsigned char *p = (const unsigned char *)host; *p; ++p)
        if (*p <= 32 || *p >= 127 || *p == '\\') return false;
    return !memchr(host, '@', (size_t)(slash - host));
}

void store_repository(const Package *package, char url[RELEASE_URL_MAX]) {
    snprintf(url, RELEASE_URL_MAX, "%s", package->repository);
    if (!url[0] && package->release_url[0]) {
        snprintf(url, RELEASE_URL_MAX, "%s", package->release_url);
        char *release = strstr(url, "/releases/");
        if (release) *release = 0;
    }
}

static bool parts(char *line, char *values[], unsigned count) {
    for (unsigned index = 0; index < count; ++index) {
        values[index] = line;
        char *tab = strchr(line, '\t');
        if (index + 1 == count) return !tab;
        if (!tab) return false;
        *tab = '\0';
        line = tab + 1;
    }
    return false;
}

static bool app_line(Package *app, char *line) {
    char *values[7];
    if (!parts(line, values, 7) || !identifier(values[0])) return false;
    if (!strcmp(values[1], "nro")) app->kind = PACKAGE_NRO;
    else if (!strcmp(values[1], "nro-zip") && strcmp(values[0],"iz2s-cheese")) app->kind = PACKAGE_ZIP_NRO;
    else if (!strcmp(values[1], "izm-nro")) app->kind = PACKAGE_IZM_NRO;
    else if (!strcmp(values[1], "iza") || !strcmp(values[1], "izm")) app->kind = PACKAGE_IZM;
    else return false;
    return field(app->id, sizeof app->id, values[0]) &&
           field(app->version, sizeof app->version, values[2]) &&
           field(app->title, sizeof app->title, values[3]) &&
           field(app->author, sizeof app->author, values[4]) &&
           field(app->category, sizeof app->category, values[5]) &&
           field(app->description, sizeof app->description, values[6]);
}

static bool file_line(Package *app, char *line, bool receipt, bool extended) {
    char *values[4];
    bool executable = app->count == 0;
    if (app->count >= STORE_MAX_FILES || (!executable && app->kind != PACKAGE_IZM) ||
        !parts(line, values, receipt ? 4 : 3) || !hexadecimal(values[1])) return false;
    char expected[80];
    if (executable) snprintf(expected, sizeof expected, "launcher.%s", store_extension(app->kind));
    else snprintf(expected, sizeof expected, "asset-%s.izdata", values[1]);
    if (strcmp(values[2], expected)) {
        const char *name = values[2], *ext = strrchr(name,'.');
        if (!extended || !executable || (app->kind != PACKAGE_NRO && app->kind != PACKAGE_ZIP_NRO) ||
            !strcmp(app->id,"iz2s-cheese") || !ext || ext == name || strcasecmp(ext,".nro") ||
            strchr(name,'/') || *name == '.' || !zip_safe_path(name) || !field(expected,sizeof expected,name))
            return false;
    }
    for (unsigned i = 0; i < app->count; ++i)
        if (!strcmp(app->files[i].name, expected)) return false;
    size_t digits = strspn(values[0], "0123456789");
    if (!digits || digits > 10 || values[0][digits]) return false;
    uint64_t bytes = strtoull(values[0], NULL, 10);
    if (!bytes || bytes > RELEASE_MAX_FILE_BYTES) return false;
    if (receipt && strcmp(values[3], "0") && strcmp(values[3], "1")) return false;
    if (receipt && *values[3] == '1') app->owned |= UINT32_C(1) << app->count;
    PackageFile *file = &app->files[app->count++];
    strcpy(file->name, expected);
    strcpy(file->digest, values[1]);
    file->bytes = bytes;
    return true;
}

static bool zip_line(Package *app, char *line) {
    char *fields[3];
    if (app->kind != PACKAGE_ZIP_NRO || app->zip_bytes || app->count != 1 ||
        !parts(line,fields,3) || !hexadecimal(fields[1]) || !zip_safe_path(fields[2])) return false;
    const char *extension = strrchr(fields[2],'.');
    size_t digits = strspn(fields[0],"0123456789");
    if (!extension || strcasecmp(extension,".nro") || !digits || digits > 10 || fields[0][digits]) return false;
    app->zip_bytes = strtoull(fields[0],NULL,10);
    if (!app->zip_bytes || app->zip_bytes > RELEASE_MAX_FILE_BYTES) return false;
    strcpy(app->zip_digest,fields[1]);
    return field(app->zip_member,sizeof app->zip_member,fields[2]);
}

static bool trim_line(char line[768]) {
    char *end = strchr(line, '\n');
    if (!end) return false;
    if (end != line && end[-1] == '\r') --end;
    *end = '\0';
    return true;
}

static bool collect_catalogs(Store *store, StoreSettings *settings, bool download,
                             CatalogRefreshMode mode, const atomic_bool *cancel, char out[STORE_MESSAGE]);

static bool preferred_kind(PackageKind kind) {
#ifdef IZ_STORE_STANDALONE
    return kind == PACKAGE_NRO;
#else
    return kind == PACKAGE_IZM;
#endif
}

static bool catalog_error_at(char *out, unsigned line, const char *reason) {
    if (out) snprintf(out, STORE_MESSAGE, "Line %u: %s", line, reason);
    return false;
}

/* Keep receipts strict so an interrupted write cannot look complete. */
static int catalog_line(FILE *file, char line[768], unsigned number, bool receipt, char *out) {
    size_t used = 0;
    int ch;
    while ((ch = fgetc(file)) != EOF && ch != '\n') {
        if (!ch || used == 767) {
            catalog_error_at(out, number, ch ? "Row too long." : "Unexpected zero byte.");
            return -1;
        }
        line[used++] = (char)ch;
    }
    if (ch == EOF) {
        if (ferror(file) || (receipt && used)) {
            catalog_error_at(out, number, "Could not read the complete row.");
            return -1;
        }
        if (!used) return 0;
    }
    if (used && line[used-1] == '\r') --used;
    line[used] = 0;
    if (number == 1 && !receipt && !strncmp(line,"\xef\xbb\xbf",3))
        memmove(line,line+3,used-2);
    return 1;
}

static const char *missing_row(const Package *p, bool remote) {
    if (!p->count) return "Missing file row.";
    if (p->kind == PACKAGE_ZIP_NRO && !p->zip_bytes) return "Missing zip row.";
    if (remote && !p->release_url[0]) return "Missing GitHub download URL.";
    return NULL;
}

/* Temporary slot lists for catalog passes. Keep all versions of an ID in
 * the same bucket. Small feeds and allocation failures use the linear path. */
typedef struct { unsigned *slots, size; } IdIndex;

static IdIndex id_index(unsigned size) {
    return (IdIndex){size>=32 ? calloc(size,2*sizeof(unsigned)) : NULL,size};
}

static unsigned id_bucket(const IdIndex *index, const char *id) {
    unsigned key=0;
    while (*id) key=key*31u+(unsigned char)*id++;
    return key%index->size;
}

static void index_id(IdIndex *index, const char *id, unsigned slot) {
    if (!index->slots) return;
    unsigned bucket=id_bucket(index,id);
    index->slots[(size_t)index->size+slot]=index->slots[bucket];
    index->slots[bucket]=slot+1;
}

static unsigned first_slot(const IdIndex *index, const char *id) {
    return index->slots ? index->slots[id_bucket(index,id)]-1u : 0;
}

static unsigned next_slot(const IdIndex *index, unsigned slot) {
    return index->slots ? index->slots[(size_t)index->size+slot]-1u : slot+1;
}

static bool parse(FILE *file, App *apps, IdIndex ids, unsigned limit, unsigned *count, bool receipt,
                  bool remote, char *out) {
    char line[768];
    *count = 0;
    if (catalog_line(file,line,1,receipt,out) != 1)
        return catalog_error_at(out,1,"Missing or unreadable catalog header.");
    bool zip_catalog = !receipt && !strcmp(line,"IZSTORE4");
    bool variants = zip_catalog || (!receipt && !strcmp(line, "IZSTORE3"));
    bool online_catalog = variants || (!receipt && !strcmp(line, "IZSTORE2"));
    if (!online_catalog && strcmp(line, signature))
        return catalog_error_at(out,1,"Unsupported catalog format. Expected IZSTORE1 through IZSTORE4.");
    unsigned number = 1, app_row = 1;
    int status;
    while ((status = catalog_line(file,line,++number,receipt,out)) == 1) {
        if (!line[0] && !receipt) continue;
        if (!strncmp(line, "app\t", 4)) {
            if (*count == limit) return catalog_error_at(out,number,"Unexpected extra app.");
            if (*count) {
                const char *missing = missing_row(&apps[*count-1].package,remote);
                if (missing) return catalog_error_at(out,app_row,missing);
            }
            app_row = number;
            App *app = &apps[*count];
            memset(app, 0, sizeof *app);
            app->icon = (int)*count;
            if (!app_line(&app->package, line + 4))
                return catalog_error_at(out,number,"Invalid app ID, type or fields. Use eight tab-separated columns.");
            if (app->package.kind == PACKAGE_ZIP_NRO && !zip_catalog && !receipt)
                return catalog_error_at(out,number,"ZIP packages require IZSTORE4.");
            for (unsigned i=first_slot(&ids,app->package.id); i<*count; i=next_slot(&ids,i))
                if (!strcmp(apps[i].package.id, app->package.id) &&
                    (!variants || (apps[i].package.kind == app->package.kind &&
                     (!zip_catalog || !strcmp(apps[i].package.version,app->package.version) ||
                      !strcmp(app->package.id,"iz2s-cheese"))) ||
                     apps[i].package.kind == PACKAGE_IZM_NRO || app->package.kind == PACKAGE_IZM_NRO))
                    return catalog_error_at(out,number,"Duplicate app ID and build type.");
            index_id(&ids,app->package.id,*count);
            ++*count;
            continue;
        }
        if (!*count) return catalog_error_at(out,number,"Expected an app row.");
        Package *package = &apps[*count - 1].package;
        if ((zip_catalog || receipt) && !strncmp(line,"zip\t",4)) {
            if (!zip_line(package,line+4))
                return catalog_error_at(out,number,"Invalid ZIP size (max 4294967295 bytes), SHA-256 or NRO path.");
            /* Old receipts used app-local extraction even for switch/... members.
             * Only a catalog entry opts into automatic layout detection. */
            package->sd_layout = !receipt && zip_sd_member(package->zip_member)!=NULL;
        } else if (receipt && !strncmp(line,"layout\tsd\t",10)) {
            const char *member=zip_sd_member(package->zip_member);
            if (!member || package->sd_layout) return false;
            size_t prefix=(size_t)(member-package->zip_member);
            if (prefix ? (strlen(line+10)!=prefix-1 || strncmp(line+10,package->zip_member,prefix-1))
                       : strcmp(line+10,".")) return false;
            package->sd_layout=true;
        } else if (receipt && package->sd_layout && !strncmp(line,"folder\t",7)) {
            /* Early local builds recorded data roots here. The file manifest
             * already tracks each installed resource for updates and removal. */
            if (!zip_sd_path(line+7)) return false;
        } else if (online_catalog && !strncmp(line, "repository\t", 11)) {
            if (package->repository[0] || !repository_url(line + 11))
                return catalog_error_at(out,number,"Invalid or repeated repository URL.");
            strcpy(package->repository, line + 11);
        } else if (online_catalog && !strncmp(line, "github\t", 7)) {
            if (package->kind == PACKAGE_IZM_NRO || !package->count || package->release_url[0] ||
                !github_release_url(line + 7, package->kind == PACKAGE_ZIP_NRO ? "zip" : store_extension(package->kind)))
                return catalog_error_at(out,number,"Expected a single GitHub release URL after the file row.");
            strcpy(package->release_url, line + 7);
        } else if (!strncmp(line,"file\t",5)) {
            const char *size = line+5;
            size_t digits = strspn(size,"0123456789");
            if (!digits || digits > 10 || size[digits]!='\t' || !strtoull(size,NULL,10) ||
                strtoull(size,NULL,10)>RELEASE_MAX_FILE_BYTES)
                return catalog_error_at(out,number,"Invalid file size. Use 1 to 4294967295 bytes.");
            if (!file_line(package, line + 5, receipt, zip_catalog || receipt))
                return catalog_error_at(out,number,"Invalid file row. Check SHA-256, filename and column count.");
        } else return catalog_error_at(out,number,"Unknown row. Check the record type and tab separators.");
    }
    if (status < 0) return false;
    if (!*count) return catalog_error_at(out,number,"Catalog has no apps.");
    const char *missing = missing_row(&apps[*count-1].package,remote);
    if (missing) return catalog_error_at(out,app_row,missing);
    return !receipt || (apps[0].package.owned & 1u);
}

void store_clear(Store *store) {
    free(store->art_offsets);
    store->art_offsets=NULL;
    store->art_capacity=0;
    store->pending_artwork=0;
    free(store->apps); store->apps = NULL; store->count = 0;
    free(store->alternatives); store->alternatives = NULL; store->alternative_count = 0;
    store->catalog_count = 0;
    store->update_checked = false;
    store->local_catalog_available = false;
}

bool store_clone(Store *target, const Store *source) {
    if (target == source) return true;
    App *copy = source->count ? malloc((size_t)source->count * sizeof *copy) : NULL;
    if (source->count && !copy) return false;
    if (source->count) memcpy(copy, source->apps, (size_t)source->count * sizeof *copy);
    App *alternatives = source->alternative_count ?
        malloc((size_t)source->alternative_count * sizeof *alternatives) : NULL;
    if (source->alternative_count && !alternatives) { free(copy); return false; }
    if (alternatives)
        memcpy(alternatives, source->alternatives, (size_t)source->alternative_count * sizeof *alternatives);
    store_clear(target); *target = *source;
    /* Never share the UI's lazily populated offsets with a background job. */
    target->art_offsets=calloc(source->count,sizeof *target->art_offsets);
    target->art_capacity=target->art_offsets ? source->count : 0;
    target->apps = copy; target->alternatives = alternatives;
    return true;
}

/* Count validated record boundaries before allocating. No app-count ceiling. */
static bool parse_list(FILE *file, App **apps, unsigned *count, bool remote, char *out) {
    long start = ftell(file);
    char line[768];
    size_t capacity = 0;
    unsigned number = 0;
    int status;
    while ((status = catalog_line(file,line,++number,false,out)) == 1) {
        if (strncmp(line,"app\t",4)) continue;
        if (capacity == UINT_MAX || capacity >= SIZE_MAX / sizeof(App))
            return message(out,"Too many catalog entries.");
        ++capacity;
    }
    if (status < 0) return false;
    if (start < 0 || fseek(file,start,SEEK_SET)) return message(out,"Could not reread the catalog on SD.");
    App *next = calloc(capacity ? capacity : 1, sizeof *next);
    if (!next) return message(out,"Not enough memory to load the catalog.");
    unsigned parsed = 0;
    IdIndex ids=id_index((unsigned)capacity);
    bool valid=parse(file,next,ids,capacity,&parsed,false,remote,out);
    free(ids.slots);
    if (!valid) { free(next); return false; }
    free(*apps); *apps = next; *count = parsed;
    return true;
}

static bool load_local_list(Store *store, const char *source, char out[STORE_MESSAGE]) {
    store->count = 0;
    FileState state = file_state(source);
    if (state == ABSENT) return true;
    FILE *file = state == REGULAR ? fopen(source, "rb") : NULL;
    if (!file) return message(out, "The local catalog could not be read.");
    bool ok = parse_list(file, &store->apps, &store->count, false, out);
    fclose(file);
    if (ok) return true;
    store->count = 0;
    return false;
}

static const char *local_catalog_dir(const char *root) {
    char name[STORE_PATH];
    if (path(name, "%s" STORE_CATALOG_DIR "/catalog.tsv", root) && file_state(name) != ABSENT)
        return STORE_CATALOG_DIR;
    return STORE_DIR;
}

static bool local_catalog_available(const char *root) {
    char name[STORE_PATH];
    return path(name, "%s%s/catalog.tsv", root, local_catalog_dir(root)) && file_state(name) == REGULAR;
}

static bool load_catalog(Store *store, const char *root, StoreSettings *settings,
                         bool download, CatalogRefreshMode mode, const atomic_bool *cancel, char out[STORE_MESSAGE]) {
    store_clear(store);
    if (!path(store->root, "%s", root) || strlen(root) + 256 >= STORE_PATH)
        return message(out, "SD path is too long.");
    return collect_catalogs(store, settings, download, mode, cancel, out);
}

bool store_load(Store *store, const char *root, char out[STORE_MESSAGE]) {
    StoreSettings settings;
    store_settings_read(root, &settings);
    bool ok=load_catalog(store,root,&settings,false,CATALOG_CACHED,NULL,out);
    store_inventory(store,false,NULL);
    return ok || store->count;
}

static bool cancelled(Progress progress) {
    return progress.cancel && atomic_load(progress.cancel);
}

static bool hash_hex(Hash *hash, char digest[65]) {
    uint8_t bytes[32];
    if (!hash_close(hash, bytes)) return false;
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < sizeof bytes; ++i) {
        digest[2*i] = digits[bytes[i] >> 4];
        digest[2*i+1] = digits[bytes[i] & 15];
    }
    digest[64] = 0;
    return true;
}

static bool transfer(const char *source, FILE *destination, uint64_t bytes, char digest[65],
                     Progress progress, uint64_t done, uint64_t total) {
    if (!bytes || bytes > RELEASE_MAX_FILE_BYTES || file_state(source) != REGULAR) return false;
    FILE *input = fopen(source, "rb");
    if (!input) return false;
    struct stat st;
    uint8_t *block = malloc(bytes < BLOCK_SIZE ? (size_t)bytes : BLOCK_SIZE);
    Hash hash;
    bool ok = block && fstat(fileno(input), &st) == 0 &&
              st.st_size > 0 && (uint64_t)st.st_size == bytes && hash_open(&hash);
    if (ok) {
        for (uint64_t offset = 0; offset < bytes;) {
            if (cancelled(progress)) { ok = false; break; }
            size_t count = bytes - offset < BLOCK_SIZE ? (size_t)(bytes - offset) : BLOCK_SIZE;
            if (fread(block, 1, count, input) != count || !hash_write(&hash, block, count) ||
                (destination && fwrite(block, 1, count, destination) != count)) {
                ok = false;
                break;
            }
            offset += count;
            if (progress.report) progress.report(progress.context, done + offset, total);
        }
        if (fgetc(input) != EOF || ferror(input)) ok = false;
        if (!hash_hex(&hash, digest)) ok = false;
    }
    free(block);
    return fclose(input) == 0 && ok;
}

static bool matches(const char *name, const PackageFile *file, const atomic_bool *cancel) {
    char digest[65];
    return transfer(name, NULL, file->bytes, digest, (Progress){.cancel=cancel}, 0, 0) &&
           !strcmp(digest, file->digest);
}

static uint32_t read_word(const uint8_t *value) {
    return (uint32_t)value[0] | ((uint32_t)value[1] << 8) |
        ((uint32_t)value[2] << 16) | ((uint32_t)value[3] << 24);
}

static int compare_asset_names(const void *left, const void *right) {
    const PackageFile *const *a = left;
    const PackageFile *const *b = right;
    return compare_file_names((*a)->name, (*b)->name, false);
}

static bool valid_companions(const uint8_t header[512], const Package *app) {
    unsigned count = app->count - 1;
    if (!(read_word(header + 20) & 8u)) return count == 0;
    if (read_word(header + 8) != 2 || !count || read_word(header + 160) != count) return false;

    const PackageFile *files[STORE_MAX_FILES - 1];
    uint64_t total = 0;
    for (unsigned i = 0; i < count; ++i) {
        files[i] = &app->files[i + 1];
        total += files[i]->bytes;
    }
    if (read_word(header + 164) != total) return false;
    qsort(files, count, sizeof *files, compare_asset_names);

    // Canonical asset list used by the IZ2S package builder and importer.
    const char prefix[] = "iz2s.sd-assets.v1\n[";
    uint8_t digest[32];
    Hash hash;
    if (!hash_open(&hash)) return false;
    bool ok = hash_write(&hash, prefix, sizeof prefix - 1);
    for (unsigned i = 0; ok && i < count; ++i) {
        const PackageFile *asset = files[i];
        char row[192];
        int length = snprintf(row, sizeof row, "%s[\"%s\",%llu,\"%s\"]",
                              i ? "," : "", asset->name, (unsigned long long)asset->bytes, asset->digest);
        ok = length > 0 && (size_t)length < sizeof row && hash_write(&hash, row, (size_t)length);
    }
    ok = ok && hash_write(&hash, "]", 1);
    return hash_close(&hash, digest) && ok && !memcmp(header + 368, digest, sizeof digest);
}

static bool valid_image(const char *file, const Package *app) {
    uint8_t head[4096];
    size_t need = app->kind == PACKAGE_IZM ? 512 : sizeof head;
    if (app->files[0].bytes < need || file_state(file) != REGULAR) return false;
    FILE *input = fopen(file, "rb");
    if (!input) return false;
    bool ok = fread(head, 1, need, input) == need;
    fclose(input);
    if (!ok) return false;
    if (app->kind != PACKAGE_IZM) {
        if (memcmp(head + 16, "NRO0", 4)) return false;
#ifdef __SWITCH2__
        NroOunceInfo info;
        return nroGetOunceInfo(head, need, &info) && info.platform == NroPlatform_Switch2;
#else
        uint32_t mod = read_word(head + 4);
        if (mod < 128 || mod > need - 28 || memcmp(head + mod, "MOD0", 4)) return false;
        for (unsigned offset = mod + 28; offset + 12 <= need && offset + 12 <= mod + 128; offset += 4)
            if (!memcmp(head + offset, "OUN0", 4) && read_word(head + offset + 4) == 2 &&
                read_word(head + offset + 8) == 1) return true;
        return false;
#endif
    }
    uint32_t version = read_word(head + 8);
    return !memcmp(head, "IZSDAPP1", 8) && (version == 1 || version == 2) &&
        read_word(head + 12) == 512 && read_word(head + 16) == app->files[0].bytes &&
        !memcmp(head + 24, app->id, strlen(app->id) + 1) &&
        valid_companions(head, app);
}

static bool read_saved_receipt(const char *directory, const Package *wanted,
                               const char *digest, App *receipt) {
    char name[STORE_PATH];
    if (!hexadecimal(digest) || !path(name,"%s/.izstore-%s.tsv",directory,digest) ||
        file_state(name)!=REGULAR) return false;
    FILE *stream=fopen(name,"rb");
    if (!stream) return false;
    unsigned count;
    bool ok=parse(stream,receipt,(IdIndex){0},1,&count,true,false,NULL);
    fclose(stream);
    const Package *old=&receipt->package;
    return ok && count==1 && !strcmp(old->id,wanted->id) &&
           !strcmp(store_extension(old->kind),store_extension(wanted->kind)) &&
           !strcmp(old->files[0].digest,digest);
}

static bool verify_receipt(const char *directory, const Package *wanted, const char *file,
                           App *receipt, const atomic_bool *cancel) {
    struct stat st;
    char digest[65];
    return !stat(file,&st) && st.st_size>0 &&
           transfer(file,NULL,(uint64_t)st.st_size,digest,(Progress){.cancel=cancel},0,0) &&
           read_saved_receipt(directory,wanted,digest,receipt) &&
           receipt->package.files[0].bytes==(uint64_t)st.st_size;
}

static bool read_receipt(const char *directory, const Package *wanted, const char *file, App *receipt) {
    return verify_receipt(directory,wanted,file,receipt,NULL);
}

static void module_paths(const Store *store, const Package *app, char dir[STORE_PATH],
                         char active[STORE_PATH], char backup[STORE_PATH]) {
    path(dir, "%s" INSTALL_DIR "/%s", store->root, app->id);
#ifdef IZ_STORE_STANDALONE
    path(active, "%s/%s.nro", dir, app->id);
    path(backup, "%s/.izstore-backup", dir);
#else
    path(active, "%s/launcher.%s", dir, store_extension(app->kind));
    path(backup, "%s/.izstore-backup.%s", dir, store_extension(app->kind));
#endif
}

static bool named_nro(const Package *p) {
    return (p->kind==PACKAGE_NRO || p->kind==PACKAGE_ZIP_NRO) &&
           (p->sd_layout || strcmp(p->files[0].name,"launcher.nro"));
}

static bool legacy_zip_update(const Package *next, const Package *previous) {
    return next->sd_layout && previous->kind==PACKAGE_ZIP_NRO && !named_nro(previous) &&
           !strcmp(next->files[0].name,"launcher.nro") && !strcmp(previous->zip_member,next->zip_member);
}

bool store_custom_destination(const Package *p, char out[STORE_PATH]) {
    char dest[STORE_PATH];
    if (!named_nro(p) || !nro_target(p,dest)) return false;
    return dest[0]=='/' ? path(out,"%s",dest) : path(out,INSTALL_DIR "/%s/%s",p->id,dest);
}

#define LAUNCH_PATH ".izstore-launch-path"

/* Resolve journal paths relative to the receipt folder or the SD mount.
 * Validate every parent before reading, writing or recovering across folders. */
static bool bundle_target(const char *live, const char *name, char target[STORE_PATH], bool create) {
    size_t start=strlen(live);
    if (*name=='/') {
        const char *id=strrchr(live,'/');
        if (!id || (size_t)(id-live)<strlen(INSTALL_DIR) || !zip_sd_path(name+1) ||
            !strchr(name+1,'/')) return false;
        start=(size_t)(id-live)-strlen(INSTALL_DIR);
        if (strncmp(live+start,INSTALL_DIR "/",strlen(INSTALL_DIR)+1) ||
            !path(target,"%.*s%s",(int)start,live,name)) return false;
    } else if (!zip_safe_path(name) || !path(target,"%s/%s",live,name)) return false;
    for (char *p=target+start+1; *p; ++p) {
        if (*p!='/') continue;
        *p=0;
        struct stat st;
        bool ok=create ? folder(target) : (lstat(target,&st)==0 ? S_ISDIR(st.st_mode) : errno==ENOENT);
        *p='/';
        if (!ok) return false;
    }
    return true;
}

/* Resolve the last committed destination even if today's catalog renamed it. */
static bool installed_path(const char *live, const Package *p, char active[STORE_PATH]) {
    if (p->kind==PACKAGE_IZM || !strcmp(p->id,"iz2s-cheese")) return true;
    char marker[STORE_PATH], name[768];
    if (!path(marker,"%s/" LAUNCH_PATH,live)) return false;
    FileState state=file_state(marker);
    if (state==ABSENT) return true;
    if (state!=REGULAR) return false;
    FILE *f=fopen(marker,"rb");
    if (!f) return false;
    bool ok=fgets(name,sizeof name,f) && trim_line(name) && fgetc(f)==EOF && !ferror(f);
    if (fclose(f) || !ok) return false;
    const char *ext=strrchr(name,'.');
    return ext && !strcasecmp(ext,".nro") && (*name!='/' || !strncasecmp(name,"/switch/",8)) &&
           bundle_target(live,name,active,false) && file_state(active)!=OTHER;
}

static void cleanup_old(const char *directory, const Package *previous, const Package *next);

static bool bundle_recover_state(const char *directory, bool *verify, bool *missing);
static bool bundle_recover(const char *directory) {
    return bundle_recover_state(directory,NULL,NULL);
}
static bool zip_resources_missing(const char *directory, const Package *package, const atomic_bool *cancel);
typedef struct Inventory Inventory;
static bool saved_installation(const Store *store, const Inventory *index, const char *directory, const Package *wanted,
                               const char *active, const struct stat *active_info, App *receipt);
static bool inventory_record(const Store *store, const Package *package);
static void inventory_forget(const Store *store, const Package *package);

static bool recover(const char *directory, const char *active, const char *backup,
                    const Package *package) {
    if (file_state(backup) == ABSENT) return true;
    App old;
    if (!read_receipt(directory, package, backup, &old)) return false;
    if (file_state(active) == ABSENT)
        return rename(backup, active) == 0 && commit(directory);
    App current;
    if (!read_receipt(directory, package, active, &current) || unlink(backup) || !commit(directory)) return false;
    cleanup_old(directory, &old.package, &current.package);
    return commit(directory);
}

#ifdef IZ_STORE_STANDALONE
static FileState flat_install(const Store *store, const Package *app) {
    char name[STORE_PATH];
    path(name, "%s" INSTALL_DIR "/%s.nro", store->root, app->id);
    return file_state(name);
}
#else
static bool conflict(const char *directory, const Package *app) {
    char other[STORE_PATH];
    path(other, "%s/launcher.%s", directory, app->kind == PACKAGE_IZM ? "nro" : "iza");
    return file_state(other) != ABSENT;
}
#endif

static bool is_store_entry(const Package *package) {
    return !strcmp(package->id, "iz2s-cheese");
}

const App *store_self_entry(const Store *store) {
    if (store->update_checked) return &store->update;
    for (unsigned i = 0; i < store->count; ++i)
        if (is_store_entry(&store->apps[i].package) &&
#ifdef IZ_STORE_STANDALONE
            store->apps[i].package.kind == PACKAGE_NRO)
#else
            store->apps[i].package.kind == PACKAGE_IZM)
#endif
            return &store->apps[i];
    return NULL;
}

#ifndef IZ_STORE_MODULE
static const char *running_version;
#endif
#ifdef IZ_STORE_STANDALONE
static const char store_program[] = "/switch/iz2s-cheese/iz2s-cheese.nro";
void store_set_running_nro(const char *path, const char *version) {
    if (path && !strncmp(path, "sdmc:", 5)) path += 5;
    running_version = path && !strcmp(path, store_program) ? version : NULL;
}
#else
static const char store_program[] = MODULE_DIR "/iz2s-cheese/launcher.iza";
#ifndef IZ_STORE_MODULE
void store_set_running_iza(const char *version) { running_version = version; }
#endif
#endif

static const char *store_running_version(void) {
#ifdef IZ_STORE_MODULE
    return IZ_STORE_VERSION;
#else
    return running_version;
#endif
}

static bool stable_version(const char *value, unsigned parts[3]) {
    for (unsigned i = 0; i < 3; ++i) {
        size_t digits = strspn(value, "0123456789");
        if (!digits || digits > 4) return false;
        char separator = value[digits];
        /* The public X.Y form is equivalent to X.Y.0. Keep X.Y-Z builds readable. */
        parts[i] = (unsigned)strtoul(value, NULL, 10);
        if (i==1 && !separator) { parts[2]=0; return true; }
        if (separator != (i == 2 ? '\0' : '.') && !(i == 1 && separator == '-')) return false;
        value += digits + (i < 2);
    }
    return true;
}

static bool numeric_version(const char *v) {
    size_t n = strspn(v, "0123456789.");
    return n && !v[n] && v[0] != '.' && v[n-1] != '.' && !strstr(v, "..");
}

/* Compare numeric components without converting potentially long tags to integers. */
static InstallState compare_numbers(const char *installed, const char *catalog) {
    while (*installed || *catalog) {
        while (*installed == '0') ++installed;
        while (*catalog == '0') ++catalog;
        size_t a = strspn(installed, "0123456789"), b = strspn(catalog, "0123456789");
        if (a != b) return a > b ? NEWER_INSTALLED : UPDATE_AVAILABLE;
        int cmp = memcmp(installed, catalog, a);
        if (cmp) return cmp > 0 ? NEWER_INSTALLED : UPDATE_AVAILABLE;
        installed += a;
        catalog += b;
        if (*installed) ++installed;
        if (*catalog) ++catalog;
    }
    return DIFFERENT_BUILD;
}

/* Keep named channels separate. A numbered build can use 1.0-12 or
 * 1.0.0-switch2-12. An arbitrary tag such as beta requires a manual choice. */
static InstallState compare_versions(const char *installed, const char *catalog) {
    if (*installed == 'v' || *installed == 'V') ++installed;
    if (*catalog == 'v' || *catalog == 'V') ++catalog;
    if (numeric_version(installed) && numeric_version(catalog)) return compare_numbers(installed,catalog);
    const char *a=strrchr(installed,'-'), *b=strrchr(catalog,'-');
    if (!a || !b || !numeric_version(a+1) || !numeric_version(b+1)) return DIFFERENT_BUILD;
    size_t left=strspn(installed,"0123456789."), right=strspn(catalog,"0123456789.");
    size_t suffix=(size_t)(a-installed)-left;
    if (left>=24 || right>=24 || suffix!=(size_t)(b-catalog)-right ||
        memcmp(installed+left,catalog+right,suffix)) return DIFFERENT_BUILD;
    char old[24]={0}, next[24]={0};
    memcpy(old,installed,left);
    memcpy(next,catalog,right);
    if (!numeric_version(old) || !numeric_version(next)) return DIFFERENT_BUILD;
    InstallState major=compare_numbers(old,next);
    return major==DIFFERENT_BUILD ? compare_numbers(a+1,b+1) : major;
}

static InstallState compare_builds(const Package *previous, const Package *candidate) {
    /* Different releases can reuse an executable. Its hash alone does not
     * identify the installed version or its matching resources. */
    InstallState order=compare_versions(previous->version,candidate->version);
    if (order==NEWER_INSTALLED || order==UPDATE_AVAILABLE) return order;
    if ((previous->kind == PACKAGE_ZIP_NRO) == (candidate->kind == PACKAGE_ZIP_NRO) &&
        !strcmp(previous->files[0].digest, candidate->files[0].digest) &&
        !strcmp(previous->files[0].name,candidate->files[0].name) &&
        !strcmp(previous->zip_member,candidate->zip_member) &&
        (candidate->kind != PACKAGE_ZIP_NRO ||
         (previous->kind == PACKAGE_ZIP_NRO && !strcmp(previous->zip_digest,candidate->zip_digest))))
        return INSTALLED;
    return order;
}

static bool self_update_available(const Store *store, const Package *package) {
    unsigned current[3], candidate[3];
#ifdef IZ_STORE_STANDALONE
    if (package->kind != PACKAGE_NRO || package->count != 1) return false;
#else
    if (package->kind != PACKAGE_IZM || !package->count) return false;
#endif
    const char *version = store_running_version();
    if (!version || !stable_version(version, current) || !stable_version(package->version, candidate)) return false;
    char expected[RELEASE_URL_MAX];
    int length = snprintf(expected, sizeof expected,
        "https://github.com/byizmysh/iz2s-cheese/releases/download/v%s/iz2s-cheese.%s",
        package->version, store_extension(package->kind));
    if (length < 0 || (size_t)length >= sizeof expected || strcmp(expected, package->release_url)) return false;
    for (unsigned i = 0; i < 3; ++i)
        if (candidate[i] != current[i]) return candidate[i] > current[i];
    char installed[STORE_PATH];
    return path(installed, "%s%s", store->root, store_program) && file_state(installed) == REGULAR &&
        !matches(installed, &package->files[0], NULL);
}

static void refresh_app(const Store *store, const Inventory *index, App *app, bool verify, App *record,
                        const atomic_bool *cancel) {
    app->legacy_zip_path = false;
    app->installed_version[0] = '\0';
    if (is_store_entry(&app->package)) {
        app->state = SELF_ENTRY;
        const char *version = store_running_version();
        if (version) snprintf(app->installed_version, sizeof app->installed_version, "%s", version);
        if (self_update_available(store, &app->package)) app->state = UPDATE_AVAILABLE;
        return;
    }
#ifdef IZ_STORE_STANDALONE
    if (app->package.kind == PACKAGE_IZM) { app->state = UNAVAILABLE; return; }
#endif
    char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH];
    module_paths(store, &app->package, directory, active, backup);
    /* A cold start must settle a pending SD transaction before the cached
     * list reads any receipt, marker or executable it may have replaced. */
    bool missing=false;
    if (!bundle_recover_state(directory,&verify,&missing) ||
        (!missing && (!installed_path(directory,&app->package,active) ||
                      !recover(directory,active,backup,&app->package)))) {
        app->state=UNAVAILABLE;
        return;
    }
    /* No marker, backup, receipt or default launcher can exist in a missing
     * directory. Flat and custom SD destinations still need their own checks. */
    struct stat active_info;
    FileState state = missing ? ABSENT : inspect_file(active,&active_info);
    App receipt;
    bool recorded = false;
    if (state==REGULAR && verify) recorded=verify_receipt(directory,&app->package,active,&receipt,cancel);
    if (!missing && (state==ABSENT || (state==REGULAR && !verify)))
        recorded=saved_installation(store,index,directory,&app->package,active,state==REGULAR ? &active_info : NULL,&receipt);
    if (recorded && record) *record=receipt;
    if (state==ABSENT && recorded) {
        strcpy(app->installed_version,receipt.package.version);
        InstallState change=compare_builds(&receipt.package,&app->package);
        app->state=change==NEWER_INSTALLED ? NEWER_INSTALLED : REPAIR_AVAILABLE;
        return;
    }
    if (state==ABSENT && named_nro(&app->package)) {
        char name[STORE_PATH];
        if (!nro_target(&app->package,name) || !bundle_target(directory,name,active,false)) {
            app->state=UNAVAILABLE;
            return;
        }
        FileState custom=file_state(active);
        if (custom!=ABSENT) {
            app->state=custom==REGULAR ? EXTERNAL : UNAVAILABLE;
            return;
        }
    }
#ifdef IZ_STORE_STANDALONE
    if (state == ABSENT) {
        FileState flat = flat_install(store, &app->package);
        app->state = flat == REGULAR ? EXTERNAL : flat == ABSENT ? NOT_INSTALLED : UNAVAILABLE;
        return;
    }
    if (state != REGULAR) { app->state = UNAVAILABLE; return; }
#else
    if (state == ABSENT) {
        char icon[STORE_PATH];
        if (!missing && path(icon, "%s/.izcheese-icon.rgba", directory) && file_state(icon) == REGULAR && unlink(icon) == 0)
            commit(directory);
        app->state = !missing && conflict(directory, &app->package) ? UNAVAILABLE : NOT_INSTALLED;
        return;
    }
    if (state != REGULAR || conflict(directory, &app->package)) { app->state = UNAVAILABLE; return; }
#endif
    if (!recorded) { app->state = EXTERNAL; return; }
    app->legacy_zip_path = legacy_zip_update(&app->package,&receipt.package);
    strcpy(app->installed_version, receipt.package.version);
    app->state = compare_builds(&receipt.package, &app->package);
    if (app->state != INSTALLED) return;
    if (verify && receipt.package.kind==PACKAGE_ZIP_NRO &&
        zip_resources_missing(directory,&receipt.package,cancel)) app->state=REPAIR_AVAILABLE;
    for (unsigned i = 1; i < receipt.package.count; ++i) {
        char resource[STORE_PATH];
        path(resource, "%s/%s", directory, receipt.package.files[i].name);
        if (file_state(resource) != REGULAR) app->state = REPAIR_AVAILABLE;
    }
}

void store_refresh(const Store *store, App *app) {
    refresh_app(store,NULL,app,true,NULL,NULL);
}

/* Bounded JSON reader for GitHub's official release metadata. Never evaluates JSON. */
typedef struct { const char *begin, *end; } Json;
static const char *json_space(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

static const char *json_end(const char *p, const char *end, unsigned depth) {
    p = json_space(p, end);
    if (p == end || depth > 24) return NULL;
    if (*p == '"') {
        for (++p; p < end; ++p) {
            if ((unsigned char)*p < 32) return NULL;
            if (*p == '"') return p + 1;
            if (*p=='\\') {
                if (++p==end) return NULL;
                if (*p=='u') {
                    for (unsigned i=0;i<4;++i)
                        if (++p==end || !*p || !strchr("0123456789abcdefABCDEF",*p)) return NULL;
                } else if (!*p || !strchr("\"\\/bfnrt",*p)) return NULL;
            }
        }
        return NULL;
    }
    if (*p == '{' || *p == '[') {
        bool object = *p == '{'; char close = object ? '}' : ']';
        p = json_space(p + 1, end);
        if (p < end && *p == close) return p + 1;
        while (p < end) {
            if (object) {
                if (*p != '"' || !(p = json_end(p, end, depth + 1))) return NULL;
                p = json_space(p, end);
                if (p == end || *p != ':') return NULL;
                p = json_space(p + 1, end);
            }
            if (!(p = json_end(p, end, depth + 1))) return NULL;
            p = json_space(p, end);
            if (p < end && *p == close) return p + 1;
            if (p == end || *p != ',') return NULL;
            p = json_space(p + 1, end);
        }
        return NULL;
    }
    if (end-p>=4 && (!memcmp(p,"true",4) || !memcmp(p,"null",4))) return p+4;
    if (end-p>=5 && !memcmp(p,"false",5)) return p+5;
    if (*p=='-') ++p;
    if (p==end || *p<'0' || *p>'9') return NULL;
    if (*p=='0') ++p;
    else while (p<end && *p>='0' && *p<='9') ++p;
    if (p<end && *p=='.') {
        if (++p==end || *p<'0' || *p>'9') return NULL;
        while (p<end && *p>='0' && *p<='9') ++p;
    }
    if (p<end && (*p=='e' || *p=='E')) {
        ++p;
        if (p<end && (*p=='+' || *p=='-')) ++p;
        if (p==end || *p<'0' || *p>'9') return NULL;
        while (p<end && *p>='0' && *p<='9') ++p;
    }
    return p;
}

static Json json_member(Json object, const char *key) {
    const char *p = json_space(object.begin, object.end);
    if (p == object.end || *p++ != '{') return (Json){0};
    p = json_space(p, object.end);
    while (p < object.end && *p != '}') {
        const char *key_end = json_end(p, object.end, 0);
        if (!key_end || *p != '"') break;
        bool match = (size_t)(key_end - p) == strlen(key) + 2 && !memcmp(p + 1, key, strlen(key));
        p = json_space(key_end, object.end);
        if (p == object.end || *p++ != ':') break;
        p = json_space(p, object.end);
        const char *end = json_end(p, object.end, 0);
        if (!end) break;
        if (match) return (Json){p, end};
        p = json_space(end, object.end);
        if (p == object.end || *p++ != ',') break;
        p = json_space(p, object.end);
    }
    return (Json){0};
}

static bool json_text(Json value, char *out, size_t capacity) {
    if (!value.begin || value.end - value.begin < 2 || *value.begin != '"' || value.end[-1] != '"') return false;
    size_t bytes = (size_t)(value.end - value.begin - 2);
    if (bytes >= capacity) return false;
    /* Selected fields are ASCII names, hashes and URLs; no escaped forms are accepted. */
    for (size_t i = 0; i < bytes; ++i)
        if ((unsigned char)value.begin[i + 1] < 32 || value.begin[i + 1] == '\\') return false;
    memcpy(out, value.begin + 1, bytes); out[bytes] = 0; return true;
}

typedef struct { char *data; size_t bytes, capacity; } ReleaseBuffer;
static bool release_sink(void *context, const void *bytes, size_t count) {
    ReleaseBuffer *buffer = context;
    if (count > buffer->capacity - buffer->bytes) return false;
    memcpy(buffer->data + buffer->bytes, bytes, count); buffer->bytes += count;
    return true;
}

#include "versions.inc"

static bool release_package(Json release, Package *package) {
    char tag[32]; unsigned version[3];
    Json draft = json_member(release, "draft"), pre = json_member(release, "prerelease");
    if (!draft.begin || draft.end - draft.begin != 5 || memcmp(draft.begin, "false", 5) ||
        !pre.begin || pre.end - pre.begin != 5 || memcmp(pre.begin, "false", 5) ||
        !json_text(json_member(release, "tag_name"), tag, sizeof tag) || *tag != 'v' ||
        !stable_version(tag + 1, version)) return false;
#ifdef IZ_STORE_STANDALONE
    package->kind = PACKAGE_NRO;
#else
    package->kind = PACKAGE_IZM;
#endif
    strcpy(package->id, "iz2s-cheese"); strcpy(package->title, "IZ2S Cheese");
    strcpy(package->author, "IZMYSH"); strcpy(package->category, "Tools");
    strcpy(package->version, tag + 1);
    strcpy(package->repository, "https://github.com/byizmysh/iz2s-cheese");
    char launcher[32]; snprintf(launcher, sizeof launcher, "iz2s-cheese.%s", store_extension(package->kind));
    Json assets = json_member(release, "assets");
    if (!assets.begin || *assets.begin != '[') return false;
    const char *p = json_space(assets.begin + 1, assets.end);
    bool executable = false;
    while (p < assets.end && *p != ']') {
        const char *end = json_end(p, assets.end, 0);
        if (!end || *p != '{') return false;
        Json asset = {p, end}; char name[128], digest[80], url[RELEASE_URL_MAX];
        if (!json_text(json_member(asset, "name"), name, sizeof name)) return false;
        bool main = !strcmp(name, launcher);
        bool companion = package->kind == PACKAGE_IZM && !strncmp(name, "asset-", 6) &&
            strlen(name) == 77 && !strcmp(name + 70, ".izdata");
        if (main || companion) {
            Json size = json_member(asset, "size");
            if (!size.begin || size.end - size.begin > 10 || size.begin == size.end ||
                !json_text(json_member(asset, "digest"), digest, sizeof digest) ||
                strncmp(digest, "sha256:", 7) || !hexadecimal(digest + 7) ||
                !json_text(json_member(asset, "browser_download_url"), url, sizeof url)) return false;
            for (const char *digit = size.begin; digit < size.end; ++digit)
                if (*digit < '0' || *digit > '9') return false;
            uint64_t bytes = strtoull(size.begin, NULL, 10);
            if (!bytes || bytes > RELEASE_MAX_FILE_BYTES || package->count == STORE_MAX_FILES) return false;
            char expected[RELEASE_URL_MAX];
            int length = snprintf(expected, sizeof expected,
                "https://github.com/byizmysh/iz2s-cheese/releases/download/%s/%s", tag, name);
            if (length < 0 || length >= (int)sizeof expected || strcmp(expected, url) ||
                !github_release_url(url, NULL)) return false;
            if ((main && executable) || (companion && strncmp(name + 6, digest + 7, 64))) return false;
            for (unsigned i = 0; i < package->count; ++i)
                if (!strcmp(package->files[i].name, name)) return false;
            unsigned slot = package->count++;
            if (main) {
                if (slot) package->files[slot] = package->files[0];
                slot = 0; executable = true; strcpy(package->release_url, url);
            }
            PackageFile *file = &package->files[slot];
            file->bytes = bytes; strcpy(file->digest, digest + 7);
            if (main) snprintf(file->name, sizeof file->name, "launcher.%s", store_extension(package->kind));
            else memcpy(file->name, name, strlen(name) + 1);
        }
        p = json_space(end, assets.end);
        if (p < assets.end && *p == ',') p = json_space(p + 1, assets.end);
        else break;
    }
    return executable;
}

bool store_can_check_automatically(const Store *store) {
    char active[STORE_PATH];
    return store_running_version() && path(active,"%s%s",store->root,store_program) &&
           file_state(active) == REGULAR;
}

/* Keep the official release visible even if a custom feed omits Cheese. */
bool store_show_update(Store *store, const App *update) {
    App checked = *update;
    unsigned i = 0;
    while (i < store->count && !is_store_entry(&store->apps[i].package)) ++i;
    if (i < store->count) {
        checked.catalog = store->apps[i].catalog;
        strcpy(checked.package.description,store->apps[i].package.description);
    } else if (checked.state == UPDATE_AVAILABLE) {
        App *apps = realloc(store->apps,((size_t)store->count+1)*sizeof *apps);
        if (!apps) return false;
        store->apps = apps;
        ++store->count;
        checked.catalog = LOCAL_CATALOG;
        strcpy(checked.package.description,"Official IZ2S Cheese update from GitHub.");
    }
    checked.icon = (int)i;
    if (i < store->count) store->apps[i] = checked;
    store->update = checked;
    store->update_checked = true;
    return true;
}

bool store_check_update(Store *store, const atomic_bool *cancel, char out[STORE_MESSAGE]) {
    ReleaseBuffer buffer = {.data = malloc(64u * 1024u + 1), .capacity = 64u * 1024u};
    if (!buffer.data) return message(out, "Not enough memory to check updates.");
    bool ok = github_latest_release(release_sink, &buffer, cancel, out);
    buffer.data[buffer.bytes]=0;
    if (cancel && atomic_load(cancel)) ok=message(out,"Cheese update check cancelled.");
    App update = {0};
    if (ok) {
        const char *end = json_end(buffer.data, buffer.data + buffer.bytes, 0);
        ok = end && json_space(end, buffer.data + buffer.bytes) == buffer.data + buffer.bytes &&
            release_package((Json){buffer.data, end}, &update.package);
        if (!ok) message(out, "The official release has incomplete or unsupported update metadata.");
    }
    free(buffer.data);
    if (!ok) return false;
    store_refresh(store, &update);
    if (!store_show_update(store,&update)) return message(out,"Not enough memory to display the update.");
    const char *version = store_running_version();
    if (update.state == UPDATE_AVAILABLE && !strcmp(version, update.package.version))
        snprintf(out, STORE_MESSAGE, "The official build of IZ2S Cheese %s differs from your copy. Reinstall it?", version);
    else if (update.state == UPDATE_AVAILABLE)
        snprintf(out, STORE_MESSAGE, "IZ2S Cheese %s is available. Download and install this update?", update.package.version);
    else if (!version)
        snprintf(out, STORE_MESSAGE, "Latest version: %s. Use the official SD path to enable updates.", update.package.version);
    else
        snprintf(out, STORE_MESSAGE, "You are up to date. Running %s; latest stable release %s.", version, update.package.version);
    return true;
}

static FILE *open_new(const char *name) {
    int fd = open(name, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return NULL;
    FILE *file = fdopen(fd, "wb");
    if (!file) { close(fd); unlink(name); }
    return file;
}

static FILE *control_read(const char *name) {
    char backup[STORE_PATH];
    if (file_state(name) == REGULAR) return fopen(name, "rb");
    if (file_state(name) == ABSENT && path(backup, "%s.bak", name) && file_state(backup) == REGULAR)
        return fopen(backup, "rb");
    return NULL;
}

static bool read_program_icon(const char *active, bool iza, uint32_t *pixels) {
    if (file_state(active) != REGULAR) return false;
    FILE *file = fopen(active, "rb");
    if (!file) return false;
    struct stat info;
    bool ok = !fstat(fileno(file), &info) && info.st_size > 0 &&
        installed_artwork(file, (uint64_t)info.st_size, iza, pixels);
    fclose(file);
    return ok;
}

bool store_read_installed_icon(const Store *store, const App *app, uint32_t *pixels) {
    if (app->state != INSTALLED && app->state != UPDATE_AVAILABLE && app->state != EXTERNAL)
        return false;
    char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH], sidecar[STORE_PATH];
    module_paths(store, &app->package, directory, active, backup);
    if (!installed_path(directory,&app->package,active)) return false;
    if (app->state==EXTERNAL && named_nro(&app->package) && file_state(active)==ABSENT) {
        char name[STORE_PATH];
        if (!nro_target(&app->package,name) || !bundle_target(directory,name,active,false)) return false;
    }
    if (path(sidecar, "%s/.izcheese-icon.rgba", directory)) {
        FILE *file = control_read(sidecar);
        if (file) {
            bool ok = fread(pixels, 1, ICON_BYTES, file) == ICON_BYTES && fgetc(file) == EOF && !ferror(file);
            fclose(file);
            if (ok) return true;
        }
    }
#ifdef IZ_STORE_STANDALONE
    if (file_state(active) == ABSENT &&
        !path(active, "%s" INSTALL_DIR "/%s.nro", store->root, app->package.id)) return false;
#endif
    return read_program_icon(active, app->package.kind == PACKAGE_IZM, pixels);
}

static bool control_publish(const char *stage, const char *final, const char *directory) {
    char backup[STORE_PATH];
    if (!path(backup, "%s.bak", final) || file_state(backup) == OTHER || file_state(final) == OTHER)
        return false;
    bool existing = file_state(final) == REGULAR;
    if (existing && file_state(backup) == REGULAR && unlink(backup)) return false;
    if (existing && rename(final, backup)) return false;
    if (rename(stage, final)) {
        if (existing) rename(backup, final);
        return false;
    }
    if (!commit(directory)) return false;
    if (file_state(backup) == REGULAR) unlink(backup);
    return commit(directory);
}

void store_sync_icon_pixels(const Store *store, const App *app, const void *rgba) {
#ifdef IZ_STORE_STANDALONE
    // hbmenu reads the executable's embedded icon.
    (void)store;
    (void)app;
    (void)rgba;
#else
    if ((app->state != INSTALLED && app->state != UPDATE_AVAILABLE) || app->package.kind == PACKAGE_IZM) return;
    const unsigned char *pixels = rgba;
    char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH], to[STORE_PATH], stage[STORE_PATH];
    module_paths(store, &app->package, directory, active, backup);
    if (!path(to, "%s/.izcheese-icon.rgba", directory) ||
        !path(stage, "%s/.izcheese-icon.tmp", directory)) return;
    if (file_state(to) == REGULAR) {
        FILE *old = fopen(to, "rb");
        if (old) {
            unsigned char block[1024];
            bool same = true;
            for (size_t at = 0; at < ICON_BYTES && same; at += sizeof block)
                same = fread(block, 1, sizeof block, old) == sizeof block &&
                    !memcmp(block, pixels + at, sizeof block);
            same = same && fgetc(old) == EOF && !ferror(old);
            fclose(old);
            if (same) return;
        }
    }
    if (file_state(stage) == REGULAR && unlink(stage)) return;
    FILE *output = open_new(stage);
    if (!output) return;
    bool ok = fwrite(pixels, 1, ICON_BYTES, output) == ICON_BYTES && flush(output);
    if (fclose(output)) ok = false;
    if (!ok || !control_publish(stage, to, directory)) unlink(stage);
#endif
}

void store_sync_icon(const Store *store, const App *app, const char *artwork) {
    if (app->state != INSTALLED || app->package.kind == PACKAGE_IZM) return;
    char from[STORE_PATH];
    if (!path(from, "%s/icons/%s.rgba", artwork, app->package.id) || file_state(from) != REGULAR) return;
    FILE *input = fopen(from, "rb");
    if (!input) return;
    unsigned char *pixels = malloc(ICON_BYTES);
    bool ok = pixels && fread(pixels, 1, ICON_BYTES, input) == ICON_BYTES &&
        fgetc(input) == EOF && !ferror(input);
    fclose(input);
    if (ok) store_sync_icon_pixels(store, app, pixels);
    free(pixels);
}

bool store_catalog_address(const char *input, char output[RELEASE_URL_MAX]) {
    while (*input && (unsigned char)*input <= 32) ++input;
    size_t size = strlen(input);
    while (size && (unsigned char)input[size - 1] <= 32) --size;
    if (size >= RELEASE_URL_MAX) return false;
    char value[RELEASE_URL_MAX];
    memcpy(value, input, size); value[size] = 0;
    if (!size) { output[0] = 0; return true; }
    const char prefix[] = "https://github.com/";
    if (!strncmp(value, prefix, sizeof prefix - 1)) {
        char *owner = value + sizeof prefix - 1, *repo = strchr(owner, '/');
        if (!repo || repo == owner || !repo[1]) return false;
        char *rest = strchr(repo + 1, '/');
        size_t repository = rest ? (size_t)(rest - owner) : strlen(owner);
        const char *file = "main/catalog/catalog.tsv";
        if (rest && !strncmp(rest, "/blob/", 6)) file = rest + 6;
        else if (rest && rest[1]) return false;
        else {
            if (rest) *rest = '\0';
            if (!strcasecmp(owner, STORE_COMMUNITY_REPO)) {
                strcpy(output, STORE_COMMUNITY_CATALOG_URL);
                return true;
            }
        }
        if (snprintf(output, RELEASE_URL_MAX, "https://raw.githubusercontent.com/%.*s/%s",
                     (int)repository, owner, file) >= RELEASE_URL_MAX) return false;
    } else memcpy(output, value, size + 1);
    return catalog_url(output);
}

static const char settings_signature[] = "IZCATALOGS3";

unsigned store_enabled_online_catalogs(const StoreSettings *settings) {
    unsigned enabled = 0;
    for (unsigned i = 0; i < settings->count; ++i) enabled += settings->sources[i].enabled;
    return enabled;
}

unsigned store_community_catalog(const StoreSettings *settings) {
    for (unsigned i = 0; i < settings->count; ++i)
        if (settings->sources[i].community) return i;
    return settings->count;
}

static bool append_catalog(StoreSettings *settings, const char *input, bool enabled, bool community) {
    char url[RELEASE_URL_MAX];
    if (settings->count >= STORE_MAX_CATALOGS || !store_catalog_address(input, url) || !url[0]) return false;
    for (unsigned i = 0; i < settings->count; ++i)
        if (!strcmp(settings->sources[i].url, url) || (community && settings->sources[i].community)) return false;
    CatalogSource *source = &settings->sources[settings->count++];
    strcpy(source->url, url);
    source->enabled = enabled;
    source->community = community;
    return true;
}

static bool former_community_url(const char *url) {
    return !strcmp(url, STORE_COMMUNITY_CATALOG_DIR "catalog-new.tsv") ||
           !strcmp(url, STORE_COMMUNITY_CATALOG_DIR "catalog.tsv");
}

static bool read_catalog_settings(FILE *file, StoreSettings *settings, unsigned version) {
    char line[768];
    if (!fgets(line, sizeof line, file) || !trim_line(line)) return false;
    bool old_sd_mode = version < 3 && !strcmp(line, "sd");
    if (version < 3) {
        if (!old_sd_mode && strcmp(line, "online")) return false;
        settings->sd_enabled = old_sd_mode;
    } else {
        if (strcmp(line, "sd-on") && strcmp(line, "sd-off")) return false;
        settings->sd_enabled = !strcmp(line, "sd-on");
    }
    while (fgets(line, sizeof line, file)) {
        char *values[2];
        if (!trim_line(line) || !parts(line, values, 2) || !values[0][0] || values[0][1] ||
            values[0][0] < '0' || values[0][0] > (version == 1 ? '1' : '3')) return false;
        unsigned flags = (unsigned)(values[0][0] - '0');
        bool community = (flags & 2u) != 0;
        if (!append_catalog(settings, values[1], !old_sd_mode && (flags & 1u), community)) return false;
    }
    return feof(file) && !ferror(file);
}

static bool read_settings_file(const char *name, StoreSettings *settings, bool mode) {
    FILE *file = fopen(name, "rb");
    if (!file) return false;
    char line[768]; StoreSettings next = {0};
    bool ok = fgets(line, sizeof line, file) && (trim_line(line) || feof(file));
    if (ok && mode && !strcmp(line, settings_signature)) ok = read_catalog_settings(file, &next, 3);
    else if (ok && mode && !strcmp(line, "IZCATALOGS2")) ok = read_catalog_settings(file, &next, 2);
    else if (ok && mode && !strcmp(line, "IZCATALOGS1")) ok = read_catalog_settings(file, &next, 1);
    else if (ok) {
        char url[RELEASE_URL_MAX];
        ok = store_catalog_address(line, url);
        if (ok && url[0]) ok = append_catalog(&next, url, true, false);
        next.sd_enabled = next.count == 0;
        if (ok && mode && fgets(line, sizeof line, file)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!strcmp(line, "sd")) {
                next.sd_enabled = true;
                next.sources[0].enabled = false;
            } else if (!strcmp(line, "online")) next.sd_enabled = false;
        }
    }
    if (ok) *settings = next;
    fclose(file); return ok;
}

static void deduplicate_sources(StoreSettings *settings) {
    unsigned unique = 0;
    for (unsigned i = 0; i < settings->count; ++i) {
        CatalogSource *source = &settings->sources[i];
        unsigned slot = 0;
        while (slot < unique && strcmp(settings->sources[slot].url, source->url)) ++slot;
        if (slot == unique) {
            settings->sources[unique++] = *source;
        } else {
            settings->sources[slot].enabled |= source->enabled;
            settings->sources[slot].community |= source->community;
        }
    }
    settings->count = unique;
}

void store_settings_read(const char *root, StoreSettings *settings) {
    *settings = (StoreSettings){.sd_enabled = local_catalog_available(root)};
    char name[STORE_PATH];
    static const char files[][20] = {"settings.txt", "settings.txt.bak", "remote.tsv", "remote.tsv.bak"};
    bool saved = false;
    for (unsigned i = 0; i < sizeof files / sizeof *files && !saved; ++i)
        saved = path(name, "%s" STORE_DIR "/%s", root, files[i]) && read_settings_file(name, settings, i < 2);

    unsigned preset = store_community_catalog(settings);
    unsigned current = settings->count;
    for (unsigned i = 0; i < settings->count; ++i) {
        const char *url = settings->sources[i].url;
        if (!strcmp(url, STORE_COMMUNITY_CATALOG_URL)) current = i;
        if (preset == settings->count && former_community_url(url)) preset = i;
    }
    if (preset == settings->count) preset = current;
    if (preset == settings->count) {
        append_catalog(settings, STORE_COMMUNITY_CATALOG_URL, !saved, true);
    } else {
        CatalogSource *source = &settings->sources[preset];
        source->community = true;
        // Merge a manually added v4 entry, keeping the old address until the
        // new feed is verified. This also keeps both caches available offline.
        if (current < settings->count && former_community_url(source->url)) {
            memcpy(settings->sources[current].url, source->url, sizeof source->url);
            deduplicate_sources(settings);
        }
    }
}

static bool settings_folder(const char *root, const char *directory) {
    char parent[STORE_PATH];
    if (!path(parent, "%s/iz2s", root) || !folder(parent)) return false;
    return folder(directory);
}

bool store_settings_write(const char *root, const StoreSettings *settings, char out[STORE_MESSAGE]) {
    StoreSettings clean = {.sd_enabled = settings->sd_enabled};
    if (settings->count > STORE_MAX_CATALOGS) return message(out, "Too many catalog sources.");
    for (unsigned i = 0; i < settings->count; ++i)
        if (!append_catalog(&clean, settings->sources[i].url, settings->sources[i].enabled,
                            settings->sources[i].community))
            return message(out, "Use a valid, unique catalog URL.");
    char directory[STORE_PATH], stage[STORE_PATH], name[STORE_PATH];
    if (!path(directory, "%s" STORE_DIR, root) || !path(stage, "%s/.settings.tmp", directory) ||
        !path(name, "%s/settings.txt", directory) || !settings_folder(root, directory))
        return message(out, "Could not open the store settings folder on SD.");
    if (file_state(stage) == REGULAR && unlink(stage)) return message(out, "Could not clear temporary settings.");
    FILE *file = open_new(stage);
    if (!file) return message(out, "Could not open temporary settings on SD.");
    bool ok = fprintf(file, "%s\n%s\n", settings_signature, clean.sd_enabled ? "sd-on" : "sd-off") > 0;
    for (unsigned i = 0; ok && i < clean.count; ++i) {
        const CatalogSource *source = &clean.sources[i];
        unsigned flags = (unsigned)source->enabled + 2u * source->community;
        ok = fprintf(file, "%u\t%s\n", flags, source->url) > 0;
    }
    if (ok) ok = flush(file);
    if (fclose(file)) ok = false;
    if (ok && control_publish(stage, name, directory)) return true;
    unlink(stage);
    return message(out, "Could not save settings on SD.");
}

static bool read_remote(FILE *file, const char *url, Store *store, char *out) {
    char line[768];
    if (!fgets(line, sizeof line, file) || !trim_line(line) || strcmp(line, url))
        return message(out,"Catalog cache address mismatch.");
    return parse_list(file,&store->apps,&store->count,true,out);
}

static bool catalog_cache_path(char name[STORE_PATH], const char *root, const char *url, bool artwork) {
    Hash hash;
    if (!hash_open(&hash)) return false;
    bool ok = hash_write(&hash, url, strlen(url));
    char digest[65];
    if (!hash_hex(&hash, digest) || !ok) return false;
    return path(name, "%s" STORE_DIR "/%s-%s.%s", root,
                artwork ? "artwork" : "catalog", digest, artwork ? "bin" : "tsv");
}

static bool cached_list(Store *feed, const char *root, const char *url) {
    char names[2][STORE_PATH];
    if (!catalog_cache_path(names[0], root, url, false) ||
        !path(names[1], "%s" STORE_DIR "/remote.tsv", root)) return false;
    for (unsigned i = 0; i < 2; ++i) {
        FILE *file = control_read(names[i]);
        if (!file) continue;
        char ignored[STORE_MESSAGE];
        bool ok = read_remote(file, url, feed, ignored);
        fclose(file);
        if (ok) return true;
    }
    return false;
}

static bool catalog_sink(void *context, const void *bytes, size_t count) {
    return fwrite(bytes, 1, count, context) == count;
}

void store_invalidate_artwork(Store *store) {
    if (store->art_offsets) memset(store->art_offsets,0,store->art_capacity*sizeof *store->art_offsets);
}

void store_reuse_artwork(Store *clone, const Store *source) {
    if (source->art_capacity && clone->art_capacity>=source->art_capacity && clone!=source)
        memcpy(clone->art_offsets,source->art_offsets,source->art_capacity*sizeof *source->art_offsets);
}

void store_end_artwork_scan(ArtworkScan *scan) {
    if (!scan) return;
    free(scan->seen);
    free(scan->buckets);
    *scan=(ArtworkScan){0};
}

static bool read_indexed_icon(FILE *file, long start, uint32_t item, const char *wanted, uint32_t *pixels) {
    long pos=start+(long)(item-1)*(ICON_ID_BYTES+ICON_BYTES);
    char id[ICON_ID_BYTES];
    return !fseek(file,pos,SEEK_SET) && fread(id,1,sizeof id,file)==sizeof id &&
           !strncmp(id,wanted,sizeof id) && fread(pixels,1,ICON_BYTES,file)==ICON_BYTES;
}

/* IZART1 keeps its byte count; IZART2 uses a little-endian 32-bit count. */
static unsigned read_artwork(FILE *file, const Store *store, const char *url, unsigned catalog,
                             unsigned wanted, uint32_t *pixels, ArtworkScan *scan) {
    char line[768], magic[7];
    if (url && (!fgets(line, sizeof line, file) || !trim_line(line) || strcmp(line, url))) return 0;
    if (fread(magic, 1, sizeof magic, file) != sizeof magic) return 0;
    uint32_t count;
    if (!memcmp(magic, "IZART1\n", 7)) {
        int value = fgetc(file); if (value < 1) return 0; count = (unsigned)value;
    } else if (!memcmp(magic, "IZART2\n", 7)) {
        unsigned char bytes[4];
        if (fread(bytes, 1, 4, file) != 4) return 0;
        count = read_word(bytes); if (!count) return 0;
    } else return 0;
    struct stat info; long start = ftell(file);
    uint64_t bytes = (uint64_t)count * (ICON_ID_BYTES + ICON_BYTES);
    if (start < 0 || fstat(fileno(file), &info) || info.st_size < start ||
        (uint64_t)(info.st_size - start) != bytes) return 0;
    bool one_icon = wanted < store->count;
    ArtworkOffset *cache = one_icon && wanted < store->art_capacity ? store->art_offsets : NULL;
    if (cache && cache[wanted].count==count && cache[wanted].catalog==catalog) {
        uint32_t item=cache[wanted].item;
        if (!item) return 0;
        /* A same-sized pack may have been replaced or reordered on SD. */
        if (read_indexed_icon(file,start,item,store->apps[wanted].package.id,pixels)) return 1;
        if (fseek(file,start,SEEK_SET)) return 0;
    }

    /* Keep only slot numbers across frames, never an open SD file or a
     * pointer into a catalog snapshot. Publish offsets after full validation. */
    ArtworkScan local={0};
    ArtworkScan *work=scan ? scan : &local;
    if (work->slots!=store->count || work->catalog!=catalog || work->count!=count)
        store_end_artwork_scan(work);
    if (!work->cursor) {
        work->seen=store->count ? calloc(store->count,sizeof *work->seen) : NULL;
        if (store->count && !work->seen) return 0;
        IdIndex ids=id_index(store->count);
        if (ids.slots)
            for (unsigned i=store->count;i>0;--i) index_id(&ids,store->apps[i-1].package.id,i-1);
        work->buckets=ids.slots;
        work->slots=store->count;
        work->catalog=catalog;
        work->count=count;
    } else if (fseek(file,start+(long)work->cursor*(ICON_ID_BYTES+ICON_BYTES),SEEK_SET)) {
        store_end_artwork_scan(work);
        return 0;
    }
    IdIndex ids={work->buckets,work->slots};
    unsigned *seen=work->seen;
    unsigned found=0;
    bool ok=true;
    enum { ICON_SCAN_BATCH=24 };
    uint32_t end=scan && count-work->cursor>ICON_SCAN_BATCH ? work->cursor+ICON_SCAN_BATCH : count;
    for (uint32_t item=work->cursor;ok && item<end;++item) {
        char id[ICON_ID_BYTES];
        if (fread(id, 1, sizeof id, file) != sizeof id || !memchr(id, 0, sizeof id) || !identifier(id)) { ok = false; break; }
        unsigned slot=first_slot(&ids,id);
        while (slot < store->count && (strcmp(store->apps[slot].package.id, id) ||
               (catalog != UINT_MAX && store->apps[slot].catalog != catalog))) slot=next_slot(&ids,slot);
        if (slot < store->count) {
            if (seen[slot]) { ok=false; break; }
            seen[slot]=item+1;
            ++found;
        }
        if (!scan && pixels && wanted==slot && slot<store->count) {
            if (fread(pixels,1,ICON_BYTES,file)!=ICON_BYTES) ok=false;
        } else if (item+1<end && fseek(file,ICON_BYTES,SEEK_CUR)) ok=false;
    }
    if (ok && end<count) {
        work->cursor=end;
        return ICON_PENDING;
    }
    if (ok && cache) {
        for (unsigned i=0;i<store->art_capacity;++i)
            if (store->apps[i].catalog==catalog)
                cache[i]=(ArtworkOffset){count,seen[i],catalog};
    }
    if (one_icon) {
        found=seen[wanted]!=0;
        if (ok && scan && found)
            ok=read_indexed_icon(file,start,seen[wanted],store->apps[wanted].package.id,pixels);
    }
    store_end_artwork_scan(work);
    return ok ? found : 0;
}

static unsigned read_artwork_path(const char *name, const Store *store, const char *url,
                                  unsigned catalog, unsigned wanted, uint32_t *pixels, ArtworkScan *scan) {
    FILE *file = control_read(name);
    if (!file) return 0;
    unsigned count = read_artwork(file, store, url, catalog, wanted, pixels, scan);
    fclose(file);
    return count;
}

static unsigned cached_artwork(const Store *store, const char *root, const char *url,
                               unsigned catalog, unsigned wanted, uint32_t *pixels, ArtworkScan *scan) {
    char name[STORE_PATH];
    if (!catalog_cache_path(name, root, url, true)) return 0;
    unsigned count = read_artwork_path(name, store, url, catalog, wanted, pixels, scan);
    if (count || !path(name, "%s" STORE_DIR "/remote-artwork.bin", root)) return count;
    return read_artwork_path(name, store, url, catalog, wanted, pixels, scan);
}

static unsigned local_artwork(const Store *store, unsigned wanted, uint32_t *pixels, ArtworkScan *scan) {
    char name[STORE_PATH];
    if (!path(name, "%s%s/artwork.bin", store->root, local_catalog_dir(store->root))) return 0;
    return read_artwork_path(name, store, NULL, LOCAL_CATALOG, wanted, pixels, scan);
}

IconResult store_step_artwork_icon(const Store *store, unsigned slot, uint32_t *pixels, ArtworkScan *scan) {
    unsigned result=ICON_MISSING;
    if (slot<store->count && pixels) {
        unsigned origin=store->apps[slot].catalog;
        if (origin==LOCAL_CATALOG) result=local_artwork(store,slot,pixels,scan);
        else if (origin<store->catalog_count)
            result=cached_artwork(store,store->root,store->catalog_urls[origin],origin,slot,pixels,scan);
    }
    if (result!=ICON_PENDING) store_end_artwork_scan(scan);
    return (IconResult)result;
}

bool store_read_artwork_icon(const Store *store, unsigned slot, uint32_t *pixels) {
    return store_step_artwork_icon(store,slot,pixels,NULL)==ICON_READY;
}

unsigned store_read_artwork(const Store *store, uint32_t pixels[][STORE_ICON_SIZE * STORE_ICON_SIZE]) {
    unsigned count = 0;
    if (pixels) {
        for (unsigned i = 0; i < store->count; ++i) count += store_read_artwork_icon(store, i, pixels[i]);
    } else {
        for (unsigned i = 0; i < store->catalog_count; ++i)
            count += cached_artwork(store, store->root, store->catalog_urls[i], i, UINT_MAX, NULL, NULL);
        for (unsigned i = 0; i < store->count; ++i)
            if (store->apps[i].catalog == LOCAL_CATALOG) {
                count += local_artwork(store, UINT_MAX, NULL, NULL);
                break;
            }
    }
    return count;
}

static unsigned fetch_artwork(const Store *feed, const char *root, const char *source, const atomic_bool *cancel) {
    char url[RELEASE_URL_MAX], directory[STORE_PATH], stage[STORE_PATH], name[STORE_PATH];
    const char *end = strchr(source, '?');
    if (!end) end = source + strlen(source);
    const char *slash = end;
    while (slash > source && slash[-1] != '/') --slash;
    if (!feed->count ||
        snprintf(url, sizeof url, "%.*sartwork.bin", (int)(slash-source), source) >= (int)sizeof url ||
        !path(directory, "%s" STORE_DIR, root) ||
        !catalog_cache_path(name, root, source, true) ||
        !path(stage, "%s.tmp", name)) return 0;
    if (file_state(stage) == REGULAR && unlink(stage)) return 0;
    FILE *file = open_new(stage);
    if (!file) return 0;
    char error[DOWNLOAD_MESSAGE];
    bool ok = fprintf(file, "%s\n", source) > 0 &&
        catalog_download(url, ARTWORK_DOWNLOAD_LIMIT, catalog_sink, file, cancel, error) && flush(file);
    if (fclose(file)) ok = false;
    unsigned slots = 0;
    if (ok && (file = fopen(stage, "rb")) != NULL) {
        slots = read_artwork(file, feed, source, UINT_MAX, UINT_MAX, NULL, NULL);
        fclose(file);
    }
    if (!slots || !control_publish(stage, name, directory)) {
        unlink(stage);
        return 0;
    }
    return slots;
}

static bool read_catalog_response(FILE *file, Store *feed, const char *url,
                                  char redirect[RELEASE_URL_MAX], char out[STORE_MESSAGE]) {
    char line[768];
    if (!fgets(line, sizeof line, file) || !trim_line(line) || strcmp(line, url) ||
        catalog_line(file,line,1,false,out) != 1) return message(out, "Missing or unreadable catalog header.");
    const char prefix[] = "IZREDIRECT1\t";
    if (!strncmp(line, prefix, sizeof prefix - 1)) {
        if (fgetc(file) != EOF || ferror(file) ||
            !store_catalog_address(line + sizeof prefix - 1, redirect) ||
            !catalog_same_origin(url, redirect))
            return message(out, "Invalid catalog redirect. Use one URL on the same origin.");
        return true;
    }
    if (fseek(file,0,SEEK_SET)) return message(out,"Cannot reread the downloaded catalog.");
    return read_remote(file,url,feed,out);
}

static bool fetch_catalog_file(Store *feed, const char *root, const char *url,
                               char redirect[RELEASE_URL_MAX], const atomic_bool *cancel, char out[STORE_MESSAGE]) {
    char directory[STORE_PATH], stage[STORE_PATH], name[STORE_PATH];
    if (!path(directory, "%s" STORE_DIR, root) || !catalog_cache_path(name, root, url, false) ||
        !path(stage, "%s.tmp", name)) return message(out, "The SD path is too long.");
    if (!settings_folder(root, directory)) return message(out, "Could not open the catalog folder on SD.");
    if (file_state(stage) == REGULAR && unlink(stage)) return message(out, "Could not clear the temporary catalog.");
    FILE *file = open_new(stage);
    if (!file) return message(out, "Could not open a temporary catalog on SD.");
    bool ok = fprintf(file, "%s\n", url) > 0;
    if (ok) ok = catalog_download(url, CATALOG_DOWNLOAD_LIMIT, catalog_sink, file, cancel, out);
    else message(out, "Could not write the catalog on SD.");
    if (ok && !flush(file)) ok = message(out, "Could not save the catalog on SD.");
    if (fclose(file) && ok) ok = message(out, "Could not close the temporary catalog on SD.");
    if (ok) {
        file = fopen(stage, "rb");
        if (file) {
            ok = read_catalog_response(file, feed, url, redirect, out);
            fclose(file);
        } else ok = message(out, "Could not read the downloaded catalog.");
    }
    if (ok && !redirect[0] && !control_publish(stage, name, directory))
        ok = message(out, "Could not publish the catalog on SD.");
    if (!ok || redirect[0]) unlink(stage);
    if (!ok) store_clear(feed);
    return ok;
}

static bool fetch_catalog(Store *feed, const char *root, const char *url,
                          char resolved[RELEASE_URL_MAX], const atomic_bool *cancel, char out[STORE_MESSAGE]) {
    enum { MAX_REDIRECTS = 4 };
    char visited[MAX_REDIRECTS + 1][RELEASE_URL_MAX];
    strcpy(visited[0], url);
    for (unsigned i = 0; i <= MAX_REDIRECTS; ++i) {
        char next[RELEASE_URL_MAX] = {0};
        if (!fetch_catalog_file(feed, root, visited[i], next, cancel, out)) return false;
        if (!next[0]) {
            strcpy(resolved, visited[i]);
            return true;
        }
        for (unsigned j = 0; j <= i; ++j)
            if (!strcmp(visited[j], next)) return message(out, "Catalog redirect loop.");
        if (i == MAX_REDIRECTS) break;
        strcpy(visited[i + 1], next);
    }
    return message(out, "Too many catalog redirects.");
}

static bool prefer_variant(const Store *store, const Package *existing, const Package *candidate) {
    if (existing->kind==candidate->kind) {
        char old_repo[RELEASE_URL_MAX], new_repo[RELEASE_URL_MAX];
        store_repository(existing,old_repo);
        store_repository(candidate,new_repo);
        return !strcasecmp(old_repo,new_repo) &&
               compare_versions(existing->version,candidate->version)==UPDATE_AVAILABLE;
    }
    if (existing->kind == PACKAGE_ZIP_NRO && candidate->kind == PACKAGE_NRO) return true;
    if (existing->kind == PACKAGE_NRO && candidate->kind == PACKAGE_ZIP_NRO) return false;
    PackageKind old_kind = existing->kind == PACKAGE_ZIP_NRO ? PACKAGE_NRO : existing->kind;
    PackageKind new_kind = candidate->kind == PACKAGE_ZIP_NRO ? PACKAGE_NRO : candidate->kind;
#ifndef IZ_STORE_STANDALONE
    bool normal_pair = (old_kind == PACKAGE_IZM && new_kind == PACKAGE_NRO) ||
        (old_kind == PACKAGE_NRO && new_kind == PACKAGE_IZM);
    if (normal_pair && !is_store_entry(candidate)) {
        const Package *nro = new_kind == PACKAGE_NRO ? candidate : existing;
        char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH], iza[STORE_PATH];
        module_paths(store,nro,directory,active,backup);
        if (path(iza,"%s/launcher.iza",directory) && file_state(iza)==ABSENT &&
            installed_path(directory,nro,active) && file_state(active)==REGULAR)
            return new_kind == PACKAGE_NRO;
    }
#else
    (void)store;
#endif
    return !preferred_kind(old_kind) && preferred_kind(new_kind);
}

static bool add_alternative(Store *store, const App *candidate, unsigned origin) {
    size_t count=(size_t)store->alternative_count+1;
    if (count>UINT_MAX || count>SIZE_MAX/sizeof *store->alternatives) return false;
    App *next=realloc(store->alternatives,count*sizeof *next);
    if (!next) return false;
    store->alternatives=next;
    App *app=&next[store->alternative_count++];
    *app=*candidate;
    app->catalog=origin;
    return true;
}

static bool source_alternative(const Store *store, unsigned slot, unsigned other) {
    const App *app=&store->apps[slot], *candidate=&store->alternatives[other];
    if (app->package.kind!=candidate->package.kind || app->catalog==candidate->catalog ||
        strcmp(app->package.id,candidate->package.id)) return false;
    /* A source can contribute several versions. Y should visit it just once. */
    for (unsigned i=0;i<store->alternative_count;++i) {
        const App *sibling=&store->alternatives[i];
        if (i==other || sibling->catalog!=candidate->catalog ||
            sibling->package.kind!=candidate->package.kind || strcmp(sibling->package.id,candidate->package.id)) continue;
        InstallState order=compare_versions(candidate->package.version,sibling->package.version);
        if (order==UPDATE_AVAILABLE || (order==DIFFERENT_BUILD && i<other)) return false;
    }
    return true;
}

unsigned store_source_count(const Store *store, unsigned slot) {
    if (slot>=store->count || is_store_entry(&store->apps[slot].package)) return 0;
    unsigned count=1;
    for (unsigned i=0;i<store->alternative_count;++i)
        if (source_alternative(store,slot,i)) ++count;
    return count;
}

void store_source_label(const Store *store, unsigned slot, char *out, size_t capacity) {
    if (!capacity) return;
    out[0]=0;
    if (slot>=store->count) return;
    unsigned origin=store->apps[slot].catalog;
    if (store->apps[slot].receipt_only) snprintf(out,capacity,"Local installation");
    else if (origin>=store->catalog_count) snprintf(out,capacity,"SD card catalog");
    else {
        const char *url=store->catalog_urls[origin];
        static const char raw[]="https://raw.githubusercontent.com/";
        const char *name=strstr(url,"://");
        if (!strncmp(url,raw,sizeof raw-1)) name=url+sizeof raw-1;
        else name=name ? name+3 : url;
        snprintf(out,capacity,"%s",name);
    }
}

static void choose_source(Store *store, unsigned slot, unsigned other) {
    App *app=&store->apps[slot];
    App previous=*app;
    *app=store->alternatives[other];
    app->icon=(int)slot;
    app->pinned_source=true;
    previous.pinned_source=false;
    store->alternatives[other]=previous;
}

static bool same_catalog_source(const Store *a, unsigned left, const Store *b, unsigned right) {
    if (left==LOCAL_CATALOG || right==LOCAL_CATALOG) return left==right;
    return left<a->catalog_count && right<b->catalog_count &&
           !strcmp(a->catalog_urls[left],b->catalog_urls[right]);
}

void store_restore_sources(Store *store, const Store *previous) {
    for (unsigned i=0;i<previous->count;++i) {
        const App *old=&previous->apps[i];
        if (!old->pinned_source) continue;
        for (unsigned slot=0;slot<store->count;++slot) {
            App *app=&store->apps[slot];
            if (old->package.kind!=app->package.kind || strcmp(old->package.id,app->package.id)) continue;
            if (same_catalog_source(store,app->catalog,previous,old->catalog)) app->pinned_source=true;
            else for (unsigned other=0;other<store->alternative_count;++other) {
                if (source_alternative(store,slot,other) &&
                    same_catalog_source(store,store->alternatives[other].catalog,previous,old->catalog)) {
                    choose_source(store,slot,other);
                    break;
                }
            }
            break;
        }
    }
}

bool store_cycle_source(Store *store, unsigned slot) {
    if (store_source_count(store,slot)<2) return false;
    App *app=&store->apps[slot];
    unsigned next=UINT_MAX, first=UINT_MAX;
    for (unsigned i=0;i<store->alternative_count;++i) {
        if (!source_alternative(store,slot,i)) continue;
        unsigned origin=store->alternatives[i].catalog;
        if (first==UINT_MAX || origin<store->alternatives[first].catalog) first=i;
        if (origin>app->catalog && (next==UINT_MAX || origin<store->alternatives[next].catalog)) next=i;
    }
    if (next==UINT_MAX) next=first;
    choose_source(store,slot,next);
    refresh_app(store,NULL,app,true,NULL,NULL);
    return true;
}

static bool merge_catalog(Store *store, Store *feed, const char *url) {
    unsigned origin = url ? store->catalog_count : LOCAL_CATALOG;
    App *incoming = feed->apps;
    if (!store->count) {
        free(store->apps);
        store->apps = incoming;
        feed->apps = NULL;
    } else {
        if (feed->count > UINT_MAX - store->count ||
            (size_t)store->count + feed->count > SIZE_MAX / sizeof *store->apps) return false;
        App *apps = malloc(((size_t)store->count + feed->count) * sizeof *apps);
        if (!apps) return false;
        memcpy(apps, store->apps, (size_t)store->count * sizeof *apps);
        free(store->apps);
        store->apps = apps;
    }
    App *apps = store->apps;
    if (url) strcpy(store->catalog_urls[store->catalog_count++], url);
    IdIndex ids=id_index(store->count+feed->count);
    for (unsigned i=0;i<store->count;++i) index_id(&ids,apps[i].package.id,i);
    for (unsigned i = 0; i < feed->count; ++i) {
        const App *candidate = &incoming[i];
        unsigned slot=first_slot(&ids,candidate->package.id);
        while (slot < store->count && strcmp(apps[slot].package.id,candidate->package.id))
            slot=next_slot(&ids,slot);
        if (slot>=store->count) {
            slot=store->count++;
            index_id(&ids,candidate->package.id,slot);
        } else {
            bool replace=prefer_variant(store,&apps[slot].package,&candidate->package);
            bool retain=apps[slot].catalog!=origin || same_version_kind(apps[slot].package.kind,candidate->package.kind);
            if (retain && !is_store_entry(&candidate->package) &&
                !add_alternative(store,replace ? &apps[slot] : candidate,replace ? apps[slot].catalog : origin)) {
                free(ids.slots);
                return false;
            }
            if (!replace) continue;
        }
        apps[slot] = *candidate;
        apps[slot].catalog = origin;
        apps[slot].icon = (int)slot;
    }
    free(ids.slots);
    return true;
}

static bool collect_catalogs(Store *store, StoreSettings *settings, bool download,
                             CatalogRefreshMode mode, const atomic_bool *cancel, char out[STORE_MESSAGE]) {
    bool defer=(mode & CATALOG_DEFER_ARTWORK)!=0;
    mode &= ~CATALOG_DEFER_ARTWORK;
    store->pending_artwork=0;
    store->replace_artwork=mode==CATALOG_REFRESH;
    free(store->art_offsets); store->art_offsets=NULL; store->art_capacity=0;
    free(store->apps); store->apps = NULL;
    free(store->alternatives); store->alternatives=NULL; store->alternative_count=0;
    store->count = store->catalog_count = 0;
    store->local_catalog_available = local_catalog_available(store->root);
    unsigned online = store_enabled_online_catalogs(settings), enabled = online;
    unsigned loaded = 0, fetched = 0, failed = 0, thumbnails = 0;
    bool moved = false;
    StoreSettings updated = *settings;
    char error[STORE_MESSAGE] = {0};
    for (unsigned i = 0; i < settings->count; ++i) {
        if (cancel && atomic_load(cancel)) return message(out,"Catalog refresh cancelled.");
        const CatalogSource *source = &settings->sources[i];
        if (!source->enabled) continue;
        bool upgrade = source->community && former_community_url(source->url);
        const char *url = upgrade ? STORE_COMMUNITY_CATALOG_URL : source->url;
        Store feed = {0};
        bool available = mode == CATALOG_CACHED && !(download && upgrade) && cached_list(&feed, store->root, url);
        unsigned images = 0;
        if (download && !available) {
            char failure[STORE_MESSAGE] = {0};
            char *resolved = updated.sources[i].url;
            available = fetch_catalog(&feed, store->root, url, resolved, cancel, failure);
            if (available) {
                ++fetched;
                moved |= strcmp(source->url, resolved) != 0;
                url = resolved;
                if (defer) store->pending_artwork|=1u<<store->catalog_count;
                else {
                    if (mode != CATALOG_REFRESH)
                        images = cached_artwork(&feed, store->root, url, UINT_MAX, UINT_MAX, NULL, NULL);
                    if (!images) images = fetch_artwork(&feed, store->root, url, cancel);
                }
            } else {
                ++failed;
                if (!error[0]) snprintf(error,sizeof error,"Catalog %u. %.135s",i+1,failure);
                available = cached_list(&feed, store->root, url);
            }
        } else if (download && defer) {
            store->pending_artwork|=1u<<store->catalog_count;
        } else if (download) {
            images = cached_artwork(&feed, store->root, url, UINT_MAX, UINT_MAX, NULL, NULL);
            if (!images) images = fetch_artwork(&feed, store->root, url, cancel);
        }
        if (upgrade && !available) {
            url = source->url;
            available = cached_list(&feed, store->root, url);
        }
        bool merged = !available || merge_catalog(store, &feed, url);
        store_clear(&feed);
        if (!merged) return message(out, "Not enough memory to combine catalogs.");
        loaded += available;
        thumbnails += images;
    }
    if (settings->sd_enabled) {
        Store feed = {0};
        char path_to_catalog[STORE_PATH], failure[STORE_MESSAGE] = {0};
        bool ok = path(path_to_catalog, "%s%s/catalog.tsv", store->root, local_catalog_dir(store->root)) &&
            load_local_list(&feed, path_to_catalog, failure);
        if (ok && feed.count) {
            ok = merge_catalog(store, &feed, NULL);
            if (ok) { ++loaded; ++enabled; }
            else snprintf(failure, sizeof failure, "Not enough memory to combine catalogs.");
        }
        store_clear(&feed);
        if (!ok) {
            ++enabled; ++failed;
            if (!error[0]) snprintf(error, sizeof error, "SD catalog. %.143s", failure[0] ? failure : "Read failed.");
        }
    }
    if (cancel && atomic_load(cancel)) return message(out,"Catalog refresh cancelled.");
    if (store->count) {
        store->art_offsets=calloc(store->count,sizeof *store->art_offsets);
        if (store->art_offsets) store->art_capacity=store->count;
    }
    out[0] = '\0';
    if (!download) {
        if (failed && !loaded) return message(out,error);
        return true;
    }
    if (moved) {
        deduplicate_sources(&updated);
        if (!store_settings_write(store->root, &updated, out)) return false;
        *settings = updated;
    }
    if (!online) {
        if (failed) return message(out, error);
        if (settings->sd_enabled) {
            if (!loaded) snprintf(out, STORE_MESSAGE, "Copy catalog.tsv to the Cheese catalog folder on SD.");
            else if (mode == CATALOG_REFRESH) snprintf(out, STORE_MESSAGE, "SD catalog reloaded. %u apps.", store->count);
        }
        return true;
    }
    if (mode == CATALOG_CACHED && !fetched && !failed) return true;
    if (failed && !loaded) return message(out, error[0] ? error : "Could not download catalogs.");
    if (failed && enabled > 1)
        snprintf(out, STORE_MESSAGE, "Available caches were kept. %.130s",error);
    else if (enabled > 1)
        snprintf(out, STORE_MESSAGE, "%u apps from %u/%u catalogs.%s",store->count,loaded,enabled,
                 moved ? " Catalog address updated." : "");
    else if (failed)
        snprintf(out, STORE_MESSAGE, "Update failed, showing cached catalog. %.119s", error);
    else if (moved)
        snprintf(out, STORE_MESSAGE, "Catalog address updated. %u apps loaded.", store->count);
    else if (defer)
        snprintf(out, STORE_MESSAGE, "Catalog updated. %u online entries.",store->count);
    else if (thumbnails)
        snprintf(out, STORE_MESSAGE, "Catalog updated: %u online entries, %u thumbnail%s.",
                 store->count, thumbnails, thumbnails == 1 ? "" : "s");
    else
        snprintf(out, STORE_MESSAGE, "Catalog updated: %u online entries. No new thumbnails received.", store->count);
    return !failed || (mode == CATALOG_CACHED && loaded);
}

bool store_fetch_list(Store *store, StoreSettings *settings, char out[STORE_MESSAGE]) {
    if (!settings->sd_enabled && !store_enabled_online_catalogs(settings))
        return message(out, "Open Catalogs to enable a source.");
    return collect_catalogs(store, settings, true, CATALOG_REFRESH, NULL, out);
}

bool store_finish_artwork(Store *store, const atomic_bool *cancel) {
    bool changed=false;
    for (unsigned i=0;i<store->catalog_count && !(cancel && atomic_load(cancel));++i) {
        if (!(store->pending_artwork & (1u<<i))) continue;
        const char *url=store->catalog_urls[i];
        if (store->replace_artwork || !cached_artwork(store,store->root,url,i,UINT_MAX,NULL,NULL)) {
            if (cancel && atomic_load(cancel)) break;
            if (fetch_artwork(store,store->root,url,cancel)) changed=true;
            else if (cancel && atomic_load(cancel)) break;
        }
        store->pending_artwork &= ~(1u<<i);
    }
    return changed;
}

bool store_refresh_catalog(Store *store, const char *root, StoreSettings *settings,
                           CatalogRefreshMode mode, const atomic_bool *cancel, char out[STORE_MESSAGE]) {
    return load_catalog(store, root, settings, true, mode, cancel, out);
}

static bool stage_file(const char *source, const char *stage, const PackageFile *file,
                       Progress progress, uint64_t done, uint64_t total) {
    FILE *output = open_new(stage);
    if (!output) return false;
    char digest[65];
    bool ok = transfer(source, output, file->bytes, digest, progress, done, total) &&
              !strcmp(file->digest, digest) && flush(output);
    if (fclose(output) != 0) ok = false;
    if (!ok) unlink(stage);
    return ok;
}

typedef struct {
    FILE *output;
    Hash hash;
    Progress progress;
    uint64_t remaining, done, total;
    bool write_failed, hash_failed;
} DownloadStage;

static bool stage_write(void *context, const void *bytes, size_t count) {
    DownloadStage *transfer = context;
    if (cancelled(transfer->progress) || count > transfer->remaining) return false;
    if (transfer->output && fwrite(bytes, 1, count, transfer->output) != count) {
        transfer->write_failed = true;
        return false;
    }
    if (!hash_write(&transfer->hash, bytes, count)) {
        transfer->hash_failed = true;
        return false;
    }
    transfer->remaining -= count;
    transfer->done += count;
    if (transfer->progress.report)
        transfer->progress.report(transfer->progress.context, transfer->done, transfer->total);
    return true;
}

static bool stage_url(const char *url, const PackageFile *file, const char *stage, Progress progress,
                      uint64_t done, uint64_t total, char out[STORE_MESSAGE]) {
    FILE *output = open_new(stage);
    if (!output) return message(out, "Could not open a temporary file on SD.");
    DownloadStage transfer = {.output = output, .progress = progress, .done = done, .total = total,
                              .remaining = file->bytes};
    char digest[65];
    bool ok = false;
    if (!hash_open(&transfer.hash)) {
        message(out, "Could not initialize SHA-256 verification.");
    } else {
        out[0] = 0;
        ok = github_download(url, file->bytes, stage_write, &transfer, progress.cancel, out);
        bool hash_ok = hash_hex(&transfer.hash, digest);
        if (transfer.write_failed) ok = message(out, "Could not write the download to SD. Check free space.");
        else if (transfer.hash_failed || !hash_ok) ok = message(out, "Could not verify the download.");
        else if (ok && transfer.remaining) ok = message(out, "The download ended before the complete file arrived.");
        else if (ok && strcmp(digest, file->digest)) ok = message(out, "The download failed its SHA-256 check.");
        else if (!ok && !out[0]) message(out, "Could not download the release file.");
    }
    if (ok && !flush(output)) ok = message(out, "Could not save the download to SD.");
    if (fclose(output) && ok) ok = message(out, "Could not finish writing the download to SD.");
    if (cancelled(progress)) ok = message(out, "Download cancelled.");
    if (!ok) unlink(stage);
    return ok;
}

static bool stage_github(const Package *package, unsigned index, const char *stage, Progress progress,
                         uint64_t done, uint64_t total, char out[STORE_MESSAGE]) {
    const PackageFile *file = &package->files[index];
    char asset_url[RELEASE_URL_MAX];
    const char *url = package->release_url;
    if (index) {
        const char *name = strrchr(url, '/') + 1;
        int length = snprintf(asset_url, sizeof asset_url, "%.*s%s", (int)(name - url), url, file->name);
        if (length < 0 || (size_t)length >= sizeof asset_url)
            return message(out, "The GitHub resource URL is too long.");
        url = asset_url;
    }
    return stage_url(url,file,stage,progress,done,total,out);
}

static bool receipt_rows(FILE *file, const Package *package) {
    bool ok = fprintf(file, "%s\napp\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", signature, package->id,
        kind_field(package->kind), package->version, package->title,
        package->author, package->category, package->description) > 0;
    for (unsigned i = 0; ok && i < package->count; ++i) {
        const PackageFile *entry = &package->files[i];
        ok = fprintf(file, "file\t%llu\t%s\t%s\t%u\n", (unsigned long long)entry->bytes,
            entry->digest, entry->name, (package->owned >> i) & 1u) > 0;
    }
    if (ok && package->kind == PACKAGE_ZIP_NRO)
        ok = fprintf(file,"zip\t%llu\t%s\t%s\n",(unsigned long long)package->zip_bytes,
                     package->zip_digest,package->zip_member) > 0;
    if (ok && package->sd_layout) {
        const char *member=zip_sd_member(package->zip_member);
        if (!member) return false;
        int prefix=(int)(member-package->zip_member);
        ok = prefix ? fprintf(file,"layout\tsd\t%.*s\n",prefix-1,package->zip_member)>0
                    : fprintf(file,"layout\tsd\t.\n")>0;
    }
    return ok;
}

static bool write_receipt(const char *directory, const Package *package, const char *executable) {
    char final[STORE_PATH], stage[STORE_PATH];
    path(final, "%s/.izstore-%s.tsv", directory, package->files[0].digest);
    if (file_state(final) != ABSENT) {
        App recorded;
        if (!read_receipt(directory, package, executable, &recorded) || recorded.package.count != package->count)
            return false;
        for (unsigned i = 0; i < package->count; ++i) {
            const PackageFile *old = &recorded.package.files[i], *file = &package->files[i];
            if (strcmp(old->name, file->name) || strcmp(old->digest, file->digest) || old->bytes != file->bytes) return false;
        }
        return true;
    }
    path(stage, "%s/.izstore-receipt.tmp", directory);
    if (file_state(stage) == REGULAR && unlink(stage)) return false;
    FILE *file = open_new(stage);
    if (!file) return false;
    bool ok = receipt_rows(file,package);
    ok = ok && flush(file);
    if (fclose(file) != 0) ok = false;
    if (ok) ok = rename(stage, final) == 0 && commit(directory);
    if (!ok) unlink(stage);
    return ok;
}

static bool owns(const Package *package, const char *name) {
    for (unsigned i = 1; i < package->count; ++i)
        if ((package->owned & (UINT32_C(1) << i)) && !strcmp(package->files[i].name, name)) return true;
    return false;
}

static bool uses(const Package *package, const char *name) {
    if (package)
        for (unsigned i = 1; i < package->count; ++i)
            if (!strcmp(package->files[i].name, name)) return true;
    return false;
}

static void cleanup_old(const char *directory, const Package *previous, const Package *next) {
    char location[STORE_PATH];
    for (unsigned i = 1; i < previous->count; ++i) {
        if (!(previous->owned & (UINT32_C(1) << i)) || uses(next, previous->files[i].name)) continue;
        path(location, "%s/%s", directory, previous->files[i].name);
        if (matches(location, &previous->files[i], NULL)) unlink(location);
    }
    if (!next || strcmp(previous->files[0].digest, next->files[0].digest)) {
        path(location, "%s/.izstore-%s.tsv", directory, previous->files[0].digest);
        if (file_state(location) == REGULAR) unlink(location);
    }
}

/* A pending swap holds the last working executable until the replacement
 * has been committed. Only then rotate the older rollback copy. */
static bool finish_self_swap(const char *directory, const char *active, const char *swap,
                             const char *previous, char *out) {
    if (file_state(swap) == ABSENT) return true;
    if (file_state(swap) != REGULAR) return message(out,"Invalid Cheese recovery file on SD.");
    if (file_state(active) == ABSENT) {
        if (rename(swap,active) || !commit(directory))
            return message(out,"Restore the Cheese recovery file to the standard path on SD.");
        return true;
    }
    if (file_state(active) != REGULAR || !commit(directory) ||
        (file_state(previous) == REGULAR && unlink(previous)) ||
        rename(swap,previous) || !commit(directory))
        return message(out,"Could not rotate the Cheese backup. The recovery file is still on SD. Check SD write access.");
    return true;
}

static bool replace_self(const char *directory, const char *active, const char *stage,
                         const char *swap, const char *previous, char *out) {
    if (rename(active,swap)) {
        int error = errno;
        unlink(stage);
        snprintf(out,STORE_MESSAGE,"Cannot rename the running Cheese file (SD error %d). Close Cheese and replace it manually.",error);
        return false;
    }
    if (rename(stage,active)) {
        if (rename(swap,active) || !commit(directory))
            return message(out,"Could not restore Cheese. Rename the recovery file to the original executable on SD.");
        unlink(stage);
        return message(out,"Could not activate the update. Restored the previous Cheese build.");
    }
    return finish_self_swap(directory,active,swap,previous,out);
}

#ifdef IZ_STORE_STANDALONE
static bool update_store_nro(const Store *store, const Package *package, Progress progress,
                             char out[STORE_MESSAGE]) {
    if (!self_update_available(store, package)) return message(out, "Open the official release to update IZ2S Cheese.");
    char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH], stage[STORE_PATH], swap[STORE_PATH];
    module_paths(store, package, directory, active, backup);
    if (!path(swap,"%s/.store-swap.nro",directory) ||
        !path(stage, "%s/.store-update.tmp", directory) ||
        !path(backup, "%s/.store-previous.nro.bak", directory))
        return message(out, "IZ2S Cheese path is too long.");
    if (!finish_self_swap(directory,active,swap,backup,out)) return false;
    if (file_state(active) != REGULAR || file_state(backup) == OTHER || file_state(stage) == OTHER)
        return message(out, "Could not update IZ2S Cheese at its standard SD path.");
    if (matches(active, &package->files[0], progress.cancel))
        return message(out, "This update is already saved. Reopen IZ2S Cheese.");
    if (file_state(stage) == REGULAR && unlink(stage))
        return message(out, "Could not clear an interrupted update.");
    if (!stage_github(package, 0, stage, progress, 0, package->files[0].bytes, out)) return false;
    if (cancelled(progress) || !valid_image(stage, package)) {
        unlink(stage);
        return message(out, cancelled(progress) ? "Download cancelled." : "The Cheese update is incompatible.");
    }
    if (!replace_self(directory,active,stage,swap,backup,out)) return false;
    snprintf(out, STORE_MESSAGE, "Updated to %s. Reopen IZ2S Cheese.", package->version);
    return true;
}
#endif

#include "zip-install.inc"
#include "inventory.inc"

#ifndef IZ_STORE_STANDALONE
static void sync_installed_nro_icon(const Store *store, const Package *package, const char *active) {
    if (package->kind == PACKAGE_IZM) return;
    uint32_t *pixels = malloc(ICON_BYTES);
    if (pixels && read_program_icon(active, false, pixels)) {
        App installed = {.package = *package, .state = INSTALLED};
        store_sync_icon_pixels(store, &installed, pixels);
    }
    free(pixels);
}
#endif

static bool install_package(const Store *store, const App *app, bool confirmed_version,
                            Progress progress, char out[STORE_MESSAGE]) {
    if (app->receipt_only) return message(out,"Enable the original catalog to repair this application.");
    Package package = app->package;
    if (is_store_entry(&package)) {
#ifdef IZ_STORE_STANDALONE
        return update_store_nro(store, &package, progress, out);
#else
        if (!self_update_available(store, &package))
            return message(out, "No compatible official Cheese update in this catalog.");
#endif
    }
#ifdef IZ_STORE_STANDALONE
    if (package.kind == PACKAGE_IZM) return message(out, "IZA apps require IZ2S.");
#endif
    char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH], stage[STORE_PATH], base[STORE_PATH];
    module_paths(store, &package, directory, active, backup);
    path(base, "%s" INSTALL_DIR, store->root);
    if (!folder(base) || !bundle_recover(directory) || !folder(directory) ||
        !installed_path(directory,&package,active))
        return message(out,"Cannot access the app folder or recover its installed executable. Check the SD card.");
#ifdef IZ_STORE_STANDALONE
    if (file_state(active) == ABSENT && file_state(backup) == ABSENT && flat_install(store, &package) != ABSENT)
        return message(out, "A separate copy already exists in /switch.");
#endif
#ifndef IZ_STORE_STANDALONE
    if (conflict(directory, &package)) return message(out, "The application folder has conflicting files.");
#endif
    bool self = is_store_entry(&package);
    char previous[STORE_PATH];
    if (self) {
        if (!path(previous,"%s/.store-previous.iza.bak",directory) || file_state(previous)==OTHER)
            return message(out,"Check the Cheese backup path on SD.");
        if (!finish_self_swap(directory,active,backup,previous,out)) return false;
        if (file_state(active)!=REGULAR) return message(out,"Install Cheese at the standard SD path first.");
    } else if (!recover(directory, active, backup, &package))
        return message(out, "The application folder has conflicting files.");
    bool exists = file_state(active) != ABSENT;
    App old = {0};
    if (!self && exists && !read_receipt(directory,&package,active,&old))
        return message(out, "This copy is managed outside this store.");
    if (!self && !exists && !saved_installation(store,NULL,directory,&package,active,NULL,&old))
        memset(&old,0,sizeof old);
    if (confirmed_version && strcmp(app->installed_version,old.package.version))
        return message(out,"The installed version changed. Open Versions again to confirm the new target.");
    InstallState change = old.package.count && !self ? compare_builds(&old.package,&package) : NOT_INSTALLED;
    if (change == NEWER_INSTALLED && !confirmed_version) return message(out, "A newer version is already installed.");

    /* Publish even a plain NRO together with its receipt. This also handles
     * two versions sharing the same executable and receipt filename. */
    if (!self && (package.kind==PACKAGE_NRO || package.kind==PACKAGE_ZIP_NRO ||
        old.package.kind==PACKAGE_ZIP_NRO || named_nro(&old.package))) {
        if (!bundle_apply(store,&package,&old.package,directory,active,progress,false,out)) return false;
        if (!inventory_record(store,&package))
            snprintf(out,STORE_MESSAGE,"Installed %s. Could not save the local app list. Refresh after checking SD space.",package.version);
#ifndef IZ_STORE_STANDALONE
        module_paths(store,&package,directory,active,backup);
        if (installed_path(directory,&package,active)) sync_installed_nro_icon(store,&package,active);
#endif
        return true;
    }

    uint64_t total = 0;
    for (unsigned i = 0; i < package.count; ++i) total += package.files[i].bytes;
    path(stage, "%s/.izstore-launcher.tmp", directory);
    if (file_state(stage) == REGULAR && unlink(stage))
        return message(out, "Could not clear an interrupted transfer.");
    char payload[STORE_PATH], source[STORE_PATH], target[STORE_PATH], copy[STORE_PATH];
    path(payload, "%s" STORE_DIR "/payloads/%s/%s", store->root, package.id, package.files[0].digest);
    path(source, "%s/%s", payload, package.files[0].name);
    if (package.release_url[0]) {
        if (!stage_github(&package, 0, stage, progress, 0, total, out)) return false;
    } else if (!stage_file(source, stage, &package.files[0], progress, 0, total))
        return message(out, "The local package is missing, damaged, or SD is full.");
    if (cancelled(progress)) { unlink(stage); return message(out, "Download cancelled."); }
    if (!valid_image(stage, &package)) {
        unlink(stage);
        return message(out, "The executable is incompatible with this catalog entry.");
    }
    package.owned = 1;
    path(copy, "%s/.izstore-resource.tmp", directory);
    if (file_state(copy) == REGULAR && unlink(copy)) {
        unlink(stage);
        return message(out, "Could not clear an interrupted resource transfer.");
    }
    uint64_t done = package.files[0].bytes;
    uint32_t added = 0;
    const char *failure = NULL;
    for (unsigned i = 1; i < package.count; ++i) {
        const PackageFile *file = &package.files[i];
        path(target, "%s/%s", directory, file->name);
        if (file_state(target) != ABSENT) {
            if (!matches(target, file, progress.cancel)) { failure = "An installed resource failed its checksum."; break; }
            if (owns(&old.package, file->name)) package.owned |= UINT32_C(1) << i;
        } else {
            if (package.release_url[0]) {
                if (!stage_github(&package, i, copy, progress, done, total, out)) {
                    failure = out;
                    break;
                }
            } else {
                path(source, "%s/%s", payload, file->name);
                if (!stage_file(source, copy, file, progress, done, total)) {
                    failure = "A local resource is missing, damaged, or SD is full.";
                    break;
                }
            }
            if (rename(copy, target)) { failure = "Could not publish the verified resource."; break; }
            added |= UINT32_C(1) << i;
            package.owned |= UINT32_C(1) << i;
            if (!commit(directory)) { failure = "Could not confirm the resource on SD."; break; }
        }
        done += file->bytes;
    }
    if (cancelled(progress)) failure = "Download cancelled.";
    if (!failure && !write_receipt(directory, &package, stage)) failure = "Could not record the verified package.";
    if (failure) {
        for (unsigned i = 1; i < package.count; ++i) {
            if (!(added & (UINT32_C(1) << i))) continue;
            path(target, "%s/%s", directory, package.files[i].name);
            if (matches(target, &package.files[i], NULL)) unlink(target);
        }
        if (file_state(copy) == REGULAR) unlink(copy);
        unlink(stage);
        commit(directory);
        return failure == out ? false : message(out, failure);
    }
    if (self) {
        if (!replace_self(directory,active,stage,backup,previous,out)) return false;
        snprintf(out,STORE_MESSAGE,"Updated to %s. Reopen IZ2S Cheese.",package.version);
        return true;
    }
    if (exists && (rename(active, backup) || !commit(directory))) {
        recover(directory,active,backup,&package);
        return message(out, "Could not keep the previous version.");
    }
    if (rename(stage, active)) {
        if (exists) recover(directory,active,backup,&package);
        return message(out, "Could not activate the package.");
    }
    if (!commit(directory)) return message(out, "The SD card did not confirm the installation.");
    if (old.package.count && (!exists || unlink(backup)==0)) cleanup_old(directory,&old.package,&package);
    if (!inventory_record(store,&package) || !commit(directory)) {
        snprintf(out,STORE_MESSAGE,"Installed %s. Check SD space and refresh the local app list.",package.version);
        return true;
    }
#ifndef IZ_STORE_STANDALONE
    sync_installed_nro_icon(store,&package,active);
#endif
    const char *action = "Installed";
    if (change == UPDATE_AVAILABLE) action = "Updated to";
    else if (change == NEWER_INSTALLED) action = "Rolled back to";
    else if (change == INSTALLED) action = "Restored";
    snprintf(out, STORE_MESSAGE, "%s %s", action, package.version);
    return true;
}

bool store_install(const Store *store, const App *app, Progress progress, char out[STORE_MESSAGE]) {
    return install_package(store,app,false,progress,out);
}

bool store_install_release(const Store *store, const App *app, const Package *selection,
                           Progress progress, char out[STORE_MESSAGE]) {
    if (is_store_entry(&app->package) || app->receipt_only || app->state==EXTERNAL || app->state==UNAVAILABLE)
        return message(out,"This installation cannot be managed from Versions.");
    App target = *app;
    bool fallback=false;
    if (selection) {
        if (strcmp(selection->id,app->package.id) || !same_version_kind(selection->kind,app->package.kind))
            return message(out,"The selected release belongs to another app.");
        target.package = *selection;
    } else if (app->state==NOT_INSTALLED || app->state==UPDATE_AVAILABLE) {
        fallback=!latest_package(&target.package,progress.cancel);
    }
    if (cancelled(progress)) return message(out,"Download cancelled.");
    bool ok=install_package(store,&target,selection!=NULL,progress,out);
    if (ok && fallback) {
        size_t length=strlen(out);
        snprintf(out+length,STORE_MESSAGE-length,"%s Used catalog version. No compatible GitHub release verified.",
                 length && out[length-1]=='.' ? "" : ".");
    }
    return ok;
}

bool store_remove(const Store *store, const App *app, char out[STORE_MESSAGE]) {
    if (is_store_entry(&app->package)) return message(out, "Exit IZ2S Cheese before removing it.");
#ifdef IZ_STORE_STANDALONE
    if (app->package.kind == PACKAGE_IZM) return message(out, "IZA apps require IZ2S.");
#endif
    char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH];
    module_paths(store, &app->package, directory, active, backup);
    App receipt;
    if (!bundle_recover(directory) || !installed_path(directory,&app->package,active) ||
        !recover(directory, active, backup, &app->package) ||
        !(file_state(active)==ABSENT ? saved_installation(store,NULL,directory,&app->package,active,NULL,&receipt) :
                                       read_receipt(directory,&app->package,active,&receipt)))
        return message(out, "This copy is managed outside this store.");
    bool bundled = receipt.package.kind == PACKAGE_ZIP_NRO || named_nro(&receipt.package);
    if (bundled) {
        if (!bundle_apply(store,&receipt.package,&receipt.package,directory,active,(Progress){0},true,out)) return false;
    } else if ((file_state(active)!=ABSENT && unlink(active)) || !commit(directory))
        return message(out, "Could not remove the application.");
#ifndef IZ_STORE_STANDALONE
    if (app->package.kind != PACKAGE_IZM) {
        static const char icons[][24] = {".izcheese-icon.rgba", ".izcheese-icon.rgba.bak"};
        for (size_t i = 0; i < sizeof icons / sizeof *icons; ++i) {
            char icon[STORE_PATH];
            if (path(icon, "%s/%s", directory, icons[i]) && file_state(icon) == REGULAR)
                unlink(icon);
        }
    }
#endif
    if (!bundled) cleanup_old(directory, &receipt.package, NULL);
    inventory_forget(store,&receipt.package);
    if (!commit(directory)) return message(out, "The SD card did not confirm cleanup.");
    snprintf(out, STORE_MESSAGE, "Removed. Saved data is still on SD.");
    return true;
}
