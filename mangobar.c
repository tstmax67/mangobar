#define _GNU_SOURCE
#include <cairo/cairo.h>
#include <cjson/cJSON.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <math.h>
#include <net/if.h>
#include <pango/pango.h>
#include <pango/pangocairo.h>
#include <dirent.h>
#include <errno.h>
#include <fcft/fcft.h>
#include <fcntl.h>
#include <getopt.h>
#include <locale.h>
#include "input-event-codes.h"
#include <linux/wireless.h>
#include <libudev.h>
#include <pixman.h>
#include <poll.h>
#include <limits.h>
#include <sys/inotify.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <pthread.h>
// libwireplumber's module.h has a stray ';' after G_DECLARE_FINAL_TYPE, which
// -Wpedantic reports; it is not ours to fix.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <wp/wp.h>
#pragma GCC diagnostic pop
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-util.h>
#include <xkbcommon/xkbregistry.h>

#include "cursor-shape-v1-protocol.h"
#include "menu.h"
#include "defaults.h"
#include "rtconfig.h"
#include "style.h"
#include "anim.h"
#include "tray.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
#include "xdg-shell-protocol.h"

#ifndef MANGOBAR_VERSION
#define MANGOBAR_VERSION "unknown"
#endif

static void print_usage(const char *prog) {
  printf("Usage: %s [options]\n", prog);
  printf("\n");
  printf("A Wayland status bar for mangowm.\n");
  printf("\n");
  printf("Options:\n");
  printf("  -h            Show this help message and exit.\n");
  printf("  -v            Show version information and exit.\n");
  printf("  -c <path>     Use the given configuration file (JSONC).\n");
  printf("  -s <path>     Use the given CSS style file.\n");
}

// Default colors (overridable by style.css)
static const uint32_t active_fg_color_hex = 0x000000FF;
static const uint32_t active_bg_color_hex = 0x8BAA9BFF;
static const uint32_t occupied_fg_color_hex = 0xc3b695FF;
static const uint32_t occupied_bg_color_hex = 0x201B14FF;
static const uint32_t inactive_fg_color_hex = 0xC68A93FF;
static const uint32_t inactive_bg_color_hex = 0x201B14FF;
static const uint32_t urgent_fg_color_hex = 0x201B14FF;
static const uint32_t urgent_bg_color_hex = 0xDBD0C6FF;
static const uint32_t empty_fg_color_hex = 0xC68A93FF;
static const uint32_t empty_bg_color_hex = 0x201B14FF;
static const uint32_t layout_fg_color_hex = 0xC68A93FF;
static const uint32_t layout_bg_color_hex = 0x201B14FF;
static const uint32_t title_fg_color_hex = 0xC68A93FF;
static const uint32_t title_bg_color_hex = 0x201B14FF;
static const uint32_t cpu_fg_color_hex = 0xC68A93FF;
static const uint32_t cpu_bg_color_hex = 0x201B14FF;
static const uint32_t mem_fg_color_hex = 0xC68A93FF;
static const uint32_t mem_bg_color_hex = 0x201B14FF;
static const uint32_t brightness_fg_color_hex = 0xC68A93FF;
static const uint32_t brightness_bg_color_hex = 0x201B14FF;
static const uint32_t wireplumber_fg_color_hex = 0xC68A93FF;
static const uint32_t wireplumber_bg_color_hex = 0x201B14FF;
static const uint32_t clock_fg_color_hex = 0xC68A93FF;
static const uint32_t clock_bg_color_hex = 0x201B14FF;
static const uint32_t keymode_fg_color_hex = 0xC68A93FF;
static const uint32_t keymode_bg_color_hex = 0x201B14FF;
static const uint32_t keyboardlayout_fg_color_hex = 0xC68A93FF;
static const uint32_t keyboardlayout_bg_color_hex = 0x201B14FF;
static const uint32_t hide_clients_fg_color_hex = 0xC68A93FF;
static const uint32_t hide_clients_bg_color_hex = 0x201B14FF;
static const uint32_t battery_fg_color_hex = 0xC68A93FF;
static const uint32_t battery_bg_color_hex = 0x201B14FF;
static const uint32_t tray_fg_color_hex = 0xFFFFFFFF;
static const uint32_t tray_bg_color_hex = 0x201B14FF;
static const uint32_t overview_fg_color_hex = 0x111012FF;
static const uint32_t overview_bg_color_hex = 0x718b80FF;
static const uint32_t separator_fg_color_hex = 0xC68A93FF;
static const uint32_t separator_bg_color_hex = 0x201B14FF;
static const uint32_t middle_bg_color_hex = 0x201B14FF;
static const uint32_t middle_bg_sel_color_hex = 0x201B14FF;

static bool utf8_codepoint_is_valid(uint32_t codepoint) {
  if (codepoint > 0x10FFFF)
    return false;
  if (codepoint >= 0xD800 && codepoint <= 0xDFFF)
    return false;
  if ((codepoint & 0xFFFE) == 0xFFFE)
    return false;
  if (codepoint >= 0xFDD0 && codepoint <= 0xFDEF)
    return false;
  return true;
}

static uint32_t utf8_decode(uint32_t *state, uint32_t *codep, uint8_t byte) {
  if (*state == 0) {
    if (byte < 0x80) {
      *codep = byte;
      return 0;
    }

    uint32_t remaining;
    if (byte >= 0xC2 && byte <= 0xDF) {
      *codep = byte & 0x1F;
      remaining = 1;
    } else if (byte >= 0xE0 && byte <= 0xEF) {
      *codep = byte & 0x0F;
      remaining = 2;
    } else if (byte >= 0xF0 && byte <= 0xF4) {
      *codep = byte & 0x07;
      remaining = 3;
    } else {
      return 1;
    }
    *state = ((uint32_t)byte << 8) | remaining;
    return 1;
  }

  if ((byte & 0xC0) != 0x80) {
    *state = 0;
    return 1;
  }

  uint32_t first = *state >> 8;
  uint32_t remaining = *state & 0xFF;
  *codep = (*codep << 6) | (byte & 0x3F);
  remaining--;
  if (remaining == 0) {
    *state = 0;
    uint32_t minimum = first >= 0xF0 ? 0x10000 : first >= 0xE0 ? 0x800 : 0x80;
    if (*codep < minimum || !utf8_codepoint_is_valid(*codep))
      return 1;
    return 0;
  }
  *state = (first << 8) | remaining;
  return 1;
}

static void truncate_utf8_string(char *dest, const char *src, size_t dest_size,
                                 int max_chars) {
  if (!src || !dest || dest_size == 0)
    return;
  if (max_chars <= 0) {
    dest[0] = '\0';
    return;
  }
  uint32_t state = 0, codepoint = 0;
  int chars = 0;
  size_t i = 0, last_valid_len = 0;
  while (src[i] && i < dest_size - 4) {
    dest[i] = src[i];
    if (utf8_decode(&state, &codepoint, (uint8_t)src[i]) == 0) {
      chars++;
      last_valid_len = i + 1;
      if (chars == max_chars && src[i + 1] != '\0') {
        strcpy(dest + last_valid_len, "...");
        return;
      }
    }
    i++;
  }
  dest[last_valid_len] = '\0';
}

// ---------- Color helpers ----------
static void hex_to_pixman(uint32_t hex, pixman_color_t *c) {
  c->red = ((hex >> 24) & 0xff) * 0x101;
  c->green = ((hex >> 16) & 0xff) * 0x101;
  c->blue = ((hex >> 8) & 0xff) * 0x101;
  c->alpha = (hex & 0xff) * 0x101;
}

static void pixman_color_to_doubles(const pixman_color_t *c, double *r,
                                    double *g, double *b, double *a) {
  *r = c->red / 65535.0;
  *g = c->green / 65535.0;
  *b = c->blue / 65535.0;
  *a = c->alpha / 65535.0;
}

// The background layers: `base_bg` (plain color, 0xRRGGBBAA) under an
// optional gradient image (img_start .. img_end); bg / gradient_end are the
// composed result.
static uint32_t pixman_to_rgba(const pixman_color_t *c) {
  double r, g, b, a;
  pixman_color_to_doubles(c, &r, &g, &b, &a);
  return (uint32_t)(r * 255 + .5) << 24 | (uint32_t)(g * 255 + .5) << 16 |
         (uint32_t)(b * 255 + .5) << 8 | (uint32_t)(a * 255 + .5);
}

// Without a gradient, bg is the plain color (may be a built-in default).
static void bg_ensure_base(ModuleStyle *ms) {
  if (!ms->has_img)
    ms->base_bg = pixman_to_rgba(&ms->bg);
}

static void bg_recompose(ModuleStyle *ms) {
  ms->bg_gradient = ms->has_img;
  hex_to_pixman(ms->has_img ? style_over(ms->img_start, ms->base_bg)
                            : ms->base_bg,
                &ms->bg);
  hex_to_pixman(ms->has_img ? style_over(ms->img_end, ms->base_bg)
                            : ms->base_bg,
                &ms->gradient_end);
}

static void cairo_rounded_rect(cairo_t *cr, double x, double y, double w,
                               double h, double r) {
  if (r > h / 2)
    r = h / 2;
  if (r > w / 2)
    r = w / 2;
  if (r < 0)
    r = 0;
  cairo_new_path(cr);
  cairo_move_to(cr, x + r, y);
  cairo_arc(cr, x + w - r, y + r, r, -M_PI_2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI_2);
  cairo_arc(cr, x + r, y + h - r, r, M_PI_2, M_PI);
  cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI_2);
  cairo_close_path(cr);
}

// Draw a per-side border inside the box x,y,w,h (border-box: the box size does
// not change). bw = top,right,bottom,left widths; col = r,g,b,a per side.
// Sides meet on diagonals like CSS; rad is the outer corner radius.
static void border_ring_path(cairo_t *cr, double x, double y, double w,
                             double h, double rad, double ix, double iy,
                             double iw, double ih, double ir, bool inner) {
  cairo_rounded_rect(cr, x, y, w, h, rad);
  if (!inner)
    return;
  if (ir > iw / 2)
    ir = iw / 2;
  if (ir > ih / 2)
    ir = ih / 2;
  cairo_new_sub_path(cr);
  cairo_move_to(cr, ix + ir, iy);
  cairo_arc(cr, ix + iw - ir, iy + ir, ir, -M_PI_2, 0);
  cairo_arc(cr, ix + iw - ir, iy + ih - ir, ir, 0, M_PI_2);
  cairo_arc(cr, ix + ir, iy + ih - ir, ir, M_PI_2, M_PI);
  cairo_arc(cr, ix + ir, iy + ir, ir, M_PI, 3 * M_PI_2);
  cairo_close_path(cr);
}

static void draw_box_border(cairo_t *cr, double x, double y, double w,
                            double h, double rad, const double bw[4],
                            double col[4][4]) {
  double t = bw[0], r = bw[1], b = bw[2], l = bw[3];
  if (t <= 0 && r <= 0 && b <= 0 && l <= 0)
    return;
  double ix = x + l, iy = y + t, iw = w - l - r, ih = h - t - b;
  bool inner = iw > 0 && ih > 0;
  if (iw < 0)
    iw = 0;
  if (ih < 0)
    ih = 0;
  double mx = t;
  if (r > mx)
    mx = r;
  if (b > mx)
    mx = b;
  if (l > mx)
    mx = l;
  double ir = rad - mx;
  if (ir < 0)
    ir = 0;
  // All drawn sides share one color?
  int f = 0;
  while (f < 4 && bw[f] <= 0)
    f++;
  // One fill only when every side has the same width and color; otherwise
  // each side is clipped to its own trapezoid (keeps corners clean when only
  // some sides have a border).
  bool same = true;
  for (int i = 0; i < 4; i++)
    if (bw[i] != bw[f] ||
        memcmp(col[i], col[f], sizeof(double) * 4) != 0)
      same = false;
  cairo_save(cr);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  if (same) {
    border_ring_path(cr, x, y, w, h, rad, ix, iy, iw, ih, ir, inner);
    cairo_set_source_rgba(cr, col[f][0], col[f][1], col[f][2], col[f][3]);
    cairo_fill(cr);
  } else {
    // Each side is the ring clipped to its trapezoid (diagonal joins)
    const double px[4][8] = {
        {x, y, x + w, y, ix + iw, iy, ix, iy},                   // top
        {x + w, y, x + w, y + h, ix + iw, iy + ih, ix + iw, iy}, // right
        {x + w, y + h, x, y + h, ix, iy + ih, ix + iw, iy + ih}, // bottom
        {x, y + h, x, y, ix, iy, ix, iy + ih}};                  // left
    for (int i = 0; i < 4; i++) {
      if (bw[i] <= 0)
        continue;
      cairo_save(cr);
      cairo_new_path(cr);
      cairo_move_to(cr, px[i][0], px[i][1]);
      for (int k = 2; k < 8; k += 2)
        cairo_line_to(cr, px[i][k], px[i][k + 1]);
      cairo_close_path(cr);
      cairo_clip(cr);
      border_ring_path(cr, x, y, w, h, rad, ix, iy, iw, ih, ir, inner);
      cairo_set_source_rgba(cr, col[i][0], col[i][1], col[i][2], col[i][3]);
      cairo_fill(cr);
      cairo_restore(cr);
    }
  }
  cairo_restore(cr);
}

// Border of a module box from its resolved style; a side without a
// border-color uses the text color.
static void paint_module_border(cairo_t *cr, const ModuleStyle *st, double x,
                                double y, double w, double h, double rad) {
  double bw[4], col[4][4];
  bool any = false;
  for (int i = 0; i < 4; i++) {
    bw[i] = st->border_w[i];
    any |= bw[i] > 0;
    const pixman_color_t *pc =
        (st->border_c_set & (1u << i)) ? &st->border_c[i] : &st->fg;
    pixman_color_to_doubles(pc, &col[i][0], &col[i][1], &col[i][2],
                            &col[i][3]);
  }
  if (any)
    draw_box_border(cr, x, y, w, h, rad, bw, col);
}

// ---------- Module style ----------

static void apply_css_resolved(ModuleStyle *ms, Style s);
static uint64_t now_ms(void);

// Tag states: 0=active 1=occupied 2=urgent 3=empty 4=inactive
// Per-profile module styles and bar geometry. The StyleSheet itself is shared
// across all outputs, but the resolved ModuleStyle values depend on each
// profile's bar_height and custom module set.
typedef struct {
  ModuleStyle st_tags[5];
  ModuleStyle st_tags_hover_scratch;
  Style st_tag_hover_css;
  Style st_tag_state_hover_css[5]; // "#tags.<state>:hover", per st_tags index
  Style st_tag_state_css[5];       // "#tags.<state>", per st_tags index
  ModuleStyle st_layout, st_title, st_clock, st_clock_date, st_cpu, st_mem;
  ModuleStyle st_network, st_network_connected, st_network_wifi;
  ModuleStyle st_network_ethernet, st_network_disconnected;
  ModuleStyle st_hide_clients, st_battery;
  ModuleStyle st_brightness, st_wireplumber, st_wireplumber_muted;
  ModuleStyle st_wireplumber_disconnected;
  ModuleStyle st_keymode, st_keyboardlayout;
  ModuleStyle st_custom[MANGOBAR_MAX_CUSTOM];
  ModuleStyle st_overview, st_separator, st_tray, st_bar, st_bar_sel;
  ModuleStyle st_workspaces; // whole tag group (#workspaces)
  ModuleStyle st_box[3]; // #modules-left / -center / -right
  bool box_on[3], box_fg[3], box_fw[3], box_ta[3]; // has rules / inherits
  ModuleStyle st_tags_base;  // plain #tags rule: what match(#tags) refers to
  // match(#id) targets, by StyleSheet.match_ids index; NULL = unknown module
  ModuleStyle *match_tgt[MANGOBAR_MAX_MATCH_IDS];
  bool ws_group;             // #workspaces has rules: draw the group box
  int bar_top;
  uint32_t bar_h;
  uint32_t bar_left, bar_right;
  char brightness_dev[64];
  bool brightness_dev_init;
  MangoConfigProfile *profile;
} ProfileRuntime;

static StyleSheet g_style_sheet;
static cairo_t *bar_bg_cr; // cairo context for module backgrounds
static ProfileRuntime *g_rt; // profile runtime for the bar being drawn
static MangoConfigSet g_config_set;
static ProfileRuntime *g_runtimes; // one per profile, indexed by pointer diff

static const char *const box_ids[3] = {"modules-left", "modules-center",
                                       "modules-right"};

// ---------- match(#module) ----------
// Style of the module a match(#id) refers to; the one place that maps a CSS
// id to its ModuleStyle. #tags is its plain rule (not one tag state), and
// every battery#<name> shares #battery. NULL for an unknown module.
static ModuleStyle *match_target_style(ProfileRuntime *rt, const char *id) {
  static const struct {
    const char *id;
    size_t off;
  } tbl[] = {
      {"tags", offsetof(ProfileRuntime, st_tags_base)},
      {"workspaces", offsetof(ProfileRuntime, st_workspaces)},
      {"modules-left", offsetof(ProfileRuntime, st_box[0])},
      {"modules-center", offsetof(ProfileRuntime, st_box[1])},
      {"modules-right", offsetof(ProfileRuntime, st_box[2])},
      {"overview", offsetof(ProfileRuntime, st_overview)},
      {"layout", offsetof(ProfileRuntime, st_layout)},
      {"title", offsetof(ProfileRuntime, st_title)},
      {"clock", offsetof(ProfileRuntime, st_clock)},
      {"clock.date", offsetof(ProfileRuntime, st_clock_date)},
      {"cpu", offsetof(ProfileRuntime, st_cpu)},
      {"mem", offsetof(ProfileRuntime, st_mem)},
      {"brightness", offsetof(ProfileRuntime, st_brightness)},
      {"wireplumber", offsetof(ProfileRuntime, st_wireplumber)},
      {"keymode", offsetof(ProfileRuntime, st_keymode)},
      {"keyboardlayout", offsetof(ProfileRuntime, st_keyboardlayout)},
      {"network", offsetof(ProfileRuntime, st_network)},
      {"hideclients", offsetof(ProfileRuntime, st_hide_clients)},
      {"battery", offsetof(ProfileRuntime, st_battery)},
      {"tray", offsetof(ProfileRuntime, st_tray)},
      {"separator", offsetof(ProfileRuntime, st_separator)},
  };
  for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++)
    if (strcmp(id, tbl[i].id) == 0)
      return (ModuleStyle *)((char *)rt + tbl[i].off);
  if (strncmp(id, "battery#", 8) == 0)
    return &rt->st_battery;
  if (strncmp(id, "custom-", 7) == 0 && rt->profile)
    for (int i = 0; i < rt->profile->config.custom_count; i++)
      if (strcmp(id + 7, rt->profile->config.customs[i].name) == 0)
        return &rt->st_custom[i];
  return NULL;
}

// Copy the padding / font-weight a style matches from its targets.
// `deep` first resolves targets that match something themselves (init time,
// dependency order; loops were removed by the CSS parser). At draw time the
// targets are already resolved, so state / hover overlays pass deep = false.
static void match_resolve_static(const ProfileRuntime *rt, ModuleStyle *ms,
                                 bool deep, int depth) {
  const uint8_t ref[3] = {ms->pad_l_match, ms->pad_r_match,
                          ms->font_weight_match};
  for (int k = 0; k < 3; k++) {
    if (!ref[k])
      continue;
    ModuleStyle *t = rt->match_tgt[ref[k] - 1];
    if (!t || t == ms)
      continue;
    if (deep && t->match_static && depth < MANGOBAR_MAX_MATCH_IDS)
      match_resolve_static(rt, t, true, depth + 1);
    switch (k) {
    case 0:
      ms->pad_l = t->pad_l;
      break;
    case 1:
      ms->pad_r = t->pad_r;
      break;
    default:
      memcpy(ms->font_weight, t->font_weight, sizeof(ms->font_weight));
    }
  }
  for (int k = 0; k < MV_COUNT; k++) { // colors, background, borders, ...
    if (!ms->vmatch[k])
      continue;
    ModuleStyle *t = rt->match_tgt[ms->vmatch[k] - 1];
    if (!t || t == ms)
      continue;
    if (deep && t->match_static && depth < MANGOBAR_MAX_MATCH_IDS)
      match_resolve_static(rt, t, true, depth + 1);
    switch (k) {
    case MV_BG:
    case MV_BGCOLOR:
      // The color layer of the target as drawn (its base_bg is only kept up
      // to date when a rule sets a gradient)
      ms->base_bg = t->has_img ? t->base_bg : pixman_to_rgba(&t->bg);
      if (k == MV_BG) {
        ms->has_img = t->has_img;
        ms->img_start = t->img_start;
        ms->img_end = t->img_end;
        ms->gradient_dir = t->gradient_dir;
        ms->grad_in1 = t->grad_in1;
        ms->grad_in2 = t->grad_in2;
      }
      bg_recompose(ms);
      break;
    case MV_COLOR:
      ms->fg = t->fg;
      break;
    case MV_ALIGN: // an unset align is centered for tags / layout, else left
      ms->text_align = t->text_align ? t->text_align : t->center ? 2 : 1;
      break;
    case MV_RADIUS:
      ms->radius = t->radius;
      break;
    case MV_MLEFT:
      ms->margin_l = t->margin_l;
      break;
    case MV_MRIGHT:
      ms->margin_r = t->margin_r;
      break;
    case MV_MAXW:
      // The target's max-width; unset (0) counts as an explicit 0 (-1), so
      // the module takes no width, as `max-width: 0` does.
      ms->max_width = t->max_width > 0 ? t->max_width : -1;
      break;
    case MV_TRANS:
      ms->transition = t->transition;
      break;
    case MV_ANIM:
      ms->animation = t->animation;
      break;
    default:
      if (k >= MV_BC) {
        int i = k - MV_BC;
        ms->border_c[i] = t->border_c[i];
        if (t->border_c_set & (1u << i))
          ms->border_c_set |= (unsigned char)(1u << i);
        else
          ms->border_c_set &= (unsigned char)~(1u << i);
      } else {
        ms->border_w[k - MV_BW] = t->border_w[k - MV_BW];
      }
    }
  }
}

// Draw-time overlays (state / hover rules) can bring a match() in.
static inline void match_refresh(ModuleStyle *ms) {
  if (ms->match_static)
    match_resolve_static(g_rt, ms, false, 0);
}

// ---------- Format helpers ----------

#define LENGTH(x) (sizeof(x) / sizeof((x)[0]))

typedef struct {
  const char *key;
  const char *value;
} FmtArg;

static void format_expand(const char *fmt, const FmtArg *args, size_t nargs,
                          char *out, size_t outsz) {
  size_t o = 0;
  const char *p = fmt ? fmt : "";
  while (*p && o + 1 < outsz) {
    size_t i = 0;
    while (i < nargs && strncmp(p, args[i].key, strlen(args[i].key)) != 0)
      i++;
    if (i == nargs) {
      out[o++] = *p++;
      continue;
    }
    const char *v = args[i].value ? args[i].value : "";
    if (!*v)
      while (o > 0 && out[o - 1] == ' ')
        o--;
    size_t n = strlen(v);
    if (n > outsz - 1 - o)
      n = outsz - 1 - o;
    memcpy(out + o, v, n);
    o += n;
    p += strlen(args[i].key);
  }
  out[o] = '\0';
}

static void format_value_full(const char *fmt, const char *value,
                              const char *load, const char *icon, char *out,
                              size_t outsz) {
  if (!fmt || !*fmt) {
    snprintf(out, outsz, "%s", value ? value : "");
    return;
  }
  const FmtArg args[] = {{"{}", value},
                         {"{percent}", value},
                         {"{load}", load ? load : value},
                         {"{usage}", value},
                         {"{volume}", value},
                         {"{title}", value},
                         {"{layout}", value},
                         {"{ifname}", value},
                         {"{icon}", icon}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

static void format_value(const char *fmt, const char *value, const char *icon,
                         char *out, size_t outsz) {
  format_value_full(fmt, value, NULL, icon, out, outsz);
}

static void format_int(const char *fmt, int value, const char *icon, char *out,
                       size_t outsz) {
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%d", value);
  format_value(fmt, tmp, icon, out, outsz);
}

// Memory (kB from /proc/meminfo): total, avail, swap total, swap free.
static long g_mem_kb[4];
static bool g_net_bar_speed; // bar formats use {up}/{down} (redraw hash only)
static bool g_mem_ext; // bar format uses sizes (redraw hash only)

static bool mem_fmt_ext(const char *f) {
  return f && (strstr(f, "{t") || strstr(f, "{u") || strstr(f, "{a") ||
               strstr(f, "{s"));
}

static void format_mem(const char *fmt, int pct, char *out, size_t outsz) {
  if (!mem_fmt_ext(fmt)) {
    format_int(fmt, pct, "", out, outsz);
    return;
  }
  const char *u = g_cfg.mem_unit;
  int prec = strcmp(u, "B") && strcmp(u, "KiB") && strcmp(u, "MiB");
  double div = !strcmp(u, "B") ? 1.0 / 1024 : !strcmp(u, "KiB") ? 1.0
             : !strcmp(u, "MiB") ? 1024.0 : !strcmp(u, "TiB") ? 1073741824.0
             : 1048576.0; // GiB (default)
  long t = g_mem_kb[0], a = g_mem_kb[1], st = g_mem_kb[2], sf = g_mem_kb[3];
  double v[6] = {t / div, (t - a) / div, a / div,
                 st / div, (st - sf) / div, sf / div};
  char b[6][24], sp[8], p[16];
  for (int i = 0; i < 6; i++)
    snprintf(b[i], sizeof(b[i]), "%.*f", prec, v[i]);
  snprintf(sp, sizeof(sp), "%ld", st ? (st - sf) * 100 / st : 0L);
  snprintf(p, sizeof(p), "%d", pct);
  const FmtArg args[] = {{"{}", p},           {"{percent}", p},
                         {"{swapPercentage}", sp}, {"{total}", b[0]},
                         {"{swapTotal}", b[3]},    {"{used}", b[1]},
                         {"{swapUsed}", b[4]},     {"{avail}", b[2]},
                         {"{swapAvail}", b[5]}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Battery format: {percent}, {icon}, {status}, {ac} (plug icon), {power} (W)
static void format_battery(const char *fmt, int percent, const char *status,
                           const char *icon, const char *ac, double watts,
                           char *out, size_t outsz) {
  char pct[16], pw[16];
  snprintf(pct, sizeof(pct), "%d", percent);
  snprintf(pw, sizeof(pw), "%.1f", watts);
  const FmtArg args[] = {{"{}", pct},
                         {"{percent}", pct},
                         {"{icon}", icon},
                         {"{status}", status},
                         {"{ac}", ac},
                         {"{power}", pw}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Pick an icon from a level array based on percent (0..100)
static const char *level_icon(const char icons[][16], int count, int pct) {
  if (count <= 0)
    return "";
  int idx = pct * count / 101;
  if (idx >= count)
    idx = count - 1;
  if (idx < 0)
    idx = 0;
  return icons[idx];
}

// Icon for the battery state; empty icon-charging/icon-full fall back to the
// level icon from "icons".
static const char *battery_icon(const MangoBatteryCfg *bc, const char *status,
                                int pct) {
  if (strncmp(status, "Charging", 8) == 0 && bc->icon_charging[0])
    return bc->icon_charging;
  if (strncmp(status, "Fully", 5) == 0 && bc->icon_full[0])
    return bc->icon_full;
  return level_icon(bc->icons, bc->icon_count, pct);
}

// Detected class of the active sink (see wpa_refresh)
enum { WPA_KIND_OTHER = 0, WPA_KIND_HEADPHONE, WPA_KIND_SPEAKER };

// Pick the "format-icons" level icon for the active sink. `kind` is the
// detected device class (WPA_KIND_*); sets missing from the config fall back
// to "default".
static const char *wireplumber_level_icon(bool bt, int kind, int pct) {
  int k = WPI_DEFAULT;
  if (bt) {
    if (kind == WPA_KIND_HEADPHONE)
      k = WPI_BT_EARPHONE;
    else if (kind == WPA_KIND_SPEAKER)
      k = WPI_BT_SPEAKER;
  } else {
    if (kind == WPA_KIND_HEADPHONE)
      k = WPI_HEADPHONE;
    else if (kind == WPA_KIND_SPEAKER)
      k = WPI_SPEAKER;
  }
  const IconSet *set = &g_cfg.wireplumber_format_icons[k];
  if (set->count <= 0)
    set = &g_cfg.wireplumber_format_icons[WPI_DEFAULT];
  return level_icon(set->icons, set->count, pct);
}

// {icon} while disconnected: the "default" entry of "format-icons" as set in
// the config (lowest level), or nothing when the config does not set it (the
// built-in default icons are not used here).
static const char *wireplumber_disconnected_icon(void) {
  const IconSet *set = &g_cfg.wireplumber_format_icons[WPI_DEFAULT];
  return g_cfg.wireplumber_default_icons_set && set->count > 0 ? set->icons[0]
                                                               : "";
}

// Volume format: {volume}/{percent}/{icon} plus {bt} (bluetooth sink)
static void format_wireplumber(const char *fmt, int pct, const char *icon,
                          const char *bt, char *out, size_t outsz) {
  char p[16];
  snprintf(p, sizeof(p), "%d", pct);
  const FmtArg args[] = {{"{}", p},
                         {"{volume}", p},
                         {"{percent}", p},
                         {"{icon}", icon},
                         {"{bluetooth}", bt},
                         {"{bt}", bt}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Speed units: KB/s under 1MB/s, otherwise MB/s
static void format_speed(double kbps, char *out, size_t outsz) {
  if (kbps >= 1024.0)
    snprintf(out, outsz, "%.1fMB/s", kbps / 1024.0);
  else
    snprintf(out, outsz, "%.0fKB/s", kbps);
}

// Expand a network format. {ifname}/{} carry the interface name, {ipaddr}/{ip}
// the interface's IPv4 address, {ssid} the wireless SSID, {signal} the strength
// icon and {strength} the strength percent, {status} is
// "connected"/"disconnected", {type} is "wifi"/"ethernet" (empty otherwise),
// {icon} is the interface icon and {down}/{up} are the speed-mode values.
static void format_network(const char *fmt, const char *ifname,
                           const char *ipaddr, const char *ssid,
                           const char *signal, const char *strength,
                           const char *down, const char *up, const char *status,
                           const char *type, const char *icon, char *out,
                           size_t outsz) {
  bool conn = status[0] == 'c';
  if (!ifname[0])
    ifname = "none";
  if (!ipaddr[0])
    ipaddr = conn ? "n/a" : "none";
  if (!ssid[0])
    ssid = conn ? "n/a" : "none";
  if (!type[0])
    type = conn ? "unknown" : "none";
  const FmtArg args[] = {
      // Longer keys first: format_expand matches by prefix.
      {"{signal-percent}", strength}, {"{}", ifname},
      {"{ifname}", ifname},           {"{ssid}", ssid},
      {"{essid}", ssid},              {"{ipaddr}", ipaddr},
      {"{ip}", ipaddr},               {"{signal}", signal},
      {"{strength}", strength},       {"{percent}", ifname},
      {"{usage}", ifname},            {"{volume}", ifname},
      {"{load}", ifname},             {"{down}", down},
      {"{up}", up},                   {"{status}", status},
      {"{type}", type},               {"{icon}", icon},
  };
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Pick the module icon for the current link state. Unset icon-* options fall
// back to signal-icons: weakest when disconnected, strongest when wired, the
// current level (or strongest) for wifi.
static const char *network_icon(const char *wifi, const char *ethernet,
                                const char *disconnected, bool up, int kind,
                                const char *signal) {
  const char *icon = !up ? disconnected : kind == 2 ? wifi
                     : kind == 1 ? ethernet : "";
  if (icon[0] || (up && kind != 1 && kind != 2))
    return icon;
  int n = g_cfg.network_signal_icon_count;
  if (n <= 0)
    return "";
  if (!up)
    return g_cfg.network_signal_icons[0];
  if (kind == 2 && signal[0])
    return signal;
  return g_cfg.network_signal_icons[n - 1];
}

// Map a dBm reading to a phone-like strength: -90 dBm and below is 0%, -70 dBm
// and above is 100%, linear in between. This matches how phones show Wi-Fi
// bars, so a "good" -70 dBm link already reports full strength.
static int signal_percent(int dbm) {
  int p = (dbm + 90) * 100 / 20;
  if (p < 0)
    p = 0;
  if (p > 100)
    p = 100;
  return p;
}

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
  uint64_t anim_drawn_ms; // time of the last draw, paces animation frames
  uint64_t poll_hash;     // hash of polled values at the last interval redraw
  struct wl_list link;
} Bar;

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct zxdg_output_manager_v1 *output_manager;
static struct wl_list bar_list;
static struct fcft_font *font;
static struct fcft_font *g_draw_font; // scale-adjusted font for drawing
static uint32_t g_draw_scale = 1;
static char g_font_base[256]; // effective font string used for scaling
static bool running = true;

static struct wl_seat *seat;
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
  USE_TRAY = 1 << 7,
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
static char *g_cfg_text;  // config text last applied (style-only reloads)
static volatile sig_atomic_t g_reload_sig; // SIGUSR1 received
static void reload_read_events(void);
static void reload_tick(void);
static void reload_init(const char *css_file);

static const struct wl_pointer_listener pointer_listener;
static const struct wl_touch_listener touch_listener;

static MangobarTray *tray;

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

// ========== Wayland buffers ==========
static int allocate_shm_file(size_t size) {
  int fd = memfd_create("mangobar", MFD_CLOEXEC);
  if (fd < 0)
    return -1;
  if (ftruncate(fd, size) < 0) {
    close(fd);
    return -1;
  }
  return fd;
}

// Small cache of shm-backed buffers for the tooltip and menu surfaces, so
// hovering menu items does not create a memfd + mmap + pool per redraw.
// Slots idle for SHM_IDLE_MS are freed, so nothing stays resident.
#define SHM_SLOTS 8
#define SHM_IDLE_MS 5000
typedef struct {
  struct wl_buffer *buf;
  void *data;
  size_t size;
  uint32_t w, h, stride;
  bool busy;
  uint64_t last_use;
} ShmSlot;
static ShmSlot shm_slots[SHM_SLOTS];

static void shm_slot_free(ShmSlot *s) {
  if (s->buf)
    wl_buffer_destroy(s->buf); // legal even if still attached
  if (s->data)
    munmap(s->data, s->size);
  memset(s, 0, sizeof(*s));
}

static void shm_slot_release(void *data, struct wl_buffer *b) {
  for (int i = 0; i < SHM_SLOTS; i++)
    if (shm_slots[i].buf == b)
      shm_slots[i].busy = false;
}
static const struct wl_buffer_listener shm_slot_listener = {
    .release = shm_slot_release,
};

// Returns a zeroed, ready-to-draw buffer marked busy; NULL on failure.
static ShmSlot *shm_acquire(uint32_t w, uint32_t h, uint32_t stride) {
  ShmSlot *pick = NULL;
  for (int i = 0; i < SHM_SLOTS; i++) {
    ShmSlot *c = &shm_slots[i];
    if (c->buf && !c->busy && c->w == w && c->h == h && c->stride == stride) {
      pick = c; // exact reuse
      break;
    }
  }
  if (!pick) {
    ShmSlot *victim = NULL;
    for (int i = 0; i < SHM_SLOTS && !victim; i++)
      if (!shm_slots[i].buf)
        victim = &shm_slots[i];
    for (int i = 0; i < SHM_SLOTS && !victim; i++)
      if (!shm_slots[i].busy)
        victim = &shm_slots[i];
    if (!victim) { // everything in flight: evict least recently used
      victim = &shm_slots[0];
      for (int i = 1; i < SHM_SLOTS; i++)
        if (shm_slots[i].last_use < victim->last_use)
          victim = &shm_slots[i];
    }
    shm_slot_free(victim);
    size_t size = (size_t)stride * h;
    if (!size)
      return NULL;
    int fd = allocate_shm_file(size);
    if (fd < 0)
      return NULL;
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
      close(fd);
      return NULL;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, (int32_t)w, (int32_t)h, (int32_t)stride,
        WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    if (!buf) {
      munmap(data, size);
      return NULL;
    }
    wl_buffer_add_listener(buf, &shm_slot_listener, NULL);
    victim->buf = buf;
    victim->data = data;
    victim->size = size;
    victim->w = w;
    victim->h = h;
    victim->stride = stride;
    pick = victim;
  } else {
    memset(pick->data, 0, pick->size); // fresh buffers are zeroed too
  }
  pick->busy = true;
  pick->last_use = now_ms();
  return pick;
}

static void shm_cache_trim(uint64_t now) {
  for (int i = 0; i < SHM_SLOTS; i++)
    if (shm_slots[i].buf && now - shm_slots[i].last_use >= SHM_IDLE_MS)
      shm_slot_free(&shm_slots[i]);
}

// Create a fully transparent wl_buffer (for the grab layer)
static struct wl_buffer *create_transparent_buffer(uint32_t w, uint32_t h,
                                                   uint32_t *stride_out,
                                                   uint32_t *bufsize_out) {
  uint32_t stride = w * 4;
  uint32_t bufsize = stride * h;
  int fd = allocate_shm_file(bufsize);
  if (fd < 0)
    return NULL;
  uint8_t *data = mmap(NULL, bufsize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    close(fd);
    return NULL;
  }
  memset(data, 0, bufsize);
  munmap(data, bufsize);
  struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, bufsize);
  struct wl_buffer *buf = wl_shm_pool_create_buffer(
      pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
  wl_shm_pool_destroy(pool);
  close(fd);
  if (stride_out)
    *stride_out = stride;
  if (bufsize_out)
    *bufsize_out = bufsize;
  return buf;
}

// ========== Text drawing ==========
// Measure rendered text width and bounds (incl. glyph bearings) in px
static uint32_t text_metrics_font(const struct fcft_font *f, const char *text,
                                  int32_t *min_x, int32_t *max_x) {
  int32_t mn = INT32_MAX, mx = INT32_MIN;
  int32_t pen = 0;
  uint32_t state = 0, codepoint = 0, last_cp = 0;
  for (const char *p = text; *p; p++) {
    if (utf8_decode(&state, &codepoint, (uint8_t)*p))
      continue;
    const struct fcft_glyph *g =
        fcft_rasterize_char_utf32((struct fcft_font *)f, codepoint,
                                  FCFT_SUBPIXEL_NONE);
    if (!g)
      continue;
    long kern = 0;
    if (last_cp)
      fcft_kerning((struct fcft_font *)f, last_cp, codepoint, &kern, NULL);
    pen += (int32_t)kern;
    int32_t gx = pen + g->x;
    if (gx < mn)
      mn = gx;
    int32_t gx2 = gx + g->width;
    if (gx2 > mx)
      mx = gx2;
    pen += g->advance.x;
    last_cp = codepoint;
  }
  if (min_x)
    *min_x = mn == INT32_MAX ? 0 : mn;
  if (max_x)
    *max_x = mx == INT32_MIN ? 0 : mx;
  return mn == INT32_MAX ? 0 : (uint32_t)(mx - mn);
}

static struct fcft_font *font_cache[8];
static int font_cache_scale[8];

// Drop every scale-adjusted font (hot reload swaps the base font). Fonts
// aliasing `font` are left alone; the caller owns that one.
static void wfont_cache_reset(void);
static void font_cache_reset(void) {
  for (int i = 0; i < 8; i++) {
    if (font_cache[i] && font_cache[i] != font)
      fcft_destroy(font_cache[i]);
    font_cache[i] = NULL;
    font_cache_scale[i] = 0;
  }
  wfont_cache_reset();
}

// Create or fetch a font sized for `scale` (HiDPI rendering).
static struct fcft_font *font_for_scale(int scale) {
  struct fcft_font **cache = font_cache;
  int *cached_scale = font_cache_scale;
  if (scale < 1)
    scale = 1;
  if (scale > 7)
    scale = 7;
  if (cache[scale] && cached_scale[scale] == scale)
    return cache[scale];
  // Scale either ":size=" (points) or ":pixelsize=" (pixels)
  const char *key = ":pixelsize=";
  const char *sp = strstr(g_font_base, key);
  if (!sp) {
    key = ":size=";
    sp = strstr(g_font_base, key);
  }
  if (!sp) {
    cache[scale] = font;
    cached_scale[scale] = scale;
    return font;
  }
  char *rest;
  double logical = strtod(sp + strlen(key), &rest);
  char buf[256];
  snprintf(buf, sizeof(buf), "%.*s%s%g%s", (int)(sp - g_font_base), g_font_base,
           key, logical > 0 ? logical * scale : 0, rest);
  struct fcft_font *f = fcft_from_name(1, (const char *[]){buf}, NULL);
  cache[scale] = f ? f : font;
  cached_scale[scale] = scale;
  return cache[scale];
}

// ---------- Per-module font weight ----------
// A module's `font-weight` picks a variant of the bar font (same family and
// size, other weight). Variants are cached by weight + scale.
#define WFONT_MAX 16
static struct {
  char weight[24];
  int scale;
  struct fcft_font *f;
} wfont_cache[WFONT_MAX];

static void wfont_cache_reset(void) {
  for (int i = 0; i < WFONT_MAX; i++) {
    if (wfont_cache[i].f && wfont_cache[i].f != font)
      fcft_destroy(wfont_cache[i].f);
    memset(&wfont_cache[i], 0, sizeof(wfont_cache[i]));
  }
}

static bool weight_is_regular(const char *w) {
  return !w || !*w || !strcasecmp(w, "normal") || !strcasecmp(w, "regular") ||
         !strcmp(w, "400");
}

// Font for a module weight at `scale`, or NULL when the default bar font
// (global weight) should be used.
static struct fcft_font *font_for_weight(const char *weight, int scale) {
  if (!weight || !*weight)
    return NULL;
  const char *gw = g_style_sheet.font_weight;
  if (!strcasecmp(weight, gw) || (weight_is_regular(weight) &&
                                  weight_is_regular(gw)))
    return NULL;
  if (scale < 1)
    scale = 1;
  int free_slot = -1;
  for (int i = 0; i < WFONT_MAX; i++) {
    if (!wfont_cache[i].f) {
      if (free_slot < 0)
        free_slot = i;
      continue;
    }
    if (wfont_cache[i].scale == scale && !strcmp(wfont_cache[i].weight, weight))
      return wfont_cache[i].f == font ? NULL : wfont_cache[i].f;
  }
  if (free_slot < 0)
    return NULL;
  char name[256];
  style_font_with_weight(g_font_base, weight, name, sizeof(name));
  if (scale > 1) {
    const char *key = ":pixelsize=";
    const char *sp = strstr(name, key);
    if (!sp) {
      key = ":size=";
      sp = strstr(name, key);
    }
    if (sp) {
      char *rest;
      double logical = strtod(sp + strlen(key), &rest);
      char scaled[256];
      snprintf(scaled, sizeof(scaled), "%.*s%s%g%s", (int)(sp - name), name,
               key, logical > 0 ? logical * scale : 0, rest);
      snprintf(name, sizeof(name), "%s", scaled);
    }
  }
  struct fcft_font *f = fcft_from_name(1, (const char *[]){name}, NULL);
  snprintf(wfont_cache[free_slot].weight, sizeof(wfont_cache[free_slot].weight),
           "%s", weight);
  wfont_cache[free_slot].scale = scale;
  wfont_cache[free_slot].f = f ? f : font; // failed: fall back to the bar font
  return f;
}

// Text width using the module's own weight (`weight` may be NULL / "").
static uint32_t text_metrics_w(const char *weight, const char *text,
                               int32_t *min_x, int32_t *max_x) {
  struct fcft_font *f = font_for_weight(weight, 1);
  return text_metrics_font(f ? f : font, text, min_x, max_x);
}

// Slight extra glyph thickness for all text and icons, to approximate the
// heavier look of Pango/Cairo rendering (fcft draws a bit thinner). The glyph
// coverage is re-composited shifted by 1px right and 1px down at low opacity,
// i.e. a fractional stroke increase. 0 disables; 0xFFFF is a full 1px smear.
#ifndef MANGOBAR_GLYPH_THICKEN
#define MANGOBAR_GLYPH_THICKEN 0x7000
#endif

static uint32_t draw_text(const char *text, uint32_t x, uint32_t y,
                          pixman_image_t *fg, pixman_image_t *fg_mask,
                          pixman_image_t *bg, pixman_color_t *fg_color,
                          pixman_color_t *bg_color, uint32_t max_x,
                          uint32_t buf_h, const char *weight) {
  if (!text || !*text || x >= max_x)
    return x;
  uint32_t scale = g_draw_scale > 0 ? g_draw_scale : 1;
  struct fcft_font *df = g_draw_font ? g_draw_font : font;
  struct fcft_font *wf = font_for_weight(weight, (int)scale);
  if (wf)
    df = wf;
  uint32_t dx = x * scale;
  uint32_t dy = y * scale;
  uint32_t dmax = max_x * scale;
  uint32_t dbuf = buf_h * scale;
  // x is the glyph-box left; pen starts minus the first glyph's left bearing
  int32_t mn = 0;
  text_metrics_font(df, text, &mn, NULL);
  int32_t pen = (int32_t)dx - mn;
  uint32_t state = 0, codepoint = 0, last_cp = 0;
  for (const char *p = text; *p; p++) {
    if (utf8_decode(&state, &codepoint, (uint8_t)*p))
      continue;
    const struct fcft_glyph *g =
        fcft_rasterize_char_utf32(df, codepoint, FCFT_SUBPIXEL_NONE);
    if (!g)
      continue;
    long kern = 0;
    if (last_cp)
      fcft_kerning(df, last_cp, codepoint, &kern, NULL);
    pen += (int32_t)kern;
    int32_t gx = pen + g->x;
    int32_t gx2 = gx + g->width;
    if (gx >= (int32_t)dmax)
      break;
    last_cp = codepoint;

    if (fg && fg_color) {
      if (pixman_image_get_format(g->pix) == PIXMAN_a8r8g8b8) {
        pixman_image_composite32(PIXMAN_OP_OVER, g->pix, NULL, fg, 0, 0, 0, 0,
                                 gx, (int32_t)dy - g->y, g->width, g->height);
      } else {
        pixman_image_fill_boxes(
            PIXMAN_OP_OVER, fg, fg_color, 1,
            &(pixman_box32_t){.x1 = gx, .x2 = gx2, .y1 = 0, .y2 = (int32_t)dbuf});
      }
      pixman_image_t *mask = pixman_image_create_solid_fill(
          &(pixman_color_t){0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF});
      pixman_image_composite32(PIXMAN_OP_OVER, g->pix, mask, fg_mask, 0, 0, 0,
                               0, gx, (int32_t)dy - g->y, g->width, g->height);
      if (MANGOBAR_GLYPH_THICKEN &&
          pixman_image_get_format(g->pix) != PIXMAN_a8r8g8b8) {
        const uint16_t a = MANGOBAR_GLYPH_THICKEN;
        pixman_image_t *wm = pixman_image_create_solid_fill(
            &(pixman_color_t){a, a, a, a});
        pixman_image_composite32(PIXMAN_OP_OVER, g->pix, wm, fg_mask, 0, 0, 0,
                                 0, gx + 1, (int32_t)dy - g->y, g->width,
                                 g->height);
        pixman_image_composite32(PIXMAN_OP_OVER, g->pix, wm, fg_mask, 0, 0, 0,
                                 0, gx, (int32_t)dy - g->y + 1, g->width,
                                 g->height);
        pixman_image_unref(wm);
      }
      pixman_image_unref(mask);
    }
    if (bg && bg_color)
      pixman_image_fill_boxes(
          PIXMAN_OP_OVER, bg, bg_color, 1,
          &(pixman_box32_t){.x1 = gx, .x2 = gx2, .y1 = 0, .y2 = (int32_t)dbuf});
    pen += g->advance.x;
  }
  return (uint32_t)(pen - mn);
}

// ---------- Hotspots ----------
static void record_hotspot(Bar *bar, const char *module, const char *text,
                           int tag, uint32_t x1, uint32_t x2) {
  if (bar->hotspot_count >= MAX_HOTSPOTS)
    return;
  Hotspot *h = &bar->hotspots[bar->hotspot_count++];
  snprintf(h->module, sizeof(h->module), "%s", module ? module : "");
  snprintf(h->text, sizeof(h->text), "%s", text ? text : "");
  h->tag = tag;
  h->x1 = x1;
  h->x2 = x2;
}

static void record_tray_hotspot(Bar *bar, MangobarTrayItem *item, uint32_t x1,
                                uint32_t x2) {
  if (bar->tray_hotspot_count >= MAX_TRAY_HOTSPOTS)
    return;
  bar->tray_hotspots[bar->tray_hotspot_count++] =
      (TrayHotspot){item, x1, x2};
}

typedef struct {
  uint32_t x0;
  uint32_t x1;
  uint32_t x2;
  uint32_t end;
  uint32_t paint;
} EntryGeom;

static int module_radius(const ModuleStyle *st, uint32_t h) {
  int r = st->radius;
  if (st->radius < 0)
    r = (int)h / 2;
  if (r > (int)h / 2)
    r = (int)h / 2;
  return r;
}

// With a fixed `width` the border sits outside it: the box grows by the left
// and right border widths, and the text is inset by border + padding, so the
// space left for content is always width - padding - margins. Without
// `width` nothing changes (borders are painted over the padding).
static inline int module_border_l(const ModuleStyle *st) {
  return st->width > 0 ? st->border_w[3] : 0;
}
static inline int module_border_r(const ModuleStyle *st) {
  return st->width > 0 ? st->border_w[1] : 0;
}
static inline int module_inset_l(const ModuleStyle *st) {
  return st->pad_l + module_border_l(st);
}
static inline int module_inset_r(const ModuleStyle *st) {
  return st->pad_r + module_border_r(st);
}
// width / min-width / max-width only describe the content: `width` when set,
// else the text width raised to min-width. Padding, border and margins are
// added around it (outer_min is the bar-height floor of tag / layout buttons).
static inline int module_content_w(const ModuleStyle *st, uint32_t tw) {
  if (st->width < 0 || st->max_width < 0) // explicit 0: wins over everything
    return 0;
  if (st->width > 0)
    return st->width;
  return (int)tw < st->min_width ? st->min_width : (int)tw;
}
static inline uint32_t module_outer_w(const ModuleStyle *st, int cw) {
  int w = cw + module_inset_l(st) + module_inset_r(st) + st->margin_l +
          st->margin_r;
  return (uint32_t)(w < st->outer_min ? st->outer_min : w);
}

static EntryGeom layout_module(Bar *bar, const char *module, int tag,
                               const char *text, const ModuleStyle *st,
                               uint32_t x, uint32_t buf_h, uint32_t group_max) {
  EntryGeom g = {.x0 = x, .x1 = x, .x2 = x, .end = x, .paint = x};
  if (!text || (!*text && !st->keep_empty))
    return g;
  int32_t mn = 0, mx = 0;
  uint32_t tw = text_metrics_w(st->font_weight, text, &mn, &mx);
  uint32_t mw = module_outer_w(st, module_content_w(st, tw));
  int inner = (int)mw - st->margin_l - st->margin_r;
  uint32_t body = inner > 0 ? (uint32_t)inner : 0;
  g.x0 = x;
  g.x1 = x + st->margin_l;
  g.x2 = g.x1 + body;
  if (g.x2 > group_max)
    g.x2 = group_max;
  g.paint = g.x2 > g.x1 ? g.x2 : g.x1;
  g.end = x + mw;
  if (g.end > group_max)
    g.end = group_max;
  record_hotspot(bar, module, text, tag, g.x0, g.end);
  return g;
}

static void paint_module(Bar *bar, const char *module, int tag,
                         const char *text, ModuleStyle *st, const EntryGeom *g,
                         uint32_t y, pixman_image_t *fg,
                         pixman_image_t *fg_mask, pixman_image_t *bg,
                         uint32_t buf_h) {
  if (!text || (!*text && !st->keep_empty))
    return;
  int32_t mn = 0, mx = 0;
  uint32_t tw = text_metrics_w(st->font_weight, text, &mn, &mx);
  uint32_t x1 = g->x1;
  uint32_t x2 = g->x2;
  uint32_t max_x = g->x2;
  if (x2 > x1) {
    int rad = module_radius(st, buf_h);
    // Rounded background
    if (bar_bg_cr) {
      cairo_pattern_t *pat = NULL;
      if (st->bg_gradient) {
        double x1d = (double)x1, y1d = (double)g_rt->bar_top;
        double x2d = (double)x2, y2d = (double)(g_rt->bar_top + buf_h);
        if (st->gradient_dir == 1) { // to top: vertical, bottom -> top
          x2d = x1d;
          y1d = (double)(g_rt->bar_top + buf_h);
          y2d = (double)g_rt->bar_top;
        } else if (st->gradient_dir == 2) { // to left: horizontal, right -> left
          y2d = y1d;
          x1d = (double)x2;
          x2d = (double)x1;
        } else if (st->gradient_dir == 3) { // to right: horizontal, left -> right
          y2d = y1d;
        } else { // to bottom (default): vertical, top -> bottom
          x2d = x1d;
        }
        double r0, g0, b0, a0, r1, g1, b1, a1;
        pixman_color_to_doubles(&st->bg, &r0, &g0, &b0, &a0);
        pixman_color_to_doubles(&st->gradient_end, &r1, &g1, &b1, &a1);
        pat = cairo_pattern_create_linear(x1d, y1d, x2d, y2d);
        cairo_pattern_add_color_stop_rgba(pat, st->grad_in1, r0, g0, b0, a0);
        // Never before the first stop: float rounding would swap the colors
        cairo_pattern_add_color_stop_rgba(
            pat, fmax(st->grad_in1, 1.0 - st->grad_in2), r1, g1, b1, a1);
        cairo_set_source(bar_bg_cr, pat);
      } else {
        double r, g, b, a;
        pixman_color_to_doubles(&st->bg, &r, &g, &b, &a);
        cairo_set_source_rgba(bar_bg_cr, r, g, b, a);
      }
      cairo_rounded_rect(bar_bg_cr, x1, g_rt->bar_top, (double)(x2 - x1),
                                (double)buf_h, rad);
      cairo_fill(bar_bg_cr);
      if (pat)
        cairo_pattern_destroy(pat);
      paint_module_border(bar_bg_cr, st, x1, g_rt->bar_top, (double)(x2 - x1),
                          (double)buf_h, rad);
    } else {
      uint32_t s = g_draw_scale > 0 ? g_draw_scale : 1;
      pixman_image_fill_boxes(
          PIXMAN_OP_OVER, bg, &st->bg, 1,
          &(pixman_box32_t){.x1 = x1 * s, .x2 = x2 * s, .y1 = g_rt->bar_top * s,
                            .y2 = (g_rt->bar_top + buf_h) * s});
    }
    uint32_t il = (uint32_t)module_inset_l(st);
    uint32_t ir = (uint32_t)module_inset_r(st);
    uint32_t text_x = x1 + il;
    int align = st->text_align ? st->text_align : (st->center ? 2 : 1);
    if (align != 1) {
      uint32_t body_w = x2 - x1;
      uint32_t inner = body_w > il + ir ? body_w - il - ir : 0;
      if (tw < inner)
        text_x = x1 + il +
                 (align == 2 ? (inner - tw) / 2 : (inner - tw));
    }
    draw_text(text, text_x, y, fg, fg_mask, NULL, &st->fg, NULL, max_x, buf_h,
              st->font_weight);
  }
}

static int alt_index(const char *module) {
  for (int i = 0; i < g_cfg.alt_count; i++)
    if (strcmp(g_cfg.alts[i].module, module) == 0)
      return i;
  return -1;
}

// Format string with format-alt applied when toggled.
static const char *module_fmt(const char *module, const char *fallback,
                              const Bar *bar) {
  int ai = alt_index(module);
  return (ai >= 0 && bar->alt_on[ai]) ? g_cfg.alts[ai].fmt : fallback;
}

// Fill custom module text and CSS/action name; false when disabled
static bool custom_module_text(const Bar *bar, int ci, char *dst, size_t dstsz,
                               char *name, size_t namesz) {
  if (ci < 0 || ci >= g_cfg.custom_count || !g_cfg.customs[ci].enabled)
    return false;
  const MangoCustomModule *cm = &g_cfg.customs[ci];
  snprintf(name, namesz, "custom-%s", cm->name);
  format_value(module_fmt(name, cm->format, bar), cm->output, "", dst, dstsz);
  return true;
}

// Scale and draw a tray icon (nearest neighbor)
static void draw_tray_icon(pixman_image_t *dst, pixman_image_t *icon,
                           int dst_size, int dx, int dy) {
  if (!icon || dst_size <= 0)
    return;
  int scale = g_draw_scale > 0 ? (int)g_draw_scale : 1;
  int ds = dst_size * scale;
  int sw = pixman_image_get_width(icon);
  int sh = pixman_image_get_height(icon);
  if (sw <= 0 || sh <= 0)
    return;
  const uint32_t *src = (const uint32_t *)pixman_image_get_data(icon);
  pixman_image_t *scaled = pixman_image_create_bits(
      PIXMAN_a8r8g8b8, ds, ds, NULL, ds * 4);
  if (!scaled)
    return;
  uint32_t *dstbuf = (uint32_t *)pixman_image_get_data(scaled);
  if (ds >= sw && ds >= sh) {
    // Upscale: bilinear.
    for (int yy = 0; yy < ds; yy++) {
      double sy = ((double)yy + 0.5) * sh / ds - 0.5;
      if (sy < 0)
        sy = 0;
      int y0 = (int)sy;
      int y1 = y0 + 1 < sh ? y0 + 1 : y0;
      double fy = sy - y0;
      const uint32_t *row0 = src + (size_t)y0 * sw;
      const uint32_t *row1 = src + (size_t)y1 * sw;
      for (int xx = 0; xx < ds; xx++) {
        double sx = ((double)xx + 0.5) * sw / ds - 0.5;
        if (sx < 0)
          sx = 0;
        int x0 = (int)sx;
        int x1 = x0 + 1 < sw ? x0 + 1 : x0;
        double fx = sx - x0;
        uint32_t p00 = row0[x0], p01 = row0[x1];
        uint32_t p10 = row1[x0], p11 = row1[x1];
        uint32_t out[4];
        for (int c = 0; c < 4; c++) {
          int sh_ = (3 - c) * 8; // high byte first: A, R, G, B
          double t =
              ((p00 >> sh_) & 0xff) * (1 - fx) * (1 - fy) +
              ((p01 >> sh_) & 0xff) * fx * (1 - fy) +
              ((p10 >> sh_) & 0xff) * (1 - fx) * fy +
              ((p11 >> sh_) & 0xff) * fx * fy;
          out[c] = (uint32_t)(t + 0.5);
          if (out[c] > 255)
            out[c] = 255;
        }
        dstbuf[yy * ds + xx] =
            (out[0] << 24) | (out[1] << 16) | (out[2] << 8) | out[3];
      }
    }
  } else {
    // Downscale: exact area average, avoids aliasing on edges.
    for (int yy = 0; yy < ds; yy++) {
      double y0f = (double)yy * sh / ds;
      double y1f = (double)(yy + 1) * sh / ds;
      int y0 = (int)y0f;
      int y1 = (int)ceil(y1f);
      if (y1 > sh)
        y1 = sh;
      if (y1 <= y0)
        y1 = y0 + 1;
      for (int xx = 0; xx < ds; xx++) {
        double x0f = (double)xx * sw / ds;
        double x1f = (double)(xx + 1) * sw / ds;
        int x0 = (int)x0f;
        int x1 = (int)ceil(x1f);
        if (x1 > sw)
          x1 = sw;
        if (x1 <= x0)
          x1 = x0 + 1;
        double area = (x1f - x0f) * (y1f - y0f);
        double acc[4] = {0, 0, 0, 0};
        for (int sy = y0; sy < y1; sy++) {
          double wy = fmin((double)(sy + 1), y1f) - fmax((double)sy, y0f);
          if (wy <= 0)
            continue;
          const uint32_t *row = src + (size_t)sy * sw;
          for (int sx = x0; sx < x1; sx++) {
            double wx = fmin((double)(sx + 1), x1f) - fmax((double)sx, x0f);
            if (wx <= 0)
              continue;
            double w = wx * wy / area;
            uint32_t p = row[sx];
            acc[0] += ((p >> 24) & 0xff) * w;
            acc[1] += ((p >> 16) & 0xff) * w;
            acc[2] += ((p >> 8) & 0xff) * w;
            acc[3] += (p & 0xff) * w;
          }
        }
        uint32_t out[4];
        for (int c = 0; c < 4; c++) {
          out[c] = (uint32_t)(acc[c] + 0.5);
          if (out[c] > 255)
            out[c] = 255;
        }
        dstbuf[yy * ds + xx] =
            (out[0] << 24) | (out[1] << 16) | (out[2] << 8) | out[3];
      }
    }
  }
  pixman_image_composite32(PIXMAN_OP_OVER, scaled, NULL, dst, 0, 0, 0, 0,
                           dx * scale, dy * scale, ds, ds);
  pixman_image_unref(scaled);
}

typedef struct {
  const char *text;
  ModuleStyle *st;
  const char *module;
  int tag;
  bool is_tray;
  uint32_t width;
  uint8_t grp;     // spacers: 1/2 = tag group, 3/4 = container begin/end
  uint32_t grp_w;  // advance width of a group spacer
  uint32_t grp_bw; // begin spacer: total width of the tag buttons
  uint32_t grp_cw; // begin spacer: content width of the group
  bool cut;        // does not fit its container's width / max-width
  int tray_icon_size;
  // State names that apply to this entry (e.g. "disconnected"), so that
  // "#module.state:hover" rules can be overlaid while it is hovered.
  const char *hover_states[4];
} ModuleEntry;

typedef struct {
  ModuleEntry e;
  EntryGeom g;
} LaidEntry;

// Per-module max display width in pixels; 0 = unlimited.
static int module_max_length(const char *module) {
  for (int i = 0; i < g_cfg.max_len_count; i++)
    if (strcmp(g_cfg.max_lens[i].module, module) == 0)
      return g_cfg.max_lens[i].max_length;
  return 0;
}

// Truncate text so its rendered width (with "...") is at most max_px.
static void truncate_text_to_width(char *dest, const char *src,
                                   size_t dest_size, uint32_t max_px,
                                   const char *weight) {
  char tmp[256];
  int maxc = 256;
  while (maxc > 0) {
    truncate_utf8_string(tmp, src, sizeof(tmp), maxc);
    int32_t mn, mx;
    uint32_t tw = text_metrics_w(weight, tmp, &mn, &mx);
    if (tw <= max_px || maxc <= 1) {
      snprintf(dest, dest_size, "%s", tmp);
      return;
    }
    // Step down by 8, but never skip the one-character fallback.
    maxc = maxc > 8 ? maxc - 8 : 1;
  }
  dest[0] = '\0';
}

// localtime() re-stats /etc/localtime on every call; cache it per second.
static const struct tm *cached_tm(void) {
  static time_t last = (time_t)-1;
  static struct tm tmv;
  time_t now = wall_sec();
  if (now != last) {
    last = now;
    localtime_r(&now, &tmv);
  }
  return &tmv;
}

// Group spacers take space only; the begin spacer later spans the group.
static EntryGeom layout_group_entry(const ModuleEntry *e, uint32_t x) {
  return (EntryGeom){.x0 = x, .x1 = x, .x2 = x, .end = x + e->grp_w,
                     .paint = x};
}

static uint32_t module_entry_width(const ModuleEntry *e);

// Size the tag group around its buttons: group margin + padding on each side,
// plus whatever a fixed width / min-width asks for on top (split evenly into
// the two spacers). The begin spacer's `width` ends up as the group's total
// outer width.
static void group_fit(ModuleEntry *beg, ModuleEntry *end,
                      const ModuleStyle *gs) {
  uint32_t lead = (uint32_t)(gs->margin_l + module_inset_l(gs));
  uint32_t trail = (uint32_t)(gs->margin_r + module_inset_r(gs));
  uint32_t bw = beg->grp_bw, total = lead + bw + trail;
  uint32_t cw = gs->width > 0 ? (uint32_t)gs->width : bw;
  if ((int)cw < gs->min_width)
    cw = (uint32_t)gs->min_width;
  uint32_t extra = cw > bw ? cw - bw : 0;
  beg->grp_cw = bw + extra;
  beg->grp_w = lead + extra / 2;
  beg->width = total + extra; // part of the raster cache key
  end->grp_w = trail + extra - extra / 2;
}

// The tag buttons (inside the group spacers when #workspaces has rules).
// Returns the number of entries added to `ents`.
static int append_tag_entries(const Bar *bar, ModuleEntry *ents, int max) {
  int n = 0;
  bool grp = g_rt->ws_group && max - n >= 3;
  int first = n;
  if (grp)
    ents[n++] = (ModuleEntry){.text = "", .st = &g_rt->st_workspaces,
                              .module = "workspaces", .tag = -1, .grp = 1};
  int lim = grp ? max - 1 : max;
  for (int i = 0; i < bar->tag_count && n < lim; i++) {
    if (g_cfg.only_occupied && !(bar->ctags & (1 << i)) &&
        !(bar->atags & (1 << i)) && !(g_cfg.pinned_tags & (1 << i)))
      continue;
    ModuleStyle *st;
    int si; // index into st_tags / st_tag_state_hover_css
    if (bar->urg & (1 << i))
      si = 2;
    else if (bar->mtags & (1 << i))
      si = 0;
    else if (bar->ctags & (1 << i))
      si = 1;
    else
      si = 3;
    st = &g_rt->st_tags[si];
    if (bar->hover_tag == i) {
      g_rt->st_tags_hover_scratch = *st;
      // Order: state:hover > #tags:hover > state > #tags
      Style hs = g_rt->st_tag_hover_css;
      apply_css_resolved(&g_rt->st_tags_hover_scratch, hs);
      // "#tags.active:hover" etc. refine the plain "#tags:hover"
      apply_css_resolved(&g_rt->st_tags_hover_scratch,
                         g_rt->st_tag_state_hover_css[si]);
      match_refresh(&g_rt->st_tags_hover_scratch);
      st = &g_rt->st_tags_hover_scratch;
    }
    ents[n++] = (ModuleEntry){.text = g_cfg.tag_names[i], .st = st,
                              .module = "tags", .tag = i};
  }
  if (grp) {
    if (n == first + 1) {
      n = first; // no visible tags: no group box
    } else {
      uint32_t bw = 0;
      for (int k = first + 1; k < n; k++)
        bw += module_entry_width(&ents[k]);
      ents[first].grp_bw = bw;
      ents[n] = (ModuleEntry){.text = "", .st = &g_rt->st_workspaces,
                              .module = "workspaces", .tag = -1,
                              .grp = 2};
      group_fit(&ents[first], &ents[n], &g_rt->st_workspaces);
      n++;
    }
  }
  return n;
}

// Fill entries for one module id; returns the number of entries added.
static int append_module_entries(Bar *bar, int id, ModuleEntry *ents, int max,
                                 char (*texts)[256], char (*names)[96],
                                 int *text_n, int *name_n) {
  int n = 0;
  char *dst;
  const struct tm *tm = cached_tm();

  // Custom modules use ids M_CUSTOM + index, so they can't be matched by a
  // single switch case; handle them before the fixed-module switch.
  if (id >= M_CUSTOM && id < M_CUSTOM + MANGOBAR_MAX_CUSTOM) {
    int ci = id - M_CUSTOM;
    if (!custom_module_text(bar, ci, texts[(*text_n)], 256,
                            names[(*name_n)], 96))
      return 0;
    if (texts[(*text_n)][0] == '\0')
      return 0;
    ModuleEntry *me = &ents[n++];
    *me = (ModuleEntry){.text = texts[(*text_n)++],
                        .st = &g_rt->st_custom[ci],
                        .module = names[(*name_n)++],
                        .tag = -1};
    int ml = module_max_length(me->module);
    if (ml > 0)
      truncate_text_to_width((char *)me->text, me->text, 256, (uint32_t)ml,
                             me->st->font_weight);
    return n;
  }

  // Battery instances use ids M_BATTERY + index into g_cfg.batteries, so
  // "battery" and "battery#BAT0"/"battery#BAT1" can be shown separately.
  if (id >= M_BATTERY && id < M_BATTERY + MANGOBAR_MAX_BATTERIES) {
    int bi = id - M_BATTERY;
    if (bi >= g_cfg.battery_count)
      return 0;
    MangoBatteryCfg *bc = &g_cfg.batteries[bi];
    if (!bc->enabled)
      return 0;
    if (!bar->battery_present[bi]) { // keep the module visible but empty
      dst = texts[(*text_n)++];
      dst[0] = '\0';
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_battery,
                                .module = bc->name, .tag = -1};
      return n;
    }
    if (bc->hide_on_ac && bar->battery_on_ac[bi])
      return 0;
    const char *icon = battery_icon(bc, bar->battery_status[bi],
                                    bar->battery_pct[bi]);
    dst = texts[(*text_n)++];
    format_battery(module_fmt(bc->name, bc->fmt, bar), bar->battery_pct[bi],
                   bar->battery_status[bi], icon,
                   bar->battery_on_ac[bi]
                       ? (bc->icon_ac[0] ? bc->icon_ac : level_icon(bc->icons, bc->icon_count, bar->battery_pct[bi]))
                       : "",
                   bar->battery_watts[bi], dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_battery,
                              .module = bc->name, .tag = -1};
    return n;
  }

  switch (id) {
  case M_TAGS:
    if (bar->overview_mode) {
      if (max > 0)
        ents[n++] = (ModuleEntry){.text = g_cfg.overview_label,
                                  .st = &g_rt->st_overview, .module = "tags",
                                  .tag = -1};
    } else {
      n = append_tag_entries(bar, ents, max);
    }
    break;
  case M_LAYOUT:
    dst = texts[(*text_n)++];
    format_value(g_cfg.layout_format, bar->layout, "", dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_layout,
                              .module = "layout", .tag = -1};
    break;
  case M_TITLE:
    if (bar->title[0]) {
      dst = texts[(*text_n)++];
      format_value(g_cfg.title_format, bar->title, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_title,
                                .module = "title", .tag = -1};
    }
    break;
  case M_CPU:
    {
      char usagestr[16];
      char loadstr[32];
      snprintf(usagestr, sizeof(usagestr), "%d", bar->cpu_pct);
      snprintf(loadstr, sizeof(loadstr), "%.2f", bar->cpu_load);
      dst = texts[(*text_n)++];
      format_value_full(module_fmt("cpu", g_cfg.cpu_format, bar), usagestr,
                        loadstr, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_cpu,
                                .module = "cpu", .tag = -1};
    }
    break;
  case M_MEM:
    dst = texts[(*text_n)++];
    format_mem(module_fmt("mem", g_cfg.mem_format, bar), bar->mem_pct, dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_mem, .module = "mem",
                              .tag = -1};
    break;
  case M_BRIGHTNESS:
    {
      const char *bicon = level_icon(g_cfg.brightness_icons,
                                     g_cfg.brightness_icon_count,
                                     bar->brightness_pct);
      dst = texts[(*text_n)++];
      const char *bfmt = module_fmt("brightness", g_cfg.brightness_fmt, bar);
      dst[0] = '\0';
      if (bfmt[0])
        format_int(bfmt, bar->brightness_pct, bicon, dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_brightness,
                                .module = "brightness", .tag = -1};
    }
    break;
  case M_WIREPLUMBER:
    {
      int ai = alt_index("wireplumber");
      const char *fmt;
      const char *icon;
      if (!bar->wireplumber_available) {
        // WirePlumber not running / no default sink: dedicated format+icon.
        fmt = g_cfg.wireplumber_fmt_disconnected[0]
                  ? g_cfg.wireplumber_fmt_disconnected
                  : g_cfg.wireplumber_fmt;
        icon = wireplumber_disconnected_icon();
      } else if (ai >= 0 && bar->alt_on[ai]) {
        fmt = g_cfg.alts[ai].fmt;
        icon = wireplumber_level_icon(bar->wireplumber_bt,
                                      bar->wireplumber_kind,
                                      bar->wireplumber_pct);
      } else if (bar->wireplumber_muted) {
        fmt = g_cfg.wireplumber_fmt_muted[0] ? g_cfg.wireplumber_fmt_muted
                                             : g_cfg.wireplumber_fmt;
        icon = g_cfg.wireplumber_muted_icon;
      } else {
        fmt = g_cfg.wireplumber_fmt;
        icon = wireplumber_level_icon(bar->wireplumber_bt,
                                      bar->wireplumber_kind,
                                      bar->wireplumber_pct);
      }
      dst = texts[(*text_n)++];
      format_wireplumber(fmt, bar->wireplumber_pct, icon,
                    bar->wireplumber_bt ? g_cfg.wireplumber_bt_icon : "", dst, 256);
      // Nothing to show: keep the module visible with a blank (a truly empty
      // text would hide it).
      if (!dst[0])
        snprintf(dst, 256, " ");
      ents[n++] = (ModuleEntry){
          .text = dst,
          .st = !bar->wireplumber_available
                    ? &g_rt->st_wireplumber_disconnected
                    : bar->wireplumber_muted ? &g_rt->st_wireplumber_muted
                                             : &g_rt->st_wireplumber,
          .module = "wireplumber",
          .tag = -1,
          .hover_states = {!bar->wireplumber_available ? "disconnected"
                           : bar->wireplumber_muted    ? "muted"
                                                       : NULL}};
    }
    break;
  case M_CLOCK_TIME:
    dst = texts[(*text_n)++];
    strftime(dst, 256, module_fmt("clock", g_cfg.clock_time_format, bar),
             tm);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_clock, .module = "clock",
                              .tag = -1};
    break;
  case M_CLOCK_DATE:
    dst = texts[(*text_n)++];
    strftime(dst, 256, module_fmt("clock.date", g_cfg.clock_date_format, bar),
             tm);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_clock_date,
                              .module = "clock.date", .tag = -1,
                              .hover_states = {"date"}};
    break;
  case M_KEYMODE:
    dst = texts[(*text_n)++];
    format_value(module_fmt("keymode", g_cfg.keymode_format, bar), bar->keymode,
                 "", dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_keymode,
                              .module = "keymode", .tag = -1};
    break;
  case M_KBLAYOUT:
    dst = texts[(*text_n)++];
    format_keyboardlayout(
        module_fmt("keyboardlayout", g_cfg.keyboardlayout_format, bar),
        &bar->kb_layout, dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_keyboardlayout,
                              .module = "keyboardlayout", .tag = -1};
    break;
  case M_NETWORK:
    {
      int ai = alt_index("network");
      dst = texts[(*text_n)++];
      const char *status = bar->net_up ? "connected" : "disconnected";
      const char *type = !bar->net_up ? ""
                         : bar->net_kind == 2 ? "wifi"
                         : bar->net_kind == 1 ? "ethernet"
                                              : "";
      const char *signal = "";
      char strength[16] = "";
      if (bar->net_signal_valid) {
        int pct = signal_percent(bar->net_dbm);
        signal = level_icon(g_cfg.network_signal_icons,
                            g_cfg.network_signal_icon_count, pct);
        snprintf(strength, sizeof(strength), "%d", pct);
      }
      const char *icon =
          network_icon(g_cfg.network_icon_wifi, g_cfg.network_icon_ethernet,
                       g_cfg.network_icon_disconnected, bar->net_up,
                       bar->net_kind, signal);
      char down[32], up[32];
      format_speed(bar->net_rx_kbps, down, sizeof(down));
      format_speed(bar->net_tx_kbps, up, sizeof(up));
      if (ai >= 0 && bar->alt_on[ai]) {
        format_network(g_cfg.alts[ai].fmt, bar->net_ifname, bar->net_ipaddr,
                       bar->net_ssid, signal, strength, down, up, status, type,
                       icon, dst, 256);
      } else {
        const char *fmt = g_cfg.network_format;
        if (!bar->net_up) {
          if (g_cfg.network_format_disconnected[0])
            fmt = g_cfg.network_format_disconnected;
        } else if (bar->net_kind == 2) {
          if (g_cfg.network_format_wifi[0])
            fmt = g_cfg.network_format_wifi;
        } else if (bar->net_kind == 1) {
          if (g_cfg.network_format_ethernet[0])
            fmt = g_cfg.network_format_ethernet;
        }
        format_network(fmt, bar->net_ifname, bar->net_ipaddr, bar->net_ssid,
                       signal, strength, down, up, status, type, icon, dst, 256);
      }
      ModuleStyle *nst = &g_rt->st_network;
      if (!bar->net_up)
        nst = &g_rt->st_network_disconnected;
      else if (bar->net_kind == 2)
        nst = &g_rt->st_network_wifi;
      else if (bar->net_kind == 1)
        nst = &g_rt->st_network_ethernet;
      else
        nst = &g_rt->st_network_connected;
      ents[n++] = (ModuleEntry){.text = dst, .st = nst, .module = "network",
                                .tag = -1,
                                .hover_states = {status, type[0] ? type : NULL}};
    }
    break;
  case M_HIDE_CLIENTS:
    if (bar->hideclients > 0) {
      dst = texts[(*text_n)++];
      format_int(module_fmt("hideclients", g_cfg.hide_clients_format, bar),
                 bar->hideclients, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_hide_clients,
                                .module = "hideclients", .tag = -1};
    }
    break;
  case M_TRAY:
    {
      int tvis = 0;
      if (tray && tray_visible_items(tray, &tvis) && tvis > 0) {
        int tsize = g_cfg.tray_icon_size > 0
                        ? g_cfg.tray_icon_size
                        : (int)g_rt->bar_h - 2 * g_cfg.tray_pad;
        if (tsize < 8)
          tsize = 8;
        if (tsize > (int)g_rt->bar_h - 2 * g_cfg.tray_pad)
          tsize = (int)g_rt->bar_h - 2 * g_cfg.tray_pad;
        uint32_t tw = (uint32_t)(tvis * tsize + (tvis - 1) * g_cfg.tray_gap +
                                 g_rt->st_tray.pad_l + g_rt->st_tray.pad_r +
                                 g_rt->st_tray.margin_l + g_rt->st_tray.margin_r);
        ents[n++] = (ModuleEntry){.module = "tray",
                                  .st = &g_rt->st_tray,
                                  .tag = -1,
                                  .is_tray = true,
                                  .width = tw,
                                  .tray_icon_size = tsize};
      }
    }
    break;
  default:
    break;
  }
  // Apply per-module max width to the formatted text (tags keep their short
  // labels untouched).
  for (int i = 0; i < n; i++) {
    if (strcmp(ents[i].module, "tags") == 0)
      continue;
    int ml = module_max_length(ents[i].module);
    if (ml > 0)
      truncate_text_to_width((char *)ents[i].text, ents[i].text, 256,
                             (uint32_t)ml, ents[i].st->font_weight);
  }
  return n;
}

static void fit_text_width(const char *text, char *out, size_t outsz,
                           uint32_t avail, uint32_t extra, const char *weight);

// Threshold class for `value`, or NULL. `lowest` picks the lowest threshold
// >= value (battery), otherwise the highest threshold <= value.
static const char *threshold_state(const char *module, int value, bool lowest) {
  const MangoState *best = NULL;
  for (int i = 0; i < g_cfg.state_count; i++) {
    const MangoState *s = &g_cfg.states[i];
    if (strcmp(s->module, module) != 0 ||
        (lowest ? value > s->value : value < s->value))
      continue;
    if (!best || (lowest ? s->value < best->value : s->value > best->value))
      best = s;
  }
  return best ? best->name : NULL;
}

static void add_class(ModuleEntry *e, const char *name) {
  for (int i = 0; name && i < 4; i++)
    if (!e->hover_states[i]) {
      e->hover_states[i] = name;
      return;
    }
}

static int class_count(const ModuleEntry *e) {
  int n = 0;
  while (n < 4 && e->hover_states[n])
    n++;
  return n;
}

// Add the state classes of module `id` and apply their CSS rules
static void apply_states(const Bar *bar, int id, ModuleEntry *e) {
  static ModuleStyle styles[M_BATTERY + MANGOBAR_MAX_BATTERIES +
                            M_CUSTOM + MANGOBAR_MAX_CUSTOM];
  if (e->is_tray || !e->st || !e->module || strcmp(e->module, "tags") == 0 ||
      strcmp(e->module, "workspaces") == 0 || id < 0 || id >= (int)LENGTH(styles))
    return;
  // CSS name of the module
  const char *css = strcmp(e->module, "clock.date") == 0      ? "clock"
                    : strncmp(e->module, "battery#", 8) == 0 ? "battery"
                                                             : e->module;
  if (id >= M_BATTERY && id < M_BATTERY + MANGOBAR_MAX_BATTERIES) {
    int bi = id - M_BATTERY;
    const char *status = bar->battery_status[bi];
    const char *state =
        threshold_state(e->module, bar->battery_pct[bi], true);
    if (!state) // battery#<device> inherits the "battery" states
      state = threshold_state("battery", bar->battery_pct[bi], true);
    add_class(e, state);
    if (strncmp(status, "Charging", 8) == 0)
      add_class(e, "charging");
    else if (strncmp(status, "Fully", 5) == 0)
      add_class(e, "full");
    else if (strncmp(status, "Discharging", 11) == 0)
      add_class(e, "discharging");
    if (bar->battery_on_ac[bi])
      add_class(e, "plugged");
  } else if (id == M_CPU || id == M_MEM || id == M_BRIGHTNESS ||
             id == M_WIREPLUMBER) {
    add_class(e, threshold_state(css,
                                 id == M_CPU          ? bar->cpu_pct
                                 : id == M_MEM        ? bar->mem_pct
                                 : id == M_BRIGHTNESS ? bar->brightness_pct
                                                      : bar->wireplumber_pct,
                                 false));
  }
  styles[id] = *e->st;
  apply_css_resolved(&styles[id],
                     style_resolve_classes(&g_style_sheet, css, e->hover_states,
                                           class_count(e), false));
  match_refresh(&styles[id]);
  e->st = &styles[id];
}

static inline bool entry_is_tag_button(const ModuleEntry *e) {
  return e->tag >= 0 && e->module && strcmp(e->module, "tags") == 0;
}

static int g_box = -1; // container being built (0..2), -1 = none

// Give a child the container's color / font-weight / text-align, unless a rule
// of the module itself ("*" does not count) sets that property.
static void box_inherit(const Bar *bar, ModuleEntry *e, ModuleStyle *out) {
  int k = g_box;
  if (e->grp || e->is_tray || !e->st || !e->module ||
      !(g_rt->box_fg[k] || g_rt->box_fw[k] || g_rt->box_ta[k]))
    return;
  const char *css = strncmp(e->module, "clock", 5) == 0       ? "clock"
                    : strncmp(e->module, "battery#", 8) == 0 ? "battery"
                                                             : e->module;
  bool btn = entry_is_tag_button(e);
  if (!btn && strcmp(css, "tags") == 0)
    css = "overview";
  bool hover = btn ? bar->hover_tag == e->tag
                   : strcmp(e->module, bar->hover_module) == 0;
  Style own = style_resolve_module_only(&g_style_sheet, css, NULL), s;
  int n = 0;
  while (n < 4 && e->hover_states[n])
    n++;
  s = style_resolve_classes(&g_style_sheet, css, e->hover_states, n, false);
  own = style_overlay(&own, &s);
  if (strcmp(e->module, "clock.date") == 0) {
    s = style_resolve_module_only(&g_style_sheet, "clock", "date");
    own = style_overlay(&own, &s);
  }
  if (btn) {
    static const char *const names[5] = {"active", "occupied", "urgent",
                                         "empty", "inactive"};
    int i = (bar->urg & (1 << e->tag))     ? 2
            : (bar->mtags & (1 << e->tag)) ? 0
            : (bar->ctags & (1 << e->tag)) ? 1
                                           : 3;
    const char *cls = names[i];
    s = style_resolve_classes(&g_style_sheet, css, &cls, 1, false);
    own = style_overlay(&own, &s);
    if (hover) {
      s = style_resolve_classes(&g_style_sheet, css, &cls, 1, true);
      own = style_overlay(&own, &s);
    }
  }
  if (hover) {
    s = style_resolve_state_only(&g_style_sheet, css, "hover");
    own = style_overlay(&own, &s);
    s = style_resolve_classes(&g_style_sheet, css, e->hover_states, n, true);
    own = style_overlay(&own, &s);
  }
  const ModuleStyle *box = &g_rt->st_box[k];
  *out = *e->st;
  if (g_rt->box_fg[k] && !own.color_set && !own.vmatch[MV_COLOR])
    out->fg = box->fg;
  if (g_rt->box_fw[k] && !own.font_weight_set && !own.font_weight_match)
    memcpy(out->font_weight, box->font_weight, sizeof(out->font_weight));
  if (g_rt->box_ta[k] && !own.text_align_set && !own.vmatch[MV_ALIGN])
    out->text_align = box->text_align;
  e->st = out;
}

static int build_module_entries(Bar *bar, const int *order, int count,
                                ModuleEntry *ents, int max,
                                char (*texts)[256], char (*names)[96],
                                int *text_n, int *name_n) {
  int n = 0;
  for (int i = 0; i < count && n < max; i++) {
    int first = n;
    n += append_module_entries(bar, order[i], ents + n, max - n, texts, names,
                               text_n, name_n);
    for (int j = first; j < n; j++)
      apply_states(bar, order[i], &ents[j]);
    // "#module:hover": overlay the hover rules on the hovered module (only
    // one module is hovered at a time, so one scratch style is enough).
    if (bar->hover_module[0]) {
      static ModuleStyle hover_st;
      for (int j = first; j < n; j++) {
        ModuleEntry *e = &ents[j];
        if (e->is_tray || !e->st || !e->module ||
            strcmp(e->module, bar->hover_module) != 0 ||
            strcmp(e->module, "tags") == 0)
          continue;
        // The date entry is "clock.date" but styled by #clock / #clock.date.
        const char *hmod =
            strcmp(e->module, "clock.date") == 0      ? "clock"
            : strncmp(e->module, "battery#", 8) == 0 ? "battery"
                                                     : e->module;
        Style hs = style_resolve_state_only(&g_style_sheet, hmod, "hover");
        hover_st = *e->st;
        // Order: state:hover > #module:hover > state > #module
        apply_css_resolved(&hover_st, hs);
        // "#module.state:hover" (e.g. #network.disconnected:hover) refines it
        apply_css_resolved(&hover_st, style_resolve_classes(
                                          &g_style_sheet, hmod, e->hover_states,
                                          class_count(e), true));
        match_refresh(&hover_st);
        e->st = &hover_st;
      }
    }
    if (g_box >= 0) {
      static ModuleStyle inh[3][MAX_MODULE_ENTRIES];
      for (int j = first; j < n; j++)
        box_inherit(bar, &ents[j], &inh[g_box][j]);
    }
    // CSS max-width: ellipsize the text so the module box (text + padding +
    // margins) fits. Uses a spare text slot, so shared strings stay intact.
    for (int j = first; j < n; j++) {
      ModuleEntry *e = &ents[j];
      if (e->is_tray || !e->st || !e->text || !*e->text ||
          *text_n >= MAX_MODULE_ENTRIES)
        continue;
      // A fixed width wins over max-width and keeps text clear of borders.
      if (e->st->width < 0 || e->st->max_width < 0) {
        e->text = ""; // width / max-width: 0 -> the module takes no width
        continue;
      }
      int limit = e->st->width > 0 ? e->st->width : e->st->max_width;
      if (limit <= 0)
        continue;
      char *dst = texts[(*text_n)++];
      fit_text_width(e->text, dst, 256, (uint32_t)limit, 0,
                     e->st->font_weight);
      e->text = dst;
    }
  }
  return n;
}

// Truncate text to available width (with "..."), for the window module.
// `extra` is the module's horizontal padding + margins: the text plus that
// amount must fit inside `avail` so the whole module box stays within bounds.
static void fit_text_width(const char *text, char *out, size_t outsz,
                           uint32_t avail, uint32_t extra, const char *weight) {
  char tmp[256];
  int maxc = 256;
  while (maxc > 0) {
    truncate_utf8_string(tmp, text, sizeof(tmp), maxc);
    int32_t mn, mx;
    uint32_t tw = text_metrics_w(weight, tmp, &mn, &mx);
    if (tw + extra <= avail || maxc <= 1) {
      snprintf(out, outsz, "%s", tmp);
      return;
    }
    // Step down by 8, but never skip the one-character fallback: otherwise
    // the loop would exit at maxc == 0 and return an empty string, making
    // the window module disappear entirely when space is tight.
    maxc = maxc > 8 ? maxc - 8 : 1;
  }
  out[0] = '\0';
}

// (Re)size the tag group, then the container around the final module widths.
static void box_fit(ModuleEntry *ents, int n) {
  for (int i = 0; i < n; i++)
    ents[i].cut = false;
  for (int type = 1; type <= 3; type += 2)
    for (int i = 0; i < n; i++) {
      if (ents[i].grp != type)
        continue;
      int end = i + 1;
      while (end < n && ents[end].grp != type + 1)
        end++;
      if (end == n)
        continue;
      const ModuleStyle *gs = ents[i].st;
      // Container limit: modules that do not fit whole are cut, as are all
      // after them. The tag group is one unit. -1 = explicit 0.
      int limit = gs->width ? gs->width : gs->max_width;
      uint32_t bw = 0;
      bool full = false;
      for (int j = i + 1; j < end;) {
        int next = j + 1;
        if (ents[j].grp == 1) {
          while (next < end && ents[next - 1].grp != 2)
            next++;
        }
        uint32_t uw = 0;
        for (int k = j; k < next; k++)
          uw += module_entry_width(&ents[k]);
        if (type == 3 && limit && (full || (int)(bw + uw) > limit)) {
          full = true;
          for (int k = j; k < next; k++)
            ents[k].cut = true;
        } else {
          bw += uw;
        }
        j = next;
      }
      ents[i].grp_bw = bw;
      group_fit(&ents[i], &ents[end], gs);
      // explicit 0, or nothing left in a box of no fixed width: no box
      if (type == 3 && (limit < 0 || (!bw && gs->width <= 0)))
        ents[i].cut = ents[end].cut = true;
    }
}

// Remove the cut entries before layout.
static int box_drop_cut(ModuleEntry *ents, int n) {
  int m = 0;
  for (int i = 0; i < n; i++)
    if (!ents[i].cut)
      ents[m++] = ents[i];
  return m;
}

// build_module_entries() between the spacers of container `k`, if it has rules.
static int build_box(Bar *bar, int k, const int *order, int count,
                     ModuleEntry *ents, char (*texts)[256], char (*names)[96],
                     int *text_n, int *name_n) {
  if (!g_rt->box_on[k])
    return build_module_entries(bar, order, count, ents, MAX_MODULE_ENTRIES,
                                texts, names, text_n, name_n);
  g_box = k;
  int n = build_module_entries(bar, order, count, ents + 1,
                               MAX_MODULE_ENTRIES - 2, texts, names, text_n,
                               name_n);
  g_box = -1;
  uint32_t w = 0;
  for (int i = 1; i <= n; i++)
    w += module_entry_width(&ents[i]);
  if (!w) { // nothing visible: no box
    memmove(ents, ents + 1, sizeof(*ents) * (size_t)n);
    return n;
  }
  ents[0] = (ModuleEntry){.text = "", .st = &g_rt->st_box[k],
                          .module = box_ids[k], .tag = -1, .grp = 3};
  ents[n + 1] = ents[0];
  ents[n + 1].grp = 4;
  box_fit(ents, n + 2);
  return n + 2;
}

// width: match() is resolved after the entries are built, so the ellipsis
// pass of append_module_entries never saw it: fit the text to the matched width.
static void match_fit_text(ModuleEntry *ents, int n, char (*texts)[256],
                           int *text_n) {
  for (int i = 0; i < n; i++) {
    ModuleEntry *e = &ents[i];
    if (e->grp || e->is_tray || !e->st || !e->st->width_match ||
        e->st->width <= 0 || !e->text || !*e->text ||
        *text_n >= MAX_MODULE_ENTRIES)
      continue;
    char *dst = texts[(*text_n)++];
    fit_text_width(e->text, dst, 256, (uint32_t)e->st->width, 0,
                   e->st->font_weight);
    e->text = dst;
  }
}

static uint32_t module_entry_width(const ModuleEntry *e) {
  if (e->cut)
    return 0;
  if (e->grp)
    return e->grp_w;
  if (e->is_tray)
    return e->width;
  if (!e->text || (!*e->text && !e->st->keep_empty))
    return 0;
  int32_t mn, mx;
  uint32_t tw = text_metrics_w(e->st->font_weight, e->text, &mn, &mx);
  return module_outer_w(e->st, module_content_w(e->st, tw));
}

// Content width (what width / min-width match() copies): `width` if set, else
// the text width raised to min-width. No padding, border or margins.
static uint32_t module_entry_content(const ModuleEntry *e) {
  if (e->cut)
    return 0;
  if (e->grp)
    return e->grp_cw;
  if (e->is_tray)
    return e->width;
  if (!e->text || (!*e->text && !e->st->keep_empty))
    return 0;
  int32_t mn, mx;
  uint32_t tw = text_metrics_w(e->st->font_weight, e->text, &mn, &mx);
  return (uint32_t)module_content_w(e->st, tw);
}

// ---------- match(#module): widths ----------
// `width` / `min-width: match(#module)` take the outer width the target has in
// this layout pass. Once per pass (only when the style sheet has such a rule):
// every entry that depends on nothing is measured as it is, the dependent
// ones are filled in from those widths (a dependent target first gets its own
// width filled in, so chains work; loops were dropped by the CSS parser), then
// the layout runs on the final widths. The filled-in width is part of the
// entry's style, so it is part of the raster cache key too.
typedef struct {
  const Bar *bar;
  ModuleEntry *run[3]; // right, center, left entries
  int n[3];
  uint32_t val[MANGOBAR_MAX_MATCH_IDS][2]; // [target][0 width, 1 min-width]
  uint8_t state[MANGOBAR_MAX_MATCH_IDS][2]; // 0 = todo, 1 = in progress, 2 = done
  bool hid_done;                            // hidden tags measured
  uint32_t hid_group;                       // content width of hidden tags
} WidthMatch;

static void match_fill_entry(WidthMatch *wm, ModuleEntry *e);
static uint32_t match_width_of(WidthMatch *wm, int j, int kind);

// Fill in the dependent widths of a tag group: its buttons and itself, then
// size the group around its buttons again. run[i] is the begin spacer.
static void match_fill_group(WidthMatch *wm, ModuleEntry *run, int n, int i) {
  ModuleEntry *beg = &run[i], *end = NULL;
  int k = i + 1;
  for (; k < n; k++) {
    if (run[k].grp == 2) {
      end = &run[k];
      break;
    }
    match_fill_entry(wm, &run[k]);
  }
  if (!end)
    return;
  match_fill_entry(wm, beg);
  match_fill_entry(wm, end);
  uint32_t bw = 0;
  for (int t = i + 1; t < k; t++)
    bw += module_entry_width(&run[t]);
  beg->grp_bw = bw;
  group_fit(beg, end,
            beg->st->match_dim ? beg->st : &g_rt->st_workspaces);
}

// Same for a container; run[i] is its begin spacer.
static void match_fill_box(WidthMatch *wm, ModuleEntry *run, int n, int i) {
  for (int k = i + 1; k < n && run[k].grp != 4; k++) {
    if (run[k].grp == 1)
      match_fill_group(wm, run, n, k);
    else if (!run[k].grp)
      match_fill_entry(wm, &run[k]);
  }
  match_fill_entry(wm, &run[i]);
  box_fit(run + i, n - i);
}

// In overview mode the tags are replaced by the overview label. Measure them
// as if they were shown, so match(#workspaces) on #overview gives it the
// content width of the group it replaces (unfilled: their own width /
// min-width match()es are not followed here). #tags is never measured.
static void match_measure_hidden_tags(WidthMatch *wm) {
  static ModuleEntry hid[MAX_MODULE_ENTRIES];
  wm->hid_done = true;
  int n = append_tag_entries(wm->bar, hid, MAX_MODULE_ENTRIES);
  uint32_t sum = 0;
  for (int i = 0; i < n; i++) {
    if (hid[i].grp == 1)
      wm->hid_group = hid[i].grp_cw;
    else if (entry_is_tag_button(&hid[i]))
      sum += module_entry_content(&hid[i]);
  }
  if (!wm->hid_group)
    wm->hid_group = sum;
}

// Content width of match target `j` (0 = hidden / empty). kind 0 = a width
// match, 1 = a min-width match; only #tags and #battery tell them apart:
// #tags gives the width / min-width its rule sets (0 when unset, never the
// widest button), and #battery gives its central rule's value (0 when
// unset) instead of any instance. #battery#BAT0 targets that instance.
static uint32_t match_width_of(WidthMatch *wm, int j, int kind) {
  if (wm->state[j][kind])
    return wm->state[j][kind] == 2 ? wm->val[j][kind] : 0; // 1: loop
  wm->state[j][kind] = 1;
  const char *id = style_match_id(&g_style_sheet, j + 1);
  bool want_tags = strcmp(id, "tags") == 0;
  bool want_ws = strcmp(id, "workspaces") == 0;
  bool want_ov = strcmp(id, "overview") == 0;
  bool want_bat = strcmp(id, "battery") == 0;
  uint32_t w = 0, sum = 0;
  bool grouped = false, any_btn = false;
  if (want_bat) {
    const ModuleStyle *c = &g_rt->st_battery;
    int v = kind ? c->min_width : c->width;
    w = v > 0 ? (uint32_t)v : 0;
    goto done;
  }
  for (int r = 0; r < 3; r++) {
    for (int i = 0; i < wm->n[r]; i++) {
      ModuleEntry *e = &wm->run[r][i];
      if (e->grp == 1) { // the group box is one #workspaces entry
        if (want_ws) {
          match_fill_group(wm, wm->run[r], wm->n[r], i);
          grouped = true;
          if (e->grp_cw > w)
            w = e->grp_cw;
        }
        continue;
      }
      if (e->grp == 3 && strcmp(e->module, id) == 0) {
        match_fill_box(wm, wm->run[r], wm->n[r], i);
        w = e->grp_cw;
      }
      if (e->grp >= 2 || !e->module)
        continue;
      bool btn = entry_is_tag_button(e);
      bool hit = btn ? (want_tags || want_ws)
                 : strcmp(e->module, "tags") == 0 ? want_ov // the overview label
                                                  : strcmp(e->module, id) == 0;
      if (!hit)
        continue;
      match_fill_entry(wm, e);
      if (btn)
        any_btn = true;
      if (btn && want_tags && !want_ws) {
        int v = kind ? e->st->min_width : e->st->width;
        if (v > 0 && (uint32_t)v > w)
          w = (uint32_t)v;
        continue;
      }
      uint32_t ew = module_entry_content(e);
      if (btn && want_ws)
        sum += ew; // no group box: the row of buttons
      else if (ew > w)
        w = ew; // several instances: the widest
    }
  }
  if (want_ws && !grouped)
    w = sum;
  if (want_ws && !any_btn && !grouped && wm->bar->overview_mode) {
    if (!wm->hid_done)
      match_measure_hidden_tags(wm);
    w = wm->hid_group;
  }
done:
  wm->val[j][kind] = w;
  wm->state[j][kind] = 2;
  return w;
}

// Replace width / min-width of a dependent entry by the matched widths.
static void match_fill_entry(WidthMatch *wm, ModuleEntry *e) {
  ModuleStyle *st = e->st;
  if (e->is_tray || !st || !st->match_dim)
    return;
  if (st->min_width_match && g_rt->match_tgt[st->min_width_match - 1])
    st->min_width = (int)match_width_of(wm, st->min_width_match - 1, 1);
  if (st->width_match && g_rt->match_tgt[st->width_match - 1])
    st->width = (int)match_width_of(wm, st->width_match - 1, 0);
}

static void match_resolve_widths(const Bar *bar, ModuleEntry *right, int rn,
                                 ModuleEntry *center, int cn, ModuleEntry *left,
                                 int ln) {
  WidthMatch wm = {.bar = bar,
                   .run = {right, center, left},
                   .n = {rn, cn, ln}};
  for (int r = 0; r < 3; r++)
    for (int i = 0; i < wm.n[r]; i++) {
      ModuleEntry *e = &wm.run[r][i];
      if (e->grp == 1)
        match_fill_group(&wm, wm.run[r], wm.n[r], i);
      else if (e->grp == 3)
        match_fill_box(&wm, wm.run[r], wm.n[r], i);
      else if (!e->grp)
        match_fill_entry(&wm, e);
    }
}

static EntryGeom layout_tray_entry(Bar *bar, const ModuleEntry *e, uint32_t x,
                                   uint32_t max_x, uint32_t buf_h) {
  EntryGeom g = {.x0 = x, .x1 = x, .x2 = x, .end = x + e->width, .paint = x};
  int count = 0;
  MangobarTrayItem **items = tray_visible_items(tray, &count);
  uint32_t tray_x1 = x + g_rt->st_tray.margin_l;
  uint32_t tray_body_w =
      e->width - g_rt->st_tray.margin_l - g_rt->st_tray.margin_r;
  if (tray_x1 + tray_body_w > max_x)
    tray_body_w = max_x > tray_x1 ? max_x - tray_x1 : 0;
  g.x1 = tray_x1;
  g.x2 = tray_x1 + tray_body_w;
  g.paint = g.x2;
  int tpad = g_rt->st_tray.pad_l > 0 ? g_rt->st_tray.pad_l : g_cfg.tray_pad;
  int tsize = e->tray_icon_size;
  uint32_t cur = tray_x1;
  for (int i = 0; i < count; i++) {
    uint32_t x2 = cur + (uint32_t)tsize + (uint32_t)tpad +
                  (uint32_t)g_rt->st_tray.pad_r;
    record_tray_hotspot(bar, items[i], cur, x2);
    if (x2 > g.paint)
      g.paint = x2;
    cur += (uint32_t)(tsize + g_cfg.tray_gap);
  }
  (void)buf_h;
  return g;
}

static void paint_tray_entry(Bar *bar, const ModuleEntry *e, const EntryGeom *g,
                             uint32_t y, pixman_image_t *fg,
                             pixman_image_t *fg_mask, pixman_image_t *bg,
                             uint32_t buf_h) {
  int count = 0;
  MangobarTrayItem **items = tray_visible_items(tray, &count);
  uint32_t tray_x1 = g->x1;
  uint32_t tray_body_w = g->x2 > g->x1 ? g->x2 - g->x1 : 0;
  if (bar_bg_cr && tray_body_w > 0) {
    cairo_pattern_t *pat = NULL;
    if (g_rt->st_tray.bg_gradient) {
      double x1d = (double)tray_x1, y1d = (double)g_rt->bar_top;
      double x2d = (double)(tray_x1 + tray_body_w), y2d = (double)g_rt->bar_top;
      if (g_rt->st_tray.gradient_dir == 1) { // to top: vertical, bottom -> top
        x2d = x1d;
        y1d = (double)(g_rt->bar_top + buf_h);
        y2d = (double)g_rt->bar_top;
      } else if (g_rt->st_tray.gradient_dir == 2) { // to left: right -> left
        y2d = y1d;
        x1d = (double)(tray_x1 + tray_body_w);
        x2d = (double)tray_x1;
      } else if (g_rt->st_tray.gradient_dir == 3) { // to right: left -> right
        y2d = y1d;
      } else { // to bottom: vertical, top -> bottom
        x2d = x1d;
        y2d = (double)(g_rt->bar_top + buf_h);
      }
      double r0, g0, b0, a0, r1, g1, b1, a1;
      pixman_color_to_doubles(&g_rt->st_tray.bg, &r0, &g0, &b0, &a0);
      pixman_color_to_doubles(&g_rt->st_tray.gradient_end, &r1, &g1, &b1, &a1);
      pat = cairo_pattern_create_linear(x1d, y1d, x2d, y2d);
      cairo_pattern_add_color_stop_rgba(pat, g_rt->st_tray.grad_in1, r0, g0, b0, a0);
      // Never before the first stop: float rounding would swap the colors
      cairo_pattern_add_color_stop_rgba(
          pat, fmax(g_rt->st_tray.grad_in1, 1.0 - g_rt->st_tray.grad_in2), r1, g1, b1, a1);
      cairo_set_source(bar_bg_cr, pat);
    } else {
      double tr, tg, tb, ta;
      pixman_color_to_doubles(&g_rt->st_tray.bg, &tr, &tg, &tb, &ta);
      cairo_set_source_rgba(bar_bg_cr, tr, tg, tb, ta);
    }
    cairo_rounded_rect(bar_bg_cr, tray_x1, g_rt->bar_top, (double)tray_body_w,
                       (double)buf_h, module_radius(&g_rt->st_tray, buf_h));
    cairo_fill(bar_bg_cr);
    if (pat)
      cairo_pattern_destroy(pat);
    paint_module_border(bar_bg_cr, &g_rt->st_tray, tray_x1, g_rt->bar_top,
                        (double)tray_body_w, (double)buf_h,
                        module_radius(&g_rt->st_tray, buf_h));
  }
  uint32_t cur = tray_x1;
  int tpad = g_rt->st_tray.pad_l > 0 ? g_rt->st_tray.pad_l : g_cfg.tray_pad;
  int tsize = e->tray_icon_size;
  for (int i = 0; i < count; i++) {
    int dx = (int)cur + tpad;
    int dy = g_rt->bar_top + ((int)buf_h - tsize) / 2;
    draw_tray_icon(bg, tray_item_icon(items[i]), tsize, dx, dy);
    cur += (uint32_t)(tsize + g_cfg.tray_gap);
  }
}

static uint64_t hash_mix(uint64_t h, uint64_t v) {
  h ^= v;
  h *= 1099511628211ULL;
  return h;
}

static uint64_t style_sig(const ModuleStyle *st) {
  uint64_t h = 1469598103934665603ULL;
  h = hash_mix(h, ((uint64_t)st->fg.red << 48) | ((uint64_t)st->fg.green << 32) |
                      ((uint64_t)st->fg.blue << 16) | st->fg.alpha);
  h = hash_mix(h, ((uint64_t)st->bg.red << 48) | ((uint64_t)st->bg.green << 32) |
                      ((uint64_t)st->bg.blue << 16) | st->bg.alpha);
  h = hash_mix(h, ((uint64_t)st->gradient_end.red << 48) |
                      ((uint64_t)st->gradient_end.green << 32) |
                      ((uint64_t)st->gradient_end.blue << 16) |
                      st->gradient_end.alpha);
  h = hash_mix(h, (uint64_t)(st->bg_gradient ? 1u : 0u) |
                      ((uint64_t)(st->gradient_dir & 3) << 1) |
                      ((uint64_t)(st->center ? 1u : 0u) << 3));
  h = hash_mix(h, ((uint64_t)(st->grad_in1 * 10000) << 32) |
                      (uint64_t)(st->grad_in2 * 10000));
  h = hash_mix(h, ((uint64_t)(uint32_t)st->pad_l << 48) |
                      ((uint64_t)(uint32_t)st->pad_r << 32) |
                      ((uint64_t)(uint32_t)st->margin_l << 16) |
                      (uint64_t)(uint32_t)st->margin_r);
  h = hash_mix(h, ((uint64_t)(uint32_t)st->radius << 32) |
                      (uint64_t)(uint32_t)st->min_width);
  h = hash_mix(h, (uint64_t)(uint32_t)st->max_width |
                      ((uint64_t)(uint32_t)st->text_align << 32));
  h = hash_mix(h, (uint64_t)(uint32_t)st->width);
  for (int i = 0; i < 4; i++) {
    h = hash_mix(h, (uint64_t)(uint32_t)st->border_w[i] |
                        ((uint64_t)((st->border_c_set >> i) & 1) << 32));
    h = hash_mix(h, ((uint64_t)st->border_c[i].red << 48) |
                        ((uint64_t)st->border_c[i].green << 32) |
                        ((uint64_t)st->border_c[i].blue << 16) |
                        st->border_c[i].alpha);
  }
  for (const char *c = st->font_weight; *c; c++)
    h = hash_mix(h, (uint64_t)(unsigned char)*c);
  return h;
}

static void clear_box(pixman_image_t *img, int x0, int y0, int x1, int y1) {
  if (!img || x1 <= x0 || y1 <= y0)
    return;
  pixman_color_t transparent = {0, 0, 0, 0};
  pixman_image_fill_boxes(PIXMAN_OP_SRC, img, &transparent, 1,
                          &(pixman_box32_t){x0, y0, x1, y1});
}

static void blit_clipped(pixman_image_t *src, pixman_image_t *dst, int dx,
                         int dy, int cx0, int cy0, int cx1, int cy1) {
  if (!src || !dst)
    return;
  int w = pixman_image_get_width(src);
  int h = pixman_image_get_height(src);
  int x0 = dx > cx0 ? dx : cx0;
  int y0 = dy > cy0 ? dy : cy0;
  int x1 = dx + w < cx1 ? dx + w : cx1;
  int y1 = dy + h < cy1 ? dy + h : cy1;
  if (x1 <= x0 || y1 <= y0)
    return;
  pixman_image_composite32(PIXMAN_OP_OVER, src, NULL, dst, x0 - dx, y0 - dy, 0,
                           0, x0, y0, x1 - x0, y1 - y0);
}

static void entry_signature(const Bar *bar, const ModuleEntry *e, char *ident,
                            size_t idsz, char *key, size_t ksz) {
  if (e->tag >= 0)
    snprintf(ident, idsz, "%s#%d", e->module ? e->module : "", e->tag);
  else
    snprintf(ident, idsz, "%s", e->module ? e->module : "");
  int o = snprintf(key, ksz, "%s|%d|%016llx|%u", ident, bar->scale,
                   (unsigned long long)style_sig(e->st), e->width);
  if (o < 0)
    o = 0;
  if ((size_t)o >= ksz) {
    key[ksz - 1] = '\0';
    return;
  }
  if (e->is_tray) {
    int n = 0;
    MangobarTrayItem **items = tray_visible_items(tray, &n);
    uint64_t th = 1469598103934665603ULL;
    for (int i = 0; i < n; i++) {
      const char *id = tray_item_id(items[i]);
      for (const char *p = id ? id : ""; *p; p++)
        th = hash_mix(th, (unsigned char)*p);
      th = hash_mix(th, tray_item_icon_rev(items[i]));
      th = hash_mix(th, (uint64_t)(uintptr_t)items[i]);
    }
    if ((size_t)o < ksz - 16)
      snprintf(key + o, ksz - (size_t)o, "|t%016llx|s%d|n%d",
               (unsigned long long)th, e->tray_icon_size, n);
  } else if ((size_t)o < ksz - 1) {
    snprintf(key + o, ksz - (size_t)o, "|%s", e->text ? e->text : "");
  }
}

// Work layers (fg/mask/bg), shared by all bars of one size and only alive while
// drawing. They are calloc'd (untouched pages cost no RAM), and freed after
// SCRATCH_IDLE_MS without use.
#define SCRATCH_SLOTS 2
#define SCRATCH_IDLE_MS 3000
typedef struct {
  uint32_t w, h;
  uint64_t last_use;
  pixman_image_t *fg, *mask, *bg;
} Scratch;
static Scratch g_scratch[SCRATCH_SLOTS];

static void scratch_free(Scratch *s) {
  if (s->fg)
    pixman_image_unref(s->fg);
  if (s->mask)
    pixman_image_unref(s->mask);
  if (s->bg)
    pixman_image_unref(s->bg);
  *s = (Scratch){0};
}

static Scratch *scratch_get(uint32_t w, uint32_t h) {
  static int victim;
  Scratch *s = NULL;
  uint64_t now = now_ms();
  for (int i = 0; i < SCRATCH_SLOTS; i++) {
    if (g_scratch[i].w == w && g_scratch[i].h == h) {
      g_scratch[i].last_use = now;
      return &g_scratch[i];
    }
    if (!s && !g_scratch[i].w)
      s = &g_scratch[i];
  }
  if (!s) {
    s = &g_scratch[victim];
    victim = (victim + 1) % SCRATCH_SLOTS;
  }
  scratch_free(s);
  uint32_t mstride = (w + 3) & ~3u; // A8 rows only need 1 byte per pixel
  s->fg = pixman_image_create_bits(PIXMAN_a8r8g8b8, (int)w, (int)h, NULL,
                                   (int)(w * 4));
  s->mask = pixman_image_create_bits(PIXMAN_a8, (int)w, (int)h, NULL,
                                     (int)mstride);
  s->bg = pixman_image_create_bits(PIXMAN_a8r8g8b8, (int)w, (int)h, NULL,
                                   (int)(w * 4));
  if (!s->fg || !s->mask || !s->bg) {
    scratch_free(s);
    return NULL;
  }
  s->w = w;
  s->h = h;
  s->last_use = now;
  return s;
}

static pixman_image_t *render_entry_raster(Bar *bar, const LaidEntry *le,
                                           uint32_t y, uint32_t buf_h,
                                           int scale, int top) {
  int x0 = (int)(le->g.x0 * (uint32_t)scale);
  int x1 = (int)(le->g.paint * (uint32_t)scale);
  int y0 = top * scale;
  int h = (int)buf_h * scale;
  if (x1 <= x0 || h <= 0)
    return NULL;
  int w = x1 - x0;
  Scratch *sc = scratch_get(bar->width, bar->height);
  if (!sc)
    return NULL;
  pixman_box32_t box = {x0, y0, x1, y0 + h};
  clear_box(sc->bg, box.x1, box.y1, box.x2, box.y2);
  clear_box(sc->fg, box.x1, box.y1, box.x2, box.y2);
  clear_box(sc->mask, box.x1, box.y1, box.x2, box.y2);

  bar_bg_cr = NULL;
  uint32_t *bgdata = (uint32_t *)pixman_image_get_data(sc->bg);
  if (bgdata) {
    cairo_surface_t *cs = cairo_image_surface_create_for_data(
        (unsigned char *)bgdata, CAIRO_FORMAT_ARGB32, bar->width, bar->height,
        bar->width * 4);
    if (cairo_surface_status(cs) == CAIRO_STATUS_SUCCESS) {
      bar_bg_cr = cairo_create(cs);
      cairo_scale(bar_bg_cr, bar->scale, bar->scale);
      cairo_set_antialias(bar_bg_cr, CAIRO_ANTIALIAS_BEST);
    }
    cairo_surface_destroy(cs);
  }

  if (le->e.is_tray)
    paint_tray_entry(bar, &le->e, &le->g, y, sc->fg, sc->mask, sc->bg,
                     buf_h);
  else
    paint_module(bar, le->e.module, le->e.tag, le->e.text, le->e.st, &le->g, y,
                 sc->fg, sc->mask, sc->bg, buf_h);

  if (bar_bg_cr) {
    cairo_destroy(bar_bg_cr);
    bar_bg_cr = NULL;
  }

  pixman_image_t *raster =
      pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, w * 4);
  if (!raster)
    return NULL;
  clear_box(raster, 0, 0, w, h);
  pixman_image_composite32(PIXMAN_OP_OVER, sc->bg, NULL, raster, x0, y0, 0,
                           0, 0, 0, w, h);
  pixman_image_set_alpha_map(sc->fg, sc->mask, 0, 0);
  pixman_image_composite32(PIXMAN_OP_OVER, sc->fg, sc->mask, raster, x0,
                           y0, x0, y0, 0, 0, w, h);
  return raster;
}

static void bar_clear_slots(Bar *bar) {
  for (int i = 0; i < bar->slot_n; i++) {
    if (bar->slots[i].raster)
      pixman_image_unref(bar->slots[i].raster);
    bar->slots[i].raster = NULL;
  }
  bar->slot_n = 0;
}

// Swap each entry's style for its current transition/animation frame. Done
// before layout so padding, margin and min-width animate too.
static void animate_entries(Bar *bar, char group, ModuleEntry *ents, int n,
                            ModuleStyle *frames, uint64_t now) {
  for (int i = 0; i < n; i++) {
    if (ents[i].is_tray || !ents[i].st)
      continue;
    int dup = 0; // e.g. two "clock" entries in one group
    for (int k = 0; k < i; k++)
      if (ents[k].tag == ents[i].tag && ents[k].module && ents[i].module &&
          strcmp(ents[k].module, ents[i].module) == 0)
        dup++;
    char ident[112];
    snprintf(ident, sizeof(ident), "%c:%s#%d.%d", group,
             ents[i].module ? ents[i].module : "", ents[i].tag, dup);
    anim_apply(&bar->anim, &g_style_sheet, ident, ents[i].st, (int)g_rt->bar_h,
               now, &frames[i]);
    ents[i].st = &frames[i];
  }
}

static void bar_free_layers(Bar *bar) {
  if (bar->cache)
    pixman_image_unref(bar->cache);
  bar->cache = NULL;
  bar->cache_w = bar->cache_h = 0;
}

static void bar_free_buffers(Bar *bar) {
  for (int i = 0; i < MANGOBAR_BUF_POOL; i++) {
    if (bar->buf[i]) {
      wl_buffer_destroy(bar->buf[i]);
      bar->buf[i] = NULL;
    }
    if (bar->buf_data[i]) {
      munmap(bar->buf_data[i], bar->buf_size[i]);
      bar->buf_data[i] = NULL;
    }
    bar->buf_size[i] = 0;
    bar->buf_busy[i] = false;
  }
  bar->buf_next = 0;
}

static void bar_buffer_release(void *data, struct wl_buffer *wl_buffer) {
  (void)wl_buffer;
  BarBufTag *tag = data;
  if (tag && tag->bar && tag->idx >= 0 && tag->idx < MANGOBAR_BUF_POOL)
    tag->bar->buf_busy[tag->idx] = false;
}

static const struct wl_buffer_listener bar_buffer_listener = {
    .release = bar_buffer_release,
};

// Create buffer i of the pool; marks it fully stale. Buffers beyond the first
// are only created when the previous one is still held by the compositor.
static bool bar_buf_create(Bar *bar, int i) {
  int fd = allocate_shm_file(bar->bufsize);
  if (fd < 0)
    return false;
  void *data =
      mmap(NULL, bar->bufsize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    close(fd);
    return false;
  }
  struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, bar->bufsize);
  bar->buf[i] = wl_shm_pool_create_buffer(pool, 0, bar->width, bar->height,
                                          bar->stride, WL_SHM_FORMAT_ARGB8888);
  wl_shm_pool_destroy(pool);
  close(fd);
  if (!bar->buf[i]) {
    munmap(data, bar->bufsize);
    return false;
  }
  bar->buf_data[i] = data;
  bar->buf_size[i] = bar->bufsize;
  bar->buf_busy[i] = false;
  bar->buf_stale[i][0] = bar->buf_stale[i][1] = 0;
  bar->buf_stale[i][2] = (int)bar->width;
  bar->buf_stale[i][3] = (int)bar->height;
  bar->buf_tag[i].bar = bar;
  bar->buf_tag[i].idx = i;
  wl_buffer_add_listener(bar->buf[i], &bar_buffer_listener, &bar->buf_tag[i]);
  return true;
}

static void bar_buf_free_one(Bar *bar, int i) {
  if (bar->buf[i])
    wl_buffer_destroy(bar->buf[i]);
  if (bar->buf_data[i])
    munmap(bar->buf_data[i], bar->buf_size[i]);
  bar->buf[i] = NULL;
  bar->buf_data[i] = NULL;
  bar->buf_size[i] = 0;
  bar->buf_busy[i] = false;
}

static bool bar_ensure_layers(Bar *bar) {
  if (bar->cache && bar->cache_w == bar->width && bar->cache_h == bar->height)
    return true;
  bar_clear_slots(bar);
  bar_free_layers(bar);
  bar_free_buffers(bar);
  bar->dirty.n = 0;
  if (bar->width == 0 || bar->height == 0 || bar->bufsize == 0)
    return false;

  // calloc'd: already transparent, and untouched pages stay out of RSS.
  bar->cache = pixman_image_create_bits(PIXMAN_a8r8g8b8, bar->width,
                                        bar->height, NULL, bar->width * 4);
  if (!bar->cache)
    return false;
  bar->cache_w = bar->width;
  bar->cache_h = bar->height;

  if (!bar_buf_create(bar, 0)) {
    bar_free_buffers(bar);
    bar_free_layers(bar);
    return false;
  }
  bar->buf_next = 0;
  bar->paint_all = true;
  bar->mid_painted = false;
  bar->mid_key = 0;
  return true;
}

static bool bar_commit(Bar *bar, const DirtyList *dmg) {
  if (dmg->n == 0)
    return true;
  int idx = -1;
  for (int i = 0; i < MANGOBAR_BUF_POOL && idx < 0; i++)
    if (bar->buf[i] && !bar->buf_busy[i])
      idx = i; // prefer low indexes so the spare buffer can go idle
  for (int i = 0; i < MANGOBAR_BUF_POOL && idx < 0; i++)
    if (!bar->buf[i] && bar_buf_create(bar, i))
      idx = i;
  if (idx < 0)
    return false;
  bar->buf_used_ms[idx] = now_ms();
  {
    // Copy only the damaged box (plus whatever this buffer missed earlier).
    int bx0 = (int)bar->width, by0 = (int)bar->height, bx1 = 0, by1 = 0;
    for (int i = 0; i < dmg->n; i++) {
      if (dmg->x0[i] < bx0) bx0 = dmg->x0[i];
      if (dmg->y0[i] < by0) by0 = dmg->y0[i];
      if (dmg->x1[i] > bx1) bx1 = dmg->x1[i];
      if (dmg->y1[i] > by1) by1 = dmg->y1[i];
    }
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > (int)bar->width) bx1 = (int)bar->width;
    if (by1 > (int)bar->height) by1 = (int)bar->height;
    int *st = bar->buf_stale[idx];
    int cx0 = bx0, cy0 = by0, cx1 = bx1, cy1 = by1;
    if (st[2] > st[0] && st[3] > st[1]) {
      if (bx1 <= bx0 || by1 <= by0) {
        cx0 = st[0]; cy0 = st[1]; cx1 = st[2]; cy1 = st[3];
      } else {
        if (st[0] < cx0) cx0 = st[0];
        if (st[1] < cy0) cy0 = st[1];
        if (st[2] > cx1) cx1 = st[2];
        if (st[3] > cy1) cy1 = st[3];
      }
    }
    const uint8_t *src = (const uint8_t *)pixman_image_get_data(bar->cache);
    uint8_t *dst = bar->buf_data[idx];
    if (cx1 - cx0 >= (int)bar->width) { // full-width rows are contiguous
      if (cy1 > cy0)
        memcpy(dst + (size_t)cy0 * bar->stride, src + (size_t)cy0 * bar->stride,
               (size_t)(cy1 - cy0) * bar->stride);
    } else {
      for (int y = cy0; y < cy1; y++) {
        size_t o = (size_t)y * bar->stride + (size_t)cx0 * 4;
        memcpy(dst + o, src + o, (size_t)(cx1 - cx0) * 4);
      }
    }
    st[0] = st[1] = st[2] = st[3] = 0;
    for (int j = 0; j < MANGOBAR_BUF_POOL; j++) { // other buffers are now stale here
      if (j == idx || bx1 <= bx0 || by1 <= by0)
        continue;
      int *o = bar->buf_stale[j];
      if (o[2] <= o[0] || o[3] <= o[1]) {
        o[0] = bx0; o[1] = by0; o[2] = bx1; o[3] = by1;
      } else {
        if (bx0 < o[0]) o[0] = bx0;
        if (by0 < o[1]) o[1] = by0;
        if (bx1 > o[2]) o[2] = bx1;
        if (by1 > o[3]) o[3] = by1;
      }
    }
  }
  wl_surface_set_buffer_scale(bar->wl_surface, bar->scale);
  wl_surface_attach(bar->wl_surface, bar->buf[idx], 0, 0);
  for (int i = 0; i < dmg->n; i++) {
    wl_surface_damage_buffer(bar->wl_surface, dmg->x0[i], dmg->y0[i],
                             dmg->x1[i] - dmg->x0[i], dmg->y1[i] - dmg->y0[i]);
    IPC_LOG("[draw] %s damage %d,%d %dx%d\n", bar->name, dmg->x0[i],
            dmg->y0[i], dmg->x1[i] - dmg->x0[i], dmg->y1[i] - dmg->y0[i]);
  }
  wl_surface_commit(bar->wl_surface);
  bar->buf_busy[idx] = true;
  bar->buf_next = (idx + 1) % MANGOBAR_BUF_POOL;
  return true;
}

static void draw_bar(Bar *bar) {
  IPC_LOG("[draw] %s enter\n", bar->name);
  if (!bar->profile || !bar->rt)
    return; // pending output without a matched profile
  g_rt = bar->rt;
  g_cfg_ptr = &bar->profile->config;
  g_draw_scale = bar->scale > 0 ? (uint32_t)bar->scale : 1;
  g_draw_font = font_for_scale(bar->scale);
  int scale = (int)g_draw_scale;

  if (!bar_ensure_layers(bar))
    return;

  bar->hotspot_count = 0;
  bar->tray_hotspot_count = 0;

  uint32_t y = (uint32_t)g_rt->bar_top + (g_rt->bar_h + font->ascent - font->descent) / 2;
  uint32_t buf_h = g_rt->bar_h;
  int top = g_rt->bar_top;

  LaidEntry laid[BAR_MAX_SLOTS];
  char fit_left[MAX_MODULE_ENTRIES][256];
  char fit_center[MAX_MODULE_ENTRIES][256];
  int laid_n = 0;

  uint64_t now = now_ms();
  bar->anim_drawn_ms = now;
  anim_frame_begin(&bar->anim);
  ModuleStyle right_frames[MAX_MODULE_ENTRIES];
  ModuleStyle center_frames[MAX_MODULE_ENTRIES];
  ModuleStyle left_frames[MAX_MODULE_ENTRIES];

  // --- Build right modules (width known before left/center layout) ---
  ModuleEntry right_ents[MAX_MODULE_ENTRIES];
  char right_texts[MAX_MODULE_ENTRIES][256];
  char right_names[MAX_MODULE_ENTRIES][96];
  int rtext_n = 0, rname_n = 0;
  int right_n = build_box(bar, 2, g_cfg.right_order, g_cfg.right_count, right_ents,
                right_texts, right_names, &rtext_n, &rname_n);
  animate_entries(bar, 'r', right_ents, right_n, right_frames, now);

  // --- Center modules (built first: their width decides how much space the
  // left/right groups get) ---
  ModuleEntry center_ents[MAX_MODULE_ENTRIES];
  char center_texts[MAX_MODULE_ENTRIES][256];
  char center_names[MAX_MODULE_ENTRIES][96];
  int ctext_n = 0, cname_n = 0;
  int center_n =
      build_box(bar, 1, g_cfg.center_order, g_cfg.center_count, center_ents,
                center_texts, center_names, &ctext_n, &cname_n);
  animate_entries(bar, 'c', center_ents, center_n, center_frames, now);

  // --- Left modules (limited by center group or right group) ---
  ModuleEntry scratch[MAX_MODULE_ENTRIES];
  char scratch_texts[MAX_MODULE_ENTRIES][256];
  char scratch_names[MAX_MODULE_ENTRIES][96];
  int stext_n = 0, sname_n = 0;
  int left_n = build_box(bar, 0, g_cfg.left_order, g_cfg.left_count, scratch,
                scratch_texts, scratch_names, &stext_n, &sname_n);
  animate_entries(bar, 'l', scratch, left_n, left_frames, now);
  anim_frame_end(&bar->anim);

  // width / min-width: match(#module): needs every module built (any group)
  if (g_style_sheet.match_width) {
    match_resolve_widths(bar, right_ents, right_n, center_ents, center_n,
                         scratch, left_n);
    match_fit_text(right_ents, right_n, right_texts, &rtext_n);
    match_fit_text(center_ents, center_n, center_texts, &ctext_n);
    match_fit_text(scratch, left_n, scratch_texts, &stext_n);
    box_fit(right_ents, right_n);
    box_fit(center_ents, center_n);
    box_fit(scratch, left_n);
  }
  right_n = box_drop_cut(right_ents, right_n);
  center_n = box_drop_cut(center_ents, center_n);
  left_n = box_drop_cut(scratch, left_n);

  // Total right width (no separators between modules)
  uint32_t right_total_w = 0;
  for (int i = 0; i < right_n; i++) {
    right_total_w += module_entry_width(&right_ents[i]);
  }

  uint32_t logical_w = bar->width / (bar->scale > 0 ? (uint32_t)bar->scale : 1);
  uint32_t right_edge = logical_w > g_rt->bar_right ? logical_w - g_rt->bar_right : 0;
  // Right group right-aligned
  uint32_t right_group_left =
      right_edge > right_total_w ? right_edge - right_total_w : 0;

  uint32_t center_cw = 0;
  uint32_t center_title_w = 0;
  bool center_has_title = false;
  for (int i = 0; i < center_n; i++) {
    uint32_t ew = module_entry_width(&center_ents[i]);
    center_cw += ew;
    if (strcmp(center_ents[i].module, "title") == 0) {
      center_title_w = ew;
      center_has_title = true;
    }
  }
  // When center modules exist they are forced to the true screen center; the
  // left/right groups only get the remaining space on their own side. Without
  // center modules the old squeeze behavior is kept unchanged.
  uint32_t center_left = 0, center_right = 0, center_max = 0;
  uint32_t center_title_avail = 0;
  if (center_n > 0) {
    uint32_t usable = right_edge > g_rt->bar_left ? right_edge - g_rt->bar_left : 0;
    center_left = center_cw < usable ? g_rt->bar_left + (usable - center_cw) / 2
                                     : g_rt->bar_left;
    center_right = center_left + center_cw;
    center_max = center_right < right_edge ? center_right : right_edge;
    if (center_has_title) {
      uint32_t fixed_w = center_cw - center_title_w;
      uint32_t space = center_max > center_left &&
                               center_max - center_left > fixed_w
                           ? center_max - center_left - fixed_w
                           : 0;
      uint32_t title_min = center_title_w < 48 ? center_title_w : 48;
      center_title_avail = space > title_min ? space : title_min;
    }
  }

  // --- Left modules ---
  // Fixed left modules keep their natural width; the window is flexible but
  // gets a small floor so it is squeezed instead of vanishing entirely.
  uint32_t fixed_left_w = 0;
  uint32_t title_w = 0;
  bool has_title = false;
  for (int i = 0; i < left_n; i++) {
    if (strcmp(scratch[i].module, "title") == 0) {
      title_w = module_entry_width(&scratch[i]);
      has_title = true;
    } else {
      fixed_left_w += module_entry_width(&scratch[i]);
    }
  }
  // The window is the only flexible module and absorbs the squeeze, so fixed
  // modules (which may come before or after the window) keep their natural
  // width whenever possible.
  uint32_t left_max = center_n > 0 ? center_left : right_group_left;
  uint32_t title_avail = 0;
  if (has_title) {
    uint32_t space = 0;
    if (left_max > g_rt->bar_left && left_max - g_rt->bar_left > fixed_left_w)
      space = left_max - g_rt->bar_left - fixed_left_w;
    uint32_t title_min = title_w < 48 ? title_w : 48;
    title_avail = space > title_min ? space : title_min;
  }

  uint32_t x = g_rt->bar_left;
  for (int i = 0; i < left_n && x < left_max && laid_n < BAR_MAX_SLOTS; i++) {
    const char *text = scratch[i].text;
    if (strcmp(scratch[i].module, "title") == 0 && title_avail > 0 &&
        left_max > x) {
      uint32_t avail = left_max - x;
      if (avail > title_avail)
        avail = title_avail;
      uint32_t extra = scratch[i].st->pad_l + scratch[i].st->pad_r +
                       scratch[i].st->margin_l + scratch[i].st->margin_r;
      int tml = module_max_length("title");
      if (tml > 0 && avail > (uint32_t)tml + extra)
        avail = (uint32_t)tml + extra;
      fit_text_width(text, fit_left[i], sizeof(fit_left[i]), avail, extra,
                     scratch[i].st->font_weight);
      text = fit_left[i];
    }
    ModuleEntry me = scratch[i];
    me.text = text;
    EntryGeom g = me.grp  ? layout_group_entry(&me, x)
                  : me.is_tray
                      ? layout_tray_entry(bar, &me, x, left_max, buf_h)
                      : layout_module(bar, me.module, me.tag, me.text, me.st, x,
                                      buf_h, left_max);
    laid[laid_n].e = me;
    laid[laid_n].g = g;
    laid_n++;
    x = g.end;
  }
  uint32_t left_end = x;

  // Right group start: tray first, then right modules
  uint32_t right_start;
  if (center_n > 0) {
    // Right-aligned within the space to the right of the center group.
    right_start = center_right;
    uint32_t rg_left =
        right_edge > right_total_w ? right_edge - right_total_w : 0;
    if (rg_left > right_start)
      right_start = rg_left;
    if (right_start > right_edge)
      right_start = right_edge;
  } else {
    right_start = right_group_left;
    if (right_start < left_end)
      right_start = left_end;
    if (right_start > right_edge)
      right_start = right_edge;
  }

  // Middle background
  bool mid_valid = right_start > left_end;
  int mid_x0 = (int)(left_end * (uint32_t)scale);
  int mid_x1 = (int)(right_start * (uint32_t)scale);
  int mid_y0 = top * scale;
  int mid_y1 = (top + (int)buf_h) * scale;
  pixman_color_t *mid_color =
      bar->sel ? &g_rt->st_bar_sel.bg : &g_rt->st_bar.bg;
  uint64_t mid_key = hash_mix(
      hash_mix(hash_mix(((uint64_t)mid_color->red << 48) |
                            ((uint64_t)mid_color->green << 32) |
                            ((uint64_t)mid_color->blue << 16) |
                            mid_color->alpha,
                        ((uint64_t)(uint32_t)mid_x0 << 32) |
                            (uint32_t)mid_x1),
                ((uint64_t)(uint32_t)mid_y0 << 32) | (uint32_t)mid_y1),
      (uint64_t)scale);

  // --- Center modules (drawn at the true screen center) ---
  if (center_n > 0) {
    uint32_t cx = center_left;
    for (int i = 0; i < center_n && cx < center_max && laid_n < BAR_MAX_SLOTS;
         i++) {
      const char *text = center_ents[i].text;
      if (strcmp(center_ents[i].module, "title") == 0 &&
          center_title_avail > 0 && center_max > cx) {
        uint32_t ta = center_max - cx;
        if (ta > center_title_avail)
          ta = center_title_avail;
        uint32_t extra = center_ents[i].st->pad_l + center_ents[i].st->pad_r +
                         center_ents[i].st->margin_l +
                         center_ents[i].st->margin_r;
        int tml = module_max_length("title");
        if (tml > 0 && ta > (uint32_t)tml + extra)
          ta = (uint32_t)tml + extra;
        fit_text_width(text, fit_center[i], sizeof(fit_center[i]), ta, extra,
                       center_ents[i].st->font_weight);
        text = fit_center[i];
      }
      ModuleEntry me = center_ents[i];
      me.text = text;
      EntryGeom g = me.grp  ? layout_group_entry(&me, cx)
                    : me.is_tray
                        ? layout_tray_entry(bar, &me, cx, center_max, buf_h)
                        : layout_module(bar, me.module, me.tag, me.text, me.st,
                                        cx, buf_h, center_max);
      laid[laid_n].e = me;
      laid[laid_n].g = g;
      laid_n++;
      cx = g.end;
    }
  }

  // Draw right group
  uint32_t cur_x = right_start;
  for (int i = 0; i < right_n && laid_n < BAR_MAX_SLOTS; i++) {
    if (cur_x >= right_edge)
      break;
    ModuleEntry me = right_ents[i];
    EntryGeom g = me.grp  ? layout_group_entry(&me, cur_x)
                  : me.is_tray
                      ? layout_tray_entry(bar, &me, cur_x, right_edge, buf_h)
                      : layout_module(bar, me.module, me.tag, me.text, me.st,
                                      cur_x, buf_h, right_edge);
    laid[laid_n].e = me;
    laid[laid_n].g = g;
    laid_n++;
    cur_x = g.end;
  }

  DirtyList dmg = {0};
  if (bar->paint_all)
    dirty_add(&dmg, 0, 0, (int)bar->width, (int)bar->height);

  if (mid_valid != bar->mid_painted || mid_key != bar->mid_key ||
      (mid_valid && (mid_x0 != bar->mid_x0 || mid_x1 != bar->mid_x1))) {
    if (bar->mid_painted)
      dirty_add(&dmg, bar->mid_x0, mid_y0, bar->mid_x1, mid_y1);
    if (mid_valid)
      dirty_add(&dmg, mid_x0, mid_y0, mid_x1, mid_y1);
  }

  BarSlot next[BAR_MAX_SLOTS];
  memset(next, 0, sizeof(next));
  bool prev_used[BAR_MAX_SLOTS];
  memset(prev_used, 0, sizeof(prev_used));
  int next_n = 0;

  // Stretch each group's begin spacer over the whole group (backdrop).
  for (int i = 0; i < laid_n; i++) {
    int type = laid[i].e.grp;
    if (type != 1 && type != 3)
      continue;
    const ModuleStyle *gs = laid[i].e.st;
    EntryGeom *g = &laid[i].g;
    // The end spacer may have been clipped off: stop at the last entry laid.
    uint32_t r = g->end;
    for (int j = i + 1; j < laid_n && laid[j].e.grp != 3; j++) {
      r = laid[j].g.end;
      if (laid[j].e.grp == type + 1) {
        r -= (uint32_t)gs->margin_r;
        break;
      }
    }
    g->x1 = g->x0 + (uint32_t)gs->margin_l;
    g->x2 = r > g->x1 ? r : g->x1;
    g->paint = g->x2;
  }

  for (int i = 0; i < laid_n && next_n < BAR_MAX_SLOTS; i++) {
    LaidEntry *le = &laid[i];
    BarSlot *ns = &next[next_n];
    entry_signature(bar, &le->e, ns->ident, sizeof(ns->ident), ns->key,
                    sizeof(ns->key));
    ns->x0 = le->g.x0 * (uint32_t)scale;
    ns->x1 = le->g.paint * (uint32_t)scale;
    ns->y0 = (uint32_t)(top * scale);
    ns->y1 = (uint32_t)((top + (int)buf_h) * scale);
    bool painted = ns->x1 > ns->x0 && ns->y1 > ns->y0;

    BarSlot *ps = NULL;
    for (int k = 0; k < bar->slot_n; k++) {
      if (!prev_used[k] && strcmp(bar->slots[k].ident, ns->ident) == 0) {
        ps = &bar->slots[k];
        prev_used[k] = true;
        break;
      }
    }
    bool rect_same =
        ps && ps->x0 == ns->x0 && ps->x1 == ns->x1 && ps->y0 == ns->y0 &&
        ps->y1 == ns->y1;
    bool key_same = ps && strcmp(ps->key, ns->key) == 0;

    if (ps && key_same && !bar->paint_all) {
      ns->raster = ps->raster;
      ps->raster = NULL;
      if (!rect_same) {
        if (ps->x1 > ps->x0)
          dirty_add(&dmg, (int)ps->x0, (int)ps->y0, (int)ps->x1, (int)ps->y1);
        if (painted)
          dirty_add(&dmg, (int)ns->x0, (int)ns->y0, (int)ns->x1, (int)ns->y1);
      }
    } else {
      if (painted)
        ns->raster = render_entry_raster(bar, le, y, buf_h, scale, top);
      if (ps) {
        if (ps->x1 > ps->x0)
          dirty_add(&dmg, (int)ps->x0, (int)ps->y0, (int)ps->x1, (int)ps->y1);
        if (ps->raster)
          pixman_image_unref(ps->raster);
        ps->raster = NULL;
      }
      if (painted)
        dirty_add(&dmg, (int)ns->x0, (int)ns->y0, (int)ns->x1, (int)ns->y1);
    }
    next_n++;
  }
  for (int k = 0; k < bar->slot_n; k++) {
    if (prev_used[k])
      continue;
    if (bar->slots[k].x1 > bar->slots[k].x0)
      dirty_add(&dmg, (int)bar->slots[k].x0, (int)bar->slots[k].y0,
                (int)bar->slots[k].x1, (int)bar->slots[k].y1);
    if (bar->slots[k].raster)
      pixman_image_unref(bar->slots[k].raster);
  }
  memcpy(bar->slots, next, sizeof(BarSlot) * (size_t)next_n);
  bar->slot_n = next_n;
  bar->mid_painted = mid_valid;
  bar->mid_x0 = mid_x0;
  bar->mid_x1 = mid_x1;
  bar->mid_key = mid_key;
  bar->paint_all = false;

  for (int r = 0; r < dmg.n; r++) {
    clear_box(bar->cache, dmg.x0[r], dmg.y0[r], dmg.x1[r], dmg.y1[r]);
    if (mid_valid) {
      int x0 = mid_x0 > dmg.x0[r] ? mid_x0 : dmg.x0[r];
      int y0 = mid_y0 > dmg.y0[r] ? mid_y0 : dmg.y0[r];
      int x1 = mid_x1 < dmg.x1[r] ? mid_x1 : dmg.x1[r];
      int y1 = mid_y1 < dmg.y1[r] ? mid_y1 : dmg.y1[r];
      if (x1 > x0 && y1 > y0)
        pixman_image_fill_boxes(PIXMAN_OP_SRC, bar->cache, mid_color, 1,
                                &(pixman_box32_t){x0, y0, x1, y1});
    }
    for (int i = 0; i < next_n; i++)
      blit_clipped(next[i].raster, bar->cache, (int)next[i].x0,
                   (int)next[i].y0, dmg.x0[r], dmg.y0[r], dmg.x1[r], dmg.y1[r]);
  }

  if (getenv("MANGOBAR_DUMPPNG") && (bar->atags || bar->ctags) && dmg.n > 0) {
    cairo_surface_t *dumps = cairo_image_surface_create_for_data(
        (unsigned char *)pixman_image_get_data(bar->cache),
        CAIRO_FORMAT_ARGB32, bar->width, bar->height, bar->stride);
    cairo_surface_write_to_png(dumps, "/tmp/mangobar_bar.png");
    cairo_surface_destroy(dumps);
    fprintf(stderr, "DBG dumped atags=%x ctags=%x mtags=%x title='%s'\n",
            bar->atags, bar->ctags, bar->mtags, bar->title);
  }

  for (int r = 0; r < dmg.n; r++)
    dirty_add(&bar->dirty, dmg.x0[r], dmg.y0[r], dmg.x1[r], dmg.y1[r]);
  if (bar->dirty.n == 0) {
    IPC_LOG("[draw] %s unchanged\n", bar->name);
    return;
  }
  if (bar_commit(bar, &bar->dirty)) {
    bar->dirty.n = 0;
    bar->commit_pending = false;
    IPC_LOG("[draw] %s committed\n", bar->name);
  } else {
    bar->commit_pending = true;
    bar->redraw = true;
    IPC_LOG("[draw] %s deferred (buffers busy)\n", bar->name);
  }
}

static void layer_surface_configure(void *data,
                                    struct zwlr_layer_surface_v1 *surface,
                                    uint32_t serial, uint32_t w, uint32_t h) {
  Bar *bar = data;
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  if (bar->configured && w == bar->logical_w && h == bar->logical_h)
    return;
  bar->logical_w = w;
  bar->logical_h = h;
  bar->width = w * (uint32_t)bar->scale;
  bar->height = h * (uint32_t)bar->scale;
  bar->stride = bar->width * 4;
  bar->bufsize = bar->stride * bar->height;
  bar->configured = true;
  draw_bar(bar);
}

static void layer_surface_closed(void *data,
                                 struct zwlr_layer_surface_v1 *surface) {
  // The surface can be closed on TTY switches without the compositor
  // exiting, so only socket failures end the event loop.
  IPC_LOG("[wl] layer surface closed\n");
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_configure,
    .closed = layer_surface_closed,
};

static void wl_output_geometry(void *data, struct wl_output *output, int32_t x,
                               int32_t y, int32_t phys_w, int32_t phys_h,
                               int32_t subpixel, const char *make,
                               const char *model, int32_t transform) {
}

static void wl_output_mode(void *data, struct wl_output *output,
                           uint32_t flags, int32_t width, int32_t height,
                           int32_t refresh) {
}

static void wl_output_done(void *data, struct wl_output *output) {
}

static void wl_output_scale(void *data, struct wl_output *output,
                            int32_t factor) {
  Bar *bar = data;
  bar->wl_scale = factor > 0 ? factor : 1;
  int bscale = bar->profile ? bar->profile->config.buffer_scale : 1;
  if (bscale < 1)
    bscale = 1;
  int scale = bar->wl_scale * bscale;
  if (scale == bar->scale)
    return;
  bar->scale = scale;
  if (bar->configured) {
    bar->width = bar->logical_w * (uint32_t)scale;
    bar->height = bar->logical_h * (uint32_t)scale;
    bar->stride = bar->width * 4;
    bar->bufsize = bar->stride * bar->height;
    draw_bar(bar);
  }
}

static const struct wl_output_listener wl_output_listener = {
    .geometry = wl_output_geometry,
    .mode = wl_output_mode,
    .done = wl_output_done,
    .scale = wl_output_scale,
};

// Force a profile's custom modules to run on the next refresh.
static void profile_custom_force_refresh(MangoConfigProfile *profile);

// Destroy the layer surface for a bar, if any.
static void bar_destroy_surface(Bar *bar) {
  if (touch_state.surface == bar->wl_surface)
    touch_state_reset();
  bar_clear_slots(bar);
  bar_free_layers(bar);
  bar_free_buffers(bar);
  bar->dirty.n = 0;
  bar->commit_pending = false;
  memset(&bar->anim, 0, sizeof(bar->anim));
  if (bar->layer_surface) {
    zwlr_layer_surface_v1_destroy(bar->layer_surface);
    bar->layer_surface = NULL;
  }
  if (bar->wl_surface) {
    wl_surface_destroy(bar->wl_surface);
    bar->wl_surface = NULL;
  }
  bar->configured = false;
  bar->active = false;
}

// Create the layer surface for a bar after its profile has been matched.
static void bar_create_surface(Bar *bar) {
  const MangoConfig *cfg = &bar->profile->config;
  ProfileRuntime *rt = bar->rt;
  int bscale = cfg->buffer_scale > 0 ? cfg->buffer_scale : 1;
  // The compositor may have reported wl_output.scale before the xdg-output
  // name arrived; keep that factor instead of starting over from 1.
  bar->scale = bar->wl_scale * bscale;
  bar->tag_count = cfg->tag_count;
  bar->height = (rt->bar_h + rt->bar_top) * (uint32_t)bar->scale;
  bar->wl_surface = wl_compositor_create_surface(compositor);
  bar->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, bar->wl_surface, bar->wl_output, cfg->layer, "mangobar");
  zwlr_layer_surface_v1_add_listener(bar->layer_surface,
                                     &layer_surface_listener, bar);
  zwlr_layer_surface_v1_set_size(bar->layer_surface, 0,
                                 rt->bar_h + rt->bar_top);
  zwlr_layer_surface_v1_set_anchor(bar->layer_surface,
                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
  zwlr_layer_surface_v1_set_exclusive_zone(bar->layer_surface,
                                           rt->bar_h + rt->bar_top);
  wl_surface_commit(bar->wl_surface);
  bar->active = true;
}

static void output_name_handler(void *data, struct zxdg_output_v1 *xdg_output,
                                const char *name) {
  Bar *bar = data;
  free(bar->name);
  bar->name = strdup(name);

  // Match a profile now that the stable output name is known.
  MangoConfigProfile *profile = NULL;
  MangoConfigMatch m = mango_config_set_match(&g_config_set, name, &profile);
  if (m == MANGO_CONFIG_MATCH_ENABLED && profile) {
    if (bar->active && bar->profile == profile)
      return; // repeated/unchanged name event; keep the running bar
    if (bar->active)
      bar_destroy_surface(bar); // output changed to another profile
    bar->profile = profile;
    bar->rt = &g_runtimes[profile - g_config_set.profiles];
    bar_create_surface(bar);
    profile_custom_force_refresh(profile);
  } else if (bar->active) {
    // The output stopped matching any profile: remove its bar.
    bar_destroy_surface(bar);
    bar->profile = NULL;
    bar->rt = NULL;
  } else {
    // Unmatched output: keep the listener record but no surface.
    bar->profile = NULL;
    bar->rt = NULL;
  }
}

static void output_logical_position(void *data,
                                    struct zxdg_output_v1 *xdg_output,
                                    int32_t x, int32_t y) {
  Bar *bar = data;
  bar->out_x = x;
  bar->out_y = y;
}

static void output_logical_size(void *data, struct zxdg_output_v1 *xdg_output,
                                int32_t width, int32_t height) {
  Bar *bar = data;
  bar->out_w = width;
  bar->out_h = height;
}

static void output_done(void *data, struct zxdg_output_v1 *xdg_output) {
}

static void output_description(void *data, struct zxdg_output_v1 *xdg_output,
                               const char *description) {
}

static const struct zxdg_output_v1_listener output_listener = {
    .name = output_name_handler,
    .logical_position = output_logical_position,
    .logical_size = output_logical_size,
    .done = output_done,
    .description = output_description,
};

static void seat_capabilities(void *data, struct wl_seat *wl_seat,
                              uint32_t capabilities) {
  bool has_pointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
  bool has_touch = capabilities & WL_SEAT_CAPABILITY_TOUCH;
  if (has_pointer && !pointer) {
    pointer = wl_seat_get_pointer(wl_seat);
    wl_pointer_add_listener(pointer, &pointer_listener, NULL);
    cursor_shape_device_create();
  } else if (!has_pointer && pointer) {
    cursor_shape_device_destroy();
    wl_pointer_release(pointer);
    pointer = NULL;
  }
  if (has_touch && !touch) {
    touch = wl_seat_get_touch(wl_seat);
    wl_touch_add_listener(touch, &touch_listener, NULL);
  } else if (!has_touch && touch) {
    touch_state_reset();
    wl_touch_release(touch);
    touch = NULL;
  }
}

static void seat_name(void *data, struct wl_seat *wl_seat, const char *name) {
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface,
                            uint32_t version) {
  if (strcmp(interface, wl_compositor_interface.name) == 0)
    compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
  else if (strcmp(interface, wl_shm_interface.name) == 0)
    shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0)
    layer_shell =
        wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1);
  else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0) {
    cursor_shape_manager =
        wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface,
                         1);
    if (pointer)
      cursor_shape_device_create();
  } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
    output_manager =
        wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 2);
    // wl_output may have been announced before the xdg-output manager.
    Bar *b;
    wl_list_for_each(b, &bar_list, link) {
      if (!b->xdg_output) {
        b->xdg_output =
            zxdg_output_manager_v1_get_xdg_output(output_manager, b->wl_output);
        zxdg_output_v1_add_listener(b->xdg_output, &output_listener, b);
      }
    }
  }
  else if (strcmp(interface, wl_seat_interface.name) == 0) {
    seat = wl_registry_bind(registry, name, &wl_seat_interface, 7);
    wl_seat_add_listener(seat, &seat_listener, NULL);
  } else if (strcmp(interface, wl_output_interface.name) == 0) {
    // Defer surface creation until the xdg-output name arrives so the profile
    // can be matched first.
    Bar *bar = calloc(1, sizeof(Bar));
    bar->registry_name = name;
    bar->hover_tag = -1;
    bar->hover_module[0] = '\0';
    bar->active = false;
    bar->wl_output = wl_registry_bind(registry, name, &wl_output_interface, 2);
    wl_output_add_listener(bar->wl_output, &wl_output_listener, bar);
    if (output_manager) {
      bar->xdg_output =
          zxdg_output_manager_v1_get_xdg_output(output_manager, bar->wl_output);
      zxdg_output_v1_add_listener(bar->xdg_output, &output_listener, bar);
    }
    bar->scale = 1;
    bar->wl_scale = 1;
    bar->tag_count = MANGOBAR_MAX_TAGS;
    wl_list_insert(&bar_list, &bar->link);
  }
}

// Called when the menu/popup state references an output that is going away.
static void menu_output_removed(struct wl_output *output);
static void tooltip_hide(void);

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name) {
  Bar *bar, *tmp;
  wl_list_for_each_safe(bar, tmp, &bar_list, link) {
    if (bar->registry_name != name)
      continue;
    // Clear pointer state referencing this bar.
    if (pointer_bar == bar) {
      tooltip_hide();
      pointer_bar = NULL;
    }
    menu_output_removed(bar->wl_output);
    // Destroy Wayland resources.
    bar_destroy_surface(bar);
    if (bar->xdg_output)
      zxdg_output_v1_destroy(bar->xdg_output);
    if (bar->wl_output)
      wl_output_destroy(bar->wl_output);
    wl_list_remove(&bar->link);
    free(bar->name);
    free(bar);
    return;
  }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static Bar *find_bar(const char *name) {
  Bar *b;
  wl_list_for_each(b, &bar_list,
                   link) if (b->name && strcmp(b->name, name) == 0) return b;
  return NULL;
}

static void update_bar_json(Bar *bar, cJSON *json) {
  cJSON *item;
  IPC_LOG("[ipc] update %s start\n", bar->name);
  if ((item = cJSON_GetObjectItem(json, "hide_clients")) && cJSON_IsNumber(item))
    bar->hideclients = item->valueint;
  if ((item = cJSON_GetObjectItem(json, "active")))
    bar->sel = cJSON_IsTrue(item);
  if ((item = cJSON_GetObjectItem(json, "layout_symbol")))
    strncpy(bar->layout, item->valuestring, sizeof(bar->layout) - 1);
  if ((item = cJSON_GetObjectItem(json, "tag_num")) && cJSON_IsNumber(item)) {
    int n = item->valueint;
    if (n >= 1 && n <= MANGOBAR_MAX_TAGS)
      bar->tag_count = n;
  }

  cJSON *client = cJSON_GetObjectItem(json, "active_client");
  if (client && !cJSON_IsNull(client)) {
    cJSON *t = cJSON_GetObjectItem(client, "title");
    cJSON *a = cJSON_GetObjectItem(client, "appid");
    const char *title_str = (t && cJSON_IsString(t)) ? t->valuestring : "";
    const char *appid_str = (a && cJSON_IsString(a)) ? a->valuestring : "";
    // Keep the full title; pixel limits are applied when the module text is
    // built and drawn (truncate_utf8_string only guards the buffer boundary).
    truncate_utf8_string(bar->title, title_str, sizeof(bar->title), 250);
    snprintf(bar->appid, sizeof(bar->appid), "%s", appid_str);
  } else {
    bar->title[0] = '\0';
    bar->appid[0] = '\0';
  }

  cJSON *tags = cJSON_GetObjectItem(json, "tags");
  if (tags && cJSON_IsArray(tags)) {
    bar->mtags = bar->ctags = bar->urg = 0;
    cJSON *tobj;
    cJSON_ArrayForEach(tobj, tags) {
      int idx = cJSON_GetObjectItem(tobj, "index")->valueint - 1;
      if (idx < 0 || idx >= bar->tag_count)
        continue;
      if (cJSON_IsTrue(cJSON_GetObjectItem(tobj, "is_active")))
        bar->mtags |= 1 << idx;
      if (cJSON_IsTrue(cJSON_GetObjectItem(tobj, "is_urgent")))
        bar->urg |= 1 << idx;
      if (cJSON_GetObjectItem(tobj, "client_count")->valueint > 0)
        bar->ctags |= 1 << idx;
    }
  }

  // Parse active_tags into atags and overview_mode
  bar->atags = 0;
  bar->overview_mode = false; // default
  cJSON *active_tags = cJSON_GetObjectItem(json, "active_tags");
  if (active_tags && cJSON_IsArray(active_tags)) {
    int len = cJSON_GetArraySize(active_tags);
    if (len == 1) {
      cJSON *item0 = cJSON_GetArrayItem(active_tags, 0);
      if (cJSON_IsNumber(item0) && item0->valueint == 0) {
        bar->overview_mode = true;
      } else {
        int idx = item0->valueint - 1;
        if (idx >= 0 && idx < bar->tag_count)
          bar->atags |= (1 << idx);
      }
    } else {
      cJSON *elem;
      cJSON_ArrayForEach(elem, active_tags) {
        if (cJSON_IsNumber(elem)) {
          int idx = elem->valueint - 1;
          if (idx >= 0 && idx < bar->tag_count)
            bar->atags |= (1 << idx);
        }
      }
    }
  }

  bar->redraw = true;
  IPC_LOG("[ipc] update %s atags=%x ctags=%x mtags=%x title='%s'\n", bar->name,
          bar->atags, bar->ctags, bar->mtags, bar->title);
}

static void process_ipc_msg(const char *msg) {
  cJSON *json = cJSON_Parse(msg);
  if (!json) {
    IPC_LOG("[ipc] parse FAIL: %.100s\n", msg);
    return;
  }

  cJSON *monitors = cJSON_GetObjectItem(json, "monitors");
  if (monitors && cJSON_IsArray(monitors)) {
    IPC_LOG("[ipc] msg monitors=%d\n", cJSON_GetArraySize(monitors));
    cJSON *monitor;
    cJSON_ArrayForEach(monitor, monitors) {
      cJSON *name = cJSON_GetObjectItem(monitor, "name");
      if (cJSON_IsString(name)) {
        Bar *bar = find_bar(name->valuestring);
        if (bar)
          update_bar_json(bar, monitor);
      }
      cJSON *km = cJSON_GetObjectItem(monitor, "keymode");
      cJSON *kl = cJSON_GetObjectItem(monitor, "keyboardlayout");
      Bar *b;
      wl_list_for_each(b, &bar_list, link) {
        if (km)
          strncpy(b->keymode, km->valuestring, sizeof(b->keymode) - 1);
        if (kl)
          keyboard_layout_update(&b->kb_layout, kl->valuestring);
        b->redraw = true;
      }
    }
  } else {
    cJSON *name = cJSON_GetObjectItem(json, "name");
    if (cJSON_IsString(name)) {
      Bar *bar = find_bar(name->valuestring);
      if (bar)
        update_bar_json(bar, json);
    }
    cJSON *km = cJSON_GetObjectItem(json, "keymode");
    cJSON *kl = cJSON_GetObjectItem(json, "keyboardlayout");
    if (km || kl) {
      Bar *b;
      wl_list_for_each(b, &bar_list, link) {
        if (km)
          strncpy(b->keymode, km->valuestring, sizeof(b->keymode) - 1);
        if (kl)
          keyboard_layout_update(&b->kb_layout, kl->valuestring);
        b->redraw = true;
      }
    }
  }
  cJSON_Delete(json);
}

static void process_ipc_data() {
  char *line = ipc_buf, *end;
  while ((end = memchr(line, '\n', ipc_buf_len - (line - ipc_buf)))) {
    *end = '\0';
    process_ipc_msg(line);
    line = end + 1;
  }
  size_t rem = ipc_buf_len - (line - ipc_buf);
  memmove(ipc_buf, line, rem);
  ipc_buf_len = rem;
}

static void ipc_connect() {
  const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
  if (!path) {
    IPC_LOG("[ipc] connect: MANGO_INSTANCE_SIGNATURE not set\n");
    return;
  }
  ipc_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (ipc_fd < 0) {
    IPC_LOG("[ipc] connect: socket failed\n");
    return;
  }
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
  if (connect(ipc_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    IPC_LOG("[ipc] connect: connect %s failed\n", path);
    close(ipc_fd);
    ipc_fd = -1;
    return;
  }
  fcntl(ipc_fd, F_SETFL, fcntl(ipc_fd, F_GETFL) | O_NONBLOCK);
  IPC_LOG("[ipc] connect ok fd=%d path=%s\n", ipc_fd, path);
}

static void ipc_subscribe(void) {
  if (ipc_fd < 0)
    return;
  const char *msg = "watch all-monitors\n";
  ssize_t n = send(ipc_fd, msg, strlen(msg), MSG_NOSIGNAL);
  IPC_LOG("[ipc] subscribe sent=%zd\n", n);
}

static void ipc_send_command(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);

  // Use a fresh connection for commands.
  const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
  if (!path) {
    IPC_LOG("[cmd] no socket path, cmd='%s'\n", buf);
    return;
  }
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    IPC_LOG("[cmd] socket failed, cmd='%s'\n", buf);
    return;
  }
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    IPC_LOG("[cmd] connect failed, cmd='%s'\n", buf);
    close(fd);
    return;
  }
  // Don't block the event loop: wait at most 200ms for the response
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  ssize_t sn = send(fd, buf, strlen(buf), MSG_NOSIGNAL);
  struct pollfd pfd = {.fd = fd, .events = POLLIN};
  int pr = poll(&pfd, 1, 200);
  char tmp[256];
  ssize_t rn, total = 0;
  if (pr > 0)
    while ((rn = recv(fd, tmp, sizeof(tmp), 0)) > 0)
      total += rn;
  else
    rn = pr;
  clock_gettime(CLOCK_MONOTONIC, &t1);
  double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 +
              (t1.tv_nsec - t0.tv_nsec) / 1e6;
  IPC_LOG("[cmd] '%s' sent=%zd poll=%d recv=%zd total=%d %.2fms\n", buf, sn,
          pr, rn, (int)total, ms);
  close(fd);
}

static void run_command(const char *cmd) {
  if (!cmd || !*cmd)
    return;
  pid_t pid = fork();
  if (pid == 0) {
    setsid();
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, 0);
      dup2(devnull, 1);
      dup2(devnull, 2);
      if (devnull > 2)
        close(devnull);
    }
    // A Wayland bar must not force X11 toolkits onto spawned GUI apps
    // (e.g. GDK_BACKEND=x11 makes wlogout/satty fall back to XWayland).
    if (getenv("WAYLAND_DISPLAY")) {
      const char *gdk = getenv("GDK_BACKEND");
      if (gdk && strstr(gdk, "x11") && !strstr(gdk, "wayland"))
        unsetenv("GDK_BACKEND");
    }
    // Don't leak mangobar's sockets/pipes into GUI children.
#ifdef SYS_close_range
    syscall(SYS_close_range, 3, ~0U, 0);
#else
    for (int fd = 3; fd < 1024; fd++)
      close(fd);
#endif
    execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
    _exit(127);
  }
}

// ---------- Module actions ----------
static const MangoAction *find_action(const char *module) {
  for (int i = 0; i < g_cfg.action_count; i++)
    if (strcmp(g_cfg.actions[i].module, module) == 0)
      return &g_cfg.actions[i];
  return NULL;
}

// Per-module scroll debounce: scrolls inside the interval reset the timer,
// so a continuous scroll only triggers the first event.
static uint64_t now_ms(void);
#define MAX_SCROLL_TRACK 128
static char scroll_track_module[MAX_SCROLL_TRACK][32];
static uint64_t scroll_track_last[MAX_SCROLL_TRACK];
static int scroll_track_count;

static bool scroll_debounced(const char *module) {
  int interval = g_cfg.scroll_interval;
  const MangoAction *ma = find_action(module);
  if (ma && ma->scroll_interval >= 0)
    interval = ma->scroll_interval;
  if (interval <= 0)
    return false;
  uint64_t now = now_ms();
  for (int i = 0; i < scroll_track_count; i++) {
    if (strcmp(scroll_track_module[i], module) == 0) {
      bool blocked = now - scroll_track_last[i] < (uint64_t)interval;
      scroll_track_last[i] = now; // keep resetting while scrolling
      return blocked;
    }
  }
  if (scroll_track_count < MAX_SCROLL_TRACK) {
    snprintf(scroll_track_module[scroll_track_count], 32, "%s", module);
    scroll_track_last[scroll_track_count] = now;
    scroll_track_count++;
  }
  return false;
}

static void adjust_brightness_scroll(Bar *bar, int direction);
static void adjust_wireplumber_scroll(Bar *bar, int direction);
static void toggle_wireplumber_mute(void);
static void switch_wireplumber_output(void);

static void handle_module_action(Bar *bar, const char *module, int tag,
                                 uint32_t button) {
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  // Left click toggles format-alt when the module defines one.
  int ai = alt_index(module);
  if (ai >= 0 && button == BTN_LEFT) {
    bar->alt_on[ai] = !bar->alt_on[ai];
    bar->redraw = true;
    IPC_LOG("[click] %s alt=%d\n", module, bar->alt_on[ai]);
    if (strcmp(module, "network") == 0)
      sys_refresh = true; // start/refresh speed sampling promptly
  }
  const MangoAction *ma = find_action(module);
  bool scroll = button == 4 || button == 5;
  bool custom_scroll =
      ma && (ma->scroll_up[0] != '\0' || ma->scroll_down[0] != '\0');
  if (scroll && !custom_scroll) {
    if (scroll_debounced(module))
      return;
    int direction = button == 4 ? 1 : -1;
    if (strcmp(module, "brightness") == 0)
      adjust_brightness_scroll(bar, direction);
    else if (strcmp(module, "wireplumber") == 0)
      adjust_wireplumber_scroll(bar, direction);
    return;
  }
  if (!ma)
    return;
  const char *cmd = NULL;
  if (button == 4)
    cmd = ma->scroll_up;
  else if (button == 5)
    cmd = ma->scroll_down;
  else if (button == BTN_LEFT)
    cmd = ma->left;
  else if (button == BTN_RIGHT)
    cmd = ma->right;
  else if (button == BTN_MIDDLE)
    cmd = ma->middle;
  if (!cmd)
    return;
  IPC_LOG("[click] module=%s tag=%d button=%u cmd='%s'\n", module, tag, button,
          cmd);
  if ((button == 4 || button == 5) && scroll_debounced(module))
    return;

  if (strcmp(module, "tags") == 0 && tag < 0) {
    // Overview button
    if (strcmp(cmd, "@view") == 0 || strcmp(cmd, "@toggle") == 0) {
      ipc_send_command("dispatch toggleoverview\n");
      return;
    }
  }

  if (tag >= 0 && strcmp(module, "tags") == 0) {
    if (strcmp(cmd, "@view") == 0) {
      ipc_send_command("dispatch view,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@toggle") == 0) {
      ipc_send_command("dispatch toggleview,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@tag") == 0) {
      ipc_send_command("dispatch tag,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@toggletag") == 0) {
      ipc_send_command("dispatch toggletag,%d\n", tag + 1);
      return;
    }
  }
  if (strcmp(cmd, "@mute") == 0) {
    toggle_wireplumber_mute();
    return;
  }
  if (strcmp(cmd, "@switch") == 0) {
    switch_wireplumber_output();
    return;
  }
  if (strncmp(cmd, "@ipc:", 5) == 0) {
    ipc_send_command("%s\n", cmd + 5);
    return;
  }
  run_command(cmd);
  // Refresh immediately after brightness/volume changes
  if (strcmp(module, "brightness") == 0 || strcmp(module, "wireplumber") == 0)
    sys_refresh = true;
}

static void menu_open(Bar *bar, MangobarTrayItem *item, double lx, double ly);
static void tray_right_click(Bar *bar, double x, double y);

static double smooth_scroll_threshold_at(const Bar *bar, double x) {
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  for (int i = 0; i < bar->hotspot_count; i++) {
    const Hotspot *h = &bar->hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      const MangoAction *ma = find_action(h->module);
      if (ma && ma->smooth_scroll_threshold > 0.0)
        return ma->smooth_scroll_threshold;
      break;
    }
  }
  return g_cfg.smooth_scroll_threshold;
}

static void dispatch_pointer_event(Bar *bar, double x, double y,
                                   uint32_t button) {
  if (!bar)
    return;
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  for (int i = 0; i < bar->tray_hotspot_count; i++) {
    TrayHotspot *h = &bar->tray_hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      if (button == BTN_RIGHT) {
        tray_right_click(bar, x, y);
      } else {
        // Other clicks get global coordinates
        tray_handle_click(tray, h->item, bar->out_x + x, bar->out_y + y,
                          button);
      }
      return;
    }
  }
  for (int i = 0; i < bar->hotspot_count; i++) {
    Hotspot *h = &bar->hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      handle_module_action(bar, h->module, h->tag, button);
      return;
    }
  }
  handle_module_action(bar, "bar", -1, button);
}

// ---------- Tray DBusMenu popup ----------
#define MENU_PAD_H 10
#define MENU_PAD_V 4

typedef struct {
  MangobarMenu *menu;
  struct wl_surface *surface;
  struct zwlr_layer_surface_v1 *layer_surface;
  int scale; // buffer scale of the output the menu is on
  uint32_t width, height; // logical size
  uint32_t buf_width, buf_height, stride, bufsize;
  int item_h;
  int hover; // hovered row (incl. back row), -1 = none
  uint64_t hover_ms; // hover start time (ms) for delayed submenu open
  uint64_t outside_since; // time pointer left our surfaces; 0 = inside
  int lx, ly; // trigger position (output-local coords)
  int bar_h; // bar height (logical)
  int out_w, out_h; // output size for bounds clamping
  MangobarTrayItem *item; // associated tray item
  struct wl_output *output;
  // Side submenu
  struct wl_surface *sub_surface;
  struct zwlr_layer_surface_v1 *sub_layer_surface;
  uint32_t sub_width, sub_height; // logical size
  uint32_t sub_buf_width, sub_buf_height, sub_stride, sub_bufsize;
  int sub_hover;
  int margin_left, margin_top; // main menu position in the output
  const MangobarMenuNode *sub_node;
  bool sub_open;
  bool sub_configured;
  // Fullscreen transparent grab layer: catches outside clicks
  struct wl_surface *grab_surface;
  struct zwlr_layer_surface_v1 *grab_layer_surface;
  struct wl_buffer *grab_buffer;
  uint32_t grab_width, grab_height, grab_stride, grab_bufsize;
  // Pending open when the Menu property isn't loaded yet
  char pending_id[512];
  Bar *pending_bar;
  int pending_x, pending_y;
  uint64_t pending_ms;
  bool configured;
  bool open;
} MenuPopup;
static MenuPopup popup;
static bool popup_pointer; // whether pointer is on the popup
static bool pointer_on_sub; // whether pointer is on the submenu

static void draw_menu_popup(void);
static void draw_submenu(void);
static void menu_layout_cb(void *data);
static void submenu_destroy_surface(void);
static void submenu_close(void);
static void submenu_open(const MangobarMenuNode *node);
static void grab_create(Bar *bar);
static void grab_destroy(void);

static void menu_close(void) {
  if (!popup.open)
    return;
  if (touch_state.surface == popup.surface ||
      touch_state.surface == popup.sub_surface ||
      touch_state.surface == popup.grab_surface)
    touch_state_reset();
  grab_destroy();
  submenu_destroy_surface();
  if (popup.layer_surface)
    zwlr_layer_surface_v1_destroy(popup.layer_surface);
  if (popup.surface)
    wl_surface_destroy(popup.surface);
  menu_destroy(popup.menu);
  memset(&popup, 0, sizeof(popup));
  popup_pointer = false;
  pointer_on_sub = false;
}

static void menu_output_removed(struct wl_output *output) {
  if (popup.pending_bar && popup.pending_bar->wl_output == output) {
    popup.pending_id[0] = '\0';
    popup.pending_bar = NULL;
  }
  if (popup.open && popup.output == output)
    menu_close();
}

static uint64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

// Right-click a tray item: open menu, or queue a retry if not ready
static void tray_right_click(Bar *bar, double x, double y) {
  for (int i = 0; i < bar->tray_hotspot_count; i++) {
    TrayHotspot *h = &bar->tray_hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      if (tray_item_has_menu(h->item)) {
        menu_open(bar, h->item, x, y);
      } else {
        snprintf(popup.pending_id, sizeof(popup.pending_id), "%s",
                 tray_item_id(h->item));
        popup.pending_bar = bar;
        popup.pending_x = (int)x;
        popup.pending_y = (int)y;
        popup.pending_ms = now_ms();
        tray_refresh(tray);
      }
      return;
    }
  }
}

static MangobarTrayItem *find_tray_item(const char *id) {
  int count = 0;
  MangobarTrayItem **items = tray_visible_items(tray, &count);
  for (int i = 0; i < count; i++)
    if (strcmp(tray_item_id(items[i]), id) == 0)
      return items[i];
  return NULL;
}

static void update_menu_hover(double y) {
  int row = popup.item_h > 0 ? (int)(y / popup.item_h) : -1;
  int rows = menu_visible_count(popup.menu) +
             (menu_in_submenu(popup.menu) ? 1 : 0);
  if (row >= rows)
    row = -1;
  if (row != popup.hover) {
    popup.hover = row;
    popup.hover_ms = now_ms();
    if (row < 0) {
      submenu_close();
    } else {
      const MangobarMenuNode *n = menu_visible_node(popup.menu, row);
      if (!n || n->child_count == 0)
        submenu_close();
    }
    if (popup.configured)
      draw_menu_popup();
  }
}

static void update_submenu_hover(double y) {
  if (!popup.sub_open || !popup.sub_node)
    return;
  int row = popup.item_h > 0 ? (int)(y / popup.item_h) : -1;
  int vis = menu_node_visible_count(popup.sub_node);
  if (row >= vis)
    row = -1;
  if (row != popup.sub_hover) {
    popup.sub_hover = row;
    if (popup.sub_configured)
      draw_submenu();
  }
}

// Auto-open a submenu after hovering ~300ms
static void menu_hover_tick(void) {
  if (!popup.open || !popup_pointer || pointer_on_sub || popup.hover < 0 ||
      touch_state.active)
    return;
  const MangobarMenuNode *n = menu_visible_node(popup.menu, popup.hover);
  if (popup.sub_open && popup.sub_node != n)
    submenu_close();
  if (!n || n->child_count == 0)
    return;
  if (popup.sub_open && popup.sub_node == n)
    return;
  if (now_ms() - popup.hover_ms < 300)
    return;
  submenu_open(n);
}

static void menu_activate_row(int row) {
  const MangobarMenuNode *n = menu_visible_node(popup.menu, row);
  if (!n)
    return;
  if (n->child_count > 0) {
    submenu_open(n);
    return;
  }
  if (!n->enabled)
    return;
  menu_activate(popup.menu, n, (uint32_t)now_ms());
  menu_close();
}

static void menu_activate_submenu_row(int row) {
  const MangobarMenuNode *n = menu_node_visible_node(popup.sub_node, row);
  if (!n || !n->enabled)
    return;
  menu_activate(popup.menu, n, (uint32_t)now_ms());
  menu_close();
}

// 0 = menu font; >0 = tooltip font size; -1 = tooltip using the bar font size
static int g_tip_font;
static char g_tip_fam[128]; // tooltip font-family override ("" = none)
static char g_tip_wt[32];   // tooltip font-weight override ("" = none)
static int g_tip_align;     // tooltip text-align: 0/2 center-box, 1 left, 3 right
static int g_tip_wrap;      // tooltip max text width in px (0 = no wrapping)

// Build a Pango font from the fcft font string
static PangoFontDescription *build_menu_font(void) {
  PangoFontDescription *fd = pango_font_description_new();
  char fam[256] = "Sans";
  int size = 12;
  bool bold = false;
  const char *p = g_style_sheet.font_family[0] ? g_style_sheet.font_family
                                               : g_config_set.profiles[0].config.font;
  const char *colon = strchr(p, ':');
  if (colon) {
    size_t n = (size_t)(colon - p);
    if (n > 0 && n < sizeof(fam)) {
      memcpy(fam, p, n);
      fam[n] = '\0';
    }
    p = colon;
  } else {
    snprintf(fam, sizeof(fam), "%s", p);
    p = p + strlen(p);
  }
  // #tooltip font-family overrides the family only (size/style stay)
  if (g_tip_font != 0 && g_tip_fam[0])
    snprintf(fam, sizeof(fam), "%s", g_tip_fam);
  while (*p) {
    if (*p == ':')
      p++;
    const char *eq = strchr(p, ':');
    size_t tlen = eq ? (size_t)(eq - p) : strlen(p);
    char tok[64];
    size_t tl = tlen < 63 ? tlen : 63;
    memcpy(tok, p, tl);
    tok[tl] = '\0';
    p += tlen;
    char *eqc = strchr(tok, '=');
    if (eqc) {
      *eqc = '\0';
      const char *k = tok;
      const char *v = eqc + 1;
      if (strcmp(k, "size") == 0)
        size = atoi(v);
      else if (strcmp(k, "style") == 0 || strcmp(k, "weight") == 0) {
        if (strcasestr(v, "bold"))
          bold = true;
      }
    }
  }
  if (g_tip_font != 0) {
    // Tooltip: #tooltip font-size, otherwise the bar's font size
    if (g_tip_font > 0)
      size = g_tip_font;
  } else if (g_style_sheet.menu_font_size > 0)
    size = g_style_sheet.menu_font_size;
  const char *wt = g_style_sheet.font_weight;
  if (g_tip_font == 0 && g_style_sheet.menu_font_weight[0])
    wt = g_style_sheet.menu_font_weight; // `menu { font-weight }`
  if (g_tip_font != 0 && g_tip_wt[0]) {
    wt = g_tip_wt; // explicit #tooltip weight wins
    bold = false;
  }
  if (wt[0] && (strcasestr(wt, "bold") || atoi(wt) >= 600))
    bold = true;
  if (size <= 0)
    size = 12;
  pango_font_description_set_family(fd, fam);
  pango_font_description_set_size(fd, size * PANGO_SCALE);
  if (bold)
    pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
  return fd;
}

static void menu_draw_text(cairo_t *cr, const char *text, double x, double y,
                           double r, double g, double b) {
  PangoLayout *layout = tracked_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  pango_layout_set_font_description(layout, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(layout, text, -1);
  if (g_tip_font != 0 && g_tip_wrap > 0) {
    pango_layout_set_width(layout, g_tip_wrap * PANGO_SCALE);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  }
  if (g_tip_font != 0 && g_tip_align)
    pango_layout_set_alignment(layout, g_tip_align == 1   ? PANGO_ALIGN_LEFT
                                       : g_tip_align == 3 ? PANGO_ALIGN_RIGHT
                                                          : PANGO_ALIGN_CENTER);
  cairo_set_source_rgb(cr, r, g, b);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
}

static int pango_text_width(const char *text);

// Width reserved for a state indicator column (checkmark/radio), cached.
static int menu_indicator_col(void) {
  static int w = -1;
  if (w < 0) {
    int a = pango_text_width("✓");
    int b = pango_text_width("●");
    w = (a > b ? a : b) + 6;
  }
  return w;
}

// State indicator glyph for toggle/radio menu items, or NULL if none.
static const char *menu_state_glyph(const MangobarMenuNode *n) {
  if (!n)
    return NULL;
  const char *tt = n->toggle_type ? n->toggle_type : n->type;
  if (!tt)
    return NULL;
  if (strcmp(tt, "checkmark") == 0 || strcmp(tt, "toggle") == 0)
    return n->toggle_state > 0 ? "✓" : NULL;
  if (strcmp(tt, "radio") == 0)
    return n->toggle_state > 0 ? "●" : "○";
  return NULL;
}

// Whether a menu item reserves an indicator column (stable layout when the
// state changes between checked/unchecked).
static int menu_indicator_gap(const MangobarMenuNode *n) {
  if (!n)
    return 0;
  const char *tt = n->toggle_type ? n->toggle_type : n->type;
  if (!tt)
    return 0;
  if (strcmp(tt, "checkmark") == 0 || strcmp(tt, "toggle") == 0 ||
      strcmp(tt, "radio") == 0)
    return menu_indicator_col();
  return 0;
}

static double argb_alpha(uint32_t c) { return (c & 0xff) / 255.0; }

static void argb_to_rgb(uint32_t c, double *r, double *g, double *b) {
  // Colors are stored as 0xRRGGBBAA (see hex_to_pixman)
  *r = ((c >> 24) & 0xff) / 255.0;
  *g = ((c >> 16) & 0xff) / 255.0;
  *b = ((c >> 8) & 0xff) / 255.0;
}

static void draw_menu_popup(void) {
  if (!popup.open || !popup.configured)
    return;
  ShmSlot *slot =
      shm_acquire((uint32_t)popup.buf_width, (uint32_t)popup.buf_height,
                  (uint32_t)popup.stride);
  if (!slot)
    return;
  uint32_t *data = slot->data;
  struct wl_buffer *buf = slot->buf;

  cairo_surface_t *cs = cairo_image_surface_create_for_data(
      (unsigned char *)data, CAIRO_FORMAT_ARGB32, popup.buf_width,
      popup.buf_height, popup.stride);
  cairo_t *cr = cairo_create(cs);
  cairo_scale(cr, popup.scale, popup.scale);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

  double rad = g_style_sheet.menu_radius > 0 ? g_style_sheet.menu_radius : 10;
  double bg_r, bg_g, bg_b, bd_r, bd_g, bd_b;
  double it_r, it_g, it_b, hov_r, hov_g, hov_b;
  double hovbg_r, hovbg_g, hovbg_b;
  double bg_a = 1, bd_a = 1, hovbg_a = 1; // alpha: `transparent` works
  if (g_style_sheet.menu.background_set) {
    argb_to_rgb(g_style_sheet.menu.background, &bg_r, &bg_g, &bg_b);
    bg_a = argb_alpha(g_style_sheet.menu.background);
  } else {
    bg_r = 0.125;
    bg_g = 0.106;
    bg_b = 0.078;
  }
  if (g_style_sheet.menu.border_color_set) {
    argb_to_rgb(g_style_sheet.menu.border_color, &bd_r, &bd_g, &bd_b);
    bd_a = argb_alpha(g_style_sheet.menu.border_color);
  } else {
    bd_r = 0.27;
    bd_g = 0.27;
    bd_b = 0.27;
  }
  if (g_style_sheet.menuitem.color_set)
    argb_to_rgb(g_style_sheet.menuitem.color, &it_r, &it_g, &it_b);
  else {
    it_r = 0.78;
    it_g = 0.54;
    it_b = 0.58;
  }
  if (g_style_sheet.menuitem_hover.color_set)
    argb_to_rgb(g_style_sheet.menuitem_hover.color, &hov_r, &hov_g, &hov_b);
  else {
    hov_r = it_r;
    hov_g = it_g;
    hov_b = it_b;
  }
  if (g_style_sheet.menuitem_hover.background_set) {
    argb_to_rgb(g_style_sheet.menuitem_hover.background, &hovbg_r, &hovbg_g,
                &hovbg_b);
    hovbg_a = argb_alpha(g_style_sheet.menuitem_hover.background);
  } else {
    hovbg_r = 0.23;
    hovbg_g = 0.17;
    hovbg_b = 0.16;
  }
  // Background (rounded)
  cairo_rounded_rect(cr, 0, 0, popup.width, popup.height, rad);
  cairo_set_source_rgba(cr, bg_r, bg_g, bg_b, bg_a);
  cairo_fill(cr);
  // Border (rounded stroke)
  cairo_rounded_rect(cr, 0.5, 0.5, popup.width - 1, popup.height - 1, rad);
  cairo_set_source_rgba(cr, bd_r, bd_g, bd_b, bd_a);
  cairo_set_line_width(cr, 1.0);
  cairo_stroke(cr);

  double y = MENU_PAD_V;
  int vis = menu_visible_count(popup.menu);
  bool in_sub = menu_in_submenu(popup.menu);

  if (in_sub) {
    bool hov = popup.hover == 0;
    if (hov) {
      cairo_rounded_rect(cr, 1, y, popup.width - 2, popup.item_h, rad - 2);
      cairo_set_source_rgba(cr, hovbg_r, hovbg_g, hovbg_b, hovbg_a);
      cairo_fill(cr);
    }
    menu_draw_text(cr, "← 返回", MENU_PAD_H, y + 2, hov ? hov_r : it_r,
                   hov ? hov_g : it_g, hov ? hov_b : it_b);
    y += popup.item_h;
  }
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_visible_node(popup.menu, i);
    int row = in_sub ? i + 1 : i;
    bool hov = popup.hover == row;
    if (hov) {
      cairo_rounded_rect(cr, 1, y, popup.width - 2, popup.item_h, rad - 2);
      cairo_set_source_rgba(cr, hovbg_r, hovbg_g, hovbg_b, hovbg_a);
      cairo_fill(cr);
    }
    const char *label = n->label ? n->label : "";
    double lr, lg, lb;
    if (n->enabled) {
      lr = hov ? hov_r : it_r;
      lg = hov ? hov_g : it_g;
      lb = hov ? hov_b : it_b;
    } else {
      lr = lg = lb = 0.5;
    }
    int ig = menu_indicator_gap(n);
    double tx = MENU_PAD_H + ig;
    const char *glyph = menu_state_glyph(n);
    if (glyph)
      menu_draw_text(cr, glyph, MENU_PAD_H, y + 2, lr, lg, lb);
    menu_draw_text(cr, label, tx, y + 2, lr, lg, lb);
    if (n->child_count > 0) {
      PangoLayout *l = tracked_layout(cr);
      PangoFontDescription *fd = build_menu_font();
      pango_layout_set_font_description(l, fd);
      pango_font_description_free(fd);
      pango_layout_set_text(l, label, -1);
      int tw, th;
      pango_layout_get_pixel_size(l, &tw, &th);
      g_object_unref(l);
      menu_draw_text(cr, "▶", tx + tw + 8, y + 2, it_r, it_g, it_b);
    }
    y += popup.item_h;
  }

  cairo_destroy(cr);
  cairo_surface_destroy(cs);

  wl_surface_attach(popup.surface, buf, 0, 0);
  wl_surface_damage_buffer(popup.surface, 0, 0, popup.buf_width,
                           popup.buf_height);
  wl_surface_commit(popup.surface);
}

static void popup_layer_configure(void *data,
                                  struct zwlr_layer_surface_v1 *surface,
                                  uint32_t serial, uint32_t w, uint32_t h) {
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  popup.width = w;
  popup.height = h;
  uint32_t s = popup.scale > 0 ? (uint32_t)popup.scale : 1;
  popup.buf_width = w * s;
  popup.buf_height = h * s;
  popup.stride = popup.buf_width * 4;
  popup.bufsize = popup.stride * popup.buf_height;
  popup.configured = true;
  draw_menu_popup();
}

static void popup_layer_closed(void *data,
                               struct zwlr_layer_surface_v1 *surface) {
  menu_close();
}

static const struct zwlr_layer_surface_v1_listener popup_layer_listener = {
    .configure = popup_layer_configure,
    .closed = popup_layer_closed,
};

// Measure text width with pango (matches menu drawing)
static int pango_text_width(const char *text) {
  if (!text || !*text)
    return 0;
  cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
  cairo_t *cr = cairo_create(cs);
  PangoLayout *l = tracked_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, text, -1);
  int w, h;
  pango_layout_get_pixel_size(l, &w, &h);
  g_object_unref(l);
  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  return w;
}

// Called after GetLayout: compute size, clamp position, redraw
static void menu_layout_cb(void *data) {
  if (!popup.open || !popup.menu)
    return;
  int vis = menu_visible_count(popup.menu);
  if (vis <= 0) {
    // Menu not ready; refresh and close.
    if (tray)
      tray_refresh(tray);
    menu_close();
    return;
  }
  int item_h = font->ascent + font->descent + 6;
  if (item_h < 20)
    item_h = 20;
  popup.item_h = item_h;
  uint32_t w = MENU_PAD_H * 2 + 8;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_visible_node(popup.menu, i);
    if (n->label) {
      int tw = pango_text_width(n->label);
      int need = tw + menu_indicator_gap(n) + MENU_PAD_H * 2 +
                 (n->child_count > 0 ? 20 : 8);
      if (need > (int)w)
        w = (uint32_t)need;
    }
  }
  int rows = vis + (menu_in_submenu(popup.menu) ? 1 : 0);
  uint32_t h = (uint32_t)rows * item_h + MENU_PAD_V * 2;

  // Menu hugs below the systray (no overlap), right-aligned to the click
  int ml = popup.lx - (int)w;
  // Position below the systray with the desired gap.
  int mt = 10;
  if (mt < 0)
    mt = 0;
  if (ml < 0)
    ml = 0;
  if (popup.out_w > 0 && ml + (int)w > popup.out_w)
    ml = popup.out_w - (int)w;
  if (mt < 0)
    mt = 0;
  if (popup.out_h > 0 && mt + (int)h > popup.out_h)
    mt = popup.out_h - (int)h;
  zwlr_layer_surface_v1_set_margin(popup.layer_surface, mt, 0, 0, ml);
  zwlr_layer_surface_v1_set_size(popup.layer_surface, w, h);
  wl_surface_commit(popup.surface);
  popup.margin_left = ml;
  popup.margin_top = mt;
  IPC_LOG("[menu] layout bar_h=%d mt=%d ml=%d w=%u h=%u\n", popup.bar_h, mt,
          ml, w, h);
}

// ---------- Submenu (side popup) ----------
static void submenu_destroy_surface(void) {
  if (touch_state.surface == popup.sub_surface)
    touch_state_reset();
  if (popup.sub_layer_surface)
    zwlr_layer_surface_v1_destroy(popup.sub_layer_surface);
  if (popup.sub_surface)
    wl_surface_destroy(popup.sub_surface);
  popup.sub_layer_surface = NULL;
  popup.sub_surface = NULL;
  popup.sub_open = false;
  popup.sub_configured = false;
  popup.sub_node = NULL;
  popup.sub_hover = -1;
}

static void submenu_close(void) {
  if (!popup.open || !popup.sub_open)
    return;
  submenu_destroy_surface();
}

static void draw_submenu(void) {
  if (!popup.sub_open || !popup.sub_configured || !popup.sub_node)
    return;
  ShmSlot *slot =
      shm_acquire((uint32_t)popup.sub_buf_width, (uint32_t)popup.sub_buf_height,
                  (uint32_t)popup.sub_stride);
  if (!slot)
    return;
  uint32_t *data = slot->data;
  struct wl_buffer *buf = slot->buf;

  cairo_surface_t *cs = cairo_image_surface_create_for_data(
      (unsigned char *)data, CAIRO_FORMAT_ARGB32, popup.sub_buf_width,
      popup.sub_buf_height, popup.sub_stride);
  cairo_t *cr = cairo_create(cs);
  cairo_scale(cr, popup.scale, popup.scale);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

  double rad = g_style_sheet.menu_radius > 0 ? g_style_sheet.menu_radius : 10;
  double bg_r, bg_g, bg_b, bd_r, bd_g, bd_b;
  double it_r, it_g, it_b, hov_r, hov_g, hov_b, hovbg_r, hovbg_g, hovbg_b;
  double bg_a = 1, bd_a = 1, hovbg_a = 1; // alpha: `transparent` works
  if (g_style_sheet.menu.background_set) {
    argb_to_rgb(g_style_sheet.menu.background, &bg_r, &bg_g, &bg_b);
    bg_a = argb_alpha(g_style_sheet.menu.background);
  } else {
    bg_r = 0.125;
    bg_g = 0.106;
    bg_b = 0.078;
  }
  if (g_style_sheet.menu.border_color_set) {
    argb_to_rgb(g_style_sheet.menu.border_color, &bd_r, &bd_g, &bd_b);
    bd_a = argb_alpha(g_style_sheet.menu.border_color);
  } else {
    bd_r = 0.27;
    bd_g = 0.27;
    bd_b = 0.27;
  }
  if (g_style_sheet.menuitem.color_set)
    argb_to_rgb(g_style_sheet.menuitem.color, &it_r, &it_g, &it_b);
  else {
    it_r = 0.78;
    it_g = 0.54;
    it_b = 0.58;
  }
  if (g_style_sheet.menuitem_hover.color_set)
    argb_to_rgb(g_style_sheet.menuitem_hover.color, &hov_r, &hov_g, &hov_b);
  else {
    hov_r = it_r;
    hov_g = it_g;
    hov_b = it_b;
  }
  if (g_style_sheet.menuitem_hover.background_set) {
    argb_to_rgb(g_style_sheet.menuitem_hover.background, &hovbg_r, &hovbg_g,
                &hovbg_b);
    hovbg_a = argb_alpha(g_style_sheet.menuitem_hover.background);
  } else {
    hovbg_r = 0.23;
    hovbg_g = 0.17;
    hovbg_b = 0.16;
  }

  cairo_rounded_rect(cr, 0, 0, popup.sub_width, popup.sub_height, rad);
  cairo_set_source_rgba(cr, bg_r, bg_g, bg_b, bg_a);
  cairo_fill(cr);
  cairo_rounded_rect(cr, 0.5, 0.5, popup.sub_width - 1, popup.sub_height - 1,
                     rad);
  cairo_set_source_rgba(cr, bd_r, bd_g, bd_b, bd_a);
  cairo_set_line_width(cr, 1.0);
  cairo_stroke(cr);

  int vis = menu_node_visible_count(popup.sub_node);
  double y = MENU_PAD_V;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_node_visible_node(popup.sub_node, i);
    bool hov = popup.sub_hover == i;
    if (hov) {
      cairo_rounded_rect(cr, 1, y, popup.sub_width - 2, popup.item_h, rad - 2);
      cairo_set_source_rgba(cr, hovbg_r, hovbg_g, hovbg_b, hovbg_a);
      cairo_fill(cr);
    }
    const char *label = n ? n->label : "";
    double lr, lg, lb;
    if (n && n->enabled) {
      lr = hov ? hov_r : it_r;
      lg = hov ? hov_g : it_g;
      lb = hov ? hov_b : it_b;
    } else {
      lr = lg = lb = 0.5;
    }
    int ig = menu_indicator_gap(n);
    double tx = MENU_PAD_H + ig;
    const char *glyph = menu_state_glyph(n);
    if (glyph)
      menu_draw_text(cr, glyph, MENU_PAD_H, y + 2, lr, lg, lb);
    menu_draw_text(cr, label, tx, y + 2, lr, lg, lb);
    y += popup.item_h;
  }

  cairo_destroy(cr);
  cairo_surface_destroy(cs);

  wl_surface_attach(popup.sub_surface, buf, 0, 0);
  wl_surface_damage_buffer(popup.sub_surface, 0, 0, popup.sub_buf_width,
                           popup.sub_buf_height);
  wl_surface_commit(popup.sub_surface);
}

static void submenu_layer_configure(void *data,
                                    struct zwlr_layer_surface_v1 *surface,
                                    uint32_t serial, uint32_t w, uint32_t h) {
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  popup.sub_width = w;
  popup.sub_height = h;
  uint32_t s = popup.scale > 0 ? (uint32_t)popup.scale : 1;
  popup.sub_buf_width = w * s;
  popup.sub_buf_height = h * s;
  popup.sub_stride = popup.sub_buf_width * 4;
  popup.sub_bufsize = popup.sub_stride * popup.sub_buf_height;
  popup.sub_configured = true;
  draw_submenu();
}

static void submenu_layer_closed(void *data,
                                 struct zwlr_layer_surface_v1 *surface) {
  submenu_destroy_surface();
}

static const struct zwlr_layer_surface_v1_listener submenu_layer_listener = {
    .configure = submenu_layer_configure,
    .closed = submenu_layer_closed,
};

static void submenu_open(const MangobarMenuNode *node) {
  if (!popup.open || !node || node->child_count == 0)
    return;
  if (popup.sub_open && popup.sub_node == node)
    return;
  submenu_destroy_surface();

  int vis = menu_node_visible_count(node);
  if (vis <= 0)
    return;
  uint32_t w = MENU_PAD_H * 2 + 8;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_node_visible_node(node, i);
    if (n && n->label) {
      int tw = pango_text_width(n->label);
      int need = tw + menu_indicator_gap(n) + MENU_PAD_H * 2 + 8;
      if (need > (int)w)
        w = (uint32_t)need;
    }
  }
  uint32_t h = (uint32_t)vis * popup.item_h + MENU_PAD_V * 2;

  int ml = popup.margin_left + (int)popup.width + 4;
  int mt = popup.margin_top + MENU_PAD_V +
           (popup.hover >= 0 ? popup.hover : 0) * popup.item_h;
  if (popup.out_w > 0 && ml + (int)w > popup.out_w) {
    ml = popup.margin_left - (int)w - 4;
    if (ml < 0)
      ml = 0;
  }
  if (popup.out_h > 0 && mt + (int)h > popup.out_h) {
    mt = popup.out_h - (int)h - 8;
    if (mt < 0)
      mt = 0;
  }

  popup.sub_node = node;
  popup.sub_hover = -1;
  popup.sub_surface = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(popup.sub_surface, popup.scale);
  popup.sub_layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, popup.sub_surface, popup.output,
      ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "mangobar-menu-sub");
  zwlr_layer_surface_v1_add_listener(popup.sub_layer_surface,
                                     &submenu_layer_listener, NULL);
  zwlr_layer_surface_v1_set_anchor(
      popup.sub_layer_surface,
      ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
  zwlr_layer_surface_v1_set_margin(popup.sub_layer_surface, mt, 0, 0, ml);
  zwlr_layer_surface_v1_set_size(popup.sub_layer_surface, w, h);
  zwlr_layer_surface_v1_set_exclusive_zone(popup.sub_layer_surface, 0);
  wl_surface_commit(popup.sub_surface);
  popup.sub_open = true;
  popup.sub_configured = false;
}

// ---------- Fullscreen transparent grab layer ----------
static void grab_layer_configure(void *data,
                                 struct zwlr_layer_surface_v1 *surface,
                                 uint32_t serial, uint32_t w, uint32_t h) {
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  uint32_t s = popup.scale > 0 ? (uint32_t)popup.scale : 1;
  uint32_t bw = w * s, bh = h * s;
  if (popup.grab_width == bw && popup.grab_height == bh && popup.grab_buffer)
    return;
  if (popup.grab_buffer) {
    wl_buffer_destroy(popup.grab_buffer);
    popup.grab_buffer = NULL;
  }
  popup.grab_width = bw;
  popup.grab_height = bh;
  popup.grab_buffer = create_transparent_buffer(
      bw, bh, &popup.grab_stride, &popup.grab_bufsize);
  if (popup.grab_buffer) {
    wl_surface_attach(popup.grab_surface, popup.grab_buffer, 0, 0);
    wl_surface_commit(popup.grab_surface);
  }
}

static void grab_layer_closed(void *data,
                              struct zwlr_layer_surface_v1 *surface) {
  if (popup.open)
    menu_close();
}

static const struct zwlr_layer_surface_v1_listener grab_layer_listener = {
    .configure = grab_layer_configure,
    .closed = grab_layer_closed,
};

static void grab_create(Bar *bar) {
  popup.grab_surface = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(popup.grab_surface, bar->scale);
  popup.grab_layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, popup.grab_surface, bar->wl_output,
      ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "mangobar-menu-grab");
  zwlr_layer_surface_v1_add_listener(popup.grab_layer_surface,
                                     &grab_layer_listener, NULL);
  zwlr_layer_surface_v1_set_anchor(
      popup.grab_layer_surface,
      ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
          ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
          ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
  zwlr_layer_surface_v1_set_exclusive_zone(popup.grab_layer_surface, 0);
  zwlr_layer_surface_v1_set_keyboard_interactivity(
      popup.grab_layer_surface,
      ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
  wl_surface_commit(popup.grab_surface);
}

static void grab_destroy(void) {
  if (touch_state.surface == popup.grab_surface)
    touch_state_reset();
  if (popup.grab_layer_surface)
    zwlr_layer_surface_v1_destroy(popup.grab_layer_surface);
  if (popup.grab_surface)
    wl_surface_destroy(popup.grab_surface);
  if (popup.grab_buffer)
    wl_buffer_destroy(popup.grab_buffer);
  popup.grab_layer_surface = NULL;
  popup.grab_surface = NULL;
  popup.grab_buffer = NULL;
  popup.grab_width = popup.grab_height = 0;
  popup.grab_stride = popup.grab_bufsize = 0;
}

static void menu_open(Bar *bar, MangobarTrayItem *item, double lx, double ly) {
  menu_close();
  const char *svc = tray_item_service(item);
  const char *mp = tray_item_menu_path(item);
  if (!svc || !mp || !*mp)
    return;
  sd_bus *bus = (sd_bus *)tray_get_bus(tray);
  if (!bus)
    return;
  popup.menu = menu_init(bus, svc, mp, menu_layout_cb, NULL);
  if (!popup.menu)
    return;
  popup.output = bar->wl_output;
  popup.scale = bar->scale > 0 ? bar->scale : 1;
  // Create the grab layer first (below the menu) to catch outside clicks
  grab_create(bar);
  popup.surface = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(popup.surface, popup.scale);
  popup.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, popup.surface, popup.output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
      "mangobar-menu");
  zwlr_layer_surface_v1_add_listener(popup.layer_surface, &popup_layer_listener,
                                     NULL);
  zwlr_layer_surface_v1_set_anchor(
      popup.layer_surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                               ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
  // Record position / output size for layout clamping
  popup.lx = (int)lx;
  popup.ly = (int)ly;
  popup.bar_h = bar->height / (popup.scale > 0 ? popup.scale : 1);
  popup.out_w = bar->out_w;
  popup.out_h = bar->out_h;
  IPC_LOG("[menu] open bar_height=%u bar_h=%d lx=%d ly=%d out=%dx%d\n",
          bar->height, popup.bar_h, popup.lx, popup.ly, popup.out_w,
          popup.out_h);
  // Initial position: below the systray, no overlap
  int top = 10;
  int left = popup.lx > 10 ? popup.lx - 10 : 0;
  zwlr_layer_surface_v1_set_margin(popup.layer_surface, top, 0, 0, left);
  zwlr_layer_surface_v1_set_size(popup.layer_surface, 10, 10);
  zwlr_layer_surface_v1_set_exclusive_zone(popup.layer_surface, 0);
  wl_surface_commit(popup.surface);
  popup.open = true;
  popup.hover = -1;
  popup.configured = false;
  popup.item = item;
  menu_refresh(popup.menu);
}

// ---------- Tooltips ----------
// Hovering a module for ~500ms shows a small overlay with details (like
// waybar). The surface has an empty input region, so it never steals the
// pointer from the bar.
#define TOOLTIP_DELAY_MS 500
#define TOOLTIP_GAP 2 // px between the bar and the tooltip
typedef struct {
  struct wl_surface *surface;
  struct zwlr_layer_surface_v1 *layer_surface;
  Bar *bar;
  char key[64];      // module (+tag) the tooltip belongs to
  char module[64];   // module name, selects "#module #tooltip" rules
  char text[512];
  int x;             // anchor x (output-local, logical)
  uint32_t scale, width, height;
  int pad_l, pad_r;
  int text_x;        // text origin (centered when min-width widens the box)
  uint64_t since;    // hover start; 0 = idle
  bool shown;
  // The layer surface is wider/taller than the tooltip and the box is drawn
  // inside it, so moving between modules only swaps content (no layer-state
  // change, hence no compositor re-arrange / wallpaper reconfigure).
  uint32_t surf_w, surf_h; // layer surface size (logical)
  int ml, top;             // box left offset inside the surface; surface top margin
  int dx0, dx1, dh;        // previously drawn box (damage on the next swap)
  bool cfg_pending;        // a resize commit is waiting for its configure
} Tooltip;
static Tooltip tip;

static void tooltip_hide(void) {
  if (tip.layer_surface)
    zwlr_layer_surface_v1_destroy(tip.layer_surface);
  if (tip.surface)
    wl_surface_destroy(tip.surface);
  memset(&tip, 0, sizeof(tip));
}

static int tooltip_battery_index(const char *module) {
  for (int i = 0; i < g_cfg.battery_count; i++)
    if (strcmp(g_cfg.batteries[i].name, module) == 0)
      return i;
  return -1;
}

static const MangoTooltipFormat *tooltip_cfg(const char *module) {
  for (int i = 0; i < g_cfg.tooltip_count; i++)
    if (strcmp(g_cfg.tooltips[i].module, module) == 0)
      return &g_cfg.tooltips[i];
  return NULL;
}

// Build the tooltip text for a module; returns false when there is none.
// A module only gets a tooltip when it has "tooltip-format", except clock,
// title and network, which keep a built-in default. "tooltip": false
// disables any of them.
static bool tooltip_text(Bar *bar, const Hotspot *h, char *out, size_t n) {
  const char *m = h->module;
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  out[0] = '\0';
  const MangoTooltipFormat *tf = tooltip_cfg(m);
  if (tf && tf->disabled)
    return false;
  const char *fmt = tf && tf->fmt[0] ? tf->fmt : NULL;
  int bi = tooltip_battery_index(m);

  if (bi >= 0) {
    if (!fmt)
      return false;
    MangoBatteryCfg *bc = &g_cfg.batteries[bi];
    const char *icon = battery_icon(bc, bar->battery_status[bi],
                                    bar->battery_pct[bi]);
    format_battery(fmt, bar->battery_pct[bi], bar->battery_status[bi], icon,
                   bar->battery_on_ac[bi]
                       ? (bc->icon_ac[0] ? bc->icon_ac : level_icon(bc->icons, bc->icon_count, bar->battery_pct[bi]))
                       : "",
                   bar->battery_watts[bi], out, n);
  } else if (!strcmp(m, "cpu")) {
    if (!fmt)
      return false;
    char u[16], l[32];
    snprintf(u, sizeof(u), "%d", bar->cpu_pct);
    snprintf(l, sizeof(l), "%.2f", bar->cpu_load);
    format_value_full(fmt, u, l, "", out, n);
  } else if (!strcmp(m, "mem")) {
    if (!fmt)
      return false;
    format_mem(fmt, bar->mem_pct, out, n);
  } else if (!strcmp(m, "brightness")) {
    if (!fmt)
      return false;
    format_int(fmt, bar->brightness_pct, level_icon(g_cfg.brightness_icons,
               g_cfg.brightness_icon_count, bar->brightness_pct), out, n);
  } else if (!strcmp(m, "wireplumber")) {
    // State-specific tooltip, falling back to "tooltip-format".
    const char *sfmt = !bar->wireplumber_available
                           ? g_cfg.wireplumber_tooltip_disconnected
                       : bar->wireplumber_muted ? g_cfg.wireplumber_tooltip_muted
                                                : "";
    if (sfmt[0])
      fmt = sfmt;
    if (!fmt)
      return false;
    const char *icon = !bar->wireplumber_available
                           ? wireplumber_disconnected_icon()
                       : bar->wireplumber_muted
                           ? g_cfg.wireplumber_muted_icon
                           : wireplumber_level_icon(bar->wireplumber_bt,
                                                    bar->wireplumber_kind,
                                                    bar->wireplumber_pct);
    format_wireplumber(fmt, bar->wireplumber_pct, icon,
                  bar->wireplumber_bt ? g_cfg.wireplumber_bt_icon : "", out, n);
  } else if (!strcmp(m, "layout")) {
    if (!fmt)
      return false;
    format_value(fmt, bar->layout, "", out, n);
  } else if (!strcmp(m, "keymode")) {
    if (!fmt)
      return false;
    format_value(fmt, bar->keymode, "", out, n);
  } else if (!strcmp(m, "keyboardlayout")) {
    if (!fmt)
      return false;
    format_keyboardlayout(fmt, &bar->kb_layout, out, n);
  } else if (!strcmp(m, "hideclients")) {
    if (!fmt)
      return false;
    format_int(fmt, bar->hideclients, "", out, n);
  } else if (!strcmp(m, "tray")) {
    if (!fmt)
      return false;
    const FmtArg a[] = {{"{id}", h->text}, {"{}", h->text}};
    format_expand(fmt, a, LENGTH(a), out, n);
  } else if (!strcmp(m, "clock") || !strcmp(m, "clock.date")) {
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(out, n, fmt ? fmt : "%A, %d %B %Y\n%H:%M:%S", &tmv);
  } else if (!strcmp(m, "title")) {
    if (fmt) {
      const FmtArg a[] = {{"{appid}", bar->appid}, {"{title}", bar->title},
                          {"{}", bar->title}};
      format_expand(fmt, a, LENGTH(a), out, n);
    } else {
      snprintf(out, n, "%s%s%s", bar->title,
               bar->appid[0] ? "\nApp ID: " : "", bar->appid);
    }
  } else if (!strcmp(m, "network")) {
    char down[32], up[32], strength[16] = "";
    format_speed(bar->net_rx_kbps, down, sizeof(down));
    format_speed(bar->net_tx_kbps, up, sizeof(up));
    const char *status = bar->net_up ? "connected" : "disconnected";
    const char *type = !bar->net_up ? ""
                       : bar->net_kind == 2 ? "wifi"
                       : bar->net_kind == 1 ? "ethernet"
                                            : "";
    const char *signal = "";
    if (bar->net_signal_valid) {
      int pct = signal_percent(bar->net_dbm);
      signal = level_icon(g_cfg.network_signal_icons,
                          g_cfg.network_signal_icon_count, pct);
      snprintf(strength, sizeof(strength), "%d", pct);
    }
    if (fmt) {
      const char *icon = network_icon(
          g_cfg.network_icon_wifi, g_cfg.network_icon_ethernet,
          g_cfg.network_icon_disconnected, bar->net_up, bar->net_kind,
          signal);
      format_network(fmt, bar->net_ifname, bar->net_ipaddr, bar->net_ssid,
                     signal, strength, down, up, status, type, icon, out, n);
    } else {
      int off = snprintf(out, n, "%s", bar->net_up ? "Connected" : "Disconnected");
      if (bar->net_ifname[0])
        off += snprintf(out + off, n - off, "\nInterface: %s", bar->net_ifname);
      if (bar->net_ssid[0])
        off += snprintf(out + off, n - off, "\nSSID: %s", bar->net_ssid);
      if (bar->net_ipaddr[0])
        off += snprintf(out + off, n - off, "\nIP: %s", bar->net_ipaddr);
      if (bar->net_signal_valid)
        off += snprintf(out + off, n - off, "\nSignal: %d dBm", bar->net_dbm);
      if (bar->net_up)
        snprintf(out + off, n - off, "\nDown: %s  Up: %s", down, up);
    }
  } else if (!strcmp(m, "tags")) {
    uint32_t bit = h->tag >= 0 ? 1u << h->tag : 0;
    const char *state = h->tag < 0          ? "overview"
                        : (bar->urg & bit)  ? "urgent"
                        : (bar->mtags & bit) ? "active"
                        : (bar->ctags & bit) ? "occupied"
                                             : "empty";
    char num[16] = "";
    if (h->tag >= 0)
      snprintf(num, sizeof(num), "%d", h->tag + 1);
    if (!fmt)
      return false;
    const FmtArg a[] = {{"{tag}", num}, {"{state}", state}, {"{}", num}};
    format_expand(fmt, a, LENGTH(a), out, n);
  } else if (!strncmp(m, "custom-", 7)) {
    if (!fmt)
      return false;
    const FmtArg a[] = {{"{text}", h->text}, {"{}", h->text}};
    format_expand(fmt, a, LENGTH(a), out, n);
  }
  return out[0] != '\0';
}

// Tooltip style, per property: #tooltip, then #bar, then "*", then the
// built-in bar defaults.
static Style tooltip_style(void) {
  Style base = {0};
  Style bar = style_resolve_module_only(&g_style_sheet, "bar", "");
  Style star = style_resolve(&g_style_sheet, "*", "");
  Style tt = style_resolve_module_only(&g_style_sheet, "tooltip", "");
  Style st = style_overlay(&base, &star);
  st = style_overlay(&st, &bar);
  st = style_overlay(&st, &tt);
  // Per-module: "#cpu #tooltip" / "#cpu > #tooltip" (tags also answers to
  // the #workspaces alias)
  const char *scopes[2] = {"",
                           tip.module};
  for (int i = 0; i < 2; i++) {
    if (!scopes[i][0])
      continue;
    Style sc = style_resolve_scoped(&g_style_sheet, scopes[i], "tooltip", "");
    st = style_overlay(&st, &sc);
  }
  return st;
}

static void tooltip_font_begin(void) {
  int size = g_style_sheet.tooltip_font_size;
  const char *fam = g_style_sheet.tooltip_font_family;
  const char *wt = g_style_sheet.tooltip_font_weight;
  const char *scopes[2] = {"",
                           tip.module};
  for (int i = 0; i < 2; i++) {
    if (!scopes[i][0])
      continue;
    style_tooltip_font(&g_style_sheet, scopes[i], &size, &fam, &wt);
  }
  snprintf(g_tip_fam, sizeof(g_tip_fam), "%s", fam);
  snprintf(g_tip_wt, sizeof(g_tip_wt), "%s", wt);
  g_tip_font = size > 0 ? size : -1;
  // max-width: wrap the text so box (text + padding) stays within it
  Style ws = tooltip_style();
  g_tip_align = ws.text_align_set ? ws.text_align : 0;
  g_tip_wrap = 0;
  int tip_limit = ws.width_set && ws.width > 0 ? ws.width
                  : ws.max_width_set && ws.max_width > 0 ? ws.max_width
                                                         : 0;
  if (tip_limit > 0) {
    int pl = ws.padding_left_set ? ws.padding_left : MENU_PAD_H;
    int pr = ws.padding_right_set ? ws.padding_right : MENU_PAD_H;
    g_tip_wrap = tip_limit - pl - pr;
    if (g_tip_wrap < 1)
      g_tip_wrap = 1;
  }
}

static void tooltip_font_end(void) {
  g_tip_font = 0;
  g_tip_wrap = 0;
  g_tip_align = 0;
}

static void tooltip_draw(void) {
  int s = tip.scale;
  uint32_t bw = tip.surf_w * s, bh = tip.surf_h * s, stride = bw * 4;
  ShmSlot *slot = shm_acquire(bw, bh, stride);
  if (!slot)
    return;
  uint32_t *data = slot->data;
  struct wl_buffer *buf = slot->buf;

  cairo_surface_t *cs = cairo_image_surface_create_for_data(
      (unsigned char *)data, CAIRO_FORMAT_ARGB32, bw, bh, stride);
  cairo_t *cr = cairo_create(cs);
  cairo_scale(cr, s, s);
  cairo_translate(cr, tip.ml, 0);
  Style st = tooltip_style();
  double bg_r = 0.125, bg_g = 0.106, bg_b = 0.078, bg_a = 1.0;
  double tbw[4], tbc[4][4]; // per-side border (default: 1px grey)
  double fg_r = 0.78, fg_g = 0.54, fg_b = 0.58;
  style_solid_bg(&st);
  if (st.background_set) {
    argb_to_rgb(st.background, &bg_r, &bg_g, &bg_b);
    bg_a = (st.background & 0xff) / 255.0;
  }
  for (int i = 0; i < 4; i++) {
    tbw[i] = (st.border_w_set & (1u << i)) ? st.border_w[i] : 1;
    tbc[i][0] = tbc[i][1] = tbc[i][2] = 0.27;
    tbc[i][3] = 1.0;
    uint32_t bc = 0;
    bool has = false;
    if (st.border_c_set & (1u << i)) {
      bc = st.border_c[i];
      has = true;
    } else if (st.border_color_set) {
      bc = st.border_color;
      has = true;
    }
    if (has) {
      argb_to_rgb(bc, &tbc[i][0], &tbc[i][1], &tbc[i][2]);
      tbc[i][3] = (bc & 0xff) / 255.0;
    }
  }
  if (st.color_set)
    argb_to_rgb(st.color, &fg_r, &fg_g, &fg_b);
  double w = tip.width, h = tip.height;
  double rad = 8;
  if (st.radius_set)
    rad = st.radius < 0 ? h / 2 : st.radius; // -1 = pill
  if (rad > h / 2)
    rad = h / 2;
  if (rad > w / 2)
    rad = w / 2;
  cairo_rounded_rect(cr, 0, 0, w, h, rad);
  cairo_set_source_rgba(cr, bg_r, bg_g, bg_b, bg_a);
  cairo_fill(cr);
  draw_box_border(cr, 0, 0, w, h, rad, tbw, tbc);
  tooltip_font_begin();
  menu_draw_text(cr, tip.text, tip.text_x, MENU_PAD_V, fg_r, fg_g, fg_b);
  tooltip_font_end();
  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  wl_surface_set_buffer_scale(tip.surface, s);
  wl_surface_attach(tip.surface, buf, 0, 0);
  {
    int x0 = tip.dx1 ? (tip.dx0 < tip.ml ? tip.dx0 : tip.ml) : tip.ml;
    int x1 = (int)tip.width + tip.ml;
    if (tip.dx1 > x1)
      x1 = tip.dx1;
    int dh = tip.dh > (int)tip.height ? tip.dh : (int)tip.height;
    wl_surface_damage_buffer(tip.surface, x0 * s, 0, (x1 - x0) * s, dh * s);
    tip.dx0 = tip.ml;
    tip.dx1 = tip.ml + (int)tip.width;
    tip.dh = (int)tip.height;
  }
  wl_surface_commit(tip.surface);
}

static void tooltip_configure(void *data, struct zwlr_layer_surface_v1 *surf,
                              uint32_t serial, uint32_t w, uint32_t h) {
  zwlr_layer_surface_v1_ack_configure(surf, serial);
  if (w)
    tip.surf_w = w;
  if (h)
    tip.surf_h = h;
  tip.cfg_pending = false;
  tip.shown = true;
  tooltip_draw();
}

static void tooltip_closed(void *data, struct zwlr_layer_surface_v1 *surf) {
  tooltip_hide();
}

static const struct zwlr_layer_surface_v1_listener tooltip_listener = {
    .configure = tooltip_configure,
    .closed = tooltip_closed,
};

static void tooltip_layout(Bar *bar) {
  tip.scale = bar->scale > 0 ? bar->scale : 1;
  // Measure (multi-line aware)
  cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
  cairo_t *cr = cairo_create(cs);
  PangoLayout *l = tracked_layout(cr);
  tooltip_font_begin();
  PangoFontDescription *fd = build_menu_font();
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, tip.text, -1);
  if (g_tip_wrap > 0) {
    pango_layout_set_width(l, g_tip_wrap * PANGO_SCALE);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  }
  int tw, th;
  pango_layout_get_pixel_size(l, &tw, &th);
  tooltip_font_end();
  g_object_unref(l);
  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  Style pst = tooltip_style();
  tip.pad_l = pst.padding_left_set ? pst.padding_left : MENU_PAD_H;
  tip.pad_r = pst.padding_right_set ? pst.padding_right : MENU_PAD_H;
  tip.width = tw + tip.pad_l + tip.pad_r;
  tip.text_x = tip.pad_l;
  if (pst.width_set && pst.width > 0) {
    // Fixed width: `width` is the area inside the border (text is wrapped to
    // width - padding); the border is added outside it on each side.
    int bl = (pst.border_w_set & (1u << 3)) ? pst.border_w[3] : 1;
    int br = (pst.border_w_set & (1u << 1)) ? pst.border_w[1] : 1;
    int extra = pst.width - (tw + tip.pad_l + tip.pad_r);
    if (extra < 0)
      extra = 0;
    tip.text_x = bl + tip.pad_l +
                 (pst.text_align == 1 && pst.text_align_set ? 0
                  : pst.text_align == 3 && pst.text_align_set ? extra
                                                              : extra / 2);
    tip.width = pst.width + bl + br;
  } else if (pst.min_width_set && pst.min_width > (int)tip.width) {
    // min-width widens the box; text-align places the text (default centered)
    int extra = pst.min_width - (int)tip.width;
    tip.text_x = tip.pad_l + (pst.text_align == 1 && pst.text_align_set ? 0
                              : pst.text_align == 3 && pst.text_align_set
                                  ? extra
                                  : extra / 2);
    tip.width = pst.min_width;
  }
  tip.height = th + MENU_PAD_V * 2;
  int bar_h = bar->logical_h ? (int)bar->logical_h : (int)(bar->height / tip.scale);
  int ml = tip.x - (int)tip.width / 2;
  if (ml + (int)tip.width > bar->out_w)
    ml = bar->out_w - (int)tip.width;
  if (ml < 0)
    ml = 0;
  tip.ml = ml;
  tip.top = bar_h + TOOLTIP_GAP;
}

static void tooltip_show(void) {
  if (!tip.bar || !tip.bar->wl_output || popup.open || tip.surface)
    return;
  Bar *bar = tip.bar;
  tooltip_layout(bar);
  tip.surf_w = (uint32_t)(bar->out_w > 0 ? bar->out_w : 0);
  if (tip.surf_w < (uint32_t)tip.ml + tip.width)
    tip.surf_w = (uint32_t)tip.ml + tip.width;
  tip.surf_h = (tip.height + 63) / 64 * 64; // headroom for taller tooltips
  tip.dx0 = tip.dx1 = tip.dh = 0;
  tip.surface = wl_compositor_create_surface(compositor);
  // Empty input region: the tooltip never captures the pointer.
  struct wl_region *empty = wl_compositor_create_region(compositor);
  wl_surface_set_input_region(tip.surface, empty);
  wl_region_destroy(empty);
  tip.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, tip.surface, bar->wl_output,
      ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "mangobar-tooltip");
  zwlr_layer_surface_v1_add_listener(tip.layer_surface, &tooltip_listener,
                                     NULL);
  zwlr_layer_surface_v1_set_anchor(tip.layer_surface,
                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
  zwlr_layer_surface_v1_set_margin(tip.layer_surface, tip.top, 0, 0, 0);
  // -1: ignore the bar's exclusive zone, so the margin is measured from the
  // top of the screen and the tooltip sits flush under the bar.
  zwlr_layer_surface_v1_set_exclusive_zone(tip.layer_surface, -1);
  zwlr_layer_surface_v1_set_size(tip.layer_surface, tip.surf_w, tip.surf_h);
  wl_surface_commit(tip.surface);
}

// Moving between modules while a tooltip is up: re-lay it out and redraw in
// the same surface. Only a size/margin change (rare) touches layer state.
static bool tooltip_swap(Bar *bar) {
  if (!tip.surface || !tip.layer_surface || !tip.shown || tip.bar != bar ||
      popup.open || !bar->wl_output)
    return false;
  tooltip_layout(bar);
  uint32_t need_w = (uint32_t)(bar->out_w > 0 ? bar->out_w : 0);
  if (need_w < (uint32_t)tip.ml + tip.width)
    need_w = (uint32_t)tip.ml + tip.width;
  bool resize = need_w != tip.surf_w || tip.height > tip.surf_h;
  zwlr_layer_surface_v1_set_margin(tip.layer_surface, tip.top, 0, 0, 0);
  if (resize) {
    uint32_t nh = (tip.height + 63) / 64 * 64;
    tip.surf_w = need_w;
    tip.surf_h = nh > tip.surf_h ? nh : tip.surf_h;
    zwlr_layer_surface_v1_set_size(tip.layer_surface, tip.surf_w, tip.surf_h);
    tip.cfg_pending = true;
    wl_surface_commit(tip.surface); // configure follows, then it redraws
  }
  if (!tip.cfg_pending)
    tooltip_draw();
  return true;
}

// Called on pointer motion over the bar: tracks the hovered module.
static void tooltip_motion(Bar *bar, double x) {
  char key[64] = "";
  char mod[64] = "";
  char text[512] = "";
  int cx = 0;
  if (bar && !popup.open) {
    for (int i = 0; i < bar->hotspot_count; i++) {
      const Hotspot *h = &bar->hotspots[i];
      if (x >= h->x1 && x < h->x2) {
        snprintf(key, sizeof(key), "%s#%d", h->module, h->tag);
        snprintf(mod, sizeof(mod), "%s", h->module);
        if (tooltip_text(bar, h, text, sizeof(text)))
          cx = (int)((h->x1 + h->x2) / 2);
        else
          key[0] = '\0';
        break;
      }
    }
    if (!key[0]) {
      for (int i = 0; i < bar->tray_hotspot_count; i++) {
        const TrayHotspot *h = &bar->tray_hotspots[i];
        const char *id = tray_item_id(h->item);
        if (x >= h->x1 && x < h->x2 && id && *id) {
          Hotspot th = {.tag = -1};
          snprintf(th.module, sizeof(th.module), "tray");
          snprintf(th.text, sizeof(th.text), "%s", id);
          if (tooltip_text(bar, &th, text, sizeof(text))) {
            snprintf(key, sizeof(key), "tray#%s", id);
            snprintf(mod, sizeof(mod), "tray");
            cx = (int)((h->x1 + h->x2) / 2);
          }
          break;
        }
      }
    }
  }
  if (!key[0]) {
    tooltip_hide();
    return;
  }
  if (tip.bar == bar && !strcmp(tip.key, key)) {
    if (strcmp(tip.text, text) != 0) { // content changed: redraw in place
      snprintf(tip.text, sizeof(tip.text), "%s", text);
      tip.x = cx;
      if (tip.surface && tip.shown)
        tooltip_swap(bar);
    }
    return;
  }
  if (tip.surface && tip.shown && tip.bar == bar) {
    int old_x = tip.x;
    char old_mod[sizeof(tip.module)], old_key[sizeof(tip.key)],
        old_text[sizeof(tip.text)];
    memcpy(old_mod, tip.module, sizeof(old_mod));
    memcpy(old_key, tip.key, sizeof(old_key));
    memcpy(old_text, tip.text, sizeof(old_text));
    tip.x = cx;
    snprintf(tip.module, sizeof(tip.module), "%s", mod);
    snprintf(tip.key, sizeof(tip.key), "%s", key);
    snprintf(tip.text, sizeof(tip.text), "%s", text);
    if (tooltip_swap(bar))
      return;
    tip.x = old_x; // fall back to hide + delayed show
    memcpy(tip.module, old_mod, sizeof(old_mod));
    memcpy(tip.key, old_key, sizeof(old_key));
    memcpy(tip.text, old_text, sizeof(old_text));
  }
  tooltip_hide();
  tip.bar = bar;
  tip.x = cx;
  snprintf(tip.module, sizeof(tip.module), "%s", mod);
  snprintf(tip.key, sizeof(tip.key), "%s", key);
  snprintf(tip.text, sizeof(tip.text), "%s", text);
  tip.since = now_ms();
}

static bool tooltip_pending(void) { return tip.since && !tip.surface; }

static void tooltip_tick(void) {
  if (tooltip_pending() && now_ms() - tip.since >= TOOLTIP_DELAY_MS)
    tooltip_show();
}

// ---------- Pointer input ----------
static void cursor_shape_device_create(void) {
  if (!cursor_shape_manager || !pointer)
    return;
  cursor_shape_device_destroy();
  cursor_shape_device =
      wp_cursor_shape_manager_v1_get_pointer(cursor_shape_manager, pointer);
}

static void cursor_shape_device_destroy(void) {
  if (!cursor_shape_device)
    return;
  wp_cursor_shape_device_v1_destroy(cursor_shape_device);
  cursor_shape_device = NULL;
}

static void wl_pointer_enter(void *data, struct wl_pointer *wl_pointer,
                             uint32_t serial, struct wl_surface *surface,
                             wl_fixed_t surface_x, wl_fixed_t surface_y) {
  pointer_x = wl_fixed_to_double(surface_x);
  pointer_y = wl_fixed_to_double(surface_y);
  if (popup.open) {
    if (surface == popup.surface) {
      popup_pointer = true;
      pointer_on_sub = false;
      popup.outside_since = 0;
      update_menu_hover(pointer_y);
    } else if (popup.sub_open && surface == popup.sub_surface) {
      popup_pointer = true;
      pointer_on_sub = true;
      popup.outside_since = 0;
      update_submenu_hover(pointer_y);
    } else if (popup.grab_surface && surface == popup.grab_surface) {
      // Grab layer: keep the menu open; button handler closes it
      popup_pointer = false;
      pointer_on_sub = false;
      popup.outside_since = 0;
      // Grab coords match the bar (same output origin) for tray hit-testing
      Bar *gb;
      wl_list_for_each(gb, &bar_list, link)
          if (gb->wl_output == popup.output) {
            pointer_bar = gb;
            break;
          }
    } else {
      // Moving to the bar keeps it open; other windows count as outside
      bool is_bar = false;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) if (b->wl_surface == surface) {
        is_bar = true;
        break;
      }
      if (is_bar) {
        popup_pointer = false;
        pointer_on_sub = false;
        popup.outside_since = 0;
      } else {
        menu_close();
      }
    }
  } else {
    popup_pointer = false;
    pointer_on_sub = false;
  }
  Bar *b;
  wl_list_for_each(b, &bar_list, link) if (b->wl_surface == surface) {
    pointer_bar = b;
    break;
  }
  if (cursor_shape_device)
    wp_cursor_shape_device_v1_set_shape(
        cursor_shape_device, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
}

static void wl_pointer_leave(void *data, struct wl_pointer *wl_pointer,
                             uint32_t serial, struct wl_surface *surface) {
  if (popup.open) {
    // Pointer left our surfaces; close after the outside threshold.
    popup.outside_since = now_ms();
    popup_pointer = false;
    pointer_on_sub = false;
  }
  // Scrolling state only makes sense while the pointer is on the bar. Drop
  // any unconsumed distance so re-entering cannot fire stale scroll actions.
  memset(axis_smooth_remainder, 0, sizeof(axis_smooth_remainder));
  frame_has_axis = false;
  axis_stop_mask = 0;
  tooltip_hide();
  if (pointer_bar) {
    pointer_bar->hover_tag = -1;
    pointer_bar->hover_module[0] = '\0';
    pointer_bar->redraw = true;
  }
  pointer_bar = NULL;
}

static void wl_pointer_motion(void *data, struct wl_pointer *wl_pointer,
                              uint32_t time, wl_fixed_t surface_x,
                              wl_fixed_t surface_y) {
  pointer_x = wl_fixed_to_double(surface_x);
  pointer_y = wl_fixed_to_double(surface_y);
  if (pointer_bar) {
    int hover = -1;
    for (int i = 0; i < pointer_bar->hotspot_count; i++) {
      const Hotspot *h = &pointer_bar->hotspots[i];
      if (pointer_x >= h->x1 && pointer_x < h->x2 &&
          strcmp(h->module, "tags") == 0 && h->tag >= 0) {
        hover = h->tag;
        break;
      }
    }
    if (hover != pointer_bar->hover_tag) {
      pointer_bar->hover_tag = hover;
      pointer_bar->redraw = true;
    }
    // Any other module under the pointer, for "#module:hover"
    char hm[64] = "";
    for (int i = 0; i < pointer_bar->hotspot_count; i++) {
      const Hotspot *h = &pointer_bar->hotspots[i];
      if (pointer_x >= h->x1 && pointer_x < h->x2) {
        if (strcmp(h->module, "tags") != 0)
          snprintf(hm, sizeof(hm), "%s", h->module);
        break;
      }
    }
    if (strcmp(hm, pointer_bar->hover_module) != 0) {
      snprintf(pointer_bar->hover_module, sizeof(pointer_bar->hover_module),
               "%s", hm);
      pointer_bar->redraw = true;
    }
  }
  tooltip_motion(popup_pointer ? NULL : pointer_bar, pointer_x);
  if (popup_pointer && pointer_on_sub) {
    update_submenu_hover(pointer_y);
  } else if (popup_pointer) {
    update_menu_hover(pointer_y);
  }
}

static void wl_pointer_button(void *data, struct wl_pointer *wl_pointer,
                              uint32_t serial, uint32_t time, uint32_t button,
                              uint32_t state) {
  if (state != WL_POINTER_BUTTON_STATE_PRESSED)
    return;
  tooltip_hide();
  IPC_LOG("[pointer] button=%u x=%.1f y=%.1f bar=%s popup=%d\n", button,
          pointer_x, pointer_y, pointer_bar ? pointer_bar->name : "-",
          popup.open);
  if (popup.open) {
    if (popup_pointer && pointer_on_sub && popup.sub_open) {
      menu_activate_submenu_row(popup.sub_hover);
    } else if (popup_pointer) {
      menu_activate_row(popup.hover);
    } else {
      menu_close();
      // Right-click a tray item: close old menu, open the new one
      if (pointer_bar && button == BTN_RIGHT)
        tray_right_click(pointer_bar, pointer_x, pointer_y);
    }
    return;
  }
  if (pointer_bar)
    dispatch_pointer_event(pointer_bar, pointer_x, pointer_y, button);
}

static void wl_pointer_axis(void *data, struct wl_pointer *wl_pointer,
                            uint32_t time, uint32_t axis, wl_fixed_t value) {
  if (axis < 2) {
    axis_value[axis] += value;
    frame_has_axis = true;
  }
}

static void wl_pointer_axis_discrete(void *data, struct wl_pointer *wl_pointer,
                                     uint32_t axis, int32_t discrete) {
  // discrete sign is the scroll direction (positive = down/right)
  if (axis < 2)
    axis_steps[axis] += discrete;
}

static void wl_pointer_frame(void *data, struct wl_pointer *wl_pointer) {
  // Axis events can arrive after the pointer left the bar. They do not belong
  // to a hotspot, so discard this frame without contaminating a later one.
  if (!pointer_bar) {
    memset(axis_steps, 0, sizeof(axis_steps));
    memset(axis_value, 0, sizeof(axis_value));
    frame_has_axis = false;
    axis_stop_mask = 0;
    return;
  }

  // Only frames that actually carried axis events may touch the smooth
  // remainder; motion, button and enter frames must not drain it.
  bool has_axis = frame_has_axis;
  frame_has_axis = false;

  double threshold = smooth_scroll_threshold_at(pointer_bar, pointer_x);

  for (int a = 0; a < 2; a++) {
    int steps = axis_steps[a];
    int n = 0;
    int dir = 0; // -1=up/left, 1=down/right

    // Mouse wheels supply a discrete count alongside their continuous value.
    // Prefer that exact count and do not fold its companion value into the
    // smooth-scroll remainder.
    if (steps != 0) {
      dir = steps < 0 ? -1 : 1;
      n = abs(steps);
    } else if (has_axis) {
      axis_smooth_remainder[a] += wl_fixed_to_double(axis_value[a]);
      double remainder = axis_smooth_remainder[a];
      if (remainder != 0.0) {
        dir = remainder < 0.0 ? -1 : 1;
        n = (int)(fabs(remainder) / threshold);
      }
    }

    // Limit a single Wayland frame, but retain any additional distance for
    // subsequent frames instead of dropping it.
    if (n > 4)
      n = 4;
    if (has_axis && steps == 0 && n > 0)
      axis_smooth_remainder[a] -=
          dir * n * threshold;

    if (pointer_bar && n > 0 && dir != 0) {
      for (int i = 0; i < n; i++) {
        uint32_t btn = (a == 0) ? (dir < 0 ? 4 : 5) : (dir < 0 ? 6 : 7);
        dispatch_pointer_event(pointer_bar, pointer_x, pointer_y, btn);
      }
    }

    // axis_* values describe only this wl_pointer.frame. The smooth remainder
    // above is intentionally persistent and is consumed one threshold at a
    // time.
    axis_steps[a] = 0;
    axis_value[a] = 0;
  }

  // The compositor reports the end of a continuous gesture (e.g. fingers
  // lifted) with axis_stop, which arrives before this frame. Drop whatever
  // distance the last frame could not consume; it must not fire stale scrolls
  // after the gesture is over.
  for (int a = 0; a < 2; a++)
    if (axis_stop_mask & (1u << a))
      axis_smooth_remainder[a] = 0.0;
  axis_stop_mask = 0;
}

static void wl_pointer_axis_source(void *data, struct wl_pointer *wl_pointer,
                                   uint32_t axis_source) {
}

static void wl_pointer_axis_stop(void *data, struct wl_pointer *wl_pointer,
                                 uint32_t time, uint32_t axis) {
  if (axis < 2)
    axis_stop_mask |= 1u << axis;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = wl_pointer_enter,
    .leave = wl_pointer_leave,
    .motion = wl_pointer_motion,
    .button = wl_pointer_button,
    .axis = wl_pointer_axis,
    .frame = wl_pointer_frame,
    .axis_source = wl_pointer_axis_source,
    .axis_stop = wl_pointer_axis_stop,
    .axis_discrete = wl_pointer_axis_discrete,
};

// ---------- Touch input ----------
#define TOUCH_TAP_SLOP 16.0

static Bar *bar_for_surface(struct wl_surface *surface) {
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) if (bar->wl_surface == surface)
      return bar;
  return NULL;
}

static TouchTarget touch_target_at(struct wl_surface *surface, Bar **bar) {
  *bar = NULL;
  if (!surface)
    return TOUCH_TARGET_NONE;
  if (popup.open) {
    if (surface == popup.surface)
      return TOUCH_TARGET_MENU;
    if (popup.sub_open && surface == popup.sub_surface)
      return TOUCH_TARGET_SUBMENU;
    if (surface == popup.grab_surface)
      return TOUCH_TARGET_GRAB;
  }
  *bar = bar_for_surface(surface);
  return *bar ? TOUCH_TARGET_BAR : TOUCH_TARGET_NONE;
}

static void touch_activate_tap(void) {
  switch (touch_state.target) {
  case TOUCH_TARGET_BAR:
    // A tap while a tray menu is open dismisses it, matching a left click.
    if (touch_state.dismiss_menu || popup.open)
      menu_close();
    else if (touch_state.bar)
      dispatch_pointer_event(touch_state.bar, touch_state.last_x,
                             touch_state.last_y, BTN_LEFT);
    break;
  case TOUCH_TARGET_MENU:
    if (popup.open && touch_state.surface == popup.surface) {
      update_menu_hover(touch_state.last_y);
      if (popup.hover >= 0)
        menu_activate_row(popup.hover);
    }
    break;
  case TOUCH_TARGET_SUBMENU:
    if (popup.open && popup.sub_open &&
        touch_state.surface == popup.sub_surface) {
      update_submenu_hover(touch_state.last_y);
      if (popup.sub_hover >= 0)
        menu_activate_submenu_row(popup.sub_hover);
    }
    break;
  case TOUCH_TARGET_GRAB:
    if (popup.open)
      menu_close();
    break;
  case TOUCH_TARGET_NONE:
    break;
  }
}

static void wl_touch_down(void *data, struct wl_touch *wl_touch,
                          uint32_t serial, uint32_t time,
                          struct wl_surface *surface, int32_t id,
                          wl_fixed_t surface_x, wl_fixed_t surface_y) {
  if (touch_state.active) {
    IPC_LOG("[touch] down id=%d ignored while id=%d is active\n", id,
            touch_state.id);
    return;
  }
  double x = wl_fixed_to_double(surface_x);
  double y = wl_fixed_to_double(surface_y);
  Bar *bar = NULL;
  TouchTarget target = touch_target_at(surface, &bar);
  touch_state.active = true;
  touch_state.id = id;
  touch_state.surface = surface;
  touch_state.bar = bar;
  touch_state.target = target;
  touch_state.down_x = touch_state.last_x = x;
  touch_state.down_y = touch_state.last_y = y;
  touch_state.dismiss_menu = target == TOUCH_TARGET_BAR && popup.open;
  touch_state.moved = false;
  IPC_LOG("[touch] down id=%d x=%.1f y=%.1f bar=%s target=%d\n", id, x, y,
          bar ? bar->name : "-", target);
  if (target == TOUCH_TARGET_MENU)
    update_menu_hover(y);
  else if (target == TOUCH_TARGET_SUBMENU)
    update_submenu_hover(y);
}

static void wl_touch_up(void *data, struct wl_touch *wl_touch,
                        uint32_t serial, uint32_t time, int32_t id) {
  if (!touch_state.active || touch_state.id != id)
    return;
  IPC_LOG("[touch] up id=%d x=%.1f y=%.1f target=%d moved=%d\n", id,
          touch_state.last_x, touch_state.last_y, touch_state.target,
          touch_state.moved);
  if (!touch_state.moved)
    touch_activate_tap();
  touch_state_reset();
}

static void wl_touch_motion(void *data, struct wl_touch *wl_touch,
                            uint32_t time, int32_t id, wl_fixed_t surface_x,
                            wl_fixed_t surface_y) {
  if (!touch_state.active || touch_state.id != id)
    return;
  double x = wl_fixed_to_double(surface_x);
  double y = wl_fixed_to_double(surface_y);
  double dx = x - touch_state.down_x;
  double dy = y - touch_state.down_y;
  touch_state.last_x = x;
  touch_state.last_y = y;
  if (dx * dx + dy * dy > TOUCH_TAP_SLOP * TOUCH_TAP_SLOP) {
    touch_state.moved = true;
    return;
  }
  if (touch_state.target == TOUCH_TARGET_MENU)
    update_menu_hover(y);
  else if (touch_state.target == TOUCH_TARGET_SUBMENU)
    update_submenu_hover(y);
}

static void wl_touch_frame(void *data, struct wl_touch *wl_touch) {
}

static void wl_touch_cancel(void *data, struct wl_touch *wl_touch) {
  if (touch_state.active)
    IPC_LOG("[touch] cancel id=%d target=%d\n", touch_state.id,
            touch_state.target);
  touch_state_reset();
}

static void wl_touch_shape(void *data, struct wl_touch *wl_touch, int32_t id,
                           wl_fixed_t major, wl_fixed_t minor) {
}

static void wl_touch_orientation(void *data, struct wl_touch *wl_touch,
                                 int32_t id, wl_fixed_t orientation) {
}

static const struct wl_touch_listener touch_listener = {
    .down = wl_touch_down,
    .up = wl_touch_up,
    .motion = wl_touch_motion,
    .frame = wl_touch_frame,
    .cancel = wl_touch_cancel,
    .shape = wl_touch_shape,
    .orientation = wl_touch_orientation,
};

// ---------- System info (CPU / mem / backlight / volume / time) ----------
static unsigned long long cpu_prev_total, cpu_prev_idle;

// Re-read a small procfs file through a persistent fd (no fopen/FILE malloc).
static ssize_t proc_read(int *fd, const char *path, char *buf, size_t n) {
  if (*fd < 0 && (*fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
    return -1;
  ssize_t r = pread(*fd, buf, n - 1, 0);
  if (r < 0) {
    close(*fd);
    *fd = -1;
    return -1;
  }
  buf[r] = '\0';
  return r;
}
static uint64_t last_cpu_ms;

static void update_brightness() {
  if (!(g_used & USE_BACKLIGHT))
    return;
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    if (!bar->profile || !bar->rt)
      continue;
    ProfileRuntime *rt = bar->rt;
    const MangoConfig *cfg = &bar->profile->config;
    if (!rt->brightness_dev_init) {
      rt->brightness_dev_init = true;
      if (cfg->brightness_dev[0]) {
        snprintf(rt->brightness_dev, sizeof(rt->brightness_dev), "%.63s",
                 cfg->brightness_dev);
      } else {
        DIR *d = opendir("/sys/class/backlight");
        if (d) {
          struct dirent *e;
          while ((e = readdir(d))) {
            if (e->d_name[0] == '.')
              continue;
            char mb[512];
            snprintf(mb, sizeof(mb), "/sys/class/backlight/%s/max_brightness",
                     e->d_name);
            struct stat st;
            if (stat(mb, &st) == 0) {
              snprintf(rt->brightness_dev, sizeof(rt->brightness_dev),
                       "%.63s", e->d_name);
              break;
            }
          }
          closedir(d);
        }
      }
    }
    if (!rt->brightness_dev[0])
      continue;
    char p[256], mp[256];
    snprintf(p, sizeof(p), "/sys/class/backlight/%s/brightness",
             rt->brightness_dev);
    snprintf(mp, sizeof(mp), "/sys/class/backlight/%s/max_brightness",
             rt->brightness_dev);
    long b = 0, mb = 0;
    FILE *f = fopen(p, "r");
    if (f) {
      if (fscanf(f, "%ld", &b) != 1)
        b = 0;
      fclose(f);
    }
    FILE *f2 = fopen(mp, "r");
    if (f2) {
      if (fscanf(f2, "%ld", &mb) != 1)
        mb = 0;
      fclose(f2);
    }
    // Round to nearest: truncating shows 29% for e.g. 76/255
    bar->brightness_pct = mb ? (int)lround((double)b * 100 / mb) : 0;
  }
}

static void update_network(void);

// Create the udev monitor for backlight and network changes (called once).
static void udev_init(void) {
  if (g_udev)
    return;
  g_udev = udev_new();
  if (!g_udev)
    return;
  g_udev_mon = udev_monitor_new_from_netlink(g_udev, "udev");
  if (!g_udev_mon) {
    udev_unref(g_udev);
    g_udev = NULL;
    return;
  }
  udev_monitor_filter_add_match_subsystem_devtype(g_udev_mon, "backlight",
                                                  NULL);
  udev_monitor_filter_add_match_subsystem_devtype(g_udev_mon, "net", NULL);
  udev_monitor_enable_receiving(g_udev_mon);
  g_udev_fd = udev_monitor_get_fd(g_udev_mon);
}

// Handle a uevent: backlight changes mark the module dirty, network changes
// re-detect the active interface and redraw right away.
static void udev_dispatch(void) {
  if (!g_udev_mon)
    return;
  struct udev_device *dev = udev_monitor_receive_device(g_udev_mon);
  if (!dev)
    return;
  const char *action = udev_device_get_action(dev);
  const char *sysname = udev_device_get_sysname(dev);
  const char *subsys = udev_device_get_subsystem(dev);
  if (subsys && strcmp(subsys, "net") == 0) {
    update_network();
    Bar *b;
    wl_list_for_each(b, &bar_list, link) b->redraw = true;
  } else if (action && strcmp(action, "change") == 0 && sysname) {
    for (size_t i = 0; i < g_config_set.count; i++) {
      const MangoConfig *cfg = &g_config_set.profiles[i].config;
      if (!cfg->brightness_dev[0] ||
          strcmp(sysname, cfg->brightness_dev) == 0) {
        brightness_dirty = true;
        break;
      }
    }
  }
  udev_device_unref(dev);
}

// Network interface kind, mirroring the state classes exposed to CSS.
enum {
  NET_KIND_UNKNOWN = 0,
  NET_KIND_ETHERNET = 1,
  NET_KIND_WIFI = 2,
};

// True when the link is up (carrier present and the interface is running).
static bool iface_operstate_up(const char *ifn) {
  char p[512], st[16];
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/operstate", ifn);
  FILE *f = fopen(p, "r");
  if (!f)
    return false;
  bool up = fscanf(f, "%15s", st) == 1 && strcmp(st, "up") == 0;
  fclose(f);
  return up;
}

// Wireless interfaces expose a "wireless" (or "phy80211") sysfs node; fall
// back to the usual predictable interface-name prefixes when sysfs is absent.
static bool iface_is_wireless(const char *ifn) {
  char p[512];
  struct stat sb;
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/wireless", ifn);
  if (stat(p, &sb) == 0)
    return true;
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/phy80211", ifn);
  if (stat(p, &sb) == 0)
    return true;
  return strncmp(ifn, "wl", 2) == 0 || strstr(ifn, "wlan") ||
         strstr(ifn, "wifi");
}

// Read the SSID and signal level (dBm) of an associated wireless interface via
// the legacy wireless extensions ioctls. Leaves the SSID empty and *dbm at 0
// on wired links or when the driver has no WEXT support.
static void iface_wifi_info(const char *ifn, char *ssid, size_t ssidsz,
                            int *dbm) {
  if (ssid && ssidsz)
    ssid[0] = '\0';
  if (dbm)
    *dbm = 0;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return;
  struct iwreq wrq;

  if (ssid && ssidsz) {
    memset(&wrq, 0, sizeof(wrq));
    snprintf(wrq.ifr_ifrn.ifrn_name, sizeof(wrq.ifr_ifrn.ifrn_name), "%s", ifn);
    char buf[IW_ESSID_MAX_SIZE + 1];
    memset(buf, 0, sizeof(buf));
    wrq.u.essid.pointer = buf;
    wrq.u.essid.length = IW_ESSID_MAX_SIZE;
    wrq.u.essid.flags = 0;
    if (ioctl(fd, SIOCGIWESSID, &wrq) == 0) {
      size_t n = wrq.u.essid.length;
      if (n >= sizeof(buf))
        n = sizeof(buf) - 1;
      buf[n] = '\0';
      snprintf(ssid, ssidsz, "%s", buf);
    }
  }

  if (dbm) {
    memset(&wrq, 0, sizeof(wrq));
    snprintf(wrq.ifr_ifrn.ifrn_name, sizeof(wrq.ifr_ifrn.ifrn_name), "%s", ifn);
    struct iw_statistics stats;
    memset(&stats, 0, sizeof(stats));
    wrq.u.data.pointer = &stats;
    wrq.u.data.length = sizeof(stats);
    if (ioctl(fd, SIOCGIWSTATS, &wrq) == 0) {
      if (stats.qual.updated & IW_QUAL_DBM)
        *dbm = (signed char)stats.qual.level;
      else if ((signed char)stats.qual.level < 0)
        // Level not flagged as dBm but is negative, so treat it as dBm.
        *dbm = (signed char)stats.qual.level;
      else
        // Quality-only drivers: map the 0-100 quality onto -100..-50 dBm.
        *dbm = -100 + stats.qual.qual / 2;
    }
  }
  close(fd);
}

// IPv4 address currently assigned to the interface, as a dotted quad
// (e.g. 192.168.1.10). Empty string when the interface has no IPv4 address.
static void iface_ipaddr(const char *ifn, char *out, size_t outsz) {
  if (out && outsz)
    out[0] = '\0';
  if (!ifn || !*ifn || !out || !outsz)
    return;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return;
  struct ifreq ifr;
  memset(&ifr, 0, sizeof(ifr));
  snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifn);
  if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
    const struct sockaddr_in *sin = (const struct sockaddr_in *)&ifr.ifr_addr;
    if (inet_ntop(AF_INET, &sin->sin_addr, out, outsz) == NULL)
      out[0] = '\0';
  }
  close(fd);
}

// Detect the interface currently carrying traffic. Prefer the default-route
// interface with the lowest metric (so ethernet wins over wifi when both are
// plugged in), then any other interface that is up. Re-run on every poll so a
// link change (e.g. unplugging ethernet in favor of wifi) is picked up.
static void detect_active_iface(char *out, size_t outsz, int *kind) {
  char best[64] = "";
  long best_metric = -1;

  FILE *f = fopen("/proc/net/route", "r");
  if (f) {
    char line[256];
    if (fgets(line, sizeof(line), f) == NULL)
      line[0] = '\0'; // header; bail out of the loop below
    while (fgets(line, sizeof(line), f)) {
      char ifn[64], dst[16];
      long metric;
      // Columns: Iface Destination Gateway Flags RefCnt Use Metric Mask ...
      // A default route means the interface is the one carrying traffic.
      if (sscanf(line, "%63s %15s %*s %*s %*s %*s %ld", ifn, dst, &metric) ==
              3 &&
          strcmp(dst, "00000000") == 0 &&
          (best_metric < 0 || metric < best_metric)) {
        best_metric = metric;
        snprintf(best, sizeof(best), "%.63s", ifn);
      }
    }
    fclose(f);
  }

  if (!best[0]) {
    DIR *d = opendir("/sys/class/net");
    if (d) {
      struct dirent *e;
      while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strcmp(e->d_name, "lo") == 0)
          continue;
        if (!iface_operstate_up(e->d_name))
          continue;
        snprintf(best, sizeof(best), "%.63s", e->d_name);
        break;
      }
      closedir(d);
    }
  }

  if (best[0]) {
    snprintf(out, outsz, "%s", best);
    *kind = iface_is_wireless(best) ? NET_KIND_WIFI : NET_KIND_ETHERNET;
  } else {
    out[0] = '\0';
    *kind = NET_KIND_UNKNOWN;
  }
}

// True when any network format (or the tooltip) uses {up}/{down}.
static bool net_wants_speed(bool bar_only) {
  const MangoTooltipFormat *tf = bar_only ? NULL : tooltip_cfg("network");
  const char *f[] = {g_cfg.network_format, g_cfg.network_format_wifi,
                     g_cfg.network_format_ethernet,
                     g_cfg.network_format_disconnected,
                     tf && tf->fmt[0] ? tf->fmt : ""};
  for (size_t i = 0; i < LENGTH(f); i++)
    if (strstr(f[i], "{up}") || strstr(f[i], "{down}"))
      return true;
  return false;
}

// Network: active interface name + link state + optional speed
static void update_network(void) {
  if (!(g_used & USE_NET))
    return;
  char ifname[64];
  int kind = NET_KIND_UNKNOWN;
  detect_active_iface(ifname, sizeof(ifname), &kind);
  bool up = ifname[0] != '\0';

  // SSID / signal strength are only meaningful for an associated wireless
  // link; both stay empty/-1 otherwise.
  char ssid[64] = "";
  int dbm = 0;
  if (up && kind == NET_KIND_WIFI)
    iface_wifi_info(ifname, ssid, sizeof(ssid), &dbm);

  // Internal IPv4 address of the active interface (empty when unaddressed).
  char ipaddr[64] = "";
  if (up)
    iface_ipaddr(ifname, ipaddr, sizeof(ipaddr));

  // Smooth the instantaneous RSSI so the icon does not flap between adjacent
  // levels; phones average the reading in much the same way.
  static int smooth_dbm;
  static char smooth_if[64];
  bool signal_valid = dbm != 0;
  if (signal_valid) {
    if (strcmp(smooth_if, ifname) != 0)
      smooth_dbm = dbm;
    else
      smooth_dbm += (dbm - smooth_dbm) / 3;
    snprintf(smooth_if, sizeof(smooth_if), "%s", ifname);
  } else {
    smooth_if[0] = '\0';
  }

  Bar *b;
  bool need_speed = net_wants_speed(false);
  g_net_bar_speed = net_wants_speed(true);
  int nai = alt_index("network");
  wl_list_for_each(b, &bar_list, link) {
    if (nai >= 0 && b->alt_on[nai])
      need_speed = true;
    snprintf(b->net_ifname, sizeof(b->net_ifname), "%s", ifname);
    snprintf(b->net_ipaddr, sizeof(b->net_ipaddr), "%s", ipaddr);
    snprintf(b->net_ssid, sizeof(b->net_ssid), "%s", ssid);
    b->net_up = up;
    b->net_kind = kind;
    b->net_signal_valid = signal_valid;
    b->net_dbm = smooth_dbm;
  }
  if (!ifname[0]) {
    wl_list_for_each(b, &bar_list, link) b->net_rx_kbps = b->net_tx_kbps = 0;
    return;
  }
  if (!need_speed)
    return;

  // Read rx/tx bytes from /proc/net/dev and compute delta speed
  static uint64_t prev_rx, prev_tx;
  static char prev_ifname[64];
  static double last_sec;
  uint64_t rx = 0, tx = 0;
  FILE *f = fopen("/proc/net/dev", "r");
  if (f) {
    char line[512];
    if (fgets(line, sizeof(line), f) == NULL ||
        fgets(line, sizeof(line), f) == NULL)
      line[0] = '\0'; // two header lines
    while (fgets(line, sizeof(line), f)) {
      char ifn[64];
      unsigned long long r, t;
      if (sscanf(line, "%31[^:]: %llu %*u %*u %*u %*u %*u %*u %*u %llu",
                 ifn, &r, &t) == 3 && strcmp(ifn, ifname) == 0) {
        rx = (uint64_t)r;
        tx = (uint64_t)t;
        break;
      }
    }
    fclose(f);
  }

  double now = (double)now_ms() / 1000.0;
  if (prev_ifname[0] && strcmp(prev_ifname, ifname) == 0 && last_sec > 0) {
    double dt = now - last_sec;
    if (dt >= 0.5) {
      double rx_kbps = (double)(rx - prev_rx) / dt / 1024.0;
      double tx_kbps = (double)(tx - prev_tx) / dt / 1024.0;
      wl_list_for_each(b, &bar_list, link) {
        b->net_rx_kbps = rx_kbps;
        b->net_tx_kbps = tx_kbps;
      }
    }
  }
  prev_rx = rx;
  prev_tx = tx;
  snprintf(prev_ifname, sizeof(prev_ifname), "%s", ifname);
  last_sec = now;
}

// ---------- WirePlumber (native API) ----------

static void wpa_notify(void) {
  if (wpa_event_fd >= 0) {
    uint64_t one = 1;
    ssize_t wr = write(wpa_event_fd, &one, sizeof(one));
    (void)wr;
  }
}

static gboolean wpa_get_volume(guint id, double *vol, gboolean *mute) {
  GVariant *v = NULL;
  *vol = 0;
  *mute = FALSE;
  g_signal_emit_by_name(wpa_mixer, "get-volume", id, &v);
  if (!v)
    return FALSE;
  g_variant_lookup(v, "volume", "d", vol);
  g_variant_lookup(v, "mute", "b", mute);
  g_variant_unref(v);
  return TRUE;
}

// Map a port/route name or a device form-factor/icon-name to a WPA_KIND_*.
// e.g. "analog-output-headphones", "headset-output", "audio-headphones",
// "speaker-output", "analog-output-speaker", "headphone", "hifi".
static int wpa_classify(const char *s) {
  if (!s || !*s)
    return WPA_KIND_OTHER;
  if (strcasestr(s, "headphone") || strcasestr(s, "headset") ||
      strcasestr(s, "earphone") || strcasestr(s, "earbud") ||
      strcasestr(s, "hands-free") || strcasestr(s, "handsfree"))
    return WPA_KIND_HEADPHONE;
  if (strcasestr(s, "speaker") || strcasestr(s, "hifi"))
    return WPA_KIND_SPEAKER;
  return WPA_KIND_OTHER;
}

// The active output port of the sink's device (what `audio.nu`-style port
// switching changes): look up the node's device, read its "Route" param and
// pick the entry whose "device" index is the node's card.profile.device.
static int wpa_route_kind(WpPipewireObject *node) {
  const char *dev_s = wp_pipewire_object_get_property(node, "device.id");
  const char *cpd_s = wp_pipewire_object_get_property(node, "card.profile.device");
  if (!dev_s || !cpd_s)
    return WPA_KIND_OTHER;
  guint dev_id = (guint)strtoul(dev_s, NULL, 10);
  gint32 cpd = (gint32)strtol(cpd_s, NULL, 10);
  WpDevice *dev = wp_object_manager_lookup(
      wpa_om, WP_TYPE_DEVICE, WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u",
      dev_id, NULL);
  if (!dev)
    return WPA_KIND_OTHER;
  int kind = WPA_KIND_OTHER;
  WpIterator *it = wp_pipewire_object_enum_params_sync(
      WP_PIPEWIRE_OBJECT(dev), "Route", NULL);
  if (it) {
    GValue v = G_VALUE_INIT;
    while (wp_iterator_next(it, &v)) {
      WpSpaPod *pod = g_value_get_boxed(&v);
      const char *idn = NULL, *name = NULL;
      gint32 d = -1;
      if (pod && wp_spa_pod_get_object(pod, &idn, "device", "i", &d, "name",
                                       "s", &name, NULL) &&
          d == cpd && name && !strcasestr(name, "input")) {
        int k = wpa_classify(name);
        if (k != WPA_KIND_OTHER)
          kind = k;
      }
      g_value_unset(&v);
    }
    wp_iterator_unref(it);
  }
  g_object_unref(dev);
  return kind;
}

// Flag the module as disconnected/unavailable and wake the main loop.
static void wpa_set_unavailable(void) {
  atomic_store(&wpa_pct, -1);
  atomic_store(&wpa_muted, -1);
  atomic_store(&wpa_sink_bt, 0);
  atomic_store(&wpa_sink_kind, WPA_KIND_OTHER);
  atomic_store(&wpa_available, false);
  atomic_store(&wpa_dirty, true);
  wpa_notify();
}

static void wpa_schedule_recover(void);

// Re-read the default sink's volume, mute state, bluetooth-ness and device
// class (headphone/speaker).
static void wpa_refresh(void) {
  if (!wpa_mixer || !wpa_defnodes)
    return;
  guint id = G_MAXUINT32;
  g_signal_emit_by_name(wpa_defnodes, "get-default-node", "Audio/Sink", &id);
  double vol;
  gboolean mute;
  if (id == 0 || id == G_MAXUINT32 || !wpa_get_volume(id, &vol, &mute)) {
    // No default sink (or its volume is unreadable): report "disconnected".
    wpa_node_id = G_MAXUINT32;
    wpa_set_unavailable();
    // WirePlumber may have restarted without the PipeWire connection ever
    // dropping, so nothing else would wake us up again: keep retrying.
    wpa_schedule_recover();
    return;
  }
  wpa_node_id = id;
  wpa_recover_tries = 0;
  int bt = 0, kind = WPA_KIND_OTHER;
  WpNode *node = wp_object_manager_lookup(
      wpa_om, WP_TYPE_NODE, WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u", id,
      NULL);
  if (node) {
    WpPipewireObject *po = WP_PIPEWIRE_OBJECT(node);
    const char *api = wp_pipewire_object_get_property(po, "device.api");
    const char *name = wp_pipewire_object_get_property(po, "node.name");
    if ((api && strstr(api, "bluez")) || (name && strstr(name, "bluez")))
      bt = 1;
    // Active port first (headphone jack vs speaker on the same sink), then
    // the device's form factor / icon name.
    kind = wpa_route_kind(po);
    if (kind == WPA_KIND_OTHER)
      kind = wpa_classify(wp_pipewire_object_get_property(po, "device.form-factor"));
    if (kind == WPA_KIND_OTHER)
      kind = wpa_classify(wp_pipewire_object_get_property(po, "device.icon-name"));
    g_object_unref(node);
  }
  int pct = (int)lround(vol * 100.0);
  atomic_store(&wpa_pct, pct < 0 ? 0 : pct);
  atomic_store(&wpa_muted, mute ? 1 : 0);
  atomic_store(&wpa_sink_bt, bt);
  atomic_store(&wpa_sink_kind, kind);
  atomic_store(&wpa_available, true);
  atomic_store(&wpa_dirty, true);
  IPC_LOG("[wireplumber] sink pct=%d muted=%d bt=%d kind=%d\n", pct, (int)mute,
          bt, kind);
  wpa_notify();
}

static void wpa_changed_cb(gpointer obj, guint id, gpointer data) {
  wpa_refresh();
}

static void wpa_om_changed_cb(WpObjectManager *om, gpointer data) {
  wpa_refresh();
}

// A device's active route (e.g. headphones plugged in) changed.
static void wpa_params_changed_cb(WpPipewireObject *obj, const gchar *id,
                                  gpointer data) {
  if (id && strcmp(id, "Route") == 0)
    wpa_refresh();
}

static void wpa_object_added_cb(WpObjectManager *om, gpointer obj,
                                gpointer data) {
  if (WP_IS_DEVICE(obj))
    g_signal_connect(obj, "params-changed", G_CALLBACK(wpa_params_changed_cb),
                     NULL);
}

static void wpa_activated_cb(GObject *o, GAsyncResult *res, gpointer data) {
  GError *err = NULL;
  if (!wp_object_activate_finish(WP_OBJECT(o), res, &err)) {
    IPC_LOG("[wireplumber] activate failed: %s\n", err ? err->message : "?");
    g_clear_error(&err);
    wpa_schedule_recover();
    return;
  }
  if (--wpa_pending > 0)
    return;
  g_signal_connect(wpa_mixer, "changed", G_CALLBACK(wpa_changed_cb), NULL);
  g_signal_connect(wpa_defnodes, "changed", G_CALLBACK(wpa_changed_cb), NULL);
  g_signal_connect(wpa_om, "objects-changed", G_CALLBACK(wpa_om_changed_cb),
                   NULL);
  g_signal_connect(wpa_om, "object-added", G_CALLBACK(wpa_object_added_cb),
                   NULL);
  wp_core_install_object_manager(wpa_core, wpa_om);
  wpa_refresh();
}

static void wpa_loaded_cb(GObject *o, GAsyncResult *res, gpointer data) {
  GError *err = NULL;
  if (!wp_core_load_component_finish(WP_CORE(o), res, &err)) {
    IPC_LOG("[wireplumber] load failed: %s\n", err ? err->message : "?");
    g_clear_error(&err);
    wpa_schedule_recover();
    return;
  }
  if (--wpa_pending > 0)
    return;
  wpa_mixer = wp_plugin_find(wpa_core, "mixer-api");
  wpa_defnodes = wp_plugin_find(wpa_core, "default-nodes-api");
  if (!wpa_mixer || !wpa_defnodes) {
    wpa_schedule_recover();
    return;
  }
  g_object_set(wpa_mixer, "scale", 1, NULL); // cubic, like wpctl/pavucontrol
  wpa_pending = 2;
  wp_object_activate(WP_OBJECT(wpa_mixer), WP_PLUGIN_FEATURE_ENABLED, NULL,
                     wpa_activated_cb, NULL);
  wp_object_activate(WP_OBJECT(wpa_defnodes), WP_PLUGIN_FEATURE_ENABLED, NULL,
                     wpa_activated_cb, NULL);
}

static void wpa_setup(void);
static void wpa_teardown(void);

// Timeouts must be attached to wpa_ctx: g_timeout_add_seconds() would use the
// default main context, which nothing iterates, so they would never fire.
static guint wpa_add_timeout(guint ms, GSourceFunc fn) {
  GSource *src = g_timeout_source_new(ms);
  g_source_set_callback(src, fn, NULL, NULL);
  guint id = g_source_attach(src, wpa_ctx);
  g_source_unref(src);
  return id;
}

static gboolean wpa_reconnect_cb(gpointer data) {
  wpa_reconnect_src = 0;
  wpa_teardown();
  wpa_setup();
  return G_SOURCE_REMOVE;
}

static void wpa_schedule_reconnect(guint ms) {
  if (!wpa_reconnect_src)
    wpa_reconnect_src = wpa_add_timeout(ms, wpa_reconnect_cb);
}

// While there is no default sink: re-read every second, and rebuild the whole
// connection after a few failed tries (the plugins can be left bound to
// objects that died with the old WirePlumber).
static gboolean wpa_recover_cb(gpointer data) {
  wpa_recover_src = 0;
  if (atomic_load(&wpa_available)) {
    wpa_recover_tries = 0;
    return G_SOURCE_REMOVE;
  }
  if (++wpa_recover_tries >= 5) {
    wpa_recover_tries = 0;
    IPC_LOG("[wireplumber] no default sink, reconnecting\n");
    if (!wpa_reconnect_src)
      wpa_reconnect_cb(NULL);
    return G_SOURCE_REMOVE;
  }
  wpa_refresh(); // re-arms itself while still unavailable
  if (!atomic_load(&wpa_available))
    wpa_schedule_recover();
  return G_SOURCE_REMOVE;
}

static void wpa_schedule_recover(void) {
  if (!wpa_recover_src)
    wpa_recover_src = wpa_add_timeout(1000, wpa_recover_cb);
}

static void wpa_connected_cb(WpCore *core, gpointer data) {
  wpa_pending = 2;
  wp_core_load_component(core, "libwireplumber-module-default-nodes-api",
                         "module", NULL, "default-nodes-api", NULL,
                         wpa_loaded_cb, NULL);
  wp_core_load_component(core, "libwireplumber-module-mixer-api", "module",
                         NULL, "mixer-api", NULL, wpa_loaded_cb, NULL);
}

// Server went away (restart): drop everything and retry shortly.
static void wpa_disconnected_cb(WpCore *core, gpointer data) {
  IPC_LOG("[wireplumber] disconnected\n");
  wpa_set_unavailable();
  wpa_schedule_reconnect(2000);
}

static void wpa_setup(void) {
  wpa_core = wp_core_new(wpa_ctx, NULL, NULL);
  wpa_om = wp_object_manager_new();
  wp_object_manager_add_interest(wpa_om, WP_TYPE_NODE,
                                 WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY,
                                 "media.class", "=s", "Audio/Sink", NULL);
  // Devices are tracked for their "Route" param (active port: headphones vs
  // speaker), which needs the full pipewire-object features.
  wp_object_manager_add_interest(wpa_om, WP_TYPE_DEVICE, NULL);
  // The "default" metadata object holds default.configured.audio.sink, which
  // "@switch" writes to make a newly selected sink the default.
  wp_object_manager_add_interest(wpa_om, WP_TYPE_METADATA,
                                 WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY,
                                 "metadata.name", "=s", "default", NULL);
  wp_object_manager_request_object_features(
      wpa_om, WP_TYPE_GLOBAL_PROXY, WP_PIPEWIRE_OBJECT_FEATURES_MINIMAL);
  wp_object_manager_request_object_features(
      wpa_om, WP_TYPE_DEVICE, WP_PIPEWIRE_OBJECT_FEATURES_ALL);
  wp_object_manager_request_object_features(wpa_om, WP_TYPE_METADATA,
                                            WP_OBJECT_FEATURES_ALL);
  g_signal_connect(wpa_core, "connected", G_CALLBACK(wpa_connected_cb), NULL);
  g_signal_connect(wpa_core, "disconnected", G_CALLBACK(wpa_disconnected_cb),
                   NULL);
  if (!wp_core_connect(wpa_core))
    wpa_schedule_reconnect(2000);
}

static void wpa_teardown(void) {
  if (wpa_core) {
    g_signal_handlers_disconnect_by_data(wpa_core, NULL);
    wp_core_disconnect(wpa_core);
  }
  g_clear_object(&wpa_mixer);
  g_clear_object(&wpa_defnodes);
  g_clear_object(&wpa_om);
  g_clear_object(&wpa_core);
  wpa_node_id = G_MAXUINT32;
  wpa_pending = 0;
}

static void *wpa_thread_fn(void *arg) {
  g_main_context_push_thread_default(wpa_ctx);
  wpa_setup();
  g_main_loop_run(wpa_loop);
  wpa_teardown();
  g_main_context_pop_thread_default(wpa_ctx);
  return NULL;
}

typedef struct {
  int direction; // +1 = up, -1 = down
  double step;
  double max_pct;
} WpaScrollRequest;

// Runs on wpa_thread.
static gboolean wpa_scroll_cb(gpointer data) {
  WpaScrollRequest *req = data;
  double vol;
  gboolean mute;
  if (wpa_mixer && wpa_node_id != G_MAXUINT32 &&
      wpa_get_volume(wpa_node_id, &vol, &mute)) {
    double next = vol + req->direction * req->step / 100.0;
    double max = req->max_pct / 100.0;
    if (next > max)
      next = max < vol ? vol : max; // never force the volume down on "up"
    if (next < 0.0)
      next = 0.0;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "volume", g_variant_new_double(next));
    gboolean ok = FALSE;
    g_signal_emit_by_name(wpa_mixer, "set-volume", wpa_node_id,
                          g_variant_builder_end(&b), &ok);
  }
  g_free(req);
  return G_SOURCE_REMOVE;
}

static void adjust_wireplumber_scroll(Bar *bar, int direction) {
  if (!bar || !bar->profile || !wpa_ctx)
    return;
  g_cfg_ptr = &bar->profile->config;
  WpaScrollRequest *req = g_new0(WpaScrollRequest, 1);
  req->direction = direction;
  req->step = g_cfg.wireplumber_scroll_step;
  req->max_pct = g_cfg.wireplumber_max;
  if (req->step <= 0.0 || !isfinite(req->step) || !isfinite(req->max_pct)) {
    g_free(req);
    return;
  }
  g_main_context_invoke(wpa_ctx, wpa_scroll_cb, req);
}

// Runs on wpa_thread: flip the default sink's mute state.
static gboolean wpa_mute_cb(gpointer data) {
  double vol;
  gboolean mute;
  if (wpa_mixer && wpa_node_id != G_MAXUINT32 &&
      wpa_get_volume(wpa_node_id, &vol, &mute)) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "mute", g_variant_new_boolean(!mute));
    gboolean ok = FALSE;
    g_signal_emit_by_name(wpa_mixer, "set-volume", wpa_node_id,
                          g_variant_builder_end(&b), &ok);
  }
  return G_SOURCE_REMOVE;
}

// "@mute" click action: toggle mute of the default sink.
static void toggle_wireplumber_mute(void) {
  if (wpa_ctx)
    g_main_context_invoke(wpa_ctx, wpa_mute_cb, NULL);
}

// ---- "@switch": cycle the default output (sink + port) ----
//
// Same behaviour as a `cycle-audio-sink` script: walk every available output
// port of every Audio/Sink node (in node order) and select the one after the
// active port, wrapping around. The port is selected through the device's
// "Route" param (saved, so it survives restarts) and the sink is made the
// default by writing default.configured.audio.sink in the "default" metadata.

#define WPA_SWITCH_MAX 64
#define SPA_DIRECTION_OUTPUT 1
#define SPA_AVAILABLE_NO 1

typedef struct {
  guint node_id;
  char node_name[256];
  guint dev_id;      // G_MAXUINT32: the sink has no device (virtual sink)
  gint32 route_index; // -1: no route to select, only the default changes
  gint32 route_device;
  char port_desc[128];
  char dev_desc[128];
  bool active;
} WpaSwitchTarget;

static gint wpa_switch_node_cmp(gconstpointer a, gconstpointer b) {
  guint32 ia = wp_proxy_get_bound_id(WP_PROXY(*(WpNode *const *)a));
  guint32 ib = wp_proxy_get_bound_id(WP_PROXY(*(WpNode *const *)b));
  return ia < ib ? -1 : ia > ib;
}

// Whether an SPA array pod contains the given int. Array elements come out of
// the iterator as plain ints or as pods depending on the version, so accept
// both. *parsed tells whether any element could be read at all.
static bool wpa_pod_array_has_int(WpSpaPod *arr, gint32 want, bool *parsed) {
  bool found = false;
  *parsed = false;
  if (!arr)
    return false;
  WpIterator *it = wp_spa_pod_new_iterator(arr);
  GValue v = G_VALUE_INIT;
  while (it && !found && wp_iterator_next(it, &v)) {
    gint32 n = 0;
    bool got = false;
    if (G_VALUE_HOLDS(&v, WP_TYPE_SPA_POD)) {
      WpSpaPod *e = g_value_get_boxed(&v);
      got = e && wp_spa_pod_get_int(e, &n);
    } else if (G_VALUE_HOLDS_INT(&v)) {
      n = g_value_get_int(&v);
      got = true;
    } else if (G_VALUE_HOLDS_UINT(&v)) {
      n = (gint32)g_value_get_uint(&v);
      got = true;
    }
    if (got) {
      *parsed = true;
      if (n == want)
        found = true;
    }
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  return found;
}

// Index of the device's active "Route" for card device `cpd` (output only).
static gint32 wpa_dev_active_route(WpDevice *dev, gint32 cpd) {
  gint32 idx = -1;
  WpIterator *it =
      wp_pipewire_object_enum_params_sync(WP_PIPEWIRE_OBJECT(dev), "Route", NULL);
  GValue v = G_VALUE_INIT;
  while (it && wp_iterator_next(it, &v)) {
    WpSpaPod *pod = g_value_get_boxed(&v);
    WpSpaPod *dir_pod = NULL;
    gint32 i = -1, d = -1;
    guint32 dir = 0;
    if (pod && wp_spa_pod_get_object(pod, NULL, "index", "i", &i, "device", "i",
                                     &d, "direction", "P", &dir_pod, NULL)) {
      if (dir_pod && wp_spa_pod_get_id(dir_pod, &dir) &&
          dir == SPA_DIRECTION_OUTPUT && d == cpd)
        idx = i;
    }
    g_clear_pointer(&dir_pod, wp_spa_pod_unref);
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  return idx;
}

// Index of the device's active profile, -1 when unknown.
static gint32 wpa_dev_profile_index(WpDevice *dev) {
  gint32 idx = -1;
  WpIterator *it = wp_pipewire_object_enum_params_sync(WP_PIPEWIRE_OBJECT(dev),
                                                       "Profile", NULL);
  GValue v = G_VALUE_INIT;
  while (it && idx < 0 && wp_iterator_next(it, &v)) {
    WpSpaPod *pod = g_value_get_boxed(&v);
    gint32 i = -1;
    if (pod && wp_spa_pod_get_object(pod, NULL, "index", "i", &i, NULL))
      idx = i;
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  return idx;
}

// Append the selectable (node, port) pairs of one sink node.
static void wpa_switch_collect(WpNode *node, WpaSwitchTarget *t, int *n) {
  WpPipewireObject *po = WP_PIPEWIRE_OBJECT(node);
  const char *name = wp_pipewire_object_get_property(po, "node.name");
  const char *dev_s = wp_pipewire_object_get_property(po, "device.id");
  const char *cpd_s = wp_pipewire_object_get_property(po, "card.profile.device");
  guint node_id = wp_proxy_get_bound_id(WP_PROXY(node));
  if (!name || *n >= WPA_SWITCH_MAX)
    return;

  WpDevice *dev = NULL;
  gint32 cpd = cpd_s ? (gint32)strtol(cpd_s, NULL, 10) : -1;
  guint dev_id = G_MAXUINT32;
  if (dev_s && cpd_s) {
    dev_id = (guint)strtoul(dev_s, NULL, 10);
    dev = wp_object_manager_lookup(wpa_om, WP_TYPE_DEVICE,
                                   WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id",
                                   "=u", dev_id, NULL);
  }

  int first = *n;
  if (dev) {
    const char *dd = wp_pipewire_object_get_property(WP_PIPEWIRE_OBJECT(dev),
                                                     "device.description");
    gint32 prof = wpa_dev_profile_index(dev);
    gint32 cur = wpa_dev_active_route(dev, cpd);
    WpIterator *it = wp_pipewire_object_enum_params_sync(
        WP_PIPEWIRE_OBJECT(dev), "EnumRoute", NULL);
    GValue v = G_VALUE_INIT;
    while (it && wp_iterator_next(it, &v) && *n < WPA_SWITCH_MAX) {
      WpSpaPod *pod = g_value_get_boxed(&v);
      WpSpaPod *dir_pod = NULL, *av_pod = NULL, *devs = NULL, *profs = NULL;
      gint32 i = -1;
      const char *desc = NULL;
      if (pod && wp_spa_pod_get_object(pod, NULL, "index", "i", &i, "direction",
                                       "P", &dir_pod, "available", "P",
                                       &av_pod, "devices", "P", &devs,
                                       "profiles", "P", &profs, "description",
                                       "s", &desc, NULL)) {
        guint32 dir = 0, av = 0;
        bool ok = dir_pod && wp_spa_pod_get_id(dir_pod, &dir) &&
                  dir == SPA_DIRECTION_OUTPUT;
        if (ok && av_pod && wp_spa_pod_get_id(av_pod, &av) &&
            av == SPA_AVAILABLE_NO)
          ok = false;
        bool parsed = false;
        if (ok && !wpa_pod_array_has_int(devs, cpd, &parsed) && parsed)
          ok = false;
        if (ok && prof >= 0 && !wpa_pod_array_has_int(profs, prof, &parsed) &&
            parsed)
          ok = false;
        if (ok) {
          WpaSwitchTarget *x = &t[(*n)++];
          memset(x, 0, sizeof(*x));
          x->node_id = node_id;
          x->dev_id = dev_id;
          x->route_index = i;
          x->route_device = cpd;
          x->active = (node_id == wpa_node_id && i == cur);
          snprintf(x->node_name, sizeof(x->node_name), "%s", name);
          snprintf(x->port_desc, sizeof(x->port_desc), "%s", desc ? desc : "");
          snprintf(x->dev_desc, sizeof(x->dev_desc), "%s", dd ? dd : "");
        }
      }
      g_clear_pointer(&dir_pod, wp_spa_pod_unref);
      g_clear_pointer(&av_pod, wp_spa_pod_unref);
      g_clear_pointer(&devs, wp_spa_pod_unref);
      g_clear_pointer(&profs, wp_spa_pod_unref);
      g_value_unset(&v);
    }
    if (it)
      wp_iterator_unref(it);
    g_object_unref(dev);
  }

  // Sink without any selectable port (virtual sink, or no device): it still
  // counts as one entry, only the default changes.
  if (*n == first && *n < WPA_SWITCH_MAX) {
    const char *nd = wp_pipewire_object_get_property(po, "node.description");
    WpaSwitchTarget *x = &t[(*n)++];
    memset(x, 0, sizeof(*x));
    x->node_id = node_id;
    x->dev_id = G_MAXUINT32;
    x->route_index = -1;
    x->route_device = -1;
    x->active = (node_id == wpa_node_id);
    snprintf(x->node_name, sizeof(x->node_name), "%s", name);
    snprintf(x->dev_desc, sizeof(x->dev_desc), "%s", nd ? nd : name);
  }
}

// Runs on wpa_thread.
static gboolean wpa_switch_cb(gpointer data) {
  if (!wpa_om)
    return G_SOURCE_REMOVE;

  GPtrArray *nodes = g_ptr_array_new_with_free_func(g_object_unref);
  WpIterator *it =
      wp_object_manager_new_filtered_iterator(wpa_om, WP_TYPE_NODE, NULL);
  GValue v = G_VALUE_INIT;
  while (it && wp_iterator_next(it, &v)) {
    gpointer o = g_value_get_object(&v);
    if (o)
      g_ptr_array_add(nodes, g_object_ref(o));
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  g_ptr_array_sort(nodes, wpa_switch_node_cmp);

  WpaSwitchTarget *t = g_new0(WpaSwitchTarget, WPA_SWITCH_MAX);
  int n = 0;
  for (guint i = 0; i < nodes->len; i++)
    wpa_switch_collect(g_ptr_array_index(nodes, i), t, &n);
  g_ptr_array_free(nodes, TRUE);

  if (n < 2) {
    IPC_LOG("[switch] nothing to switch to (%d output)\n", n);
    g_free(t);
    return G_SOURCE_REMOVE;
  }

  int cur = -1;
  for (int i = 0; i < n && cur < 0; i++)
    if (t[i].active)
      cur = i;
  for (int i = 0; i < n && cur < 0; i++) // active port unknown: same sink
    if (t[i].node_id == wpa_node_id)
      cur = i;
  const WpaSwitchTarget *next = &t[(cur + 1) % n]; // cur == -1 -> first

  if (next->route_index >= 0) {
    WpDevice *dev = wp_object_manager_lookup(
        wpa_om, WP_TYPE_DEVICE, WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u",
        next->dev_id, NULL);
    if (dev) {
      WpSpaPod *pod = wp_spa_pod_new_object(
          "Spa:Pod:Object:Param:Route", "Route", "index", "i",
          next->route_index, "device", "i", next->route_device, "save", "b",
          TRUE, NULL);
      wp_pipewire_object_set_param(WP_PIPEWIRE_OBJECT(dev), "Route", 0, pod);
      g_object_unref(dev);
    }
  }

  WpMetadata *md = wp_object_manager_lookup(
      wpa_om, WP_TYPE_METADATA, WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY,
      "metadata.name", "=s", "default", NULL);
  if (md) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", next->node_name);
    char *json = cJSON_PrintUnformatted(o);
    if (json)
      wp_metadata_set(md, 0, "default.configured.audio.sink",
                      "Spa:String:JSON", json);
    cJSON_free(json);
    cJSON_Delete(o);
    g_object_unref(md);
  }
  IPC_LOG("[switch] output -> '%s' on '%s' (%s)\n", next->port_desc,
          next->dev_desc, next->node_name);
  g_free(t);
  return G_SOURCE_REMOVE;
}

// "@switch" click action: cycle the default audio output.
static void switch_wireplumber_output(void) {
  if (wpa_ctx)
    g_main_context_invoke(wpa_ctx, wpa_switch_cb, NULL);
}

// Start the WirePlumber client thread (called once).
static void wpa_init(void) {
  if (wpa_ctx)
    return;
  wp_init(WP_INIT_PIPEWIRE);
  wpa_event_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  wpa_ctx = g_main_context_new();
  wpa_loop = g_main_loop_new(wpa_ctx, FALSE);
  wpa_thread_started = pthread_create(&wpa_thread, NULL, wpa_thread_fn, NULL) == 0;
}

static void update_wireplumber() {
  if (!(g_used & USE_VOLUME))
    return;
  int pct = atomic_load(&wpa_pct);
  int muted = atomic_load(&wpa_muted);
  bool avail = atomic_load(&wpa_available);
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    // WirePlumber not ready yet: keep 0% until the first sink event arrives.
    bar->wireplumber_pct = pct >= 0 ? pct : 0;
    bar->wireplumber_available = avail;
    bar->wireplumber_muted = avail && muted == 1;
    bar->wireplumber_bt = avail && atomic_load(&wpa_sink_bt);
    bar->wireplumber_kind = atomic_load(&wpa_sink_kind);
  }
}

static bool set_backlight_value(const char *device, unsigned int value) {
  char path[256], text[16];
  snprintf(path, sizeof(path), "/sys/class/backlight/%.63s/brightness",
           device);
  if (access(path, W_OK) == 0) {
    FILE *f = fopen(path, "w");
    if (f) {
      int len = snprintf(text, sizeof(text), "%u", value);
      bool written =
          len > 0 && fwrite(text, 1, (size_t)len, f) == (size_t)len;
      if (fclose(f) != 0)
        written = false;
      if (written)
        return true;
    }
  }

  // Match brightnessctl's fallback for backlights that are not writable by
  // the user session.
  sd_bus *bus = NULL;
  int ret = sd_bus_default_system(&bus);
  if (ret >= 0) {
    ret = sd_bus_call_method(
        bus, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
        "org.freedesktop.login1.Session", "SetBrightness", NULL, NULL, "ssu",
        "backlight", device, value);
    sd_bus_unref(bus);
  }
  IPC_LOG("[brightness] logind set device=%s value=%u ret=%d\n", device,
          value, ret);
  return ret >= 0;
}

static void adjust_brightness_scroll(Bar *bar, int direction) {
  if (!bar || !bar->profile)
    return;
  g_cfg_ptr = &bar->profile->config;
  ProfileRuntime *rt = bar->rt;
  if (!rt)
    return;
  if (!rt->brightness_dev_init)
    update_brightness();
  if (!rt->brightness_dev[0])
    return;

  double step = g_cfg.brightness_scroll_step;
  if (step <= 0.0 || !isfinite(step))
    return;

  char path[256], max_path[256];
  snprintf(path, sizeof(path), "/sys/class/backlight/%.63s/brightness",
           rt->brightness_dev);
  snprintf(max_path, sizeof(max_path),
           "/sys/class/backlight/%.63s/max_brightness", rt->brightness_dev);
  unsigned int current = 0, maximum = 0;
  FILE *f = fopen(path, "r");
  if (f) {
    if (fscanf(f, "%u", &current) != 1)
      current = 0;
    fclose(f);
  }
  f = fopen(max_path, "r");
  if (f) {
    if (fscanf(f, "%u", &maximum) != 1)
      maximum = 0;
    fclose(f);
  }
  if (maximum == 0)
    return;

  long delta = lround(step * (double)maximum / 100.0);
  if (delta < 1)
    delta = 1;
  long target = (long)current + (direction > 0 ? delta : -delta);
  if (target < 0)
    target = 0;
  if (target > (long)maximum)
    target = maximum;
  if (set_backlight_value(rt->brightness_dev, (unsigned int)target))
    brightness_dirty = true;
}

// Battery via UPower (D-Bus): the first power-supply battery is used.
static void fmt_duration(int64_t secs, char *out, size_t n) {
  int64_t m = (secs + 30) / 60, h = m / 60;
  m %= 60;
  if (h == 0 && m == 0)
    snprintf(out, n, "less than a minute");
  else if (h == 0)
    snprintf(out, n, "%d minute%s", (int)m, m == 1 ? "" : "s");
  else if (m == 0)
    snprintf(out, n, "%d hour%s", (int)h, h == 1 ? "" : "s");
  else
    snprintf(out, n, "%d hour%s %d minute%s", (int)h, h == 1 ? "" : "s",
             (int)m, m == 1 ? "" : "s");
}

static sd_bus *g_batt_bus;
static bool g_batt_match;

typedef struct {
  bool have, on_ac;
  int fail; // -1 ok, 0 no battery, 1 upower unavailable
  int pct;
  double watts;
  char status[64];
} BatInfo;

static bool battery_matches(sd_bus *bus, const char *path, const char *want) {
  if (!want[0])
    return true;
  if (strcmp(path, want) == 0)
    return true;
  const char *base = strrchr(path, '/');
  if (base && (strcmp(base + 1, want) == 0 ||
               (strncmp(base + 1, "battery_", 8) == 0 &&
                strcmp(base + 9, want) == 0)))
    return true;
  char *np = NULL;
  bool ok = sd_bus_get_property_string(bus, "org.freedesktop.UPower", path,
                                       "org.freedesktop.UPower.Device",
                                       "NativePath", NULL, &np) >= 0 &&
            np && strcmp(np, want) == 0;
  free(np);
  return ok;
}

// Query UPower for the battery matching `want` ("" = first battery).
static void query_battery(sd_bus **busp, const char *want, BatInfo *o) {
  const char *U = "org.freedesktop.UPower", *UI = "org.freedesktop.UPower.Device";
  memset(o, 0, sizeof(*o));
  o->fail = -1;
  snprintf(o->status, sizeof(o->status), "Unknown");
  if (!*busp && sd_bus_default_system(busp) < 0)
    *busp = NULL;
  sd_bus *bus = *busp;
  if (!bus) {
    o->fail = 1;
    return;
  }
  sd_bus_error err = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  char dev[256] = "";
  if (sd_bus_call_method(bus, U, "/org/freedesktop/UPower", U,
                         "EnumerateDevices", &err, &reply, "") < 0) {
    sd_bus_error_free(&err);
    o->fail = 1;
    sd_bus_unref(bus); // drop a stale connection, retry next update
    *busp = NULL;
    g_batt_match = false;
    return;
  }
  sd_bus_message_enter_container(reply, 'a', "o");
  const char *path;
  while (!dev[0] && sd_bus_message_read(reply, "o", &path) > 0) {
    uint32_t type = 0;
    int ps = 0;
    if (sd_bus_get_property_trivial(bus, U, path, UI, "Type", NULL, 'u',
                                    &type) >= 0 && type == 2 &&
        sd_bus_get_property_trivial(bus, U, path, UI, "PowerSupply", NULL, 'b',
                                    &ps) >= 0 && ps &&
        battery_matches(bus, path, want))
      snprintf(dev, sizeof(dev), "%s", path);
  }
  sd_bus_message_unref(reply);
  if (!dev[0]) {
    o->fail = 0;
    return;
  }
  double p = 0;
  uint32_t st = 0;
  int64_t tte = 0, ttf = 0;
  int ob = 1;
  sd_bus_get_property_trivial(bus, U, dev, UI, "Percentage", NULL, 'd', &p);
  sd_bus_get_property_trivial(bus, U, dev, UI, "State", NULL, 'u', &st);
  sd_bus_get_property_trivial(bus, U, dev, UI, "TimeToEmpty", NULL, 'x', &tte);
  sd_bus_get_property_trivial(bus, U, dev, UI, "TimeToFull", NULL, 'x', &ttf);
  sd_bus_get_property_trivial(bus, U, dev, UI, "EnergyRate", NULL, 'd',
                              &o->watts);
  sd_bus_get_property_trivial(bus, U, "/org/freedesktop/UPower", U, "OnBattery",
                              NULL, 'b', &ob);
  o->on_ac = !ob;
  o->pct = p < 0 ? 0 : p > 100 ? 100 : (int)(p + 0.5);
  o->have = true;
  char t[48];
  char *S = o->status;
  size_t N = sizeof(o->status);
  switch (st) {
  case 1:
    if (ttf > 0) {
      fmt_duration(ttf, t, sizeof(t));
      snprintf(S, N, "Charging, %s until full", t);
    } else
      snprintf(S, N, "Charging, time unknown");
    break;
  case 2:
    if (tte > 0) {
      fmt_duration(tte, t, sizeof(t));
      snprintf(S, N, "Discharging, %s remaining", t);
    } else
      snprintf(S, N, "Discharging, time unknown");
    break;
  case 3:
    snprintf(S, N, "Battery empty");
    break;
  case 4:
    snprintf(S, N, "Fully charged");
    break;
  case 5:
  case 6:
    snprintf(S, N, o->on_ac ? "Plugged in, not charging"
                            : "Discharging, time unknown");
    break;
  }
}

static void update_battery(void) {
  if (!(g_used & USE_BATTERY))
    return;
  static unsigned warned; // bit i: no battery for instance i; bit 31: upower
  struct { char dev[32]; BatInfo info; } cache[MANGOBAR_MAX_BATTERIES];
  int nc = 0;

  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->profile)
      continue;
    const MangoConfig *cfg = &b->profile->config;
    for (int i = 0; i < cfg->battery_count; i++) {
      const char *want = cfg->batteries[i].device;
      int c = 0;
      while (c < nc && strcmp(cache[c].dev, want) != 0)
        c++;
      if (c == nc && nc < MANGOBAR_MAX_BATTERIES) {
        snprintf(cache[nc].dev, sizeof(cache[nc].dev), "%s", want);
        query_battery(&g_batt_bus, want, &cache[nc].info);
        nc++;
      }
      if (c >= nc)
        c = nc - 1;
      const BatInfo *o = &cache[c].info;
      unsigned bit = 1u << i;
      if (o->have) {
        warned &= ~(bit | (1u << 31));
      } else if (o->fail == 1) {
        if (!(warned & (1u << 31)))
          fprintf(stderr, "mangobar: warning: UPower is not available or not "
                          "running, battery module is empty\n");
        warned |= 1u << 31;
      } else if (!(warned & bit)) {
        warned |= bit;
        fprintf(stderr, "mangobar: warning: no battery%s%s found via UPower, "
                        "battery module is empty\n",
                want[0] ? " " : "", want);
      }
      b->battery_present[i] = o->have;
      b->battery_pct[i] = o->pct;
      b->battery_watts[i] = o->watts;
      b->battery_on_ac[i] = o->have && o->on_ac;
      snprintf(b->battery_status[i], sizeof(b->battery_status[i]), "%s",
               o->status);
    }
  }
}

// Subscribe to UPower signals so state changes (plugged -> charging, ...) show
// up immediately instead of waiting for the next poll. Returns the bus fd.
static int battery_bus_prepare(void) {
  if (!g_batt_bus && sd_bus_default_system(&g_batt_bus) < 0) {
    g_batt_bus = NULL;
    return -1;
  }
  if (!g_batt_match) {
    if (sd_bus_add_match(g_batt_bus, NULL,
                         "type='signal',sender='org.freedesktop.UPower'", NULL,
                         NULL) < 0)
      return -1;
    g_batt_match = true;
  }
  return sd_bus_get_fd(g_batt_bus);
}

// Drain pending bus messages; returns true if the battery should be re-read.
static bool battery_bus_drain(void) {
  bool any = false;
  int r;
  if (!g_batt_bus)
    return false;
  while ((r = sd_bus_process(g_batt_bus, NULL)) > 0)
    any = true;
  if (r < 0) { // connection lost: reconnect on the next loop
    sd_bus_unref(g_batt_bus);
    g_batt_bus = NULL;
    g_batt_match = false;
    any = true;
  }
  return any;
}

// CPU load/usage. The percentage is a rate, so sampling windows shorter than
// 500ms are skipped to avoid noisy spikes from scroll-triggered refreshes.
static void update_cpu(void) {
  if (!(g_used & USE_CPU))
    return;
  uint64_t ms = now_ms();
  if (ms - last_cpu_ms < 500)
    return;
  last_cpu_ms = ms;
  static int stat_fd = -1, load_fd = -1;
  char sbuf[256];
  if (proc_read(&stat_fd, "/proc/stat", sbuf, sizeof(sbuf)) > 0) {
    char cpu[8];
    unsigned long long user, nice, system, idle;
    if (sscanf(sbuf, "%7s %llu %llu %llu %llu", cpu, &user, &nice, &system,
               &idle) == 5) {
      unsigned long long total = user + nice + system + idle;
      int pct = 0;
      if (cpu_prev_total && total > cpu_prev_total) {
        unsigned long long total_d = total - cpu_prev_total;
        unsigned long long idle_d = idle - cpu_prev_idle;
        if (idle_d > total_d)
          idle_d = total_d;
        pct = (int)(100 * (total_d - idle_d) / total_d);
      }
      cpu_prev_total = total;
      cpu_prev_idle = idle;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->cpu_pct = pct;
    }
  }
  char lbuf[64];
  if (proc_read(&load_fd, "/proc/loadavg", lbuf, sizeof(lbuf)) > 0) {
    double load1 = 0;
    if (sscanf(lbuf, "%lf", &load1) == 1) {
      // Round up to two decimals, matching loadavg's usual display.
      load1 = ceil(load1 * 100.0) / 100.0;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->cpu_load = load1;
    }
  }
}

static void update_mem(void) {
  if (!(g_used & USE_MEM))
    return;
  static int mem_fd = -1;
  char mbuf[2048];
  if (proc_read(&mem_fd, "/proc/meminfo", mbuf, sizeof(mbuf)) > 0) {
    long total = 0, avail = 0;
    const char *p = strstr(mbuf, "MemTotal:");
    if (p)
      total = strtol(p + 9, NULL, 10);
    p = strstr(mbuf, "MemAvailable:");
    if (p)
      avail = strtol(p + 13, NULL, 10);
    g_mem_ext = mem_fmt_ext(g_cfg.mem_format);
    g_mem_kb[0] = total, g_mem_kb[1] = avail;
    p = strstr(p ? p : mbuf, "SwapTotal:");
    g_mem_kb[2] = p ? strtol(p + 10, NULL, 10) : 0;
    p = p ? strstr(p, "SwapFree:") : NULL;
    g_mem_kb[3] = p ? strtol(p + 9, NULL, 10) : 0;
    int pct = total ? (int)(100 - (avail * 100 / total)) : 0;
    Bar *b;
    wl_list_for_each(b, &bar_list, link) b->mem_pct = pct;
  }
}

static void update_clock(void) {
  if (!(g_used & USE_CLOCK))
    return;
  const struct tm *tm = cached_tm();
  char ts[16];
  strftime(ts, sizeof(ts), "%H:%M", tm);
  Bar *b;
  wl_list_for_each(b, &bar_list, link) strcpy(b->time_str, ts);
}

// Full refresh of every polled system module (startup and forced refreshes).
static void update_system_info(void) {
  update_cpu();
  update_mem();
  update_brightness();
  update_wireplumber();
  update_battery();
  update_network();
  update_clock();
}

static uint64_t fnv_mix(uint64_t h, const void *p, size_t n) {
  const uint8_t *b = p;
  while (n--) {
    h ^= *b++;
    h *= 1099511628211ULL;
  }
  return h;
}

// True if a strftime format shows seconds (needs a per-second redraw).
static bool fmt_has_seconds(const char *f) {
  for (; *f; f++) {
    if (*f != '%')
      continue;
    f++;
    while (*f && strchr("_-0^#EO123456789", *f))
      f++;
    if (!*f)
      break;
    if (strchr("SsTXcrN", *f))
      return true;
  }
  return false;
}

// Hash of everything the interval polls feed into the bar's text. If it did
// not change, the redraw would produce an identical frame.
static uint64_t bar_poll_hash(const Bar *b, const MangoConfig *cfg) {
  uint64_t h = 1469598103934665603ULL;
#define HMIX(x) h = fnv_mix(h, &(x), sizeof(x))
#define HSTR(x) h = fnv_mix(h, (x), strlen(x) + 1)
  int nai = alt_index("network");
  bool spd = g_net_bar_speed || (nai >= 0 && b->alt_on[nai]);
  long rx = spd ? lround(b->net_rx_kbps * 100.0) : 0;
  long tx = spd ? lround(b->net_tx_kbps * 100.0) : 0;
  long ld = lround(b->cpu_load * 100.0);
  HMIX(b->cpu_pct); HMIX(ld); HMIX(b->mem_pct); long mk[2] = {g_mem_ext ? g_mem_kb[1] >> 10 : 0, g_mem_ext ? g_mem_kb[3] >> 10 : 0}; HMIX(mk);
  HMIX(b->brightness_pct); HMIX(b->wireplumber_pct);
  HMIX(b->wireplumber_muted); HMIX(b->wireplumber_available);
  HMIX(b->wireplumber_bt); HMIX(b->wireplumber_kind);
  for (int i = 0; i < MANGOBAR_MAX_BATTERIES; i++) {
    HMIX(b->battery_pct[i]); HMIX(b->battery_present[i]);
    HMIX(b->battery_on_ac[i]); HMIX(b->battery_watts[i]); HSTR(b->battery_status[i]);
  }
  HMIX(b->net_up); HMIX(b->net_kind); HMIX(b->net_dbm);
  HMIX(b->net_signal_valid); HMIX(rx); HMIX(tx);
  HSTR(b->net_ifname); HSTR(b->net_ssid); HSTR(b->net_ipaddr);
  HSTR(b->time_str);
  bool secs = fmt_has_seconds(cfg->clock_time_format) ||
              fmt_has_seconds(cfg->clock_date_format);
  for (int i = 0; i < cfg->alt_count && i < MANGOBAR_MAX_ALTS && !secs; i++)
    secs = fmt_has_seconds(cfg->alts[i].fmt);
  time_t t = wall_sec();
  long unit = secs ? (long)t : (long)(t / 60); // minute-level otherwise
  HMIX(unit);
#undef HMIX
#undef HSTR
  return h;
}

// Effective polling interval (seconds) for a polled module: a positive
// per-module override wins, otherwise the global "sys-interval" applies.
// Always returns at least 1 so callers can compare directly against it.
static time_t last_slow_sec, last_batt_sec, last_clock_sec;
static int effective_interval(int override_sec) {
  int base = g_config_set.profiles[0].config.sys_interval;
  if (base <= 0)
    base = 1;
  return override_sec > 0 ? override_sec : base;
}

// Run a custom module command and store its (trimmed) output.
static bool run_custom_module(MangoCustomModule *cm) {
  if (!cm->enabled || !cm->exec[0])
    return false;
  FILE *fp = popen(cm->exec, "r");
  if (!fp) {
    cm->last_run_ms = now_ms();
    return false;
  }
  size_t n = fread(cm->output, 1, sizeof(cm->output) - 1, fp);
  pclose(fp);
  while (n > 0 && (cm->output[n - 1] == '\n' || cm->output[n - 1] == '\r' ||
                   cm->output[n - 1] == ' ' || cm->output[n - 1] == '\t'))
    n--;
  cm->output[n] = '\0';
  cm->last_run_ms = now_ms();
  return true;
}

// True if the config places a module id in [lo, hi] in any module list.
static bool cfg_has_modules(const MangoConfig *cfg, int lo, int hi) {
  const int *order[] = {cfg->left_order, cfg->center_order, cfg->right_order};
  const int count[] = {cfg->left_count, cfg->center_count, cfg->right_count};
  for (int g = 0; g < 3; g++)
    for (int i = 0; i < count[g]; i++)
      if (order[g][i] >= lo && order[g][i] <= hi)
        return true;
  return false;
}

// Whether any active bar currently uses this profile.
static bool profile_has_active_bar(const MangoConfigProfile *profile) {
  Bar *b;
  wl_list_for_each(b, &bar_list, link)
    if (b->active && b->profile == profile)
      return true;
  return false;
}

// Force a profile's custom modules to run on the next refresh.
static void profile_custom_force_refresh(MangoConfigProfile *profile) {
  MangoConfig *cfg = &profile->config;
  for (int i = 0; i < cfg->custom_count; i++)
    cfg->customs[i].last_run_ms = 0;
}

// Refresh due custom modules; returns true when any output changed.
static bool update_custom_modules(void) {
  bool changed = false;
  uint64_t now = now_ms();
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfigProfile *profile = &g_config_set.profiles[pi];
    if (!profile_has_active_bar(profile))
      continue;
    MangoConfig *cfg = &profile->config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || !cm->exec[0] ||
          !cfg_has_modules(cfg, M_CUSTOM + i, M_CUSTOM + i))
        continue;
      bool sig_dirty = custom_signal_dirty[pi][i];
      custom_signal_dirty[pi][i] = 0;
      uint64_t due = (uint64_t)(cm->interval > 0 ? cm->interval : 0) * 1000u;
      if (sig_dirty || cm->last_run_ms == 0 ||
          (due > 0 && now - cm->last_run_ms >= due)) {
        if (run_custom_module(cm))
          changed = true;
      }
    }
  }
  return changed;
}

static void tray_set_dirty() {
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    b->redraw = true;
    b->tray_hotspot_count = 0;
  }
}

static void custom_signal_handler(int signo) {
  for (int i = 0; i < custom_signal_count; i++) {
    if (custom_signal_map[i].signo == signo)
      custom_signal_dirty[custom_signal_map[i].pi][custom_signal_map[i].ci] = 1;
  }
  if (signal_fd >= 0) {
    uint64_t one = 1;
    ssize_t r = write(signal_fd, &one, sizeof(one));
    (void)r;
  }
}

// Install SIGRTMIN+N handlers for custom modules that declare a "signal".
static void register_custom_signals(void) {
  if (signal_fd < 0)
    signal_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (signal_fd < 0)
    return;
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfig *cfg = &g_config_set.profiles[pi].config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || cm->signal <= 0)
        continue;
      int signo = SIGRTMIN + cm->signal;
      if (signo > SIGRTMAX) {
        IPC_LOG("[signal] config[%zu] custom-%s: signal %d out of range (max %d)\n",
                pi, cm->name, cm->signal, SIGRTMAX - SIGRTMIN);
        continue;
      }
      if (custom_signal_count <
          MANGOBAR_MAX_CONFIGS * MANGOBAR_MAX_CUSTOM) {
        custom_signal_map[custom_signal_count].signo = signo;
        custom_signal_map[custom_signal_count].pi = (int)pi;
        custom_signal_map[custom_signal_count].ci = i;
        custom_signal_count++;
      }
      struct sigaction sa;
      memset(&sa, 0, sizeof(sa));
      sa.sa_handler = custom_signal_handler;
      sigemptyset(&sa.sa_mask);
      sa.sa_flags = SA_RESTART;
      sigaction(signo, &sa, NULL);
      IPC_LOG("[signal] config[%zu] custom-%s registered on SIGRTMIN+%d (%d)\n",
              pi, cm->name, cm->signal, signo);
    }
  }
}

// Recompute g_used and start backends the first time a bar needs them
// (PipeWire thread, udev monitor, tray D-Bus host).
static void sync_used_modules(void) {
  unsigned used = 0;
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->active || !b->profile)
      continue;
    const MangoConfig *c = &b->profile->config;
#define USES(id, bit)                                                          \
  if (cfg_has_modules(c, id, id))                                              \
  used |= bit
    USES(M_CPU, USE_CPU);
    USES(M_MEM, USE_MEM);
    USES(M_NETWORK, USE_NET);
    USES(M_BRIGHTNESS, USE_BACKLIGHT);
    USES(M_WIREPLUMBER, USE_VOLUME);
    USES(M_CLOCK_TIME, USE_CLOCK);
    USES(M_CLOCK_DATE, USE_CLOCK);
    USES(M_TRAY, USE_TRAY);
#undef USES
    if (cfg_has_modules(c, M_BATTERY, M_BATTERY + MANGOBAR_MAX_BATTERIES - 1))
      used |= USE_BATTERY;
  }
  if (used == g_used)
    return;
  if (used & ~g_used)
    sys_refresh = true; // sample newly shown modules now
  g_used = used;
  if (used & (USE_NET | USE_BACKLIGHT))
    udev_init();
  if (used & USE_VOLUME)
    wpa_init();
  static bool tray_tried;
  if ((used & USE_TRAY) && !tray_tried) {
    tray_tried = true;
    tray = tray_init(tray_set_dirty);
  }
}

// Seconds between clock text changes on the visible bars: 1 or 60.
static int clock_unit(void) {
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->active || !b->profile)
      continue;
    const MangoConfig *c = &b->profile->config;
    if (fmt_has_seconds(c->clock_time_format) ||
        fmt_has_seconds(c->clock_date_format))
      return 1;
    for (int i = 0; i < c->alt_count && i < MANGOBAR_MAX_ALTS; i++)
      if (fmt_has_seconds(c->alts[i].fmt))
        return 1;
  }
  return 60;
}

static time_t last_cpu_sec, last_mem_sec, last_net_sec;
static time_t last_tray_refresh;

// ms from now until wall-clock second `due` (0 if already past).
static int ms_until(time_t due) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  long long d = (long long)due * 1000 -
                ((long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
  if (d < 0)
    d = 0;
  if (d > 60000)
    d = 60000;
  return (int)d + 2;
}

static void cap_ms(int *t, int v) {
  if (v < *t)
    *t = v;
}

// Give unused heap and library pages back to the kernel on a timer, so it does
// not depend on a tooltip or menu having been opened. After the first pass the
// size is only checked, and pages are dropped again only if it has grown.
#define TRIM_FIRST_MS 5000   // let startup finish first
#define TRIM_CHECK_MS 30000
#define TRIM_GROW_KB 1536
static uint64_t g_trim_at;  // next check, 0 = not scheduled yet
static long g_trim_base_kb; // settled size after a pass, 0 = not measured yet
static bool g_trimmed;      // the first pass has run

static long rss_kb(void) {
  FILE *f = fopen("/proc/self/statm", "r");
  if (!f)
    return 0;
  long size = 0, rss = 0;
  if (fscanf(f, "%ld %ld", &size, &rss) != 2)
    rss = 0;
  fclose(f);
  return rss * (sysconf(_SC_PAGESIZE) / 1024);
}

static void release_memory(uint64_t now) {
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  drop_clean_file_pages();
  g_trimmed = true;
  g_trim_base_kb = 0; // measure once the hot pages have faulted back in
  g_trim_at = now + TRIM_CHECK_MS;
}

static void trim_tick(uint64_t now) {
  if (!g_trim_at)
    g_trim_at = now + TRIM_FIRST_MS;
  if (now < g_trim_at || tip.shown || popup.open)
    return;
  g_trim_at = now + TRIM_CHECK_MS;
  if (!g_trimmed)
    release_memory(now);
  else if (!g_trim_base_kb)
    g_trim_base_kb = rss_kb();
  else if (rss_kb() > g_trim_base_kb + TRIM_GROW_KB)
    release_memory(now);
}

// Release memory that is only needed while drawing. Returns true while more
// housekeeping is still pending (so the loop wakes for it).
static bool idle_trim(uint64_t now) {
  bool pending = false;
  for (int i = 0; i < SCRATCH_SLOTS; i++) {
    if (!g_scratch[i].w)
      continue;
    if (now - g_scratch[i].last_use >= SCRATCH_IDLE_MS)
      scratch_free(&g_scratch[i]);
    else
      pending = true;
  }
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    for (int i = 1; i < MANGOBAR_BUF_POOL; i++) { // spare buffers
      if (!b->buf[i] || b->buf_busy[i])
        continue;
      if (now - b->buf_used_ms[i] >= SHM_IDLE_MS)
        bar_buf_free_one(b, i);
      else
        pending = true;
    }
  }
  if (g_pango_live) {
    if (tip.shown || popup.open || now - g_pango_ms < PANGO_IDLE_MS) {
      pending = true;
    } else {
      g_pango_live = false;
      pango_cairo_font_map_set_default(NULL); // drop the font map + caches
      release_memory(now);
    }
  }
  trim_tick(now);
  if (!g_trimmed)
    pending = true;
  for (int i = 0; i < SHM_SLOTS; i++)
    if (shm_slots[i].buf)
      pending = true;
  return pending;
}

// Longest the loop may sleep: the nearest deadline of anything that is in use.
// Network: follows net_interval, else sys_interval.
static int net_interval_sec(const MangoConfig *pc) {
  return effective_interval(pc->net_interval);
}

static int poll_timeout_ms(const MangoConfig *pc, bool trim_pending) {
  int t = 30000; // safety net (e.g. after suspend)
  time_t sec = wall_sec();
  // Backlight, volume and battery follow sys_interval (backlight/volume are
  // also event driven).
  if (g_used & (USE_BACKLIGHT | USE_VOLUME))
    cap_ms(&t, ms_until(last_slow_sec + effective_interval(0)));
  if (g_used & USE_BATTERY)
    cap_ms(&t, ms_until(last_batt_sec + effective_interval(0)));
  if (g_used & USE_CLOCK) {
    if (clock_unit() == 1)
      cap_ms(&t, ms_until(last_clock_sec + effective_interval(0)));
    else
      cap_ms(&t, ms_until((sec / 60 + 1) * 60));
  }
  if (g_used & USE_CPU)
    cap_ms(&t, ms_until(last_cpu_sec + effective_interval(pc->cpu_interval)));
  if (g_used & USE_MEM)
    cap_ms(&t, ms_until(last_mem_sec + effective_interval(pc->mem_interval)));
  if (g_used & USE_NET)
    cap_ms(&t, ms_until(last_net_sec + net_interval_sec(pc)));
  if (tray)
    cap_ms(&t, ms_until(last_tray_refresh + 60));
  if (ipc_fd < 0)
    cap_ms(&t, 2000);
  if (trim_pending)
    cap_ms(&t, 1000);
  if (tip.surface && tip.shown)
    cap_ms(&t, 1000);
  uint64_t now = now_ms();
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfigProfile *profile = &g_config_set.profiles[pi];
    if (!profile_has_active_bar(profile))
      continue;
    MangoConfig *cfg = &profile->config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || !cm->exec[0] ||
          !cfg_has_modules(cfg, M_CUSTOM + i, M_CUSTOM + i))
        continue;
      if (!cm->last_run_ms)
        cap_ms(&t, 100);
      else if (cm->interval > 0) {
        uint64_t due = cm->last_run_ms + (uint64_t)cm->interval * 1000u;
        cap_ms(&t, due > now ? (int)(due - now < 60000 ? due - now : 60000) : 0);
      }
    }
  }
  return t;
}

static void event_loop() {
  int wl_fd = wl_display_get_fd(display);
  bool trim_pending = false;
  while (running) {
    sync_used_modules();
    int tray_fd = tray ? tray_get_fd(tray) : -1;
    struct pollfd fds[8];
    int bat_idx = -1;
    int nfds = 0, ipc_idx = -1, tray_idx = -1, wpa_idx = -1, udev_idx = -1;
    int signal_idx = -1, reload_idx = -1;
    fds[nfds++] =
        (struct pollfd){.fd = wl_fd, .events = POLLIN | POLLERR | POLLHUP};
    if (signal_fd >= 0) {
      signal_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = signal_fd, .events = POLLIN};
    }
    if (ipc_fd >= 0) {
      ipc_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = ipc_fd, .events = POLLIN};
    }
    if (tray_fd >= 0) {
      tray_idx = nfds;
      short tev = tray_get_events(tray);
      fds[nfds++] = (struct pollfd){.fd = tray_fd,
                                    .events = (short)(POLLIN | tev)};
    }
    if (wpa_event_fd >= 0) {
      wpa_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = wpa_event_fd, .events = POLLIN};
    }
    if (g_udev_fd >= 0) {
      udev_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = g_udev_fd, .events = POLLIN};
    }
    if (g_used & USE_BATTERY) {
      int bfd = battery_bus_prepare();
      if (bfd >= 0) {
        bat_idx = nfds;
        fds[nfds++] = (struct pollfd){.fd = bfd, .events = POLLIN};
      }
    }
    if (g_reload_fd >= 0) {
      reload_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = g_reload_fd, .events = POLLIN};
    }
    // Short timeout while refreshing or the menu is open.
    int timeout =
        poll_timeout_ms(&g_config_set.profiles[0].config, trim_pending);
    if (sys_refresh)
      timeout = 100;
    else {
      uint64_t tn = now_ms();
      if (popup.open || popup.pending_id[0])
        timeout = 50;
      if (tooltip_pending()) {
        uint64_t due = tip.since + TOOLTIP_DELAY_MS;
        int w = due > tn ? (int)(due - tn) + 1 : 0;
        if (w < timeout)
          timeout = w;
      }
      if (g_reload_at) {
        int w = g_reload_at > tn ? (int)(g_reload_at - tn) + 1 : 0;
        if (w < timeout)
          timeout = w;
      }
    }
    {
      Bar *wb;
      wl_list_for_each(wb, &bar_list, link) if (wb->commit_pending) {
        if (timeout > 15)
          timeout = 15;
        break;
      }
      // ~60 fps while a transition or animation is running.
      wl_list_for_each(wb, &bar_list, link) if (wb->anim.running) {
        // sleep only for what is left of this 16ms frame slot
        uint64_t el = now_ms() - wb->anim_drawn_ms;
        int w = el >= 16 ? 0 : (int)(16 - el);
        if (timeout > w)
          timeout = w;
        break;
      }
    }

    // Canonical libwayland read pattern: prepare, poll, read, dispatch.
    // Exit only when the compositor socket is gone (POLLHUP/POLLERR or a
    // failed read), not when a layer surface is closed (e.g. TTY switch).
    int prep = wl_display_prepare_read(display);
    if (prep != 0) {
      if (wl_display_dispatch_pending(display) < 0) {
        IPC_LOG("[wl] dispatch failed, exiting\n");
        break;
      }
    } else {
      if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(display);
        IPC_LOG("[wl] flush failed errno=%d, exiting\n", errno);
        break;
      }
      int ret = poll(fds, (nfds_t)nfds, timeout);
      if (ret < 0) {
        if (errno == EINTR) {
          wl_display_cancel_read(display);
          continue;
        }
        break;
      }
      if (fds[0].revents & (POLLERR | POLLHUP)) {
        wl_display_cancel_read(display);
        IPC_LOG("[wl] compositor exited, exiting\n");
        break;
      }
      if (fds[0].revents & POLLIN) {
        if (wl_display_read_events(display) < 0) {
          IPC_LOG("[wl] read failed, exiting\n");
          break;
        }
        if (wl_display_dispatch_pending(display) < 0) {
          IPC_LOG("[wl] dispatch failed, exiting\n");
          break;
        }
      } else {
        wl_display_cancel_read(display);
      }
    }
    if (signal_idx >= 0 && (fds[signal_idx].revents & POLLIN)) {
      uint64_t v;
      while (read(signal_fd, &v, sizeof(v)) > 0)
        ;
    }
    if (g_reload_sig) {
      g_reload_sig = 0;
      g_reload_pend = RELOAD_CONFIG | RELOAD_STYLE;
      g_reload_at = now_ms();
    }
    if (reload_idx >= 0 && (fds[reload_idx].revents & POLLIN))
      reload_read_events();
    if (ipc_idx >= 0 && (fds[ipc_idx].revents & POLLIN)) {
      ssize_t n = read(ipc_fd, ipc_buf + ipc_buf_len,
                       sizeof(ipc_buf) - ipc_buf_len - 1);
      if (n > 0) {
        ipc_buf_len += n;
        ipc_buf[ipc_buf_len] = '\0';
        IPC_LOG("[ipc] read n=%zd buflen=%zu\n", n, ipc_buf_len);
        process_ipc_data();
      } else if (n == 0 || (n < 0 && errno != EAGAIN)) {
        IPC_LOG("[ipc] read EOF/ERR n=%zd errno=%d, closing fd\n", n, errno);
        close(ipc_fd);
        ipc_fd = -1;
        ipc_buf_len = 0;
      }
    }
    if (tray_idx >= 0 && (fds[tray_idx].revents & (POLLIN | POLLOUT))) {
      tray_dispatch(tray);
    }
    if (wpa_idx >= 0 && (fds[wpa_idx].revents & POLLIN)) {
      uint64_t v;
      while (read(wpa_event_fd, &v, sizeof(v)) > 0)
        ;
    }
    if (udev_idx >= 0 && (fds[udev_idx].revents & POLLIN))
      udev_dispatch();
    if (bat_idx >= 0 && (fds[bat_idx].revents & POLLIN) &&
        battery_bus_drain())
      last_batt_sec = 0; // refresh the battery now
    reload_tick();
    if (sys_refresh) {
      sys_refresh = false;
      update_system_info();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (atomic_exchange(&wpa_dirty, false)) {
      update_wireplumber();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (brightness_dirty) {
      brightness_dirty = false;
      update_brightness();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (update_custom_modules()) {
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    time_t sec = wall_sec();
    // Auto-reconnect the watch connection if it drops
    static time_t last_reconnect;
    if (ipc_fd < 0 && sec - last_reconnect >= 2) {
      last_reconnect = sec;
      IPC_LOG("[ipc] reconnecting...\n");
      ipc_connect();
      if (ipc_fd >= 0)
        ipc_subscribe();
    }
    {
      const MangoConfig *poll_cfg = &g_config_set.profiles[0].config;
      bool sys_changed = false;
      // Event-driven fallbacks (backlight, volume), the clock and battery keep
      // refreshing on the global sys-interval.
      if ((g_used & (USE_BACKLIGHT | USE_VOLUME)) &&
          sec - last_slow_sec >= effective_interval(0)) {
        last_slow_sec = sec;
        update_brightness();
        update_wireplumber();
        sys_changed = true;
      }
      if ((g_used & USE_BATTERY) &&
          sec - last_batt_sec >= effective_interval(0)) {
        last_batt_sec = sec;
        update_battery();
        sys_changed = true;
      }
      if (g_used & USE_CLOCK) {
        bool due = clock_unit() == 1
                       ? sec - last_clock_sec >= effective_interval(0)
                       : sec / 60 != last_clock_sec / 60;
        if (due) {
          last_clock_sec = sec;
          update_clock();
          sys_changed = true;
        }
      }
      // Polled modules honor their own interval when configured.
      if (sec - last_cpu_sec >= effective_interval(poll_cfg->cpu_interval)) {
        last_cpu_sec = sec;
        update_cpu();
        sys_changed = true;
      }
      if (sec - last_mem_sec >= effective_interval(poll_cfg->mem_interval)) {
        last_mem_sec = sec;
        update_mem();
        sys_changed = true;
      }
      if ((g_used & USE_NET) &&
          sec - last_net_sec >= net_interval_sec(poll_cfg)) {
        last_net_sec = sec;
        update_network();
        sys_changed = true;
      }
      if (sys_changed) {
        Bar *b;
        wl_list_for_each(b, &bar_list, link) {
          uint64_t h = bar_poll_hash(b, b->profile ? &b->profile->config
                                                   : poll_cfg);
          if (h != b->poll_hash) {
            b->poll_hash = h;
            b->redraw = true;
          }
        }
      }
    }
    // Periodically refresh the tray to rediscover items
    if (tray && sec - last_tray_refresh >= 60) {
      last_tray_refresh = sec;
      tray_refresh(tray);
    }
    // Auto-open submenus on hover
    menu_hover_tick();
    tooltip_tick();
    {
      // Keep an open tooltip live (clock seconds, cpu, network speed...)
      static uint64_t last_tip_ms;
      uint64_t tn = now_ms();
      if (tip.surface && tip.shown && pointer_bar && pointer_bar == tip.bar &&
          !popup.open && tn - last_tip_ms >= 1000) {
        last_tip_ms = tn;
        tooltip_motion(pointer_bar, pointer_x);
      }
    }
    shm_cache_trim(now_ms());
    trim_pending = idle_trim(now_ms());
    // Retry opening the tray menu when its property wasn't ready
    if (popup.pending_id[0] && now_ms() - popup.pending_ms >= 300) {
      MangobarTrayItem *pi = find_tray_item(popup.pending_id);
      Bar *pb = popup.pending_bar;
      int px = popup.pending_x, py = popup.pending_y;
      popup.pending_id[0] = '\0';
      popup.pending_bar = NULL;
      if (pi && pb && tray_item_has_menu(pi))
        menu_open(pb, pi, px, py);
    }
    static time_t last_tick;
    if (sec - last_tick >= 5) {
      last_tick = sec;
      Bar *bt;
      wl_list_for_each(bt, &bar_list, link)
          IPC_LOG("[tick] %s ipc_fd=%d redraw=%d\n", bt->name, ipc_fd,
                  bt->redraw);
    }
    Bar *b;
    wl_list_for_each(b, &bar_list, link) {
      if (b->anim.running && now_ms() - b->anim_drawn_ms >= 16)
        b->redraw = true;
      if (b->redraw && b->configured) {
        b->redraw = false;
        draw_bar(b);
      }
    }
  }
}

// ---------- Style initialization ----------
static void apply_css_resolved(ModuleStyle *ms, Style s) {
  if (s.color_set)
    hex_to_pixman(s.color, &ms->fg);
  if (s.background_set || s.image_set) {
    bg_ensure_base(ms);
    if (s.background_set)
      ms->base_bg = s.background;
    if (s.image_set) {
      ms->has_img = s.bg_gradient;
      ms->img_start = s.gradient_start;
      ms->img_end = s.gradient_end;
      ms->gradient_dir = s.gradient_dir;
      ms->grad_in1 = s.grad_in1;
      ms->grad_in2 = s.grad_in2;
    }
    bg_recompose(ms);
  }
  if (s.padding_left_set)
    ms->pad_l = s.padding_left;
  if (s.padding_right_set)
    ms->pad_r = s.padding_right;
  if (s.margin_left_set)
    ms->margin_l = s.margin_left;
  if (s.margin_right_set)
    ms->margin_r = s.margin_right;
  if (s.radius_set)
    ms->radius = s.radius;
  if (s.min_width_set)
    ms->min_width = s.min_width;
  if (s.max_width_set)
    ms->max_width = s.max_width;
  if (s.width_set)
    ms->width = s.width;
  for (int i = 0; i < 4; i++) {
    if (s.border_w_set & (1u << i))
      ms->border_w[i] = s.border_w[i];
    if (s.border_c_set & (1u << i)) {
      hex_to_pixman(s.border_c[i], &ms->border_c[i]);
      ms->border_c_set |= (unsigned char)(1u << i);
    }
  }
  if (s.text_align_set)
    ms->text_align = s.text_align;
  if (s.transition_set)
    ms->transition = s.transition;
  if (s.animation_set)
    ms->animation = s.animation;
  if (s.font_weight_set)
    snprintf(ms->font_weight, sizeof(ms->font_weight), "%s", s.font_weight);
  // match(#module): a number clears it (the number is also the value a
  // failed match keeps), a match wins over a number set before it.
  if (s.width_set || s.width_match)
    ms->width_match = s.width_match;
  if (s.min_width_set || s.min_width_match)
    ms->min_width_match = s.min_width_match;
  if (s.padding_left_set || s.padding_left_match)
    ms->pad_l_match = s.padding_left_match;
  if (s.padding_right_set || s.padding_right_match)
    ms->pad_r_match = s.padding_right_match;
  if (s.font_weight_set || s.font_weight_match)
    ms->font_weight_match = s.font_weight_match;
  ms->match_dim = ms->width_match || ms->min_width_match;
  ms->match_static = ms->pad_l_match || ms->pad_r_match ||
                     ms->font_weight_match;
  for (int k = 0; k < MV_COUNT; k++) {
    if (style_sets_numeric(&s, k) || s.vmatch[k])
      ms->vmatch[k] = s.vmatch[k];
    if (ms->vmatch[k])
      ms->match_static = true;
  }
}

static void apply_css(ModuleStyle *ms, const char *module, const char *state) {
  apply_css_resolved(ms, style_resolve(&g_style_sheet, module, state));
}

// Store what a module inherits from its container in its base style, so that
// match() on it sees the inherited color / font-weight / text-align.
static void box_inherit_targets(ProfileRuntime *rt) {
  static const char *const ids[] = {
      [M_TAGS] = "tags",           [M_LAYOUT] = "layout",
      [M_TITLE] = "title",         [M_TRAY] = "tray",
      [M_CPU] = "cpu",             [M_MEM] = "mem",
      [M_BRIGHTNESS] = "brightness", [M_WIREPLUMBER] = "wireplumber",
      [M_CLOCK_TIME] = "clock",    [M_CLOCK_DATE] = "clock.date",
      [M_KEYMODE] = "keymode",     [M_KBLAYOUT] = "keyboardlayout",
      [M_NETWORK] = "network",     [M_HIDE_CLIENTS] = "hideclients",
      [M_BATTERY] = "battery"};
  const MangoConfig *c = &rt->profile->config;
  const int *order[3] = {c->left_order, c->center_order, c->right_order};
  const int count[3] = {c->left_count, c->center_count, c->right_count};
  for (int k = 0; k < 3; k++)
    for (int i = 0; i < count[k]; i++) {
      int id = order[k][i];
      char name[96] = "";
      if (id >= M_CUSTOM && id < M_CUSTOM + MANGOBAR_MAX_CUSTOM)
        snprintf(name, sizeof(name), "custom-%s",
                 c->customs[id - M_CUSTOM].name);
      else if (id >= M_BATTERY && id < M_BATTERY + MANGOBAR_MAX_BATTERIES)
        snprintf(name, sizeof(name), "battery");
      else if (id > M_NONE && id < M_BATTERY && ids[id])
        snprintf(name, sizeof(name), "%s", ids[id]);
      ModuleStyle *ms = match_target_style(rt, name);
      if (!ms)
        continue;
      bool date = strcmp(name, "clock.date") == 0;
      const char *css = date ? "clock" : name;
      Style own = style_resolve_module_only(&g_style_sheet, css,
                                            date ? "date" : NULL);
      const ModuleStyle *box = &rt->st_box[k];
      if (rt->box_fg[k] && !own.color_set && !own.vmatch[MV_COLOR])
        ms->fg = box->fg;
      if (rt->box_fw[k] && !own.font_weight_set && !own.font_weight_match)
        memcpy(ms->font_weight, box->font_weight, sizeof(ms->font_weight));
      if (rt->box_ta[k] && !own.text_align_set && !own.vmatch[MV_ALIGN])
        ms->text_align = box->text_align;
    }
}

static void init_profile_styles(ProfileRuntime *rt, MangoConfigProfile *profile) {
  rt->profile = profile;
  ModuleStyle *all[] = {&rt->st_tags[0], &rt->st_tags[1], &rt->st_tags[2],
                        &rt->st_tags[3], &rt->st_tags[4], &rt->st_layout,
                        &rt->st_title,   &rt->st_clock,   &rt->st_clock_date, &rt->st_cpu,
                        &rt->st_mem,     &rt->st_brightness, &rt->st_wireplumber,
                        &rt->st_keymode, &rt->st_keyboardlayout, &rt->st_network,
                        &rt->st_hide_clients, &rt->st_battery, &rt->st_overview,
                        &rt->st_separator, &rt->st_tray, &rt->st_bar, &rt->st_bar_sel,
                        &rt->st_workspaces, &rt->st_box[0], &rt->st_box[1],
                        &rt->st_box[2]};
  for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
    all[i]->radius = profile->config.radius_default;
  for (int i = 0; i < MANGOBAR_MAX_CUSTOM; i++) {
    rt->st_custom[i].radius = profile->config.radius_default;
  }
  // Tags/layout default to pill shape; CSS border-radius overrides this.
  for (int i = 0; i < 5; i++)
    rt->st_tags[i].radius = -1;
  rt->st_layout.radius = -1;
  for (int i = 0; i < 5; i++)
    rt->st_tags[i].center = true;
  rt->st_layout.center = true;
  rt->st_overview.center = true;

  hex_to_pixman(active_fg_color_hex, &rt->st_tags[0].fg);
  hex_to_pixman(active_bg_color_hex, &rt->st_tags[0].bg);
  hex_to_pixman(occupied_fg_color_hex, &rt->st_tags[1].fg);
  hex_to_pixman(occupied_bg_color_hex, &rt->st_tags[1].bg);
  hex_to_pixman(urgent_fg_color_hex, &rt->st_tags[2].fg);
  hex_to_pixman(urgent_bg_color_hex, &rt->st_tags[2].bg);
  hex_to_pixman(empty_fg_color_hex, &rt->st_tags[3].fg);
  hex_to_pixman(empty_bg_color_hex, &rt->st_tags[3].bg);
  hex_to_pixman(inactive_fg_color_hex, &rt->st_tags[4].fg);
  hex_to_pixman(inactive_bg_color_hex, &rt->st_tags[4].bg);
  rt->st_tags_base = rt->st_tags[4]; // #tags as a match() target: its defaults

  hex_to_pixman(layout_fg_color_hex, &rt->st_layout.fg);
  hex_to_pixman(layout_bg_color_hex, &rt->st_layout.bg);
  hex_to_pixman(title_fg_color_hex, &rt->st_title.fg);
  hex_to_pixman(title_bg_color_hex, &rt->st_title.bg);

  hex_to_pixman(cpu_fg_color_hex, &rt->st_cpu.fg);
  hex_to_pixman(cpu_bg_color_hex, &rt->st_cpu.bg);
  hex_to_pixman(mem_fg_color_hex, &rt->st_mem.fg);
  hex_to_pixman(mem_bg_color_hex, &rt->st_mem.bg);
  hex_to_pixman(brightness_fg_color_hex, &rt->st_brightness.fg);
  hex_to_pixman(brightness_bg_color_hex, &rt->st_brightness.bg);
  hex_to_pixman(wireplumber_fg_color_hex, &rt->st_wireplumber.fg);
  hex_to_pixman(wireplumber_bg_color_hex, &rt->st_wireplumber.bg);
  rt->st_wireplumber_muted = rt->st_wireplumber;
  rt->st_wireplumber_disconnected = rt->st_wireplumber;
  hex_to_pixman(clock_fg_color_hex, &rt->st_clock.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_clock.bg);
  for (int i = 0; i < MANGOBAR_MAX_CUSTOM; i++) {
    rt->st_custom[i].fg = rt->st_clock.fg;
    rt->st_custom[i].bg = rt->st_clock.bg;
  }
  hex_to_pixman(clock_fg_color_hex, &rt->st_clock_date.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_clock_date.bg);
  hex_to_pixman(keymode_fg_color_hex, &rt->st_keymode.fg);
  hex_to_pixman(keymode_bg_color_hex, &rt->st_keymode.bg);
  hex_to_pixman(keyboardlayout_fg_color_hex, &rt->st_keyboardlayout.fg);
  hex_to_pixman(keyboardlayout_bg_color_hex, &rt->st_keyboardlayout.bg);
  hex_to_pixman(clock_fg_color_hex, &rt->st_network.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_network.bg);
  // Link-state variants inherit the base defaults; CSS states refine them.
  rt->st_network_connected = rt->st_network;
  rt->st_network_wifi = rt->st_network;
  rt->st_network_ethernet = rt->st_network;
  rt->st_network_disconnected = rt->st_network;
  hex_to_pixman(hide_clients_fg_color_hex, &rt->st_hide_clients.fg);
  hex_to_pixman(hide_clients_bg_color_hex, &rt->st_hide_clients.bg);
  hex_to_pixman(battery_fg_color_hex, &rt->st_battery.fg);
  hex_to_pixman(battery_bg_color_hex, &rt->st_battery.bg);

  hex_to_pixman(tray_fg_color_hex, &rt->st_tray.fg);
  hex_to_pixman(tray_bg_color_hex, &rt->st_tray.bg);

  hex_to_pixman(overview_fg_color_hex, &rt->st_overview.fg);
  hex_to_pixman(overview_bg_color_hex, &rt->st_overview.bg);

  hex_to_pixman(separator_fg_color_hex, &rt->st_separator.fg);
  hex_to_pixman(separator_bg_color_hex, &rt->st_separator.bg);

  hex_to_pixman(middle_bg_color_hex, &rt->st_bar.bg);
  hex_to_pixman(middle_bg_color_hex, &rt->st_bar.fg);
  hex_to_pixman(middle_bg_sel_color_hex, &rt->st_bar_sel.bg);
  hex_to_pixman(middle_bg_sel_color_hex, &rt->st_bar_sel.fg);

  if (!g_style_sheet.loaded)
    return;

  apply_css(&rt->st_tags[0], "tags", "active");
  apply_css(&rt->st_tags[1], "tags", "occupied");
  apply_css(&rt->st_tags[2], "tags", "urgent");
  apply_css(&rt->st_tags[3], "tags", "empty");
  apply_css(&rt->st_tags[4], "tags", "inactive");
  apply_css(&rt->st_tags_base, "tags", NULL);
  static const char *const names[5] = {"active", "occupied", "urgent", "empty",
                                       "inactive"};
  for (int i = 0; i < 5; i++) // "#tags:not(.x)"
    apply_css_resolved(&rt->st_tags[i],
                       style_resolve_classes(&g_style_sheet, "tags", &names[i],
                                             1, false));
  // Hover overlays take only ":hover" rules: base "*" / "#tags" rules here
  // would override the colors of the tag's state (e.g. #tags.empty).
  Style hov_all = style_resolve_state_only(&g_style_sheet, "*", "hover");
  Style hov_tags = style_resolve_state_only(&g_style_sheet, "tags", "hover");
  rt->st_tag_hover_css = style_overlay(&hov_all, &hov_tags);
  {
    static const char *const tag_states[5] = {"active", "occupied", "urgent",
                                              "empty", "inactive"};
    for (int i = 0; i < 5; i++) {
      const char *cls = tag_states[i];
      rt->st_tag_state_hover_css[i] =
          style_resolve_classes(&g_style_sheet, "tags", &cls, 1, true);
      rt->st_tag_state_css[i] =
          style_resolve_classes(&g_style_sheet, "tags", &cls, 1, false);
    }
  }
  apply_css(&rt->st_layout, "layout", NULL);
  apply_css(&rt->st_title, "title", NULL);
  apply_css(&rt->st_clock, "clock", NULL);
  apply_css(&rt->st_clock_date, "clock", NULL);
  apply_css(&rt->st_clock_date, "clock", "date");
  apply_css(&rt->st_cpu, "cpu", NULL);
  apply_css(&rt->st_mem, "mem", NULL);
  apply_css(&rt->st_brightness, "brightness", NULL);
  rt->st_brightness.keep_empty = true; // visible without a "format"
  rt->st_battery.keep_empty = true; // visible (empty) without a battery
  {
    Style wp_base = style_resolve(&g_style_sheet, "wireplumber", NULL);
    Style wp_muted =
        style_resolve_module_only(&g_style_sheet, "wireplumber", "muted");
    apply_css_resolved(&rt->st_wireplumber, wp_base);
    Style wp_disc = style_resolve_module_only(&g_style_sheet, "wireplumber",
                                              "disconnected");
    apply_css_resolved(&rt->st_wireplumber_muted,
                       style_overlay(&wp_base, &wp_muted));
    apply_css_resolved(&rt->st_wireplumber_disconnected,
                       style_overlay(&wp_base, &wp_disc));
  }
  apply_css(&rt->st_keymode, "keymode", NULL);
  apply_css(&rt->st_keyboardlayout, "keyboardlayout", NULL);
  // Network: base #network plus combinable .connected/.disconnected and
  // .wifi/.ethernet states, so a link change can restyle the module.
  {
    Style net_base = style_resolve(&g_style_sheet, "network", NULL);
    Style net_conn =
        style_resolve_module_only(&g_style_sheet, "network", "connected");
    Style net_wifi =
        style_resolve_module_only(&g_style_sheet, "network", "wifi");
    Style net_eth =
        style_resolve_module_only(&g_style_sheet, "network", "ethernet");
    Style net_disc =
        style_resolve_module_only(&g_style_sheet, "network", "disconnected");
    apply_css_resolved(&rt->st_network, net_base);
    Style net_connected = style_overlay(&net_base, &net_conn);
    apply_css_resolved(&rt->st_network_connected, net_connected);
    apply_css_resolved(&rt->st_network_wifi,
                       style_overlay(&net_connected, &net_wifi));
    apply_css_resolved(&rt->st_network_ethernet,
                       style_overlay(&net_connected, &net_eth));
    apply_css_resolved(&rt->st_network_disconnected,
                       style_overlay(&net_base, &net_disc));
  }
  apply_css(&rt->st_hide_clients, "hideclients", NULL);
  apply_css(&rt->st_battery, "battery", NULL);
  apply_css(&rt->st_overview, "overview", NULL);
  {
    ModuleStyle *w = &rt->st_workspaces;
    w->radius = -1;
    w->keep_empty = true;
    // Module-only: global "*" defaults must not leak into the group box.
    apply_css_resolved(w, style_resolve_module_only(&g_style_sheet,
                                                    "workspaces", NULL));
    rt->ws_group = w->bg.alpha || w->bg_gradient || w->pad_l || w->pad_r ||
                   w->margin_l || w->margin_r || w->width > 0 ||
                   w->min_width > 0 || w->width_match || w->min_width_match ||
                   w->pad_l_match || w->pad_r_match;
    for (int i = 0; i < 4 && !rt->ws_group; i++)
      rt->ws_group = w->border_w[i] > 0;
  }
  for (int k = 0; k < 3; k++) {
    // Module-only: "*" defaults do not apply to containers.
    Style bs = style_resolve_module_only(&g_style_sheet, box_ids[k], NULL);
    apply_css_resolved(&rt->st_box[k], bs);
    rt->st_box[k].keep_empty = true;
    rt->box_fg[k] = bs.color_set || bs.vmatch[MV_COLOR];
    rt->box_fw[k] = bs.font_weight_set || bs.font_weight_match;
    rt->box_ta[k] = bs.text_align_set || bs.vmatch[MV_ALIGN];
    for (int i = 0; i < g_style_sheet.rule_count; i++)
      if (!g_style_sheet.rules[i].parent[0] &&
          strcmp(g_style_sheet.rules[i].module, box_ids[k]) == 0)
        rt->box_on[k] = true;
  }
  apply_css(&rt->st_separator, "separator", NULL);
  apply_css(&rt->st_tray, "tray", NULL);
  apply_css(&rt->st_bar, "bar", NULL);
  apply_css(&rt->st_bar_sel, "bar", "sel");
  for (int i = 0; i < profile->config.custom_count; i++) {
    if (!profile->config.customs[i].enabled)
      continue;
    char sel[96];
    snprintf(sel, sizeof(sel), "custom-%s", profile->config.customs[i].name);
    apply_css(&rt->st_custom[i], sel, NULL);
  }

  // match(#module): find the targets, then copy padding /
  // font-weight into the styles that match them (widths: draw_bar)
  for (int i = 0; i < g_style_sheet.match_count; i++) {
    const char *id = style_match_id(&g_style_sheet, i + 1);
    rt->match_tgt[i] = match_target_style(rt, id);
    if (!rt->match_tgt[i])
      style_warn_once("match(#%s): unknown module, ignored", id);
  }
  if (g_style_sheet.match_count) {
    for (int k = 0; k < 3; k++) // containers first: their values are inherited
      if (rt->st_box[k].match_static)
        match_resolve_static(rt, &rt->st_box[k], true, 0);
    box_inherit_targets(rt);
    ModuleStyle *every[] = {
        &rt->st_tags[0], &rt->st_tags[1], &rt->st_tags[2], &rt->st_tags[3],
        &rt->st_tags[4], &rt->st_tags_base, &rt->st_layout, &rt->st_title,
        &rt->st_clock, &rt->st_clock_date, &rt->st_cpu, &rt->st_mem,
        &rt->st_brightness, &rt->st_wireplumber, &rt->st_wireplumber_muted,
        &rt->st_wireplumber_disconnected, &rt->st_keymode,
        &rt->st_keyboardlayout, &rt->st_network, &rt->st_network_connected,
        &rt->st_network_wifi, &rt->st_network_ethernet,
        &rt->st_network_disconnected, &rt->st_hide_clients, &rt->st_battery,
        &rt->st_overview, &rt->st_separator, &rt->st_tray, &rt->st_bar,
        &rt->st_bar_sel, &rt->st_workspaces, &rt->st_box[0], &rt->st_box[1],
        &rt->st_box[2]};
    for (size_t i = 0; i < sizeof(every) / sizeof(every[0]); i++)
      if (every[i]->match_static)
        match_resolve_static(rt, every[i], true, 0);
    for (int i = 0; i < profile->config.custom_count; i++)
      if (rt->st_custom[i].match_static)
        match_resolve_static(rt, &rt->st_custom[i], true, 0);
  }

  // Top margin comes from the #bar CSS margin.
  Style bar_s = style_resolve(&g_style_sheet, "bar", "");
  rt->bar_top = bar_s.margin_top_set ? bar_s.margin_top : 0;
  rt->bar_left = bar_s.margin_left_set ? (uint32_t)bar_s.margin_left : 0;
  rt->bar_right = bar_s.margin_right_set ? (uint32_t)bar_s.margin_right : 0;
  rt->bar_h = (uint32_t)profile->config.bar_height;
}


// Resolve all geometry (with the min-height / min-width constraints that depend on
// the font) for every profile. Needs g_runtimes, g_config_set, g_style_sheet
// and `font` to be set up.
static void init_runtimes(void) {
  int min_h = font->ascent + font->descent + 4;
  for (size_t i = 0; i < g_config_set.count; i++) {
    ProfileRuntime *rt = &g_runtimes[i];
    init_profile_styles(rt, &g_config_set.profiles[i]);
    // Ensure the bar is tall enough for the text (no vertical clipping).
    if ((int)rt->bar_h < min_h)
      rt->bar_h = (uint32_t)min_h;
    // Keep tag/layout buttons at least as wide as the bar is tall.
    for (int j = 0; j < 5; j++)
      rt->st_tags[j].outer_min =
          (int)rt->bar_h + rt->st_tags[j].margin_l + rt->st_tags[j].margin_r;
    rt->st_layout.outer_min =
        (int)rt->bar_h + rt->st_layout.margin_l + rt->st_layout.margin_r;
  }
}

// ---------- Hot reload ----------
// The config file, the CSS file and everything it @imports are watched with
// inotify (on the containing directories, so editors that save through
// rename keep working). A change, or SIGUSR1, re-parses everything into fresh
// objects; only if all of it parses is the result swapped in. Otherwise the
// running setup is kept and the error is logged.
#define RELOAD_DEBOUNCE_MS 100
#define RELOAD_MAX_NAMES 64
static char g_watch_names[RELOAD_MAX_NAMES][NAME_MAX + 1];
static int g_watch_kinds[RELOAD_MAX_NAMES]; // RELOAD_* bits per name
static int g_watch_name_count;

static void reload_watch_file(const char *path, int kind) {
  char tmp[PATH_MAX];
  snprintf(tmp, sizeof(tmp), "%s", path);
  char *slash = strrchr(tmp, '/');
  const char *dir = ".";
  const char *base = tmp;
  if (slash) {
    *slash = '\0';
    dir = tmp[0] ? tmp : "/";
    base = slash + 1;
  }
  if (!*base || strlen(base) > NAME_MAX)
    return;
  bool known = false;
  for (int i = 0; i < g_watch_name_count; i++)
    if (strcmp(g_watch_names[i], base) == 0) {
      g_watch_kinds[i] |= kind;
      known = true;
    }
  if (!known && g_watch_name_count < RELOAD_MAX_NAMES) {
    g_watch_kinds[g_watch_name_count] = kind;
    snprintf(g_watch_names[g_watch_name_count++], NAME_MAX + 1, "%s", base);
  }
  inotify_add_watch(g_reload_fd, dir,
                    IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE |
                        IN_DELETE);
}

// Build the watch set from the config file and the CSS it loaded. Each
// file is watched under its own directory and, when it is a symlink (dotfile
// managers, nix), under its target's directory too.
static void reload_watch_rebuild(void) {
  if (g_reload_fd >= 0)
    close(g_reload_fd);
  g_reload_fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  g_watch_name_count = 0;
  if (g_reload_fd < 0)
    return;
  const char *files[1 + 32];
  int kinds[1 + 32];
  int n = 0;
  if (g_cfg_file[0]) {
    kinds[n] = RELOAD_CONFIG;
    files[n++] = g_cfg_file;
  }
  for (int i = 0; i < style_loaded_file_count() && n < 33; i++) {
    kinds[n] = RELOAD_STYLE;
    files[n++] = style_loaded_file(i);
  }
  for (int i = 0; i < n; i++) {
    reload_watch_file(files[i], kinds[i]);
    char real[PATH_MAX];
    if (realpath(files[i], real) && strcmp(real, files[i]) != 0)
      reload_watch_file(real, kinds[i]);
  }
}

static void reload_read_events(void) {
  char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
  ssize_t len;
  while ((len = read(g_reload_fd, buf, sizeof(buf))) > 0) {
    for (char *p = buf; p < buf + len;) {
      const struct inotify_event *ev = (const struct inotify_event *)p;
      p += sizeof(*ev) + ev->len;
      if (!ev->len)
        continue;
      for (int i = 0; i < g_watch_name_count; i++) {
        if (strcmp(g_watch_names[i], ev->name) == 0) {
          // Honor "hot-reload-config" / "hot-reload-style" of the running
          // config (first profile).
          const MangoConfig *c = &g_config_set.profiles[0].config;
          int k = g_watch_kinds[i];
          if (!c->hot_reload_config)
            k &= ~RELOAD_CONFIG;
          if (!c->hot_reload_style)
            k &= ~RELOAD_STYLE;
          if (k) {
            g_reload_pend |= k;
            g_reload_at = now_ms() + RELOAD_DEBOUNCE_MS; // restart quiet period
          }
          break;
        }
      }
    }
  }
}

static void reload_signal_handler(int signo) {
  g_reload_sig = 1;
  if (signal_fd >= 0) {
    uint64_t one = 1;
    ssize_t r = write(signal_fd, &one, sizeof(one));
    (void)r;
  }
}

// css file for a config: -s wins, then the config's "css", then defaults.
static const char *reload_css_file(const MangoConfig *base, char *buf,
                                   size_t sz) {
  if (g_opt_css[0])
    return g_opt_css;
  if (base->css_path[0])
    return base->css_path;
  if (style_find_default_path(buf, sz) == 0)
    return buf;
  return NULL;
}

// Read a whole file into a malloc string; NULL on failure.
static char *read_text_file(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f)
    return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *buf = sz < 0 ? NULL : malloc((size_t)sz + 1);
  if (buf) {
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
  }
  fclose(f);
  return buf;
}

// do_cfg / do_css select what is re-read from disk. Whatever is not re-read
// keeps its last applied state (the stored config text, the running sheet).
static void reload_all(bool do_cfg, bool do_css) {
  char *new_text = NULL;
  char err[512];
  MangoConfigSet ns;
  memset(&ns, 0, sizeof(ns));
  ns.default_index = -1;

  // 1. Parse the new config.
  int rc;
  if (do_cfg && g_cfg_file[0]) {
    new_text = read_text_file(g_cfg_file);
    if (!new_text) {
      fprintf(stderr, "mangobar: reload: cannot read %s (keeping previous)\n",
              g_cfg_file);
      return;
    }
    rc = mango_config_set_parse(&ns, new_text, err, sizeof(err));
  } else {
    rc = mango_config_set_parse(
        &ns, g_cfg_text ? g_cfg_text : default_config_jsonc, err, sizeof(err));
  }
  if (rc != 0) {
    free(new_text);
    fprintf(stderr, "mangobar: reload: config error: %s (keeping previous)\n",
            err);
    return;
  }
  if (ns.count == 0) {
    fprintf(stderr, "mangobar: reload: empty configuration (keeping previous)\n");
    free(new_text);
    mango_config_set_destroy(&ns);
    return;
  }

  // 2. Parse the new style sheet.
  MangoConfig *base = &ns.profiles[0].config;
  StyleSheet *nss = malloc(sizeof(*nss));
  ProfileRuntime *nrt = calloc(ns.count, sizeof(ProfileRuntime));
  if (!nss || !nrt) {
    fprintf(stderr, "mangobar: reload: out of memory (keeping previous)\n");
    free(new_text);
    free(nss);
    free(nrt);
    mango_config_set_destroy(&ns);
    return;
  }
  style_sheet_init(nss);
  char css_buf[512];
  const char *css_file = NULL;
  if (!do_css) {
    *nss = g_style_sheet; // style reload disabled/not requested: keep it
  } else if ((css_file = reload_css_file(base, css_buf, sizeof(css_buf)))) {
    if (style_sheet_load(nss, css_file) != 0) {
      fprintf(stderr, "mangobar: reload: cannot load css %s (keeping previous)\n",
              css_file);
      goto fail;
    }
  } else {
    style_sheet_parse(nss, default_style_css);
  }

  // 3. Load the new font.
  char fb[sizeof(g_font_base)];
  snprintf(fb, sizeof(fb), "%s", style_font_string(nss, base->font));
  struct fcft_font *nf = fcft_from_name(1, (const char *[]){fb}, NULL);
  if (!nf) {
    snprintf(fb, sizeof(fb), "%s", base->font);
    nf = fcft_from_name(1, (const char *[]){fb}, NULL);
  }
  if (!nf) {
    fprintf(stderr, "mangobar: reload: failed to load font (keeping previous)\n");
    goto fail;
  }

  // 4. Everything parsed: swap it in.
  tooltip_hide();
  if (popup.open)
    menu_close();

  MangoConfigSet old_set = g_config_set;
  ProfileRuntime *old_rt = g_runtimes;
  struct fcft_font *old_font = font;

  // Keep the last output of unchanged custom modules so they do not blank
  // out until their command has run again.
  for (size_t i = 0; i < ns.count && i < old_set.count; i++) {
    MangoConfig *nc = &ns.profiles[i].config;
    const MangoConfig *oc = &old_set.profiles[i].config;
    for (int j = 0; j < nc->custom_count; j++)
      for (int k = 0; k < oc->custom_count; k++)
        if (!strcmp(nc->customs[j].name, oc->customs[k].name) &&
            !strcmp(nc->customs[j].exec, oc->customs[k].exec)) {
          snprintf(nc->customs[j].output, sizeof(nc->customs[j].output), "%s",
                   oc->customs[k].output);
          break;
        }
    profile_custom_force_refresh(&ns.profiles[i]);
  }

  if (new_text) {
    free(g_cfg_text);
    g_cfg_text = new_text;
    new_text = NULL;
  }
  g_config_set = ns;
  g_runtimes = nrt;
  g_style_sheet = *nss;
  free(nss);
  g_cfg_ptr = &g_config_set.profiles[0].config;
  g_draw_font = NULL;
  font_cache_reset();
  font = nf;
  snprintf(g_font_base, sizeof(g_font_base), "%s", fb);
  init_runtimes();
  fcft_destroy(old_font);

  // Custom module signals are indexed by profile; rebuild the map. Handlers
  // of signals no longer used stay installed (default action would kill us).
  custom_signal_count = 0;
  memset((void *)custom_signal_dirty, 0, sizeof(custom_signal_dirty));
  register_custom_signals();

  // 5. Re-attach every bar to its (new) profile. The old profile and runtime
  // are still alive here, so geometry can be compared.
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    MangoConfigProfile *op = bar->profile;
    ProfileRuntime *ort = bar->rt;
    MangoConfigProfile *np = NULL;
    MangoConfigMatch mt = bar->name
        ? mango_config_set_match(&g_config_set, bar->name, &np)
        : MANGO_CONFIG_NO_MATCH;
    memset(bar->alt_on, 0, sizeof(bar->alt_on));
    bar->tray_hotspot_count = 0;
    bar->hotspot_count = 0;
    if (mt == MANGO_CONFIG_MATCH_ENABLED && np) {
      ProfileRuntime *rt = &g_runtimes[np - g_config_set.profiles];
      bool same_geom = bar->active && op && ort &&
          ort->bar_h == rt->bar_h && ort->bar_top == rt->bar_top &&
          op->config.layer == np->config.layer &&
          op->config.buffer_scale == np->config.buffer_scale;
      bar->profile = np;
      bar->rt = rt;
      if (bar->active && !same_geom)
        bar_destroy_surface(bar);
      if (!bar->active) {
        bar_create_surface(bar);
      } else {
        if (op->config.tag_count != np->config.tag_count)
          bar->tag_count = np->config.tag_count;
        bar_clear_slots(bar);
        memset(&bar->anim, 0, sizeof(bar->anim));
        bar->paint_all = true;
        bar->redraw = true;
      }
    } else {
      if (bar->active)
        bar_destroy_surface(bar);
      bar->profile = NULL;
      bar->rt = NULL;
    }
  }

  mango_config_set_destroy(&old_set);
  free(old_rt);

  // Re-sample polled modules against the new config and watch the new files.
  sys_refresh = true;
  reload_watch_rebuild();
  fprintf(stderr, "mangobar: reloaded%s%s\n", do_cfg ? " config" : "",
          do_css ? " style" : "");
  return;

fail:
  free(new_text);
  free(nss);
  free(nrt);
  mango_config_set_destroy(&ns);
  // The CSS loader may have replaced the watched-file list; restore it.
  reload_watch_rebuild();
}

static void reload_tick(void) {
  if (g_reload_at && now_ms() >= g_reload_at) {
    g_reload_at = 0;
    int pend = g_reload_pend;
    g_reload_pend = 0;
    if (pend)
      reload_all(pend & RELOAD_CONFIG, pend & RELOAD_STYLE);
  }
}

// Start watching after the initial load. css_file is what main() loaded (or
// NULL for the built-in style).
static void reload_init(const char *css_file) {
  (void)css_file; // the loaded file list was recorded by the style loader
  reload_watch_rebuild();
  struct sigaction sa;
  memset(&sa, 0, sizeof(sa));
  sa.sa_handler = reload_signal_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART;
  sigaction(SIGUSR1, &sa, NULL);
}

int main(int argc, char **argv) {
#ifdef __GLIBC__
  // One arena (the PipeWire thread would otherwise get its own), and hand big
  // blocks straight back to the OS.
  mallopt(M_ARENA_MAX, 1);
  mallopt(M_MMAP_THRESHOLD, 64 * 1024);
  mallopt(M_TRIM_THRESHOLD, 128 * 1024);
#endif
  // Honor the user's locale for strftime (e.g. Chinese month/day names).
  setlocale(LC_TIME, "");

  // Command-line overrides.
  const char *opt_config = NULL;
  const char *opt_css = NULL;
  int opt;
  while ((opt = getopt(argc, argv, "hvc:s:")) != -1) {
    switch (opt) {
      case 'h':
        print_usage(argv[0]);
        return 0;
      case 'v':
        printf("mangobar %s\n", MANGOBAR_VERSION);
        return 0;
      case 'c':
        opt_config = optarg;
        break;
      case 's':
        opt_css = optarg;
        break;
      default:
        print_usage(argv[0]);
        return 1;
    }
  }

  if (opt_css)
    snprintf(g_opt_css, sizeof(g_opt_css), "%s", opt_css);

  // Load external JSONC config (a single object or a root array of
  // profiles).
  char err[512];
  char cfg_buf[512];
  const char *cfg_file;
  if (opt_config) {
    if (access(opt_config, R_OK) != 0) {
      fprintf(stderr, "mangobar: cannot read config file: %s\n", opt_config);
      return 1;
    }
    cfg_file = opt_config;
  } else {
    cfg_file = mango_config_find_default(cfg_buf, sizeof(cfg_buf));
  }
  if (cfg_file) {
    snprintf(g_cfg_file, sizeof(g_cfg_file), "%s", cfg_file);
    if (mango_config_set_load(&g_config_set, cfg_file, err, sizeof(err)) != 0) {
      fprintf(stderr, "mangobar: config error: %s\n", err);
      return 1;
    }
    g_cfg_text = read_text_file(cfg_file);
    fprintf(stderr, "Loaded config: %s\n", cfg_file);
  } else {
    if (mango_config_set_parse(&g_config_set, default_config_jsonc, err,
                               sizeof(err)) != 0) {
      fprintf(stderr, "mangobar: config error: %s\n", err);
      return 1;
    }
    fprintf(stderr, "Using built-in default config\n");
  }

  // Defensive check for an empty configuration set.
  if (g_config_set.count == 0) {
    fprintf(stderr, "mangobar: empty configuration, exiting\n");
    return 0;
  }

  // Global baseline config for shared system sampling (CPU/mem/volume/clock).
  g_cfg_ptr = &g_config_set.profiles[0].config;

  // One profile runtime per config profile.
  g_runtimes = calloc(g_config_set.count, sizeof(ProfileRuntime));
  if (!g_runtimes) {
    fprintf(stderr, "mangobar: out of memory allocating profiles\n");
    return 1;
  }

  // Load the shared CSS style sheet. A single root object keeps its inline
  // css/style path; profile arrays use shared/default CSS.
  style_sheet_init(&g_style_sheet);
  char css_buf[512];
  const char *css_file = NULL;
  MangoConfig *base = &g_config_set.profiles[0].config;
  if (opt_css) {
    if (access(opt_css, R_OK) != 0) {
      fprintf(stderr, "mangobar: cannot read css file: %s\n", opt_css);
      return 1;
    }
    css_file = opt_css;
  } else if (base->css_path[0]) {
    css_file = base->css_path;
  } else if (style_find_default_path(css_buf, sizeof(css_buf)) == 0) {
    css_file = css_buf;
  }
  if (css_file) {
    style_sheet_load(&g_style_sheet, css_file);
  } else {
    style_sheet_parse(&g_style_sheet, default_style_css);
    fprintf(stderr, "Using built-in default CSS\n");
  }

  // The font is shared across outputs; fall back to the first profile's font.
  fcft_init(FCFT_LOG_COLORIZE_AUTO, 0, FCFT_LOG_CLASS_ERROR);
  snprintf(g_font_base, sizeof(g_font_base), "%s",
           style_font_string(&g_style_sheet, base->font));
  font = fcft_from_name(1, (const char *[]){g_font_base}, NULL);
  if (!font) {
    // Fall back to the config font if the CSS font fails
    snprintf(g_font_base, sizeof(g_font_base), "%s", base->font);
    font = fcft_from_name(1, (const char *[]){g_font_base}, NULL);
  }
  if (!font) {
    fprintf(stderr, "Failed to load fonts\n");
    return 1;
  }

  // Resolve styles and geometry for every profile.
  init_runtimes();

  display = wl_display_connect(NULL);
  if (!display)
    return 1;
  wl_list_init(&bar_list);

  struct wl_registry *registry = wl_display_get_registry(display);
  wl_registry_add_listener(registry, &registry_listener, NULL);
  wl_display_roundtrip(display);
  if (!compositor || !shm || !layer_shell || !output_manager)
    return 1;

  if (!cursor_shape_manager) {
    fprintf(stderr,
            "mangobar: compositor does not support cursor-shape-v1\n");
    return 1;
  }

  ipc_connect();
  if (ipc_fd >= 0) {
    wl_display_roundtrip(display);
    ipc_subscribe();
  }
  update_system_info();
  update_custom_modules();
  register_custom_signals();
  reload_init(css_file);
  signal(SIGTERM, exit);
  signal(SIGINT, exit);
  signal(SIGCHLD, SIG_IGN); // reap action command children

  event_loop();
  if (popup.open)
    menu_close();
  if (ipc_fd >= 0)
    close(ipc_fd);
  if (tray)
    tray_destroy(tray);
  if (wpa_loop) {
    g_main_loop_quit(wpa_loop);
    if (wpa_thread_started)
      pthread_join(wpa_thread, NULL);
    g_main_loop_unref(wpa_loop);
  }
  if (wpa_ctx)
    g_main_context_unref(wpa_ctx);
  if (wpa_event_fd >= 0)
    close(wpa_event_fd);
  if (signal_fd >= 0)
    close(signal_fd);
  if (g_udev_mon)
    udev_monitor_unref(g_udev_mon);
  if (g_udev)
    udev_unref(g_udev);
  fcft_destroy(font);
  fcft_fini();
  wl_display_disconnect(display);
  mango_config_set_destroy(&g_config_set);
  free(g_runtimes);
  return 0;
}
