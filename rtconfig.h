#ifndef MANGOBAR_RTCONFIG_H
#define MANGOBAR_RTCONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MANGOBAR_MAX_TAGS 31
#define MANGOBAR_MAX_ACTIONS 128
#define MANGOBAR_MAX_MODULES 64
#define MANGOBAR_MAX_LAYOUTS 8 // extra layouts besides the default one
#define MANGOBAR_MAX_CUSTOM 64
#define MANGOBAR_MAX_BATTERIES 16
#define MANGOBAR_MAX_TRAY_RULES 32
#define MANGOBAR_TRAY_RULE_LEN 64
#define MANGOBAR_MAX_ALTS 128
#define MANGOBAR_MAX_TOOLTIPS 128
#define MANGOBAR_MAX_ICONS 64
#define MANGOBAR_MAX_LENS 128
#define MANGOBAR_MAX_CONFIGS 64
#define MANGOBAR_MAX_OUTPUT_NAMES 64

enum MangoModule {
  M_NONE = 0,
  M_TAGS,
  M_LAYOUT,
  M_TITLE,
  M_TRAY,
  M_CPU,
  M_MEM,
  M_BRIGHTNESS,
  M_WIREPLUMBER,
  M_CLOCK_TIME,
  M_CLOCK_DATE,
  M_KEYMODE,
  M_KBLAYOUT,
  M_NETWORK,
  M_HIDE_CLIENTS,
  M_MPD,
  M_BATTERY,
  M_CUSTOM = 100, // + index into g_cfg.customs
};

// "on" / "off" (and "oneshot" for single) icons of an MPD option
typedef struct {
  char on[16], off[16], oneshot[16];
} MpdToggleIcons;

typedef struct {
  char name[64]; // e.g. "power" -> CSS #custom-power
  char exec[256]; // command that prints the module text
  char format[256]; // format string; "{}" is replaced with exec output
  int interval; // refresh interval in seconds
  int signal; // SIGRTMIN+N used to trigger an update (0 = none)
  char output[256]; // latest command output
  uint64_t last_run_ms;
  bool enabled;
} MangoCustomModule;

// Icon sets for the wireplumber module's "format-icons" (each is a level array)
typedef enum {
  WPI_HEADPHONE,
  WPI_SPEAKER,
  WPI_BT_EARPHONE,
  WPI_BT_SPEAKER,
  WPI_DEFAULT,
  WPI_COUNT
} WpIconKind;

// At most this many level icons are kept per "format-icons" entry; extra
// icons in the config are ignored.
#define WPI_MAX_LEVEL_ICONS 5

typedef struct {
  char icons[WPI_MAX_LEVEL_ICONS][16];
  int count;
} IconSet;

#define MANGOBAR_MAX_STATES 256

// One "states" entry of a module: class `name` with its threshold
typedef struct {
  char module[40];
  char name[32];
  int value;
} MangoState;

// Per-instance battery module ("battery" + "battery#<device>")
typedef struct {
  char name[40]; // module name used for hotspots/actions: "battery" or "battery#BAT0"
  char device[32]; // UPower device (NativePath, e.g. BAT0, or object path); "" = first battery
  char fmt[64];
  char icon_charging[16];
  char icon_full[16];
  char icon_discharging[16];
  char icon_ac[16];
  char icons[MANGOBAR_MAX_ICONS][16];
  int icon_count;
  bool hide_on_ac;
  bool enabled; // placed in a modules-* list
} MangoBatteryCfg;

typedef struct {
  char module[32];
  char left[256];
  char middle[256];
  char right[256];
  char scroll_up[256];
  char scroll_down[256];
  int scroll_interval; // ms; -1 = use the global setting
  double smooth_scroll_threshold; // -1 = use the global setting
} MangoAction;

typedef struct {
  char module[32]; /* internal module name, e.g. "cpu", "custom-power" */
  char fmt[256];   /* format-alt string */
} MangoAltFormat;

typedef struct {
  char module[32]; /* internal module name */
  char fmt[256];   /* tooltip-format string (empty = built-in default) */
  bool disabled;   /* "tooltip": false */
  int max_len;     /* "tooltip-max-length": chars per line; -1 = global, 0 = off */
} MangoTooltipFormat;

typedef struct {
  char module[32]; /* internal module name */
  int max_length;  /* 0 = unlimited */
} MangoMaxLen;

typedef struct {
  char module[32]; /* internal module name */
  char text[16];   /* cut marker; may be empty (hard cut) */
} MangoEllipsis;

typedef struct {
  int bar_height;
  int buffer_scale;
  int radius_default;
  int layer;
  int max_title_len;
  int sys_interval;
  int cpu_interval; // seconds; 0 = use sys_interval
  int mem_interval; // seconds; 0 = use sys_interval
  int net_interval; // seconds; 0 = use sys_interval
  int tag_count;
  int scroll_interval; // ms; 0 disables scroll debounce
  double smooth_scroll_threshold; // axis units per synthetic scroll step
  char font[256]; // bar font: fontconfig name or font file path (config only)
  char tag_names[MANGOBAR_MAX_TAGS][16];
  // Per-state labels: [0]=active [1]=occupied [2]=urgent [3]=empty; "" = unset
  char tag_state_names[4][MANGOBAR_MAX_TAGS][16];
  uint32_t pinned_tags; // bitmask of tags always shown
  char overview_label[64];
  bool only_occupied;
  char separator[16];
  int tray_pad;
  int tray_gap;
  int tray_icon_size; // 0 = auto from bar height
  bool tray_hide_empty; // hide the button while the popup has no icons
  bool tray_pinned_left; // pinned icons left of the button (false = right)
  char tray_fmt_open[32];   // button text while the popup is open ("" = auto)
  char tray_fmt_closed[32]; // button text while closed ("" = auto)
  // Item patterns (matched against the SNI Id / Title, case-insensitive,
  // `*` and `?` wildcards). Pinned items stay in the bar instead of the popup;
  // hidden items are shown nowhere (hidden wins over pinned).
  char tray_pinned[MANGOBAR_MAX_TRAY_RULES][MANGOBAR_TRAY_RULE_LEN];
  int tray_pinned_count;
  char tray_hidden[MANGOBAR_MAX_TRAY_RULES][MANGOBAR_TRAY_RULE_LEN];
  int tray_hidden_count;
  char brightness_dev[64];
  char brightness_fmt[64];
  double brightness_scroll_step; // percentage points per scroll tick
  char wireplumber_fmt[64];
  char wireplumber_fmt_muted[64]; // empty = reuse wireplumber_fmt
  char wireplumber_fmt_disconnected[64]; // empty = reuse wireplumber_fmt
  bool wireplumber_default_icons_set; // "format-icons" has its own "default"
  char wireplumber_tooltip_muted[256];        // empty = reuse tooltip-format
  char wireplumber_tooltip_disconnected[256]; // empty = reuse tooltip-format
  double wireplumber_scroll_step; // percentage points per scroll tick
  double wireplumber_max;         // percentage
  char layout_format[64];
  char title_format[128];
  char cpu_format[64];
  char mem_format[64];
  char mem_unit[8];
  char clock_time_format[128];
  char clock_date_format[128];
  char keymode_format[64];
  char mpd_server[128];   // unix socket path or host; empty = $MPD_HOST / default
  int mpd_port;           // 0 = $MPD_PORT / 6600
  char mpd_password[256];
  int mpd_retry_interval;         // seconds between reconnect attempts
  int mpd_connect_timeout;        // seconds for connect + handshake; 0 = off
  int mpd_playing_interval;       // ms between status re-reads while playing
  char mpd_format[256];
  char mpd_format_paused[256];       // empty = reuse mpd_format
  char mpd_format_stopped[256];      // empty = hide the module
  char mpd_format_disconnected[256]; // empty = hide the module
  char mpd_tooltip_paused[256];       // empty = reuse tooltip-format
  char mpd_tooltip_stopped[256];      // empty = reuse tooltip-format
  char mpd_tooltip_disconnected[256]; // empty = reuse tooltip-format
  char mpd_unknown_tag[32];
  char mpd_state_playing[16], mpd_state_paused[16];
  char mpd_state_stopped[16], mpd_state_disconnected[16];
  MpdToggleIcons mpd_toggle[4]; // consume, random, repeat, single
  char keyboardlayout_format[64];
  char network_format[64];
  char network_format_disconnected[64]; // empty = reuse network_format
  char network_format_wifi[64];         // empty = reuse network_format
  char network_format_ethernet[64];     // empty = reuse network_format
  char network_icon_wifi[16];
  char network_icon_ethernet[16];
  char network_icon_disconnected[16];
  char network_signal_icons[MANGOBAR_MAX_ICONS][16]; // weak -> strong
  int network_signal_icon_count;
  char hide_clients_format[64];
  MangoBatteryCfg batteries[MANGOBAR_MAX_BATTERIES];
  int battery_count;
  MangoState states[MANGOBAR_MAX_STATES];
  int state_count;
  char brightness_icons[MANGOBAR_MAX_ICONS][16];
  int brightness_icon_count;
  IconSet wireplumber_format_icons[WPI_COUNT];
  char wireplumber_muted_icon[16];
  char wireplumber_bt_icon[16];
  int left_order[MANGOBAR_MAX_MODULES];
  int left_count;
  int center_order[MANGOBAR_MAX_MODULES];
  int center_count;
  int right_order[MANGOBAR_MAX_MODULES];
  int right_count;
  MangoCustomModule customs[MANGOBAR_MAX_CUSTOM];
  int custom_count;
  MangoAction actions[MANGOBAR_MAX_ACTIONS];
  int action_count;
  MangoAltFormat alts[MANGOBAR_MAX_ALTS];
  int alt_count;
  MangoAltFormat hovers[MANGOBAR_MAX_ALTS]; // "format-hover" per module
  int hover_count;
  int hover_delay_ms; // global "hover-delay" before "format-hover" shows
  MangoTooltipFormat tooltips[MANGOBAR_MAX_TOOLTIPS];
  int tooltip_count;
  MangoMaxLen max_lens[MANGOBAR_MAX_LENS];
  int max_len_count;
  int tooltip_max_len; // global "tooltip-max-length": chars per tooltip line (0 = unlimited)
  char ellipsis[16]; // global cut marker for over-long text (default "...")
  MangoEllipsis ellipses[MANGOBAR_MAX_LENS]; // per-module overrides
  int ellipsis_count;
  char css_path[512];
  bool hot_reload_config;
  bool hot_reload_style;
  // Layouts: alternate left/center/right sets. Layout 0 is the default one (the
  // lists above: first "layouts" entry, or the top-level modules-*); layout N > 0
  // is layouts[N - 1].
  struct MangoLayout {
    char name[32];
    int order[3][MANGOBAR_MAX_MODULES]; // left, center, right
    int count[3];
  } layouts[MANGOBAR_MAX_LAYOUTS];
  int layout_count; // extra layouts only
  char default_layout_name[32];
  // "layout-rotate"
  int rotate_ms;          // 0 = switch instantly
  double rotate_curve[4]; // cubic-bezier x1 y1 x2 y2
  int rotate_interval_ms; // auto-rotate period, 0 = off
  bool rotate_hover_pause;
} MangoConfig;

// Module list of one box (0 left, 1 center, 2 right) of a layout.
static inline const int *mango_layout_order(const MangoConfig *c, int layout,
                                            int box, int *count) {
  if (layout > 0 && layout <= c->layout_count) {
    *count = c->layouts[layout - 1].count[box];
    return c->layouts[layout - 1].order[box];
  }
  *count = box == 0 ? c->left_count : box == 1 ? c->center_count : c->right_count;
  return box == 0 ? c->left_order : box == 1 ? c->center_order : c->right_order;
}

typedef struct {
  MangoConfig config;
  char *output_names[MANGOBAR_MAX_OUTPUT_NAMES];
  size_t output_count;
} MangoConfigProfile;

typedef struct {
  MangoConfigProfile *profiles;
  size_t count;
  int default_index; /* -1 when no output-less fallback exists */
} MangoConfigSet;

typedef enum {
  MANGO_CONFIG_NO_MATCH = 0,
  MANGO_CONFIG_MATCH_ENABLED,
} MangoConfigMatch;

/* Legacy single-config runtime view; `g_cfg` expands to the pointed config. */
extern MangoConfig *g_cfg_ptr;
#define g_cfg (*g_cfg_ptr)

void mango_config_defaults(void);
// Load one legacy root-object config; returns 0 on success.
int mango_config_load(const char *path);
// Parse one legacy root-object config from a string; returns 0 on success.
int mango_config_parse(const char *jsonc);

// Parse/load a configuration set. Accepts either a single object or a root
// array of profile objects. On failure err receives a user-facing reason
// (profile index included for per-profile errors).
int mango_config_set_parse(MangoConfigSet *set, const char *jsonc, char *err,
                           size_t errsz);
int mango_config_set_load(MangoConfigSet *set, const char *path, char *err,
                          size_t errsz);
void mango_config_set_destroy(MangoConfigSet *set);
// Match an xdg-output name. Returns MATCH_ENABLED and fills *profile when a
// profile or the default fallback applies, otherwise NO_MATCH.
MangoConfigMatch mango_config_set_match(const MangoConfigSet *set,
                                        const char *output_name,
                                        MangoConfigProfile **profile);

// Search order: $MANGOBAR_CONFIG, ~/.config/mangobar/config.jsonc
const char *mango_config_find_default(char *buf, size_t sz);

#endif
