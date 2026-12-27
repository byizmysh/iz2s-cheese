#ifndef IZ_STORE_UI_H
#define IZ_STORE_UI_H

#include "store.h"

#define LAYOUT_WIDTH 1280
#define LAYOUT_HEIGHT 720
#define SCREEN_WIDTH 1920
#define SCREEN_HEIGHT 1080
#define ART_SIZE STORE_ICON_SIZE
#define ART_CACHE_SIZE 16
#define STORE_PAGE_SIZE 5
#define BRAND_SIZE 56
#define BRAND_PIXELS 84
#define FONT_CELL_WIDTH 60
#define FONT_CELL_HEIGHT 63
#define FONT_GLYPHS 95
#define FONT_COUNT 4
#define SEARCH_BYTES 96
#define INSTALL_QUEUE_CAPACITY 16

typedef struct {
    uint8_t advance[FONT_GLYPHS];
    uint8_t mask[FONT_GLYPHS][FONT_CELL_HEIGHT][FONT_CELL_WIDTH];
} Face;

typedef struct {
    Face fonts[FONT_COUNT];
    uint32_t brand[BRAND_PIXELS * BRAND_PIXELS];
    bool brand_loaded;
    uint32_t icons[ART_CACHE_SIZE][ART_SIZE * ART_SIZE];
    bool loaded[ART_CACHE_SIZE], used[ART_CACHE_SIZE];
    unsigned indices[ART_CACHE_SIZE];
} Artwork;

typedef enum { CATALOG, DETAILS, CONFIRM_REMOVE, SETTINGS, CONFIRM_COMPATIBILITY, CATALOG_SETTINGS,
               SETTINGS_RESULT, REPOSITORY, ABOUT, CONFIRM_REMOVE_CATALOG, DOWNLOADS, VERSIONS, CONFIRM_VERSION } Screen;
typedef enum {
    NO_JOB, REFRESH, INSTALL, LOAD_VERSIONS, INSTALL_VERSION, UPDATE_STORE, REMOVE, EXIT, FETCH_LIST, CHECK_NETWORK,
    STARTUP_CHECK, CANCEL_DOWNLOAD, LOAD_CATALOG, OPEN_CATALOGS, CHECK_STORE_UPDATE,
    CACHED_START, BACKGROUND_CATALOGS, VERIFY_INSTALLS, CYCLE_SOURCE, REMOVE_QUEUED_DOWNLOAD,
    AUTO_UPDATE_CHECK, ONLY_CATALOG, APPLY_CATALOGS, ADD_CATALOG, EDIT_CATALOG, TOGGLE_CATALOG, REMOVE_CATALOG, ENABLE_COMMUNITY, EDIT_SEARCH
} Command;
enum {
    SETTINGS_CATALOGS, SETTINGS_DOWNLOAD, SETTINGS_NETWORK, SETTINGS_CHEESE_UPDATE,
    SETTINGS_ABOUT, SETTINGS_COUNT
};
typedef enum {
    BTN_UP = 1u, BTN_DOWN = 2u, BTN_LEFT = 4u, BTN_RIGHT = 8u,
    BTN_A = 16u, BTN_B = 32u, BTN_X = 64u, BTN_Y = 128u,
    BTN_L = 256u, BTN_R = 512u, BTN_PLUS = 1024u, BTN_MINUS = 2048u,
    BTN_ZL = 4096u, BTN_ZR = 8192u, BTN_STICK_R = 16384u
} Button;

typedef enum {
    DOWNLOAD_WAITING, DOWNLOAD_RUNNING, DOWNLOAD_INSTALLED, DOWNLOAD_FAILED, DOWNLOAD_CANCELLED
} DownloadState;

typedef struct {
    char id[48], title[64], version[24], installed_version[24];
    char digest[65], zip_digest[65], url[RELEASE_URL_MAX];
    PackageKind kind;
    Package selection;
    bool latest;
    DownloadState state;
    char message[STORE_MESSAGE];
} Download;

typedef struct {
    Download jobs[INSTALL_QUEUE_CAPACITY];
    unsigned count;
} InstallQueue;

typedef enum { QUEUE_ADDED, QUEUE_DUPLICATE, QUEUE_FULL } EnqueueResult;

EnqueueResult install_queue_add(InstallQueue *queue, const App *app, const Package *selection);
bool install_queue_contains(const InstallQueue *queue, const char *id);
int install_queue_active(const InstallQueue *queue);
unsigned install_queue_waiting(const InstallQueue *queue);
int install_queue_take(InstallQueue *queue, const Store *store, unsigned *slot);
void install_queue_finish(Download *job, DownloadState state, const char *message);

typedef struct {
    unsigned icon;
    char name[sizeof ((Package *)0)->category];
} Category;

typedef struct {
    Screen screen;
    Screen catalogs_back, downloads_back;
    InstallQueue downloads;
    unsigned download_row;
    VersionList versions;
    unsigned version_row;
    bool versions_waiting, versions_loading;
    unsigned filter, cursor, count;
    unsigned settings_row;
    unsigned catalog_row;
    unsigned *visible;
    size_t visible_capacity;
    Category *categories; /* shares the visible allocation */
    unsigned category_count;
    bool busy, failure, compact, inside_iz2s, cancellable, minimized;
    bool update_result, installing_zip, local_zip;
    bool update_from_details, catalogs_dirty, refresh_queued, confirm_exit;
    unsigned search_origin_filter, search_origin_cursor;
    char search_origin_id[sizeof ((Package *)0)->id];
    char search[SEARCH_BYTES];
    char download_title[64];
    unsigned percent;
    char message[STORE_MESSAGE];
    char result_title[64];
    char network[STORE_MESSAGE], addresses[STORE_MESSAGE];
    char github[STORE_MESSAGE];
    StoreSettings settings, saved_settings;
} View;

int artwork_slot(const Artwork *art, unsigned index);
bool artwork_open(Artwork *art, const char *folder);
bool artwork_read_icon(const char *folder, const App *app, uint32_t *pixels);
void artwork_update(Artwork *art, const char *folder, const Store *store);
void view_filter(View *view, const Store *store);
bool view_focus_app(View *view, const Store *store, const char *id);
void view_search(View *view, const Store *store, const char *query);
void view_open_downloads(View *view);
Command view_input(View *view, const Store *store, unsigned buttons);
Command view_touch(View *view, const Store *store, int x, int y);
#ifdef IZ_STORE_MODULE
// RGB24 fits the 1080p frame after the artwork in the launcher's 8 MiB buffer.
typedef struct { uint8_t r, g, b; } UiPixel;
_Static_assert(sizeof(UiPixel) == 3, "The IZA shader reads packed RGB24");
#else
typedef uint32_t UiPixel;
#endif
void view_draw(UiPixel *pixels, unsigned stride, const Artwork *art, const Store *store, const View *view);

#endif
