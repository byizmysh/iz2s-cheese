#include "ui.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool __wrap_github_latest_release(DownloadSink sink, void *context, const atomic_bool *cancel, char out[DOWNLOAD_MESSAGE]) {
    if (cancel && atomic_load(cancel)) return false;
    const char *name = getenv("CHEESE_TEST_RELEASE_JSON");
    FILE *f = name ? fopen(name,"rb") : NULL;
    if (!f) { snprintf(out,DOWNLOAD_MESSAGE,"Test network unavailable."); return false; }
    char bytes[1024]; size_t n; bool ok=true;
    while(ok && (n=fread(bytes,1,sizeof bytes,f))) ok=sink(context,bytes,n);
    fclose(f); return ok;
}

static void category_checks(void) {
    const char *names[]={"Tools","Media","Emulators","Games","ports","Social","Network",
                         "System","Utilities","PORTS","Inactive"};
    App apps[sizeof names/sizeof *names]={0};
    Store s={.apps=apps,.count=sizeof names/sizeof *names};
    for (unsigned i=0;i<s.count;++i) {
        apps[i].package.kind=PACKAGE_NRO;
        snprintf(apps[i].package.id,sizeof apps[i].package.id,"test-%u",i);
        strcpy(apps[i].package.category,names[i]);
    }
    apps[10].receipt_only=true;
    View v={0};
    view_filter(&v,&s);
    assert(v.count==10 && v.category_count==9);
    assert(view_input(&v,&s,BTN_L)==NO_JOB && v.count==1 && v.visible[0]==8);
    assert(view_input(&v,&s,BTN_R)==NO_JOB && !v.filter);
    assert(view_touch(&v,&s,42,500)==NO_JOB && v.count==2 && v.visible[0]==4);
    assert(view_touch(&v,&s,42,560)==NO_JOB && v.count==1 && v.visible[0]==5);
    assert(view_input(&v,&s,BTN_R)==NO_JOB && v.visible[0]==6);
    view_search(&v,&s,"test-0");
    assert(!v.filter && v.count==1 && v.visible[0]==0);
    apps[0].receipt_only=true;
    view_filter(&v,&s);
    view_search(&v,&s,"");
    assert(v.category_count==8 && v.count==1 && v.visible[0]==6);
    assert(view_input(&v,&s,BTN_ZL)==NO_JOB && v.compact);
    assert(view_touch(&v,&s,42,445)==NO_JOB && v.count==1 && v.visible[0]==1);
    s.count=1;
    view_filter(&v,&s);
    assert(!v.filter && !v.category_count && !v.count);
    free(v.visible);
}

static void navigation_checks(const Store *store) {
    category_checks();
    View v={0};
    view_filter(&v,store);
    const Screen screens[]={CATALOG,DETAILS,CONFIRM_REMOVE,SETTINGS,CONFIRM_COMPATIBILITY,
        CATALOG_SETTINGS,SETTINGS_RESULT,REPOSITORY,ABOUT,CONFIRM_REMOVE_CATALOG,DOWNLOADS,
        VERSIONS,CONFIRM_VERSION};
    for (unsigned i=0;i<sizeof screens/sizeof screens[0];++i) {
        v.screen=screens[i];
        assert(view_input(&v,store,BTN_PLUS)==EXIT && v.screen==screens[i]);
    }
    v.screen=CATALOG;
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==DOWNLOADS);
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==CATALOG);
    assert(view_touch(&v,store,1000,685)==NO_JOB && v.screen==DOWNLOADS);
    assert(view_touch(&v,store,1200,685)==EXIT);
    assert(view_touch(&v,store,1000,685)==NO_JOB && v.screen==CATALOG);
    assert(view_touch(&v,store,1200,685)==EXIT);
    assert(view_touch(&v,store,640,685)==NO_JOB && v.screen==SETTINGS);
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==CATALOG);
    view_search(&v,store,"dual");
    assert(view_input(&v,store,BTN_PLUS)==EXIT && v.search[0]);
    assert(view_input(&v,store,BTN_STICK_R)==NO_JOB && v.screen==DOWNLOADS);
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==CATALOG && v.search[0]);
    assert(view_touch(&v,store,1000,685)==NO_JOB && v.screen==CATALOG && !v.search[0]);
    assert(view_input(&v,store,BTN_A)==NO_JOB && v.screen==DETAILS);
    assert(view_input(&v,store,BTN_STICK_R)==NO_JOB && v.screen==DOWNLOADS);
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==DETAILS);
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==CATALOG);
    v.screen=CATALOG_SETTINGS;
    v.catalogs_dirty=true;
    assert(view_input(&v,store,BTN_PLUS)==NO_JOB && v.confirm_exit);
    assert(view_input(&v,store,BTN_B)==NO_JOB && !v.confirm_exit && v.catalogs_dirty);
    assert(view_input(&v,store,BTN_B)==APPLY_CATALOGS);
    v.catalogs_dirty=false;
    v.screen=CATALOG;
    v.busy=true;
    assert(view_input(&v,store,BTN_PLUS)==EXIT); /* catalog refresh */
    strcpy(v.download_title,"Test");
    assert(view_input(&v,store,BTN_PLUS)==NO_JOB && v.confirm_exit);
    assert(view_input(&v,store,BTN_B)==NO_JOB && !v.confirm_exit);
    v.cancellable=true;
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.minimized);
    assert(view_input(&v,store,BTN_B)==NO_JOB && !v.minimized);
    assert(view_input(&v,store,BTN_X)==CANCEL_DOWNLOAD);
    v.busy=false;
    v.downloads.count=1;
    v.downloads.jobs[0].state=DOWNLOAD_WAITING;
    assert(view_input(&v,store,BTN_PLUS)==NO_JOB && v.confirm_exit);
    assert(view_input(&v,store,BTN_PLUS)==EXIT);
    assert(view_input(&v,store,BTN_B)==NO_JOB && !v.confirm_exit);
    v.downloads.jobs[0].state=DOWNLOAD_RUNNING;
    v.busy=v.minimized=v.cancellable=true;
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==DOWNLOADS);
    assert(view_touch(&v,store,1200,685)==NO_JOB && v.confirm_exit);
    assert(view_input(&v,store,BTN_X)==NO_JOB && v.confirm_exit);
    assert(view_touch(&v,store,680,433)==NO_JOB && !v.confirm_exit);
    assert(v.screen==DOWNLOADS && install_queue_active(&v.downloads)==0);
    assert(view_input(&v,store,BTN_B)==NO_JOB && v.screen==CATALOG);
    assert(view_input(&v,store,BTN_PLUS)==NO_JOB && v.confirm_exit);
    assert(view_touch(&v,store,500,433)==EXIT);
    free(v.visible);
}

static void queue_checks(void) {
    App apps[INSTALL_QUEUE_CAPACITY+1]={0};
    Store store={.apps=apps,.count=INSTALL_QUEUE_CAPACITY+1};
    InstallQueue queue={0};
    for (unsigned i=0;i<store.count;++i) {
        Package *p=&apps[i].package;
        snprintf(p->id,sizeof p->id,"sample-%u",i);
        strcpy(p->version,"3.0");
        strcpy(apps[i].installed_version,"2.0");
        p->kind=PACKAGE_NRO;
        p->count=1;
        Package older=*p;
        strcpy(older.version,"1.0");
        assert(install_queue_add(&queue,&apps[i],&older)==
            (i<INSTALL_QUEUE_CAPACITY ? QUEUE_ADDED : QUEUE_FULL));
    }
    assert(install_queue_add(&queue,&apps[0],NULL)==QUEUE_DUPLICATE);
    unsigned slot;
    assert(install_queue_take(&queue,&store,&slot)==0 && slot==0);
    assert(install_queue_take(&queue,&store,&slot)<0);
    install_queue_finish(&queue.jobs[0],DOWNLOAD_INSTALLED,"Done");
    assert(install_queue_take(&queue,&store,&slot)==1 && slot==1);
    assert(install_queue_add(&queue,&apps[INSTALL_QUEUE_CAPACITY],NULL)==QUEUE_ADDED);
    assert(install_queue_active(&queue)==0 && !strcmp(queue.jobs[0].id,"sample-1"));
    assert(!strcmp(queue.jobs[0].selection.version,"1.0"));
    install_queue_finish(&queue.jobs[0],DOWNLOAD_CANCELLED,"Cancelled");
    strcpy(apps[2].installed_version,"4.0");
    strcpy(apps[3].package.version,"5.0");
    assert(install_queue_take(&queue,&store,&slot)==3 && slot==4);
    assert(queue.jobs[1].state==DOWNLOAD_FAILED && queue.jobs[2].state==DOWNLOAD_FAILED);
    assert(install_queue_waiting(&queue)==INSTALL_QUEUE_CAPACITY-4);
}

int main(int argc,char **argv) {
    assert(argc>=3); char message[STORE_MESSAGE]; Store store={0}; StoreSettings settings;
    if (!strcmp(argv[1],"save-url")) {
        assert(argc==4);settings=(StoreSettings){.count=1};
        assert(strlen(argv[3]) < RELEASE_URL_MAX);
        strcpy(settings.sources[0].url, argv[3]);
        settings.sources[0].enabled = true;
        bool ok=store_settings_write(argv[2],&settings,message);
        if(!ok) {puts(message);return 1;}
    }
    store_settings_read(argv[2],&settings);
    if(!strcmp(argv[1],"settings")||!strcmp(argv[1],"save-url")) {
        printf("%s\n%s\n",settings.sources[0].url,settings.sd_enabled?"sd":"online");return 0;
    }
    if(!store_load(&store,argv[2],message)) {puts(message);return 1;}
    const char *running = argc == 4 ? argv[3] : "0.8.2";
#ifdef IZ_STORE_STANDALONE
    PackageKind kind=PACKAGE_NRO;const char *format="nro";
    store_set_running_nro("sdmc:/switch/iz2s-cheese/iz2s-cheese.nro",running);
#else
    PackageKind kind=PACKAGE_IZM;const char *format="iza";
    store_set_running_iza(running);
#endif
    if(!strcmp(argv[1],"update")) {
        if(!store_check_update(&store,NULL,message)) {puts(message);store_clear(&store);return 1;}
        const App *app=store_self_entry(&store);assert(app&&app==&store.update&&app->package.kind==kind);
        printf("%s\t%s\t%u\t%s\n",format,app->package.version,app->package.count,app->package.release_url);
        puts(message);
        View view={.screen=SETTINGS,.settings_row=SETTINGS_CHEESE_UPDATE};
        assert(view_input(&view,&store,BTN_A)==CHECK_STORE_UPDATE);
        view.screen=SETTINGS_RESULT;view.update_result=true;
        if(app->state==UPDATE_AVAILABLE) {
            assert(store.count==1 && store.apps[0].state==UPDATE_AVAILABLE);
            assert(view_input(&view,&store,BTN_A)==UPDATE_STORE);
            assert(view_touch(&view,&store,620,530)==UPDATE_STORE);
        } else {assert(view_input(&view,&store,BTN_A)==NO_JOB&&view.screen==SETTINGS);}
        Store clone={0};assert(store_clone(&clone,&store));assert(store_self_entry(&clone)==&clone.update);
        assert(!store_remove(&store,app,message));store_clear(&clone);store_clear(&store);return 0;
    }
    View view={0};view_filter(&view,&store);
    for(unsigned i=0;i<view.count;++i) {
        const Package *p=&store.apps[view.visible[i]].package;
        printf("%s\t%s\t%s\n",p->id,p->kind==PACKAGE_NRO?"nro":"iza",p->version);
    }
    if(!strcmp(argv[1],"variants")) {
        View pages = {.count=18, .cursor=14};
        assert(view_input(&pages,&store,BTN_DOWN)==NO_JOB && pages.cursor==15);
        assert(view_input(&pages,&store,BTN_DOWN)==NO_JOB && pages.cursor==15);
        assert(view_input(&pages,&store,BTN_UP)==NO_JOB && pages.cursor==10);
        View welcome = {.settings = {.count = 1, .sources = {
            {.url = STORE_COMMUNITY_CATALOG_URL, .community = true}
        }}};
        Store empty = {0};
        assert(view_input(&welcome, &empty, BTN_A) == ENABLE_COMMUNITY);
        assert(view_touch(&welcome, &empty, 320, 290) == ENABLE_COMMUNITY);
        assert(view_input(&welcome, &empty, BTN_ZL) == NO_JOB && !welcome.compact);
        assert(view_input(&welcome, &empty, BTN_ZR) == NO_JOB);
        assert(view_touch(&welcome, &empty, 690, 290) == NO_JOB && welcome.screen == CATALOG_SETTINGS);
        assert(view_input(&welcome, &empty, BTN_B) == NO_JOB && welcome.screen == CATALOG);
        assert(view_input(&welcome, &empty, BTN_X) == NO_JOB && welcome.screen == CATALOG_SETTINGS);
        assert(view_input(&welcome, &empty, BTN_DOWN) == NO_JOB && welcome.catalog_row == 1);
        assert(view_input(&welcome, &empty, BTN_A) == TOGGLE_CATALOG);
        assert(view_input(&welcome,&empty,BTN_ZL)==ONLY_CATALOG);
        assert(view_touch(&welcome,&empty,1100,60)==ONLY_CATALOG);
        welcome.catalogs_dirty=true;
        assert(view_input(&welcome,&empty,BTN_B)==APPLY_CATALOGS);
        assert(view_touch(&welcome, &empty, 1130, 187) == TOGGLE_CATALOG);
        assert(view_input(&welcome, &empty, BTN_Y) == NO_JOB);
        View browsing = {.settings = settings};
        assert(view_touch(&browsing, &store, 1130, 62) == NO_JOB && browsing.screen == CATALOG_SETTINGS);
        assert(view_input(&browsing, &store, BTN_B) == NO_JOB && browsing.screen == CATALOG);
        assert(view_input(&browsing,&store,BTN_X)==NO_JOB && browsing.screen==CATALOG_SETTINGS);
        browsing.settings.sd_enabled=!settings.sd_enabled;
        browsing.catalogs_dirty=browsing.failure=true;
        assert(view_touch(&browsing,&store,830,60)==NO_JOB && browsing.screen==CATALOG);
        assert(browsing.settings.sd_enabled==settings.sd_enabled && !browsing.catalogs_dirty && !browsing.failure);
        View settings_view = {.screen = SETTINGS, .settings = settings};
        assert(view_input(&settings_view, &store, BTN_A) == NO_JOB && settings_view.screen == CATALOG_SETTINGS);
        assert(view_touch(&settings_view, &store, 1130, 138) == TOGGLE_CATALOG);
        assert(view_input(&settings_view, &store, BTN_X) == ADD_CATALOG);
        assert(view_input(&settings_view, &store, BTN_Y) == EDIT_CATALOG);
        assert(view_input(&settings_view, &store, BTN_R) == NO_JOB && settings_view.screen == CONFIRM_REMOVE_CATALOG);
        assert(view_touch(&settings_view, &store, 730, 432) == NO_JOB && settings_view.screen == CATALOG_SETTINGS);
        assert(view_touch(&settings_view, &store, 660, 685) == NO_JOB && settings_view.screen == CONFIRM_REMOVE_CATALOG);
        assert(view_input(&settings_view, &store, BTN_A) == REMOVE_CATALOG && settings_view.screen == CATALOG_SETTINGS);
        assert(view_input(&settings_view, &store, BTN_DOWN) == NO_JOB);
        assert(view_input(&settings_view, &store, BTN_Y) == NO_JOB);
        assert(view_input(&settings_view, &store, BTN_B) == NO_JOB && settings_view.screen == SETTINGS);
        char address[RELEASE_URL_MAX];
        assert(store_catalog_address(STORE_COMMUNITY_CATALOG_URL, address));
        assert(!strcmp(address, STORE_COMMUNITY_CATALOG_URL));
        assert(store.count==4);
        assert(store_self_entry(&store)&&store_self_entry(&store)->package.kind==kind);
        for(unsigned i=0;i<store.count;++i)
            if(!strcmp(store.apps[i].package.id,"dual"))assert(store.apps[i].package.kind==kind);
#ifdef IZ_STORE_STANDALONE
        assert(view.count==3);
#else
        assert(view.count==4);
#endif
        unsigned all = view.count;
        queue_checks();
        navigation_checks(&store);
        assert(store_is_rollback("v1.0-12","1.0-9"));
        assert(store_is_rollback("1.0.1-switch2-12","1.0.1-switch2-9"));
        assert(!store_is_rollback("1.0.1-switch2-12","1.0.1-switch1-9"));
        assert(!store_is_rollback("1.0-beta","0.9-beta"));
        assert(view_focus_app(&view,&store,"iz2s-cheese"));
        assert(view_input(&view,&store,BTN_A) == NO_JOB && view.screen == DETAILS);
        assert(view_input(&view,&store,BTN_ZR)==NO_JOB && view.screen==DETAILS);
        assert(view_touch(&view,&store,600,570) == CHECK_STORE_UPDATE);
        view.screen = SETTINGS_RESULT;
        assert(view_input(&view,&store,BTN_B) == NO_JOB && view.screen == DETAILS);
        assert(view_input(&view,&store,BTN_B) == NO_JOB && view.screen == CATALOG);
        assert(view_input(&view,&store,BTN_ZR) == EDIT_SEARCH);
        assert(view_touch(&view,&store,900,60) == EDIT_SEARCH);
        assert(view_input(&view,&store,BTN_ZL) == NO_JOB && view.compact);
        assert(view_touch(&view,&store,300,685) == NO_JOB && !view.compact);
        assert(view_touch(&view,&store,300,685) == NO_JOB && view.compact);
        assert(view_touch(&view,&store,43,188) == NO_JOB && view.filter == 1);
        view_search(&view,&store,"  DuAl FiXTure EXamPle\t");
        assert(!strcmp(view.search,"DuAl FiXTure EXamPle") && view.count == 1);
        assert(!strcmp(store.apps[view.visible[0]].package.id,"dual"));
        assert(view_touch(&view,&store,43,188) == NO_JOB && view.count == 0);
        assert(view_touch(&view,&store,43,135) == NO_JOB && view.count == 1);
        view_search(&view,&store,"IZA-ONLY");
        assert(view.count == (kind == PACKAGE_NRO ? 0u : 1u));
        view_search(&view,&store,"no-such-app");
        assert(view.count == 0);
        assert(view_input(&view,&store,BTN_B) == NO_JOB && !view.search[0] && view.count == 0 && view.filter == 1);
        assert(view_touch(&view,&store,43,135) == NO_JOB && view.count == all);
        assert(view_focus_app(&view,&store,"dual"));
        view_search(&view,&store,"not-here");
        App swap = store.apps[0]; store.apps[0] = store.apps[1]; store.apps[1] = swap;
        assert(view_input(&view,&store,BTN_B) == NO_JOB && view.count == all);
        assert(!strcmp(store.apps[view.visible[view.cursor]].package.id,"dual"));
        swap = store.apps[0]; store.apps[0] = store.apps[1]; store.apps[1] = swap;
        view_filter(&view,&store);
        assert(view_focus_app(&view,&store,"dual") && !strcmp(store.apps[view.visible[view.cursor]].package.id,"dual"));
        assert(view_input(&view,&store,BTN_A)==NO_JOB && view.screen==DETAILS);
        assert(view_touch(&view,&store,900,687)==NO_JOB && view.screen==REPOSITORY);
        assert(view_input(&view,&store,BTN_B)==NO_JOB && view.screen==DETAILS);
        assert(view_touch(&view,&store,1000,435)==LOAD_VERSIONS && view.screen==VERSIONS);
        view.versions_loading=true;
        assert(view_touch(&view,&store,356,335)==CANCEL_DOWNLOAD);
        view.versions_loading=false;
        AppVersion entry={.package=store.apps[view.visible[view.cursor]].package,.catalog=true};
        view.versions=(VersionList){.items=&entry,.count=1};
        assert(view_touch(&view,&store,470,175)==NO_JOB && view.screen==CONFIRM_VERSION);
        assert(view_touch(&view,&store,660,410)==NO_JOB && view.screen==VERSIONS);
        assert(view_touch(&view,&store,470,175)==NO_JOB && view.screen==CONFIRM_VERSION);
        assert(view_touch(&view,&store,360,410)==INSTALL_VERSION && view.screen==DETAILS);
        view.versions=(VersionList){0};
        assert(view_input(&view,&store,BTN_B)==NO_JOB && view.screen==CATALOG);
        view.busy = view.cancellable = true;
        strcpy(view.download_title,"Example");
        assert(view_touch(&view,&store,670,475) == NO_JOB && view.minimized);
        assert(view_touch(&view,&store,600,625) == NO_JOB && !view.minimized);
        assert(view_touch(&view,&store,935,475) == CANCEL_DOWNLOAD);
        view.busy = false;
        assert(view_input(&view,&store,BTN_PLUS) == EXIT);
        uint32_t pixels[STORE_ICON_SIZE*STORE_ICON_SIZE];
        assert(store_read_artwork(&store,NULL)==4);
        assert(store_read_artwork_icon(&store,0,pixels)&&pixels[0]==0xff336699);
    }
    free(view.visible);store_clear(&store);return 0;
}
