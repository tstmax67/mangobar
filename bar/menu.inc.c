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
