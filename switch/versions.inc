/* Included by store.c to share its GitHub JSON reader and package checks. */

bool store_is_rollback(const char *installed, const char *target) {
    return installed[0] && compare_versions(installed,target)==NEWER_INSTALLED;
}

static bool same_version_kind(PackageKind a, PackageKind b) {
    return a==b || (a==PACKAGE_NRO && b==PACKAGE_ZIP_NRO) ||
                   (b==PACKAGE_NRO && a==PACKAGE_ZIP_NRO);
}

static bool same_version_source(const App *app, const App *other) {
    const Package *a=&app->package, *b=&other->package;
    if (!same_version_kind(a->kind,b->kind) || strcmp(a->id,b->id) || !strcmp(a->version,b->version)) return false;
    if (!a->release_url[0] || !b->release_url[0]) return app->catalog==other->catalog;
    const char *end=strstr(a->release_url,"/releases/download/");
    if (!end) return false;
    size_t n=(size_t)(end-a->release_url)+strlen("/releases/download/");
    return !strncasecmp(a->release_url,b->release_url,n);
}

bool store_has_versions(const Store *store, const App *app) {
    if (app->receipt_only || is_store_entry(&app->package) || app->state==EXTERNAL ||
        app->state==UNAVAILABLE || app->package.kind==PACKAGE_IZM_NRO) return false;
    if (app->package.release_url[0]) return github_release_url(app->package.release_url,NULL);
    for (unsigned i=0;i<store->alternative_count;++i)
        if (same_version_source(app,&store->alternatives[i])) return true;
    return false;
}

void store_versions_clear(VersionList *list) {
    free(list->items);
    *list=(VersionList){0};
}

static bool add_version(VersionList *list, const Package *package, bool catalog, bool preview) {
    unsigned slot=list->count;
    for (unsigned i=0;i<list->count;++i) {
        const AppVersion *row=&list->items[i];
        if (!strcmp(row->package.version,package->version) ||
            (package->release_url[0] && !strcmp(row->package.release_url,package->release_url))) return true;
        if (slot==list->count && (row->preview!=preview ? row->preview :
            compare_versions(row->package.version,package->version)==UPDATE_AVAILABLE)) slot=i;
    }
    if (list->count==list->capacity) {
        size_t capacity=list->capacity ? (size_t)list->capacity*2 : 4;
        if (capacity>UINT_MAX || capacity>SIZE_MAX/sizeof(AppVersion)) return false;
        AppVersion *next=realloc(list->items,capacity*sizeof *next);
        if (!next) return false;
        list->items=next;
        list->capacity=(unsigned)capacity;
    }
    AppVersion *items=list->items;
    memmove(items+slot+1,items+slot,(list->count-slot)*sizeof *items);
    items[slot]=(AppVersion){.package=*package,.preview=preview,.catalog=catalog};
    ++list->count;
    return true;
}

static const char *skip_version_prefix(const char *version) {
    if ((*version=='v' || *version=='V') && version[1]>='0' && version[1]<='9') return version+1;
    return version;
}

/* Preserve a platform prefix when it is part of the catalog version. */
static bool version_from_tag(const Package *base, const char *tag, char version[24]) {
    const char *start=strstr(base->release_url,"/releases/download/")+strlen("/releases/download/");
    size_t n=strcspn(start,"/");
    if (n==strlen(tag) && !strncmp(start,tag,n)) return field(version,24,base->version);
    const char *value=skip_version_prefix(tag);
    const char *number=skip_version_prefix(base->version);
    size_t digits=strlen(number);
    if (digits<n && !strncmp(start+n-digits,number,digits)) {
        /* Keep release channels such as nx2-v1.2 separate from nx1-v1.2. */
        size_t prefix=n-digits;
        if (prefix>1 && strncmp(start,tag,prefix)) return false;
        if (!strncmp(start,tag,prefix)) value=tag+prefix;
    }
    return field(version,24,value);
}

/* Match the exact variant in the feed. Cemu and PKForge, for example, each
 * publish several NROs. Only substitute the version portion of an asset name. */
static bool substitute_number(const char *name, const char *original, const char *from, const char *to) {
    const char *position=strstr(original,from);
    if (!position || !*from || !*to) return false;
    size_t prefix=(size_t)(position-original);
    if (prefix && !strchr("-_.vV",position[-1])) return false;
    const char *tail=position+strlen(from);
    if (*tail>='0' && *tail<='9') return false;
    return !strncasecmp(name,original,prefix) && !strncasecmp(name+prefix,to,strlen(to)) &&
           !strcasecmp(name+prefix+strlen(to),tail);
}

static void compact_number(char out[24], const char *version) {
    while (*version) {
        if (*version!='.') *out++=*version;
        ++version;
    }
    *out=0;
}

static bool versioned_name(const char *name, const char *original, const char *from, const char *to) {
    if (!strcasecmp(name,original)) return true;
    if (substitute_number(name,original,from,to)) return true;
    /* Some releases use names like game-v045.nro for v0.4.5. Preserve
     * hardware numbers in names like app-nx2.nro. */
    if (!numeric_version(from) || !numeric_version(to) || !strchr(from,'.')) return false;
    char old[24], next[24];
    compact_number(old,from);
    compact_number(next,to);
    const char *digits=strstr(original,old);
    return digits && digits>original && (digits[-1]=='v' || digits[-1]=='V') &&
           substitute_number(name,original,old,next);
}

static bool asset_record(Json asset, const char *url, PackageFile *file) {
    Json size=json_member(asset,"size");
    char digest[80], link[RELEASE_URL_MAX];
    if (!size.begin || size.end==size.begin || size.end-size.begin>10 ||
        !json_text(json_member(asset,"digest"),digest,sizeof digest) ||
        strncmp(digest,"sha256:",7) || !hexadecimal(digest+7) ||
        !json_text(json_member(asset,"browser_download_url"),link,sizeof link) ||
        strcmp(link,url) || !github_release_url(link,NULL)) return false;
    for (const char *p=size.begin;p<size.end;++p)
        if (*p<'0' || *p>'9') return false;
    file->bytes=strtoull(size.begin,NULL,10);
    strcpy(file->digest,digest+7);
    return file->bytes && file->bytes<=RELEASE_MAX_FILE_BYTES;
}

static bool json_boolean(Json field, bool *value) {
    if (!field.begin) return false;
    if (field.end-field.begin==4 && !memcmp(field.begin,"true",4)) *value=true;
    else if (field.end-field.begin==5 && !memcmp(field.begin,"false",5)) *value=false;
    else return false;
    return true;
}

/* Keep an explicit versioned SD wrapper in sync with a chosen GitHub
 * release, without changing the selected platform or executable name. */
static bool update_sd_wrapper(const Package *base, Package *result) {
    const char *member=base->zip_member, *slash=strchr(member,'/');
    if (!slash || strncmp(slash,"/sdcard/switch/",15)) return true;
    const char *old=skip_version_prefix(base->version);
    size_t n=strlen(old);
    if (!n || (size_t)(slash-member)<=n || strncmp(slash-n,old,n) ||
        !strchr("-_.vV",slash[-(int)n-1])) return true;
    int length=snprintf(result->zip_member,sizeof result->zip_member,"%.*s%s%s",
                        (int)(slash-n-member),member,skip_version_prefix(result->version),slash);
    return length>0 && (size_t)length<sizeof result->zip_member && zip_safe_path(result->zip_member);
}

/* The enclosing JSON document is validated before visiting array members. */
static bool next_object(Json *array, Json *item) {
    const char *start=json_space(array->begin,array->end);
    if (start==array->end || *start!='{') return false;
    const char *end=json_end(start,array->end,0);
    if (!end) return false;
    *item=(Json){start,end};
    array->begin=json_space(end,array->end);
    if (array->begin<array->end && *array->begin==',') ++array->begin;
    return true;
}

static bool app_release(Json release, const Package *base, Package *result, bool *preview) {
    char tag[96], version[24];
    bool draft;
    Json assets=json_member(release,"assets");
    if (!json_boolean(json_member(release,"draft"),&draft) || draft ||
        !json_boolean(json_member(release,"prerelease"),preview) ||
        !json_text(json_member(release,"tag_name"),tag,sizeof tag) ||
        !version_from_tag(base,tag,version) || !assets.begin || *assets.begin!='[') return false;
    ++assets.begin;
    const char *original=strrchr(base->release_url,'/')+1;
    const char *tag_start=strstr(base->release_url,"/releases/download/")+strlen("/releases/download/");
    *result=*base;
    strcpy(result->version,version);
    result->count=1;
    result->owned=0;
    bool found=false;
    Json asset;
    while (next_object(&assets,&asset)) {
        char name[RELEASE_URL_MAX], url[RELEASE_URL_MAX];
        if (!json_text(json_member(asset,"name"),name,sizeof name)) continue;
        bool main=versioned_name(name,original,skip_version_prefix(base->version),skip_version_prefix(version));
        bool companion=base->kind==PACKAGE_IZM && strlen(name)==77 &&
                       !strncmp(name,"asset-",6) && !strcmp(name+70,".izdata");
        if (!main && !companion) continue;
        int length=snprintf(url,sizeof url,"%.*s%s/%s",(int)(tag_start-base->release_url),base->release_url,tag,name);
        PackageFile file={0};
        if (length<0 || length>=(int)sizeof url || !asset_record(asset,url,&file)) return false;
        if (companion) {
            if (result->count==STORE_MAX_FILES || strncmp(name+6,file.digest,64)) return false;
            for (unsigned i=1;i<result->count;++i)
                if (!strcmp(result->files[i].name,name)) return false;
            strcpy(file.name,name);
            result->files[result->count++]=file;
            continue;
        }
        if (found) return false;
        found=true;
        strcpy(result->release_url,url);
        if (base->kind==PACKAGE_ZIP_NRO) {
            if (!update_sd_wrapper(base,result)) return false;
            result->zip_bytes=file.bytes;
            strcpy(result->zip_digest,file.digest);
            /* The verified archive binds the member. Its own digest and size
             * are recorded during extraction, before the transaction commits. */
            result->files[0].bytes=0;
            result->files[0].digest[0]=0;
        } else {
            strcpy(file.name,base->files[0].name);
            result->files[0]=file;
        }
    }
    const char *tail=json_space(assets.begin,assets.end);
    return found && tail<assets.end && *tail==']';
}

static bool read_publisher_json(const Package *base, unsigned page, ReleaseBuffer *buffer,
                                const atomic_bool *cancel, char *out) {
    buffer->capacity=RELEASE_PAGE_BYTES;
    buffer->data=malloc(buffer->capacity+1);
    if (!buffer->data) return message(out,"Not enough memory to load GitHub releases.");
    out[0]=0;
    if (!github_app_releases(base->release_url,page,release_sink,buffer,cancel,out)) {
        if (!out[0]) message(out,"Could not download GitHub releases.");
        return false;
    }
    buffer->data[buffer->bytes]=0;
    const char *end=buffer->data+buffer->bytes;
    const char *after=json_end(buffer->data,end,0);
    if (!after || json_space(after,end)!=end) return message(out,"GitHub returned incomplete release information.");
    Json root={json_space(buffer->data,end),after};
    if (*root.begin!=(page ? '[' : '{')) return message(out,"Unexpected GitHub release data.");
    if (page) {
        Json item;
        ++root.begin;
        unsigned count=0;
        while (next_object(&root,&item))
            if (++count>RELEASE_PAGE_SIZE) return message(out,"Too many releases on this page.");
        const char *tail=json_space(root.begin,root.end);
        if (tail==root.end || *tail!=']') return message(out,"Incomplete GitHub release list.");
    }
    return true;
}

static bool latest_package(Package *package, const atomic_bool *cancel) {
    if (!package->release_url[0]) return true;
    ReleaseBuffer buffer={0};
    char error[STORE_MESSAGE];
    bool ok=read_publisher_json(package,0,&buffer,cancel,error);
    if (!ok) { free(buffer.data); return false; }
    Json release={buffer.data,buffer.data+buffer.bytes};
    Package candidate;
    bool preview;
    ok=app_release(release,package,&candidate,&preview) && !preview;
    bool different_edition=!ok && json_member(release,"assets").begin && json_member(release,"tag_name").begin;
    free(buffer.data);
    if (ok) {
        /* Do not replace a pinned catalog hash for a republished tag. */
        if (strcmp(candidate.release_url,package->release_url) &&
            compare_versions(package->version,candidate.version)==UPDATE_AVAILABLE) *package=candidate;
        return true;
    }
    /* Some publishers alternate platforms in their releases. Try just one
     * history page, and never retry a failed network request automatically. */
    if (!different_edition || (cancel && atomic_load(cancel))) return false;
    buffer=(ReleaseBuffer){0};
    if (read_publisher_json(package,1,&buffer,cancel,error)) {
        const char *end=buffer.data+buffer.bytes;
        Json page={json_space(buffer.data,end)+1,end}, item;
        Package best=*package;
        while (!(cancel && atomic_load(cancel)) && next_object(&page,&item)) {
            if (!app_release(item,package,&candidate,&preview) || preview) continue;
            ok=true;
            if (compare_versions(best.version,candidate.version)==UPDATE_AVAILABLE) best=candidate;
        }
        *package=best;
    }
    free(buffer.data);
    return ok;
}

bool store_versions(const Store *store, const App *app, VersionList *list, unsigned page,
                    const atomic_bool *cancel, char out[STORE_MESSAGE]) {
    if (!store_has_versions(store,app) || !page) return message(out,"Versions are unavailable for this app.");
    list->notice[0]=out[0]=0;
    if (page==1) {
        store_versions_clear(list);
        if (!add_version(list,&app->package,true,false)) return message(out,"Not enough memory for versions.");
        for (unsigned i=0;i<store->alternative_count;++i) {
            App *other=&store->alternatives[i];
            if (same_version_source(app,other) && !add_version(list,&other->package,true,false))
                return message(out,"Not enough memory for catalog versions.");
        }
    }
    if (!app->package.release_url[0]) return true;
    ReleaseBuffer buffer={0};
    bool ok=read_publisher_json(&app->package,page,&buffer,cancel,list->notice);
    unsigned rows=0;
    if (ok) {
        Json releases={json_space(buffer.data,buffer.data+buffer.bytes),buffer.data+buffer.bytes}, item;
        if (*releases.begin!='[') ok=message(list->notice,"Could not read the GitHub release list.");
        else ++releases.begin;
        while (ok && next_object(&releases,&item)) {
            if (cancel && atomic_load(cancel)) break;
            ++rows;
            Package candidate;
            bool preview;
            if (app_release(item,&app->package,&candidate,&preview) && !add_version(list,&candidate,false,preview))
                ok=message(list->notice,"Not enough memory for more releases.");
        }
    }
    free(buffer.data);
    if (cancel && atomic_load(cancel)) return message(out,"Version check cancelled.");
    list->next_page=ok ? (rows==RELEASE_PAGE_SIZE ? page+1 : 0) : page;
    if (ok && list->count==1 && !list->next_page)
        strcpy(list->notice,"Only the catalog build is available for this app.");
    return true;
}
