// ---------- Bar ----------
#define MAX_HOTSPOTS 256
#define MAX_TRAY_HOTSPOTS 16

typedef struct {
  char module[64];
  int tag; // -1 = not a tag
  uint32_t x1, x2; // logical coords
  char text[160]; // rendered text (tooltip fallback)
} Hotspot;

typedef struct {
  MangobarTrayItem *item;
  uint32_t x1, x2; // logical coords
} TrayHotspot;

#define MAX_MODULE_ENTRIES 128
#define MANGOBAR_BUF_POOL 2
#define BAR_MAX_SLOTS (MAX_MODULE_ENTRIES * 3)

#define BAR_MAX_DIRTY 8
typedef struct {
  int n;
  int x0[BAR_MAX_DIRTY], y0[BAR_MAX_DIRTY];
  int x1[BAR_MAX_DIRTY], y1[BAR_MAX_DIRTY];
} DirtyList;

static bool rect_overlap(int ax0, int ay0, int ax1, int ay1, int bx0, int by0,
                         int bx1, int by1) {
  return ax0 < bx1 && bx0 < ax1 && ay0 < by1 && by0 < ay1;
}

static void dirty_add(DirtyList *d, int x0, int y0, int x1, int y1) {
  if (x1 <= x0 || y1 <= y0)
    return;
  if (d->n >= BAR_MAX_DIRTY) {
    for (int i = 0; i < d->n; i++) {
      if (d->x0[i] < x0)
        x0 = d->x0[i];
      if (d->y0[i] < y0)
        y0 = d->y0[i];
      if (d->x1[i] > x1)
        x1 = d->x1[i];
      if (d->y1[i] > y1)
        y1 = d->y1[i];
    }
    d->n = 1;
    d->x0[0] = x0;
    d->y0[0] = y0;
    d->x1[0] = x1;
    d->y1[0] = y1;
    return;
  }
  d->x0[d->n] = x0;
  d->y0[d->n] = y0;
  d->x1[d->n] = x1;
  d->y1[d->n] = y1;
  d->n++;
  bool merged = true;
  while (merged) {
    merged = false;
    for (int i = 0; i < d->n && !merged; i++) {
      for (int j = i + 1; j < d->n && !merged; j++) {
        if (!rect_overlap(d->x0[i], d->y0[i], d->x1[i], d->y1[i], d->x0[j],
                          d->y0[j], d->x1[j], d->y1[j]))
          continue;
        if (d->x0[j] < d->x0[i])
          d->x0[i] = d->x0[j];
        if (d->y0[j] < d->y0[i])
          d->y0[i] = d->y0[j];
        if (d->x1[j] > d->x1[i])
          d->x1[i] = d->x1[j];
        if (d->y1[j] > d->y1[i])
          d->y1[i] = d->y1[j];
        int last = d->n - 1;
        d->x0[j] = d->x0[last];
        d->y0[j] = d->y0[last];
        d->x1[j] = d->x1[last];
        d->y1[j] = d->y1[last];
        d->n--;
        merged = true;
      }
    }
  }
}

typedef struct {
  char ident[80];
  char key[160];
  uint32_t x0, y0, x1, y1;
  pixman_image_t *raster;
} BarSlot;

typedef struct {
  struct Bar *bar;
  int idx;
} BarBufTag;

typedef struct {
  char full[64];
  char short_name[16];
  char variant[64];
  char short_description[16];
} KeyboardLayoutInfo;

typedef struct Bar {
  struct wl_output *wl_output;
  struct wl_surface *wl_surface;
  struct zwlr_layer_surface_v1 *layer_surface;
  struct zxdg_output_v1 *xdg_output;
  uint32_t registry_name;
  char *name;
  int out_x, out_y; // output position in global coords
  int out_w, out_h; // output logical size
  bool configured;
  int scale;          // effective buffer scale for this output
  int wl_scale;       // physical scale factor reported by wl_output.scale
  uint32_t logical_w, logical_h; // logical surface size
  int tag_count;      // max tag number reported by the WM for this output
  uint32_t width, height;
  uint32_t stride, bufsize;
  uint32_t mtags, ctags, urg, sel;
  uint32_t atags;
  char layout[32];
  char title[256];
  char appid[128];
  char keymode[32];
  KeyboardLayoutInfo kb_layout;
  int cpu_pct, mem_pct;
  double cpu_load;
  int hideclients;
  int hover_tag; // hovered tag index, -1 = none
  char hover_module[64]; // hovered non-tag module ("#module:hover"), "" = none
  char hover_tray[128];  // hovered pinned tray item ("#tray-item:hover"), "" = none
  uint64_t hover_since;  // start of the "hover-delay" wait; 0 = not waiting
  bool hover_text;       // hover_module shows its "format-hover"
  uint32_t hover_w;      // its on-screen width just before that
  int battery_pct[MANGOBAR_MAX_BATTERIES];
  bool battery_present[MANGOBAR_MAX_BATTERIES];
  bool battery_on_ac[MANGOBAR_MAX_BATTERIES];
  char battery_status[MANGOBAR_MAX_BATTERIES][64];
  double battery_watts[MANGOBAR_MAX_BATTERIES];
  bool wireplumber_bt;
  int wireplumber_kind;
  int brightness_pct, wireplumber_pct;
  bool wireplumber_muted;
  bool wireplumber_available; // false while WirePlumber/default sink is missing
  char time_str[16];
  uint8_t alt_on[MANGOBAR_MAX_ALTS];
  int layout_sel; // layout picked at runtime + 1; 0 = the config's "layout"
  pixman_image_t *rot_from, *rot_out; // set while a layout rotation runs
  uint64_t rot_start;                 // 0 = starts with the next frame
  int rot_dir;                        // 1 up, -1 down
  // Device-px span of the left/center/right modules: last drawn, and as it was
  // when the rotation started
  int side_x0[3], side_x1[3], rot_x0[3], rot_x1[3];
  unsigned rot_static; // bit per side: same modules, so it does not slide
  uint64_t layout_due_ms;             // next auto-rotation; 0 = not scheduled
  char net_ifname[64];
  char net_ssid[64]; // wireless SSID (empty for wired / disconnected)
  char net_ipaddr[64]; // IPv4 address of the active interface (empty if none)
  bool net_up;   // an active interface with a carrier is present
  int net_kind;  // 0 = unknown, 1 = ethernet, 2 = wifi
  int net_dbm;           // smoothed wireless signal level in dBm
  bool net_signal_valid; // whether net_dbm holds a reading
  double net_rx_kbps, net_tx_kbps;
  bool redraw;
  bool overview_mode; // true when active_tags == [0]
  MangoConfigProfile *profile; // matched profile (NULL when disabled/unmatched)
  ProfileRuntime *rt;          // profile runtime (NULL before surface creation)
  bool active;                 // layer surface created for this output
  Hotspot hotspots[MAX_HOTSPOTS];
  int hotspot_count;
  TrayHotspot tray_hotspots[MAX_TRAY_HOTSPOTS];
  int tray_hotspot_count;
  pixman_image_t *cache;
  uint32_t cache_w, cache_h;
  bool paint_all;
  bool commit_pending;
  BarSlot slots[BAR_MAX_SLOTS];
  int slot_n;
  bool mid_painted;
  int mid_x0, mid_x1;
  uint64_t mid_key;
  DirtyList dirty;
  struct wl_buffer *buf[MANGOBAR_BUF_POOL];
  void *buf_data[MANGOBAR_BUF_POOL];
  size_t buf_size[MANGOBAR_BUF_POOL];
  bool buf_busy[MANGOBAR_BUF_POOL];
  int buf_next;
  uint64_t buf_used_ms[MANGOBAR_BUF_POOL]; // last commit, for idle trim
  int buf_stale[MANGOBAR_BUF_POOL][4]; // x0,y0,x1,y1 differing from cache
  BarBufTag buf_tag[MANGOBAR_BUF_POOL];
  AnimState anim;
  // Pinned tray icon boxes ("#tray-item") as drawn in the current frame, with
  // their transitions / animations applied (see tray_anim_update()).
  struct {
    MangobarTrayItem *item;
    ModuleStyle st;
  } tray_frames[MANGOBAR_TRAY_MAX_ITEMS];
  int tray_frame_count;
  uint64_t anim_drawn_ms; // time of the last draw, paces animation frames
  struct wl_callback *frame_cb; // outstanding frame callback (animation pacing)
  uint64_t poll_hash;     // hash of polled values at the last interval redraw
  struct wl_list link;
} Bar;

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct zxdg_output_manager_v1 *output_manager;
static struct wl_list bar_list;
// A bar text font: a Pango description and its line metrics in px
typedef struct {
  PangoFontDescription *desc;
  int ascent, descent;
} BarFont;
static BarFont *font;
static BarFont *g_draw_font; // scale-adjusted font for drawing
static uint32_t g_draw_scale = 1;
static char g_font_base[256]; // effective font string used for scaling
static char g_cfg_font[256];  // config font as a fontconfig pattern
static bool running = true;

static struct wl_seat *seat;
static struct wl_data_device_manager *data_manager;
static struct wl_pointer *pointer;
static struct wl_touch *touch;
static struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
static struct wp_cursor_shape_device_v1 *cursor_shape_device;
static Bar *pointer_bar;
static double pointer_x, pointer_y;
static int axis_steps[2];
static wl_fixed_t axis_value[2];
// Smooth pointer-axis motion is reported in small fractional values. Keep the
// unconsumed distance per axis so it can cross the threshold in a later frame.
static double axis_smooth_remainder[2];
static bool frame_has_axis;            // axis events arrived since last frame
static uint8_t axis_stop_mask;         // axes that reported gesture end
static bool sys_refresh; // force immediate system info refresh

static struct rxkb_context *kb_layout_registry;
static bool kb_layout_registry_ready;

static void cursor_shape_device_create(void);
static void cursor_shape_device_destroy(void);

static void format_keyboardlayout(const char *fmt,
                                  const KeyboardLayoutInfo *layout, char *out,
                                  size_t outsz) {
  if (!fmt || !*fmt) {
    snprintf(out, outsz, "%s", layout->full);
    return;
  }
  const FmtArg args[] = {{"{}", layout->full},
                         {"{long}", layout->full},
                         {"{short}", layout->short_name},
                         {"{shortDescription}", layout->short_description},
                         {"{variant}", layout->variant}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

static bool keyboard_layout_registry_init(void) {
  if (kb_layout_registry_ready)
    return kb_layout_registry != NULL;
  kb_layout_registry_ready = true;
  kb_layout_registry = rxkb_context_new(RXKB_CONTEXT_LOAD_EXOTIC_RULES);
  if (!kb_layout_registry)
    return false;
  if (!rxkb_context_parse_default_ruleset(kb_layout_registry)) {
    rxkb_context_unref(kb_layout_registry);
    kb_layout_registry = NULL;
    return false;
  }
  return true;
}

static void keyboard_layout_fallback(KeyboardLayoutInfo *layout) {
  const char *start = strchr(layout->full, '(');
  const char *end = start ? strchr(start, ')') : NULL;
  if (start && end && end > start) {
    start++;
    const char *comma = memchr(start, ',', end - start);
    if (comma)
      end = comma;
    while (start < end && isspace((unsigned char)*start))
      start++;
    while (end > start && isspace((unsigned char)end[-1]))
      end--;
  } else {
    start = layout->full;
    end = start + strnlen(start, 2);
  }
  size_t len = (size_t)(end - start);
  if (len >= sizeof(layout->short_name))
    len = sizeof(layout->short_name) - 1;
  for (size_t i = 0; i < len; i++)
    layout->short_name[i] = (char)tolower((unsigned char)start[i]);
  layout->short_name[len] = '\0';
  if (!layout->short_description[0])
    snprintf(layout->short_description, sizeof(layout->short_description),
             "%s", layout->short_name);
}

static void keyboard_layout_update(KeyboardLayoutInfo *layout,
                                   const char *full_name) {
  memset(layout, 0, sizeof(*layout));
  snprintf(layout->full, sizeof(layout->full), "%s",
           full_name ? full_name : "");
  if (keyboard_layout_registry_init()) {
    for (struct rxkb_layout *item = rxkb_layout_first(kb_layout_registry);
         item; item = rxkb_layout_next(item)) {
      const char *description = rxkb_layout_get_description(item);
      if (!description || strcmp(description, layout->full) != 0)
        continue;
      const char *short_name = rxkb_layout_get_name(item);
      const char *variant = rxkb_layout_get_variant(item);
      const char *brief = rxkb_layout_get_brief(item);
      snprintf(layout->short_name, sizeof(layout->short_name), "%s",
               short_name ? short_name : "");
      snprintf(layout->variant, sizeof(layout->variant), "%s",
               variant ? variant : "");
      snprintf(layout->short_description,
               sizeof(layout->short_description), "%s",
               brief && *brief ? brief : layout->short_name);
      break;
    }
  }
  if (!layout->short_name[0])
    keyboard_layout_fallback(layout);
}

typedef enum {
  TOUCH_TARGET_NONE,
  TOUCH_TARGET_BAR,
  TOUCH_TARGET_MENU,
  TOUCH_TARGET_SUBMENU,
  TOUCH_TARGET_GRAB,
} TouchTarget;

typedef struct {
  bool active;
  int32_t id;
  struct wl_surface *surface;
  Bar *bar;
  TouchTarget target;
  double down_x, down_y;
  double last_x, last_y;
  bool dismiss_menu;
  bool moved;
} TouchState;

static TouchState touch_state;

static void touch_state_reset(void) {
  memset(&touch_state, 0, sizeof(touch_state));
}

// Persistent WirePlumber (native API) client on its own GLib thread: volume
// and mute changes arrive through the mixer-api "changed" signal.
static atomic_int wpa_pct = -1;
static atomic_int wpa_muted = -1;
static atomic_int wpa_sink_bt;
static atomic_int wpa_sink_kind; // WPA_KIND_*
static atomic_bool wpa_available; // connected and a default sink is known
static atomic_bool wpa_dirty;
static int wpa_event_fd = -1;
static pthread_t wpa_thread;
static bool wpa_thread_started;
static GMainContext *wpa_ctx;
static GMainLoop *wpa_loop;
// Everything below is only touched from wpa_thread.
static WpCore *wpa_core;
static WpObjectManager *wpa_om;
static WpPlugin *wpa_mixer, *wpa_defnodes;
static int wpa_pending;
static guint wpa_node_id = G_MAXUINT32;
// Recovery timers (wpa_thread only): a pending full reconnect, and the
// watchdog that retries while no default sink is known.
static guint wpa_reconnect_src;
static guint wpa_recover_src;
static int wpa_recover_tries;

// udev backlight monitor: external brightness changes
static struct udev *g_udev;
static struct udev_monitor *g_udev_mon;
static int g_udev_fd = -1;
static bool brightness_dirty;

// Custom module realtime-signal triggers (SIGRTMIN+N, like Waybar's custom
// module "signal" option). The handler only sets flags and pokes an eventfd;
// the event loop wakes up and re-runs the affected modules.
static volatile sig_atomic_t
    custom_signal_dirty[MANGOBAR_MAX_CONFIGS][MANGOBAR_MAX_CUSTOM];
static struct {
  int signo;
  int pi; // profile index
  int ci; // custom index within the profile
} custom_signal_map[MANGOBAR_MAX_CONFIGS * MANGOBAR_MAX_CUSTOM];
static int custom_signal_count;
static int signal_fd = -1;

// Polled modules that are placed on at least one active bar. Backends and
// polling for modules nobody shows are never started.
enum {
  USE_CPU = 1 << 0, USE_MEM = 1 << 1, USE_NET = 1 << 2, USE_BACKLIGHT = 1 << 3,
  USE_VOLUME = 1 << 4, USE_BATTERY = 1 << 5, USE_CLOCK = 1 << 6,
  USE_TRAY = 1 << 7, USE_MPD = 1 << 8,
};
static unsigned g_used;

// Not time(): its coarse clock can still report the previous second right
// after a deadline computed from the precise clock has passed.
static time_t wall_sec(void) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return ts.tv_sec;
}

// Pango (tooltip / menu text) pulls in fontconfig, harfbuzz and a font map
// that stay resident after the tooltip is gone. Track use so they can be
// released once the tooltip/menu has been idle for a while.
#define PANGO_IDLE_MS 30000 // longer: fewer costly font map rebuilds
static uint64_t g_pango_ms;
static bool g_pango_live;
static PangoLayout *tracked_layout(cairo_t *cr) {
  g_pango_ms = now_ms();
  g_pango_live = true;
  return pango_cairo_create_layout(cr);
}

// Unmap clean file-backed pages (library code/rodata) from this process.
// They stay in the page cache and fault back in on demand. Only read-only
// private mappings with no copy-on-write pages are touched (never RELRO that
// was modified by relocation).
static void drop_clean_file_pages(void) {
  FILE *f = fopen("/proc/self/smaps", "r");
  if (!f)
    return;
  char line[512];
  unsigned long lo = 0, hi = 0;
  bool cand = false;
  while (fgets(line, sizeof(line), f)) {
    unsigned long a, b;
    char perms[8];
    int off = 0;
    if (sscanf(line, "%lx-%lx %7s %*x %*s %*s %n", &a, &b, perms, &off) >= 3 &&
        off > 0) {
      lo = a;
      hi = b;
      cand = perms[1] == '-' && perms[3] == 'p' && line[off] == '/';
    } else if (cand && strncmp(line, "Anonymous:", 10) == 0) {
      long kb = 0;
      sscanf(line + 10, "%ld", &kb);
      if (kb == 0)
        madvise((void *)lo, hi - lo, MADV_DONTNEED);
      cand = false;
    }
  }
  fclose(f);
}

// Hot reload (check "Hot reload" at the bottom)
static char g_cfg_file[512]; // config file in use; "" = built-in default
static char g_opt_css[512];  // -s override; "" = none
static int g_reload_fd = -1; // inotify fd
static uint64_t g_reload_at; // debounce deadline (ms); 0 = nothing pending
#define RELOAD_CONFIG 1
#define RELOAD_STYLE 2
static int g_reload_pend; // RELOAD_* bits waiting for the debounce
static volatile sig_atomic_t g_layout_sig; // SIGUSR2 received
static volatile sig_atomic_t g_reload_sig; // SIGUSR1 received
static void reload_read_events(void);
static void reload_tick(void);
static void reload_init(const char *css_file);

static const struct wl_pointer_listener pointer_listener;
static const struct wl_touch_listener touch_listener;

static MangobarTray *tray;
// Tray button is "open" while nothing is in the popup: no popup surface, but
// the button still toggles its open/closed text and #tray.open state.
static bool tray_empty_open;
static bool tray_popup_is_open(void);
static bool tray_popup_up(Bar *bar);
static void menu_close(void);
static bool tray_popup_stale(Bar *bar, int nitems);
static void tray_popup_toggle(Bar *bar, double x);

static int ipc_fd = -1;
static char ipc_buf[65536];
static size_t ipc_buf_len = 0;

// IPC debug log: enabled with MANGOBAR_LOG_IPC=1
static inline bool ipc_log_on(void) {
  static int on = -1;
  if (on < 0)
    on = getenv("MANGOBAR_LOG_IPC") != NULL;
  return on;
}
#define IPC_LOG(...)                                                           \
  do {                                                                         \
    if (ipc_log_on()) {                                                        \
      struct timespec ts;                                                      \
      clock_gettime(CLOCK_MONOTONIC, &ts);                                     \
      fprintf(stderr, "[%ld.%03ld] ", (long)ts.tv_sec,                        \
              ts.tv_nsec / 1000000);                                           \
      fprintf(stderr, __VA_ARGS__);                                            \
    }                                                                          \
  } while (0)
