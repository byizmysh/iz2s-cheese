/* Run the actual ARM64 module through INIT/FRAME/STOP with host services.
 * The native section runs at an arbitrary mapped address with mocked device calls. */
#define _GNU_SOURCE
#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sb4/native-app.h>

typedef uint32_t (*Entry)(IzNativeApp *, uint32_t);
static const char *missing;
static int service_revision, creates, joins, closes, reports, completed;
static void (*worker)(void *);
static void *worker_arg;
static char report[128];
static uint64_t held;
static bool queue_fixture, cheese_present;
static unsigned install_attempts;
static char attempted[4][48];
static unsigned keyboard_open, keyboard_show, keyboard_close, tls_open, tls_close, sockets_closed, dns_calls;
static unsigned char *read_file(const char *path, size_t *bytes) {
    FILE *f=fopen(path,"rb"); assert(f); assert(!fseek(f,0,SEEK_END));
    *bytes=(size_t)ftell(f); rewind(f); unsigned char *p=malloc(*bytes); assert(p);
    assert(fread(p,1,*bytes,f)==*bytes); assert(!fclose(f)); return p;
}
static uint32_t version(void) {return service_revision;}
static uint32_t create(void *t,void (*fn)(void*),void *arg,void *stack,size_t size,int priority,int core) {
    (void)t;(void)stack;(void)size;(void)priority;(void)core;
    worker=fn;worker_arg=arg;completed=0;++creates;return 0;
}
static uint32_t start(void *t) {(void)t;return 0;}
static uint32_t join(void *t) {(void)t;assert(completed);++joins;return 0;}
static uint32_t close_thread(void *t) {(void)t;++closes;return 0;}
static int no_file(void) {errno=ENOENT;return -1;}
#define TEST_SETTINGS "sdmc:/iz2s/iz2s-cheese/settings.txt"
#define TEST_CATALOG "sdmc:/iz2s/modules/iz2s-cheese/catalog/catalog.tsv"
#define TEST_NRO(ID) "app\tqueue-" ID "\tnro\t1.0\tQueue " ID "\tExample\tTools\tTest.\n" \
    "file\t512\t0000000000000000000000000000000000000000000000000000000000000000\tlauncher.nro\n"
static char queue_catalog[]="IZSTORE4\n" TEST_NRO("a") TEST_NRO("b") TEST_NRO("c") TEST_NRO("d")
    "app\tqueue-a\tnro\t0.9\tQueue a\tExample\tTools\tTest.\n"
    "file\t512\t1111111111111111111111111111111111111111111111111111111111111111\tlauncher.nro\n"
    "app\tqueue-b\tnro\t0.9\tQueue b\tExample\tTools\tTest.\n"
    "file\t512\t1111111111111111111111111111111111111111111111111111111111111111\tlauncher.nro\n";
static char queue_settings[]="IZCATALOGS3\nsd-on\n";
typedef struct {
    unsigned char newlib_file[184];
    const char *text;
    size_t position;
} MockStream;

static FILE *mock_fopen(const char *path,const char *mode) {
    const char *text=NULL;
    if (queue_fixture && !strcmp(mode,"rb")) {
        if (!strcmp(path,TEST_CATALOG)) text=queue_catalog;
        if (!strcmp(path,TEST_SETTINGS)) text=queue_settings;
    }
    if (!text) { errno=ENOENT; return NULL; }
    MockStream *stream=calloc(1,sizeof *stream);
    assert(stream);
    stream->text=text;
    return (FILE *)stream;
}

static int mock_fgetc(FILE *file) {
    MockStream *stream=(MockStream *)file;
    unsigned char ch=stream->text[stream->position];
    if (ch) { ++stream->position; return ch; }
    /* Newlib's feof macro reads the 16-bit flags at offset 16 directly. */
    stream->newlib_file[16]=0x20;
    return EOF;
}

static char *mock_fgets(char *line,int size,FILE *file) {
    int used=0;
    while (used+1<size) {
        int ch=mock_fgetc(file);
        if (ch==EOF) break;
        line[used++]=(char)ch;
        if (ch=='\n') break;
    }
    if (!used) return NULL;
    line[used]=0;
    return line;
}

static long mock_ftell(FILE *file) {return (long)((MockStream *)file)->position;}
static int mock_fseek(FILE *file,long offset,int origin) {
    MockStream *stream=(MockStream *)file;
    assert(origin==SEEK_SET && offset>=0 && (size_t)offset<=strlen(stream->text));
    stream->position=(size_t)offset;
    stream->newlib_file[16]=0;
    return 0;
}
static int mock_fclose(FILE *file) {free(file);return 0;}

static int mock_lstat(const char *path,void *info) {
    if ((queue_fixture && (!strcmp(path,TEST_CATALOG) || !strcmp(path,TEST_SETTINGS))) ||
        (cheese_present && !strcmp(path,"sdmc:/iz2s/modules/iz2s-cheese/launcher.iza"))) {
        /* Cheese's pinned devkitA64/newlib stat ABI puts st_mode at offset 4. */
        const uint32_t mode=0100000;
        memset(info,0,104);
        memcpy((char *)info+4,&mode,sizeof mode);
        return 0;
    }
    return no_file();
}
static int mock_mkdir(const char *path,mode_t mode) {
    if (!queue_fixture) return mkdir(path,mode);
    if (!strcmp(path,"sdmc:/iz2s/modules")) return 0;
    static const char prefix[]="sdmc:/iz2s/modules/queue-";
    if (!strncmp(path,prefix,sizeof prefix-1)) {
        assert(install_attempts<4);
        snprintf(attempted[install_attempts++],sizeof attempted[0],"%s",strrchr(path,'/')+1);
    }
    errno=ENOSPC;
    return -1;
}
static uint32_t no_network(void) {return 1;}
static int no_touch(void *state,size_t count) {(void)state;(void)count;return 0;}
static uint32_t keyboard_create(void *config,int count) {(void)config;(void)count;++keyboard_open;return 0;}
static uint32_t keyboard_display(void *config,char *text,size_t count) {(void)config;(void)text;(void)count;++keyboard_show;return 1;}
static void keyboard_end(void *config) {(void)config;++keyboard_close;}
static void config_ignore(void) {}
/* The clean-start catalog lookup hashes a URL even on this empty mock SD. */
static void mock_hash(void *ctx,void *digest) {(void)ctx;memset(digest,0,32);}
static uint32_t borrowed_sockets(void) {return 345u+(7u<<9);}
static void socket_end(void) {++sockets_closed;}
static uint32_t tls_begin(void) {++tls_open;return 0;}
static void tls_end(void) {++tls_close;}
static int dns_failure(void) {++dns_calls;return 7;}
static uint32_t dns_result(void) {return 0;}
static void unexpected(void) {assert(!"Unexpected device import called");}
static int *get_errno(void) {return &errno;}
static Sb4CFunction resolve(const char *name) {
    if(missing&&!strcmp(name,missing))return NULL;
#define MAP(n,f) if(!strcmp(name,n))return (Sb4CFunction)(f)
    MAP("sb4NativeServicesVersion",service_revision?version:NULL);
    MAP("sha256ContextCreate",config_ignore);MAP("sha256ContextUpdate",config_ignore);
    MAP("sha256ContextGetHash",mock_hash);
    MAP("__errno",get_errno);MAP("threadCreate",create);MAP("threadStart",start);
    MAP("threadWaitForExit",join);MAP("threadClose",close_thread);
    MAP("lstat",mock_lstat);MAP("stat",no_file);MAP("access",no_file);MAP("fopen",mock_fopen);
    MAP("mkdir",mock_mkdir);MAP("fgetc",mock_fgetc);MAP("fgets",mock_fgets);
    MAP("ftell",mock_ftell);MAP("fseek",mock_fseek);MAP("fclose",mock_fclose);
    MAP("swkbdCreate",keyboard_create);MAP("swkbdShow",keyboard_display);MAP("swkbdClose",keyboard_end);
    MAP("swkbdConfigMakePresetDefault",config_ignore);MAP("swkbdConfigSetGuideText",config_ignore);
    MAP("swkbdConfigSetInitialText",config_ignore);MAP("socketInitialize",borrowed_sockets);
    MAP("socketExit",socket_end);MAP("sslInitialize",tls_begin);MAP("sslExit",tls_end);
    MAP("getaddrinfo",dns_failure);MAP("resolverGetLastResult",dns_result);
    MAP("nifmInitialize",no_network);MAP("hidGetTouchScreenStates",no_touch);
#undef MAP
    void *symbol=dlsym(RTLD_DEFAULT,name);
    return symbol?(Sb4CFunction)symbol:unexpected;
}
static uint32_t write_report(IzNativeApp *app,const char *name,const void *data,uint32_t bytes) {
    (void)app;(void)name;++reports;assert(bytes<sizeof report);memcpy(report,data,bytes);report[bytes]=0;return 0;
}
static uint64_t buttons(IzNativeApp *app) {(void)app;return held;}
static unsigned exit_requests;
static void request_exit(IzNativeApp *app) {(void)app;++exit_requests;}
static IzServiceFunction service(uint32_t a,uint32_t b) {(void)a;(void)b;return NULL;}
static uint32_t allocate(void **p,size_t a,size_t n) {return (uint32_t)posix_memalign(p,a,n);}
static uint64_t tick(void) {return 1;}
static void sleep_ns(uint64_t n) {(void)n;}
static void press(Entry entry,IzNativeApp *app,uint64_t key) {
    held=key;assert(!entry(app,IZ_NATIVE_FRAME));held=0;assert(!entry(app,IZ_NATIVE_FRAME));
}
static void complete_worker(Entry entry, IzNativeApp *app) {
    assert(!completed);
    worker(worker_arg);
    completed=1;
    assert(!entry(app,IZ_NATIVE_FRAME));
}

static void test_queue(Entry entry, IzNativeApp *app) {
    enum { A=1u, B=1u<<1, X=1u<<2, Y=1u<<3, ZR=1u<<9, PLUS=1u<<10, RIGHT=1u<<14, DOWN=1u<<15 };
    queue_fixture=true;
    assert(!entry(app,IZ_NATIVE_INIT));
    complete_worker(entry,app); /* cached SD catalog */
    complete_worker(entry,app); /* background verification */
    press(entry,app,A);
    press(entry,app,ZR);
    complete_worker(entry,app); /* two versions from the SD catalog */
    assert(!install_attempts && completed);
    press(entry,app,DOWN);
    press(entry,app,A);
    press(entry,app,B); /* back to the picker without scheduling an install */
    assert(completed);
    press(entry,app,A);
    press(entry,app,A); /* queue the older version */
    int started=creates;
    assert(!install_attempts && !completed);
    press(entry,app,PLUS); /* ask before dropping the queue */
    press(entry,app,B); /* stay */
    assert(!exit_requests);
    press(entry,app,B); /* minimize without cancelling */
    for (unsigned i=0;i<3;++i) {
        press(entry,app,B);
        press(entry,app,RIGHT);
        press(entry,app,A);
        if (i==0) {
            press(entry,app,ZR); /* wait behind queue-a */
            press(entry,app,B);  /* cancel the picker, not queue-a */
            assert(!completed && creates==started && !install_attempts);
        }
        press(entry,app,A);
        assert(creates==started && !completed && !install_attempts);
    }
    press(entry,app,A); /* reject a duplicate while queued */
    press(entry,app,B);
    press(entry,app,Y); /* defer the catalog check until the last install */
    press(entry,app,Y);
    assert(creates==started && !install_attempts);
    press(entry,app,B); /* open Downloads from the catalog */
    press(entry,app,DOWN);
    press(entry,app,DOWN);
    press(entry,app,X); /* remove queue-c before it starts */
    press(entry,app,PLUS);
    complete_worker(entry,app);
    assert(creates==started && install_attempts==1 && !exit_requests);
    press(entry,app,B); /* resume the waiting jobs */
    assert(creates==started+1 && install_attempts==1 && !strcmp(attempted[0],"queue-a"));
    complete_worker(entry,app);
    assert(creates==started+2 && install_attempts==2 && !strcmp(attempted[1],"queue-b"));
    complete_worker(entry,app);
    assert(creates==started+3 && install_attempts==3 && !strcmp(attempted[2],"queue-d"));
    complete_worker(entry,app);
    assert(creates==started+4 && install_attempts==3);
    complete_worker(entry,app); /* Deep verification follows the fast catalog pass. */
    assert(creates==started+4 && install_attempts==3);
    assert(!exit_requests);
    press(entry,app,PLUS);
    assert(exit_requests==1);
    assert(!entry(app,IZ_NATIVE_STOP));
    assert(creates==joins && joins==closes);
    queue_fixture=false;
    puts("ARM64 download queue: version picker, cancellation, minimize, duplicate prevention, FIFO, removal and continuation after failure PASS");
}

static void test_startup_update(Entry entry, IzNativeApp *app) {
    queue_fixture=true;
    cheese_present=true;
    int before=creates;
    unsigned installs=install_attempts;
    assert(!entry(app,IZ_NATIVE_INIT));
    complete_worker(entry,app); /* Open the cached SD catalog and start checking Cheese. */
    assert(creates==before+2);
    press(entry,app,1u); /* Open the first app and start its install. */
    press(entry,app,1u);
    complete_worker(entry,app); /* The install takes priority over the update check. */
    assert(creates==before+3);
    complete_worker(entry,app); /* Retry the interrupted check after the job. */
    assert(install_attempts==installs+1 && creates==before+4);
    unsigned queries=dns_calls;
    complete_worker(entry,app); /* Official release check reaches the network with SD-only sources. */
    assert(dns_calls==queries+1 && creates==before+5);
    complete_worker(entry,app); /* Catalog verification runs after the official check. */
    assert(creates==before+5);
    assert(!entry(app,IZ_NATIVE_STOP));
    assert(creates==joins && joins==closes);
    cheese_present=false;
    queue_fixture=false;
    puts("ARM64 startup update: SD catalog, queue priority and interrupted check retry PASS");
}

int main(int argc,char **argv) {
    assert(argc==3);
    size_t bytes; unsigned char *bin=read_file(argv[1],&bytes);
    size_t code_bytes=bytes;
    void *code=mmap(NULL,code_bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(code!=MAP_FAILED);memcpy(code,bin,code_bytes);free(bin);
    __builtin___clear_cache(code,(char*)code+code_bytes);assert(!mprotect(code,code_bytes,PROT_READ|PROT_EXEC));
    Entry entry=(Entry)code;
    Sb4Compat api={.version=1,.bytes=sizeof api,.backend=1,.resolve_c=resolve,.resolve_service=service,
        .allocate_aligned=allocate,.release=free,.ticks=tick,.tick_hz=tick,.sleep_ns=sleep_ns};
    IzNativeApp7 module={0}; IzNativeApp *app=(IzNativeApp*)&module;
    module.sb4=&api;
    app->magic=0x414e5a49;app->version=7;app->bytes=sizeof module;app->data=calloc(1,4096);app->data_bytes=4096;
    app->controls=calloc(1,0x800000);app->controls_bytes=0x800000;
    app->write_file=write_report;app->buttons=buttons;app->request_exit=request_exit;
    unsigned char *art=read_file(argv[2],&bytes);assert(bytes<=0x100000-1024);
    memcpy((char*)app->controls+1024,art,bytes);free(art);
    memset((char*)app->controls+0x700000,0x5a,0x100000);
    assert(entry(NULL,IZ_NATIVE_INIT)==0xe870);
    missing="sslConnectionDoHandshake";
    assert(entry(app,IZ_NATIVE_INIT)==0xe872);assert(reports==1&&!strcmp(report,missing));
    assert(!entry(app,IZ_NATIVE_STOP)&&!creates);
    missing="__assert_func";
    for(service_revision=0;service_revision<3;++service_revision) {
        assert(!entry(app,IZ_NATIVE_INIT));
        assert(entry(app,IZ_NATIVE_INIT)==0xe875);
        assert(entry(app,IZ_NATIVE_STOP)==IZ_NATIVE_STOP_PENDING);
        worker(worker_arg);completed=1;
        assert(!entry(app,IZ_NATIVE_STOP));assert(creates==joins&&joins==closes);
        missing=service_revision==1 ? "statvfs" : NULL;
    }
    assert(!entry(app,IZ_NATIVE_INIT));
    worker(worker_arg);completed=1;assert(!entry(app,IZ_NATIVE_FRAME));
    worker(worker_arg);completed=1;assert(!entry(app,IZ_NATIVE_FRAME));
    unsigned startup_tls=tls_open, startup_dns=dns_calls;
    assert(tls_open==tls_close && sockets_closed==0);
    press(entry,app,1u<<2);press(entry,app,1u<<2); /* Catalogs > Add URL */
    assert(keyboard_open==1&&keyboard_show==1&&keyboard_close==1);
    press(entry,app,1u<<1);
    press(entry,app,1u<<11); /* Settings */
    press(entry,app,1u<<15);press(entry,app,1u<<15);press(entry,app,1u); /* Test GitHub */
    worker(worker_arg);completed=1;assert(!entry(app,IZ_NATIVE_FRAME));
    assert(tls_open==startup_tls+1&&tls_close==tls_open&&dns_calls==startup_dns+1&&sockets_closed==0);
    assert(!entry(app,IZ_NATIVE_STOP));assert(creates==joins&&joins==closes);
    test_queue(entry,app);
    test_startup_update(entry,app);
    for(size_t i=0x700000;i<app->controls_bytes;++i)assert(((unsigned char*)app->controls)[i]==0x5a);
    free(app->data);free(app->controls);
    assert(!munmap(code,code_bytes));
    puts("ARM64 embedded executable: service discovery, worker context, repeated startup, cancellation, keyboard and socket/TLS cleanup PASS");
}
