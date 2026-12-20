#include <fontconfig/fontconfig.h>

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

// ---------- Config font: family name or font file ----------
static bool font_is_path(const char *s) {
  size_t n = strcspn(s, ":");
  if (!n)
    return false;
  if (s[0] == '/' || s[0] == '~' || (s[0] == '.' && s[1] == '/'))
    return true;
  static const char *const ext[] = {".ttf", ".otf", ".ttc", ".otc"};
  for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
    size_t l = strlen(ext[i]);
    if (n > l && !strncasecmp(s + n - l, ext[i], l))
      return true;
  }
  return false;
}

static void fc_escape(const char *in, char *out, size_t sz) {
  size_t o = 0;
  for (; *in && o + 2 < sz; in++) {
    if (strchr("\\-:,=", *in))
      out[o++] = '\\';
    out[o++] = *in;
  }
  out[o] = '\0';
}

// Turn the config `font` into an fcft/fontconfig pattern. A family name is
// used as is. A font file ("/path/f.ttf[:size=N]", "~/f.otf") is registered
// with fontconfig and matched by its family and file.
static void font_spec_from_config(const char *cfg, char *out, size_t sz) {
  if (!font_is_path(cfg)) {
    snprintf(out, sz, "%s", cfg);
    return;
  }
  size_t n = strcspn(cfg, ":");
  char path[PATH_MAX];
  const char *home = getenv("HOME");
  if (cfg[0] == '~' && (cfg[1] == '/' || n == 1) && home)
    snprintf(path, sizeof(path), "%s%.*s", home, (int)n - 1, cfg + 1);
  else
    snprintf(path, sizeof(path), "%.*s", (int)n, cfg);
  const char *rest = cfg + n; // ":size=N:..." or ""
  char fam[256] = "", epath[2 * PATH_MAX];
  FcConfigAppFontAddFile(NULL, (const FcChar8 *)path);
  FcFontSet *fs = FcFontSetCreate();
  if (fs) {
    FcFileScan(fs, NULL, NULL, NULL, (const FcChar8 *)path, FcFalse);
    FcChar8 *name = NULL;
    if (fs->nfont > 0 &&
        FcPatternGetString(fs->fonts[0], FC_FAMILY, 0, &name) == FcResultMatch)
      fc_escape((const char *)name, fam, sizeof(fam));
    FcFontSetDestroy(fs);
  }
  if (!fam[0])
    fprintf(stderr, "mangobar: cannot read font file '%s'\n", path);
  fc_escape(path, epath, sizeof(epath));
  bool has_size = strstr(rest, ":size=") || strstr(rest, ":pixelsize=");
  snprintf(out, sz, "%s:file=%s%s%s", fam, epath, rest,
           has_size ? "" : ":size=12");
}

// ---------- Per-module font weight and size ----------
// A module's `font-weight` / `font-size` pick a variant of the bar font.
// Variants are cached by (size, weight, scale).
#define WFONT_MAX 32
static struct {
  char weight[24];
  double size;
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

// Font for a module weight / size (0 = bar size) at `scale`, or NULL when
// the default bar font should be used.
static struct fcft_font *font_for_weight(const char *weight, double size,
                                         int scale) {
  const char *gw = g_style_sheet.font_weight;
  bool wdef = !weight || !*weight || !strcasecmp(weight, gw) ||
              (weight_is_regular(weight) && weight_is_regular(gw));
  if (size < 0)
    size = 0;
  if (wdef && size <= 0)
    return NULL;
  if (scale < 1)
    scale = 1;
  const char *kw = wdef ? "" : weight;
  int free_slot = -1;
  for (int i = 0; i < WFONT_MAX; i++) {
    if (!wfont_cache[i].f) {
      if (free_slot < 0)
        free_slot = i;
      continue;
    }
    if (wfont_cache[i].scale == scale && wfont_cache[i].size == size &&
        !strcmp(wfont_cache[i].weight, kw))
      return wfont_cache[i].f == font ? NULL : wfont_cache[i].f;
  }
  if (free_slot < 0)
    return NULL;
  char name[256], sized[256];
  if (wdef)
    snprintf(name, sizeof(name), "%s", g_font_base);
  else
    style_font_with_weight(g_font_base, weight, name, sizeof(name));
  style_font_with_size(name, size, scale, sized, sizeof(sized));
  struct fcft_font *f = fcft_from_name(1, (const char *[]){sized}, NULL);
  snprintf(wfont_cache[free_slot].weight, sizeof(wfont_cache[free_slot].weight),
           "%s", kw);
  wfont_cache[free_slot].size = size;
  wfont_cache[free_slot].scale = scale;
  wfont_cache[free_slot].f = f ? f : font; // failed: fall back to the bar font
  return f;
}

// Text width using the module's own weight / size (weight may be NULL / "").
static uint32_t text_metrics_w(const char *weight, double size,
                               const char *text, int32_t *min_x,
                               int32_t *max_x) {
  struct fcft_font *f = font_for_weight(weight, size, 1);
  return text_metrics_font(f ? f : font, text, min_x, max_x);
}

// ---------- Perceptual glyph weight ----------
// The old approach re-composited every glyph shifted by 1px right/down. That
// was blind to colour, font and size: it smeared stems asymmetrically (noise),
// and light-on-dark text, which already looks heavier (irradiation), came out
// bloated. Instead the glyph *coverage* is remapped through a curve
//     cov' = cov ^ gamma,   gamma = BIAS * exp(WEIGHT * (L_fg - L_bg))
// Geometry never moves, so it is independent of font-family / size / scale.
//   L_fg > L_bg (light text, dark box): gamma > 1 -> edges thinned
//   L_fg < L_bg (dark text, light box): gamma < 1 -> edges firmed up
// and the effect fades to nothing as fg and bg approach each other.
//   MANGOBAR_GLYPH_WEIGHT  strength of the polarity correction (0 = off)
//   MANGOBAR_GLYPH_BIAS    overall weight for every colour (<1 heavier,
//                          >1 lighter; 1.0 = neutral)
#ifndef MANGOBAR_GLYPH_WEIGHT
#define MANGOBAR_GLYPH_WEIGHT 0.5f
#endif
#ifndef MANGOBAR_GLYPH_BIAS
#define MANGOBAR_GLYPH_BIAS 0.7f
#endif

static float color_luma(const pixman_color_t *c) {
  return (0.2126f * c->red + 0.7152f * c->green + 0.0722f * c->blue) / 65535.f;
}

// Fills lut[] for a fg/bg lightness pair (bg_color may be NULL or fully
// transparent: assume the opposite polarity of fg). Rebuilt only on change.
static const uint8_t *glyph_lut(const pixman_color_t *fg_color,
                                const pixman_color_t *bg_color) {
  static uint8_t lut[256];
  static float last_fg = -1.f, last_bg = -1.f;
  float fl = color_luma(fg_color);
  float bl = (bg_color && bg_color->alpha) ? color_luma(bg_color)
                                           : (fl < 0.5f ? 1.f : 0.f);
  if (fl == last_fg && bl == last_bg)
    return lut;
  last_fg = fl;
  last_bg = bl;
  float gamma = MANGOBAR_GLYPH_BIAS * expf(MANGOBAR_GLYPH_WEIGHT * (fl - bl));
  for (int i = 0; i < 256; i++)
    lut[i] = (uint8_t)(powf(i / 255.f, gamma) * 255.f + 0.5f);
  return lut;
}

// Coverage of `g` remapped through `lut`, in a reusable scratch image.
// Returns NULL (caller uses g->pix as is) for non-a8 / empty glyphs.
static pixman_image_t *glyph_remap(const struct fcft_glyph *g,
                                   const uint8_t *lut) {
  static uint8_t *scratch;
  static size_t scratch_sz;
  if (g->width <= 0 || g->height <= 0 ||
      pixman_image_get_format(g->pix) != PIXMAN_a8)
    return NULL;
  int w = g->width, h = g->height;
  int dst_stride = (w + 3) & ~3; // pixman wants 4-byte aligned rows
  size_t need = (size_t)dst_stride * h;
  if (need > scratch_sz) {
    uint8_t *n = realloc(scratch, need);
    if (!n)
      return NULL;
    scratch = n;
    scratch_sz = need;
  }
  const uint8_t *src = (const uint8_t *)pixman_image_get_data(g->pix);
  int src_stride = pixman_image_get_stride(g->pix);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      scratch[(size_t)y * dst_stride + x] = lut[src[(size_t)y * src_stride + x]];
  return pixman_image_create_bits(PIXMAN_a8, w, h, (uint32_t *)scratch,
                                  dst_stride);
}

static uint32_t draw_text(const char *text, uint32_t x, uint32_t y,
                          pixman_image_t *fg, pixman_image_t *fg_mask,
                          pixman_image_t *bg, pixman_color_t *fg_color,
                          pixman_color_t *bg_color, uint32_t max_x,
                          uint32_t buf_h, const char *weight, double fsize) {
  if (!text || !*text || x >= max_x)
    return x;
  uint32_t scale = g_draw_scale > 0 ? g_draw_scale : 1;
  struct fcft_font *df = g_draw_font ? g_draw_font : font;
  struct fcft_font *wf = font_for_weight(weight, fsize, (int)scale);
  uint32_t dx = x * scale;
  uint32_t dy = y * scale;
  if (wf) {
    // y is the baseline for the bar font: re-centre it for this font
    struct fcft_font *ref = df;
    df = wf;
    dy = (uint32_t)((int32_t)dy + ((df->ascent - df->descent) -
                                   (ref->ascent - ref->descent)) / 2);
  }
  const uint8_t *lut = fg_color ? glyph_lut(fg_color, bg_color) : NULL;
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
      pixman_image_t *cov = glyph_remap(g, lut); // NULL -> raw coverage
      pixman_image_composite32(PIXMAN_OP_OVER, cov ? cov : g->pix, mask,
                               fg_mask, 0, 0, 0, 0, gx, (int32_t)dy - g->y,
                               g->width, g->height);
      if (cov)
        pixman_image_unref(cov);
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
