/* Included by store.c. The registry points to existing per-app receipts.
 * Receipts remain authoritative for repair/removal and carry file ownership. */
typedef struct {
    char id[48], digest[65];
    bool iza;
} InstallRef;

struct Inventory {
    InstallRef *items;
    unsigned count;
    bool changed;
};

static bool inventory_path(const Store *store, char name[STORE_PATH]) {
    return path(name,"%s" STORE_DIR "/installed-%s.tsv",store->root,
#ifdef IZ_STORE_STANDALONE
                "nro"
#else
                "iza"
#endif
    );
}

static int inventory_find(const Inventory *inventory, const char *id, bool iza) {
    for (unsigned i=0;i<inventory->count;++i)
        if (inventory->items[i].iza==iza && !strcmp(inventory->items[i].id,id)) return (int)i;
    return -1;
}

static bool inventory_add(Inventory *inventory, const char *id, bool iza, const char *digest) {
    int index=inventory_find(inventory,id,iza);
    if (index<0) {
        size_t count=(size_t)inventory->count+1;
        if (count>UINT_MAX || count>SIZE_MAX/sizeof *inventory->items) return false;
        InstallRef *next=realloc(inventory->items,count*sizeof *next);
        if (!next) return false;
        inventory->items=next;
        index=(int)inventory->count++;
        next[index]=(InstallRef){.iza=iza};
        strcpy(next[index].id,id);
    }
    InstallRef *item=&inventory->items[index];
    if (strcmp(item->digest,digest)) {
        strcpy(item->digest,digest);
        inventory->changed=true;
    }
    return true;
}

static bool inventory_read(const Store *store, Inventory *inventory) {
    char name[STORE_PATH], line[768], *fields[3];
    if (!inventory_path(store,name)) return false;
    FILE *file=control_read(name);
    if (!file) return file_state(name)==ABSENT;
    unsigned number=0;
    int status;
    bool ok=true;
    while ((status=catalog_line(file,line,++number,true,NULL))==1) {
        if (!parts(line,fields,3) || !identifier(fields[0]) ||
            (strcmp(fields[1],"iza") && strcmp(fields[1],"nro")) || !hexadecimal(fields[2]) ||
            !inventory_add(inventory,fields[0],!strcmp(fields[1],"iza"),fields[2])) {
            ok=false;
            break;
        }
    }
    if (fclose(file)) ok=false;
    inventory->changed=false;
    return ok && status==0;
}

static bool inventory_write(const Store *store, const Inventory *inventory) {
    if (!inventory->changed) return true;
    char name[STORE_PATH], stage[STORE_PATH], directory[STORE_PATH];
    if (!inventory_path(store,name) || !path(stage,"%s.tmp",name) ||
        !path(directory,"%s" STORE_DIR,store->root) || !settings_folder(store->root,directory) ||
        !erase_regular(stage)) return false;
    FILE *file=open_new(stage);
    if (!file) return false;
    bool ok=true;
    for (unsigned i=0;ok && i<inventory->count;++i) {
        const InstallRef *item=&inventory->items[i];
        ok=fprintf(file,"%s\t%s\t%s\n",item->id,item->iza?"iza":"nro",item->digest)>0;
    }
    if (ok) ok=flush(file);
    if (fclose(file)) ok=false;
    if (ok) ok=control_publish(stage,name,directory);
    if (!ok) unlink(stage);
    return ok;
}

static bool inventory_record(const Store *store, const Package *package) {
    Inventory inventory={0};
    bool ok=inventory_read(store,&inventory) &&
        inventory_add(&inventory,package->id,package->kind==PACKAGE_IZM,package->files[0].digest) &&
        inventory_write(store,&inventory);
    free(inventory.items);
    return ok;
}

static void inventory_forget(const Store *store, const Package *package) {
    Inventory inventory={0};
    if (inventory_read(store,&inventory)) {
        int index=inventory_find(&inventory,package->id,package->kind==PACKAGE_IZM);
        if (index>=0) {
            inventory.items[index]=inventory.items[--inventory.count];
            inventory.changed=true;
            inventory_write(store,&inventory);
        }
    }
    free(inventory.items);
}

static bool receipt_path_matches(const char *directory, const char *active, const Package *recorded) {
    char resolved[STORE_PATH], logical[STORE_PATH];
    if (recorded->kind==PACKAGE_IZM) return true;
    return nro_target(recorded,logical) && bundle_target(directory,logical,resolved,false) &&
           !strcasecmp(active,resolved);
}

#ifndef IZ_STORE_MODULE
static bool scan_receipt_dir(const char *directory, const Package *wanted, const char *active, App *receipt) {
    DIR *dir=opendir(directory);
    if (!dir) return false;
    bool found=false;
    struct dirent *entry;
    while ((entry=readdir(dir))) {
        const char *name=entry->d_name;
        if (strlen(name)!=77 || strncmp(name,".izstore-",9) || strcmp(name+73,".tsv")) continue;
        char digest[65];
        memcpy(digest,name+9,64);
        digest[64]=0;
        App candidate;
        if (!read_saved_receipt(directory,wanted,digest,&candidate) ||
            !receipt_path_matches(directory,active,&candidate.package)) continue;
        if (found) { found=false; break; }
        *receipt=candidate;
        found=true;
    }
    closedir(dir);
    return found;
}
#endif

static bool saved_installation(const Store *store, const Inventory *index_cache, const char *directory, const Package *wanted,
                               const char *active, const struct stat *active_info, App *receipt) {
    struct stat st;
    bool exists=active_info!=NULL;
    if (active_info) st=*active_info;
    else {
        if (lstat(directory,&st) || !S_ISDIR(st.st_mode)) return false;
        exists=lstat(active,&st)==0;
        if (exists && !S_ISREG(st.st_mode)) return false;
        if (!exists && errno!=ENOENT) return false;
    }
    if (read_saved_receipt(directory,wanted,wanted->files[0].digest,receipt) &&
        receipt_path_matches(directory,active,&receipt->package) &&
        (!exists || (uint64_t)st.st_size==receipt->package.files[0].bytes)) return true;

    /* A catalog pass already owns the registry. Standalone actions still
     * read it afresh so a stale in-memory reference never controls a write. */
    Inventory inventory={0};
    if (!index_cache) {
        if (!inventory_read(store,&inventory)) { free(inventory.items); return false; }
        index_cache=&inventory;
    }
    int index=inventory_find(index_cache,wanted->id,wanted->kind==PACKAGE_IZM);
    bool found=index>=0 && read_saved_receipt(directory,wanted,index_cache->items[index].digest,receipt) &&
               receipt_path_matches(directory,active,&receipt->package) &&
               (!exists || (uint64_t)st.st_size==receipt->package.files[0].bytes);
    free(inventory.items);
#ifndef IZ_STORE_MODULE
    if (!found && !exists) found=scan_receipt_dir(directory,wanted,active,receipt);
#endif
    if (!found) memset(receipt,0,sizeof *receipt);
    return found;
}

static bool catalog_has_app(const Store *store, const char *id, bool iza) {
    for (unsigned i=0;i<store->count;++i)
        if ((store->apps[i].package.kind==PACKAGE_IZM)==iza &&
            !strcmp(store->apps[i].package.id,id)) return true;
    return false;
}

static void inventory_append_app(Store *store, const App *receipt, bool verify) {
    if (catalog_has_app(store,receipt->package.id,receipt->package.kind==PACKAGE_IZM) ||
        store->count>=UINT_MAX || (size_t)store->count+1>SIZE_MAX/sizeof *store->apps) return;
    App app=*receipt;
    app.receipt_only=true;
    app.catalog=LOCAL_CATALOG;
    app.icon=(int)store->count;
    refresh_app(store,NULL,&app,verify,NULL,NULL);
    if (app.state!=INSTALLED && app.state!=REPAIR_AVAILABLE) return;
    App *next=realloc(store->apps,((size_t)store->count+1)*sizeof *next);
    if (!next) return;
    store->apps=next;
    next[store->count++]=app;
}

static void learn_cached_installs(Store *store, Inventory *inventory, const Store *feed,
                                   bool registry_ok, const atomic_bool *cancel) {
    for (unsigned j=0;j<feed->count && !(cancel && atomic_load(cancel));++j) {
        App app=feed->apps[j], receipt={0};
        if (catalog_has_app(store,app.package.id,app.package.kind==PACKAGE_IZM)) continue;
        refresh_app(store,NULL,&app,true,&receipt,cancel);
        if (!receipt.package.count) continue;
        if (registry_ok) inventory_add(inventory,receipt.package.id,receipt.package.kind==PACKAGE_IZM,
                                       receipt.package.files[0].digest);
        inventory_append_app(store,&receipt,false);
    }
}

/* Before replacing cached catalogs, identify older managed executables
 * whose recorded digest differs from the version shown in the cache. */
void store_remember_legacy(const Store *store, const atomic_bool *cancel) {
    Inventory inventory={0};
    if (inventory_read(store,&inventory)) {
        for (unsigned i=0;i<store->count && !(cancel && atomic_load(cancel));++i) {
            App app=store->apps[i], receipt={0};
            bool iza=app.package.kind==PACKAGE_IZM;
            if (app.state!=EXTERNAL || inventory_find(&inventory,app.package.id,iza)>=0) continue;
            refresh_app(store,NULL,&app,true,&receipt,cancel);
            if (receipt.package.count)
                inventory_add(&inventory,receipt.package.id,iza,receipt.package.files[0].digest);
        }
        inventory_write(store,&inventory);
    }
    free(inventory.items);
}

void store_inventory(Store *store, bool verify, const atomic_bool *cancel) {
    Inventory inventory={0};
    bool registry_ok=inventory_read(store,&inventory);
    if (!registry_ok) inventory.count=0;
    for (unsigned i=0;i<store->count && !(cancel && atomic_load(cancel));++i) {
        App receipt={0};
        refresh_app(store,&inventory,&store->apps[i],verify,&receipt,cancel);
        if (registry_ok && receipt.package.count)
            inventory_add(&inventory,receipt.package.id,receipt.package.kind==PACKAGE_IZM,
                          receipt.package.files[0].digest);
    }
    /* Legacy disabled feeds still identify installations on hosted launchers. */
    if (verify) {
        StoreSettings settings;
        store_settings_read(store->root,&settings);
        for (unsigned i=0;i<settings.count && !(cancel && atomic_load(cancel));++i) {
            if (settings.sources[i].enabled) continue;
            Store feed={0};
            cached_list(&feed,store->root,settings.sources[i].url);
            learn_cached_installs(store,&inventory,&feed,registry_ok,cancel);
            store_clear(&feed);
        }
        if (!settings.sd_enabled && !(cancel && atomic_load(cancel))) {
            Store feed={0};
            char catalog[STORE_PATH], ignored[STORE_MESSAGE];
            if (path(catalog,"%s%s/catalog.tsv",store->root,local_catalog_dir(store->root)) &&
                load_local_list(&feed,catalog,ignored))
                learn_cached_installs(store,&inventory,&feed,registry_ok,cancel);
            store_clear(&feed);
        }
    }
#ifndef IZ_STORE_MODULE
    char base[STORE_PATH];
    DIR *dir=verify && path(base,"%s" INSTALL_DIR,store->root) ? opendir(base) : NULL;
    if (dir) {
        struct dirent *entry;
        while (!(cancel && atomic_load(cancel)) && (entry=readdir(dir))) {
            const char *id=entry->d_name;
            if (!identifier(id) || !strcmp(id,"iz2s-cheese")) continue;
            Package wanted={.kind=PACKAGE_NRO};
            strcpy(wanted.id,id);
#ifdef IZ_STORE_STANDALONE
            const unsigned editions=1;
#else
            const unsigned editions=2;
#endif
            for (unsigned pass=0;pass<editions;++pass) {
                wanted.kind=pass ? PACKAGE_IZM : PACKAGE_NRO;
                if (catalog_has_app(store,id,wanted.kind==PACKAGE_IZM)) continue;
                char home[STORE_PATH], active[STORE_PATH], backup[STORE_PATH];
                module_paths(store,&wanted,home,active,backup);
                App receipt;
                if (bundle_recover(home) && installed_path(home,&wanted,active) &&
                    recover(home,active,backup,&wanted) &&
                    (verify_receipt(home,&wanted,active,&receipt,cancel) ||
                     (file_state(active)==ABSENT && scan_receipt_dir(home,&wanted,active,&receipt)))) {
                    inventory_add(&inventory,id,wanted.kind==PACKAGE_IZM,receipt.package.files[0].digest);
                    inventory_append_app(store,&receipt,false);
                    break;
                }
            }
        }
    }
    if (dir) closedir(dir);
#endif
    for (unsigned i=0;i<inventory.count && !(cancel && atomic_load(cancel));++i) {
        const InstallRef *item=&inventory.items[i];
        if (catalog_has_app(store,item->id,item->iza) || !strcmp(item->id,"iz2s-cheese")) continue;
        Package wanted={.kind=item->iza?PACKAGE_IZM:PACKAGE_NRO};
        strcpy(wanted.id,item->id);
        char directory[STORE_PATH], active[STORE_PATH], backup[STORE_PATH];
        module_paths(store,&wanted,directory,active,backup);
        App receipt;
        if (read_saved_receipt(directory,&wanted,item->digest,&receipt))
            inventory_append_app(store,&receipt,verify);
    }
    if (registry_ok) inventory_write(store,&inventory);
    free(inventory.items);
}
