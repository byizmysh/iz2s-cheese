/* Included by store.c to share its SD transaction, receipt and checksum routines. */
typedef struct {
    char name[257], digest[65];
} Resource;
typedef struct { Resource *rows; unsigned count, capacity; } Resources;
typedef struct {
    const char *live, *launcher, *old_launcher;
    FILE *plan;
    unsigned changes, preserved;
    Resources before, after;
    PackageFile *executable;
    Progress progress;
} Bundle;

static int resource_order(const void *a, const void *b) {
    return compare_file_names(((const Resource *)a)->name, ((const Resource *)b)->name, true);
}
static Resource *resource_find(Resources *list, const char *name) {
    unsigned lo=0, hi=list->count;
    while (lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        int cmp=compare_file_names(name,list->rows[mid].name,true);
        if (!cmp) return &list->rows[mid];
        if (cmp<0) hi=mid; else lo=mid+1;
    }
    return NULL;
}
static bool resource_add(Resources *list, const char *name, const char *digest) {
    if (list->count==list->capacity) {
        unsigned cap=list->capacity ? 2*list->capacity : 16;
        if (cap>32768) return false;
        Resource *rows=realloc(list->rows,cap*sizeof *rows);
        if (!rows) return false;
        list->rows=rows; list->capacity=cap;
    }
    Resource *row=&list->rows[list->count++];
    strcpy(row->name,name); strcpy(row->digest,digest);
    return true;
}

static bool resource_manifest(const char *name, const char *launcher, Resources *resources, bool writing) {
    FILE *f=writing ? open_new(name) : fopen(name,"rb");
    if (!f) return false;
    bool ok=true;
    if (writing) {
        for (unsigned i=0;ok && i<resources->count;++i) {
            const Resource *r=&resources->rows[i];
            ok=fprintf(f,"%s\t%s\n",r->digest,r->name)>0;
        }
        ok=ok && flush(f);
    } else {
        char line[768], *fields[2];
        while (ok && fgets(line,sizeof line,f)) {
            ok=trim_line(line) && parts(line,fields,2) && hexadecimal(fields[0]) &&
               strcasecmp(fields[1],launcher) &&
               (*fields[1]=='/' ? zip_sd_path(fields[1]+1) : zip_resource_path(fields[1],launcher)) &&
               resource_add(resources,fields[1],fields[0]);
        }
        ok=ok && feof(f) && !ferror(f);
        if (resources->count) qsort(resources->rows,resources->count,sizeof(Resource),resource_order);
        for (unsigned i=1;ok && i<resources->count;++i)
            ok=resource_order(&resources->rows[i-1],&resources->rows[i])!=0;
    }
    return fclose(f)==0 && ok;
}

static bool zip_resources_missing(const char *directory, const Package *package, const atomic_bool *cancel) {
    char launcher[STORE_PATH], manifest[STORE_PATH];
    Resources resources={0};
    bool complete=nro_target(package,launcher) && path(manifest,"%s/.izstore-resources.tsv",directory) &&
                  file_state(manifest)==REGULAR && resource_manifest(manifest,launcher,&resources,false);
    for (unsigned i=0;complete && i<resources.count;++i) {
        if (cancel && atomic_load(cancel)) break;
        char target[STORE_PATH];
        complete=bundle_target(directory,resources.rows[i].name,target,false) && file_state(target)==REGULAR;
    }
    free(resources.rows);
    return !complete;
}

static bool resource_hash(const char *name, uint64_t size, char digest[65], Progress progress) {
    if (!size) {
        strcpy(digest,"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        return true;
    }
    progress.report=NULL;
    return transfer(name,NULL,size,digest,progress,0,0);
}

static bool erase_regular(const char *name) {
    FileState state=file_state(name);
    return state==ABSENT || (state==REGULAR && unlink(name)==0);
}

static bool change_path(char name[STORE_PATH], const char *live, unsigned index, const char *ext) {
    return path(name,"%s/.izstore-z%u.%s",live,index,ext);
}

/* Stage all files before publishing. Retain the staged names until rollback
 * itself is committed, so a reset during cleanup cannot restart the rollback. */
typedef enum { ZIP_CLEAN_PLAN, ZIP_ROLLBACK, ZIP_CLEAN_DONE, ZIP_PUBLISH } ZipPhase;

static bool run_plan(const char *live, const char *journal, ZipPhase phase, Progress progress) {
    FILE *f=fopen(journal,"rb");
    if (!f) return false;
    bool ok=true;
    unsigned index=0;
    char line[768];
    while (ok && fgets(line,sizeof line,f)) {
        if (!trim_line(line)) { ok=phase==ZIP_CLEAN_PLAN && feof(f); break; }
        if (strlen(line)<4 || (line[0]!='0' && line[0]!='1') ||
            (line[1]!='+' && line[1]!='-') || line[2]!='\t') { ok=false; break; }
        bool existed=line[0]=='1', put=line[1]=='+';
        char stage[STORE_PATH], backup[STORE_PATH];
        ok=change_path(stage,live,index,"tmp") && change_path(backup,live,index,"bak");
        ++index;
        if (!ok) break;
        if (phase==ZIP_CLEAN_PLAN || phase==ZIP_CLEAN_DONE) {
            /* The destination may be blocked or gone. Cleanup owns only the temporary files. */
            ok=erase_regular(stage) && erase_regular(backup);
            continue;
        }
        char target[STORE_PATH];
        if (!bundle_target(live,line+3,target,false)) { ok=false; break; }
        if (phase==ZIP_PUBLISH) {
            if (cancelled(progress)) { ok=false; break; }
            ok=file_state(backup)==ABSENT && (existed ? rename(target,backup)==0 : file_state(target)==ABSENT);
            if (ok && put) ok=rename(stage,target)==0;
        } else if (file_state(backup)==REGULAR) {
            ok=erase_regular(target) && rename(backup,target)==0;
        } else if (!existed && put && file_state(stage)==ABSENT) {
            FileState state=file_state(target);
            ok=state==ABSENT || (state==REGULAR && rename(target,stage)==0);
        }
    }
    ok=ok && !ferror(f);
    return fclose(f)==0 && ok;
}

static bool bundle_recover_state(const char *live, bool *verify, bool *missing) {
    struct stat st;
    if (lstat(live,&st)) {
        if (missing) *missing=errno==ENOENT;
        return errno==ENOENT;
    }
    if (!S_ISDIR(st.st_mode)) return false;
    char plan[STORE_PATH], apply[STORE_PATH], done[STORE_PATH], name[STORE_PATH];
    if (!path(plan,"%s/.izstore-zip.plan",live) || !path(apply,"%s/.izstore-zip.apply",live) ||
        !path(done,"%s/.izstore-zip.done",live)) return false;
    FileState in_progress=file_state(apply);
    if (in_progress!=ABSENT) {
        if (in_progress!=REGULAR || file_state(plan)!=ABSENT ||
            !run_plan(live,apply,ZIP_ROLLBACK,(Progress){0}) || !commit(live) ||
            rename(apply,plan) || !commit(live)) return false;
    }
    const char *journal=file_state(done)!=ABSENT ? done : plan;
    FileState state=file_state(journal);
    if (state==ABSENT) return true;
    /* A completed rename may precede the global installed-list write. */
    if (verify) *verify=true;
    if (state!=REGULAR || !run_plan(live,journal,journal==done ? ZIP_CLEAN_DONE : ZIP_CLEAN_PLAN,(Progress){0}))
        return false;
    return path(name,"%s/.izstore-member.tmp",live) && erase_regular(name) &&
           path(name,"%s/.izstore-zip.download",live) && erase_regular(name) &&
           path(name,"%s/.izstore-zip.launcher",live) && erase_regular(name) &&
           commit(live) && !unlink(journal) && commit(live);
}

static bool queue_change(Bundle *b, const char *relative, const char *scratch) {
    char target[STORE_PATH], stage[STORE_PATH], backup[STORE_PATH];
    if (!bundle_target(b->live,relative,target,true) ||
        !change_path(stage,b->live,b->changes,"tmp") || !change_path(backup,b->live,b->changes,"bak") ||
        file_state(stage)!=ABSENT || file_state(backup)!=ABSENT) return false;
    FileState state=file_state(target);
    if (state==OTHER || fprintf(b->plan,"%c%c\t%s\n",state==REGULAR?'1':'0',scratch?'+':'-',relative)<0 ||
        !flush(b->plan)) return false;
    ++b->changes;
    return !scratch || rename(scratch,stage)==0;
}

static bool unpack_space(uint64_t size, unsigned files, void *context, char *out) {
    const Bundle *bundle=context;
    return check_space(bundle->live,size,files,out);
}

static bool unpack_data(ZipReader *reader, const ZipEntry *entry, const char *scratch,
                        Progress progress, bool replay, char digest[65], char *out) {
    FILE *f=scratch ? open_new(scratch) : NULL;
    if (scratch && !f) return message(out,"Could not create a temporary ZIP file on SD.");
    DownloadStage transfer = {.output=f,.remaining=entry->bytes};
    bool hashing = hash_open(&transfer.hash);
    bool ok = hashing && zip_extract(reader,entry,stage_write,&transfer,replay);
    if (hashing && !hash_hex(&transfer.hash,digest)) ok=false;
    if (ok && f) ok=flush(f);
    if (f && fclose(f)) ok=false;
    if (!ok) {
        if (cancelled(progress)) return message(out,"Installation cancelled.");
        if (transfer.write_failed) return message(out,"Could not write the extracted file to SD. Check free space.");
        if (!hashing || transfer.hash_failed) return message(out,"Could not verify the extracted file.");
        snprintf(out,STORE_MESSAGE,"ZIP extraction failed at %.96s. Check the archive and SD card.",entry->name);
    }
    return ok;
}

static bool unpack_entry(ZipReader *reader, const ZipEntry *entry, void *ctx, char *out) {
    Bundle *b=ctx;
    char dest[STORE_PATH], scratch[STORE_PATH], digest[65];
    if (!entry->launcher && (!strcasecmp(entry->name,b->old_launcher) ||
        (*entry->name!='/' && !zip_resource_path(entry->name,b->launcher))))
        return message(out,"Resource conflicts with the installed executable or store metadata.");
    if (!bundle_target(b->live,entry->name,dest,true) ||
        !path(scratch,"%s/.izstore-member.tmp",b->live)) return message(out,"Could not create ZIP resource folders.");
    if (entry->directory) return folder(dest) || message(out,"Conflicting directory in ZIP.");
    struct stat st;
    bool present=!entry->launcher && lstat(dest,&st)==0;
    if (!entry->launcher && !present && errno!=ENOENT)
        return message(out,"Could not inspect an existing ZIP resource on SD.");
    Resource *old=present ? resource_find(&b->before,entry->name) : NULL;
    char current[65]={0};
    if (present) {
        if (!S_ISREG(st.st_mode)) return message(out,"ZIP file conflicts with a directory or link.");
        uint64_t size=(uint64_t)st.st_size;
        if ((old || size==entry->bytes) && size<=RELEASE_MAX_FILE_BYTES &&
            !resource_hash(dest,size,current,b->progress))
            return message(out,"Could not verify an existing ZIP resource on SD.");
    }
    bool edited=old && strcmp(current,old->digest);
    bool preserved=present && (!old || edited);
    /* Same-sized resources often survive many releases. Verify without
     * staging first, then replay only if the verified contents differ. */
    bool compare=old && !edited && (uint64_t)st.st_size==entry->bytes;
    if (!unpack_data(reader,entry,preserved || compare ? NULL : scratch,b->progress,false,digest,out))
        return false;
    if (compare && strcmp(current,digest)) {
        char staged[65];
        if (!unpack_data(reader,entry,scratch,b->progress,true,staged,out)) return false;
        if (strcmp(staged,digest)) return message(out,"ZIP changed while extracting a resource.");
    }
    if (entry->launcher) {
        /* Validate and queue the NRO last, after all resources are ready. */
        PackageFile *file=b->executable;
        if (!file->bytes && !file->digest[0]) {
            /* Only a GitHub release with a verified ZIP can omit the inner hash. */
            file->bytes=entry->bytes;
            strcpy(file->digest,digest);
        } else if (strcmp(digest,file->digest)) return message(out,"The extracted NRO failed its SHA-256 check.");
        char launcher[STORE_PATH];
        return path(launcher,"%s/.izstore-zip.launcher",b->live) && rename(scratch,launcher)==0;
    }
    if (present && !old) {
        if (strcmp(current,digest)) ++b->preserved;
        return true;
    }
    /* The receipt owns the last installed digest, even after a local edit. */
    if (!resource_add(&b->after,entry->name,edited ? old->digest : digest))
        return message(out,"Could not track the ZIP resources in memory.");
    if (edited || (compare && !strcmp(current,digest))) return true;
    return queue_change(b,entry->name,scratch);
}

static bool remove_obsolete(Bundle *b) {
    for (unsigned i=0;i<b->before.count;++i) {
        Resource *r=&b->before.rows[i];
        if (resource_find(&b->after,r->name)) continue;
        char target[STORE_PATH], digest[65];
        struct stat st;
        if (!bundle_target(b->live,r->name,target,false)) return false;
        if (lstat(target,&st)) { if (errno==ENOENT) continue; return false; }
        if (!S_ISREG(st.st_mode) || (uint64_t)st.st_size>RELEASE_MAX_FILE_BYTES) continue;
        if (!resource_hash(target,(uint64_t)st.st_size,digest,b->progress)) return false;
        if (!strcmp(r->digest,digest) && !queue_change(b,r->name,NULL)) return false;
    }
    return true;
}

static bool bundle_apply(const Store *store, Package *p, const Package *previous, const char *live,
                         const char *active, Progress progress, bool remove, char *out) {
    char plan[STORE_PATH], apply[STORE_PATH], done[STORE_PATH], manifest[STORE_PATH], scratch[STORE_PATH],
         archive[STORE_PATH], staged[STORE_PATH], source[STORE_PATH];
    char launch[STORE_PATH], prior_launch[STORE_PATH]="", dest[STORE_PATH];
    if (!nro_target(p,launch)) return message(out,"Invalid NRO destination.");
    if (previous->count && (!nro_target(previous,prior_launch) ||
        !bundle_target(live,prior_launch,dest,false) || strcasecmp(dest,active)))
        return message(out,"The saved NRO path differs from its installation receipt.");
    bool moved=false;
    if (!remove && !legacy_zip_update(p,previous) &&
        (!bundle_target(live,launch,dest,false) ||
         ((!previous->count || strcasecmp(prior_launch,launch)) && file_state(dest)!=ABSENT)))
        return message(out,"The new NRO path is blocked or already belongs to another installation.");
    Bundle b={.live=live,.launcher=launch,.old_launcher=prior_launch,.executable=&p->files[0],.progress=progress};
    if (!path(plan,"%s/.izstore-zip.plan",live) || !path(apply,"%s/.izstore-zip.apply",live) ||
        !path(done,"%s/.izstore-zip.done",live) || !path(manifest,"%s/.izstore-resources.tsv",live) ||
        !path(scratch,"%s/.izstore-member.tmp",live) || !path(archive,"%s/.izstore-zip.download",live) ||
        !path(staged,"%s/.izstore-zip.launcher",live) || !(b.plan=open_new(plan)))
        return message(out,"Could not start the installation on SD. Check free space.");
    bool zipped=p->kind==PACKAGE_ZIP_NRO, had_zip=previous->kind==PACKAGE_ZIP_NRO;
    bool ok=flush(b.plan) && commit(live);
    out[0]=0;
    if (ok && had_zip && file_state(manifest)!=ABSENT)
        ok=resource_manifest(manifest,prior_launch,&b.before,false) || message(out,"Invalid installed ZIP manifest.");
    if (ok && !remove) {
        PackageFile zip={.bytes=p->zip_bytes};
        strcpy(zip.name,"package.zip"); strcpy(zip.digest,p->zip_digest);
        const PackageFile *file=zipped ? &zip : &p->files[0];
        const char *target=zipped ? archive : staged;
        uint64_t total=file->bytes*(zipped?2:1);
        ok=check_space(live,file->bytes,1,out);
        if (ok && p->release_url[0]) ok=stage_url(p->release_url,file,target,progress,0,total,out);
        else if (ok) ok=path(source,"%s" STORE_DIR "/payloads/%s/%s/%s",store->root,p->id,p->files[0].digest,file->name) &&
                (stage_file(source,target,file,progress,0,total) ||
                 message(out,"The local package is missing, damaged, or SD is full."));
        if (ok && legacy_zip_update(p,previous) && zip_app_local(archive,p,progress)) {
            p->sd_layout=false;
            strcpy(launch,prior_launch);
        }
        if (ok && !bundle_target(live,launch,dest,false)) ok=message(out,"Invalid NRO destination on SD.");
        if (ok) {
            FileState state=file_state(dest);
            /* Case-only renames alias the original on FAT. */
            moved=previous->count && strcmp(prior_launch,launch) &&
                  (strcasecmp(prior_launch,launch) || state==ABSENT);
            if (((!previous->count || moved) && state!=ABSENT) || resource_find(&b.before,launch))
                ok=message(out,"The new NRO path is blocked or already belongs to another installation.");
        }
        if (ok && zipped) ok=zip_visit(archive,p,b.launcher,progress,unpack_space,unpack_entry,&b,out);
        if (ok && !valid_image(staged,p)) ok=message(out,"The executable is incompatible with this catalog entry.");
    }
    if (b.after.count) qsort(b.after.rows,b.after.count,sizeof(Resource),resource_order);
    if (ok) ok=remove_obsolete(&b);
    if (ok && zipped && !remove)
        ok=resource_manifest(scratch,b.launcher,&b.after,true) && queue_change(&b,".izstore-resources.tsv",scratch);
    else if (ok && had_zip) ok=queue_change(&b,".izstore-resources.tsv",NULL);
    char receipt[96], prior[96];
    snprintf(receipt,sizeof receipt,".izstore-%s.tsv",p->files[0].digest);
    snprintf(prior,sizeof prior,".izstore-%s.tsv",previous->files[0].digest);
    if (ok && previous->count && (remove || strcmp(prior,receipt))) ok=queue_change(&b,prior,NULL);
    if (ok && !remove) {
        p->owned=1;
        FILE *f=open_new(scratch);
        ok=f && receipt_rows(f,p) && flush(f);
        if (f && fclose(f)) ok=false;
        if (ok) ok=queue_change(&b,receipt,scratch);
    }
    if (ok && !remove && named_nro(p)) {
        FILE *f=open_new(scratch);
        ok=f && fprintf(f,"%s\n",launch)>0 && flush(f);
        if (f && fclose(f)) ok=false;
        if (ok) ok=queue_change(&b,LAUNCH_PATH,scratch);
    } else if (ok && named_nro(previous)) ok=queue_change(&b,LAUNCH_PATH,NULL);
    if (ok && moved) ok=queue_change(&b,prior_launch,NULL);
    if (ok) ok=queue_change(&b,b.launcher,remove ? NULL : staged);
    if (fclose(b.plan)) ok=false;
    free(b.before.rows); free(b.after.rows);
    if (ok && !cancelled(progress)) ok=commit(live) && !rename(plan,apply) && commit(live) &&
        run_plan(live,apply,ZIP_PUBLISH,progress) && !cancelled(progress) && commit(live) && !rename(apply,done);
    else ok=false;
    if (ok) ok=commit(live);
    if (!bundle_recover(live)) return message(out,"File changes pending. Reopen Cheese to recover.");
    if (!ok) {
        if (cancelled(progress)) return message(out,"Installation cancelled.");
        if (!out[0]) message(out,"Could not apply file changes. Check free space on SD.");
        return false;
    }
    if (remove) snprintf(out,STORE_MESSAGE,"Removed. Saved data is still on SD.");
    else {
        InstallState change=previous->count ? compare_builds(previous,p) : NOT_INSTALLED;
        const char *action=change==UPDATE_AVAILABLE ? "Updated to" : change==NEWER_INSTALLED ? "Rolled back to" :
                           change==INSTALLED ? "Restored" : "Installed";
        if (b.preserved)
            snprintf(out,STORE_MESSAGE,"%s %s. Kept %u existing %s.",action,p->version,b.preserved,
                     b.preserved==1 ? "file" : "files");
        else snprintf(out,STORE_MESSAGE,"%s %s",action,p->version);
    }
    return true;
}
