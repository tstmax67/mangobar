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

// ---------- Tray item filtering ("pinned" / "hidden") ----------
enum { TRAY_IN_BAR, TRAY_IN_POPUP };

static bool tray_rule_hit(const char rules[][MANGOBAR_TRAY_RULE_LEN], int n,
                          MangobarTrayItem *it) {
  const char *names[2] = {tray_item_name(it), tray_item_title(it)};
  for (int i = 0; i < n; i++)
    for (int k = 0; k < 2; k++)
      if (names[k] && *names[k] &&
          fnmatch(rules[i], names[k], FNM_CASEFOLD) == 0)
        return true;
  return false;
}

// Visible tray items for one place: the bar (pinned) or the popup (the rest).
// Hidden items are in neither. The result is a static array.
static MangobarTrayItem **tray_items(int where, int *count) {
  static MangobarTrayItem *out[MANGOBAR_TRAY_MAX_ITEMS];
  *count = 0;
  int n = 0;
  MangobarTrayItem **all = tray_visible_items(tray, &n);
  for (int i = 0; i < n; i++) {
    if (tray_rule_hit(g_cfg.tray_hidden, g_cfg.tray_hidden_count, all[i]))
      continue;
    bool pin =
        tray_rule_hit(g_cfg.tray_pinned, g_cfg.tray_pinned_count, all[i]);
    if (pin == (where == TRAY_IN_BAR))
      out[(*count)++] = all[i];
  }
  return out;
}

// ---------- Pinned item boxes ("#tray-item") ----------
// Every pinned icon sits in its own box, styled like a module by "#tray-item".
// ".<class>" narrows a rule to one item: its SNI Id or Title, lowercased with
// every character outside [a-z0-9_-] replaced by "-" (so "Steam" is ".steam"
// and "org.kde.foo" is ".org-kde-foo"). Styled like any module: "*", then
// "#modules-<side> *" of the container that lists "tray", then "#tray-item".
static void tray_class_name(const char *src, char *out, size_t sz) {
  size_t o = 0;
  for (const char *p = src ? src : ""; *p && o + 1 < sz; p++) {
    unsigned char c = (unsigned char)*p;
    out[o++] = (c >= 'A' && c <= 'Z') ? (char)(c + 32)
               : (isalnum(c) || c == '_' || c == '-') ? (char)c
                                                       : '-';
  }
  out[o] = '\0';
}

static const char *module_container(const ProfileRuntime *rt, const char *module);

static ModuleStyle tray_item_style(MangobarTrayItem *it, bool hover) {
  ModuleStyle ms = {0};
  char cn[2][64];
  const char *cls[2];
  int nc = 0;
  const char *src[2] = {tray_item_name(it), tray_item_title(it)};
  for (int i = 0; i < 2; i++) {
    if (!src[i] || !*src[i])
      continue;
    tray_class_name(src[i], cn[nc], sizeof(cn[nc]));
    cls[nc] = cn[nc];
    nc++;
  }
  const char *box = module_container(g_rt, "tray");
  Style s = style_resolve_in_container(&g_style_sheet, box, "tray-item", NULL);
  Style c = style_resolve_classes(&g_style_sheet, "tray-item", cls, nc, false);
  s = style_overlay(&s, &c);
  if (hover) {
    // "*:hover", "#modules-<side> *:hover", then "#tray-item:hover"
    Style h = style_resolve_state_only(&g_style_sheet, "*", "hover");
    s = style_overlay(&s, &h);
    h = style_resolve_container_state(&g_style_sheet, box, "hover");
    s = style_overlay(&s, &h);
    h = style_resolve_state_only(&g_style_sheet, "tray-item", "hover");
    s = style_overlay(&s, &h);
    h = style_resolve_classes(&g_style_sheet, "tray-item", cls, nc, true);
    s = style_overlay(&s, &h);
  }
  apply_css_resolved(&ms, s);
  // A pinned item's box is sized by its icon plus padding and margins only:
  // width / min-width / max-width (and match() of them) have no effect here,
  // so drop them rather than let them reach the cache key or the animation.
  ms.width = ms.min_width = ms.max_width = 0;
  ms.width_match = ms.min_width_match = 0;
  ms.match_dim = false;
  return ms;
}

static bool tray_boxed(void);

static bool tray_item_hovered(const Bar *bar, MangobarTrayItem *it) {
  const char *id = tray_item_id(it);
  return id && bar->hover_tray[0] && strcmp(id, bar->hover_tray) == 0;
}

// Resolve every pinned item's box for this frame. The target style (with
// :hover) goes through the same transition / @keyframes engine as the other
// modules, so the box properties it draws animate: background, border-radius,
// padding-left / -right and margin-left / -right. Must run between
// anim_frame_begin() and anim_frame_end(), before any width is measured.
static void tray_anim_update(Bar *bar, uint64_t now) {
  bar->tray_frame_count = 0;
  if (!tray)
    return;
  int n = 0;
  MangobarTrayItem **items = tray_items(TRAY_IN_BAR, &n);
  for (int i = 0; i < n && i < MANGOBAR_TRAY_MAX_ITEMS; i++) {
    const char *id = tray_item_id(items[i]);
    ModuleStyle target = tray_item_style(items[i], tray_item_hovered(bar, items[i]));
    char ident[112];
    snprintf(ident, sizeof(ident), "t:%s", id ? id : "");
    bar->tray_frames[i].item = items[i];
    anim_apply(&bar->anim, &g_style_sheet, ident, &target, (int)g_rt->bar_h, now,
               &bar->tray_frames[i].st);
    bar->tray_frame_count = i + 1;
  }
}

// The style a pinned item's box is drawn with right now (animated). Falls back
// to the target style for an item tray_anim_update() has not seen.
static ModuleStyle tray_item_frame(const Bar *bar, MangobarTrayItem *it) {
  for (int i = 0; i < bar->tray_frame_count; i++)
    if (bar->tray_frames[i].item == it)
      return bar->tray_frames[i].st;
  return tray_item_style(it, tray_item_hovered(bar, it));
}

// With any "#tray-item" rule the pinned icons are standalone boxes: the
// "#tray" box (background, border, padding, margin) is then only the popup
// button's, and nothing is drawn behind the icons but their own boxes.
static bool tray_boxed(void) {
  for (int i = 0; i < g_style_sheet.rule_count; i++)
    if (strcmp(g_style_sheet.rules[i].module, "tray-item") == 0)
      return true;
  return false;
}

// Padding / margins of the box around all pinned icons.
static int tray_group_pad_l(void) {
  if (tray_boxed())
    return 0;
  return g_rt->st_tray.pad_l > 0 ? g_rt->st_tray.pad_l : g_cfg.tray_pad;
}
static int tray_group_pad_r(void) {
  if (tray_boxed())
    return 0;
  return g_rt->st_tray.pad_r > 0 ? g_rt->st_tray.pad_r : g_cfg.tray_pad;
}
static int tray_group_margin_l(void) {
  return tray_boxed() ? 0 : g_rt->st_tray.margin_l;
}
static int tray_group_margin_r(void) {
  return tray_boxed() ? 0 : g_rt->st_tray.margin_r;
}

// Width of one pinned item's cell: margins + padding around the icon.
static int tray_cell_width(const ModuleStyle *ms, int tsize) {
  return ms->margin_l + ms->pad_l + tsize + ms->pad_r + ms->margin_r;
}

// Icon size of the pinned icons in the bar.
static int tray_bar_icon_size(void) {
  if (g_cfg.tray_icon_size > 0)
    return g_cfg.tray_icon_size;
  int s = (int)g_rt->bar_h * 2 / 3;
  return s < 8 ? 8 : s;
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
  int w = (int)tw < st->min_width ? st->min_width : (int)tw;
  return w < st->hold_w ? st->hold_w : w;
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
  uint32_t tw = text_metrics_w(st->font_weight, st->font_size, text, &mn, &mx);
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
                         uint32_t y, pixman_image_t *raster, uint32_t buf_h) {
  if (!text || (!*text && !st->keep_empty))
    return;
  int32_t mn = 0, mx = 0;
  uint32_t tw = text_metrics_w(st->font_weight, st->font_size, text, &mn, &mx);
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
          PIXMAN_OP_OVER, raster, &st->bg, 1,
          &(pixman_box32_t){.x1 = (int)(x1 * s) - g_ras_x,
                            .x2 = (int)(x2 * s) - g_ras_x,
                            .y1 = (int)(g_rt->bar_top * s) - g_ras_y,
                            .y2 = (int)((g_rt->bar_top + buf_h) * s) - g_ras_y});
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
    if (bar_bg_cr) // the background must be in memory before blending on it
      cairo_surface_flush(cairo_get_target(bar_bg_cr));
    draw_text(text, text_x, y, raster, &st->fg, &st->bg, max_x,
              st->font_weight, st->font_size);
  }
}

// Layout shown by a bar (g_cfg_ptr must be that bar's config).
static int bar_layout(const Bar *bar) {
  int f = bar->layout_sel - 1;
  return f >= 0 && f <= g_cfg.layout_count ? f : 0;
}

// Snapshot what is on screen so draw_bar can roll it out.
static void layout_rotate_start(Bar *bar, int dir) {
  pixman_image_t *src = bar->cache;
  if (g_cfg.rotate_ms <= 0 || !src)
    return;
  int w = pixman_image_get_width(src), h = pixman_image_get_height(src);
  pixman_image_t *copy =
      pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
  if (!copy)
    return;
  pixman_image_composite32(PIXMAN_OP_SRC, src, NULL, copy, 0, 0, 0, 0, 0, 0, w,
                           h);
  if (bar->rot_from)
    pixman_image_unref(bar->rot_from);
  bar->rot_from = copy;
  memcpy(bar->rot_x0, bar->side_x0, sizeof(bar->rot_x0));
  memcpy(bar->rot_x1, bar->side_x1, sizeof(bar->rot_x1));
  bar->rot_start = 0;
  bar->rot_dir = dir;
}

// arg: "next", "prev", "default" or a layout name. Unknown names do nothing.
static void layout_switch(Bar *bar, const char *arg) {
  // Ignore switches until the running rotation has finished.
  if (!bar->profile || !*arg || bar->rot_from)
    return;
  g_cfg_ptr = &bar->profile->config;
  int n = g_cfg.layout_count + 1, cur = bar_layout(bar), to = -1;
  if (strcmp(arg, "next") == 0)
    to = (cur + 1) % n;
  else if (strcmp(arg, "prev") == 0)
    to = (cur + n - 1) % n;
  else if (strcmp(arg, "default") == 0 ||
           strcmp(arg, g_cfg.default_layout_name) == 0)
    to = 0;
  else
    for (int i = 0; i < g_cfg.layout_count && to < 0; i++)
      if (strcmp(arg, g_cfg.layouts[i].name) == 0)
        to = i + 1;
  if (to < 0 || to == cur)
    return;
  bool back = strcmp(arg, "prev") == 0 || (strcmp(arg, "next") && to < cur);
  layout_rotate_start(bar, back ? -1 : 1);
  bar->rot_static = 0;
  for (int k = 0; k < 3; k++) {
    int an, bn;
    const int *a = mango_layout_order(&g_cfg, cur, k, &an);
    const int *b = mango_layout_order(&g_cfg, to, k, &bn);
    if (an == bn && memcmp(a, b, sizeof(*a) * (size_t)an) == 0)
      bar->rot_static |= 1u << k;
  }
  bar->layout_sel = to + 1;
  bar->layout_due_ms = 0; // restart the auto-rotate period
  bar->redraw = true;
}

static int alt_index(const char *module) {
  for (int i = 0; i < g_cfg.alt_count; i++)
    if (strcmp(g_cfg.alts[i].module, module) == 0)
      return i;
  return -1;
}

// The "format-hover" of `module`, or NULL. battery#<device> without its own
// inherits the "battery" one.
static const char *hover_cfg(const char *module) {
  for (int i = 0; i < g_cfg.hover_count; i++)
    if (strcmp(g_cfg.hovers[i].module, module) == 0)
      return g_cfg.hovers[i].fmt;
  if (strncmp(module, "battery#", 8) == 0)
    return hover_cfg("battery");
  return NULL;
}

// The "format-hover" to draw `module` with right now, or NULL.
static const char *hover_fmt(const char *module, const Bar *bar) {
  if (!bar->hover_text || strcmp(module, bar->hover_module) != 0)
    return NULL;
  return hover_cfg(module);
}

// Forget a shown or pending hover text.
static void hover_text_reset(Bar *bar) {
  if (bar->hover_text)
    bar->redraw = true;
  bar->hover_text = false;
  bar->hover_since = 0;
}

// ms until the pending hover text is due, or -1.
static int hover_text_wait_ms(const Bar *bar) {
  if (!bar || !bar->profile || !bar->hover_since)
    return -1;
  uint64_t due =
      bar->hover_since + (uint64_t)bar->profile->config.hover_delay_ms;
  uint64_t now = now_ms();
  return due > now ? (int)(due - now) + 1 : 0;
}

// Show the hover text once the pointer has rested long enough on a module.
static void hover_text_tick(Bar *bar, double x) {
  if (hover_text_wait_ms(bar) != 0)
    return;
  bar->hover_since = 0;
  g_cfg_ptr = &bar->profile->config;
  if (!hover_cfg(bar->hover_module))
    return;
  for (int i = 0; i < bar->hotspot_count; i++) {
    const Hotspot *h = &bar->hotspots[i];
    if (x >= h->x1 && x < h->x2 &&
        strcmp(h->module, bar->hover_module) == 0) {
      bar->hover_w = h->x2 - h->x1;
      bar->hover_text = true;
      bar->redraw = true;
      return;
    }
  }
}

// Format string with format-hover, or format-alt when toggled, applied.
static const char *module_fmt(const char *module, const char *fallback,
                              const Bar *bar) {
  const char *hover = hover_fmt(module, bar);
  if (hover)
    return hover;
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
  // An empty "format-hover" result must not hide the module under the pointer
  if (!dst[0] && hover_fmt(name, bar))
    snprintf(dst, dstsz, " ");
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
                           dx * scale - g_ras_x, dy * scale - g_ras_y, ds, ds);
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
  uint32_t gap_after; // space to the next sibling (container / group gap)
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

// Cut marker for a module: its own "ellipsis" or else the global one.
static const char *module_ellipsis(const char *module) {
  if (module)
    for (int i = 0; i < g_cfg.ellipsis_count; i++)
      if (strcmp(g_cfg.ellipses[i].module, module) == 0)
        return g_cfg.ellipses[i].text;
  return g_cfg.ellipsis;
}

// Truncate text (with the ellipsis) so that its width plus `extra` fits in
// `avail`, keeping at least one character. Every probe shapes a string, so
// start from the cut point the full line suggests (a few probes, not dozens).
static void fit_text_width(const char *text, char *out, size_t outsz,
                           uint32_t avail, uint32_t extra, const char *weight,
                           double fsize, const char *ellipsis) {
  char tmp[256];
  int32_t mn, mx;
  truncate_utf8_string(tmp, text, sizeof(tmp), 256, ellipsis);
  if (text_metrics_w(weight, fsize, tmp, &mn, &mx) + extra > avail) {
    int chars = 0;
    for (const char *p = text; *p && p - text < 255; p++)
      chars += ((unsigned char)*p & 0xC0) != 0x80;
    int ew = ellipsis && *ellipsis
                 ? (int)text_metrics_w(weight, fsize, ellipsis, &mn, &mx)
                 : 0;
    int at = text_index_at(weight, fsize, tmp,
                           (int)avail - (int)extra - (ellipsis ? ew : 0));
    int guess = 0;
    for (int i = 0; i < at && text[i]; i++)
      guess += ((unsigned char)text[i] & 0xC0) != 0x80;
    // lo fits (or is the one-character floor), hi does not. Gallop from the
    // guess to bracket the answer, then bisect.
    int lo = 1, hi = chars, step = 1;
    int k = guess < 2 ? 2 : guess;
    bool up = false, down = false;
    while (hi - lo > 1) {
      if (k <= lo || k >= hi || (up && down))
        k = lo + (hi - lo) / 2;
      truncate_utf8_string(tmp, text, sizeof(tmp), k, ellipsis);
      if (text_metrics_w(weight, fsize, tmp, &mn, &mx) + extra <= avail) {
        lo = k;
        up = true;
        k += step;
      } else {
        hi = k;
        down = true;
        k -= step;
      }
      step *= 2;
    }
    truncate_utf8_string(tmp, text, sizeof(tmp), lo, ellipsis);
  }
  snprintf(out, outsz, "%s", tmp);
}

// Truncate text so its rendered width (with the ellipsis) is at most max_px.
static void truncate_text_to_width(char *dest, const char *src,
                                   size_t dest_size, uint32_t max_px,
                                   const char *weight, double fsize,
                                   const char *ellipsis) {
  fit_text_width(src, dest, dest_size, max_px, 0, weight, fsize, ellipsis);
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
