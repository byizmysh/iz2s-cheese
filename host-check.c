#include "switch/ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Store store;
static Artwork artwork;
static uint32_t frame[SCREEN_WIDTH * SCREEN_HEIGHT];

static void cancel_extraction(void *flag, uint64_t done, uint64_t total) {
    if (total && done > total / 2) atomic_store((atomic_bool *)flag,true);
}

static int picture(const char *directory, const char *name, View *view) {
    if (!artwork_open(&artwork, directory)) return 1;
    artwork_update(&artwork, directory, &store);
    view_draw(frame, SCREEN_WIDTH, &artwork, &store, view);
    FILE *file = fopen(name, "wb");
    if (!file) return 1;
    fprintf(file,"P6\n%d %d\n255\n",SCREEN_WIDTH,SCREEN_HEIGHT);
    for (unsigned i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; ++i) {
        uint8_t rgb[] = {frame[i], frame[i] >> 8, frame[i] >> 16};
        if (fwrite(rgb,1,3,file) != 3) { fclose(file); return 1; }
    }
    return fclose(file) != 0;
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const char *command = argv[2];
    char message[STORE_MESSAGE];
    if (!store_load(&store, argv[1], message)) {
        fprintf(stderr,"%s\n",message);
        return 1;
    }
    View view = {0};
    store_settings_read(store.root, &view.settings);
    if (!strcmp(command, "check-update")) {
#ifdef IZ_STORE_STANDALONE
        store_set_running_nro("sdmc:/switch/iz2s-cheese/iz2s-cheese.nro", "0.8.7");
#else
        store_set_running_iza("0.8.7");
#endif
        bool ok = store_check_update(&store, NULL, message);
        puts(message);
        if (ok) printf("%s: %u files\n", store_extension(store.update.package.kind), store.update.package.count);
        store_clear(&store);
        return ok ? 0 : 1;
    }
    if (!strcmp(command, "refresh") || !strcmp(command, "load-catalog") || !strcmp(command, "open-catalogs")) {
        if (!strcmp(command, "refresh") && view_input(&view, &store, BTN_Y) != REFRESH) return 3;
        CatalogRefreshMode mode = CATALOG_CACHED;
        if (!strcmp(command, "refresh")) mode = CATALOG_REFRESH;
        if (!strcmp(command, "open-catalogs")) mode = CATALOG_CHECK;
        bool ok = store_refresh_catalog(&store, argv[1], &view.settings, mode, NULL, message);
        puts(message);
        return ok ? 0 : 1;
    }
    if (!strcmp(command, "defer-refresh")) {
        if (!store_refresh_catalog(&store,argv[1],&view.settings,CATALOG_REFRESH|CATALOG_DEFER_ARTWORK,NULL,message))
            return 1;
        Store worker={0};
        if (!store.pending_artwork || !store_clone(&worker,&store)) return 2;
        atomic_bool cancel=true;
        if (store_finish_artwork(&worker,&cancel) || worker.pending_artwork!=store.pending_artwork) return 3;
        printf("%s\nBefore: %u\n",message,store_read_artwork(&store,NULL));
        atomic_store(&cancel,false);
        bool changed=store_finish_artwork(&worker,&cancel);
        if (changed) store_invalidate_artwork(&store);
        if (worker.pending_artwork || store_finish_artwork(&worker,NULL)) return 4;
        printf("After: %u\n",store_read_artwork(&store,NULL));
        store_clear(&worker);
        store_clear(&store);
        return 0;
    }
    if (!strcmp(command, "artwork")) {
        printf("%u\n", store_read_artwork(&store, NULL));
        return 0;
    }
    if (!strcmp(command,"cached-state")) {
        for (unsigned i=0;i<store.count;++i)
            printf("%s\t%s\n",store.apps[i].package.id,store.apps[i].installed_version);
        store_clear(&store);
        return 0;
    }
    store_inventory(&store,true,NULL);
    const char *art = getenv("IZ_STORE_TEST_ARTWORK");
    for (unsigned i = 0; i < store.count; ++i) {
        store_refresh(&store, &store.apps[i]);
        if (art) store_sync_icon(&store, &store.apps[i], art);
    }
    view_filter(&view, &store);
    if (!strcmp(command,"fetch-list")) {
        if (argc != 4 || strlen(argv[3]) >= RELEASE_URL_MAX) return 2;
        view.settings = (StoreSettings){0};
        if (argv[3][0]) {
            view.settings.count = 1;
            strcpy(view.settings.sources[0].url, argv[3]);
            view.settings.sources[0].enabled = true;
        }
        bool ok = store_settings_write(store.root, &view.settings, message) &&
                  store_fetch_list(&store, &view.settings, message);
        puts(message);
        return ok ? 0 : 1;
    }
    if (!strcmp(command,"probe")) {
        if (argc != 4) return 2;
        bool ok = github_probe(argv[3], message);
        puts(ok ? "GitHub and its release CDN responded over verified HTTPS." : message);
        return ok ? 0 : 1;
    }
    if (!strcmp(command,"sources")) {
        for (unsigned i = 0; i < store.count; ++i) {
            char url[RELEASE_URL_MAX];
            store_repository(&store.apps[i].package,url);
            printf("%s\t%s\n",store.apps[i].package.id,url);
        }
        return 0;
    }
    if (!strcmp(command,"list")) {
        for (unsigned i = 0; i < store.count; ++i) {
            const App *app = &store.apps[i];
            if (app->receipt_only) continue;
            printf("%s\t%u\t%s\t%s\n",app->package.id,app->state,app->installed_version,app->package.version);
        }
        return 0;
    }
    if (!strcmp(command, "installed") || !strcmp(command, "updates")) {
        view_input(&view, &store, BTN_R);
        if (!strcmp(command, "updates")) view_input(&view, &store, BTN_R);
        for (unsigned i = 0; i < view.count; ++i)
            puts(store.apps[view.visible[i]].package.id);
        return 0;
    }
    if (!strcmp(command, "icon") && argc == 4) {
        static uint32_t pixels[STORE_ICON_SIZE * STORE_ICON_SIZE];
        for (unsigned i = 0; i < store.count; ++i)
            if (!strcmp(store.apps[i].package.id, argv[3]) &&
                store_read_installed_icon(&store, &store.apps[i], pixels)) {
                printf("%08x\n", pixels[0]);
                return 0;
            }
        return 1;
    }
    if (argc < 4) return 2;
    bool selected = !strcmp(argv[3],"-");
    if (!strcmp(command,"picture") && !strncmp(argv[3],"search=",7)) {
        view_search(&view, &store, argv[3]+7);
        selected = true;
    }
    if (!strcmp(command,"picture") && !strcmp(argv[3],"compact")) {
        view_input(&view, &store, BTN_ZL);
        selected = view.compact;
    }
    if (!strcmp(command,"picture") && !strcmp(argv[3],"settings")) {
        view_input(&view, &store, BTN_MINUS);
        selected = view.screen == SETTINGS;
    }
    if (!strcmp(command,"picture") && !strcmp(argv[3],"catalogs")) {
        view_input(&view, &store, BTN_X);
        selected = view.screen == CATALOG_SETTINGS;
    }
    if (!strcmp(command,"picture") && !strcmp(argv[3],"about")) {
        view_input(&view, &store, BTN_MINUS);
        view.settings_row = SETTINGS_ABOUT;
        view_input(&view, &store, BTN_A);
        selected = view.screen == ABOUT;
    }
    if (!strcmp(command,"remove") || !strcmp(command,"raw-remove"))
        for (unsigned i=0;i<store.count;++i)
            if (store.apps[i].receipt_only && !strcmp(store.apps[i].package.id,argv[3])) {
                view_input(&view,&store,BTN_R);
                break;
            }
    for (unsigned i = 0; i < view.count; ++i)
        if (!strcmp(store.apps[view.visible[i]].package.id,argv[3])) {
            view.cursor = i;
            view_input(&view,&store,BTN_A);
            selected = true;
            break;
        }
    if (!selected) return 2;
    if (!strcmp(command,"switch-source")) {
        unsigned slot=view.visible[view.cursor];
        if (view_input(&view,&store,BTN_Y)!=CYCLE_SOURCE || !store_cycle_source(&store,slot)) return 3;
        printf("%s\n",store.apps[slot].package.version);
        return 0;
    }
    if (!strcmp(command,"picture")) return argc == 6 ? picture(argv[4],argv[5],&view) : 2;
    const App *app = &store.apps[view.visible[view.cursor]];
    bool result;
    if (!strcmp(command,"versions") || !strcmp(command,"install-version")) {
        bool listing=!strcmp(command,"versions");
        if ((!listing && argc!=5) || view_input(&view,&store,BTN_ZR)!=LOAD_VERSIONS) return 3;
        unsigned page=1;
        do {
            if (!store_versions(&store,app,&view.versions,page,NULL,message)) {
                puts(message);
                return 1;
            }
            if (view.versions.notice[0]) fprintf(stderr,"%s\n",view.versions.notice);
            if (view.versions.next_page<=page) break;
            page=view.versions.next_page;
        } while (page);
        const Package *selected=NULL;
        for (unsigned i=0;i<view.versions.count;++i) {
            const AppVersion *row=&view.versions.items[i];
            if (listing) printf("%s\t%s\t%s\n",row->package.version,row->preview?"preview":"stable",row->package.release_url);
            else if (!strcmp(argv[4],row->package.version)) {
                selected=&row->package;
                view.version_row=i;
                break;
            }
        }
        if (listing) { store_versions_clear(&view.versions); return 0; }
        if (!selected || view_input(&view,&store,BTN_A)!=NO_JOB || view.screen!=CONFIRM_VERSION ||
            view_input(&view,&store,BTN_B)!=NO_JOB || view.screen!=VERSIONS ||
            view_input(&view,&store,BTN_A)!=NO_JOB || view_input(&view,&store,BTN_A)!=INSTALL_VERSION ||
            install_queue_add(&view.downloads,app,selected)!=QUEUE_ADDED) return 3;
        store_versions_clear(&view.versions);
        unsigned slot;
        int job=install_queue_take(&view.downloads,&store,&slot);
        if (job<0 || &store.apps[slot]!=app) return 3;
        Progress progress={0};
        atomic_bool stopped=false;
        if (getenv("IZ_STORE_TEST_CANCEL_VERSION"))
            progress=(Progress){cancel_extraction,&stopped,&stopped};
        App queued=*app;
        if (getenv("IZ_STORE_TEST_CHANGED_VERSION")) strcpy(queued.installed_version,"0.1");
        result=store_install_release(&store,&queued,&view.downloads.jobs[job].selection,progress,message);
    } else if (!strcmp(command,"install") || !strcmp(command,"raw-install")) {
        if (strcmp(command,"raw-install")) {
            Command action = view_input(&view,&store,BTN_A);
            if (app->package.kind == PACKAGE_IZM) {
                if (action != NO_JOB || view.screen != CONFIRM_COMPATIBILITY ||
                    view_input(&view,&store,BTN_B) != NO_JOB || view.screen != DETAILS) return 3;
                view_input(&view,&store,BTN_A);
                action = view_input(&view,&store,BTN_A);
            }
            if (action != INSTALL) return 3;
        }
        atomic_bool stop = false;
        Progress progress = {0};
        if (getenv("IZ_STORE_TEST_CANCEL_UNPACK"))
            progress = (Progress){cancel_extraction,&stop,&stop};
        result = !strcmp(command,"install") ? store_install_release(&store,app,NULL,progress,message)
                                             : store_install(&store,app,progress,message);
    } else if (!strcmp(command,"remove") || !strcmp(command,"raw-remove")) {
        if (strcmp(command,"raw-remove")) {
            view_input(&view,&store,BTN_X);
            if (view.screen != CONFIRM_REMOVE) return 3;
            view_input(&view,&store,BTN_B);
            if (view.screen != DETAILS) return 3;
            view_input(&view,&store,BTN_X);
            if (view_input(&view,&store,BTN_A) != REMOVE) return 3;
        }
        result = store_remove(&store,app,message);
    } else return 2;
    if (result && art) {
        App changed = *app;
        store_refresh(&store, &changed);
        store_sync_icon(&store, &changed, art);
    }
    puts(message);
    return result ? 0 : 1;
}
