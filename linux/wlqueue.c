/* libwlqueue.so, loaded into Wine's processes by the start script (LD_PRELOAD). Eight things for Wine's Wayland driver:
 *
 * 1. libwayland 1.22 (Ubuntu 24.04) lacks wl_display_create_queue_with_name (added in 1.23). The name is only a debugging label, so
 *    forward to wl_display_create_queue.
 * 2. The mouse pointer. Without the protocol cursor-shape-v1 (GNOME 46 lacks it) the driver sends Wine's own pointer pictures, made
 *    for one scale: on a 100 % screen next to a 150 % one they are half as big again as the desktop's. Offer the driver that protocol
 *    here and answer it with the desktop's own pointer theme, sized for the screen the window is on.
 * 3. Tell the program which scale the desktop gives a window and which screen it is on (message WM_SCALE to the window; wparam: 120 =
 *    100 %, the window's in the low word, the screen's own in the high one, the window's states in the high half; lparam: the screen's
 *    pixels, width and height), also when it moves to another screen. Wine itself never announces that; stubs/amshim/src/screen.rs acts
 *    on it. The driver hears of a smaller scale only when the window has its new size (see HOLD_MS).
 * 4. Name the thread that reads the desktop's events ("verger-events"), so that hang-watch.sh finds it at once.
 *
 * 5. The desktop asks a window for a state (maximized, 2560x1440) and holds its old picture until the window has confirmed that with a
 *    new one; it waits for ever. The driver confirms only while the program draws, so a window at rest can stand still on the screen
 *    although the program goes on. After 0.3 s without an answer the program is asked to draw (WM_REDRAW), and a confirmation that the
 *    driver has given without sending it off is sent off. And a change of scale changes the pixels of a maximized window: the driver
 *    leaves it as it was, too small or cut off, so its right size is told to the program (WM_STATE_SIZE). The same when the desktop
 *    ends such a state, as when a maximized window is pulled off by its title bar: the driver leaves it as large as the screen.
 * 6. NVIDIA's library has a few pictures per window and waits for ever when the desktop has not given them back; the whole program then
 *    stands still while the music plays on. The desktop returns a picture as soon as the next one has replaced it. One that is still
 *    missing a second later, although the desktop answers, is handed back here as if the desktop had returned it.
 * What 5 and 6 had to do is written to the file named by VERGER_NOTES (time and reason, nothing else).
 *
 * 7. The pointer's place. GNOME moves and scales a window for 0.4 s when it comes back from minimised (0.15 s when it is new). A window
 *    that turns up under a resting pointer is told the pointer's place in the middle of that, up to hundreds of pixels off, and nothing
 *    more until the mouse moves. When no move has come 0.45 s and 1 s later, ask again: a second wl_pointer is told the place at once.
 *    The program hears that the place is right (WM_POINTER_PLACE; stubs/amshim/src/folders.rs drops clicks until then).
 *
 * 8. What lies on what. The driver puts a small window (menu, panel, the value beside a slider) and each part of a window anew "right above
 *    the window" whenever it changes, which is the lowest place: under the page, until the page itself has been placed again. In between
 *    the desktop shows the window without it, so a panel flickers while its slider is moved, and the window's buttons can too. So here
 *    everything stays where it was made, the newest highest, and of a window's parts only the largest one, the page, is put lowest.
 *
 * Only calls of winewayland.so and, for 6, libnvidia-egl-wayland.so are looked at; everything else goes through unchanged. No Wayland
 * headers needed. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

#define WM_SCALE (0x8000 + 0x3b0)
#define WM_STATE_SIZE (0x8000 + 0x3b1)    /* wparam: the states as bits, or 0 and the size until now in the high half; lparam: width | height << 16 in pixels, 0: as the program likes; with states and 0: maximized from now on */
#define WM_REDRAW (0x8000 + 0x3b2)
#define WM_POINTER_PLACE (0x8000 + 0x3b3)
#define FAKE_NAME 0xfffffff0u           /* registry number of the protocol offered here */
#define DESTROY 1u                      /* WL_MARSHAL_FLAG_DESTROY */

struct wl_proxy; struct wl_display; struct wl_event_queue; struct wl_interface;
struct wl_message { const char *name, *signature; const struct wl_interface **types; };
struct wl_interface { const char *name; int version, method_count; const struct wl_message *methods; int event_count; const struct wl_message *events; };
union wl_argument { int32_t i; uint32_t u; int32_t f; const char *s; void *o; uint32_t n; void *a; int32_t h; };
struct cursor_image { uint32_t width, height, hotspot_x, hotspot_y, delay; };
struct cursor { unsigned count; struct cursor_image **images; char *name; };
typedef void (*fn)(void);

extern const struct wl_interface wl_callback_interface, wl_registry_interface, wl_compositor_interface, wl_shm_interface, wl_surface_interface, wl_pointer_interface;
struct wl_event_queue *wl_display_create_queue(struct wl_display *);
int wl_display_roundtrip_queue(struct wl_display *, struct wl_event_queue *);
int wl_display_flush(struct wl_display *);
void wl_event_queue_destroy(struct wl_event_queue *);
void *wl_proxy_create_wrapper(void *); void wl_proxy_wrapper_destroy(void *);
void wl_proxy_set_queue(struct wl_proxy *, struct wl_event_queue *);
void *wl_proxy_get_user_data(struct wl_proxy *); const void *wl_proxy_get_listener(struct wl_proxy *);
const char *wl_proxy_get_class(struct wl_proxy *);
struct wl_proxy *wl_proxy_marshal_array_flags(struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t, uint32_t, union wl_argument *);

struct wl_event_queue *wl_display_create_queue_with_name(struct wl_display *display, const char *name)
{
    (void)name;
    return wl_display_create_queue(display);
}

static struct wl_proxy *(*real_connect)(const char *);
static int (*real_dispatch)(struct wl_display *, struct wl_event_queue *), (*real_pending)(struct wl_display *, struct wl_event_queue *);
static int (*real_add_listener)(struct wl_proxy *, fn *, void *);
static void (*real_destroy)(struct wl_proxy *);
static uint32_t (*real_version)(struct wl_proxy *);
static void (*real_set_queue)(struct wl_proxy *, struct wl_event_queue *), (*real_queue_destroy)(struct wl_event_queue *);
__attribute__((constructor)) static void init(void)
{
    real_connect = dlsym(RTLD_NEXT, "wl_display_connect");
    real_dispatch = dlsym(RTLD_NEXT, "wl_display_dispatch_queue");
    real_pending = dlsym(RTLD_NEXT, "wl_display_dispatch_queue_pending");
    real_add_listener = dlsym(RTLD_NEXT, "wl_proxy_add_listener");
    real_destroy = dlsym(RTLD_NEXT, "wl_proxy_destroy");
    real_version = dlsym(RTLD_NEXT, "wl_proxy_get_version");
    real_set_queue = dlsym(RTLD_NEXT, "wl_proxy_set_queue");
    real_queue_destroy = dlsym(RTLD_NEXT, "wl_event_queue_destroy");
}

/* ---- state, all under one lock ---- */
struct screen { struct wl_proxy *output, *xdg; uint32_t size, longer; };   /* size: width | height << 16, in pixels; longer: its longer side in the desktop's units */
struct node { struct node *next; struct wl_proxy *scale_obj; void *surface; double scale; uint32_t told, size, on, own, driver, held; int64_t until; void (*orig)(void *, struct wl_proxy *, uint32_t); void *hwnd; };
static pthread_mutex_t lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;   /* loading the theme comes back in here */
static struct wl_display *display;
static struct wl_event_queue *driver_queue;   /* read by the driver's own thread, the only one here that may call Wine */
static struct node *nodes;
static struct screen screens[16];
static struct { struct wl_proxy *compositor, *shm; int ready; } g;
static struct { struct wl_proxy *pointer; void *surface; uint32_t serial, shape; struct wl_proxy *cursor_surface; } p;
static struct { struct wl_proxy *seat, *pointer, *question; void *data; int64_t since; int asked; } place;    /* since: the pointer came over a window and has not moved */
static char fake_manager, fake_device;  /* only their addresses are used */
static int is_fake(const void *o) { return o == &fake_manager || o == &fake_device; }

static int from(const void *code, const char *library)
{
    Dl_info i; const char *b;
    if (!code || !dladdr(code, &i) || !i.dli_fname) return 0;
    b = strrchr(i.dli_fname, '/');
    return !strncmp(b ? b + 1 : i.dli_fname, library, strlen(library));
}
static int from_driver(const void *code) { return from(code, "winewayland.so"); }
static int from_nvidia(const void *code) { return from(code, "libnvidia-egl-wayland.so"); }

struct wl_display *wl_display_connect(const char *name)
{
    struct wl_display *d = (struct wl_display *)real_connect(name);
    if (d && !display && from_driver(__builtin_return_address(0))) display = d;
    return d;
}


static struct wl_proxy *call(struct wl_proxy *o, uint32_t op, const struct wl_interface *new, uint32_t ver, union wl_argument *a)
{
    return wl_proxy_marshal_array_flags(o, op, new, ver, 0, a);
}

/* ---- the desktop's pointer theme ---- */
static void *(*theme_load)(const char *, int, void *);
static struct cursor *(*theme_get)(void *, const char *);
static void *(*image_buffer)(struct cursor_image *);
static void *themes[5];

static const char *const shapes[37][3] = {
    [1] = {"default", "left_ptr"}, [2] = {"context-menu", "left_ptr"}, [3] = {"help", "question_arrow"}, [4] = {"pointer", "hand2", "hand1"},
    [5] = {"progress", "left_ptr_watch"}, [6] = {"wait", "watch"}, [7] = {"cell", "plus"}, [8] = {"crosshair", "cross"},
    [9] = {"text", "xterm"}, [10] = {"vertical-text", "xterm"}, [11] = {"alias", "dnd-link"}, [12] = {"copy", "dnd-copy"},
    [13] = {"move", "dnd-move", "fleur"}, [14] = {"no-drop", "not-allowed"}, [15] = {"not-allowed", "crossed_circle"},
    [16] = {"grab", "openhand", "hand1"}, [17] = {"grabbing", "closedhand", "fleur"}, [18] = {"e-resize", "right_side"},
    [19] = {"n-resize", "top_side"}, [20] = {"ne-resize", "top_right_corner"}, [21] = {"nw-resize", "top_left_corner"},
    [22] = {"s-resize", "bottom_side"}, [23] = {"se-resize", "bottom_right_corner"}, [24] = {"sw-resize", "bottom_left_corner"},
    [25] = {"w-resize", "left_side"}, [26] = {"ew-resize", "sb_h_double_arrow", "h_double_arrow"},
    [27] = {"ns-resize", "sb_v_double_arrow", "v_double_arrow"}, [28] = {"nesw-resize", "fd_double_arrow", "top_right_corner"},
    [29] = {"nwse-resize", "bd_double_arrow", "top_left_corner"}, [30] = {"col-resize", "sb_h_double_arrow"},
    [31] = {"row-resize", "sb_v_double_arrow"}, [32] = {"all-scroll", "fleur"}, [33] = {"zoom-in", "left_ptr"}, [34] = {"zoom-out", "left_ptr"},
    [35] = {"dnd-ask", "left_ptr"}, [36] = {"all-resize", "all-scroll", "fleur"},
};

static double focus_scale(void)
{
    for (struct node *n = nodes; n; n = n->next) if (n->surface == p.surface) return n->scale;
    return 1.0;
}

static void show_pointer(void)          /* lock held */
{
    int k, i; struct cursor *c = NULL; struct cursor_image *im; void *buf;
    if (!g.ready || !p.pointer || p.shape < 1 || p.shape > 36) return;
    double s = focus_scale();
    k = (int)s; if (k < s) k++;
    if (k < 1) k = 1;
    if (k > 4) k = 4;
    if (!themes[k])
    {
        const char *e = getenv("VERGER_CURSOR_SIZE"); int size = e ? atoi(e) : 0;
        if (size < 8 || size > 256) size = 24;
        if (!(themes[k] = theme_load(getenv("VERGER_CURSOR_THEME"), size * k, g.shm))) return;
    }
    for (i = 0; i < 3 && !c; i++) if (shapes[p.shape][i]) c = theme_get(themes[k], shapes[p.shape][i]);
    if (!c) c = theme_get(themes[k], "left_ptr");
    if (!c || !c->count || !(im = c->images[0]) || !(buf = image_buffer(im))) return;
    while (k > 1 && (im->width % k || im->height % k)) k--;   /* the desktop refuses a size that the scale does not divide */
    if (!p.cursor_surface)
    {
        union wl_argument a[1] = {{0}};
        if (!(p.cursor_surface = call(g.compositor, 0, &wl_surface_interface, real_version(g.compositor), a))) return;
    }
    uint32_t v = real_version(p.cursor_surface);
    call(p.cursor_surface, 8, NULL, v, (union wl_argument[]){{.i = k}});                                      /* set_buffer_scale */
    call(p.cursor_surface, 1, NULL, v, (union wl_argument[]){{.o = buf}, {.i = 0}, {.i = 0}});                /* attach */
    call(p.cursor_surface, 9, NULL, v, (union wl_argument[]){{.i = 0}, {.i = 0}, {.i = im->width}, {.i = im->height}}); /* damage_buffer */
    call(p.cursor_surface, 6, NULL, v, NULL);                                                                 /* commit */
    call(p.pointer, 0, NULL, real_version(p.pointer), (union wl_argument[]){{.u = p.serial}, {.o = p.cursor_surface},
         {.i = (int)(im->hotspot_x / k)}, {.i = (int)(im->hotspot_y / k)}});                                  /* set_cursor */
    wl_display_flush(display);
}

/* ---- is the protocol missing, and is there what it takes to stand in for it? ---- */
struct probe { struct wl_proxy *registry; int has_shape; uint32_t compositor, compositor_v, shm; };
static void probe_global(void *data, struct wl_proxy *r, uint32_t name, const char *iface, uint32_t ver)
{
    struct probe *q = data; (void)r;
    if (!strcmp(iface, "wp_cursor_shape_manager_v1")) q->has_shape = 1;
    if (!strcmp(iface, "wl_compositor")) { q->compositor = name; q->compositor_v = ver; }
    if (!strcmp(iface, "wl_shm")) q->shm = name;
}
static void probe_remove(void *data, struct wl_proxy *r, uint32_t name) { (void)data; (void)r; (void)name; }
static fn probe_listener[] = {(fn)probe_global, (fn)probe_remove};

static struct wl_proxy *bind(struct wl_proxy *r, uint32_t name, const struct wl_interface *i, uint32_t v)
{
    return wl_proxy_marshal_array_flags(r, 0, i, v, 0, (union wl_argument[]){{.u = name}, {.s = i->name}, {.u = v}, {.o = NULL}});
}

static int stand_in(void)
{
    struct probe q = {0}; struct wl_event_queue *queue; void *w, *h;
    if (!display || getenv("VERGER_WINE_CURSOR")) return 0;
    if (!(h = dlopen("libwayland-cursor.so.0", RTLD_NOW | RTLD_LOCAL))) return 0;
    theme_load = dlsym(h, "wl_cursor_theme_load"); theme_get = dlsym(h, "wl_cursor_theme_get_cursor"); image_buffer = dlsym(h, "wl_cursor_image_get_buffer");
    if (!theme_load || !theme_get || !image_buffer) return 0;
    /* this queue stays: the objects bound here send events (the picture formats) that nobody reads */
    if (!(queue = wl_display_create_queue(display)) || !(w = wl_proxy_create_wrapper(display))) return 0;
    real_set_queue(w, queue);
    q.registry = wl_proxy_marshal_array_flags(w, 1, &wl_registry_interface, 1, 0, (union wl_argument[]){{0}});
    wl_proxy_wrapper_destroy(w);
    if (!q.registry) return 0;
    real_add_listener(q.registry, probe_listener, &q);
    if (wl_display_roundtrip_queue(display, queue) < 0 || q.has_shape || !q.shm || q.compositor_v < 4) { real_destroy(q.registry); return 0; }
    g.compositor = bind(q.registry, q.compositor, &wl_compositor_interface, 4);
    g.shm = bind(q.registry, q.shm, &wl_shm_interface, 1);
    real_destroy(q.registry);
    return g.ready = g.compositor && g.shm;
}

/* ---- listeners of the driver ---- */
static uint32_t own_scale(const struct screen *s)
{
    uint32_t w = s->size & 0xffff, h = s->size >> 16;
    return s->longer ? ((w > h ? w : h) * 120 + s->longer / 2) / s->longer : 0;
}

static void post(void *hwnd, unsigned message, uintptr_t w, intptr_t l, void *driver_code)
{
    static long (*real)(void *, unsigned, uintptr_t, intptr_t);
    if (!real)
    {
        Dl_info i; void *h;
        if (dladdr(driver_code, &i) && (h = dlopen(i.dli_fname, RTLD_LAZY | RTLD_NOLOAD))) real = dlsym(h, "NtUserPostMessage");
    }
    if (real) real(hwnd, message, w, l);
}

static uint32_t states_of(void *hwnd);
static void tell(void *hwnd, uint32_t scale, uint32_t own, uint32_t size, void *driver_code)
{
    post(hwnd, WM_SCALE, scale | own << 16 | (uintptr_t)states_of(hwnd) << 32, size, driver_code);
}

/* ---- 5: states the desktop waits for; 6: pictures it does not give back ---- */
#define FILLS 0x1e6u                    /* maximized, fullscreen, tiled to a side: the desktop alone decides the size */
#define RESIZING 8u
#define MAXIMIZED 2u
struct state { struct wl_proxy *xdg, *top; void *surface, *hwnd; void (*configure)(void *, struct wl_proxy *, uint32_t);
               void (*size)(void *, struct wl_proxy *, int32_t, int32_t, void *); int w, h; uint32_t bits, was, serial, acked; int64_t at; int tries, begun, gw, gh; };
struct picture { struct wl_proxy *buffer; void *surface, *data; void (*release)(void *, struct wl_proxy *); int used, shown; int64_t at; };   /* at: replaced by the next one */
static struct state states[16];
static uint32_t states_of(void *hwnd)   /* those that the desktop has named last */
{
    uint32_t bits = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < 16; i++) if (states[i].top && states[i].hwnd == hwnd) bits = states[i].bits;
    pthread_mutex_unlock(&lock);
    return bits;
}
static struct part { void *surface, *parent; struct wl_proxy *sub; uint32_t area; } parts[64];    /* the driver draws into a surface of its own that lies on the window's; sub: NULL when it lies nowhere now */
static struct { struct wl_proxy *view; void *surface; } views[128];
static int of_window(const void *surface)      /* does it show a real window, not a menu or a list? */
{
    for (int i = 0; i < 64; i++) if (parts[i].surface == surface && surface) { surface = parts[i].parent; break; }
    for (int i = 0; i < 16; i++) if (states[i].top && states[i].surface == surface) return 1;
    return 0;
}
static struct picture pictures[64];
static pthread_cond_t wake; static int watching;

static int64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ll + t.tv_nsec / 1000000; }
static void note(const char *what)
{
    static int lines; const char *f = getenv("VERGER_NOTES"); char at[32]; time_t t = time(NULL); struct tm m; FILE *o;
    if (!f || !*f || lines >= 40 || !(o = fopen(f, "ae"))) return;
    lines++; strftime(at, sizeof(at), "%F %T", localtime_r(&t, &m)); fprintf(o, "%s picture: %s\n", at, what); fclose(o);
}
static struct state *state_of(const struct wl_proxy *xdg) { for (int i = 0; xdg && i < 16; i++) if (states[i].xdg == xdg) return &states[i]; return NULL; }
static struct picture *picture_of(const struct wl_proxy *b) { for (int i = 0; b && i < 64; i++) if (pictures[i].buffer == b) return &pictures[i]; return NULL; }

/* The driver has one queue for its events, and its window threads make short-lived ones of their own for small windows (menus). The
 * first queue that it gives to anything is that for its events; it stays as long as the program. */
void wl_proxy_set_queue(struct wl_proxy *o, struct wl_event_queue *q)
{
    if (q && !driver_queue && from_driver(__builtin_return_address(0))) driver_queue = q;
    real_set_queue(o, q);
}
/* questions on their way: the answer to one whose queue is gone would end the program */
static struct { struct wl_event_queue *queue; struct wl_proxy *cb; } questions[32];
static void answered(struct wl_proxy *cb) { for (int i = 0; i < 32; i++) if (questions[i].cb == cb) { questions[i].cb = NULL; real_destroy(cb); } }    /* lock held */
void wl_event_queue_destroy(struct wl_event_queue *q)
{
    pthread_mutex_lock(&lock);
    for (int i = 0; i < 32; i++) if (questions[i].cb && questions[i].queue == q) answered(questions[i].cb);
    if (q == driver_queue) driver_queue = NULL;
    pthread_mutex_unlock(&lock);
    real_queue_destroy(q);
}
/* a function to run on the thread that reads `queue`; each queue gets one kind (lock held, so that the queue is still there) */
static void run_on(struct wl_event_queue *queue, fn *listener)
{
    int i; void *w; struct wl_proxy *cb;
    for (i = 0; i < 32; i++) if (questions[i].cb && questions[i].queue == queue) return;    /* one is on its way there already */
    for (i = 0; i < 32 && questions[i].cb; i++) ;
    if (i == 32 || !queue || !(w = wl_proxy_create_wrapper(display))) return;
    real_set_queue(w, queue);
    if ((cb = call(w, 0, &wl_callback_interface, 1, (union wl_argument[]){{0}}))) { questions[i].queue = queue; questions[i].cb = cb; real_add_listener(cb, listener, NULL); }
    wl_proxy_wrapper_destroy(w);
    wl_display_flush(display);
}

static fn question_listener[11];
static const int64_t place_after[] = {450, 1000};   /* ms after the pointer came over the window */
static void ask_place(void)             /* lock held, the driver's thread: nothing can arrive before the listener is there */
{
    if (place.question || !place.seat || real_version(place.seat) < 3) return;    /* from version 3 on a wl_pointer can be given back */
    if ((place.question = call(place.seat, 0, &wl_pointer_interface, real_version(place.seat), (union wl_argument[]){{0}})))
        real_add_listener(place.question, question_listener, NULL);     /* on the driver's queue, as its seat */
    wl_display_flush(display);
}
static void drop_question(void)         /* lock held, the driver's thread */
{
    if (place.question) wl_proxy_marshal_array_flags(place.question, 1, NULL, real_version(place.question), DESTROY, NULL);
    place.question = NULL;
}

/* A window that gets a smaller scale: were the driver told at once, its pixels, still those of the old scale, would count as more of the
 * desktop's units for a moment. From 200 to 100 % the window would be twice as large, stand out of the screen, be pushed back onto the
 * one it came from, get the old scale again, and so on. So the program changes its size first; the driver hears of the scale when the
 * new size goes to the desktop, or after HOLD_MS.
 * The same when the program's first window opens on the smaller of two scales: it is made for the larger one (2880 pixels wide), would be
 * wider than that screen, be pushed over the edge of the other one and get the scale of that. So until it is on a screen and has the size
 * for it, the driver has the largest scale of all screens. */
#define HOLD_MS 1500
#define NOT_SHOWN INT64_MAX
static int shown;                       /* a window has been on a screen: from then on the program makes its windows for the scale it knows */
static uint32_t largest_scale(void)             /* lock held */
{
    uint32_t big = 0, own;
    for (int i = 0; i < 16; i++) if (screens[i].output && screens[i].size && (own = own_scale(&screens[i])) > big) big = own;
    return big;
}
static struct node *held_over(int64_t t)        /* lock held */
{
    for (struct node *n = nodes; n; n = n->next) if (n->held && n->until <= t) return n;
    return NULL;
}
static void tell_state(void *surface, void *hwnd, uint32_t scale, void *driver_code);
static const int64_t patience[] = {300, 1500, 5000};   /* ms after the desktop's question */
static void on_unanswered(void *data, struct wl_proxy *cb, uint32_t x)     /* the driver's thread */
{
    void *ask[16], *code[16]; int asks = 0; (void)data; (void)x;
    pthread_mutex_lock(&lock);
    answered(cb);
    for (int i = 0; i < 16; i++)
    {
        struct state *t = &states[i]; char b[120];
        if (!t->serial || !t->hwnd || t->tries > 2 || now_ms() - t->at < patience[t->tries]) continue;
        if (++t->tries == 3)
        {
            snprintf(b, sizeof(b), "the window has not confirmed %dx%d, state %x, for 5 s (%s)", t->w, t->h, t->bits, t->acked == t->serial ? "not sent" : "not drawn");
            note(b);
        }
        if (t->acked == t->serial) { call(t->surface, 6, NULL, real_version(t->surface), NULL); wl_display_flush(display); t->serial = 0; }
        else { ask[asks] = t->hwnd; code[asks++] = (void *)t->configure; }
    }
    if (place.since && place.asked < 2 && now_ms() - place.since >= place_after[place.asked]) { place.asked++; ask_place(); }
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
    while (asks--) post(ask[asks], WM_REDRAW, 0, 0, code[asks]);     /* without the lock: Wine takes locks of its own */
    for (;;)
    {
        struct node *n; struct wl_proxy *o; uint32_t scale; void *hwnd, *surface; void (*next)(void *, struct wl_proxy *, uint32_t);
        pthread_mutex_lock(&lock);
        if ((n = held_over(now_ms()))) { scale = n->driver = n->held; n->held = 0; o = n->scale_obj; hwnd = n->hwnd; surface = n->surface; next = n->orig; }
        pthread_mutex_unlock(&lock);
        if (!n) break;
        next(hwnd, o, scale);
        tell_state(surface, hwnd, scale, (void *)next);
    }
}
static fn unanswered_listener[] = {(fn)on_unanswered};

#define WAIT_MS 1000
static __thread void *collects;         /* the window whose returned pictures this thread takes */
/* libwayland tells it from 1.23 on; the place in wl_proxy is the same in all versions: the object (24 bytes), the display, the queue */
static const void *queue_of(const struct wl_proxy *o) { return ((void *const *)o)[4]; }
static int overdue(struct picture *out) /* lock held */
{
    int k = 0; int64_t t = now_ms();
    for (int i = 0; i < 64; i++) if (pictures[i].surface == collects && pictures[i].used && !pictures[i].shown && t - pictures[i].at >= WAIT_MS)
    { if (out) { pictures[i].used = 0; out[k] = pictures[i]; } k++; }
    return k;
}
static void on_missing(void *data, struct wl_proxy *cb, uint32_t x)
{
    struct picture back[64]; char b[100]; int k; (void)data; (void)x;
    pthread_mutex_lock(&lock);
    answered(cb);
    /* the desktop keeps the last pictures of a menu that has closed: common and harmless, no line for that */
    if ((k = overdue(back)) && of_window(collects)) { snprintf(b, sizeof(b), "%d pictures not given back by the desktop, taken back", k); note(b); }
    pthread_mutex_unlock(&lock);
    while (k--) back[k].release(back[k].data, back[k].buffer);       /* without the lock, as above; the same as the desktop's own answer arriving here */
}
static fn missing_listener[] = {(fn)on_missing};

int wl_display_dispatch_queue(struct wl_display *d, struct wl_event_queue *q)
{
    static __thread int named;
    /* the first thread's name is the program's name, by which the start script finds it */
    if (!named && q == driver_queue && gettid() != getpid()) { named = 1; prctl(PR_SET_NAME, "verger-events"); }
    return real_dispatch(d, q);
}

/* NVIDIA's thread that takes the returned pictures of one window; it comes by at least once a second */
int wl_display_dispatch_queue_pending(struct wl_display *d, struct wl_event_queue *q)
{
    static __thread const void *seen; static __thread int nvidia; const void *code = __builtin_return_address(0);
    if (code != seen) { seen = code; nvidia = from_nvidia(code); }
    int k = real_pending(d, q);
    if (nvidia && d == display)
    {
        pthread_mutex_lock(&lock);
        for (int i = 0; i < 64 && !collects; i++) if (pictures[i].surface && queue_of(pictures[i].buffer) == q) collects = pictures[i].surface;
        if (collects && overdue(NULL)) run_on(q, missing_listener);     /* first see whether the desktop answers */
        pthread_mutex_unlock(&lock);
    }
    return k;
}

static void *watch(void *unused)        /* sleeps for good while nothing is outstanding; never calls Wine */
{
    (void)unused; prctl(PR_SET_NAME, "verger-watch");
    pthread_mutex_lock(&lock);
    for (;;)
    {
        int64_t next = 0, t = now_ms(); int ask = 0;
        for (int i = 0; i < 16; i++) if (states[i].serial && states[i].hwnd && states[i].tries < 3)
        {
            int64_t due = states[i].at + patience[states[i].tries];
            if (due <= t) { ask = 1; due = t + 500; }
            if (!next || due < next) next = due;
        }
        if (place.since && place.asked < 2)
        {
            int64_t due = place.since + place_after[place.asked];
            if (due <= t) { ask = 1; due = t + 500; }
            if (!next || due < next) next = due;
        }
        for (struct node *n = nodes; n; n = n->next) if (n->held && n->until != NOT_SHOWN)
        {
            int64_t due = n->until;
            if (due <= t) { ask = 1; due = t + 20; }
            if (!next || due < next) next = due;
        }
        if (ask) run_on(driver_queue, unanswered_listener);
        if (!next) pthread_cond_wait(&wake, &lock);
        else { struct timespec u = {next / 1000, next % 1000 * 1000000}; pthread_cond_timedwait(&wake, &lock, &u); }
    }
    return NULL;
}
static void start_watch(void)           /* lock held */
{
    pthread_t t; pthread_condattr_t a; sigset_t all, old;
    if (watching++) return;
    pthread_condattr_init(&a); pthread_condattr_setclock(&a, CLOCK_MONOTONIC); pthread_cond_init(&wake, &a);
    sigfillset(&all); pthread_sigmask(SIG_SETMASK, &all, &old);     /* Wine's signals are for Wine's threads */
    if (!pthread_create(&t, NULL, watch, NULL)) pthread_detach(t);
    pthread_sigmask(SIG_SETMASK, &old, NULL);
}

static uint32_t pixels(int n, uint32_t scale) { return (n * scale + 60) / 120; }
static void on_configure(void *hwnd, struct wl_proxy *xdg, uint32_t serial)
{
    void (*next)(void *, struct wl_proxy *, uint32_t) = NULL; struct state *t; uint32_t was = 0, w = 0, h = 0, scale = 120; int begun = 0;
    pthread_mutex_lock(&lock);
    if ((t = state_of(xdg)))
    {
        if (t->was)
        {
            for (struct node *n = nodes; n; n = n->next) if (n->surface == t->surface && n->told) scale = n->told;
            was = pixels(t->was & 0xffff, scale) | pixels(t->was >> 16, scale) << 16; w = pixels(t->w, scale); h = pixels(t->h, scale); t->was = 0;
        }
        begun = t->begun; t->begun = 0;
        if (!t->serial || t->tries > 2) { t->at = now_ms(); t->tries = 0; }
        t->serial = serial; t->acked = 0; next = t->configure;
        if (t->top) t->hwnd = hwnd;
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&lock);
    if (next) next(hwnd, xdg, serial);
    if (next && was && w < 0x8000 && h < 0x8000) post(hwnd, WM_STATE_SIZE, (uintptr_t)was << 32, w | h << 16, (void *)next);
    else if (next && begun) post(hwnd, WM_STATE_SIZE, MAXIMIZED, 0, (void *)next);      /* after the driver's own message, so that it is maximized by then */
}
struct array { size_t size, alloc; uint32_t *data; };
static void on_size(void *hwnd, struct wl_proxy *top, int32_t w, int32_t h, void *list)
{
    void (*next)(void *, struct wl_proxy *, int32_t, int32_t, void *) = NULL; struct array *a = list;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < 16; i++) if (states[i].top == top)
    {
        uint32_t bits = 0, full = (uint32_t)states[i].w | (uint32_t)states[i].h << 16;
        for (size_t k = 0; k < a->size / 4; k++) if (a->data[k] < 32) bits |= 1u << a->data[k];
        if (bits & (FILLS | RESIZING)) states[i].was = 0;
        else if ((states[i].bits & FILLS) && states[i].w > 0 && w >= 0 && h >= 0) states[i].was = full;
        states[i].begun = (bits & MAXIMIZED) && (states[i].begun || !(states[i].bits & MAXIMIZED));
        states[i].w = w; states[i].h = h; states[i].bits = bits; next = states[i].size;
    }
    pthread_mutex_unlock(&lock);
    if (next) next(hwnd, top, w, h, list);
}
static void tell_state(void *surface, void *hwnd, uint32_t scale, void *driver_code)
{
    uint32_t bits = 0, w = 0, h = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < 16; i++) if (states[i].top && states[i].surface == surface && states[i].w > 0 && states[i].h > 0)
    { bits = states[i].bits; w = pixels(states[i].w, scale); h = pixels(states[i].h, scale); }
    pthread_mutex_unlock(&lock);
    if ((bits & FILLS) && w < 0x8000 && h < 0x8000) post(hwnd, WM_STATE_SIZE, bits, w | h << 16, driver_code);
}
static void on_release(void *data, struct wl_proxy *b)
{
    void (*next)(void *, struct wl_proxy *) = NULL; struct picture *q; (void)data;
    pthread_mutex_lock(&lock);
    if ((q = picture_of(b)) && q->surface) collects = q->surface;
    if (q && q->used) { q->used = 0; next = q->release; data = q->data; }
    pthread_mutex_unlock(&lock);
    if (next) next(data, b);
}
/* 8: what the driver makes new lies on top of all else. So only one order is ever needed: the largest part right above the window. Lock held,
 * also while the request is sent: another thread may be about to end that part, and the desktop ends a program that names what is gone. */
static int is_window(const void *surface) { for (struct node *n = nodes; n; n = n->next) if (n->surface == surface) return 1; return 0; }
static struct part *page_of(const void *parent)
{
    struct part *page = NULL;
    for (int i = 0; i < 64; i++) if (parts[i].sub && parts[i].parent == parent && parts[i].area > (page ? page->area : 0) && !is_window(parts[i].surface)) page = &parts[i];
    return page;
}
static void lowest(struct part *t) { union wl_argument a[1] = {{.o = t->parent}}; wl_proxy_marshal_array_flags(t->sub, 2, NULL, real_version(t->sub), 0, a); }
static int placed(struct wl_proxy *o, uint32_t op, union wl_argument *a)      /* 1: done here */
{
    const char *c = wl_proxy_get_class(o); int done = 0; struct part *page;
    if (op != 2 || c[0] != 'w' || (strcmp(c, "wl_subsurface") && strcmp(c, "wp_viewport"))) return 0;
    pthread_mutex_lock(&lock);
    if (c[1] == 'l') { for (int i = 0; i < 64; i++) if (parts[i].sub == o && parts[i].parent == a[0].o) { if (page_of(a[0].o) == &parts[i]) lowest(&parts[i]); done = 1; break; } }
    else for (int i = 0; i < 128; i++) if (views[i].view == o)
    {
        uint32_t area = a[0].i > 0 && a[1].i > 0 ? (uint32_t)a[0].i * (uint32_t)a[1].i : 0;
        for (int k = 0; area && k < 64; k++) if (parts[k].sub && parts[k].surface == views[i].surface && parts[k].area != area)
        { parts[k].area = area; if ((page = page_of(parts[k].parent))) lowest(page); }
        break;
    }
    pthread_mutex_unlock(&lock);
    return done;
}

/* requests that matter here, after they have been sent */
static void requested(struct wl_proxy *o, uint32_t op, const struct wl_interface *iface, union wl_argument *a, struct wl_proxy *r)
{
    struct state *t; struct picture *q;
    pthread_mutex_lock(&lock);
    if (r && iface && op == 2 && !strcmp(iface->name, "xdg_surface"))
    { for (int i = 0; i < 16; i++) if (!states[i].xdg) { states[i] = (struct state){.xdg = r, .surface = a[1].o}; break; } }
    else if (r && iface && op == 1 && !strcmp(iface->name, "wl_subsurface"))
    {
        int i, k = -1;
        for (i = 0; i < 64; i++) { if (parts[i].surface == a[1].o) { k = i; break; } if (!parts[i].surface && k < 0) k = i; }
        if (k >= 0) parts[k] = (struct part){.surface = a[1].o, .parent = a[2].o, .sub = r};
    }
    else if (r && iface && op == 1 && !strcmp(iface->name, "wp_viewport"))
    { for (int i = 0; i < 128; i++) if (!views[i].view) { views[i].view = r; views[i].surface = a[1].o; break; } }
    else if (r && iface && op == 1 && !strcmp(iface->name, "xdg_toplevel")) { if ((t = state_of(o))) { t->top = r; start_watch(); } }
    else if (!iface && op == 3 && (t = state_of(o)))     /* the window's size in units */
    {
        if (t->gw != a[2].i || t->gh != a[3].i)
            for (struct node *n = nodes; n; n = n->next) if (n->surface == t->surface && n->held && n->size) { n->until = 0; run_on(driver_queue, unanswered_listener); pthread_cond_signal(&wake); }
        t->gw = a[2].i; t->gh = a[3].i;
    }
    else if (!iface && op == 4 && (t = state_of(o))) t->acked = a[0].u;
    else if (!iface && op == 6) { for (int i = 0; i < 16; i++) if (states[i].xdg && states[i].surface == o && states[i].acked == states[i].serial) states[i].serial = 0; }
    else if (!iface && op == 1 && (q = picture_of(a[0].o)))     /* attach */
    {
        for (int i = 0; i < 64; i++) if (pictures[i].surface == o && pictures[i].shown) { pictures[i].shown = 0; pictures[i].at = now_ms(); }
        q->surface = o; q->used = q->shown = 1;
    }
    pthread_mutex_unlock(&lock);
}

static int near(uint32_t a, uint32_t b) { return a <= b + 1 && b <= a + 1; }
/* The screen of a window that lies on one alone; 1: it is another one than before. A window that is minimised shrinks towards its sign in
 * the dock, over other screens too, and is not named on its own screen again when it is back. It keeps the scale of its screen on the way:
 * so one that has the scale of the screen it was on, and not that of the new one, has not moved. */
static int moved(struct node *n)                /* lock held */
{
    const struct screen *s; uint32_t own;
    if (!n->on || n->on & (n->on - 1)) return 0;
    s = &screens[__builtin_ctz(n->on)];
    if (!s->size || !(own = own_scale(s)) || (s->size == n->size && own == n->own)) return 0;
    if (n->size && near(n->told, n->own) && !near(n->told, own)) return 0;
    n->size = s->size; n->own = own;
    return 1;
}
static void on_scale(void *data, struct wl_proxy *o, uint32_t scale)
{
    struct node *n; void *hwnd, *surface; uint32_t size, own, pass = scale, big; void (*next)(void *, struct wl_proxy *, uint32_t);
    pthread_mutex_lock(&lock);
    for (n = nodes; n && (n != data || n->scale_obj != o); n = n->next) ;
    if (!n) { pthread_mutex_unlock(&lock); return; }        /* its window's thread has just taken it away */
    n->scale = scale / 120.0; n->told = scale; n->held = 0; moved(n);
    size = n->size; own = n->own; hwnd = n->hwnd; surface = n->surface; next = n->orig; big = largest_scale();
    for (int i = 0; i < 16; i++) if (states[i].top && states[i].surface == surface)
    {
        if (!shown && scale < big) { n->held = scale; n->until = NOT_SHOWN; pass = big; }
        /* on a screen already; and the desktop does not decide its size */
        else if (scale < n->driver && size && states[i].gw && !(states[i].bits & FILLS)) { n->held = scale; n->until = now_ms() + HOLD_MS; pass = 0; pthread_cond_signal(&wake); }
    }
    if (pass == n->driver && n->held) pass = 0;
    if (pass) n->driver = pass;
    if (n->surface == p.surface && p.surface) show_pointer();
    pthread_mutex_unlock(&lock);
    if (pass) next(hwnd, o, pass);
    tell(hwnd, scale, own, size, (void *)next);
    tell_state(surface, hwnd, scale, (void *)next);
}
static fn scale_listener[] = {(fn)on_scale};

/* the screens a window lies on; while it lies on two of them, the first one counts */
static void on_screen(void *surface, void *output, int enter)
{
    struct node *n; void *hwnd = NULL, *code = NULL; uint32_t scale = 0, size = 0, own = 0; int i;
    pthread_mutex_lock(&lock);
    for (n = nodes; n && n->surface != surface; n = n->next) ;
    for (i = 0; i < 16 && screens[i].output != output; i++) ;
    if (n && output && i < 16)
    {
        if (enter) n->on |= 1u << i; else n->on &= ~(1u << i);
        if (moved(n)) { size = n->size; own = n->own; hwnd = n->hwnd; scale = n->told; code = (void *)n->orig; }
        if (n->size) shown = 1;
        if (enter && n->held && n->until == NOT_SHOWN)
        {
            n->until = now_ms() + HOLD_MS;
            for (int k = 0; k < 16; k++) if (states[k].top && states[k].surface == surface && (states[k].bits & FILLS)) { n->until = 0; run_on(driver_queue, unanswered_listener); }
            pthread_cond_signal(&wake);
        }
    }
    pthread_mutex_unlock(&lock);
    if (hwnd && scale) tell(hwnd, scale, own, size, code);
}
static void surface_enter(void *data, struct wl_proxy *s, void *output) { (void)data; on_screen(s, output, 1); }
static void surface_leave(void *data, struct wl_proxy *s, void *output) { (void)data; on_screen(s, output, 0); }
static void surface_other(void *data, struct wl_proxy *s, int32_t v) { (void)data; (void)s; (void)v; }
static fn surface_listener[] = {(fn)surface_enter, (fn)surface_leave, (fn)surface_other, (fn)surface_other};

static void screen_changed(int i)      /* lock held; the windows that lie on it alone; the scale event that follows passes it on */
{
    for (struct node *n = nodes; n; n = n->next) if (n->size && n->on == 1u << i) { n->size = screens[i].size; n->own = own_scale(&screens[i]); }
}
static void (*output_mode)(void *, struct wl_proxy *, uint32_t, int32_t, int32_t, int32_t);
static void on_mode(void *data, struct wl_proxy *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh)
{
    int i;
    pthread_mutex_lock(&lock);
    for (i = 0; i < 16 && screens[i].output != o; i++) ;
    if (i < 16 && (flags & 1)) { screens[i].size = (uint32_t)w | (uint32_t)h << 16; screen_changed(i); }
    pthread_mutex_unlock(&lock);
    output_mode(data, o, flags, w, h, refresh);
}
static void (*output_logical)(void *, struct wl_proxy *, int32_t, int32_t);
static void on_logical(void *data, struct wl_proxy *o, int32_t w, int32_t h)
{
    pthread_mutex_lock(&lock);
    for (int i = 0; i < 16; i++) if (screens[i].xdg == o) { screens[i].longer = w > h ? w : h; screen_changed(i); }
    pthread_mutex_unlock(&lock);
    output_logical(data, o, w, h);
}

static void (*pointer_enter)(void *, struct wl_proxy *, uint32_t, void *, int32_t, int32_t);
static void on_enter(void *data, struct wl_proxy *o, uint32_t serial, void *surface, int32_t x, int32_t y)
{
    void *hwnd = NULL; uint32_t scale = 0, size = 0, own = 0;
    pthread_mutex_lock(&lock);
    p.surface = surface; p.serial = serial;
    drop_question();
    __atomic_store_n(&place.since, now_ms(), __ATOMIC_RELAXED); place.asked = 0;
    if (watching) pthread_cond_signal(&wake);
    for (struct node *n = nodes; n; n = n->next) if (n->surface == surface) { hwnd = n->hwnd; scale = n->told; size = n->size; own = n->own; }
    pthread_mutex_unlock(&lock);
    pointer_enter(data, o, serial, surface, x, y);
    if (hwnd && scale) tell(hwnd, scale, own, size, (void *)pointer_enter);   /* again, in case the program was not listening yet */
}

static void (*pointer_leave)(void *, struct wl_proxy *, uint32_t, void *), (*pointer_frame)(void *, struct wl_proxy *);
static void (*pointer_motion)(void *, struct wl_proxy *, uint32_t, int32_t, int32_t);
static void place_known(void)          /* at each move of the mouse: without the lock when there is nothing to do */
{
    if (!__atomic_load_n(&place.since, __ATOMIC_RELAXED)) return;
    pthread_mutex_lock(&lock); __atomic_store_n(&place.since, 0, __ATOMIC_RELAXED); pthread_mutex_unlock(&lock);
}
static void on_leave(void *data, struct wl_proxy *o, uint32_t serial, void *surface) { place_known(); pointer_leave(data, o, serial, surface); }
static void on_motion(void *data, struct wl_proxy *o, uint32_t time, int32_t x, int32_t y) { place_known(); pointer_motion(data, o, time, x, y); }
static void on_place(void *data, struct wl_proxy *o, uint32_t serial, void *surface, int32_t x, int32_t y)     /* the driver's thread */
{
    struct wl_proxy *pointer = NULL; void *hwnd = NULL; (void)data; (void)serial;
    pthread_mutex_lock(&lock);
    if (o == place.question)
    {
        drop_question();
        if (place.since && surface == p.surface) { pointer = place.pointer; data = place.data; }
        for (struct node *n = nodes; n; n = n->next) if (n->surface == surface) hwnd = n->hwnd;
    }
    pthread_mutex_unlock(&lock);
    if (!pointer) return;
    pointer_motion(data, pointer, 0, x, y);     /* as if the mouse had moved there */
    if (real_version(pointer) >= 5) pointer_frame(data, pointer);
    if (hwnd) post(hwnd, WM_POINTER_PLACE, 0, 0, (void *)pointer_motion);
}
static void nothing(void) {}
static fn question_listener[11] = {(fn)on_place, nothing, nothing, nothing, nothing, nothing, nothing, nothing, nothing, nothing, nothing};

int wl_proxy_add_listener(struct wl_proxy *o, fn *impl, void *data)
{
    const char *c;
    if (is_fake(o)) return 0;
    if (impl && (c = wl_proxy_get_class(o)) && c[0] == 'x' && from_driver((void *)impl[0]))
    {
        static fn surface[1] = {(fn)on_configure}, top[8]; struct state *t; int k = 0;
        pthread_mutex_lock(&lock);
        if (!strcmp(c, "xdg_surface") && (t = state_of(o))) { t->configure = (void *)impl[0]; k = 1; }
        if (!strcmp(c, "xdg_toplevel")) for (int i = 0; i < 16; i++) if (states[i].top == o)
        { states[i].size = (void *)impl[0]; memcpy(top, impl, 2 * sizeof(fn)); top[0] = (fn)on_size; k = 2; }   /* bound at version 1 to 3: two events */
        pthread_mutex_unlock(&lock);
        return real_add_listener(o, k == 1 ? surface : k == 2 ? top : impl, data);
    }
    if (impl && (c = wl_proxy_get_class(o)) && !strcmp(c, "wl_buffer") && from_nvidia((void *)impl[0]))
    {
        static fn buffer[1] = {(fn)on_release}; int i;
        pthread_mutex_lock(&lock);
        for (i = 0; i < 64 && pictures[i].buffer; i++) ;
        if (i < 64) pictures[i] = (struct picture){.buffer = o, .release = (void *)impl[0], .data = data};
        pthread_mutex_unlock(&lock);
        return real_add_listener(o, i < 64 ? buffer : impl, data);
    }
    if (impl && (c = wl_proxy_get_class(o)) && (c[0] == 'w' || c[0] == 'z') && from_driver((void *)impl[0]))
    {
        if (!strcmp(c, "wl_registry"))
        {
            int r = real_add_listener(o, impl, data);
            if (!r && !g.ready && stand_in())
                ((void (*)(void *, struct wl_proxy *, uint32_t, const char *, uint32_t))impl[0])(data, o, FAKE_NAME, "wp_cursor_shape_manager_v1", 2);
            return r;
        }
        if (!strcmp(c, "wp_fractional_scale_v1"))
        {
            struct node *n;
            pthread_mutex_lock(&lock);
            for (n = nodes; n && n->scale_obj != o; n = n->next) ;
            if (n) { n->orig = (void *)impl[0]; n->hwnd = data; }
            pthread_mutex_unlock(&lock);
            if (n) return real_add_listener(o, scale_listener, n);
        }
        if (!strcmp(c, "wl_output"))
        {
            static fn copy[8]; extern const struct wl_interface wl_output_interface; int i;
            memcpy(copy, impl, (wl_output_interface.event_count < 6 ? wl_output_interface.event_count : 6) * sizeof(fn));
            output_mode = (void *)impl[1]; copy[1] = (fn)on_mode;
            pthread_mutex_lock(&lock);
            for (i = 0; i < 16 && screens[i].output; i++) ;
            if (i < 16) screens[i] = (struct screen){.output = o};
            pthread_mutex_unlock(&lock);
            return real_add_listener(o, copy, data);
        }
        if (!strcmp(c, "zxdg_output_v1"))
        {
            static fn copy[5]; memcpy(copy, impl, sizeof(copy));   /* position, size, done, name, description */
            output_logical = (void *)impl[1]; copy[1] = (fn)on_logical;
            return real_add_listener(o, copy, data);
        }
        if (!strcmp(c, "wl_pointer"))
        {
            static fn copy[16]; memcpy(copy, impl, 9 * sizeof(fn));   /* version 5 to 7: nine events; the driver binds no newer one */
            int k = wl_pointer_interface.event_count;
            uint32_t v = real_version(o); if (v >= 8 && k >= 10) copy[9] = impl[9]; if (v >= 9 && k >= 11) copy[10] = impl[10];
            pointer_enter = (void *)impl[0]; copy[0] = (fn)on_enter;
            pointer_leave = (void *)impl[1]; copy[1] = (fn)on_leave; pointer_motion = (void *)impl[2]; copy[2] = (fn)on_motion; pointer_frame = (void *)impl[5];
            pthread_mutex_lock(&lock); place.pointer = o; place.data = data; pthread_mutex_unlock(&lock);
            return real_add_listener(o, copy, data);
        }
    }
    return real_add_listener(o, impl, data);
}

static void gone(struct wl_proxy *o)
{
    pthread_mutex_lock(&lock);
    if (o == p.pointer) p.pointer = NULL;
    if (o && (o == place.pointer || o == place.seat)) { if (o == place.seat) place.seat = NULL; place.pointer = NULL; __atomic_store_n(&place.since, 0, __ATOMIC_RELAXED); }
    for (int i = 0; i < 16; i++) { if (o && states[i].top == o) { states[i].top = NULL; states[i].serial = 0; states[i].hwnd = NULL; } if (o && states[i].xdg == o) states[i] = (struct state){0}; }
    for (int i = 0; i < 64; i++) if (o && (parts[i].surface == (void *)o || parts[i].parent == (void *)o)) parts[i] = (struct part){0}; else if (o && parts[i].sub == o) parts[i].sub = NULL;
    for (int i = 0; i < 128; i++) if (o && (views[i].view == o || views[i].surface == (void *)o)) { views[i].view = NULL; views[i].surface = NULL; }
    for (int i = 0; i < 64; i++) { if (o && pictures[i].buffer == o) pictures[i] = (struct picture){0}; if (o && pictures[i].surface == o) { pictures[i].surface = NULL; pictures[i].shown = 0; } }
    for (int i = 0; i < 16; i++) if (o && screens[i].output == o)
    {
        screens[i] = (struct screen){0};
        for (struct node *n = nodes; n; n = n->next) n->on &= ~(1u << i);
    }
    for (struct node **q = &nodes; *q; q = &(*q)->next) if ((*q)->scale_obj == o) { struct node *d = *q; *q = d->next; free(d); break; }
    pthread_mutex_unlock(&lock);
}

uint32_t wl_proxy_get_version(struct wl_proxy *o) { return is_fake(o) ? 2 : real_version(o); }
void wl_proxy_destroy(struct wl_proxy *o)
{
    if (is_fake(o)) return;
    gone(o);
    real_destroy(o);
}

struct wl_proxy *wl_proxy_marshal_flags(struct wl_proxy *o, uint32_t op, const struct wl_interface *iface, uint32_t ver, uint32_t flags, ...)
{
    union wl_argument a[20]; const char *s; int n = 0; va_list v; struct wl_proxy *r;
    va_start(v, flags);
    if (is_fake(o))
    {
        r = NULL;
        pthread_mutex_lock(&lock);
        if ((void *)o == &fake_manager && op == 1) { (void)va_arg(v, void *); p.pointer = va_arg(v, void *); r = (void *)&fake_device; }
        if ((void *)o == &fake_device && op == 1) { p.serial = va_arg(v, uint32_t); p.shape = va_arg(v, uint32_t); show_pointer(); }
        if ((void *)o == &fake_device && op == 0) p.shape = 0;   /* a picture of the program's own, or none */
        pthread_mutex_unlock(&lock);
        va_end(v);
        return r;
    }
    /* the arguments, by the signature of the request, as libwayland itself reads them */
    for (s = (*(const struct wl_interface **)o)->methods[op].signature; *s && n < 20; s++)
        switch (*s)
        {
        case 'i': case 'f': case 'h': a[n++].i = va_arg(v, int32_t); break;
        case 'u': a[n++].u = va_arg(v, uint32_t); break;
        case 's': a[n++].s = va_arg(v, const char *); break;
        case 'o': case 'n': case 'a': a[n++].o = va_arg(v, void *); break;
        }
    va_end(v);
    if (iface && op == 0 && n == 4 && a[0].u == FAKE_NAME && !strcmp(iface->name, "wp_cursor_shape_manager_v1")) return (void *)&fake_manager;
    if (flags & DESTROY) gone(o);
    else if (!iface && op == 2 && from_driver(__builtin_return_address(0)) && placed(o, op, a)) return NULL;
    r = wl_proxy_marshal_array_flags(o, op, iface, ver, flags, a);
    if (!(flags & DESTROY) && (iface ? op == 1 || op == 2 : op == 1 || op == 3 || op == 4 || op == 6)) requested(o, op, iface, a, r);
    if (r && iface && op == 0 && n == 1 && !strcmp(iface->name, "wl_pointer") && from_driver(__builtin_return_address(0)))
    { pthread_mutex_lock(&lock); place.seat = o; pthread_mutex_unlock(&lock); }
    if (r && iface && op == 1 && n == 2 && !strcmp(iface->name, "zxdg_output_v1"))
    {
        pthread_mutex_lock(&lock);
        for (int i = 0; i < 16; i++) if (screens[i].output && screens[i].output == a[1].o) screens[i].xdg = r;
        pthread_mutex_unlock(&lock);
    }
    if (r && iface && op == 1 && n == 2 && !strcmp(iface->name, "wp_fractional_scale_v1") && from_driver(__builtin_return_address(0)))
    {
        struct node *d = calloc(1, sizeof(*d));
        if (d)
        {
            d->scale_obj = r; d->surface = a[1].o; d->scale = 1.0;
            pthread_mutex_lock(&lock); d->next = nodes; nodes = d; pthread_mutex_unlock(&lock);
            if (!wl_proxy_get_listener(a[1].o))    /* a small window that is shown again has it already */
                real_add_listener(a[1].o, surface_listener, wl_proxy_get_user_data(a[1].o));   /* the driver has none, but keeps the window there */
        }
    }
    return r;
}
