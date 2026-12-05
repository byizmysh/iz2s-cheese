/* Included by store.c to share its SD transaction, receipt and checksum routines. */
typedef struct {
    char name[257], digest[65];
    bool keep;
} Resource;
typedef struct { Resource *rows; unsigned count, capacity; } Resources;
typedef struct {
    const char *live, *launcher, *old_launcher;
    FILE *plan;
    unsigned changes;
    Resources before, after;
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
    strcpy(row->name,name); strcpy(row->digest,digest); row->keep=true;
    return true;
}

static bool resource_manifest(const char *name, const char *launcher, Resources *resources, bool writing) {
    FILE *f=writing ? open_new(name) : fopen(name,"rb");
    if (!f) return false;
    bool ok=true;
    if (writing) {
        for (unsigned i=0;ok && i<resources->count;++i) {
            const Resource *r=&resources->rows[i];
            if (r->keep) ok=fprintf(f,"%s\t%s\n",r->digest,r->name)>0;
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

/* plan: staging only; apply: roll back; done: committed, finish removing backups.
 * Every temporary name is recorded before use. Recovery is itself safe to retry. */
typedef enum { ZIP_PLAN, ZIP_APPLY, ZIP_DONE, ZIP_PUBLISH } ZipPhase;

static bool run_plan(const char *live, const char *journal, ZipPhase phase, Progress progress) {
    FILE *f=fopen(journal,"rb");
    if (!f) return false;
    bool ok=true;
    unsigned index=0;
    char line[768];
    while (ok && fgets(line,sizeof line,f)) {
        if (!trim_line(line)) { ok=phase==ZIP_PLAN && feof(f); break; }
        if (strlen(line)<4 || (line[0]!='0' && line[0]!='1') ||
            (line[1]!='+' && line[1]!='-') || line[2]!='\t') { ok=false; break; }
        bool existed=line[0]=='1', put=line[1]=='+';
        char target[STORE_PATH], stage[STORE_PATH], backup[STORE_PATH];
        ok=bundle_target(live,line+3,target,true) && change_path(stage,live,index,"tmp") &&
           change_path(backup,live,index,"bak");
        ++index;
        if (!ok) break;
        if (phase==ZIP_PUBLISH) {
            if (cancelled(progress)) { ok=false; break; }
            ok=file_state(backup)==ABSENT && (existed ? rename(target,backup)==0 : file_state(target)==ABSENT);
            if (ok && put) ok=rename(stage,target)==0;
        } else {
            if (phase==ZIP_APPLY) {
                if (file_state(backup)==REGULAR) ok=erase_regular(target) && rename(backup,target)==0;
                else if (!existed && put && file_state(stage)==ABSENT) ok=erase_regular(target);
            }
            if (ok) ok=erase_regular(stage) && erase_regular(backup);
        }
    }
    ok=ok && !ferror(f);
    return fclose(f)==0 && ok;
}

static bool bundle_recover(const char *live) {
    struct stat st;
    if (lstat(live,&st)) return errno==ENOENT;
    if (!S_ISDIR(st.st_mode)) return false;
    static const char phases[][24] = {".izstore-zip.plan",".izstore-zip.apply",".izstore-zip.done"};
    char journal[STORE_PATH], name[STORE_PATH];
    for (unsigned i=0;i<3;++i) {
        if (!path(journal,"%s/%s",live,phases[i])) return false;
        if (file_state(journal)==ABSENT) continue;
        if (file_state(journal)!=REGULAR || !run_plan(live,journal,(ZipPhase)i,(Progress){0})) return false;
        if (!path(name,"%s/.izstore-member.tmp",live) || !erase_regular(name) ||
            !path(name,"%s/.izstore-zip.download",live) || !erase_regular(name) ||
            !path(name,"%s/.izstore-zip.launcher",live) || !erase_regular(name) ||
            !commit(live) || unlink(journal) || !commit(live)) return false;
    }
    return true;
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

static bool unpack_entry(ZipReader *reader, const ZipEntry *entry, void *ctx, char *out) {
    Bundle *b=ctx;
    char dest[STORE_PATH], scratch[STORE_PATH], digest[65];
    if (!entry->launcher && (!strcasecmp(entry->name,b->old_launcher) ||
        (*entry->name!='/' && !zip_resource_path(entry->name,b->launcher))))
        return message(out,"Resource conflicts with the installed executable or store metadata.");
    if (!bundle_target(b->live,entry->name,dest,true) ||
        !path(scratch,"%s/.izstore-member.tmp",b->live)) return message(out,"Could not create ZIP resource folders.");
    if (entry->directory) return folder(dest) || message(out,"Conflicting directory in ZIP.");
    FILE *f=open_new(scratch);
    if (!f) return message(out,"Could not create a temporary ZIP file on SD.");
    bool ok=zip_extract(reader,entry,f) && flush(f);
    if (fclose(f) || !ok) return message(out,"ZIP extraction failed. Check the archive and free SD space.");
    if (entry->launcher) {
        /* Validate and queue the NRO last, after all resources are ready. */
        char launcher[STORE_PATH];
        return path(launcher,"%s/.izstore-zip.launcher",b->live) && rename(scratch,launcher)==0;
    }
    if (!resource_hash(scratch,entry->bytes,digest,b->progress)) return message(out,"Could not verify extracted file.");
    bool own=true, replace=true;
    struct stat st;
    if (lstat(dest,&st)==0) {
        if (!S_ISREG(st.st_mode)) return message(out,"ZIP file conflicts with a directory or link.");
        Resource *old=resource_find(&b->before,entry->name);
        char current[65]={0};
        if ((uint64_t)st.st_size<=RELEASE_MAX_FILE_BYTES &&
            !resource_hash(dest,(uint64_t)st.st_size,current,b->progress)) return false;
        if (!old && strcmp(current,digest)) {
            snprintf(out,STORE_MESSAGE,"A separate file already exists: %.105s",entry->name);
            return false;
        }
        own=old!=NULL;
        replace=old && !strcmp(current,old->digest) && strcmp(current,digest);
    } else if (errno!=ENOENT) return false;
    /* Keep local edits, and remember the distributed digest for the next update. */
    if (!resource_add(&b->after,entry->name,digest)) return false;
    b->after.rows[b->after.count-1].keep=own;
    return replace ? queue_change(b,entry->name,scratch) : erase_regular(scratch);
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
    Bundle b={.live=live,.launcher=launch,.old_launcher=prior_launch,.progress=progress};
    if (!path(plan,"%s/.izstore-zip.plan",live) || !path(apply,"%s/.izstore-zip.apply",live) ||
        !path(done,"%s/.izstore-zip.done",live) || !path(manifest,"%s/.izstore-resources.tsv",live) ||
        !path(scratch,"%s/.izstore-member.tmp",live) || !path(archive,"%s/.izstore-zip.download",live) ||
        !path(staged,"%s/.izstore-zip.launcher",live) || !(b.plan=open_new(plan)))
        return message(out,"Could not start the ZIP transaction on SD.");
    bool zipped=p->kind==PACKAGE_ZIP_NRO, had_zip=previous->kind==PACKAGE_ZIP_NRO;
    bool ok=flush(b.plan) && commit(live);
    out[0]=0;
    if (ok && had_zip) ok=resource_manifest(manifest,prior_launch,&b.before,false) || message(out,"Invalid installed ZIP manifest.");
    if (ok && !remove) {
        PackageFile zip={.bytes=p->zip_bytes};
        strcpy(zip.name,"package.zip"); strcpy(zip.digest,p->zip_digest);
        const PackageFile *file=zipped ? &zip : &p->files[0];
        const char *target=zipped ? archive : staged;
        uint64_t total=file->bytes*(zipped?2:1);
        if (p->release_url[0]) ok=stage_url(p->release_url,file,target,progress,0,total,out);
        else ok=path(source,"%s" STORE_DIR "/payloads/%s/%s/%s",store->root,p->id,p->files[0].digest,file->name) &&
                stage_file(source,target,file,progress,0,total);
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
        if (ok && zipped) ok=zip_visit(archive,p,b.launcher,progress,unpack_entry,&b,out);
        if (ok && ((zipped && !matches(staged,&p->files[0],progress.cancel)) || !valid_image(staged,p))) ok=message(out,"Invalid extracted NRO or SHA-256.");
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
    if (!bundle_recover(live)) return message(out,"ZIP transaction pending. Reopen Cheese to recover.");
    if (!ok) {
        if (cancelled(progress)) return message(out,"Installation cancelled.");
        if (!out[0]) message(out,"Could not complete the ZIP installation. Check free space on SD.");
        return false;
    }
    if (remove) snprintf(out,STORE_MESSAGE,"Removed. Saved data is still on SD.");
    else snprintf(out,STORE_MESSAGE,"%s %s",previous->count && compare_builds(previous,p)==UPDATE_AVAILABLE ?
                  "Updated to" : "Installed",p->version);
    return true;
}
