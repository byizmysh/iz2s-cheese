#include "ui.h"
#include "github-mark.h"
#include "name-order.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

static bool outstanding(const Download *job) {
    return job->state==DOWNLOAD_WAITING || job->state==DOWNLOAD_RUNNING;
}

bool install_queue_contains(const InstallQueue *queue, const char *id) {
    for (unsigned i=0;i<queue->count;++i)
        if (outstanding(&queue->jobs[i]) && !strcmp(queue->jobs[i].id,id)) return true;
    return false;
}

int install_queue_active(const InstallQueue *queue) {
    for (unsigned i=0;i<queue->count;++i)
        if (queue->jobs[i].state==DOWNLOAD_RUNNING) return (int)i;
    return -1;
}

unsigned install_queue_waiting(const InstallQueue *queue) {
    unsigned waiting=0;
    for (unsigned i=0;i<queue->count;++i) waiting+=queue->jobs[i].state==DOWNLOAD_WAITING;
    return waiting;
}

EnqueueResult install_queue_add(InstallQueue *queue, const App *app, const Package *selection) {
    const Package *package=&app->package;
    if (install_queue_contains(queue,package->id)) return QUEUE_DUPLICATE;
    if (queue->count==INSTALL_QUEUE_CAPACITY) {
        unsigned i=0;
        while (i<queue->count && outstanding(&queue->jobs[i])) ++i;
        if (i==queue->count) return QUEUE_FULL;
        --queue->count;
        memmove(&queue->jobs[i],&queue->jobs[i+1],(queue->count-i)*sizeof queue->jobs[0]);
    }
    Download *job=&queue->jobs[queue->count++];
    *job=(Download){.kind=package->kind,.state=DOWNLOAD_WAITING};
    strcpy(job->id,package->id);
    strcpy(job->title,package->title);
    if (selection) job->selection=*selection;
    else job->latest=package->release_url[0] && (app->state==NOT_INSTALLED || app->state==UPDATE_AVAILABLE);
    strcpy(job->version,package->version);
    strcpy(job->installed_version,app->installed_version);
    strcpy(job->digest,package->files[0].digest);
    strcpy(job->zip_digest,package->zip_digest);
    strcpy(job->url,package->release_url);
    return QUEUE_ADDED;
}

void install_queue_finish(Download *job, DownloadState state, const char *message) {
    job->state=state;
    snprintf(job->message,sizeof job->message,"%s",message);
}

int install_queue_take(InstallQueue *queue, const Store *store, unsigned *slot) {
    if (install_queue_active(queue)>=0) return -1;
    for (unsigned i=0;i<queue->count;++i) {
        Download *job=&queue->jobs[i];
        if (job->state!=DOWNLOAD_WAITING) continue;
        for (unsigned index=0;index<store->count;++index) {
            const App *app=&store->apps[index];
            const Package *package=&app->package;
            if (app->receipt_only || package->kind!=job->kind || strcmp(package->id,job->id) ||
                strcmp(app->installed_version,job->installed_version) ||
                strcmp(package->version,job->version) || strcmp(package->files[0].digest,job->digest) ||
                strcmp(package->zip_digest,job->zip_digest) || strcmp(package->release_url,job->url)) continue;
            *slot=index;
            job->state=DOWNLOAD_RUNNING;
            return (int)i;
        }
        install_queue_finish(job,DOWNLOAD_FAILED,"The app or catalog changed. Open the app and add it again.");
    }
    return -1;
}

enum { DOWNLOAD_ROWS = 5, DOWNLOAD_Y = 150, DOWNLOAD_STEP = 65 };
enum { FOOTER_BACK_X = 960, FOOTER_EXIT_X = 1170 };

enum { FILTER_ALL, FILTER_INSTALLED, FILTER_UPDATES, FILTER_TOOLS,
    FILTER_MEDIA, FILTER_EMULATORS, FILTER_GAMES, FILTER_PORTS, FILTER_SOCIAL,
    FILTER_NETWORK, FILTER_SYSTEM, FILTER_CUSTOM, FILTER_MORE };
enum { PINNED_FILTERS = 3, CATEGORY_PAGE = 5 };
enum { PAGE_SIZE = STORE_PAGE_SIZE, CARD_X = 272, CARD_Y = 142, CARD_H = 302, CARD_GAP = 14 };
enum { PAGE_Y = 585, PAGE_PREV_X = 992, PAGE_NEXT_X = 1182, PAGE_BUTTON_W = 52, PAGE_BUTTON_H = 42 };
enum { RAIL_FULL = 246, RAIL_COMPACT = 82 };
enum { RAIL_ROW_X = 22, RAIL_ROW_RIGHT_INSET = 18, RAIL_ROW_Y = 114, RAIL_ROW_STEP = 53, RAIL_ROW_H = 43 };
enum {
    HEADER_ACTION_Y = 40, SEARCH_X = 832, SEARCH_W = 192, CATALOGS_X = 1038, CATALOGS_W = 196,
    WELCOME_ACTION_Y = 270, WELCOME_INSET = 24, WELCOME_PRIMARY_W = 336,
    WELCOME_GAP = 18, WELCOME_CATALOGS_W = 192
};
enum { SMALL, NORMAL, MEDIUM, LARGE };

static const char filters[FILTER_CUSTOM][12] = {
    "All apps", "Installed", "Updates", "Tools", "Media", "Emulators", "Games",
    "Ports", "Social", "Network", "System"
};

static const char *filter_name(const View *view, unsigned index) {
    if (index<PINNED_FILTERS) return filters[index];
    index-=PINNED_FILTERS;
    return index<view->category_count ? view->categories[index].name : filters[FILTER_ALL];
}

/* Keep the first three actions pinned. The last slot pages through additional
 * categories on touch screens, while L/R always cycles the entire list. */
static unsigned rail_start(const View *view) {
    if (view->category_count<=CATEGORY_PAGE+1 || view->filter<PINNED_FILTERS) return 0;
    return (view->filter-PINNED_FILTERS)/CATEGORY_PAGE*CATEGORY_PAGE;
}

static unsigned rail_rows(const View *view) {
    if (view->category_count<=CATEGORY_PAGE+1) return PINNED_FILTERS+view->category_count;
    unsigned left=view->category_count-rail_start(view);
    return PINNED_FILTERS+(left<CATEGORY_PAGE ? left : CATEGORY_PAGE)+1;
}

static bool more_row(const View *view, unsigned row) {
    return view->category_count>CATEGORY_PAGE+1 && row+1==rail_rows(view);
}

static unsigned rail_filter(const View *view, unsigned row) {
    if (row<PINNED_FILTERS) return row;
    unsigned start=rail_start(view);
    if (!more_row(view,row)) return start+row;
    unsigned next=start+CATEGORY_PAGE;
    return PINNED_FILTERS+(next<view->category_count ? next : 0);
}
#ifdef IZ_STORE_VERSION
static const char build_version_label[] = "Version " IZ_STORE_VERSION;
#else
static const char build_version_label[] = "Development build";
#endif
static const unsigned font_height[] = { 24, 28, 34, 42 };
static const uint32_t background = 0xff321832, panel = 0xff512f37, edge = 0xff815e71,
    bar = 0xff2c1931, sidebar = 0xff42294b, accent = 0xfff8e5a3,
    ink = 0xfffcf7fa, muted = 0xffe4d1d9, dim = 0xffc7afbf,
    success = 0xff9aedaa, warning = 0xff8bd5ff, nro_ink = 0xff93deff;

typedef struct {
    UiPixel *pixels;
    unsigned stride;
    const Artwork *art;
} Canvas;

// Layout and touch use 1280x720 coordinates. Scale the endpoints of every span
// so that adjacent shapes share the same physical edge at 1920x1080.
static int px(int logical) { return logical * 3 / 2; }

static void paint(UiPixel *pixel, uint32_t color) {
#ifdef IZ_STORE_MODULE
    *pixel = (UiPixel){(uint8_t)color,(uint8_t)(color >> 8),(uint8_t)(color >> 16)};
#else
    *pixel = color;
#endif
}

static uint32_t pixel_rgb(UiPixel pixel) {
#ifdef IZ_STORE_MODULE
    return 0xff000000u | ((uint32_t)pixel.b << 16) | ((uint32_t)pixel.g << 8) | pixel.r;
#else
    return pixel;
#endif
}

static void rectangle(Canvas *canvas, int x, int y, int w, int h, uint32_t color) {
    int right = px(x + w), bottom = px(y + h);
    x = px(x); y = px(y);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (right > SCREEN_WIDTH) right = SCREEN_WIDTH;
    if (bottom > SCREEN_HEIGHT) bottom = SCREEN_HEIGHT;
    for (int row = y; row < bottom; ++row)
        for (int col = x; col < right; ++col) paint(&canvas->pixels[row * canvas->stride + col],color);
}

static void outline(Canvas *canvas, int x, int y, int w, int h, int line_width, uint32_t color) {
    rectangle(canvas,x,y,w,line_width,color);
    rectangle(canvas,x,y+h-line_width,w,line_width,color);
    rectangle(canvas,x,y,line_width,h,color);
    rectangle(canvas,x+w-line_width,y,line_width,h,color);
}

static uint32_t blend(uint32_t under, uint32_t over, unsigned alpha) {
    unsigned inverse = 255 - alpha;
    unsigned r = ((under & 255) * inverse + (over & 255) * alpha) / 255;
    unsigned g = (((under >> 8) & 255) * inverse + ((over >> 8) & 255) * alpha) / 255;
    unsigned b = (((under >> 16) & 255) * inverse + ((over >> 16) & 255) * alpha) / 255;
    return 0xff000000u | r | (g << 8) | (b << 16);
}

static void over(UiPixel *pixel, uint32_t color, unsigned alpha) {
    if (alpha == 255) paint(pixel,color);
    else if (alpha) paint(pixel,blend(pixel_rgb(*pixel),color,alpha));
}

static void rounded(Canvas *canvas, int x, int y, int w, int h, int radius,
                    uint32_t top, uint32_t bottom) {
    int left = px(x), right = px(x+w), first = px(y), last = px(y+h);
    int r = px(radius);
    if (2*r > right-left) r = (right-left)/2;
    if (2*r > last-first) r = (last-first)/2;
    for (int row = first; row < last; ++row) {
        int inset = row-first < last-1-row ? row-first : last-1-row;
        uint32_t color = top == bottom ? top : blend(top,bottom,(unsigned)(255*(row-first)/(last-first)));
        UiPixel *line = canvas->pixels + row*canvas->stride;
        int col = 0;
        if (inset < r) {
            for (; col < r; ++col) {
                int dx = r-col, dy = r-inset;
                if (dx*dx + dy*dy <= r*r) break;
                if ((dx-1)*(dx-1) + (dy-1)*(dy-1) >= r*r) continue;
                unsigned inside = 0;
                for (int sy=1; sy<8; sy+=2)
                    for (int sx=1; sx<8; sx+=2) {
                        int u=dx*8-sx, v=dy*8-sy;
                        inside += u*u+v*v <= 64*r*r;
                    }
                unsigned alpha = (255*inside+8)/16;
                over(line+left+col,color,alpha);
                over(line+right-1-col,color,alpha);
            }
        }
        for (int at=left+col; at<right-col; ++at) paint(line+at,color);
    }
}

static int rail_width(const View *view, const Store *store) {
    return view->screen == CATALOG && store->count && view->compact ? RAIL_COMPACT : RAIL_FULL;
}
static int catalog_x(int rail) { return rail + 30; }
static int card_width(int left) { return (1234-left-(PAGE_SIZE-1)*CARD_GAP)/PAGE_SIZE; }

static unsigned glyph_index(unsigned char ch) { return ch >= 32 && ch <= 126 ? ch - 32 : '?' - 32; }

static int text_width(const Canvas *canvas, int size, const char *text) {
    int width = 0;
    for (const unsigned char *in = (const unsigned char *)text; *in; ++in)
        if ((*in & 0xc0) != 0x80) width += canvas->art->fonts[size].advance[glyph_index(*in)];
    return width;
}

static int text_ink_width(const Canvas *canvas, int size, const char *text) {
    int width = text_width(canvas, size, text);
    if (!width) return 0;
    const Face *font = &canvas->art->fonts[size];
    unsigned glyph = glyph_index((unsigned char)text[strlen(text) - 1]);
    int advance = font->advance[glyph];
    int last = px(advance + 2)-1;
    if (last >= FONT_CELL_WIDTH) last = FONT_CELL_WIDTH-1;
    for (int col = last; col >= 0; --col)
        for (int row = 0; row < px(font_height[size]); ++row)
            if (font->mask[glyph][row][col]) return width - advance + (2*(col+1)+2)/3;
    return width;
}

static void label(Canvas *canvas, int x, int y, int max, int size, uint32_t color, const char *value) {
    const Face *font = &canvas->art->fonts[size];
    int right = x + max;
    int top = px(y), limit = px(right);
    for (const unsigned char *in = (const unsigned char *)value; *in; ++in) {
        if ((*in & 0xc0) == 0x80) continue;
        unsigned ch = glyph_index(*in), advance = font->advance[ch];
        if (x + (int)advance > right) break;
        int left = px(x);
        for (int row = 0; row < px(font_height[size]) && top+row < SCREEN_HEIGHT; ++row) {
            if (top+row < 0) continue;
            for (int col = 0; col < px(advance+2) && col < FONT_CELL_WIDTH; ++col) {
                int at = left + col;
                unsigned alpha = font->mask[ch][row][col];
                if (!alpha || at < 0 || at >= limit || at >= SCREEN_WIDTH) continue;
                over(&canvas->pixels[(top+row)*canvas->stride+at],color,alpha);
            }
        }
        x += (int)advance;
    }
}

static void wrap(Canvas *canvas, int x, int y, int width, int lines, int size, uint32_t color, const char *value) {
    const Face *font = &canvas->art->fonts[size];
    while (*value && lines--) {
        int length = 0, last_space = 0, used = 0;
        while (value[length] && used + font->advance[glyph_index((unsigned char)value[length])] <= width) {
            if (value[length] == ' ') last_space = length;
            used += font->advance[glyph_index((unsigned char)value[length++])];
        }
        if (value[length] && last_space) length = last_space;
        if (!length) break;
        char row[480];
        memcpy(row, value, length);
        row[length] = '\0';
        label(canvas,x,y,width,size,color,row);
        value += length;
        while (*value == ' ') ++value;
        y += (int)font_height[size] + 1;
    }
}

/* Bilinear scaling keeps the catalog's small thumbnails smooth at 1080p.
 * Interpolate two independent byte lanes at a time, including opacity. */
static uint32_t icon_mix(uint32_t a, uint32_t b, unsigned factor) {
    const uint32_t mask=0x00ff00ff;
    uint32_t lo=(a&mask)*(256-factor)+(b&mask)*factor;
    uint32_t hi=((a>>8)&mask)*(256-factor)+((b>>8)&mask)*factor;
    return ((lo>>8)&mask) | (hi & (mask<<8));
}

static unsigned icon_coord(int pos, int dimension, int source) {
    int at=(2*pos+1)*source*128/dimension-128;
    return at<0 ? 0 : at>=(source-1)*256 ? (unsigned)(source-1)*256-1 : (unsigned)at;
}

static void cover(Canvas *canvas, int x, int y, const App *app, int size) {
    int index=app->icon<0 ? -1 : artwork_slot(canvas->art,(unsigned)app->icon);
    int source=ART_SIZE;
    const uint32_t *pixels;
    if (index>=0 && canvas->art->loaded[index]) {
        pixels=canvas->art->icons[index];
        rectangle(canvas,x,y,size,size,0xff66534f);
    } else if (!strcmp(app->package.id,"iz2s-cheese") && canvas->art->brand_loaded) {
        pixels=canvas->art->brand;
        source=BRAND_PIXELS;
    } else {
        /* A missing thumbnail should still identify the app offline. */
        char initials[3]={0};
        unsigned count=0;
        bool word=true;
        for (const char *p=app->package.title;*p && count<2;++p) {
            char ch=*p;
            if (ch>='a' && ch<='z') ch-='a'-'A';
            if ((ch>='A' && ch<='Z') || (ch>='0' && ch<='9')) {
                if (word) initials[count++]=ch;
                word=false;
            } else word=true;
        }
        if (count==1 && !strncmp(app->package.title,"IZ",2)) {
            char letter=app->package.title[2];
            if (letter>='a' && letter<='z') letter-='a'-'A';
            if (letter>='A' && letter<='Z') initials[1]=letter;
        }
        if (!count) initials[0]='?';
        rounded(canvas,x,y,size,size,10,edge,panel);
        label(canvas,x+(size-text_ink_width(canvas,LARGE,initials))/2,y+(size-42)/2,112,LARGE,ink,initials);
        return;
    }
    int left = px(x), top = px(y);
    int width = px(x+size)-left, height = px(y+size)-top;
    for (int row = 0; row < height; ++row) {
        unsigned v=icon_coord(row,height,source);
        const uint32_t *line=pixels+(v>>8)*source;
        for (int col = 0; col < width; ++col) {
            unsigned u=icon_coord(col,width,source);
            const uint32_t *p=line+(u>>8);
            uint32_t color=icon_mix(icon_mix(p[0],p[1],u&255),
                                    icon_mix(p[source],p[source+1],u&255),v&255);
            over(&canvas->pixels[(top+row)*canvas->stride+left+col],color,color >> 24);
        }
    }
}

static bool has_update_action(InstallState state) {
    return state == UPDATE_AVAILABLE || state == DIFFERENT_BUILD || state == REPAIR_AVAILABLE;
}

static bool installed_state(InstallState state) {
    return state == INSTALLED || state == EXTERNAL || state == NEWER_INSTALLED || has_update_action(state);
}

static void stroke(Canvas *canvas, int x0, int y0, int x1, int y1, int weight, uint32_t color) {
    x0=px(x0); y0=px(y0); x1=px(x1); y1=px(y1);
    float dx=x1-x0, dy=y1-y0, length=dx*dx+dy*dy;
    float radius=0.75f*weight, inner=(radius-0.5f)*(radius-0.5f), outer=(radius+0.5f)*(radius+0.5f);
    int pad=(int)radius+1;
    for (int y=(y0<y1?y0:y1)-pad; y<=(y0>y1?y0:y1)+pad; ++y)
        for (int x=(x0<x1?x0:x1)-pad; x<=(x0>x1?x0:x1)+pad; ++x) {
            float t=length ? ((x-x0)*dx+(y-y0)*dy)/length : 0;
            if (t<0) t=0;
            if (t>1) t=1;
            float u=x-x0-t*dx, v=y-y0-t*dy, d=u*u+v*v;
            if (d>=outer) continue;
            unsigned alpha=d<=inner ? 255 : (unsigned)(255*(outer-d)/(outer-inner));
            over(&canvas->pixels[y*canvas->stride+x],color,alpha);
        }
}

static void check(Canvas *canvas, int x, int y) {
    stroke(canvas,x+2,y+8,x+8,y+14,4,success);
    stroke(canvas,x+8,y+14,x+21,y+1,4,success);
}

static const char *state_name(const App *app) {
#ifdef IZ_STORE_STANDALONE
    if (app->package.kind == PACKAGE_IZM) return "Requires IZ2S";
#endif
    switch (app->state) {
        case INSTALLED: return "Installed";
        case UPDATE_AVAILABLE: return "Update available";
        case EXTERNAL: return "Installed manually";
        case NEWER_INSTALLED: return "Newer version installed";
        case DIFFERENT_BUILD: return "Different build";
        case REPAIR_AVAILABLE: return app->receipt_only ? "Files missing" : "Repair available";
        case UNAVAILABLE: return "Folder conflict";
        case SELF_ENTRY: return "IZ2S Cheese release";
        default: return "Ready to install";
    }
}

static const char *primary(const App *app) {
    if (!strcmp(app->package.id, "iz2s-cheese")) return "Check for update";
    if (app->receipt_only) return NULL;
    if (app->state == NOT_INSTALLED) return app->package.release_url[0] ? "Install latest" : "Install";
    if (app->state == UPDATE_AVAILABLE) return "Update";
    if (app->state == DIFFERENT_BUILD) return "Switch build";
    if (app->state == REPAIR_AVAILABLE) return "Repair";
    if ((app->state==INSTALLED || app->state==NEWER_INSTALLED) && app->package.release_url[0] &&
        app->package.kind!=PACKAGE_IZM_NRO) return "Check versions";
    return NULL;
}

static bool managed(const App *app) {
    return strcmp(app->package.id, "iz2s-cheese") && app->state != EXTERNAL && installed_state(app->state);
}

static bool queue_engaged(const View *view) {
    return install_queue_active(&view->downloads)>=0 || install_queue_waiting(&view->downloads)>0;
}

static const char *detail_action(const App *app, const View *view) {
    const char *action=primary(app);
    if (!queue_engaged(view)) return view->busy ? NULL : action;
    if (!action || !strcmp(app->package.id,"iz2s-cheese") ||
        install_queue_contains(&view->downloads,app->package.id)) return NULL;
    if (app->state==INSTALLED || app->state==NEWER_INSTALLED) return action;
    return "Add to queue";
}

static void action_button(Canvas *canvas, int x, int y, int width, const char *letter,
                          const char *caption, bool filled) {
    rounded(canvas,x,y,width,46,12,accent,accent);
    if (!filled) rounded(canvas,x+1,y+1,width-2,44,11,bar,bar);
    int text = text_width(canvas,SMALL,letter);
    int key_width = text > 18 ? text + 12 : 30;
    rounded(canvas,x+12,y+8,key_width,30,13,filled?background:edge,filled?background:edge);
    label(canvas,x+12+(key_width-text)/2,y+12,text+2,SMALL,accent,letter);
    int caption_x = 23+key_width;
    label(canvas,x+caption_x,y+7,width-caption_x-8,NORMAL,filled?background:ink,caption);
}

static void icon_path(Canvas *canvas, int x, int y, const uint8_t points[][2],
                      size_t count, uint32_t color) {
    for (size_t i = 1; i < count; ++i)
        stroke(canvas,x+points[i-1][0],y+points[i-1][1],x+points[i][0],y+points[i][1],3,color);
}

static void category_icon(Canvas *canvas, unsigned filter, int x, int y, uint32_t color) {
    switch (filter) {
        case FILTER_ALL:
            for (int row = 0; row < 2; ++row)
                for (int col = 0; col < 2; ++col)
                    rounded(canvas,x+2+col*11,y+2+row*11,8,8,2,color,color);
            break;
        case FILTER_INSTALLED:
            outline(canvas,x+2,y+2,20,20,2,color);
            icon_path(canvas,x,y,(const uint8_t[][2]){{7,12},{10,15},{16,9}},3,color);
            break;
        case FILTER_UPDATES:
            icon_path(canvas,x,y,(const uint8_t[][2]){{3,10},{6,5},{12,3},{17,5},{20,8}},5,color);
            icon_path(canvas,x,y,(const uint8_t[][2]){{20,3},{20,8},{15,8}},3,color);
            icon_path(canvas,x,y,(const uint8_t[][2]){{20,13},{17,18},{12,20},{7,18},{3,15}},5,color);
            icon_path(canvas,x,y,(const uint8_t[][2]){{3,20},{3,15},{8,15}},3,color);
            break;
        case FILTER_TOOLS:
            icon_path(canvas,x,y,(const uint8_t[][2]){{4,20},{2,18},{10,10},{9,6},{12,3},{16,2},
                {13,6},{17,10},{21,7},{20,11},{17,14},{13,13},{6,21},{4,20}},14,color);
            break;
        case FILTER_MEDIA:
            outline(canvas,x+1,y+4,22,16,2,color);
            icon_path(canvas,x,y,(const uint8_t[][2]){{10,9},{15,12},{10,15},{10,9}},4,color);
            break;
        case FILTER_EMULATORS:
            outline(canvas,x+4,y+1,16,22,2,color);
            outline(canvas,x+7,y+4,10,8,2,color);
            rectangle(canvas,x+7,y+16,6,2,color);
            rectangle(canvas,x+9,y+14,2,6,color);
            rectangle(canvas,x+15,y+17,2,2,color);
            break;
        case FILTER_GAMES:
            icon_path(canvas,x,y,(const uint8_t[][2]){{7,6},{16,6},{19,8},{22,16},{20,18},{15,14},
                {8,14},{3,18},{1,16},{4,8},{7,6}},11,color);
            rectangle(canvas,x+5,y+10,6,2,color);
            rectangle(canvas,x+7,y+8,2,6,color);
            rectangle(canvas,x+14,y+10,2,2,color);
            rectangle(canvas,x+17,y+12,2,2,color);
            break;
        case FILTER_PORTS:
            icon_path(canvas,x,y,(const uint8_t[][2]){{12,3},{3,3},{3,21},{21,21},{21,12}},5,color);
            icon_path(canvas,x,y,(const uint8_t[][2]){{10,14},{21,3},{15,3},{21,3},{21,9}},5,color);
            break;
        case FILTER_SOCIAL:
            icon_path(canvas,x,y,(const uint8_t[][2]){{2,3},{22,3},{22,17},{12,17},{6,22},{6,17},{2,17},{2,3}},8,color);
            for (int i=6;i<19;i+=5) rectangle(canvas,x+i,y+9,2,2,color);
            break;
        case FILTER_NETWORK:
            outline(canvas,x+9,y+1,6,6,2,color);
            outline(canvas,x+2,y+16,6,6,2,color);
            outline(canvas,x+16,y+16,6,6,2,color);
            rectangle(canvas,x+11,y+7,2,5,color);
            icon_path(canvas,x,y,(const uint8_t[][2]){{5,16},{5,11},{19,11},{19,16}},4,color);
            break;
        case FILTER_SYSTEM:
            for (int i=0;i<3;++i) {
                int top=y+4+7*i;
                rectangle(canvas,x+2,top,20,2,color);
                rectangle(canvas,x+(i==1?14:6),top-2,4,6,color);
            }
            break;
        case FILTER_MORE:
            for (int i=3;i<=17;i+=7) rounded(canvas,x+i,y+10,4,4,2,color,color);
            break;
    }
}

static void footer_key(Canvas *canvas, int x, const char *letter, const char *caption, bool primary_button) {
    int text = text_width(canvas,SMALL,letter), width = text+18;
    if (width < 33) width = 33;
    rounded(canvas,x,669,width,33,15,primary_button?accent:edge,primary_button?accent:edge);
    if (!primary_button) rounded(canvas,x+1,670,width-2,31,14,bar,bar);
    label(canvas,x+(width-text)/2,674,text+2,SMALL,primary_button?background:accent,letter);
    bool compact_caption=text_width(canvas,NORMAL,caption)>142;
    label(canvas,x+width+10,compact_caption?676:673,142,compact_caption?SMALL:NORMAL,
          primary_button?ink:muted,caption);
}

static uint32_t status_color(InstallState state) {
    if (has_update_action(state)) return accent;
    return installed_state(state) ? success : muted;
}

static const char *tile_status(const App *app) {
    switch (app->state) {
        case UPDATE_AVAILABLE: return "Update";
        case SELF_ENTRY:
#ifdef IZ_STORE_VERSION
            return IZ_STORE_VERSION;
#else
            return app->installed_version[0] ? app->installed_version : app->package.version;
#endif
        case EXTERNAL: return "Manual install";
        case NEWER_INSTALLED: return "Newer installed";
        case REPAIR_AVAILABLE: return app->receipt_only ? "Files missing" : "Repair";
        case UNAVAILABLE: return "Unavailable";
        case DIFFERENT_BUILD:
        case INSTALLED: return state_name(app);
        default: return app->package.version;
    }
}

static void status_icon(Canvas *canvas, InstallState state, int x, int y) {
    if (has_update_action(state)) category_icon(canvas,FILTER_UPDATES,x,y,accent);
    else if (installed_state(state)) check(canvas,x,y);
}

static const char *kind(const App *app) { return app->package.kind == PACKAGE_IZM ? "IZA" : "NRO"; }
static uint32_t kind_color(const App *app) { return app->package.kind == PACKAGE_IZM ? accent : nro_ink; }

static void tile_title(Canvas *canvas, int x, int y, int width, const char *title) {
    const Face *font = &canvas->art->fonts[NORMAL];
    char text[72];
    size_t length = strlen(title);
    if (length >= sizeof text) length = sizeof text - 1;
    memcpy(text,title,length);
    text[length] = 0;
    unsigned pixels = 0;
    for (size_t i = 0; i < length; ++i) pixels += font->advance[glyph_index(text[i])];
    if ((int)pixels > width) {
        unsigned ellipsis = 3 * font->advance[glyph_index('.')];
        while (length && (int)(pixels + ellipsis) > width)
            pixels -= font->advance[glyph_index(text[--length])];
        memcpy(text+length,"...",4);
    }
    label(canvas,x,y,width,NORMAL,ink,text);
}

static void card(Canvas *canvas, int x, int y, int width, const App *app, bool focused) {
    static const uint32_t tones[] = {0xff94504d,0xff7a408e,0xff925b62,0xff6543a4,0xff847b36};
    unsigned color = 0;
    for (const unsigned char *ch = (const unsigned char *)app->package.id; *ch; ++ch) color = color*31 + *ch;
    rounded(canvas,x,y,width,CARD_H,16,focused?accent:edge,focused?accent:edge);
    int border = focused ? 3 : 1;
    rounded(canvas,x+border,y+border,width-2*border,CARD_H-2*border,14,
            tones[color%5],0xff170e22);
    enum { FORMAT_W = 48, FRAME_MAX = 166, FRAME_PAD = 6 };
    const char *format = kind(app);
    int format_x = x + width - FORMAT_W - 12;
    int format_width = text_ink_width(canvas,SMALL,format);
    rounded(canvas,format_x,y+14,FORMAT_W,28,7,bar,bar);
    label(canvas,format_x+(FORMAT_W-format_width)/2,y+16,FORMAT_W,SMALL,kind_color(app),format);
    int frame = width - 24;
    if (frame > FRAME_MAX) frame = FRAME_MAX;
    int frame_x = x + (width-frame)/2, frame_y = y + 137 - frame/2;
    rounded(canvas,frame_x,frame_y,frame,frame,14,0xff35223e,0xff28162f);
    cover(canvas,frame_x+FRAME_PAD,frame_y+FRAME_PAD,app,frame-2*FRAME_PAD);
    rectangle(canvas,x+16,y+231,width-32,1,focused?accent:edge);
    tile_title(canvas,x+14,y+239,width-28,app->package.title);
    status_icon(canvas,app->state,x+15,y+269);
    int inset = installed_state(app->state) ? 44 : 15;
    label(canvas,x+inset,y+266,width-inset-8,SMALL,status_color(app->state),tile_status(app));
}

static const char *repository_host(const char *url, char host[64]) {
    const char *start = url + 8;
    size_t size = strcspn(start, "/");
    if (size >= 64) size = 63;
    memcpy(host, start, size);
    host[size] = 0;
    if (!strcmp(host,"github.com")) return "GitHub";
    if (!strcmp(host,"gitlab.com")) return "GitLab";
    if (!strcmp(host,"codeberg.org")) return "Codeberg";
    if (!strcmp(host,"bitbucket.org")) return "Bitbucket";
    return host;
}

static int detail_action_width(const App *app) {
    return app->state == UPDATE_AVAILABLE ? 476 : 252;
}

static void update_button(Canvas *canvas, int x, int y, int width, const App *app) {
    char from[64], to[64], caption[128];
    if (!strcmp(app->installed_version,app->package.version)) {
        snprintf(caption,sizeof caption,"Reinstall %s",app->package.version);
        action_button(canvas,x,y,width,"A",caption,true);
        return;
    }
    snprintf(from,sizeof from,"Update %s",app->installed_version);
    snprintf(to,sizeof to,"to %s",app->package.release_url[0] ? "latest" : app->package.version);
    snprintf(caption,sizeof caption,"%s %s",from,to);
    if (text_width(canvas,NORMAL,caption) <= width-61)
        action_button(canvas,x,y,width,"A",caption,true);
    else {
        action_button(canvas,x,y,width,"A","",true);
        label(canvas,x+53,y+1,width-61,SMALL,background,from);
        label(canvas,x+53,y+21,width-61,SMALL,background,to);
    }
}

static void detail(Canvas *canvas, const Store *store, const App *app, const View *view) {
    label(canvas,CARD_X,48,790,LARGE,ink,app->package.title);
    rectangle(canvas,CARD_X,105,952,1,edge);
    rectangle(canvas,CARD_X,132,222,386,panel);
    cover(canvas,CARD_X+21,153,app,180);
    label(canvas,CARD_X+22,356,178,NORMAL,kind_color(app),kind(app));
    wrap(canvas,CARD_X+22,400,188,2,SMALL,status_color(app->state),state_name(app));
    status_icon(canvas,app->state,CARD_X+23,460);

    int x = CARD_X + 258;
    label(canvas,x,133,640,MEDIUM,ink,"About");
    wrap(canvas,x,180,675,5,NORMAL,muted,app->package.description);
    char repository[RELEASE_URL_MAX], host[64];
    store_repository(&app->package, repository);
    if (repository[0]) {
        const char *platform = repository_host(repository, host);
        const char *project = strchr(repository+8, '/');
        rounded(canvas,x,333,670,66,12,edge,edge);
        rounded(canvas,x+1,334,668,64,11,panel,bar);
        label(canvas,x+17,339,560,SMALL,accent,platform);
        label(canvas,x+17,365,560,SMALL,ink,project ? project+1 : repository);
        rounded(canvas,x+615,350,32,32,14,edge,edge);
        label(canvas,x+625,354,18,SMALL,accent,"R");
    }
    label(canvas,x,414,350,SMALL,dim,"Publisher");
    label(canvas,x,440,350,NORMAL,ink,app->package.author);
    if (store_has_versions(store,app) && !install_queue_contains(&view->downloads,app->package.id)) {
        rounded(canvas,900,409,300,67,12,edge,edge);
        rounded(canvas,901,410,298,65,11,panel,bar);
        label(canvas,916,415,220,SMALL,accent,"Versions");
        char catalog[48];
        snprintf(catalog,sizeof catalog,"Catalog %s",app->package.version);
        label(canvas,916,441,226,SMALL,ink,catalog);
        rounded(canvas,1144,426,42,32,14,edge,edge);
        label(canvas,1153,430,32,SMALL,accent,"ZR");
    } else {
        label(canvas,x+385,414,280,SMALL,dim,"Catalog version");
        wrap(canvas,x+385,437,280,2,NORMAL,ink,app->package.version);
    }
    if (app->installed_version[0]) {
        char installed[80];
        snprintf(installed,sizeof installed,"Installed %s",app->installed_version);
        wrap(canvas,x+385,497,280,2,SMALL,dim,installed);
    }
    char size[72];
    uint64_t bytes = 0;
    for (unsigned i = 0; i < app->package.count; ++i) bytes += app->package.files[i].bytes;
    if (app->package.kind == PACKAGE_ZIP_NRO) bytes = app->package.zip_bytes;
    snprintf(size,sizeof size,"%.1f MiB  /  %s",(double)bytes / (1024.0 * 1024.0),
        app->package.kind == PACKAGE_ZIP_NRO ? "ZIP package" : app->package.release_url[0] ? "GitHub release" : "Package on SD");
    label(canvas,x,489,370,SMALL,muted,size);
    char destination[STORE_PATH];
    unsigned slot=(unsigned)(app-store->apps);
    if (store_source_count(store,slot)>1) {
        char source[RELEASE_URL_MAX];
        store_source_label(store,slot,source,sizeof source);
        label(canvas,x,516,670,SMALL,dim,source);
    } else if (!app->legacy_zip_path && store_custom_destination(&app->package,destination))
        label(canvas,x,515,370,SMALL,dim,destination);
    if (app->receipt_only)
        label(canvas,x,516,670,SMALL,dim,"Saved installation. Catalog entry unavailable.");
    const char *action = detail_action(app,view);
    int button_width = detail_action_width(app);
    if (action) {
        if (!queue_engaged(view) && app->state==UPDATE_AVAILABLE && managed(app))
            update_button(canvas,x,550,button_width,app);
        else action_button(canvas,x,550,button_width,"A",action,true);
    } else if (install_queue_contains(&view->downloads,app->package.id)) {
        label(canvas,x,565,500,SMALL,accent,"In the download queue");
    }
    if (managed(app) && !view->busy && !queue_engaged(view)) {
        int remove_x = action ? x+button_width+13 : x;
        action_button(canvas,remove_x,550,180,"X","Remove",false);
    }
    if (app->state == EXTERNAL)
        label(canvas,x,550,670,NORMAL,muted,"Installed manually. Update this copy manually.");
    if (app->state == UNAVAILABLE)
        wrap(canvas,x,550,670,2,SMALL,warning,"Cannot access this installation. Check the app folder on SD.");
}

enum {
    SETTINGS_Y = 124, SETTINGS_STEP = 80, SETTINGS_W = 952, SETTINGS_H = 70,
    CATALOG_SETTINGS_Y = 112, CATALOG_SETTINGS_STEP = 54, CATALOG_SETTINGS_H = 49,
    CATALOG_TOGGLE_X = 1102, CATALOG_TOGGLE_W = 103
};

static const char raw_github_prefix[] = "https://raw.githubusercontent.com/";

static const char *catalog_address_label(const CatalogSource *source) {
    if (!strncmp(source->url, raw_github_prefix, sizeof raw_github_prefix - 1))
        return source->url + sizeof raw_github_prefix - 1;
    return source->url;
}

static const char *catalog_title(const CatalogSource *source, char title[RELEASE_URL_MAX]) {
    if (source->community) return "Switch 2 Homebrew Catalog";
    const char *owner = catalog_address_label(source);
    if (owner != source->url) {
        const char *repo = strchr(owner, '/');
        const char *end = repo ? strchr(repo + 1, '/') : NULL;
        if (end) {
            snprintf(title, RELEASE_URL_MAX, "%.*s", (int)(end - owner), owner);
            return title;
        }
    }
    const char *host = strstr(source->url, "://");
    host = host ? host + 3 : source->url;
    snprintf(title, RELEASE_URL_MAX, "%.*s", (int)strcspn(host, "/"), host);
    return title;
}

static void settings(Canvas *canvas, const Store *store, const View *view) {
    label(canvas,CARD_X,34,850,LARGE,ink,"Settings");
    rectangle(canvas,CARD_X,97,SETTINGS_W,1,edge);
    static const char titles[SETTINGS_COUNT][28] = {
        "Catalogs", "Check for app updates", "Test GitHub connection", "Check for Cheese updates", "About"
    };
    const App *self = store_self_entry(store);
    const char *update_status = !store->update_checked ? "Check the latest official release" :
        self && self->state == UPDATE_AVAILABLE ? "An official Cheese update is available" :
        "Latest stable release checked";
    char source_status[96];
    snprintf(source_status, sizeof source_status, "%u of %u sources enabled",
             store_enabled_online_catalogs(&view->settings) + view->settings.sd_enabled, view->settings.count + 1);
    const char *descriptions[SETTINGS_COUNT] = {
        source_status,
        "Update apps and thumbnails from enabled sources",
        view->github[0] ? view->github : "Check DNS, HTTPS and the GitHub release server",
        update_status, build_version_label
    };
    for (unsigned i = 0; i < SETTINGS_COUNT; ++i) {
        int y = SETTINGS_Y + (int)i * SETTINGS_STEP;
        rectangle(canvas,CARD_X,y,SETTINGS_W,SETTINGS_H,panel);
        outline(canvas,CARD_X,y,SETTINGS_W,SETTINGS_H,view->settings_row == i ? 2 : 1,
                view->settings_row == i ? accent : edge);
        label(canvas,CARD_X+18,y+8,880,NORMAL,ink,titles[i]);
        label(canvas,CARD_X+18,y+37,908,SMALL,muted,descriptions[i]);
        if (i == SETTINGS_CATALOGS) label(canvas,1191,y+18,21,NORMAL,accent,">");
    }
    label(canvas,CARD_X,540,SETTINGS_W,SMALL,muted,view->network[0] ? view->network : "Switch system connection");
    label(canvas,CARD_X,565,SETTINGS_W,SMALL,dim,view->addresses);
}

static void catalog_settings(Canvas *canvas, const Store *store, const View *view) {
    label(canvas,CARD_X,30,850,LARGE,ink,"Catalogs");
    char count[96];
    snprintf(count, sizeof count, "%u of %u sources enabled",
             store_enabled_online_catalogs(&view->settings) + view->settings.sd_enabled, view->settings.count + 1);
    label(canvas,CARD_X,78,SETTINGS_W,SMALL,muted,count);
    if (view->catalogs_dirty) action_button(canvas,794,44,178,"-","Discard",false);
    action_button(canvas,988,44,246,"ZL","Use only this",false);
    for (unsigned i = 0; i <= view->settings.count; ++i) {
        bool sd = i == view->settings.count;
        const CatalogSource *source = sd ? NULL : &view->settings.sources[i];
        bool selected = i == view->catalog_row;
        bool enabled = sd ? view->settings.sd_enabled : source->enabled;
        int y = CATALOG_SETTINGS_Y + (int)i * CATALOG_SETTINGS_STEP;
        rectangle(canvas,CARD_X,y,SETTINGS_W,CATALOG_SETTINGS_H,panel);
        outline(canvas,CARD_X,y,SETTINGS_W,CATALOG_SETTINGS_H,selected ? 2 : 1,selected ? accent : edge);
        char title[RELEASE_URL_MAX];
        const char *name = sd ? "SD card" : catalog_title(source, title);
        const char *description = sd ? (store->local_catalog_available ? "Local catalog.tsv found" :
            "Copy catalog.tsv to SD:" STORE_CATALOG_DIR "/") : catalog_address_label(source);
        label(canvas,CARD_X+18,y,778,NORMAL,ink,name);
        label(canvas,CARD_X+18,y+24,794,SMALL,muted,description);
        uint32_t color = enabled ? success : bar;
        rounded(canvas,CATALOG_TOGGLE_X,y+8,CATALOG_TOGGLE_W,33,8,color,color);
        const char *status = enabled ? "On" : "Off";
        int width = text_width(canvas,SMALL,status);
        label(canvas,CATALOG_TOGGLE_X+(CATALOG_TOGGLE_W-width)/2,y+12,width+2,SMALL,
              enabled ? background : muted,status);
    }
}

static Command empty_catalog_action(const View *view) {
    if (store_enabled_online_catalogs(&view->settings)) return REFRESH;
    if (store_community_catalog(&view->settings) < view->settings.count) return ENABLE_COMMUNITY;
    return NO_JOB;
}

static void empty_catalog(Canvas *canvas, const View *view, int left) {
    Command action = empty_catalog_action(view);
    rounded(canvas,left,154,1234-left,192,14,panel,bar);
    const char *title = action == REFRESH ? "Catalog unavailable" : "Browse homebrew";
    const char *description = action == REFRESH ? "Retry the connection or choose another catalog." :
        action == ENABLE_COMMUNITY ? "Open the Switch 2 Homebrew Catalog to see available apps." :
        "Choose or add a source to see available apps.";
    label(canvas,left+WELCOME_INSET,177,850,MEDIUM,ink,title);
    label(canvas,left+WELCOME_INSET,223,850,NORMAL,muted,description);
    int catalog_x = left + WELCOME_INSET;
    if (action != NO_JOB) {
        action_button(canvas,catalog_x,WELCOME_ACTION_Y,WELCOME_PRIMARY_W,
                      action == REFRESH ? "Y" : "A",action == REFRESH ? "Retry" : "Open community catalog",true);
        catalog_x += WELCOME_PRIMARY_W + WELCOME_GAP;
    }
    action_button(canvas,catalog_x,WELCOME_ACTION_Y,WELCOME_CATALOGS_W,"X","Catalogs",action == NO_JOB);
}

static bool settings_screen(Screen screen) {
    return screen == SETTINGS || screen == CATALOG_SETTINGS || screen == SETTINGS_RESULT ||
           screen == CONFIRM_REMOVE_CATALOG;
}

static void draw_github_mark(Canvas *canvas, int x, int y, uint32_t color) {
    for (unsigned row = 0; row < sizeof github_mark / sizeof *github_mark; ++row)
        for (unsigned col = 0; col < sizeof *github_mark; ++col)
            over(&canvas->pixels[(px(y)+row)*canvas->stride+px(x)+col],color,github_mark[row][col]);
}

static void dim_screen(Canvas *canvas) {
    for (int y = 0; y < SCREEN_HEIGHT; ++y)
        for (int x = 0; x < SCREEN_WIDTH; ++x) {
            over(&canvas->pixels[y*canvas->stride+x],background,177);
        }
}

static void dialog(Canvas *canvas, const Store *store, const App *app, const View *view) {
    dim_screen(canvas);
    if (view->screen == ABOUT) {
        rounded(canvas,220,114,840,472,16,panel,bar);
        label(canvas,252,140,760,LARGE,ink,"IZ2S Cheese");
        int version_width = text_width(canvas,NORMAL,build_version_label);
        label(canvas,1028-version_width,152,version_width+2,NORMAL,accent,build_version_label);
        label(canvas,252,200,760,NORMAL,muted,"Developer: IZMYSH");
        static const struct { char title[16], url[64]; } links[] = {
            {"Author", "https://github.com/byizmysh"},
            {"IZ2S Cheese", "https://github.com/byizmysh/iz2s-cheese"},
            {"IZ2S Platform", "https://github.com/byizmysh/IZ2S-Platform"}
        };
        for (unsigned i = 0; i < sizeof links / sizeof links[0]; ++i) {
            int y = 247 + (int)i * 81;
            rounded(canvas,252,y,776,67,10,panel,bar);
            draw_github_mark(canvas,268,y+21,ink);
            label(canvas,310,y+6,700,SMALL,muted,links[i].title);
            label(canvas,310,y+29,700,NORMAL,ink,links[i].url);
        }
        action_button(canvas,795,508,232,"B","Back",false);
        return;
    }
    if (view->screen == REPOSITORY && app && (!view->busy || view->minimized)) {
        char url[RELEASE_URL_MAX], host[64];
        store_repository(&app->package,url);
        rounded(canvas,102,80,1076,532,16,panel,bar);
        label(canvas,132,105,1016,MEDIUM,ink,"Repository");
        label(canvas,132,157,1016,NORMAL,accent,repository_host(url,host));
        label(canvas,132,196,1016,NORMAL,ink,app->package.title);
        wrap(canvas,132,232,1016,12,SMALL,muted,url);
        action_button(canvas,920,549,225,"B","Back",false);
        return;
    }
    if (!view->busy && view->screen == SETTINGS_RESULT) {
        rounded(canvas,182,150,916,420,16,panel,bar);
        label(canvas,212,180,856,MEDIUM,ink,view->result_title);
        wrap(canvas,212,240,856,6,NORMAL,view->failure?warning:success,view->message);
        label(canvas,212,440,856,SMALL,muted,view->network);
        label(canvas,212,472,856,SMALL,muted,view->addresses);
        const App *self = store_self_entry(store);
        if (view->update_result && self && self->state == UPDATE_AVAILABLE)
            update_button(canvas,312,510,504,self);
        action_button(canvas,842,510,225,"B","Back",false);
        return;
    }
    if (view->busy && view->download_title[0]) {
        rounded(canvas,194,163,892,394,16,panel,bar);
        const char *phase = view->message;
        if (view->cancellable && view->installing_zip)
            phase = view->percent >= 99 ? "Finishing installation" : view->percent >= 49 ? "Unpacking ZIP" :
                    view->local_zip ? "Reading ZIP" : "Downloading ZIP";
        label(canvas,230,193,820,SMALL,muted,phase);
        wrap(canvas,230,230,824,2,MEDIUM,ink,view->download_title);
        label(canvas,230,318,590,NORMAL,muted,view->local_zip ? "Package on SD" : "GitHub release");
        char progress[24];
        snprintf(progress,sizeof progress,"%u%%",view->percent);
        label(canvas,935,310,119,LARGE,accent,progress);
        rectangle(canvas,230,374,820,12,edge);
        rectangle(canvas,230,374,(int)view->percent*820/100,12,success);
        action_button(canvas,582,452,220,"B","Minimize",false);
        if (view->cancellable) action_button(canvas,830,452,220,"X","Cancel",false);
        return;
    }
    rectangle(canvas,346,228,588,264,panel);
    outline(canvas,346,228,588,264,2,edge);
    if (view->busy) {
        label(canvas,376,254,540,MEDIUM,ink,view->message);
        rectangle(canvas,376,350,528,12,bar);
        rectangle(canvas,376,350,(int)view->percent*528/100,12,success);
        if (view->percent) {
            char progress[24];
            snprintf(progress,sizeof progress,"%u%%",view->percent);
            label(canvas,376,382,106,NORMAL,muted,progress);
        }
        return;
    }
    if (view->screen == CONFIRM_COMPATIBILITY) {
        label(canvas,376,254,530,MEDIUM,ink,"IZA compatibility");
        wrap(canvas,376,308,528,3,NORMAL,muted,
            "This app needs a compatible IZ2S runtime. A homebrew menu that only runs NRO cannot open IZA apps.");
        action_button(canvas,366,415,220,"A","Continue",true);
        action_button(canvas,660,415,235,"B","Cancel",false);
        return;
    }
    if (view->screen == CONFIRM_REMOVE_CATALOG) {
        const CatalogSource *source = &view->settings.sources[view->catalog_row];
        char title[RELEASE_URL_MAX];
        label(canvas,376,254,530,MEDIUM,ink,"Remove this catalog?");
        label(canvas,376,312,531,NORMAL,muted,catalog_title(source,title));
        label(canvas,376,348,531,SMALL,muted,catalog_address_label(source));
    } else {
        label(canvas,376,254,530,MEDIUM,ink,"Remove this app?");
        label(canvas,376,312,531,NORMAL,muted,app->package.title);
        label(canvas,376,348,531,SMALL,muted,"Saved data stays on the SD card.");
    }
    action_button(canvas,366,415,220,"A","Remove",true);
    action_button(canvas,660,415,235,"B","Cancel",false);
}

static const char *download_status(const Download *job, const View *view) {
    switch (job->state) {
        case DOWNLOAD_WAITING: return "Waiting";
        case DOWNLOAD_RUNNING:
            if (!view->cancellable) return "Cancelling";
            if (view->percent>=99) return "Finishing";
            if (view->installing_zip && view->percent>=49) return "Installing ZIP";
            return job->url[0] ? "Downloading" : "Installing";
        case DOWNLOAD_INSTALLED: return "Installed";
        case DOWNLOAD_FAILED: return "Failed";
        default: return "Cancelled";
    }
}

static void draw_downloads(Canvas *canvas, const View *view) {
    const InstallQueue *queue=&view->downloads;
    label(canvas,CARD_X,44,700,LARGE,ink,"Downloads");
    char count[64];
    unsigned waiting=install_queue_waiting(queue);
    bool full=waiting+(install_queue_active(queue)>=0)==INSTALL_QUEUE_CAPACITY;
    snprintf(count,sizeof count,"%u waiting%s",waiting,full ? "  |  Queue full" : "");
    label(canvas,CARD_X,105,400,SMALL,muted,count);
    unsigned start=view->download_row / DOWNLOAD_ROWS * DOWNLOAD_ROWS;
    const Download *job=NULL;
    for (unsigned i=start;i<queue->count && i<start+DOWNLOAD_ROWS;++i) {
        const Download *row=&queue->jobs[i];
        int y=DOWNLOAD_Y+(int)(i-start)*DOWNLOAD_STEP;
        bool selected=i==view->download_row;
        rounded(canvas,CARD_X,y,952,55,10,selected?bar:panel,selected?accent:bar);
        label(canvas,CARD_X+18,y+11,352,NORMAL,ink,row->title);
        const char *version=row->selection.count ? row->selection.version : row->latest ? "Latest" : row->version;
        label(canvas,658,y+14,153,SMALL,muted,version);
        uint32_t color=row->state==DOWNLOAD_FAILED ? warning :
                       row->state==DOWNLOAD_INSTALLED ? success : accent;
        label(canvas,820,y+13,205,SMALL,color,download_status(row,view));
        if (row->state==DOWNLOAD_RUNNING) {
            char percent[16];
            snprintf(percent,sizeof percent,"%u%%",view->percent);
            label(canvas,1125,y+13,80,SMALL,accent,percent);
            rectangle(canvas,1028,y+28,85,4,edge);
            rectangle(canvas,1028,y+28,(int)view->percent*85/100,4,success);
        }
        if (selected) job=row;
    }
    if (!queue->count) label(canvas,CARD_X,200,880,MEDIUM,muted,"No downloads yet.");
    if (job && job->message[0])
        wrap(canvas,CARD_X,542,935,3,SMALL,job->state==DOWNLOAD_FAILED?warning:muted,job->message);
    if (queue->count>DOWNLOAD_ROWS) {
        if (start) action_button(canvas,968,479,120,"L","Prev",false);
        if (start+DOWNLOAD_ROWS<queue->count) action_button(canvas,1103,479,121,"R","Next",false);
    }
    rectangle(canvas,0,654,LAYOUT_WIDTH,LAYOUT_HEIGHT-654,bar);
    rectangle(canvas,0,654,LAYOUT_WIDTH,1,edge);
    footer_key(canvas,FOOTER_EXIT_X,"+","Exit",false);
    if (job && (job->state==DOWNLOAD_WAITING ||
        (job->state==DOWNLOAD_RUNNING && view->cancellable)))
        footer_key(canvas,490,"X",job->state==DOWNLOAD_WAITING ? "Remove job" : "Cancel download",false);
    footer_key(canvas,FOOTER_BACK_X,"B",queue_engaged(view)?"Minimize":"Back",false);
}

enum { VERSION_ROWS=6, VERSION_Y=145, VERSION_STEP=61 };

static unsigned version_rows(const VersionList *list) {
    return list->count + (list->next_page!=0);
}

static void draw_versions(Canvas *canvas, const View *view, const App *app) {
    const VersionList *list=&view->versions;
    label(canvas,CARD_X,35,675,LARGE,ink,"Versions");
    label(canvas,CARD_X,95,665,NORMAL,muted,app->package.title);
    if (app->installed_version[0]) {
        char installed[64];
        snprintf(installed,sizeof installed,"Installed %s",app->installed_version);
        label(canvas,938,95,288,SMALL,success,installed);
    }
    if (view->versions_waiting || view->versions_loading) {
        label(canvas,CARD_X,234,930,MEDIUM,muted,view->versions_waiting ?
              "Waiting for the current download to finish..." : "Checking available versions...");
        action_button(canvas,CARD_X,323,210,"B","Cancel",false);
        return;
    }
    if (view->screen==CONFIRM_VERSION) {
        const Package *p=&list->items[view->version_row].package;
        bool rollback=store_is_rollback(app->installed_version,p->version);
        char prompt[128];
        if (!strcmp(app->installed_version,p->version))
            snprintf(prompt,sizeof prompt,"Reinstall version %s?",p->version);
        else if (app->installed_version[0])
            snprintf(prompt,sizeof prompt,"%s %s to %s?",rollback?"Roll back from":"Switch from",app->installed_version,p->version);
        else snprintf(prompt,sizeof prompt,"Install version %s?",p->version);
        rounded(canvas,CARD_X,172,952,300,16,panel,bar);
        wrap(canvas,302,206,876,2,MEDIUM,ink,prompt);
        if (p->kind==PACKAGE_IZM && !view->inside_iz2s)
            wrap(canvas,302,299,865,2,NORMAL,muted,"This app requires the IZ2S runtime. Older releases may use a different save format.");
        else if (app->installed_version[0])
            wrap(canvas,302,299,865,2,NORMAL,muted,"This replaces the installed build. Older releases may use a different save format.");
        action_button(canvas,302,392,280,"A",rollback?"Roll back":"Install",true);
        action_button(canvas,606,392,202,"B","Cancel",false);
        return;
    }
    unsigned start=view->version_row/VERSION_ROWS*VERSION_ROWS, count=version_rows(list);
    for (unsigned row=start;row<count && row<start+VERSION_ROWS;++row) {
        int y=VERSION_Y+(int)(row-start)*VERSION_STEP;
        bool selected=row==view->version_row;
        if (selected) {
            rounded(canvas,CARD_X,y,952,53,10,accent,accent);
            rounded(canvas,CARD_X+2,y+2,948,49,9,edge,panel);
        } else rounded(canvas,CARD_X,y,952,53,10,panel,bar);
        if (row==list->count) {
            label(canvas,CARD_X+18,y+12,800,NORMAL,accent,list->notice[0]?"Retry GitHub":"Load more releases");
            continue;
        }
        const AppVersion *item=&list->items[row];
        const Package *p=&item->package;
        label(canvas,CARD_X+18,y+12,320,NORMAL,ink,p->version);
        label(canvas,614,y+15,145,SMALL,muted,item->catalog?"Catalog":"GitHub");
        if (!strcmp(app->installed_version,p->version)) label(canvas,762,y+15,130,SMALL,success,"Installed");
        if (item->preview) label(canvas,889,y+15,118,SMALL,warning,"Pre-release");
        else if (!row) label(canvas,889,y+15,118,SMALL,accent,list->notice[0]?"Default":"Latest");
        uint64_t bytes=p->kind==PACKAGE_ZIP_NRO ? p->zip_bytes : p->files[0].bytes;
        for (unsigned i=1;i<p->count;++i) bytes+=p->files[i].bytes;
        char size[48];
        const char *format=p->kind==PACKAGE_ZIP_NRO ? "ZIP" : p->kind==PACKAGE_NRO ? "NRO" : "IZA";
        snprintf(size,sizeof size,"%s   %.1f MiB",format,(double)bytes/1048576);
        label(canvas,1020,y+15,184,SMALL,muted,size);
    }
    if (list->notice[0]) wrap(canvas,CARD_X,523,925,2,SMALL,muted,list->notice);
    if (count>VERSION_ROWS) {
        char page[40];
        snprintf(page,sizeof page,"%u / %u",start/VERSION_ROWS+1,(count-1)/VERSION_ROWS+1);
        label(canvas,644,596,122,SMALL,muted,page);
    }
    if (start) action_button(canvas,CARD_X,585,175,"L","Previous",false);
    if (start+VERSION_ROWS<count) action_button(canvas,466,585,148,"R","Next",false);
    action_button(canvas,777,585,221,"A",view->version_row==list->count?"Load":"Select",true);
    action_button(canvas,1015,585,209,"B","Back",false);
}

static Command version_input(View *view, unsigned buttons) {
    if (view->versions_loading) return (buttons&BTN_B) ? CANCEL_DOWNLOAD : NO_JOB;
    if (buttons&BTN_B) {
        view->versions_waiting=false;
        view->screen=view->screen==CONFIRM_VERSION ? VERSIONS : DETAILS;
        return NO_JOB;
    }
    if (view->versions_waiting) return NO_JOB;
    if (view->screen==CONFIRM_VERSION) {
        if (!(buttons&BTN_A)) return NO_JOB;
        view->screen=DETAILS;
        return INSTALL_VERSION;
    }
    unsigned row=view->version_row, count=version_rows(&view->versions);
    if ((buttons&BTN_UP) && row) --view->version_row;
    else if ((buttons&BTN_DOWN) && row+1<count) ++view->version_row;
    else if ((buttons&BTN_L) && row>=VERSION_ROWS) view->version_row-=VERSION_ROWS;
    else if ((buttons&BTN_R) && (row/VERSION_ROWS+1)*VERSION_ROWS<count)
        view->version_row=(row/VERSION_ROWS+1)*VERSION_ROWS;
    else if ((buttons&BTN_A) && row<count) {
        if (row==view->versions.count) return LOAD_VERSIONS;
        view->screen=CONFIRM_VERSION;
    }
    return NO_JOB;
}

/* Fit the title to the plate without changing its height or the badge.
 * Sample the font masks directly so the background stays untouched. */
static void brand_title(Canvas *canvas, int x, int y, int width) {
    const char title[]="IZ2S Cheese";
    const Face *font=&canvas->art->fonts[NORMAL];
    int natural=text_ink_width(canvas,NORMAL,title);
    if (natural<=0 || width<=0) return;
    int at=0;
    uint32_t color=accent;
    for (const char *p=title;*p;++p) {
        unsigned ch=glyph_index(*p);
        int advance=font->advance[ch];
        int left=px(x)+px(at)*width/natural;
        int source=px(advance+2);
        if (source>FONT_CELL_WIDTH) source=FONT_CELL_WIDTH;
        int target=source*width/natural;
        if (left+target>=SCREEN_WIDTH) return;
        if (*p==' ') color=ink;
        for (int col=0;col<target;++col) {
            unsigned u=icon_coord(col,target,source);
            for (int row=0;row<px(font_height[NORMAL]);++row) {
                const uint8_t *mask=font->mask[ch][row]+(u>>8);
                unsigned alpha=icon_mix(mask[0],mask[1],u&255);
                if (!alpha) continue;
                UiPixel *pixel=canvas->pixels+(px(y)+row)*canvas->stride+left+col;
                over(pixel,color,alpha);
                over(pixel+1,color,alpha);
            }
        }
        at+=advance;
    }
}

/* Align the badge and plate with the edges of the active category row. */
static void draw_brand(Canvas *canvas, int rail, bool compact) {
    const Artwork *art=canvas->art;
    enum { gap=6, padding=12 };
    int left=compact ? 12+(rail-20-BRAND_SIZE)/2 : RAIL_ROW_X, top=31;
    if (art->brand_loaded) {
        for (int row=0;row<BRAND_PIXELS;++row)
            for (int col=0;col<BRAND_PIXELS;++col) {
                uint32_t color=art->brand[row*BRAND_PIXELS+col];
                over(canvas->pixels+(px(top)+row)*canvas->stride+px(left)+col,color,color>>24);
            }
    } else label(canvas,left+8,top+9,BRAND_SIZE-8,MEDIUM,accent,"IZ");
    if (!compact) {
        int plate_x=left+BRAND_SIZE+gap;
        int plate_width=rail-RAIL_ROW_RIGHT_INSET-plate_x;
        int width=plate_width-2*padding;
        int x=plate_x+padding-1;
        /* Keep the backing level with the original mouse badge. */
        rounded(canvas,plate_x,top,plate_width,BRAND_SIZE,12,0xff785363,0xff523846);
        rounded(canvas,plate_x+1,top+1,plate_width-2,BRAND_SIZE-2,11,0xff53324a,0xff321e2c);
        brand_title(canvas,x,top+3,width);
        const char tag[]="HOMEBREW";
        int tracking=width-text_ink_width(canvas,SMALL,tag);
        /* Add one physical pixel to both stems and crossbars. A logical
         * pixel would alternate between one and two pixels at 1080p. */
        for (int i=0,at=x;tag[i];++i) {
            char glyph[]={tag[i],0};
            int position=at+i*tracking/(int)(sizeof tag-2);
            for (int dy=0;dy<=1;++dy)
                for (int dx=0;dx<=1;++dx) {
                    Canvas stroke=*canvas;
                    stroke.pixels+=dy*canvas->stride+dx;
                    label(&stroke,position,top+30,24,SMALL,muted,glyph);
                }
            at+=text_width(canvas,SMALL,glyph);
        }
    }
    int inset=compact ? 10 : 16;
    rectangle(canvas,12+inset,100,rail-20-2*inset,1,edge);
}

/* The original gradient uses only 255 blend factors on each axis. Compute
 * each span once, then copy the scanline from RAM to the framebuffer. */
static void draw_background(UiPixel *pixels, unsigned stride) {
    UiPixel row[SCREEN_WIDTH];
    int previous=-1;
    for (int y = 0; y < SCREEN_HEIGHT; ++y) {
        int factor=255*y/SCREEN_HEIGHT;
        if (factor!=previous) {
            uint32_t left=blend(0xff521a62,0xff392154,factor);
            uint32_t right=blend(0xff59294d,0xff702b21,factor);
            int x=0;
            for (int step=0;step<255;++step) {
                int end=((step+1)*SCREEN_WIDTH+254)/255;
                uint32_t color=blend(left,right,step);
                while (x<end) paint(&row[x++],color);
            }
            previous=factor;
        }
        memcpy(pixels+y*stride,row,sizeof row);
    }
}

static void draw_page(UiPixel *pixels, unsigned stride, const Artwork *art, const Store *store, const View *view) {
    Canvas canvas = {pixels,stride,art};
    draw_background(pixels,stride);
    int rail = rail_width(view, store);
    bool compact = rail == RAIL_COMPACT;
    rounded(&canvas,12,16,rail-20,625,18,sidebar,bar);
    draw_brand(&canvas,rail,compact);
    if (view->screen == CATALOG && store->count) {
        for (unsigned i = 0; i < rail_rows(view); ++i) {
            int y = RAIL_ROW_Y + (int)i*RAIL_ROW_STEP;
            unsigned index=rail_filter(view,i);
            bool more=more_row(view,i);
            bool active = !more && view->filter == index;
            uint32_t color = active ? background : muted;
            if (active) rounded(&canvas,compact?18:RAIL_ROW_X,y,rail-(compact?32:RAIL_ROW_X+RAIL_ROW_RIGHT_INSET),
                                RAIL_ROW_H,10,accent,accent);
            unsigned icon=more ? FILTER_MORE : index<PINNED_FILTERS ? index : view->categories[index-PINNED_FILTERS].icon;
            const char *name=more ? "More" : filter_name(view,index);
            if (icon==FILTER_CUSTOM) {
                char initials[]={name[0],name[1],0};
                int center=compact?43:45;
                label(&canvas,center-text_width(&canvas,SMALL,initials)/2,y+10,38,SMALL,color,initials);
            } else category_icon(&canvas,icon,compact?31:33,y+10,color);
            if (!compact) {
                bool small=text_width(&canvas,NORMAL,name)>rail-90;
                label(&canvas,70,y+(small?10:8),rail-90,small?SMALL:NORMAL,color,name);
            }
            if (i == FILTER_UPDATES) {
                for (unsigned j = 0; j < store->count; ++j) {
                    if (!has_update_action(store->apps[j].state)) continue;
                    uint32_t dot = active ? background : accent;
                    rounded(&canvas,compact ? 54 : rail-44,y+7,10,10,5,dot,dot);
                    break;
                }
            }
        }
    }
    if (!compact) {
        draw_github_mark(&canvas,31,601,muted);
        label(&canvas,65,602,153,SMALL,muted,"@byizmysh");
    }
    if (view->screen==DOWNLOADS) {
        draw_downloads(&canvas,view);
        return;
    }
    if (view->cursor<view->count && (view->screen==VERSIONS || view->screen==CONFIRM_VERSION)) {
        draw_versions(&canvas,view,&store->apps[view->visible[view->cursor]]);
        return;
    }
    const App *app = view->count ? &store->apps[view->visible[view->cursor]] : NULL;
    bool modal = view->screen == ABOUT || view->screen == REPOSITORY ||
        view->screen == SETTINGS_RESULT || view->screen == CONFIRM_REMOVE_CATALOG ||
        (view->busy && !view->minimized) ||
        (app && (view->screen == CONFIRM_REMOVE || view->screen == CONFIRM_COMPATIBILITY));
    if (view->screen == CATALOG_SETTINGS || view->screen == CONFIRM_REMOVE_CATALOG) catalog_settings(&canvas,store,view);
    else if (view->screen == SETTINGS_RESULT && view->update_from_details && app) detail(&canvas,store,app,view);
    else if (settings_screen(view->screen) || view->screen == ABOUT) settings(&canvas,store,view);
    else if (app && view->screen != CATALOG) detail(&canvas,store,app,view);
    else {
        int left = catalog_x(rail), width = card_width(left);
        const char *heading=filter_name(view,view->filter);
        label(&canvas,left,view->search[0]?24:42,SEARCH_X-left-20,
              text_width(&canvas,LARGE,heading)>SEARCH_X-left-20 ? MEDIUM : LARGE,ink,heading);
        if (view->search[0] && store->count) {
            char results[32];
            snprintf(results,sizeof results,"%u %s",view->count,view->count == 1 ? "match" : "matches");
            int results_width = text_width(&canvas,SMALL,results);
            label(&canvas,left,72,results_width+2,SMALL,accent,results);
            int query_x = left+results_width+18;
            label(&canvas,query_x,72,SEARCH_X-query_x-20,SMALL,muted,view->search);
        }
        if (store->count && (!view->busy || queue_engaged(view))) {
            action_button(&canvas,SEARCH_X,HEADER_ACTION_Y,SEARCH_W,"ZR",view->search[0]?"Edit search":"Search",false);
            if (!queue_engaged(view))
                action_button(&canvas,CATALOGS_X,HEADER_ACTION_Y,CATALOGS_W,"X","Catalogs",false);
        }
        rectangle(&canvas,left,104,1234-left,1,edge);
        unsigned start = view->cursor / PAGE_SIZE * PAGE_SIZE;
        for (unsigned i = 0; i < PAGE_SIZE && start+i < view->count; ++i)
            card(&canvas,left+(int)i*(width+CARD_GAP),CARD_Y,width,
                 &store->apps[view->visible[start+i]],start+i == view->cursor);
        if (app) {
            rounded(&canvas,left,463,1234-left,112,14,panel,bar);
            int title_x = left+20, title_room = 545;
            label(&canvas,title_x,478,title_room,MEDIUM,ink,app->package.title);
            int title_width = text_width(&canvas,MEDIUM,app->package.title);
            int author_x = title_x + (title_width < title_room ? title_width : title_room) + 16;
            if (author_x < 880) {
                rounded(&canvas,author_x,491,5,5,2,accent,accent);
                label(&canvas,author_x+15,485,880-author_x,SMALL,dim,app->package.author);
            }
            wrap(&canvas,left+20,511,1234-left-42,2,NORMAL,muted,app->package.description);
            label(&canvas,905,485,288,SMALL,accent,state_name(app));
        } else if (!view->busy) {
            if (store->count && view->filter == FILTER_UPDATES && !view->search[0])
                wrap(&canvas,left,170,940,2,MEDIUM,muted,"No updates found for apps installed through Cheese.");
            else if (store->count) label(&canvas,left,170,940,MEDIUM,muted,
                view->search[0] ? "No apps match this search" : "No applications in this view");
            else empty_catalog(&canvas,view,left);
        }
        if (view->count > PAGE_SIZE) {
            int page_y = view->busy && view->minimized ? 576 : PAGE_Y;
            int page_height = view->busy && view->minimized ? 30 : PAGE_BUTTON_H;
            int text_y = view->busy && view->minimized ? page_y+1 : page_y+7;
            char pages[32];
            snprintf(pages,sizeof pages,"%u / %u",start/PAGE_SIZE+1,(view->count+PAGE_SIZE-1)/PAGE_SIZE);
            int left_edge = PAGE_PREV_X + PAGE_BUTTON_W;
            int room = PAGE_NEXT_X - left_edge;
            int size = NORMAL;
            if (text_width(&canvas,size,pages) > room - 12) {
                snprintf(pages,sizeof pages,"%u/%u",start/PAGE_SIZE+1,(view->count+PAGE_SIZE-1)/PAGE_SIZE);
                size = SMALL;
            }
            int offset = (room - text_width(&canvas,size,pages)) / 2;
            label(&canvas,left_edge+offset,text_y,room-offset,size,muted,pages);
            if (start) {
                rounded(&canvas,PAGE_PREV_X,page_y,PAGE_BUTTON_W,page_height,9,panel,bar);
                label(&canvas,PAGE_PREV_X+17,text_y,24,NORMAL,ink,"<");
            }
            if (start + PAGE_SIZE < view->count) {
                rounded(&canvas,PAGE_NEXT_X,page_y,PAGE_BUTTON_W,page_height,9,panel,bar);
                label(&canvas,PAGE_NEXT_X+17,text_y,24,NORMAL,ink,">");
            }
        }
    }
    if (view->busy && view->minimized) {
        rounded(&canvas,CARD_X,608,952,39,11,panel,bar);
        label(&canvas,CARD_X+14,612,130,SMALL,accent,view->cancellable ? (view->installing_zip ? "Installing ZIP" : "Downloading") : "Cancelling...");
        label(&canvas,CARD_X+150,612,queue_engaged(view)?320:430,SMALL,ink,view->download_title);
        if (queue_engaged(view)) {
            char queued[24];
            snprintf(queued,sizeof queued,"%u queued",install_queue_waiting(&view->downloads));
            label(&canvas,748,612,110,SMALL,muted,queued);
        }
        rectangle(&canvas,864,625,190,4,edge);
        rectangle(&canvas,864,625,(int)view->percent*190/100,4,success);
        char percent[16];
        snprintf(percent,sizeof percent,"%u%%",view->percent);
        label(&canvas,1068,612,65,SMALL,muted,percent);
        const char *shortcut = !queue_engaged(view) ? "Y Open" :
            view->screen==CATALOG && !view->search[0] ? "B Open" : "RS Open";
        label(&canvas,1142,612,80,SMALL,accent,shortcut);
    }
    if (!view->busy && view->message[0] && view->screen != SETTINGS_RESULT) {
        if (view->failure)
            wrap(&canvas,CARD_X,592,704,2,SMALL,warning,view->message);
        else label(&canvas,CARD_X,619,952,SMALL,success,view->message);
    }
    rectangle(&canvas,0,654,LAYOUT_WIDTH,LAYOUT_HEIGHT-654,bar);
    rectangle(&canvas,0,654,LAYOUT_WIDTH,1,edge);
    if (modal) {
        dialog(&canvas,store,app,view);
        return;
    }
    footer_key(&canvas,FOOTER_EXIT_X,"+","Exit",false);
    if (view->screen == CATALOG) {
        if (store->count) {
            footer_key(&canvas,27,"L / R","Categories",false);
            footer_key(&canvas,238,"ZL",compact?"Expand":"Compact",false);
        }
        if (!view->busy || queue_engaged(view))
            footer_key(&canvas,414,"Y",view->refresh_queued?"Check queued":"Check updates",false);
        else footer_key(&canvas,414,"Y","Download",false);
        if (view->count) footer_key(&canvas,778,"A","Details",true);
        if (!queue_engaged(view)) footer_key(&canvas,610,"-","Settings",false);
        footer_key(&canvas,FOOTER_BACK_X,"B",view->search[0]?"Clear search":"Downloads",false);
    } else if (view->screen == CATALOG_SETTINGS) {
        if (view->settings.count < STORE_MAX_CATALOGS) footer_key(&canvas,272,"X","Add URL",false);
        if (view->catalog_row == view->settings.count) {
            footer_key(&canvas,826,"A",view->settings.sd_enabled ? "Disable" : "Enable",true);
        } else if (view->catalog_row < view->settings.count) {
            const CatalogSource *source = &view->settings.sources[view->catalog_row];
            if (!source->community) {
                footer_key(&canvas,453,"Y","Edit URL",false);
                footer_key(&canvas,628,"R","Remove",false);
            }
            footer_key(&canvas,826,"A",source->enabled ? "Disable" : "Enable",true);
        }
        footer_key(&canvas,FOOTER_BACK_X,"B",view->catalogs_dirty ? "Apply" : "Back",false);
    } else if (view->screen == SETTINGS) {
        if (queue_engaged(view)) footer_key(&canvas,780,"RS","Downloads",false);
        else if (view->busy) footer_key(&canvas,780,"Y","Download",true);
        else footer_key(&canvas,824,"A","Select",true);
        footer_key(&canvas,FOOTER_BACK_X,"B","Back",false);
    } else {
        if (queue_engaged(view)) footer_key(&canvas,780,"RS","Downloads",false);
        else if (view->busy) footer_key(&canvas,780,"Y","Download",true);
        else if (view->screen == DETAILS && app) {
            footer_key(&canvas,375,"RS","Downloads",false);
            char url[RELEASE_URL_MAX];
            store_repository(&app->package,url);
            if (url[0]) footer_key(&canvas,780,"R","Repository",false);
            if (store_source_count(store,(unsigned)(app-store->apps))>1)
                footer_key(&canvas,578,"Y","Switch source",false);
        }
        footer_key(&canvas,FOOTER_BACK_X,"B","Back",false);
    }
}

void view_draw(UiPixel *pixels, unsigned stride, const Artwork *art, const Store *store, const View *view) {
    draw_page(pixels,stride,art,store,view);
    if (!view->confirm_exit) return;
    Canvas canvas={pixels,stride,art};
    dim_screen(&canvas);
    rounded(&canvas,300,225,680,270,16,panel,bar);
    label(&canvas,336,254,608,MEDIUM,ink,"Return to the launcher?");
    wrap(&canvas,336,313,608,3,NORMAL,muted,view->catalogs_dirty ?
        "Your unsaved catalog changes will be discarded." :
        "Exiting stops active downloads and clears the queue.");
    action_button(&canvas,336,415,280,"+","Exit",false);
    action_button(&canvas,644,415,300,"B","Stay",true);
}

static bool compatible_app(const App *app) {
#ifdef IZ_STORE_STANDALONE
    if (app->package.kind==PACKAGE_IZM) return false;
    return strcmp(app->package.id,"iz2s-cheese") || app->package.kind==PACKAGE_NRO;
#else
    return strcmp(app->package.id,"iz2s-cheese") || app->package.kind==PACKAGE_IZM;
#endif
}

static int category_order(const void *a, const void *b) {
    const Category *left=a, *right=b;
    if (left->icon!=right->icon) return (int)left->icon-(int)right->icon;
    return compare_file_names(left->name,right->name,true);
}

static unsigned restore_filter(const View *view, unsigned previous, const char *name) {
    if (previous<PINNED_FILTERS) return previous;
    for (unsigned i=0;i<view->category_count;++i)
        if (!strcasecmp(name,view->categories[i].name)) return PINNED_FILTERS+i;
    return FILTER_ALL;
}

static void collect_categories(View *view, const Store *store) {
    unsigned count=0;
    for (unsigned i=0;i<store->count;++i) {
        const App *app=&store->apps[i];
        const char *name=app->package.category;
        if (app->receipt_only || !compatible_app(app) || !*name) continue;
        unsigned icon=0;
        while (icon<FILTER_CUSTOM && strcasecmp(name,filters[icon])) ++icon;
        if (icon<PINNED_FILTERS) continue;
        Category *item=&view->categories[count++];
        item->icon=icon;
        strcpy(item->name,icon<FILTER_CUSTOM ? filters[icon] : name);
    }
    if (count>1) qsort(view->categories,count,sizeof(Category),category_order);
    unsigned unique=0;
    for (unsigned i=0;i<count;++i) {
        if (unique && !category_order(view->categories+i,view->categories+unique-1)) continue;
        if (unique!=i) view->categories[unique]=view->categories[i];
        ++unique;
    }
    view->category_count=unique;
}

static bool selected_filter(const View *view, const App *app) {
    if (app->receipt_only && view->filter!=FILTER_INSTALLED) return false;
    switch (view->filter) {
        case FILTER_INSTALLED: return installed_state(app->state);
        case FILTER_UPDATES: return has_update_action(app->state);
        case FILTER_ALL: return true;
        default: return !strcasecmp(app->package.category,filter_name(view,view->filter));
    }
}

static unsigned char search_fold(unsigned char ch) {
    return ch >= 'A' && ch <= 'Z' ? ch + 'a' - 'A' : ch;
}

static bool search_contains(const char *text, const char *word, size_t length) {
    for (; *text; ++text) {
        size_t i = 0;
        while (i < length && text[i] && search_fold(text[i]) == search_fold(word[i])) ++i;
        if (i == length) return true;
    }
    return false;
}

static const char search_spaces[] = " \t\r\n";

static bool search_matches(const Package *package, const char *query) {
    while (*query) {
        size_t length = strcspn(query,search_spaces);
        if (!search_contains(package->title,query,length) &&
            !search_contains(package->author,query,length) &&
            !search_contains(package->id,query,length)) return false;
        query += length;
        query += strspn(query,search_spaces);
    }
    return true;
}

bool view_focus_app(View *view, const Store *store, const char *id) {
    if (id && *id) {
        for (unsigned i = 0; i < view->count; ++i) {
            if (!strcmp(store->apps[view->visible[i]].package.id,id)) {
                view->cursor = i;
                return true;
            }
        }
    }
    return false;
}

void view_search(View *view, const Store *store, const char *query) {
    query += strspn(query,search_spaces);
    size_t length = strlen(query);
    while (length && strchr(search_spaces,query[length-1])) --length;
    if (length >= sizeof view->search) {
        length = sizeof view->search - 1;
        while (((unsigned char)query[length] & 0xc0) == 0x80) --length;
    }
    bool clearing = !length && view->search[0];
    if (!length && !clearing) return;
    if (length && !view->search[0]) {
        view->search_origin_filter = view->filter;
        view->search_origin_cursor = view->cursor;
        strcpy(view->search_origin_id,view->count ? store->apps[view->visible[view->cursor]].package.id : "");
        view->filter = FILTER_ALL;
    }
    if (clearing) view->filter = view->search_origin_filter;
    memcpy(view->search,query,length);
    view->search[length] = 0;
    view->cursor = clearing ? view->search_origin_cursor : 0;
    view_filter(view,store);
    if (clearing) view_focus_app(view,store,view->search_origin_id);
}

static void select_rows(View *view, const Store *store) {
    view->count=0;
    if (view->visible_capacity<store->count) return;
    for (unsigned i=0;i<store->count;++i)
        if (compatible_app(&store->apps[i]) && selected_filter(view,&store->apps[i]) &&
            search_matches(&store->apps[i].package, view->search)) view->visible[view->count++] = i;
    if (view->cursor >= view->count) view->cursor = view->count ? view->count-1 : 0;
    if (!view->count && !settings_screen(view->screen) && view->screen != ABOUT &&
        view->screen != DOWNLOADS) view->screen = CATALOG;
}

void view_filter(View *view, const Store *store) {
    char active[sizeof ((Category *)0)->name], origin[sizeof active];
    strcpy(active,filter_name(view,view->filter));
    strcpy(origin,filter_name(view,view->search_origin_filter));
    if (view->visible_capacity < store->count) {
        unsigned *next = malloc((size_t)store->count * (sizeof *next+sizeof(Category)));
        if (!next) {
            view->count=view->cursor=0;
            view->failure=true;
            snprintf(view->message,sizeof view->message,"Not enough memory to display catalog.");
            return;
        }
        free(view->visible);
        view->visible=next;
        view->visible_capacity=store->count;
        view->categories=(Category *)(next+store->count);
    }
    collect_categories(view,store);
    view->filter=restore_filter(view,view->filter,active);
    view->search_origin_filter=restore_filter(view,view->search_origin_filter,origin);
    select_rows(view,store);
}

static void open_catalogs(View *view) {
    view->saved_settings=view->settings;
    view->catalogs_back = view->screen;
    view->screen = CATALOG_SETTINGS;
}

static Command settings_action(View *view) {
    view->update_from_details = false;
    switch (view->settings_row) {
    case SETTINGS_CHEESE_UPDATE:
        view->update_result = false;
        return CHECK_STORE_UPDATE;
    case SETTINGS_CATALOGS: open_catalogs(view); break;
    case SETTINGS_NETWORK: return CHECK_NETWORK;
    case SETTINGS_ABOUT: view->screen = ABOUT; break;
    case SETTINGS_DOWNLOAD:
        if (view->settings.sd_enabled || store_enabled_online_catalogs(&view->settings)) return FETCH_LIST;
        open_catalogs(view);
        break;
    }
    return NO_JOB;
}

void view_open_downloads(View *view) {
    if (view->screen==DOWNLOADS) return;
    view->downloads_back=view->screen==DETAILS ? DETAILS : CATALOG;
    view->screen=DOWNLOADS;
    int running=install_queue_active(&view->downloads);
    if (running>=0) view->download_row=(unsigned)running;
    else if (view->downloads.count) view->download_row=view->downloads.count-1;
}

static Command downloads_input(View *view, unsigned buttons) {
    const InstallQueue *queue=&view->downloads;
    unsigned row=view->download_row;
    if (buttons & (BTN_B | BTN_Y | BTN_STICK_R)) {
        view->screen=view->count ? view->downloads_back : CATALOG;
    } else if ((buttons & BTN_UP) && row>0) --view->download_row;
    else if ((buttons & BTN_DOWN) && row+1<queue->count) ++view->download_row;
    else if ((buttons & BTN_L) && row>=DOWNLOAD_ROWS)
        view->download_row=(row/DOWNLOAD_ROWS-1)*DOWNLOAD_ROWS;
    else if ((buttons & BTN_R) && (row/DOWNLOAD_ROWS+1)*DOWNLOAD_ROWS<queue->count)
        view->download_row=(row/DOWNLOAD_ROWS+1)*DOWNLOAD_ROWS;
    else if ((buttons & BTN_X) && row<queue->count) {
        if (queue->jobs[row].state==DOWNLOAD_WAITING) return REMOVE_QUEUED_DOWNLOAD;
        if (queue->jobs[row].state==DOWNLOAD_RUNNING && view->cancellable) return CANCEL_DOWNLOAD;
    }
    return NO_JOB;
}

Command view_input(View *view, const Store *store, unsigned buttons) {
    if (view->confirm_exit) {
        if (buttons & BTN_B) view->confirm_exit=false;
        else if (buttons & BTN_PLUS) return EXIT;
        return NO_JOB;
    }
    if (buttons & BTN_PLUS) {
        if (!view->catalogs_dirty && !queue_engaged(view) && !(view->busy && view->download_title[0]))
            return EXIT;
        view->confirm_exit=true;
        return NO_JOB;
    }
    if (view->screen==DOWNLOADS) return downloads_input(view,buttons);
    if (view->screen==VERSIONS || view->screen==CONFIRM_VERSION) return version_input(view,buttons);
    bool queued=queue_engaged(view);
    if ((!view->busy || queued) && (buttons & BTN_STICK_R) &&
        (view->screen==CATALOG || view->screen==DETAILS || (queued && view->screen==SETTINGS))) {
        view_open_downloads(view);
        return NO_JOB;
    }
    if (queued) buttons &= ~(BTN_X | BTN_MINUS);
    else if (view->busy) {
        if (!view->download_title[0]) return NO_JOB;
        if (buttons & BTN_Y) { view->minimized = !view->minimized; return NO_JOB; }
        if (!view->minimized) {
            if (buttons & BTN_B) { view->minimized=true; return NO_JOB; }
            return view->cancellable && (buttons & BTN_X) ? CANCEL_DOWNLOAD : NO_JOB;
        }
        if ((buttons & BTN_B) && view->screen == CATALOG && !view->search[0]) {
            view->minimized = false;
            return NO_JOB;
        }
        buttons &= ~(BTN_X | BTN_ZR);
        if (view->screen == DETAILS || settings_screen(view->screen)) buttons &= ~BTN_A;
        if (view->screen == CATALOG_SETTINGS) buttons &= ~BTN_R;
    }
    if (!buttons) return NO_JOB;
    if (view->screen == ABOUT) {
        if (buttons & (BTN_B | BTN_X)) view->screen = SETTINGS;
        return NO_JOB;
    }
    if (view->screen == REPOSITORY) {
        if (buttons & (BTN_B | BTN_R)) view->screen = DETAILS;
        return NO_JOB;
    }
    if (view->screen == SETTINGS_RESULT) {
        if (buttons & (BTN_B | BTN_A)) {
            const App *self = store_self_entry(store);
            if (!(buttons & BTN_B) && view->update_result && self &&
                self->state == UPDATE_AVAILABLE) return UPDATE_STORE;
            view->screen = SETTINGS;
            if (view->update_from_details)
                view->screen = view_focus_app(view,store,"iz2s-cheese") ? DETAILS : CATALOG;
            view->update_result = false;
            view->update_from_details = false;
        }
        return NO_JOB;
    }
    if (view->screen == CATALOG_SETTINGS) {
        if ((buttons & BTN_MINUS) && view->catalogs_dirty) {
            view->settings=view->saved_settings;
            if (view->catalog_row>view->settings.count) view->catalog_row=view->settings.count;
            view->catalogs_dirty=false;
            view->failure=false;
            view->message[0]=0;
            view->screen=view->catalogs_back;
        } else if (buttons & (BTN_B | BTN_MINUS)) {
            if (view->catalogs_dirty) return APPLY_CATALOGS;
            view->screen = view->catalogs_back;
        }
        else if (buttons & BTN_ZL) return ONLY_CATALOG;
        else if ((buttons & BTN_UP) && view->catalog_row) --view->catalog_row;
        else if ((buttons & BTN_DOWN) && view->catalog_row < view->settings.count) ++view->catalog_row;
        else if ((buttons & BTN_X) && view->settings.count < STORE_MAX_CATALOGS) return ADD_CATALOG;
        else if ((buttons & BTN_A) && view->catalog_row <= view->settings.count) return TOGGLE_CATALOG;
        else if (view->catalog_row < view->settings.count) {
            const CatalogSource *source = &view->settings.sources[view->catalog_row];
            if (!source->community) {
                if (buttons & BTN_Y) return EDIT_CATALOG;
                if (buttons & BTN_R) view->screen = CONFIRM_REMOVE_CATALOG;
            }
        }
        return NO_JOB;
    }
    if (view->screen == CONFIRM_REMOVE_CATALOG) {
        if (buttons & (BTN_A | BTN_B)) {
            view->screen = CATALOG_SETTINGS;
            if (!(buttons & BTN_B)) return REMOVE_CATALOG;
        }
        return NO_JOB;
    }
    if (view->screen == CONFIRM_REMOVE || view->screen == CONFIRM_COMPATIBILITY) {
        Command confirmed = view->screen == CONFIRM_REMOVE ? REMOVE : INSTALL;
        if (buttons & BTN_B) view->screen = DETAILS;
        else if (buttons & BTN_A) { view->screen = DETAILS; return confirmed; }
        return NO_JOB;
    }
    if ((buttons & BTN_ZL) && view->screen == CATALOG && store->count) { view->compact = !view->compact; return NO_JOB; }
    if (view->screen == SETTINGS) {
        if (buttons & (BTN_B | BTN_MINUS)) view->screen = CATALOG;
        else if ((buttons & BTN_UP) && view->settings_row) --view->settings_row;
        else if ((buttons & BTN_DOWN) && view->settings_row+1 < SETTINGS_COUNT) ++view->settings_row;
        else if (buttons & BTN_A) return settings_action(view);
        return NO_JOB;
    }
    if (view->screen == DETAILS) {
        const App *app = &store->apps[view->visible[view->cursor]];
        if (buttons & BTN_B) view->screen = CATALOG;
        else if (((buttons & BTN_ZR) || ((buttons & BTN_A) &&
                  (app->state==INSTALLED || app->state==NEWER_INSTALLED))) && store_has_versions(store,app) &&
                 !install_queue_contains(&view->downloads,app->package.id)) {
            store_versions_clear(&view->versions);
            view->version_row=0;
            view->screen=VERSIONS;
            return LOAD_VERSIONS;
        } else if ((buttons & BTN_Y) && !view->busy &&
                 store_source_count(store,view->visible[view->cursor])>1) return CYCLE_SOURCE;
        else if (buttons & BTN_R) {
            char url[RELEASE_URL_MAX];
            store_repository(&app->package,url);
            if (url[0]) view->screen = REPOSITORY;
        }
        else if ((buttons & BTN_X) && managed(app)) view->screen = CONFIRM_REMOVE;
        else if ((buttons & BTN_A) && detail_action(app,view)) {
            if (!strcmp(app->package.id,"iz2s-cheese")) {
                view->update_from_details = true;
                view->update_result = false;
                return CHECK_STORE_UPDATE;
            }
            if (view->inside_iz2s || app->package.kind != PACKAGE_IZM) return INSTALL;
            view->screen = CONFIRM_COMPATIBILITY;
        }
        return NO_JOB;
    }
    if (buttons & BTN_B) {
        if (view->search[0]) view_search(view,store,"");
        else view_open_downloads(view);
        return NO_JOB;
    }
    if (buttons & BTN_MINUS) { view->screen = SETTINGS; return NO_JOB; }
    if (buttons & BTN_X) { open_catalogs(view); return NO_JOB; }
    if (buttons & BTN_Y) return REFRESH;
    if ((buttons & BTN_A) && !store->count && empty_catalog_action(view) == ENABLE_COMMUNITY) {
        view->filter = FILTER_ALL;
        return ENABLE_COMMUNITY;
    }
    if (!store->count) return NO_JOB;
    if (buttons & BTN_ZR) return EDIT_SEARCH;
    if (buttons & (BTN_L | BTN_R)) {
        unsigned total=PINNED_FILTERS+view->category_count;
        view->filter = (view->filter + (buttons & BTN_R ? 1 : total-1)) % total;
        view->cursor = 0;
        select_rows(view,store);
    }
    if ((buttons & BTN_UP) && view->cursor >= PAGE_SIZE) view->cursor -= PAGE_SIZE;
    if (buttons & BTN_DOWN) {
        unsigned next_page = (view->cursor / PAGE_SIZE + 1) * PAGE_SIZE;
        if (next_page < view->count) {
            view->cursor += PAGE_SIZE;
            if (view->cursor >= view->count) view->cursor = next_page;
        }
    }
    if ((buttons & BTN_LEFT) && view->cursor) --view->cursor;
    if ((buttons & BTN_RIGHT) && view->cursor + 1 < view->count) ++view->cursor;
    if ((buttons & BTN_A) && view->count) view->screen = DETAILS;
    return NO_JOB;
}

static bool hit(int x, int y, int left, int top, int width, int height) {
    return x >= left && x < left+width && y >= top && y < top+height;
}

static Command version_touch(View *view, int x, int y) {
    if (view->versions_waiting || view->versions_loading)
        return hit(x,y,CARD_X,323,210,46) ? version_input(view,BTN_B) : NO_JOB;
    if (view->screen==CONFIRM_VERSION) {
        if (hit(x,y,302,392,280,46)) return version_input(view,BTN_A);
        if (hit(x,y,606,392,202,46)) return version_input(view,BTN_B);
        return NO_JOB;
    }
    if (hit(x,y,CARD_X,585,175,46)) return version_input(view,BTN_L);
    if (hit(x,y,466,585,148,46)) return version_input(view,BTN_R);
    if (hit(x,y,777,585,221,46)) return version_input(view,BTN_A);
    if (hit(x,y,1015,585,209,46)) return version_input(view,BTN_B);
    unsigned start=view->version_row/VERSION_ROWS*VERSION_ROWS;
    for (unsigned i=0;i<VERSION_ROWS && start+i<version_rows(&view->versions);++i)
        if (hit(x,y,CARD_X,VERSION_Y+(int)i*VERSION_STEP,952,53)) {
            view->version_row=start+i;
            return version_input(view,BTN_A);
        }
    return NO_JOB;
}

Command view_touch(View *view, const Store *store, int x, int y) {
    if (view->confirm_exit) {
        if (hit(x,y,336,415,280,46)) return view_input(view,store,BTN_PLUS);
        if (hit(x,y,644,415,300,46)) return view_input(view,store,BTN_B);
        return NO_JOB;
    }
    if (view->screen==VERSIONS || view->screen==CONFIRM_VERSION)
        return version_touch(view,x,y);
    if (view->screen==DOWNLOADS) {
        if (hit(x,y,FOOTER_EXIT_X-14,654,124,66)) return view_input(view,store,BTN_PLUS);
        if (hit(x,y,FOOTER_BACK_X-10,654,206,66)) return downloads_input(view,BTN_B);
        if (hit(x,y,479,654,420,66)) return downloads_input(view,BTN_X);
        if (hit(x,y,968,479,120,46)) return downloads_input(view,BTN_L);
        if (hit(x,y,1103,479,121,46)) return downloads_input(view,BTN_R);
        unsigned start=view->download_row/DOWNLOAD_ROWS*DOWNLOAD_ROWS;
        for (unsigned i=0;i<DOWNLOAD_ROWS && start+i<view->downloads.count;++i)
            if (hit(x,y,CARD_X,DOWNLOAD_Y+(int)i*DOWNLOAD_STEP,952,55)) {
                view->download_row=start+i;
                break;
            }
        return NO_JOB;
    }
    if (queue_engaged(view)) {
        if (hit(x,y,CARD_X,608,952,39) ||
            ((view->screen==DETAILS || view->screen==SETTINGS) && hit(x,y,773,654,177,66))) {
            view_open_downloads(view);
            return NO_JOB;
        }
    } else if (view->busy) {
        if (!view->download_title[0]) return NO_JOB;
        if (!view->minimized) {
            if (hit(x,y,582,452,220,46)) return view_input(view,store,BTN_B);
            if (hit(x,y,830,452,220,46)) return view_input(view,store,BTN_X);
            return NO_JOB;
        }
        if (hit(x,y,CARD_X,608,952,39) ||
            ((view->screen==DETAILS || view->screen==SETTINGS) && hit(x,y,773,654,177,66)))
            return view_input(view,store,BTN_Y);
    }
    if (view->screen == CONFIRM_REMOVE || view->screen == CONFIRM_COMPATIBILITY ||
        view->screen == CONFIRM_REMOVE_CATALOG) {
        if (hit(x,y,366,415,220,46)) return view_input(view,store,BTN_A);
        if (hit(x,y,660,415,235,46)) return view_input(view,store,BTN_B);
        return NO_JOB;
    }
    if (view->screen == REPOSITORY) {
        if (hit(x,y,920,549,225,46)) return view_input(view,store,BTN_B);
        return NO_JOB;
    }
    if (view->screen == ABOUT) {
        if (hit(x,y,795,508,232,46) || hit(x,y,1062,654,218,66)) return view_input(view,store,BTN_B);
        return NO_JOB;
    }
    if (view->screen == SETTINGS_RESULT) {
        const App *self = store_self_entry(store);
        if (view->update_result && self && self->state == UPDATE_AVAILABLE &&
            hit(x,y,312,510,504,46)) return view_input(view,store,BTN_A);
        if (hit(x,y,842,510,225,46)) return view_input(view,store,BTN_B);
        return NO_JOB;
    }
    if (hit(x,y,FOOTER_EXIT_X-14,654,124,66)) return view_input(view,store,BTN_PLUS);
    if (hit(x,y,FOOTER_BACK_X-10,654,206,66)) return view_input(view,store,BTN_B);
    if (view->screen == CATALOG_SETTINGS) {
        if (view->catalogs_dirty && hit(x,y,794,44,178,46)) return view_input(view,store,BTN_MINUS);
        if (hit(x,y,988,44,246,46)) return view_input(view,store,BTN_ZL);
        if (hit(x,y,264,654,170,66)) return view_input(view,store,BTN_X);
        if (hit(x,y,445,654,165,66)) return view_input(view,store,BTN_Y);
        if (hit(x,y,620,654,165,66)) return view_input(view,store,BTN_R);
        if (hit(x,y,818,654,196,66)) return view_input(view,store,BTN_A);
        for (unsigned i = 0; i <= view->settings.count; ++i) {
            int top = CATALOG_SETTINGS_Y+(int)i*CATALOG_SETTINGS_STEP;
            if (!hit(x,y,CARD_X,top,SETTINGS_W,CATALOG_SETTINGS_H)) continue;
            view->catalog_row = i;
            if (hit(x,y,CATALOG_TOGGLE_X,top,CATALOG_TOGGLE_W,CATALOG_SETTINGS_H))
                return view_input(view,store,BTN_A);
            break;
        }
        return NO_JOB;
    }
    if (view->screen == SETTINGS) {
        if (hit(x,y,813,654,190,66)) return view_input(view,store,BTN_A);
        for (unsigned i = 0; i < SETTINGS_COUNT; ++i)
            if (hit(x,y,CARD_X,SETTINGS_Y+(int)i*SETTINGS_STEP,SETTINGS_W,SETTINGS_H)) {
                view->settings_row = i;
                return view->busy ? NO_JOB : settings_action(view);
            }
        return NO_JOB;
    }
    if (view->screen == DETAILS) {
        if (!view->busy && hit(x,y,365,654,210,66)) return view_input(view,store,BTN_STICK_R);
        const App *app = &store->apps[view->visible[view->cursor]];
        if (hit(x,y,900,409,300,67)) return view_input(view,store,BTN_ZR);
        if (hit(x,y,530,333,670,66) || (!view->busy && hit(x,y,773,654,177,66)))
            return view_input(view,store,BTN_R);
        if (hit(x,y,575,654,198,66) || hit(x,y,530,513,670,32))
            return view_input(view,store,BTN_Y);
        bool action = detail_action(app,view) != NULL;
        int width = detail_action_width(app);
        if (action && hit(x,y,530,550,width,46)) return view_input(view,store,BTN_A);
        if (managed(app) && !view->busy && !queue_engaged(view) && hit(x,y,action?530+width+13:530,550,180,46)) return view_input(view,store,BTN_X);
        return NO_JOB;
    }
    int rail = rail_width(view, store);
    if (hit(x,y,600,654,173,66)) return view_input(view,store,BTN_MINUS);
    if (hit(x,y,228,654,170,66)) return view_input(view,store,BTN_ZL);
    if (view->count && hit(x,y,773,654,125,66)) return view_input(view,store,BTN_A);
    if (hit(x,y,24,654,195,66)) return view_input(view,store,BTN_R);
    if (store->count && hit(x,y,SEARCH_X,HEADER_ACTION_Y,SEARCH_W,46)) return view_input(view,store,BTN_ZR);
    if (store->count && hit(x,y,CATALOGS_X,HEADER_ACTION_Y,CATALOGS_W,46)) return view_input(view,store,BTN_X);
    if (!view->busy && !store->count) {
        Command action = empty_catalog_action(view);
        int left = catalog_x(rail) + WELCOME_INSET;
        if (action != NO_JOB) {
            if (hit(x,y,left,WELCOME_ACTION_Y,WELCOME_PRIMARY_W,46))
                return view_input(view,store,action == REFRESH ? BTN_Y : BTN_A);
            left += WELCOME_PRIMARY_W + WELCOME_GAP;
        }
        if (hit(x,y,left,WELCOME_ACTION_Y,WELCOME_CATALOGS_W,46)) return view_input(view,store,BTN_X);
    }
    if (store->count && hit(x,y,14,RAIL_ROW_Y,rail-22,rail_rows(view)*RAIL_ROW_STEP) &&
        (y-RAIL_ROW_Y)%RAIL_ROW_STEP < RAIL_ROW_H) {
        view->filter = rail_filter(view,(unsigned)(y-RAIL_ROW_Y)/RAIL_ROW_STEP);
        view->cursor = 0;
        select_rows(view,store);
    }
    if (hit(x,y,398,654,202,66)) return view_input(view,store,BTN_Y);
    unsigned start = view->cursor / PAGE_SIZE * PAGE_SIZE;
    int page_y = view->busy && view->minimized ? 576 : PAGE_Y;
    int page_height = view->busy && view->minimized ? 30 : PAGE_BUTTON_H;
    if (start && hit(x,y,PAGE_PREV_X,page_y,PAGE_BUTTON_W,page_height)) {
        view->cursor = start - PAGE_SIZE;
        return NO_JOB;
    }
    if (start + PAGE_SIZE < view->count && hit(x,y,PAGE_NEXT_X,page_y,PAGE_BUTTON_W,page_height)) {
        view->cursor = start + PAGE_SIZE;
        return NO_JOB;
    }
    int left = catalog_x(rail), width = card_width(left);
    for (unsigned i = 0; i < PAGE_SIZE && start+i < view->count; ++i)
        if (hit(x,y,left+(int)i*(width+CARD_GAP),CARD_Y,width,CARD_H)) {
            view->cursor = start+i;
            view->screen = DETAILS;
            break;
        }
    return NO_JOB;
}

bool artwork_open(Artwork *art, const char *folder) {
    char path[STORE_PATH];
    if (snprintf(path,sizeof path,"%s/font.bin",folder) >= (int)sizeof path) return false;
    FILE *file = fopen(path,"rb");
    if (!file) return false;
    bool ok = fread(art->fonts,sizeof art->fonts,1,file) == 1 && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (snprintf(path,sizeof path,"%s/brand.rgba",folder) < (int)sizeof path) {
        file = fopen(path,"rb");
        if (file) {
            art->brand_loaded = fread(art->brand,sizeof art->brand,1,file) == 1 && fgetc(file) == EOF && !ferror(file);
            fclose(file);
        }
    }
    return ok;
}

bool artwork_read_icon(const char *folder, const App *app, uint32_t *pixels) {
    char path[STORE_PATH];
    int length = snprintf(path, sizeof path, "%s/icons/%s.rgba", folder, app->package.id);
    if (length < 0 || (size_t)length >= sizeof path) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    bool ok = fread(pixels, sizeof *pixels, ART_SIZE * ART_SIZE, file) == ART_SIZE * ART_SIZE &&
        fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return ok;
}

int artwork_slot(const Artwork *art, unsigned index) {
    for (unsigned i = 0; i < ART_CACHE_SIZE; ++i)
        if (art->used[i] && art->indices[i] == index) return (int)i;
    return -1;
}

void artwork_update(Artwork *art, const char *folder, const Store *store) {
    memset(art->used, 0, sizeof art->used);
    for (unsigned i = 0; i < store->count && i < ART_CACHE_SIZE; ++i) {
        art->used[i] = true; art->indices[i] = i;
        art->loaded[i] = store_read_artwork_icon(store,i,art->icons[i]) ||
                         artwork_read_icon(folder, &store->apps[i], art->icons[i]);
    }
}
