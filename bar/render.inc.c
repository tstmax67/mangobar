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
    MangobarTrayItem **items = tray_items(TRAY_IN_BAR, &n);
    uint64_t th = 1469598103934665603ULL;
    for (int i = 0; i < n; i++) {
      const char *id = tray_item_id(items[i]);
      for (const char *p = id ? id : ""; *p; p++)
        th = hash_mix(th, (unsigned char)*p);
      th = hash_mix(th, tray_item_icon_rev(items[i]));
      th = hash_mix(th, (uint64_t)(uintptr_t)items[i]);
      ModuleStyle is = tray_item_frame(bar, items[i]); // CSS / hover / animation
      th = hash_mix(th, style_sig(&is));
    }
    if ((size_t)o < ksz - 16)
      snprintf(key + o, ksz - (size_t)o, "|t%016llx|s%d|n%d",
               (unsigned long long)th, e->tray_icon_size, n);
  } else if ((size_t)o < ksz - 1) {
    // Hash the whole text: copying it into the fixed-size key cut long module
    // texts short, so a change past the cut (e.g. a trailing elapsed time)
    // looked like "unchanged" and the old raster was reused.
    uint64_t th = 1469598103934665603ULL;
    for (const char *p = e->text ? e->text : ""; *p; p++)
      th = hash_mix(th, (unsigned char)*p);
    snprintf(key + o, ksz - (size_t)o, "|%016llx", (unsigned long long)th);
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
  if (tag && tag->bar && tag->idx >= 0 && tag->idx < MANGOBAR_BUF_POOL) {
    tag->bar->buf_busy[tag->idx] = false;
    if (tag->bar->commit_pending)
      tag->bar->redraw = true; // retry the deferred commit right away
  }
}

// The compositor is ready for the next frame: lets animation draw once per
// presented frame instead of on a fixed timer.
static void bar_frame_done(void *data, struct wl_callback *cb, uint32_t t) {
  (void)t;
  Bar *bar = data;
  wl_callback_destroy(cb);
  if (bar->frame_cb == cb)
    bar->frame_cb = NULL;
  if (bar->anim.running)
    bar->redraw = true;
}
static const struct wl_callback_listener bar_frame_listener = {
    .done = bar_frame_done,
};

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
  if (bar->anim.running && !bar->frame_cb) {
    bar->frame_cb = wl_surface_frame(bar->wl_surface);
    if (bar->frame_cb)
      wl_callback_add_listener(bar->frame_cb, &bar_frame_listener, bar);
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
  tray_anim_update(bar, now); // pinned tray boxes: before any width is measured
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
                     scratch[i].st->font_weight, scratch[i].st->font_size,
                     module_ellipsis("title"));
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
    x = g.end + me.gap_after;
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

  // Bar background: the bottom layer behind everything, across the whole bar.
  // Container backdrops and modules are composited over it, so any of them with
  // a transparent background shows the layer below.
  bool mid_valid = bar->width > 0;
  int mid_x0 = 0;
  int mid_x1 = (int)bar->width;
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
                       center_ents[i].st->font_weight, center_ents[i].st->font_size,
                       module_ellipsis("title"));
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
      cx = g.end + me.gap_after;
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
    cur_x = g.end + me.gap_after;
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
    if (mpd_debug() && le->e.module && !strcmp(le->e.module, "mpd"))
      fprintf(stderr, "[mpd] draw: key_same=%d text='%s'\n", key_same,
              le->e.text ? le->e.text : "");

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
