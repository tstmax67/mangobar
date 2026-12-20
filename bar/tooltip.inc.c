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
  int pad_l, pad_r, pad_t, pad_b;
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
  bool for_popup;          // belongs to an icon of the tray popup, not the bar
  int below;               // for_popup: bottom edge of the popup (output-local)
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

// Expand the tray "item-tooltip-format" for one item.
static void tray_item_tooltip(const char *fmt, MangobarTrayItem *ti,
                              const char *id, char *out, size_t n) {
  const char *tname = ti && tray_item_name(ti) ? tray_item_name(ti) : "";
  const char *ttitle = ti && tray_item_title(ti) ? tray_item_title(ti) : "";
  const FmtArg a[] = {{"{id}", id}, {"{name}", tname},
                      {"{title}", ttitle}, {"{}", id}};
  format_expand(fmt, a, LENGTH(a), out, n);
}

// Build the tooltip text for a module; returns false when there is none.
// A module only gets a tooltip when it has "tooltip-format", except clock,
// title and network, which keep a built-in default. "tooltip": false disables any of them.
// The tray is the exception: only its items have one,
// shown when "item-tooltip-format" is set.
static bool tooltip_text_raw(Bar *bar, const Hotspot *h, char *out, size_t n) {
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
  } else if (!strcmp(m, "mpd")) {
    fmt = mpd_pick_format(&g_cfg, fmt, true);
    if (!fmt || !fmt[0])
      return false;
    mpd_render(&g_cfg, fmt, out, n);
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
    // Only items have a tooltip. The popup button's hotspot text is its arrow
    // glyph, not an item id, so it names no item and gets none.
    MangobarTrayItem *one = find_tray_item(h->text);
    if (!one)
      return false;
    tray_item_tooltip(fmt, one, h->text, out, n);
  } else if (!strcmp(m, "clock") || !strcmp(m, "clock.date")) {
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    format_time(out, n, fmt ? fmt : "%A, %d %B %Y\n%H:%M:%S", &tmv);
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

// Cut every line of the tooltip to "tooltip-max-length" characters (per
// module, falling back to the global value; 0 = unlimited).
static bool tooltip_text(Bar *bar, const Hotspot *h, char *out, size_t n) {
  if (!tooltip_text_raw(bar, h, out, n))
    return false;
  const MangoTooltipFormat *tf = tooltip_cfg(h->module);
  int lim = tf && tf->max_len >= 0 ? tf->max_len : g_cfg.tooltip_max_len;
  if (lim <= 0)
    return true;
  const char *el = module_ellipsis(h->module);
  char res[512], line[512];
  size_t rl = 0;
  for (const char *p = out; *p;) {
    const char *e = strchr(p, '\n');
    size_t len = e ? (size_t)(e - p) : strlen(p);
    if (len >= sizeof(line))
      len = sizeof(line) - 1;
    memcpy(line, p, len);
    line[len] = '\0';
    char cut[512];
    truncate_utf8_string(cut, line, sizeof(cut), lim, el);
    size_t cl = strlen(cut);
    if (rl + cl + 2 > sizeof(res))
      break;
    memcpy(res + rl, cut, cl);
    rl += cl;
    p += len;
    if (*p == '\n') {
      res[rl++] = '\n';
      p++;
    }
  }
  res[rl] = '\0';
  snprintf(out, n, "%s", res);
  return out[0] != '\0';
}

// Tooltip style, per property: #tooltip, then "#<module> #tooltip", then the
// built-in defaults.
static Style tooltip_style(void) {
  Style base = style_resolve_star(&g_style_sheet,
                                  STAR_COLOR | STAR_BG | STAR_BORDER |
                                      STAR_RADIUS | STAR_PAD | STAR_SIZE |
                                      STAR_ALIGN);
  Style tt = style_resolve_module_only(&g_style_sheet, "tooltip", "");
  Style st = style_overlay(&base, &tt);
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
  double rad = 0;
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
  menu_draw_text(cr, tip.text, tip.text_x, tip.pad_t, fg_r, fg_g, fg_b);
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
  tip.pad_t = pst.padding_top_set ? pst.padding_top : MENU_PAD_V;
  tip.pad_b = pst.padding_bottom_set ? pst.padding_bottom : MENU_PAD_V;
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
  tip.height = th + tip.pad_t + tip.pad_b;
  int bar_h = bar->logical_h ? (int)bar->logical_h : (int)(bar->height / tip.scale);
  // margin-top / -left / -right offset the box like #tray-popup's do
  int mt = pst.margin_top_set ? pst.margin_top : TOOLTIP_GAP;
  int mlf = pst.margin_left_set ? pst.margin_left : 0;
  int mrt = pst.margin_right_set ? pst.margin_right : 0;
  int ml = tip.x - (int)tip.width / 2 + mlf - mrt;
  if (ml + (int)tip.width > bar->out_w - mrt)
    ml = bar->out_w - mrt - (int)tip.width;
  if (ml < mlf)
    ml = mlf;
  if (ml < 0)
    ml = 0;
  tip.ml = ml;
  tip.top = (tip.for_popup ? tip.below : bar_h) + mt;
}

static void tooltip_show(void) {
  if (!tip.bar || !tip.bar->wl_output || tip.surface)
    return;
  if (tip.for_popup ? !tray_popup_is_open() : popup.open)
    return; // bar tooltips wait for the popup to close; popup ones need it open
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
      (tip.for_popup ? !tray_popup_is_open() : popup.open) || !bar->wl_output)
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

// Pointer over icon `idx` of the tray popup (-1 = none): its tooltip opens
// just below the popup, centered on the icon.
static void tooltip_popup_item(int idx) {
  Bar *bar = popup.bar;
  char key[64] = "", text[512] = "";
  int cx = 0;
  if (idx >= 0 && bar && tray_popup_is_open()) {
    popup_use_cfg();
    int n = 0;
    MangobarTrayItem **items = tray_items(TRAY_IN_POPUP, &n);
    const char *id = idx < n ? tray_item_id(items[idx]) : NULL;
    if (id && *id) {
      Hotspot th = {.tag = -1};
      snprintf(th.module, sizeof(th.module), "tray");
      snprintf(th.text, sizeof(th.text), "%s", id);
      if (tooltip_text(bar, &th, text, sizeof(text))) {
        snprintf(key, sizeof(key), "tray#%s", id);
        int pitch = popup.cell + popup.gap;
        cx = popup.margin_left + popup.ox + (idx % popup.cols) * pitch +
             popup.cell / 2;
      }
    }
  }
  if (!key[0]) {
    tooltip_hide();
    return;
  }
  if (tip.bar == bar && tip.for_popup && !strcmp(tip.key, key))
    return; // same icon: keep the pending / shown tooltip
  bool shown = tip.surface && tip.shown && tip.bar == bar && tip.for_popup;
  if (!shown)
    tooltip_hide();
  tip.bar = bar;
  tip.for_popup = true;
  tip.below = popup.top_y + (int)popup.height;
  tip.x = cx;
  snprintf(tip.module, sizeof(tip.module), "tray");
  snprintf(tip.key, sizeof(tip.key), "%s", key);
  snprintf(tip.text, sizeof(tip.text), "%s", text);
  if (shown) // moving between icons: swap the content in place
    tooltip_swap(bar);
  else
    tip.since = now_ms();
}

static bool tooltip_pending(void) { return tip.since && !tip.surface; }

static void tooltip_tick(void) {
  if (tooltip_pending() && now_ms() - tip.since >= TOOLTIP_DELAY_MS)
    tooltip_show();
}
