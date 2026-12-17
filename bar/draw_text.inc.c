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
