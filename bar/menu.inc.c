// ---------- Tray DBusMenu popup ----------
#define MENU_PAD_H 10 // default horizontal tooltip padding
#define MENU_PAD_V 4  // default vertical tooltip padding
#define MENU_BOX_PAD 6 // default #menu padding (also the row highlight inset)
#define MENU_ITEM_PAD 8 // row content inset inside the highlight
#define MENU_SEP_H 11 // height of a separator row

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
  bool up; // opens upward from a bottom edge (see tray_popup_up)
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
  // Tray icon grid popup (menu == NULL)
  bool icons;
  Bar *bar;
  int cols, cell, isz, top_y;
  int nitems; // icons the grid was sized for when it opened
  int gap, ox, oy; // icon gap; content origin inside the box (border+padding)
} MenuPopup;
static MenuPopup popup;
// Resolved #menu / #menuitem style (menu_box_update): content offsets from the
// menu edge (border + padding) and the colors the rows are drawn with.
static struct {
  int l, r, t, b;
  Style st;
  double it[3], hov[3], hovbg[4], itbg[4];
  int irad, hrad;
} mbox = {.l = 7, .r = 7, .t = 7, .b = 7, .irad = 6, .hrad = 6};
static void menu_box_update(void);
static bool popup_pointer; // whether pointer is on the popup
static bool pointer_on_sub; // whether pointer is on the submenu

static void draw_menu_popup(void);
static void draw_submenu(void);
static void menu_layout_cb(void *data);
static bool tray_popup_up(Bar *bar);
static void submenu_destroy_surface(void);
static void submenu_close(void);
static void submenu_open(const MangobarMenuNode *node);
static void grab_create(Bar *bar);
static void grab_destroy(void);

static void menu_close(void) {
  tray_empty_open = false;
  if (!popup.open)
    return;
  if (touch_state.surface == popup.surface ||
      touch_state.surface == popup.sub_surface ||
      touch_state.surface == popup.grab_surface)
    touch_state_reset();
  grab_destroy();
  submenu_destroy_surface();
  tooltip_hide(); // an icon tooltip belongs to the popup
  if (popup.layer_surface)
    zwlr_layer_surface_v1_destroy(popup.layer_surface);
  if (popup.surface)
    wl_surface_destroy(popup.surface);
  menu_destroy(popup.menu);
  memset(&popup, 0, sizeof(popup));
  popup_pointer = false;
  pointer_on_sub = false;
  Bar *rb;
  wl_list_for_each(rb, &bar_list, link) rb->redraw = true; // button text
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

static bool menu_is_sep(const MangobarMenuNode *n) {
  return n && n->type && strcmp(n->type, "separator") == 0;
}

// Row heights: separators are thin, everything else (incl. the back row) is
// item_h. Rows are laid out from mbox.t.
static int menu_row_h(const MangobarMenuNode *n) {
  return menu_is_sep(n) ? MENU_SEP_H : popup.item_h;
}

// Main list: [back row when in a submenu], then the visible nodes.
static const MangobarMenuNode *main_row_node(int row) {
  int i = menu_in_submenu(popup.menu) ? row - 1 : row;
  return i < 0 ? NULL : menu_visible_node(popup.menu, i);
}

static int main_rows(void) {
  return menu_visible_count(popup.menu) +
         (menu_in_submenu(popup.menu) ? 1 : 0);
}

static int main_row_y(int row) {
  int y = mbox.t;
  for (int r = 0; r < row; r++)
    y += menu_row_h(main_row_node(r));
  return y;
}

static int main_row_at(double y) {
  int t = mbox.t, rows = main_rows();
  for (int r = 0; r < rows; r++) {
    int h = menu_row_h(main_row_node(r));
    if (y >= t && y < t + h)
      return r;
    t += h;
  }
  return -1;
}

static int sub_row_y(const MangobarMenuNode *node, int row) {
  int y = mbox.t;
  for (int r = 0; r < row; r++)
    y += menu_row_h(menu_node_visible_node(node, r));
  return y;
}

static int sub_row_at(const MangobarMenuNode *node, double y) {
  int t = mbox.t, rows = menu_node_visible_count(node);
  for (int r = 0; r < rows; r++) {
    int h = menu_row_h(menu_node_visible_node(node, r));
    if (y >= t && y < t + h)
      return r;
    t += h;
  }
  return -1;
}

static void update_menu_hover(double y) {
  int row = popup.item_h > 0 ? main_row_at(y) : -1;
  if (row >= 0 && menu_is_sep(main_row_node(row)))
    row = -1; // separators are not hoverable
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
  int row = popup.item_h > 0 ? sub_row_at(popup.sub_node, y) : -1;
  if (row >= 0 && menu_is_sep(menu_node_visible_node(popup.sub_node, row)))
    row = -1;
  if (row != popup.sub_hover) {
    popup.sub_hover = row;
    if (popup.sub_configured)
      draw_submenu();
  }
}

// Auto-open a submenu after hovering ~300ms
static void menu_hover_tick(void) {
  if (!popup.open || popup.icons || !popup_pointer || pointer_on_sub ||
      popup.hover < 0 ||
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

// Milliseconds until menu_hover_tick() has something to do, or -1 for never.
// Floors at 20 ms so a tick that cannot act never turns into a busy loop.
static int menu_hover_wait_ms(void) {
  if (!popup.open || popup.icons || !popup_pointer || pointer_on_sub ||
      popup.hover < 0 || touch_state.active)
    return -1;
  const MangobarMenuNode *n = menu_visible_node(popup.menu, popup.hover);
  if (popup.sub_open && popup.sub_node != n)
    return 20; // the open submenu belongs to another row: close it
  if (!n || n->child_count == 0 || (popup.sub_open && popup.sub_node == n))
    return -1;
  uint64_t el = now_ms() - popup.hover_ms;
  return el >= 300 ? 20 : (int)(300 - el) + 1;
}

static void menu_activate_row(int row) {
  const MangobarMenuNode *n = menu_visible_node(popup.menu, row);
  if (!n || menu_is_sep(n))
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
  if (!n || menu_is_sep(n) || !n->enabled)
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

// Build a Pango font from the config font string
static PangoFontDescription *build_menu_font(void) {
  PangoFontDescription *fd = pango_font_description_new();
  char fam[256] = "Sans";
  int size = 12;
  bool bold = false;
  const char *p = g_cfg_font[0] ? g_cfg_font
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

// Checked items (checkbox or radio) get a tick in a leading column; unchecked
// ones leave it empty. The column is shared by the whole list.
static int menu_indicator_size(void) {
  int s = popup.item_h * 2 / 5;
  return s < 9 ? 9 : s;
}
static int menu_indicator_col(void) { return menu_indicator_size() + 10; }

static bool menu_is_toggle(const MangobarMenuNode *n) {
  const char *tt = n ? (n->toggle_type ? n->toggle_type : n->type) : NULL;
  return tt && (strcmp(tt, "checkmark") == 0 || strcmp(tt, "toggle") == 0 ||
                strcmp(tt, "radio") == 0);
}

// Whether any item of the list (`node`'s children; NULL = the main list) is a
// checkbox / radio, so every label in it shifts right by the column.
static bool list_has_indicator(const MangobarMenuNode *node) {
  int n = node ? menu_node_visible_count(node) : menu_visible_count(popup.menu);
  for (int i = 0; i < n; i++)
    if (menu_is_toggle(node ? menu_node_visible_node(node, i)
                            : menu_visible_node(popup.menu, i)))
      return true;
  return false;
}

static void menu_draw_indicator(cairo_t *cr, const MangobarMenuNode *n,
                                double x, double y, double r, double g,
                                double b) {
  if (!menu_is_toggle(n) || n->toggle_state == 0)
    return;
  double s = menu_indicator_size();
  double by = y + (popup.item_h - s) / 2.0;
  cairo_save(cr);
  cairo_set_source_rgba(cr, r, g, b, 1);
  cairo_set_line_width(cr, 1.7);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  if (n->toggle_state > 0) { // tick
    cairo_move_to(cr, x + s * 0.08, by + s * 0.55);
    cairo_line_to(cr, x + s * 0.38, by + s * 0.85);
    cairo_line_to(cr, x + s * 0.92, by + s * 0.15);
  } else { // mixed: dash
    cairo_move_to(cr, x + s * 0.15, by + s * 0.5);
    cairo_line_to(cr, x + s * 0.85, by + s * 0.5);
  }
  cairo_stroke(cr);
  cairo_restore(cr);
}

// Submenu chevron at the right edge of the row starting at y.
static void menu_draw_chevron(cairo_t *cr, double w, double y, double r,
                              double g, double b) {
  double cx = w - mbox.r - MENU_ITEM_PAD - 3, cy = y + popup.item_h / 2.0;
  cairo_save(cr);
  cairo_set_source_rgba(cr, r, g, b, 1);
  cairo_set_line_width(cr, 1.6);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_move_to(cr, cx - 2, cy - 4.5);
  cairo_line_to(cr, cx + 2, cy);
  cairo_line_to(cr, cx - 2, cy + 4.5);
  cairo_stroke(cr);
  cairo_restore(cr);
}

// A thin separator line across the row starting at y.
static void menu_draw_separator(cairo_t *cr, double w, double y, double r,
                                double g, double b) {
  cairo_save(cr);
  cairo_set_source_rgba(cr, r, g, b, 0.18);
  cairo_set_line_width(cr, 1.0);
  cairo_move_to(cr, mbox.l + 2, y + MENU_SEP_H / 2 + 0.5);
  cairo_line_to(cr, w - mbox.r - 2, y + MENU_SEP_H / 2 + 0.5);
  cairo_stroke(cr);
  cairo_restore(cr);
}

static double argb_alpha(uint32_t c) { return (c & 0xff) / 255.0; }

static void argb_to_rgb(uint32_t c, double *r, double *g, double *b) {
  // Colors are stored as 0xRRGGBBAA (see hex_to_pixman)
  *r = ((c >> 24) & 0xff) / 255.0;
  *g = ((c >> 16) & 0xff) / 255.0;
  *b = ((c >> 8) & 0xff) / 255.0;
}

#define TRAY_POPUP_PAD 4 // default padding
#define TRAY_POPUP_GAP 2 // default distance below the bar (like tooltips)

// "#tray-popup", per property: `*`, then #tray-popup, then built-in defaults.
static Style tray_popup_style(void) {
  Style base = style_resolve_star(&g_style_sheet,
                                  STAR_BG | STAR_BORDER | STAR_RADIUS |
                                      STAR_PAD);
  Style tp = style_resolve_module_only(&g_style_sheet, "tray-popup", "");
  Style r = style_overlay(&base, &tp);
  // The popup is sized by its icons: width / min-width / max-width are ignored
  r.width = r.min_width = r.max_width = 0;
  r.width_set = r.min_width_set = r.max_width_set = false;
  r.width_match = r.min_width_match = 0;
  return r;
}

// "#tray-popup-item" / "#tray-popup-item:hover": the cell behind one icon in
// the popup. Resolved like a module (only background, border and border-radius
// are used): "*", "#modules-<side> *" of the container that lists "tray", then
// "#tray-popup-item"; hovered, "*:hover", "#modules-<side> *:hover"
// and "#tray-popup-item:hover" are laid over that.
static const char *module_container(const ProfileRuntime *rt, const char *module);
static Style tray_popup_item_style(bool hover) {
  const char *box = module_container(g_rt, "tray");
  Style s = style_resolve_in_container(&g_style_sheet, box, "tray-popup-item",
                                       NULL);
  if (hover) {
    Style h = style_resolve_state_only(&g_style_sheet, "*", "hover");
    s = style_overlay(&s, &h);
    h = style_resolve_container_state(&g_style_sheet, box, "hover");
    s = style_overlay(&s, &h);
    h = style_resolve_state_only(&g_style_sheet, "tray-popup-item", "hover");
    s = style_overlay(&s, &h);
  }
  style_solid_bg(&s);
  return s;
}

// Place a w x h context menu exactly like the tray popup and the tooltips:
// centred on the trigger, the same distance below the bar (`#tray-popup`
// margins, default TRAY_POPUP_GAP), clamped to the output. Returns the
// left margin and the distance from the anchored screen edge.
static void menu_place(int w, int h, int *ml_out, int *edge_out) {
  Style st = tray_popup_style();
  int mt = st.margin_top_set ? st.margin_top : TRAY_POPUP_GAP;
  int mb = st.margin_bottom_set ? st.margin_bottom : 0;
  int mlf = st.margin_left_set ? st.margin_left : 0;
  int mrt = st.margin_right_set ? st.margin_right : 0;
  int ml = popup.lx - w / 2 + mlf - mrt;
  if (popup.out_w > 0 && ml + w > popup.out_w - mrt)
    ml = popup.out_w - mrt - w;
  if (ml < mlf)
    ml = mlf;
  int edge = popup.bar_h + mt;
  if (popup.out_h > 0 && edge + h > popup.out_h - mb)
    edge = popup.out_h - mb - h;
  if (edge < popup.bar_h)
    edge = popup.bar_h;
  *ml_out = ml;
  *edge_out = edge;
}

// Per-side border of `st` for cairo: a side without a width gets `defw`, one
// without a color the grey default.
static void style_border_values(const Style *st, double defw, double bw[4],
                                double bc[4][4]) {
  for (int i = 0; i < 4; i++) {
    bw[i] = (st->border_w_set & (1u << i)) ? st->border_w[i] : defw;
    bc[i][0] = bc[i][1] = bc[i][2] = 0.27;
    bc[i][3] = 1.0;
    uint32_t c = 0;
    bool has = false;
    if (st->border_c_set & (1u << i)) {
      c = st->border_c[i];
      has = true;
    } else if (st->border_color_set) {
      c = st->border_color;
      has = true;
    }
    if (has) {
      argb_to_rgb(c, &bc[i][0], &bc[i][1], &bc[i][2]);
      bc[i][3] = (c & 0xff) / 255.0;
    }
  }
}

// "#menu", per property: `*`, then #menu, then built-in defaults (same
// cascade as #tooltip, limited to what a menu draws).
static Style menu_style(void) {
  Style base = style_resolve_star(&g_style_sheet,
                                  STAR_COLOR | STAR_BG | STAR_BORDER |
                                      STAR_RADIUS | STAR_PAD);
  Style own = style_resolve_module_only(&g_style_sheet, "menu", "");
  return style_overlay(&base, &own);
}

static void menu_rgba(uint32_t c, double *o, int n) {
  argb_to_rgb(c, &o[0], &o[1], &o[2]);
  if (n > 3)
    o[3] = (c & 0xff) / 255.0;
}

// "#menuitem" (`*`, then #menuitem); hovered rows add `*:hover`, then
// "#menuitem:hover". Colors fall back to #menu's `color`.
static void menu_box_update(void) {
  Style st = menu_style();
  style_solid_bg(&st);
  mbox.st = st;
  int bt = (st.border_w_set & 1u) ? st.border_w[0] : 1;
  int br = (st.border_w_set & 2u) ? st.border_w[1] : 1;
  int bb = (st.border_w_set & 4u) ? st.border_w[2] : 1;
  int bl = (st.border_w_set & 8u) ? st.border_w[3] : 1;
  mbox.t = bt + (st.padding_top_set ? st.padding_top : MENU_BOX_PAD);
  mbox.r = br + (st.padding_right_set ? st.padding_right : MENU_BOX_PAD);
  mbox.b = bb + (st.padding_bottom_set ? st.padding_bottom : MENU_BOX_PAD);
  mbox.l = bl + (st.padding_left_set ? st.padding_left : MENU_BOX_PAD);

  Style base = style_resolve_star(&g_style_sheet,
                                  STAR_COLOR | STAR_BG | STAR_RADIUS);
  Style own = style_resolve_module_only(&g_style_sheet, "menuitem", NULL);
  Style item = style_overlay(&base, &own);
  Style hs = style_resolve_state_only(&g_style_sheet, "*", "hover");
  Style hm = style_resolve_state_only(&g_style_sheet, "menuitem", "hover");
  hs = style_overlay(&hs, &hm);
  Style hov = style_overlay(&item, &hs);
  style_solid_bg(&item);
  style_solid_bg(&hov);

  if (item.color_set)
    menu_rgba(item.color, mbox.it, 3);
  else if (st.color_set)
    menu_rgba(st.color, mbox.it, 3);
  else
    mbox.it[0] = 0.933, mbox.it[1] = 0.933, mbox.it[2] = 0.925; // #eeeeec
  if (hov.color_set)
    menu_rgba(hov.color, mbox.hov, 3);
  else
    memcpy(mbox.hov, mbox.it, sizeof(mbox.hov));
  if (hov.background_set)
    menu_rgba(hov.background, mbox.hovbg, 4);
  else
    mbox.hovbg[0] = mbox.hovbg[1] = mbox.hovbg[2] = 0.286, mbox.hovbg[3] = 1;
  mbox.itbg[3] = 0; // no background unless #menuitem sets one
  if (item.background_set)
    menu_rgba(item.background, mbox.itbg, 4);
  mbox.irad = item.radius_set ? item.radius : 6;
  mbox.hrad = hov.radius_set ? hov.radius : 6;
}

// The menu box: background, radius and per-side border.
static void menu_draw_frame(cairo_t *cr, double w, double h) {
  const Style *st = &mbox.st;
  double bg[3] = {0.188, 0.188, 0.188}, bga = 1; // #303030 (GTK dark)
  if (st->background_set) {
    menu_rgba(st->background, bg, 3);
    bga = (st->background & 0xff) / 255.0;
  }
  double rad = 12;
  if (st->radius_set)
    rad = st->radius < 0 ? h / 2 : st->radius; // -1 = pill
  if (rad > h / 2)
    rad = h / 2;
  if (rad > w / 2)
    rad = w / 2;
  cairo_rounded_rect(cr, 0, 0, w, h, rad);
  cairo_set_source_rgba(cr, bg[0], bg[1], bg[2], bga);
  cairo_fill(cr);
  double bw[4], bc[4][4];
  style_border_values(st, 1, bw, bc);
  for (int i = 0; i < 4; i++) // default edge: faint light line
    if (!(st->border_c_set & (1u << i)) && !st->border_color_set)
      bc[i][0] = bc[i][1] = bc[i][2] = 1, bc[i][3] = 0.14;
  draw_box_border(cr, 0, 0, w, h, rad, bw, bc);
}

// The highlight / background behind one row of a menu `w` wide.
static void menu_draw_row_bg(cairo_t *cr, double w, double y, bool hov) {
  const double *c = hov ? mbox.hovbg : mbox.itbg;
  if (c[3] <= 0)
    return;
  double rad = hov ? mbox.hrad : mbox.irad;
  if (rad < 0 || rad > popup.item_h / 2.0)
    rad = popup.item_h / 2.0; // -1 = pill
  cairo_rounded_rect(cr, mbox.l, y, w - mbox.l - mbox.r, popup.item_h, rad);
  cairo_set_source_rgba(cr, c[0], c[1], c[2], c[3]);
  cairo_fill(cr);
}

static void popup_use_cfg(void);
static void draw_tray_popup(void) {
  popup_use_cfg();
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

  Style st = tray_popup_style();
  style_solid_bg(&st);
  double bg_r = 0.125, bg_g = 0.106, bg_b = 0.078, bg_a = 1.0;
  if (st.background_set) {
    argb_to_rgb(st.background, &bg_r, &bg_g, &bg_b);
    bg_a = (st.background & 0xff) / 255.0;
  }
  double bw[4], bc[4][4]; // per-side border (default: 1px grey)
  style_border_values(&st, 1, bw, bc);
  double w = popup.width, h = popup.height, rad = 0; // default: square
  if (st.radius_set)
    rad = st.radius < 0 ? h / 2 : st.radius; // -1 = pill
  if (rad > h / 2)
    rad = h / 2;
  if (rad > w / 2)
    rad = w / 2;
  cairo_rounded_rect(cr, 0, 0, w, h, rad);
  cairo_set_source_rgba(cr, bg_r, bg_g, bg_b, bg_a);
  cairo_fill(cr);
  draw_box_border(cr, 0, 0, w, h, rad, bw, bc);

  int n = 0;
  MangobarTrayItem **items = tray_items(TRAY_IN_POPUP, &n);
  int pitch = popup.cell + popup.gap;
  // The cell behind each icon: "#tray-popup-item" (background, border,
  // border-radius; square and unpainted by default). The hovered one also takes
  // "#tray-popup-item:hover", laid over the normal rules: no built-in highlight.
  Style item_n = tray_popup_item_style(false);
  Style item_h = tray_popup_item_style(true);
  for (int i = 0; i < n; i++) {
    bool hov = i == popup.hover;
    const Style *is = hov ? &item_h : &item_n;
    double cx = popup.ox + (i % popup.cols) * pitch;
    double cy = popup.oy + (i / popup.cols) * pitch;
    double crad = 0;
    if (is->radius_set)
      crad = is->radius < 0 ? popup.cell / 2.0 : is->radius; // -1 = pill
    if (crad > popup.cell / 2.0)
      crad = popup.cell / 2.0;
    double fr = 0, fg = 0, fb = 0, fa = 0;
    if (is->background_set) {
      argb_to_rgb(is->background, &fr, &fg, &fb);
      fa = argb_alpha(is->background);
    }
    if (fa > 0) {
      cairo_rounded_rect(cr, cx, cy, popup.cell, popup.cell, crad);
      cairo_set_source_rgba(cr, fr, fg, fb, fa);
      cairo_fill(cr);
    }
    double ibw[4], ibc[4][4]; // no border unless set
    style_border_values(is, 0, ibw, ibc);
    draw_box_border(cr, cx, cy, popup.cell, popup.cell, crad, ibw, ibc);
  }
  cairo_surface_flush(cs);
  pixman_image_t *img = pixman_image_create_bits(
      PIXMAN_a8r8g8b8, popup.buf_width, popup.buf_height, (uint32_t *)data,
      popup.stride);
  if (img) {
    uint32_t saved = g_draw_scale;
    g_draw_scale = (uint32_t)popup.scale;
    int pad = (popup.cell - popup.isz) / 2;
    for (int i = 0; i < n; i++)
      draw_tray_icon(img, tray_item_icon(items[i]), popup.isz,
                     popup.ox + (i % popup.cols) * pitch + pad,
                     popup.oy + (i / popup.cols) * pitch + pad);
    g_draw_scale = saved;
    pixman_image_unref(img);
  }
  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  wl_surface_attach(popup.surface, buf, 0, 0);
  wl_surface_damage_buffer(popup.surface, 0, 0, popup.buf_width,
                           popup.buf_height);
  wl_surface_commit(popup.surface);
}

static void draw_menu_popup(void) {
  if (!popup.open || !popup.configured)
    return;
  if (popup.icons) {
    draw_tray_popup();
    return;
  }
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

  menu_box_update();
  double it_r = mbox.it[0], it_g = mbox.it[1], it_b = mbox.it[2];
  double hov_r = mbox.hov[0], hov_g = mbox.hov[1], hov_b = mbox.hov[2];
  menu_draw_frame(cr, popup.width, popup.height);

  double y = mbox.t;
  int vis = menu_visible_count(popup.menu);
  bool in_sub = menu_in_submenu(popup.menu);
  bool hi = list_has_indicator(NULL);

  if (in_sub) {
    bool hov = popup.hover == 0;
    menu_draw_row_bg(cr, popup.width, y, hov);
    menu_draw_text(cr, "← 返回", mbox.l + MENU_ITEM_PAD, y + 2, hov ? hov_r : it_r,
                   hov ? hov_g : it_g, hov ? hov_b : it_b);
    y += popup.item_h;
  }
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_visible_node(popup.menu, i);
    int row = in_sub ? i + 1 : i;
    if (menu_is_sep(n)) {
      menu_draw_separator(cr, popup.width, y, it_r, it_g, it_b);
      y += MENU_SEP_H;
      continue;
    }
    bool hov = popup.hover == row;
    menu_draw_row_bg(cr, popup.width, y, hov);
    const char *label = n->label ? n->label : "";
    double lr, lg, lb;
    if (n->enabled) {
      lr = hov ? hov_r : it_r;
      lg = hov ? hov_g : it_g;
      lb = hov ? hov_b : it_b;
    } else {
      lr = lg = lb = 0.5;
    }
    int ig = hi ? menu_indicator_col() : 0;
    double tx = mbox.l + MENU_ITEM_PAD + ig;
    menu_draw_indicator(cr, n, mbox.l + MENU_ITEM_PAD, y, lr, lg, lb);
    menu_draw_text(cr, label, tx, y + 2, lr, lg, lb);
    if (n->child_count > 0)
      menu_draw_chevron(cr, popup.width, y, it_r, it_g, it_b);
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
  menu_box_update();
  int vis = menu_visible_count(popup.menu);
  if (vis <= 0) {
    // Menu not ready; refresh and close.
    if (tray)
      tray_refresh(tray);
    menu_close();
    return;
  }
  int item_h = font->ascent + font->descent + 10;
  if (item_h < 24)
    item_h = 24;
  popup.item_h = item_h;
  uint32_t w = (uint32_t)(mbox.l + mbox.r + MENU_ITEM_PAD * 2 + 8);
  int gap = list_has_indicator(NULL) ? menu_indicator_col() : 0;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_visible_node(popup.menu, i);
    if (n->label) {
      int tw = pango_text_width(n->label);
      int need = tw + gap + mbox.l + mbox.r + MENU_ITEM_PAD * 2 +
                 (n->child_count > 0 ? 20 : 0);
      if (need > (int)w)
        w = (uint32_t)need;
    }
  }
  uint32_t h = (uint32_t)(main_row_y(main_rows()) + mbox.b);

  int ml, edge;
  menu_place((int)w, (int)h, &ml, &edge);
  int mt = popup.up ? popup.out_h - edge - (int)h : edge; // y from the top
  if (mt < 0)
    mt = 0;
  zwlr_layer_surface_v1_set_margin(popup.layer_surface, popup.up ? 0 : edge, 0,
                                   popup.up ? edge : 0, ml);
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

  menu_box_update();
  double it_r = mbox.it[0], it_g = mbox.it[1], it_b = mbox.it[2];
  double hov_r = mbox.hov[0], hov_g = mbox.hov[1], hov_b = mbox.hov[2];
  menu_draw_frame(cr, popup.sub_width, popup.sub_height);

  int vis = menu_node_visible_count(popup.sub_node);
  bool hi = list_has_indicator(popup.sub_node);
  double y = mbox.t;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_node_visible_node(popup.sub_node, i);
    if (menu_is_sep(n)) {
      menu_draw_separator(cr, popup.sub_width, y, it_r, it_g, it_b);
      y += MENU_SEP_H;
      continue;
    }
    bool hov = popup.sub_hover == i;
    menu_draw_row_bg(cr, popup.sub_width, y, hov);
    const char *label = n ? n->label : "";
    double lr, lg, lb;
    if (n && n->enabled) {
      lr = hov ? hov_r : it_r;
      lg = hov ? hov_g : it_g;
      lb = hov ? hov_b : it_b;
    } else {
      lr = lg = lb = 0.5;
    }
    int ig = hi ? menu_indicator_col() : 0;
    double tx = mbox.l + MENU_ITEM_PAD + ig;
    menu_draw_indicator(cr, n, mbox.l + MENU_ITEM_PAD, y, lr, lg, lb);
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
  menu_box_update();
  uint32_t w = (uint32_t)(mbox.l + mbox.r + MENU_ITEM_PAD * 2 + 8);
  int gap = list_has_indicator(node) ? menu_indicator_col() : 0;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_node_visible_node(node, i);
    if (n && n->label) {
      int tw = pango_text_width(n->label);
      int need = tw + gap + mbox.l + mbox.r + MENU_ITEM_PAD * 2;
      if (need > (int)w)
        w = (uint32_t)need;
    }
  }
  uint32_t h = (uint32_t)(sub_row_y(node, vis) + mbox.b);

  int ml = popup.margin_left + (int)popup.width + 4;
  int mt = popup.margin_top +
           (popup.hover >= 0 ? main_row_y(popup.hover) : (int)mbox.t);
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
  zwlr_layer_surface_v1_set_exclusive_zone(popup.sub_layer_surface, -1);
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
  popup.up = tray_popup_up(bar);
  zwlr_layer_surface_v1_set_anchor(
      popup.layer_surface, (popup.up ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                                     : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) |
                               ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
  // Record position / output size for layout clamping
  popup.lx = (int)lx;
  popup.ly = (int)ly;
  // Same bar height the tray popup and tooltips use
  popup.bar_h = bar->logical_h ? (int)bar->logical_h
                               : (int)(bar->height / popup.scale);
  popup.out_w = bar->out_w;
  popup.out_h = bar->out_h;
  IPC_LOG("[menu] open bar_height=%u bar_h=%d lx=%d ly=%d out=%dx%d\n",
          bar->height, popup.bar_h, popup.lx, popup.ly, popup.out_w,
          popup.out_h);
  // Initial position (menu_layout_cb refines it once the size is known)
  {
    int ml, edge;
    menu_place(10, 10, &ml, &edge);
    zwlr_layer_surface_v1_set_margin(popup.layer_surface, popup.up ? 0 : edge,
                                     0, popup.up ? edge : 0, ml);
  }
  zwlr_layer_surface_v1_set_size(popup.layer_surface, 10, 10);
  // -1: measure the margin from the screen edge, like the tray popup
  zwlr_layer_surface_v1_set_exclusive_zone(popup.layer_surface, -1);
  wl_surface_commit(popup.surface);
  popup.open = true;
  popup.hover = -1;
  popup.configured = false;
  popup.item = item;
  menu_refresh(popup.menu);
}

// ---------- Tray icon grid popup ----------
static bool tray_popup_is_open(void) {
  return (popup.open && popup.icons) || tray_empty_open;
}

// The open icon grid was sized for a different number of icons than `bar`
// shows now. Only the bar that opened it can say so: other bars may have
// their own pinned / hidden rules.
static bool tray_popup_stale(Bar *bar, int nitems) {
  return popup.open && popup.icons && popup.bar == bar &&
         popup.nitems != nitems;
}

// Pinned/hidden rules are per profile: use the bar that opened the popup.
static void popup_use_cfg(void) {
  if (popup.bar && popup.bar->profile)
    g_cfg_ptr = &popup.bar->profile->config;
}

// The bar is always anchored to the top edge, so the popup opens downward.
// Return true here for a bottom-anchored bar to open it upward instead.
static bool tray_popup_up(Bar *bar) {
  (void)bar;
  return false;
}

static void tray_popup_toggle(Bar *bar, double x) {
  if (tray_popup_is_open()) {
    menu_close();
    Bar *cb; // refresh the button text / #tray.open state right away
    wl_list_for_each(cb, &bar_list, link) cb->redraw = true;
    return;
  }
  int n = 0;
  tray_items(TRAY_IN_POPUP, &n);
  menu_close();
  if (n <= 0) { // nothing to show: toggle the button state, no popup
    tray_empty_open = true;
    Bar *eb;
    wl_list_for_each(eb, &bar_list, link) eb->redraw = true;
    return;
  }
  int sc = bar->scale > 0 ? bar->scale : 1;
  bool up = tray_popup_up(bar);
  Style st = tray_popup_style();
  popup.icons = true;
  popup.bar = bar;
  popup.nitems = n;
  popup.isz = g_cfg.tray_icon_size > 0 ? g_cfg.tray_icon_size : 20;
  popup.cell = popup.isz + 12;
  popup.gap = st.gap_set && st.gap > 0 ? st.gap : 0;
  // An empty popup (no icons) is one blank cell, so the box still shows
  popup.cols = n < 1 ? 1 : n < 6 ? n : 6;
  int rows = n < 1 ? 1 : (n + popup.cols - 1) / popup.cols;
  int pitch = popup.cell + popup.gap;
  int pl = st.padding_left_set ? st.padding_left : TRAY_POPUP_PAD;
  int pr = st.padding_right_set ? st.padding_right : TRAY_POPUP_PAD;
  int pt = st.padding_top_set ? st.padding_top : TRAY_POPUP_PAD;
  int pb = st.padding_bottom_set ? st.padding_bottom : TRAY_POPUP_PAD;
  int bt = (st.border_w_set & 1u) ? st.border_w[0] : 1;
  int br = (st.border_w_set & 2u) ? st.border_w[1] : 1;
  int bb = (st.border_w_set & 4u) ? st.border_w[2] : 1;
  int bl = (st.border_w_set & 8u) ? st.border_w[3] : 1;
  int grid_w = popup.cols * popup.cell + (popup.cols - 1) * popup.gap;
  int w = grid_w + pl + pr + bl + br;
  int extra = 0; // `width` (inside the border) / `min-width` widen the box
  if (st.width_set && st.width > 0) {
    extra = st.width + bl + br - w;
    w = st.width + bl + br;
  } else if (st.min_width_set && st.min_width > w) {
    extra = st.min_width - w;
    w = st.min_width;
  }
  if (extra < 0)
    extra = 0;
  int h = (rows - 1) * pitch + popup.cell + pt + pb + bt + bb;
  popup.ox = bl + pl + extra / 2;
  popup.oy = bt + pt;
  int mt = st.margin_top_set ? st.margin_top : TRAY_POPUP_GAP;
  int mb = st.margin_bottom_set ? st.margin_bottom : 0;
  int mlf = st.margin_left_set ? st.margin_left : 0;
  int mrt = st.margin_right_set ? st.margin_right : 0;
  // Same bar height the tooltip uses, so both sit at the same vertical spot.
  int bar_h = bar->logical_h ? (int)bar->logical_h : (int)(bar->height / sc);
  int ml = (int)x - w / 2 + mlf - mrt;
  if (bar->out_w > 0 && ml + w > bar->out_w - mrt)
    ml = bar->out_w - mrt - w;
  if (ml < mlf)
    ml = mlf;
  int edge = bar_h + mt; // distance from the anchored screen edge
  if (bar->out_h > 0 && edge + h > bar->out_h - mb)
    edge = bar->out_h - mb - h;
  if (edge < bar_h)
    edge = bar_h;
  popup.top_y = up ? bar->out_h - edge - h : edge;
  popup.output = bar->wl_output;
  popup.scale = sc;
  popup.out_w = bar->out_w;
  popup.out_h = bar->out_h;
  popup.bar_h = bar_h;
  popup.margin_left = ml;
  grab_create(bar);
  popup.surface = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(popup.surface, sc);
  popup.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, popup.surface, popup.output,
      ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "mangobar-menu");
  zwlr_layer_surface_v1_add_listener(popup.layer_surface, &popup_layer_listener,
                                     NULL);
  zwlr_layer_surface_v1_set_anchor(
      popup.layer_surface,
      (up ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
          : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) |
          ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
  zwlr_layer_surface_v1_set_margin(popup.layer_surface, up ? 0 : edge, 0,
                                   up ? edge : 0, ml);
  zwlr_layer_surface_v1_set_size(popup.layer_surface, w, h);
  // -1: ignore the bar's exclusive zone so the margin is measured from the
  // screen edge, exactly like the tooltip (0 pushed the popup a bar too low).
  zwlr_layer_surface_v1_set_exclusive_zone(popup.layer_surface, -1);
  wl_surface_commit(popup.surface);
  popup.open = true;
  popup.hover = -1;
  popup.configured = false;
  Bar *rb;
  wl_list_for_each(rb, &bar_list, link) rb->redraw = true; // button text
}

static int icon_cell_at(double x, double y) {
  popup_use_cfg();
  int n = 0;
  tray_items(TRAY_IN_POPUP, &n);
  x -= popup.ox;
  y -= popup.oy;
  if (x < 0 || y < 0)
    return -1;
  int pitch = popup.cell + popup.gap;
  int c = (int)x / pitch, r = (int)y / pitch;
  if (c >= popup.cols || (int)x - c * pitch >= popup.cell ||
      (int)y - r * pitch >= popup.cell)
    return -1;
  int i = r * popup.cols + c;
  return i < n ? i : -1;
}

static void tooltip_popup_item(int idx);

static void update_icon_hover(double x, double y) {
  int i = icon_cell_at(x, y);
  if (i != popup.hover) {
    popup.hover = i;
    if (popup.configured)
      draw_menu_popup();
  }
  // Every motion, not only on a change: the tooltip is hidden when the pointer
  // leaves the popup, and coming back to the same icon must bring it back.
  tooltip_popup_item(i);
}

// Left/middle click goes to the item; right click opens its DBusMenu.
static void icon_activate(double x, double y, uint32_t button) {
  popup_use_cfg();
  int i = icon_cell_at(x, y);
  int n = 0;
  MangobarTrayItem **items = tray_items(TRAY_IN_POPUP, &n);
  if (i < 0 || i >= n)
    return;
  MangobarTrayItem *item = items[i];
  Bar *bar = popup.bar;
  int pitch = popup.cell + popup.gap;
  int cx = popup.margin_left + popup.ox + (i % popup.cols) * pitch +
           popup.cell / 2;
  int cy = popup.top_y + popup.oy + (i / popup.cols) * pitch + popup.cell / 2;
  menu_close();
  if (button == BTN_RIGHT)
    menu_open(bar, item, cx, cy);
  else
    tray_handle_click(tray, item, bar->out_x + cx, bar->out_y + cy, button);
}
