// Truncate text to available width (with the ellipsis), for the window module.
// `extra` is the module's horizontal padding + margins: the text plus that
// amount must fit inside `avail` so the whole module box stays within bounds.
static void fit_text_width(const char *text, char *out, size_t outsz,
                           uint32_t avail, uint32_t extra, const char *weight,
                           double fsize, const char *ellipsis) {
  char tmp[256];
  int maxc = 256;
  while (maxc > 0) {
    truncate_utf8_string(tmp, text, sizeof(tmp), maxc, ellipsis);
    int32_t mn, mx;
    uint32_t tw = text_metrics_w(weight, fsize, tmp, &mn, &mx);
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
  g_box = k;
  if (!g_rt->box_on[k]) {
    int n0 = build_module_entries(bar, order, count, ents, MAX_MODULE_ENTRIES,
                                  texts, names, text_n, name_n);
    g_box = -1;
    if (g_rt->st_box[k].gap > 0)
      apply_gap(ents, 0, n0, g_rt->st_box[k].gap, true);
    return n0;
  }
  int n = build_module_entries(bar, order, count, ents + 1,
                               MAX_MODULE_ENTRIES - 2, texts, names, text_n,
                               name_n);
  g_box = -1;
  if (g_rt->st_box[k].gap > 0)
    apply_gap(ents, 1, n + 1, g_rt->st_box[k].gap, true);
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
                   e->st->font_weight, e->st->font_size,
                   module_ellipsis(e->module));
    e->text = dst;
  }
}

static uint32_t module_entry_base_width(const ModuleEntry *e) {
  if (e->cut)
    return 0;
  if (e->grp)
    return e->grp_w;
  if (e->is_tray)
    return e->width;
  if (!e->text || (!*e->text && !e->st->keep_empty))
    return 0;
  int32_t mn, mx;
  uint32_t tw = text_metrics_w(e->st->font_weight, e->st->font_size, e->text, &mn, &mx);
  return module_outer_w(e->st, module_content_w(e->st, tw));
}

static uint32_t module_entry_width(const ModuleEntry *e) {
  return e->cut ? 0 : module_entry_base_width(e) + e->gap_after;
}

// Set the gap between the visible children of ents[lo..hi). A tag group
// (grp 1..2) is one child; the gap goes after its end spacer.
static void apply_gap(ModuleEntry *ents, int lo, int hi, int gap, bool unit) {
  int last = -1; // last entry of the previous visible child
  for (int j = lo; j < hi;) {
    int end = j;
    if (ents[j].grp == 1)
      while (end + 1 < hi && ents[end].grp != 2)
        end++;
    else if (unit && ents[j].tag >= 0 && !ents[j].grp) // loose tag buttons:
      while (end + 1 < hi && !ents[end + 1].grp && ents[end + 1].tag >= 0)
        end++; // one child, spaced by the #workspaces gap
    if (module_entry_base_width(&ents[j]) || ents[j].grp) {
      if (last >= 0)
        ents[last].gap_after = (uint32_t)gap;
      last = end;
    }
    j = end + 1;
  }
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
  uint32_t tw = text_metrics_w(e->st->font_weight, e->st->font_size, e->text, &mn, &mx);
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
      sum += module_entry_width(&hid[i]); // outer width + #workspaces gap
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
        sum += module_entry_width(e); // no group box: the row of buttons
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
  MangobarTrayItem **items = tray_items(TRAY_IN_BAR, &count);
  uint32_t tray_x1 = x + (uint32_t)tray_group_margin_l();
  uint32_t tray_body_w =
      e->width - (uint32_t)tray_group_margin_l() - (uint32_t)tray_group_margin_r();
  if (tray_x1 + tray_body_w > max_x)
    tray_body_w = max_x > tray_x1 ? max_x - tray_x1 : 0;
  g.x1 = tray_x1;
  g.x2 = tray_x1 + tray_body_w;
  g.paint = g.x2;
  // Icons sit at pad-left + i * (size + gap); each click area reaches halfway
  // into the gaps, the first / last one to the edge of the box.
  int tpad = tray_group_pad_l();
  int tsize = e->tray_icon_size;
  int gap = g_cfg.tray_gap;
  uint32_t ix = tray_x1 + (uint32_t)tpad;
  for (int i = 0; i < count; i++) {
    ModuleStyle is = tray_item_frame(bar, items[i]);
    uint32_t cw = (uint32_t)tray_cell_width(&is, tsize);
    uint32_t hx1 = i == 0 ? tray_x1 : ix - (uint32_t)(gap / 2);
    uint32_t hx2 = i == count - 1 ? g.x2 : ix + cw + (uint32_t)(gap - gap / 2);
    ix += cw + (uint32_t)gap;
    if (hx2 > g.x2)
      hx2 = g.x2;
    if (hx1 < hx2)
      record_tray_hotspot(bar, items[i], hx1, hx2);
  }
  (void)buf_h;
  return g;
}

static void paint_tray_entry(Bar *bar, const ModuleEntry *e, const EntryGeom *g,
                             uint32_t y, pixman_image_t *fg,
                             pixman_image_t *fg_mask, pixman_image_t *bg,
                             uint32_t buf_h) {
  int count = 0;
  MangobarTrayItem **items = tray_items(TRAY_IN_BAR, &count);
  uint32_t tray_x1 = g->x1;
  uint32_t tray_body_w = g->x2 > g->x1 ? g->x2 - g->x1 : 0;
  if (bar_bg_cr && tray_body_w > 0 && !tray_boxed()) {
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
  int tpad = tray_group_pad_l();
  int tsize = e->tray_icon_size;
  int cx = (int)tray_x1 + tpad;
  for (int i = 0; i < count; i++) {
    ModuleStyle is = tray_item_frame(bar, items[i]);
    int cw = tray_cell_width(&is, tsize);
    int bw = cw - is.margin_l - is.margin_r; // the box, without its margins
    if (bar_bg_cr && bw > 0) {
      int rad = module_radius(&is, buf_h);
      double r, g, b, a;
      pixman_color_to_doubles(&is.bg, &r, &g, &b, &a);
      if (a > 0) {
        cairo_set_source_rgba(bar_bg_cr, r, g, b, a);
        cairo_rounded_rect(bar_bg_cr, cx + is.margin_l, g_rt->bar_top,
                           (double)bw, (double)buf_h, rad);
        cairo_fill(bar_bg_cr);
      }
      paint_module_border(bar_bg_cr, &is, cx + is.margin_l, g_rt->bar_top,
                          (double)bw, (double)buf_h, rad);
    }
    int dx = cx + is.margin_l + is.pad_l;
    int dy = g_rt->bar_top + ((int)buf_h - tsize) / 2;
    draw_tray_icon(bg, tray_item_icon(items[i]), tsize, dx, dy);
    cx += cw + g_cfg.tray_gap;
  }
}
