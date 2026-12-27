#include "ui.h"
#include <switch.h>
#include <arpa/inet.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#ifdef IZ_STORE_MODULE
#include "iza/native-state.h"
#include "zip-reader.h"
#endif

#define SD_ROOT "sdmc:"
#define CHECK_REQUEST SD_ROOT STORE_DIR "/network-check.request"
#define CHECK_REPORT SD_ROOT STORE_DIR "/network-check.txt"

typedef struct {
#ifdef IZ_STORE_MODULE
    StoreNativeState *native_state;
#endif
    const Store *current;
    Store *result;
    const App *app;
    VersionList *versions;
    Package selection;
    Command command;
    atomic_bool done, cancel, new_artwork;
    atomic_uint percent;
    bool ok, result_ready;
    char message[STORE_MESSAGE];
    char network[STORE_MESSAGE], addresses[STORE_MESSAGE], github[STORE_MESSAGE];
    StoreSettings settings;
} Task;

#ifdef IZ_STORE_MODULE
_Static_assert(offsetof(Task, native_state) == STORE_TASK_STATE_OFFSET, "Worker state offset");
#endif

static void network_status(Task *task) {
    task->addresses[0] = '\0';
    Result rc = nifmInitialize(NifmServiceType_User);
    if (R_FAILED(rc)) {
        snprintf(task->network, sizeof task->network, "Switch network status unavailable (0x%08x).", rc);
        return;
    }
    NifmInternetConnectionType type;
    NifmInternetConnectionStatus state;
    u32 strength, ip, mask, gateway, dns, secondary_dns;
    rc = nifmGetInternetConnectionStatus(&type, &strength, &state);
    if (R_FAILED(rc)) snprintf(task->network, sizeof task->network, "No active Switch connection (0x%08x).", rc);
    else if (type == NifmInternetConnectionType_WiFi)
        snprintf(task->network, sizeof task->network, "Wi-Fi, signal %u/3 | Switch internet %s", strength,
            state == NifmInternetConnectionStatus_Connected ? "connected" : "pending");
    else
        snprintf(task->network, sizeof task->network, "%s | Switch internet %s",
            type == NifmInternetConnectionType_Ethernet ? "Ethernet" : "System network",
            state == NifmInternetConnectionStatus_Connected ? "connected" : "pending");
    if (R_SUCCEEDED(nifmGetCurrentIpConfigInfo(&ip, &mask, &gateway, &dns, &secondary_dns))) {
        char ip_text[16], gateway_text[16], dns_text[16];
        if (inet_ntop(AF_INET, &ip, ip_text, sizeof ip_text) &&
            inet_ntop(AF_INET, &gateway, gateway_text, sizeof gateway_text) &&
            inet_ntop(AF_INET, &dns, dns_text, sizeof dns_text))
            snprintf(task->addresses, sizeof task->addresses, "IP %s   Gateway %s   DNS %s",
                ip_text, gateway_text, dns_text);
    }
    nifmExit();
}

static bool check_github(Task *task) {
    const char *url = NULL;
    for (unsigned i = 0; i < task->current->count; ++i) {
        const char *release = task->current->apps[i].package.release_url;
        if (*release) { url = release; break; }
    }
    bool ok = github_probe(url, task->github);
    if (ok) snprintf(task->github, sizeof task->github, "%s", url ?
        "GitHub and its release CDN responded over verified HTTPS." : "GitHub responded over verified HTTPS.");
    return ok;
}

static void write_report(const Task *task, const char *catalog) {
    FILE *file = fopen(CHECK_REPORT, "w");
    if (!file) return;
    bool ok = fprintf(file, "IZ2S Cheese network check\nNetwork: %s\n%s\nGitHub: %s\nEnabled online catalogs: %u\nCatalog: %s\n",
        task->network, task->addresses, task->github, store_enabled_online_catalogs(&task->settings), catalog) > 0;
    if (fclose(file)) ok = false;
    if (ok && R_SUCCEEDED(fsdevCommitDevice("sdmc")) && task->command == STARTUP_CHECK) {
        unlink(CHECK_REQUEST);
        fsdevCommitDevice("sdmc");
    }
}

static void progress(void *context, uint64_t done, uint64_t total) {
    Task *task = context;
    task->result_ready = false;
    if (total) atomic_store(&task->percent, (unsigned)(done * 99 / total));
}

#ifndef IZ_STORE_MODULE
static
#endif
void iz_store_run_task(void *context) {
    Task *task = context;
    task->result_ready = false;
    if (task->command == CACHED_START) {
        task->ok=store_load(task->result,SD_ROOT,task->message);
        task->result_ready=true;
    } else if (task->command == VERIFY_INSTALLS) {
        task->ok=store_clone(task->result,task->current);
        if (!task->ok) { atomic_store(&task->done,true); return; }
        if (!task->network[0]) network_status(task);
        if (store_finish_artwork(task->result,&task->cancel)) atomic_store(&task->new_artwork,true);
        store_inventory(task->result,true,&task->cancel);
        task->result_ready=!atomic_load(&task->cancel);
    } else if (task->command == REFRESH || task->command == LOAD_CATALOG ||
               task->command == OPEN_CATALOGS || task->command == BACKGROUND_CATALOGS) {
        CatalogRefreshMode mode = CATALOG_CACHED;
        if (task->command == REFRESH) mode = CATALOG_REFRESH;
        if (task->command == OPEN_CATALOGS || task->command==BACKGROUND_CATALOGS) mode = CATALOG_CHECK;
        if (task->command==BACKGROUND_CATALOGS && task->current->count)
            store_remember_legacy(task->current,&task->cancel);
        task->ok = store_refresh_catalog(task->result, SD_ROOT, &task->settings,
                                         mode | CATALOG_DEFER_ARTWORK, &task->cancel, task->message);
        /* A failed refresh without usable cache must not blank a working list.
         * Applying new settings may legitimately disable every source. */
        task->result_ready = task->ok || task->result->count || task->command==LOAD_CATALOG ||
                             !task->current->count;
        store_restore_sources(task->result,task->current);
        store_inventory(task->result,false,&task->cancel);
        if (task->current->update_checked && !store_show_update(task->result,&task->current->update)) {
            task->ok = false;
            snprintf(task->message,sizeof task->message,"Not enough memory to display the update.");
        }
        network_status(task);
    } else if (task->command == FETCH_LIST || task->command == STARTUP_CHECK || task->command == CHECK_NETWORK) {
        network_status(task);
        if (task->command == CHECK_NETWORK || task->command == STARTUP_CHECK) {
            bool online = check_github(task);
            if (task->command == CHECK_NETWORK) {
                task->ok = online;
                snprintf(task->message, sizeof task->message, "%s", task->github);
                write_report(task, "Catalog was not requested.");
            }
        }
        if (task->command == FETCH_LIST || task->command == STARTUP_CHECK) {
            store_clear(task->result);
            snprintf(task->result->root, sizeof task->result->root, "%s", SD_ROOT);
            task->ok = store_refresh_catalog(task->result,SD_ROOT,&task->settings,CATALOG_REFRESH | CATALOG_DEFER_ARTWORK,
                                             &task->cancel,task->message);
            task->result_ready = task->ok || task->result->count;
            store_restore_sources(task->result,task->current);
            store_inventory(task->result,false,&task->cancel);
            if (task->current->update_checked) store_show_update(task->result,&task->current->update);
            if (task->command == STARTUP_CHECK) write_report(task, task->message);
        }
    } else if (task->command == LOAD_VERSIONS) {
        unsigned page=task->versions->next_page ? task->versions->next_page : 1;
        task->ok=store_versions(task->current,task->app,task->versions,page,&task->cancel,task->message);
    } else if (task->command == CYCLE_SOURCE) {
        unsigned index=(unsigned)(task->app-task->current->apps);
        task->ok=store_clone(task->result,task->current) && store_cycle_source(task->result,index);
        task->result_ready=task->ok;
        if (!task->ok) snprintf(task->message,sizeof task->message,"Could not switch catalog source.");
    } else if (task->command == AUTO_UPDATE_CHECK) {
        store_clear(task->result);
        strcpy(task->result->root,task->current->root);
        task->ok = store_check_update(task->result,&task->cancel,task->message);
    } else if (task->command == CHECK_STORE_UPDATE) {
        task->ok = store_clone(task->result, task->current);
        if (task->ok) task->ok = store_check_update(task->result, &task->cancel, task->message);
        else snprintf(task->message, sizeof task->message, "Not enough memory to check updates.");
        task->result_ready = task->ok;
        network_status(task);
    } else {
        /* Reserve the refreshed list before committing any changes to SD. */
        store_clear(task->result);
        if (!store_clone(task->result,task->current)) {
            task->ok=false;
            snprintf(task->message,sizeof task->message,"Not enough memory for the app list. No changes made.");
            atomic_store(&task->done,true);
            return;
        }
        Progress transfer={.report=progress, .context=task, .cancel=&task->cancel};
        if (task->command == INSTALL)
            task->ok = store_install_release(task->current,task->app,task->selection.count ? &task->selection : NULL,
                                             transfer,task->message);
        else if (task->command == UPDATE_STORE)
            task->ok = store_install(task->current,task->app,transfer,task->message);
        else task->ok = store_remove(task->current, task->app, task->message);
        task->result_ready = true;
        if (task->command == UPDATE_STORE && task->current->update_checked) {
            store_refresh(task->result, &task->result->update);
            if (task->ok) task->result->update.state = SELF_ENTRY;
            store_show_update(task->result,&task->result->update);
        } else {
            unsigned index = (unsigned)(task->app - task->current->apps);
            store_refresh(task->result, &task->result->apps[index]);
        }
    }
    atomic_store(&task->done, true);
}

static bool start_task_for_app(Task *task, Thread *thread, View *view, const Store *store,
                               Store *next, Command command, const App *app) {
    if (view->busy) return false;
    view->minimized = false;
    task->current = store;
    task->result = next;
    task->command = command;
    task->message[0] = 0;
    task->settings = view->settings;
    task->app = app;
    task->versions = &view->versions;
    task->selection.count=0;
    if (command==INSTALL) {
        /* Queue rows can move while the worker is running. */
        int row=install_queue_active(&view->downloads);
        if (row>=0) task->selection=view->downloads.jobs[row].selection;
    }
    atomic_store(&task->done, false);
    atomic_store(&task->cancel, false);
    const Package *install=command==INSTALL ? (task->selection.count ? &task->selection : &app->package) : NULL;
    view->installing_zip = install && install->kind==PACKAGE_ZIP_NRO;
    view->local_zip = view->installing_zip && !install->release_url[0];
    view->cancellable = command==INSTALL ||
                        (command==UPDATE_STORE && task->app && task->app->package.release_url[0]);
    snprintf(view->download_title, sizeof view->download_title, "%s", view->cancellable ? task->app->package.title : "");
    atomic_store(&task->percent, 0);
#ifdef IZ_STORE_MODULE
    Result result = threadCreate(thread, iz_store_worker, task, NULL, 0x40000, 0x32, -2);
#else
    Result result = threadCreate(thread, iz_store_run_task, task, NULL, 0x40000, 0x32, -2);
#endif
    if (R_SUCCEEDED(result)) {
        result = threadStart(thread);
        if (R_FAILED(result)) threadClose(thread);
    }
    if (command == AUTO_UPDATE_CHECK || command==BACKGROUND_CATALOGS || command==VERIFY_INSTALLS)
        return R_SUCCEEDED(result);
    view->busy = R_SUCCEEDED(result);
    view->versions_loading = view->busy && command==LOAD_VERSIONS;
    view->failure = R_FAILED(result);
    view->percent = 0;
    if (view->failure) snprintf(view->message, sizeof view->message, "Could not start SD operation (0x%08x).", result);
    else snprintf(view->message, sizeof view->message, "%s",
        command == REFRESH && store_enabled_online_catalogs(&view->settings) ? "Updating catalogs and thumbnails..." :
        command == OPEN_CATALOGS && store_enabled_online_catalogs(&view->settings) ? "Checking catalogs for updates..." :
        command == REFRESH || command == LOAD_CATALOG || command == OPEN_CATALOGS ? "Loading catalog..." :
        command == LOAD_VERSIONS ? "Checking available versions..." :
        command == REMOVE ? "Removing the application..." :
        command == FETCH_LIST ? "Fetching catalogs and thumbnails..." :
        command == CHECK_STORE_UPDATE ? "Checking official Cheese release..." :
        command == CHECK_NETWORK || command == STARTUP_CHECK ? "Checking the network..." :
        task->app && task->app->package.release_url[0] ? "Downloading" :
        "Copying and verifying files...");
    return view->busy;
}

static bool start_task(Task *task, Thread *thread, View *view, const Store *store,
                       Store *next, Command command) {
    const App *app=command==UPDATE_STORE ? store_self_entry(store) :
                   view->count ? &store->apps[view->visible[view->cursor]] : NULL;
    return start_task_for_app(task,thread,view,store,next,command,app);
}

static unsigned buttons(u64 keys) {
    const u64 platform[] = {
        HidNpadButton_AnyUp, HidNpadButton_AnyDown, HidNpadButton_AnyLeft, HidNpadButton_AnyRight,
        HidNpadButton_A, HidNpadButton_B, HidNpadButton_X, HidNpadButton_Y,
        HidNpadButton_L, HidNpadButton_R, HidNpadButton_Plus, HidNpadButton_Minus,
        HidNpadButton_ZL, HidNpadButton_ZR, HidNpadButton_StickR,
    };
    unsigned result = 0;
    for (unsigned i = 0; i < sizeof platform / sizeof platform[0]; ++i)
        if (keys & platform[i]) result |= 1u << i;
    return result;
}

static bool apply_catalog_settings(View *view, const StoreSettings *settings) {
    view->failure = !store_settings_write(SD_ROOT, settings, view->message);
    if (view->failure) return false;
    view->settings = *settings;
    return true;
}

static bool catalog_error(View *view, const char *text) {
    view->failure = true;
    snprintf(view->message, sizeof view->message, "%s", text);
    return false;
}

static bool read_keyboard(View *view, const char *guide, const char *initial,
                          unsigned max, char *input, size_t capacity) {
    SwkbdConfig keyboard;
    Result rc = swkbdCreate(&keyboard, 0);
    if (R_FAILED(rc)) {
        view->failure = true;
        snprintf(view->message, sizeof view->message, "Could not open the keyboard (0x%08x).", rc);
        return false;
    }
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetType(&keyboard, SwkbdType_QWERTY);
    swkbdConfigSetGuideText(&keyboard, guide);
    swkbdConfigSetStringLenMax(&keyboard, max);
    swkbdConfigSetInitialText(&keyboard, initial);
    rc = swkbdShow(&keyboard, input, capacity);
    swkbdClose(&keyboard);
    return R_SUCCEEDED(rc);
}

static bool change_catalog_url(View *view, StoreSettings *settings, unsigned *row) {
    unsigned index = *row;
    bool adding = index == settings->count;
    if (adding && settings->count == STORE_MAX_CATALOGS)
        return catalog_error(view, "Remove a saved catalog before adding another.");
    char input[RELEASE_URL_MAX], url[RELEASE_URL_MAX];
    if (!read_keyboard(view, "Catalog URL: raw GitHub or local HTTP",
                       adding ? "" : settings->sources[index].url, 500, input, sizeof input)) return false;
    if (!store_catalog_address(input, url) || !url[0])
        return catalog_error(view, "Use a GitHub catalog address or a local HTTP catalog URL.");
    for (unsigned i = 0; i < settings->count; ++i) {
        CatalogSource *saved = &settings->sources[i];
        if (i != index && (!strcmp(saved->url, url) ||
            (saved->community && !strcmp(url, STORE_COMMUNITY_CATALOG_URL)))) {
            if (adding) {
                saved->enabled = true;
                *row = i;
                return true;
            }
            return catalog_error(view, "This catalog is already saved.");
        }
    }
    strcpy(settings->sources[index].url, url);
    if (adding) {
        settings->sources[index].enabled = true;
        ++settings->count;
    }
    return true;
}

static bool configure_catalog(View *view, Command command) {
    StoreSettings settings = view->settings;
    unsigned row = view->catalog_row;
    if (command == APPLY_CATALOGS) {
        if (!apply_catalog_settings(view,&settings)) return false;
        view->catalogs_dirty = false;
        view->screen = view->catalogs_back;
        return true;
    }
    if (command == ONLY_CATALOG) {
        for (unsigned i = 0; i < settings.count; ++i)
            settings.sources[i].enabled = i == row;
        settings.sd_enabled = row == settings.count;
    } else if (command == ADD_CATALOG) {
        row = settings.count;
        if (!change_catalog_url(view, &settings, &row)) return false;
    } else if (command == ENABLE_COMMUNITY) {
        row = store_community_catalog(&settings);
        if (row == settings.count) return false;
        settings.sources[row].enabled = true;
    } else if (command == TOGGLE_CATALOG && row == settings.count) {
        settings.sd_enabled = !settings.sd_enabled;
    } else {
        if (row >= settings.count) return false;
        CatalogSource *source = &settings.sources[row];
        if (command == TOGGLE_CATALOG) {
            source->enabled = !source->enabled;
        } else if (command == EDIT_CATALOG) {
            if (!change_catalog_url(view, &settings, &row)) return false;
        } else {
            --settings.count;
            for (unsigned i = row; i < settings.count; ++i) settings.sources[i] = settings.sources[i + 1];
            if (row && row == settings.count) --row;
        }
    }
    if (command == ENABLE_COMMUNITY) return apply_catalog_settings(view,&settings);
    view->settings = settings;
    view->catalog_row = row;
    view->catalogs_dirty = true;
    view->message[0] = 0;
    return false;
}

typedef struct Session {
    View view;
    Task task;
    Thread thread;
    Store catalogs[2];
    Artwork artwork;
    ArtworkScan art_scan;
    unsigned active;
    bool touched, check_on_start, dirty;
    bool checking_catalog, checking_release, show_release;
    bool startup_catalog_due, startup_release_due, verify_due;
    Command pending;
    const unsigned char *art_records;
    unsigned art_count;
    unsigned cache_next;
    uint64_t held;
} Session;

static void enqueue_install(Session *session, const Store *store, const Package *selection) {
    View *view=&session->view;
    if (!view->count) return;
    InstallQueue *queue=&view->downloads;
    bool first=install_queue_waiting(queue)==0 && install_queue_active(queue)<0;
    const App *app=&store->apps[view->visible[view->cursor]];
    EnqueueResult result=install_queue_add(queue,app,selection);
    if (result==QUEUE_ADDED) {
        if (first) view_open_downloads(view);
        if (session->checking_catalog || session->checking_release)
            atomic_store(&session->task.cancel,true);
    } else if (result==QUEUE_FULL) {
        view_open_downloads(view);
    }
    session->dirty=true;
}

static void start_queued_install(Session *session, const Store *store) {
    View *view=&session->view;
    InstallQueue *queue=&view->downloads;
    if (view->busy || session->checking_catalog || session->checking_release ||
        !install_queue_waiting(queue)) return;
    session->dirty=true;
    unsigned slot;
    int row;
    while ((row=install_queue_take(queue,store,&slot))>=0) {
        if (start_task_for_app(&session->task,&session->thread,view,store,
                              &session->catalogs[session->active ^ 1u],INSTALL,&store->apps[slot])) {
            view->minimized=true;
            if (view->screen==DOWNLOADS) view->download_row=(unsigned)row;
            return;
        }
        install_queue_finish(&queue->jobs[row],DOWNLOAD_FAILED,view->message);
    }
}

static void reset_artwork(Session *session) {
    store_end_artwork_scan(&session->art_scan);
    memset(session->artwork.used, 0, sizeof session->artwork.used);
    session->cache_next = 0;
}

static bool embedded_icon(const Session *session, const App *app, uint32_t *pixels) {
    const size_t icon_size = sizeof session->artwork.icons[0];
    const size_t record_size = 48 + icon_size;
    for (unsigned i = 0; i < session->art_count; ++i) {
        const unsigned char *record = session->art_records + record_size * i;
        if (strncmp((const char *)record, app->package.id, 48)) continue;
        memcpy(pixels, record + 48, icon_size);
        return true;
    }
    return false;
}

static uint64_t artwork_time_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC,&now)) return 0;
    return (uint64_t)now.tv_sec*1000000000u+now.tv_nsec;
}

static void load_artwork(Session *session, const Store *store) {
    if (session->view.screen==DOWNLOADS || (session->view.busy && !session->view.minimized)) return;
    const View *view = &session->view;
    Artwork *artwork = &session->artwork;
    unsigned first = view->cursor / STORE_PAGE_SIZE * STORE_PAGE_SIZE;
    unsigned end = first + STORE_PAGE_SIZE;
    if (end > view->count) end = view->count;
    if (view->screen != CATALOG) { first = view->cursor; end = view->count ? first + 1 : 0; }
    uint64_t start=0;
    unsigned batches=0;
    for (unsigned item = first; item < end; ++item) {
        unsigned index = view->visible[item];
        if (artwork_slot(artwork, index) >= 0) continue;
        unsigned slot = session->cache_next++ % ART_CACHE_SIZE;
        /* Keep every image on the current page while replacing older pages. */
        for (unsigned n = 0; n < ART_CACHE_SIZE; ++n) {
            bool visible = false;
            for (unsigned j = first; j < end; ++j)
                if (artwork->used[slot] && artwork->indices[slot] == view->visible[j]) visible = true;
            if (!visible) break;
            slot = session->cache_next++ % ART_CACHE_SIZE;
        }
        const App *app = &store->apps[index];
        char folder[STORE_PATH];
        int length = snprintf(folder, sizeof folder, "%s" STORE_DIR, store->root);
        uint32_t *pixels = artwork->icons[slot];
        /* Yield between batches on slow media. A warm pack can still
         * populate a page in one frame. Never sleep inside the draw loop. */
        if (!batches) start=artwork_time_ns();
        IconResult icon;
        do {
            if (batches && (batches>=12 || !start || artwork_time_ns()-start>=4000000)) return;
            ++batches;
            icon=store_step_artwork_icon(store,index,pixels,&session->art_scan);
        } while (icon==ICON_PENDING);
        artwork->used[slot] = true; artwork->indices[slot] = index;
        artwork->loaded[slot] = icon==ICON_READY ||
            embedded_icon(session, app, pixels) ||
            (length >= 0 && (size_t)length < sizeof folder && artwork_read_icon(folder, app, pixels)) ||
            store_read_installed_icon(store, app, pixels);
        if (artwork->loaded[slot] && !view->busy) store_sync_icon_pixels(store, app, pixels);
        session->dirty = true;
    }
}

static void open_session(Session *session, bool hosted) {
    Store *catalogs = session->catalogs;
    session->view.inside_iz2s = hosted;
    session->check_on_start = access(CHECK_REQUEST, F_OK) == 0;
    session->dirty = true;
    store_settings_read(SD_ROOT, &session->view.settings);
    start_task(&session->task, &session->thread, &session->view, &catalogs[0], &catalogs[1], CACHED_START);
}

static bool tick_session(Session *session, unsigned pressed, bool touching, int x, int y) {
    View *view = &session->view;
    Task *task = &session->task;
    Store *catalogs = session->catalogs;
    Store *store = &catalogs[session->active];
    if (atomic_exchange(&task->new_artwork,false)) {
        store_invalidate_artwork(store);
        reset_artwork(session);
        session->dirty=true;
    }
    /* Keep a visible catalog immutable until the background worker finishes.
     * Dialogs keep their original app and an explicit action takes precedence. */
    if (session->checking_catalog && atomic_load(&task->done)) {
        if (session->pending!=NO_JOB || view->versions_waiting || install_queue_waiting(&view->downloads)) {
            threadWaitForExit(&session->thread);
            threadClose(&session->thread);
            session->checking_catalog=false;
            if (task->command==VERIFY_INSTALLS) {
                /* An install can interrupt verification after artwork was
                 * published. Retry only the unfinished sources afterwards. */
                if (task->ok) store->pending_artwork=task->result->pending_artwork;
                session->verify_due=true;
            } else session->startup_catalog_due=atomic_load(&task->cancel);
            view->busy=false;
            if (session->pending!=NO_JOB) {
                start_task(task,&session->thread,view,store,&catalogs[session->active ^ 1u],session->pending);
                session->pending=NO_JOB;
            }
        } else if (view->screen==CATALOG || view->screen==SETTINGS || view->screen==DOWNLOADS) {
            session->checking_catalog=false;
            view->busy=true;
        }
    }
    if (session->checking_release && atomic_load(&task->done)) {
        threadWaitForExit(&session->thread);
        threadClose(&session->thread);
        session->checking_release = false;
        session->startup_release_due = !task->ok && atomic_load(&task->cancel);
        if (task->ok) {
            store->update = task->result->update;
            store->update_checked = true;
            session->show_release = true;
        }
        if (session->pending != NO_JOB) {
            view->busy = false;
            start_task(task,&session->thread,view,store,&catalogs[session->active ^ 1u],session->pending);
            session->pending = NO_JOB;
        }
        session->dirty = true;
    }
    if (!session->checking_release && !session->checking_catalog && view->busy && atomic_load(&task->done)) {
        threadWaitForExit(&session->thread);
        threadClose(&session->thread);
        const char *selected_id = view->count ? store->apps[view->visible[view->cursor]].package.id : NULL;
        bool app_action = task->command == INSTALL || task->command == UPDATE_STORE || task->command == REMOVE;
        bool changed = task->result_ready && task->command != CHECK_NETWORK &&
                       (task->command != BACKGROUND_CATALOGS || !atomic_load(&task->cancel));
        /* These jobs clone the list in slot order. Reuse the UI's index
         * only once the worker can no longer read either snapshot. */
        if (changed && (app_action || task->command==VERIFY_INSTALLS || task->command==CHECK_STORE_UPDATE))
            store_reuse_artwork(task->result,store);
        if (changed) session->active ^= 1u;
        store = &catalogs[session->active];
        if (changed && task->command == CHECK_STORE_UPDATE) {
            session->show_release = true;
            session->startup_release_due = false;
        }
        if (changed && !app_action && task->command!=VERIFY_INSTALLS) reset_artwork(session);
        if (changed && app_action && task->command != UPDATE_STORE) {
            int slot = artwork_slot(&session->artwork, (unsigned)(task->app - task->current->apps));
            if (slot >= 0) session->artwork.used[slot] = false;
        }
        int finished=install_queue_active(&view->downloads);
        if (task->command==INSTALL && finished>=0) {
            DownloadState state=task->ok ? DOWNLOAD_INSTALLED :
                atomic_load(&task->cancel) ? DOWNLOAD_CANCELLED : DOWNLOAD_FAILED;
            Download *job=&view->downloads.jobs[finished];
            if (task->ok && changed && job->latest) {
                const App *installed=&store->apps[task->app-task->current->apps];
                if (installed->installed_version[0]) {
                    strcpy(job->version,installed->installed_version);
                    job->latest=false;
                }
            }
            install_queue_finish(job,state,task->message);
        }
        if (task->command==LOAD_VERSIONS) {
            view->versions_loading=false;
            if (!task->ok || atomic_load(&task->cancel)) view->screen=DETAILS;
            else if (!view->versions.count) view->screen=DETAILS;
            else if (view->version_row>=view->versions.count)
                view->version_row=view->versions.next_page ? view->versions.count : view->versions.count-1;
        }
        view->busy = false;
        if (task->command!=VERIFY_INSTALLS)
            view->failure = !task->ok && !atomic_load(&task->cancel);
        view->cancellable = false;
        view->minimized = false;
        if (task->command!=VERIFY_INSTALLS)
            snprintf(view->message, sizeof view->message, "%s", task->message);
        snprintf(view->network, sizeof view->network, "%s", task->network);
        snprintf(view->addresses, sizeof view->addresses, "%s", task->addresses);
        snprintf(view->github, sizeof view->github, "%s", task->github);
        if (task->command == REFRESH || task->command == LOAD_CATALOG || task->command == OPEN_CATALOGS ||
            task->command == BACKGROUND_CATALOGS || task->command == FETCH_LIST || task->command == STARTUP_CHECK) {
            view->settings = task->settings;
            if (changed) session->verify_due=store->count!=0 || task->command==LOAD_CATALOG;
            if (view->catalog_row > view->settings.count)
                view->catalog_row = view->settings.count;
        }
        view_filter(view, store);
        if (!view_focus_app(view,store,selected_id)) {
            /* An update can remove the current row from the Updates tab.
             * Never redirect Back or a pending confirmation to its neighbour. */
            view->downloads_back=CATALOG;
            if (view->screen==DETAILS || view->screen==REPOSITORY || view->screen==VERSIONS ||
                view->screen==CONFIRM_VERSION || view->screen==CONFIRM_REMOVE ||
                view->screen==CONFIRM_COMPATIBILITY) view->screen=CATALOG;
        }
        if (view->screen!=VERSIONS) view->versions_waiting=false;
        if (task->command == CHECK_NETWORK || task->command == FETCH_LIST || task->command == CHECK_STORE_UPDATE ||
            task->command == STARTUP_CHECK || task->command == UPDATE_STORE) {
            view->screen = SETTINGS_RESULT;
            view->update_result = task->command == CHECK_STORE_UPDATE && task->ok;
            snprintf(view->result_title, sizeof view->result_title, "%s",
                task->command == CHECK_NETWORK ? "GitHub connection test" :
                task->command == UPDATE_STORE || task->command == CHECK_STORE_UPDATE ? "Cheese update" : "Catalog refresh");
        }
        if (task->command==CACHED_START) {
            session->startup_release_due=store_can_check_automatically(store);
            if (session->check_on_start) {
                session->check_on_start=false;
                view->screen=SETTINGS;
                start_task(task,&session->thread,view,store,&catalogs[session->active ^ 1u],STARTUP_CHECK);
            } else if (!store_enabled_online_catalogs(&view->settings)) {
                session->verify_due=true;
            } else if (store->count) {
                session->startup_catalog_due=true;
            } else {
                start_task(task,&session->thread,view,store,&catalogs[session->active ^ 1u],OPEN_CATALOGS);
            }
        }
        session->dirty = true;
    }
    /* Keep a confirmed action bound to the exact card the user saw. */
    if (!view->busy && !session->checking_catalog && !install_queue_waiting(&view->downloads) && session->show_release &&
        (view->screen == CATALOG || view->screen == SETTINGS)) {
        char selected[sizeof ((Package *)0)->id] = "";
        if (view->count) strcpy(selected,store->apps[view->visible[view->cursor]].package.id);
        if (store->update_checked && store_show_update(store,&store->update)) {
            view_filter(view,store);
            view_focus_app(view,store,selected);
        }
        session->show_release = false;
        session->dirty = true;
    }
    unsigned percent = atomic_load(&task->percent);
    if (view->busy && percent != view->percent) { view->percent = percent; session->dirty = true; }
    Command command = view_input(view, store, pressed);
    if (touching && !session->touched && !pressed) command = view_touch(view, store, x, y);
    if (command==INSTALL || command==INSTALL_VERSION) {
        const Package *selection=command==INSTALL_VERSION ? &view->versions.items[view->version_row].package : NULL;
        enqueue_install(session,store,selection);
        command=NO_JOB;
    } else if (command==LOAD_VERSIONS) {
        view->versions_waiting=true;
        if (session->checking_release || session->checking_catalog) atomic_store(&task->cancel,true);
        command=NO_JOB;
    } else if (command==REMOVE_QUEUED_DOWNLOAD) {
        install_queue_finish(&view->downloads.jobs[view->download_row],DOWNLOAD_CANCELLED,"Removed from queue.");
        session->dirty=true;
        command=NO_JOB;
    }
    if (view->screen!=VERSIONS && view->screen!=CONFIRM_VERSION && !view->versions_loading &&
        view->versions.items) store_versions_clear(&view->versions);
    if (command == CANCEL_DOWNLOAD) {
        atomic_store(&task->cancel, true);
        view->cancellable = false;
        snprintf(view->message, sizeof view->message, "Cancelling...");
        session->dirty = true;
        command = NO_JOB;
    }
    if (command == EXIT) return false;
    if (command == EDIT_SEARCH) {
        char input[SEARCH_BYTES] = {0};
        if (read_keyboard(view, "App name, publisher or ID", view->search,
                          sizeof input - 1, input, sizeof input))
            view_search(view, store, input);
        command = NO_JOB;
    }
    if (command == ADD_CATALOG || command == EDIT_CATALOG || command == TOGGLE_CATALOG ||
        command == REMOVE_CATALOG || command == ENABLE_COMMUNITY ||
        command == ONLY_CATALOG || command == APPLY_CATALOGS)
        command = configure_catalog(view, command) ? LOAD_CATALOG : NO_JOB;
    if (command == REFRESH && (install_queue_active(&view->downloads)>=0 || install_queue_waiting(&view->downloads))) {
        view->refresh_queued = true;
        command = NO_JOB;
    }
    if (command != NO_JOB && !view->busy && !install_queue_waiting(&view->downloads)) {
        if (session->checking_release || session->checking_catalog) {
            session->pending = command;
            atomic_store(&task->cancel, true);
            view->busy = true;
            strcpy(view->message,session->checking_catalog ? "Switching from the catalog refresh..." :
                                                             "Finishing the Cheese update check...");
        } else start_task(task,&session->thread,view,store,&catalogs[session->active ^ 1u],command);
    }
    if (pressed || (touching && !session->touched) || command != NO_JOB) session->dirty = true;
    session->touched = touching;
    /* Finish the current operation, but don't start another while the user
     * decides whether to leave the queue. */
    if (view->confirm_exit) return true;
    /* Use the same network worker for release lists and installs. An open
     * picker may query GitHub between jobs without cancelling the current one. */
    if (view->versions_waiting && !view->busy && !session->checking_release && !session->checking_catalog) {
        view->versions_waiting=false;
        if (!start_task(task,&session->thread,view,store,&catalogs[session->active ^ 1u],LOAD_VERSIONS))
            view->screen=DETAILS;
        session->dirty=true;
    }
    start_queued_install(session,store);
    if (!view->busy && !session->checking_release && !session->checking_catalog &&
        view->screen!=VERSIONS && view->screen!=CONFIRM_VERSION) {
        Store *next=&catalogs[session->active ^ 1u];
        if (view->refresh_queued) {
            view->refresh_queued = false;
            start_task(task,&session->thread,view,store,next,REFRESH);
            session->dirty = true;
        } else if (session->startup_release_due) {
            session->startup_release_due = false;
            session->checking_release=start_task(task,&session->thread,view,store,next,AUTO_UPDATE_CHECK);
        } else if (session->startup_catalog_due) {
            session->startup_catalog_due = false;
            session->checking_catalog=start_task(task,&session->thread,view,store,next,BACKGROUND_CATALOGS);
        } else if (session->verify_due) {
            session->verify_due=false;
            session->checking_catalog=start_task(task,&session->thread,view,store,next,VERIFY_INSTALLS);
        }
    }
    load_artwork(session, store);
    return true;
}

static bool step(Session *session, unsigned pressed) {
    HidTouchScreenState touch = {0};
    bool touching = hidGetTouchScreenStates(&touch, 1) > 0 && touch.count > 0;
    return tick_session(session, pressed, touching,
        touching ? (int)touch.touches[0].x : 0, touching ? (int)touch.touches[0].y : 0);
}

static void close_session(Session *session) {
    if (session->view.busy || session->checking_release || session->checking_catalog) {
        atomic_store(&session->task.cancel, true);
        threadWaitForExit(&session->thread);
        threadClose(&session->thread);
        session->view.busy = false;
    }
    for (unsigned i = 0; i < 2; ++i) store_clear(&session->catalogs[i]);
    store_end_artwork_scan(&session->art_scan);
    store_versions_clear(&session->view.versions);
    free(session->view.visible); session->view.visible = NULL; session->view.visible_capacity = 0;
}

#ifdef IZ_STORE_MODULE
enum { STORE_FRAME_OFFSET = 0x100000 };
_Static_assert(STORE_FRAME_OFFSET + SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(UiPixel) <= 0x700000,
               "Frame overlaps the launcher's reserved control area");

static bool hosted_artwork(Session *session, const IzNativeApp *app) {
    Artwork *artwork = &session->artwork;
    const unsigned char *start = (const unsigned char *)app->controls + 1024;
    if (memcmp(start,"IZSTOREB",8)) return false;
    uint32_t fonts_bytes;
    memcpy(&session->art_count,start+8,4);
    memcpy(&fonts_bytes,start+12,4);
    if (session->art_count > 255 || fonts_bytes > STORE_FRAME_OFFSET-1024 ||
        16 + fonts_bytes + sizeof artwork->brand + session->art_count * (48 + sizeof artwork->icons[0])
            > STORE_FRAME_OFFSET-1024) return false;
    const unsigned char *fonts = start + 16;
    const unsigned char *brand = fonts + fonts_bytes;
    const unsigned char *records = brand + sizeof artwork->brand;
    if (!inflate_zlib(fonts,fonts_bytes,artwork->fonts,sizeof artwork->fonts)) return false;
    memcpy(artwork->brand, brand, sizeof artwork->brand);
    artwork->brand_loaded = true;
    session->art_records = records;
    return true;
}

uint32_t iz_store_iza_event(IzNativeApp *app, uint32_t event) {
    StoreNativeState *state = app->data;
    Session *session = state->session;
    if (event == IZ_NATIVE_INIT) {
        if (!app->controls || !app->buttons || !app->request_exit ||
            app->controls_bytes < STORE_FRAME_OFFSET + SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(UiPixel)) return 1;
        session = calloc(1, sizeof *session);
        if (!session) return 1;
        if (!hosted_artwork(session, app)) { free(session); return 1; }
        state->session = session;
        session->task.native_state = state;
        session->held = app->buttons(app);
        open_session(session, true);
    } else if (!session) return 0;
    else if (event == IZ_NATIVE_STOP) {
        if ((session->view.busy || session->checking_release || session->checking_catalog) &&
            !atomic_load(&session->task.done)) {
            atomic_store(&session->task.cancel, true);
            return IZ_NATIVE_STOP_PENDING;
        }
        close_session(session);
        free(session);
        state->session = NULL;
        return 0;
    } else if (event == IZ_NATIVE_FRAME) {
        u64 held = app->buttons(app);
        unsigned pressed = buttons(held & ~session->held);
        session->held = held;
        if (!step(session, pressed)) app->request_exit(app);
    }
    if (session->dirty) {
        UiPixel *pixels = (void *)((unsigned char *)app->controls + STORE_FRAME_OFFSET);
        view_draw(pixels, SCREEN_WIDTH, &session->artwork, &session->catalogs[session->active], &session->view);
        session->dirty = false;
    }
    return 0;
}
#else
int main(int argc, char **argv) {
    static Session session;
    store_set_running_nro(argc > 0 ? argv[0] : NULL, IZ_STORE_VERSION);
    bool mounted = !fsdevGetDeviceFileSystem("sdmc");
    if (mounted && R_FAILED(fsdevMountSdmc())) return 1;
    Result result = romfsInit();
    bool have_romfs = R_SUCCEEDED(result);
    Framebuffer framebuffer = {0};
    bool have_framebuffer = false;
    bool loaded = have_romfs && artwork_open(&session.artwork, "romfs:");
    /* RomFS holds the running NRO open. All embedded assets are now in RAM. */
    if (have_romfs) romfsExit();
    if (loaded) {
        result = framebufferCreate(&framebuffer, nwindowGetDefault(), SCREEN_WIDTH, SCREEN_HEIGHT, PIXEL_FORMAT_RGBA_8888, 2);
        have_framebuffer = R_SUCCEEDED(result);
        if (have_framebuffer) result = framebufferMakeLinear(&framebuffer);
    } else result = 1;
    if (R_SUCCEEDED(result)) {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        PadState pad;
        padInitializeDefault(&pad);
        hidInitializeTouchScreen();
        open_session(&session, false);
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (!step(&session, buttons(padGetButtonsDown(&pad)))) break;
            if (session.dirty) {
                uint32_t stride;
                uint32_t *pixels = framebufferBegin(&framebuffer, &stride);
                if (!pixels) { result = 1; break; }
                view_draw(pixels, stride / sizeof *pixels, &session.artwork, &session.catalogs[session.active], &session.view);
                framebufferEnd(&framebuffer);
                session.dirty = false;
            }
            svcSleepThread(12000000);
        }
        close_session(&session);
    }
    if (have_framebuffer) framebufferClose(&framebuffer);
    if (mounted) fsdevUnmountDevice("sdmc");
    return R_FAILED(result) ? 1 : 0;
}
#endif
