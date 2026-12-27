#ifndef IZ_HOMEBREW_STORE_H
#define IZ_HOMEBREW_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "download.h"


#define STORE_MAX_FILES 17
#define STORE_PATH 512
#define STORE_MESSAGE 160
#define STORE_ICON_SIZE 96
#define STORE_DIR "/iz2s/iz2s-cheese"
#define MODULE_DIR "/iz2s/modules"
#define STORE_MAX_CATALOGS 8
#define STORE_COMMUNITY_REPO "dadadush/switch2-homebrew-catalog"
#define STORE_COMMUNITY_CATALOG_DIR "https://raw.githubusercontent.com/" STORE_COMMUNITY_REPO "/main/catalog/"
#define STORE_COMMUNITY_CATALOG_URL STORE_COMMUNITY_CATALOG_DIR "catalog-v4.tsv"
#ifdef IZ_STORE_STANDALONE
#define STORE_CATALOG_DIR "/switch/iz2s-cheese/catalog"
#else
#define STORE_CATALOG_DIR MODULE_DIR "/iz2s-cheese/catalog"
#endif


typedef enum { PACKAGE_IZM, PACKAGE_NRO, PACKAGE_IZM_NRO, PACKAGE_ZIP_NRO } PackageKind;
typedef enum { NOT_INSTALLED, INSTALLED, UPDATE_AVAILABLE, EXTERNAL, UNAVAILABLE, SELF_ENTRY,
               NEWER_INSTALLED, DIFFERENT_BUILD, REPAIR_AVAILABLE } InstallState;

typedef struct {
    char name[80];
    char digest[65];
    uint64_t bytes;
} PackageFile;

typedef struct {
    char id[48], title[64], author[60], version[24], category[24];
    char description[480];
    char release_url[RELEASE_URL_MAX];
    char repository[RELEASE_URL_MAX];
    uint64_t zip_bytes;
    char zip_digest[65], zip_member[256];
    bool sd_layout;
    PackageKind kind;
    unsigned count;
    uint32_t owned;
    PackageFile files[STORE_MAX_FILES];
} Package;

typedef struct {
    Package package;
    InstallState state;
    bool legacy_zip_path, receipt_only, pinned_source;
    char installed_version[24];
    int icon;
    unsigned catalog;
} App;

typedef struct {
    Package package;
    bool preview, catalog;
} AppVersion;

typedef struct {
    AppVersion *items;
    unsigned count, capacity, next_page;
    char notice[STORE_MESSAGE];
} VersionList;

typedef struct {
    char root[STORE_PATH];
    unsigned count;
    App *apps;
    App *alternatives;
    unsigned alternative_count;
    unsigned catalog_count;
    char catalog_urls[STORE_MAX_CATALOGS][RELEASE_URL_MAX];
    /* Thumbnail offsets belong to the reader of this catalog snapshot. */
    struct ArtworkOffset *art_offsets;
    unsigned art_capacity;
    unsigned pending_artwork;
    bool replace_artwork;
    App update;
    bool update_checked, local_catalog_available;
} Store;

typedef struct { char url[RELEASE_URL_MAX]; bool enabled, community; } CatalogSource;
typedef struct {
    bool sd_enabled;
    unsigned count;
    CatalogSource sources[STORE_MAX_CATALOGS];
} StoreSettings;
typedef enum { CATALOG_CACHED, CATALOG_CHECK, CATALOG_REFRESH, CATALOG_DEFER_ARTWORK=4 } CatalogRefreshMode;

typedef void (*StoreProgress)(void *, uint64_t done, uint64_t total);
typedef struct { StoreProgress report; void *context; const atomic_bool *cancel; } Progress;

void store_clear(Store *store);
bool store_clone(Store *target, const Store *source);
void store_inventory(Store *store, bool verify, const atomic_bool *cancel);
void store_remember_legacy(const Store *store, const atomic_bool *cancel);
unsigned store_source_count(const Store *store, unsigned slot);
void store_source_label(const Store *store, unsigned slot, char *out, size_t capacity);
bool store_cycle_source(Store *store, unsigned slot);
void store_restore_sources(Store *store, const Store *previous);
bool store_load(Store *store, const char *root, char message[STORE_MESSAGE]);
bool store_refresh_catalog(Store *store, const char *root, StoreSettings *settings,
                           CatalogRefreshMode mode, const atomic_bool *cancel, char message[STORE_MESSAGE]);
void store_settings_read(const char *root, StoreSettings *settings);
bool store_catalog_address(const char *input, char output[RELEASE_URL_MAX]);
unsigned store_enabled_online_catalogs(const StoreSettings *settings);
unsigned store_community_catalog(const StoreSettings *settings);
bool store_settings_write(const char *root, const StoreSettings *settings, char message[STORE_MESSAGE]);
bool store_fetch_list(Store *store, StoreSettings *settings, char message[STORE_MESSAGE]);
bool store_finish_artwork(Store *store, const atomic_bool *cancel);
void store_invalidate_artwork(Store *store);
void store_reuse_artwork(Store *clone, const Store *source);
bool store_read_artwork_icon(const Store *store, unsigned slot, uint32_t *pixels);
/* The frame loop can yield while indexing large, unordered thumbnail packs. */
typedef struct {
    unsigned *seen, *buckets;
    unsigned slots, catalog, count, cursor;
} ArtworkScan;
typedef enum { ICON_MISSING, ICON_READY, ICON_PENDING } IconResult;
void store_end_artwork_scan(ArtworkScan *scan);
IconResult store_step_artwork_icon(const Store *store, unsigned slot, uint32_t *pixels, ArtworkScan *scan);
unsigned store_read_artwork(const Store *store,
                            uint32_t pixels[][STORE_ICON_SIZE * STORE_ICON_SIZE]);
#ifdef IZ_STORE_STANDALONE
void store_set_running_nro(const char *path, const char *version);
#else
void store_set_running_iza(const char *version);
#endif
const App *store_self_entry(const Store *store);
bool store_can_check_automatically(const Store *store);
bool store_show_update(Store *store, const App *update);
bool store_check_update(Store *store, const atomic_bool *cancel, char message[STORE_MESSAGE]);
void store_refresh(const Store *store, App *app);
bool store_has_versions(const Store *store, const App *app);
void store_versions_clear(VersionList *list);
bool store_versions(const Store *store, const App *app, VersionList *list, unsigned page,
                    const atomic_bool *cancel, char message[STORE_MESSAGE]);
bool store_is_rollback(const char *installed, const char *target);
bool store_install_release(const Store *store, const App *app, const Package *selection,
                           Progress progress, char message[STORE_MESSAGE]);
void store_sync_icon(const Store *store, const App *app, const char *artwork);
void store_sync_icon_pixels(const Store *store, const App *app, const void *rgba);
bool store_read_installed_icon(const Store *store, const App *app, uint32_t *pixels);
bool store_install(const Store *store, const App *app, Progress progress, char message[STORE_MESSAGE]);
bool store_remove(const Store *store, const App *app, char message[STORE_MESSAGE]);
bool store_custom_destination(const Package *p, char out[STORE_PATH]);
const char *store_extension(PackageKind kind);
void store_repository(const Package *package, char url[RELEASE_URL_MAX]);

#endif
