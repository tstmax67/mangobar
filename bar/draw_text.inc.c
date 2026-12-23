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
// The bar has its own Pango font map: the default one, used by the menu and
// tooltip, is dropped when idle, which the always-visible bar must not be.
static PangoFontMap *g_bar_fontmap;
static PangoContext *g_bar_context;

// Recently shaped strings: the same text is measured and drawn many times.
#define LAYOUT_CACHE 64
static struct {
  const BarFont *f;
  char *text;
  PangoLayout *layout;
  PangoLayoutLine *line; // first line, owned by `layout`
  uint64_t used;
  uint32_t hash;           // of `text`, to skip most string compares
  int32_t min_x, max_x;    // whole-line bounds, see line_bounds()
  int ink_y, ink_h;        // pixel ink extents of the line
} layout_cache[LAYOUT_CACHE];
static uint64_t layout_clock;

static void layout_entry_free(int i) {
  if (layout_cache[i].layout)
    g_object_unref(layout_cache[i].layout);
  free(layout_cache[i].text);
  memset(&layout_cache[i], 0, sizeof(layout_cache[i]));
}

static void bar_font_free(BarFont *f) {
  if (!f)
    return;
  for (int i = 0; i < LAYOUT_CACHE; i++)
    if (layout_cache[i].f == f)
      layout_entry_free(i);
  pango_font_description_free(f->desc);
  free(f);
}

static void bar_text_fini(void) {
  for (int i = 0; i < LAYOUT_CACHE; i++)
    layout_entry_free(i);
  g_clear_object(&g_bar_context);
  g_clear_object(&g_bar_fontmap);
}

static bool bar_context_init(void) {
  if (g_bar_context)
    return true;
  g_bar_fontmap = pango_cairo_font_map_new();
  if (!g_bar_fontmap)
    return false;
  g_bar_context = pango_font_map_create_context(g_bar_fontmap);
  cairo_font_options_t *opt = cairo_font_options_create();
  cairo_font_options_set_antialias(opt, CAIRO_ANTIALIAS_GRAY);
  pango_cairo_context_set_font_options(g_bar_context, opt);
  cairo_font_options_destroy(opt);
  return true;
}

// Load a fontconfig pattern string ("Family:size=12:weight=bold").
static BarFont *bar_font_load(const char *name) {
  if (!bar_context_init())
    return NULL;
  FcPattern *p = FcNameParse((const FcChar8 *)name);
  if (!p)
    return NULL;
  // A font file registered just now is unknown to an existing font map
  if (strstr(name, ":file="))
    pango_fc_font_map_config_changed(PANGO_FC_FONT_MAP(g_bar_fontmap));

  // Requested families, then the pixel size as fontconfig computes it
  char fam[512] = "";
  FcChar8 *s;
  for (int i = 0; FcPatternGetString(p, FC_FAMILY, i, &s) == FcResultMatch;
       i++) {
    size_t n = strlen(fam);
    snprintf(fam + n, sizeof(fam) - n, "%s%s", i ? "," : "", (const char *)s);
  }
  FcConfigSubstitute(NULL, p, FcMatchPattern);
  FcDefaultSubstitute(p);
  double px = 0;
  if (FcPatternGetDouble(p, FC_PIXEL_SIZE, 0, &px) != FcResultMatch || px <= 0)
    px = 16;
  int weight = FC_WEIGHT_REGULAR, slant = FC_SLANT_ROMAN;
  FcPatternGetInteger(p, FC_WEIGHT, 0, &weight);
  FcPatternGetInteger(p, FC_SLANT, 0, &slant);
  FcPatternDestroy(p);

  BarFont *f = calloc(1, sizeof(*f));
  if (!f)
    return NULL;
  f->desc = pango_font_description_new();
  pango_font_description_set_family(f->desc, fam[0] ? fam : "sans-serif");
  pango_font_description_set_weight(f->desc,
                                    (PangoWeight)FcWeightToOpenType(weight));
  pango_font_description_set_style(f->desc,
                                   slant == FC_SLANT_ROMAN ? PANGO_STYLE_NORMAL
                                   : slant == FC_SLANT_ITALIC
                                       ? PANGO_STYLE_ITALIC
                                       : PANGO_STYLE_OBLIQUE);
  pango_font_description_set_absolute_size(f->desc, px * PANGO_SCALE);

  PangoFont *pf =
      pango_font_map_load_font(g_bar_fontmap, g_bar_context, f->desc);
  if (!pf) {
    bar_font_free(f);
    return NULL;
  }
  PangoFontMetrics *m = pango_font_get_metrics(pf, NULL);
  f->ascent = PANGO_PIXELS_CEIL(pango_font_metrics_get_ascent(m));
  f->descent = PANGO_PIXELS_CEIL(pango_font_metrics_get_descent(m));
  pango_font_metrics_unref(m);
  g_object_unref(pf);
  return f;
}

// Horizontal ink bounds in px of the glyphs starting left of `stop`. Blank
// glyphs count as a point at their position, so outer spaces keep their room.
static void line_bounds(PangoLayoutLine *line, int32_t stop, int32_t *min_x,
                        int32_t *max_x) {
  int32_t mn = INT32_MAX, mx = INT32_MIN;
  int pen = 0;
  for (GSList *l = line ? line->runs : NULL; l; l = l->next) {
    PangoGlyphItem *run = l->data;
    for (int i = 0; i < run->glyphs->num_glyphs; i++) {
      const PangoGlyphInfo *g = &run->glyphs->glyphs[i];
      PangoRectangle ink;
      pango_font_get_glyph_extents(run->item->analysis.font, g->glyph, &ink,
                                   NULL);
      int x = pen + g->geometry.x_offset + ink.x;
      pen += g->geometry.width;
      int32_t a = PANGO_PIXELS_FLOOR(x), b = PANGO_PIXELS_CEIL(x + ink.width);
      if (a >= stop)
        continue;
      if (a < mn)
        mn = a;
      if (b > mx)
        mx = b;
    }
  }
  *min_x = mn == INT32_MAX ? 0 : mn;
  *max_x = mx == INT32_MIN ? 0 : mx;
}

// `text` shaped with `f`, with its metrics. Owned by the cache and valid until
// the next call.
typedef __typeof__(layout_cache[0]) ShapedText;
static const ShapedText *shaped_text(const BarFont *f, const char *text) {
  uint32_t hash = 2166136261u;
  for (const char *p = text; *p; p++)
    hash = (hash ^ (unsigned char)*p) * 16777619u;
  int slot = 0;
  for (int i = 0; i < LAYOUT_CACHE; i++) {
    if (layout_cache[i].f == f && layout_cache[i].hash == hash &&
        !strcmp(layout_cache[i].text, text)) {
      layout_cache[i].used = ++layout_clock;
      return &layout_cache[i];
    }
    if (layout_cache[i].used < layout_cache[slot].used)
      slot = i;
  }
  char *copy = strdup(text);
  if (!copy)
    return NULL;
  layout_entry_free(slot);
  ShapedText *e = &layout_cache[slot];
  e->layout = pango_layout_new(g_bar_context);
  pango_layout_set_font_description(e->layout, f->desc);
  pango_layout_set_text(e->layout, text, -1);
  e->line = pango_layout_get_line_readonly(e->layout, 0);
  e->f = f;
  e->text = copy;
  e->hash = hash;
  e->used = ++layout_clock;
  line_bounds(e->line, INT32_MAX, &e->min_x, &e->max_x);
  PangoRectangle ink = {0};
  if (e->line)
    pango_layout_line_get_pixel_extents(e->line, &ink, NULL);
  e->ink_y = ink.y;
  e->ink_h = ink.height;
  return e;
}

// Measure rendered text width and bounds (incl. glyph bearings) in px
static uint32_t text_metrics_font(const BarFont *f, const char *text,
                                  int32_t *min_x, int32_t *max_x) {
  const ShapedText *t = shaped_text(f, text);
  int32_t mn = t ? t->min_x : 0, mx = t ? t->max_x : 0;
  if (min_x)
    *min_x = mn;
  if (max_x)
    *max_x = mx;
  return (uint32_t)(mx - mn);
}

static bool run_is_color(const PangoGlyphItem *run) {
  PangoFont *font_ = run->item->analysis.font;
  FcBool color = FcFalse;
  if (font_ && PANGO_IS_FC_FONT(font_))
    FcPatternGetBool(pango_fc_font_get_pattern(PANGO_FC_FONT(font_)), FC_COLOR,
                     0, &color);
  return color;
}

static bool line_has_runs(PangoLayoutLine *line, bool color) {
  for (GSList *l = line ? line->runs : NULL; l; l = l->next)
    if (run_is_color(l->data) == color)
      return true;
  return false;
}

// Draw either the color runs (ARGB32) or the others (A8 coverage) of `line`
// with the baseline origin at (x, y). Returns the number of runs drawn.
static int render_runs(cairo_surface_t *s, PangoLayoutLine *line, bool color,
                       double x, double y) {
  cairo_t *cr = cairo_create(s);
  cairo_set_source_rgba(cr, 1, 1, 1, 1);
  int pen = 0, drawn = 0;
  for (GSList *l = line->runs; l; l = l->next) {
    PangoGlyphItem *run = l->data;
    if (run_is_color(run) == color) {
      cairo_move_to(cr, x + (double)pen / PANGO_SCALE, y);
      pango_cairo_show_glyph_string(cr, run->item->analysis.font, run->glyphs);
      drawn++;
    }
    pen += pango_glyph_string_get_width(run->glyphs);
  }
  cairo_destroy(cr);
  cairo_surface_flush(s);
  return drawn;
}

static BarFont *font_cache[8];
static int font_cache_scale[8];

// Drop every scale-adjusted font (hot reload swaps the base font). Fonts
// aliasing `font` are left alone; the caller owns that one.
static void wfont_cache_reset(void);
static void font_cache_reset(void) {
  for (int i = 0; i < 8; i++) {
    if (font_cache[i] && font_cache[i] != font)
      bar_font_free(font_cache[i]);
    font_cache[i] = NULL;
    font_cache_scale[i] = 0;
  }
  wfont_cache_reset();
}

// Create or fetch a font sized for `scale` (HiDPI rendering).
static BarFont *font_for_scale(int scale) {
  BarFont **cache = font_cache;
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
  BarFont *f = bar_font_load(buf);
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

// Turn the config `font` into a fontconfig pattern. A family name is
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
  BarFont *f;
} wfont_cache[WFONT_MAX];

static void wfont_cache_reset(void) {
  for (int i = 0; i < WFONT_MAX; i++) {
    if (wfont_cache[i].f && wfont_cache[i].f != font)
      bar_font_free(wfont_cache[i].f);
    memset(&wfont_cache[i], 0, sizeof(wfont_cache[i]));
  }
}

static bool weight_is_regular(const char *w) {
  return !w || !*w || !strcasecmp(w, "normal") || !strcasecmp(w, "regular") ||
         !strcmp(w, "400");
}

// Font for a module weight / size (0 = bar size) at `scale`, or NULL when
// the default bar font should be used.
static BarFont *font_for_weight(const char *weight, double size,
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
  BarFont *f = bar_font_load(sized);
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
  BarFont *f = font_for_weight(weight, size, 1);
  return text_metrics_font(f ? f : font, text, min_x, max_x);
}

// Byte index in `text` of the character at `px` from its start: a cheap guess
// for where to cut it, taken from the already shaped line.
static int text_index_at(const char *weight, double size, const char *text,
                         int px) {
  BarFont *f = font_for_weight(weight, size, 1);
  const ShapedText *t = shaped_text(f ? f : font, text);
  int index = 0, trailing = 0;
  if (t && t->line && px > 0)
    pango_layout_line_x_to_index(t->line, px * PANGO_SCALE, &index, &trailing);
  return index;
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
  // Small pool keyed by lightness quantized to 1/32, so modules with different
  // colours do not rebuild one table (256 powf calls) on every switch.
  enum { LUTS = 4 };
  static struct {
    uint8_t lut[256];
    int kf, kb;
    bool ok;
  } pool[LUTS];
  static int next;
  float fl = color_luma(fg_color);
  float bl = (bg_color && bg_color->alpha) ? color_luma(bg_color)
                                           : (fl < 0.5f ? 1.f : 0.f);
  int kf = (int)(fl * 32.f + 0.5f), kb = (int)(bl * 32.f + 0.5f);
  for (int i = 0; i < LUTS; i++)
    if (pool[i].ok && pool[i].kf == kf && pool[i].kb == kb)
      return pool[i].lut;
  int e = next;
  next = (next + 1) % LUTS;
  pool[e].ok = true;
  pool[e].kf = kf;
  pool[e].kb = kb;
  float gamma = MANGOBAR_GLYPH_BIAS *
                expf(MANGOBAR_GLYPH_WEIGHT * ((kf - kb) / 32.f));
  for (int i = 0; i < 256; i++)
    pool[e].lut[i] = (uint8_t)(powf(i / 255.f, gamma) * 255.f + 0.5f);
  return pool[e].lut;
}

// Device-pixel origin of the module raster being painted.
static int32_t g_ras_x, g_ras_y;

static inline uint32_t mul8(uint32_t a, uint32_t b) { // a * b / 255, rounded
  uint32_t t = a * b + 0x80;
  return (t + (t >> 8)) >> 8;
}
static inline uint32_t sat8(uint32_t v) { return v > 255 ? 255 : v; }
// mul8() on the two bytes held in bits 0-7 and 16-23, with one multiply
static inline uint32_t mul8x2(uint32_t pair, uint32_t b) {
  uint32_t t = pair * b + 0x00800080;
  return ((t + ((t >> 8) & 0x00ff00ff)) >> 8) & 0x00ff00ff;
}
static inline uint32_t add8x2(uint32_t x, uint32_t y) { // saturating
  uint32_t t = x + y;
  t |= 0x01000100 - ((t >> 8) & 0x00ff00ff);
  return t & 0x00ff00ff;
}

// An image surface holding the color or the gray runs of `line`, or NULL.
static cairo_surface_t *glyph_surface(PangoLayoutLine *line, bool color, int w,
                                      int h, int x, int y) {
  if (!line_has_runs(line, color))
    return NULL;
  cairo_surface_t *s = cairo_image_surface_create(
      color ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_A8, w, h);
  if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS ||
      !render_runs(s, line, color, x, y)) {
    cairo_surface_destroy(s);
    return NULL;
  }
  return s;
}

// Draw `text` onto the premultiplied ARGB image `dst`, whose top left corner is
// at (g_ras_x, g_ras_y). One pass over the glyph box: no layer images.
static void draw_text(const char *text, uint32_t x, uint32_t y,
                      pixman_image_t *dst, const pixman_color_t *fg_color,
                      const pixman_color_t *bg_color, uint32_t max_x,
                      const char *weight, double fsize) {
  if (!text || !*text || x >= max_x || !dst || !fg_color)
    return;
  uint32_t scale = g_draw_scale > 0 ? g_draw_scale : 1;
  BarFont *df = g_draw_font ? g_draw_font : font;
  BarFont *wf = font_for_weight(weight, fsize, (int)scale);
  int32_t dx = (int32_t)(x * scale);
  int32_t dy = (int32_t)(y * scale);
  if (wf) {
    // y is the baseline for the bar font: re-centre it for this font
    BarFont *ref = df;
    df = wf;
    dy += ((df->ascent - df->descent) - (ref->ascent - ref->descent)) / 2;
  }
  const ShapedText *t = shaped_text(df, text);
  if (!t || !t->line)
    return;
  // x is the glyph-box left; the origin is shifted by the first left bearing
  int32_t mn = t->min_x, mx = t->max_x;
  // Only text that is actually clipped needs a second walk over the glyphs
  int32_t stop = mn + (int32_t)(max_x * scale) - dx;
  if (stop <= mx)
    line_bounds(t->line, stop, &mn, &mx);
  int w = mx - mn, h = t->ink_h + 2, top = t->ink_y - 1;
  if (w <= 0 || t->ink_h <= 0)
    return;

  cairo_surface_t *gray = glyph_surface(t->line, false, w, h, -mn, -top);
  cairo_surface_t *color = glyph_surface(t->line, true, w, h, -mn, -top);
  if (gray || color) {
    const uint8_t *lut = glyph_lut(fg_color, bg_color);
    const uint8_t *gdata = gray ? cairo_image_surface_get_data(gray) : NULL;
    const uint8_t *cdata = color ? cairo_image_surface_get_data(color) : NULL;
    int gstride = gray ? cairo_image_surface_get_stride(gray) : 0;
    int cstride = color ? cairo_image_surface_get_stride(color) : 0;
    uint32_t *out = pixman_image_get_data(dst);
    int ostride = pixman_image_get_stride(dst) / 4;
    int ox = dx - g_ras_x, oy = dy + top - g_ras_y;
    int i0 = ox < 0 ? -ox : 0, j0 = oy < 0 ? -oy : 0;
    int i1 = pixman_image_get_width(dst) - ox;
    int j1 = pixman_image_get_height(dst) - oy;
    if (i1 > w)
      i1 = w;
    if (j1 > h)
      j1 = h;
    uint32_t fr = fg_color->red >> 8, fg = fg_color->green >> 8,
             fb = fg_color->blue >> 8;
    for (int j = j0; j < j1; j++) {
      uint32_t *row = out + (oy + j) * ostride + ox;
      const uint32_t *crow =
          cdata ? (const uint32_t *)(cdata + j * cstride) : NULL;
      for (int i = i0; i < i1; i++) {
        uint32_t m = gdata ? lut[gdata[j * gstride + i]] : 0;
        uint32_t r = fr, g = fg, b = fb;
        if (crow) { // color glyphs over the text color, coverage accumulated
          uint32_t c = crow[i], inv = 255 - (c >> 24);
          r = sat8(((c >> 16) & 0xff) + mul8(r, inv));
          g = sat8(((c >> 8) & 0xff) + mul8(g, inv));
          b = sat8((c & 0xff) + mul8(b, inv));
          m = sat8((c >> 24) + mul8(m, inv));
        }
        if (!m)
          continue;
        if (m == 255) { // solid: nothing of the background remains
          row[i] = 0xff000000u | r << 16 | g << 8 | b;
          continue;
        }
        // source (r, g, b, m) * m, over the destination
        uint32_t a = mul8(m, m), inv = 255 - a, d = row[i];
        uint32_t rb = add8x2(mul8x2(r << 16 | b, m), mul8x2(d & 0x00ff00ff, inv));
        uint32_t ag = add8x2(a << 16 | mul8(g, m),
                             mul8x2((d >> 8) & 0x00ff00ff, inv));
        row[i] = ag << 8 | rb;
      }
    }
  }
  if (gray)
    cairo_surface_destroy(gray);
  if (color)
    cairo_surface_destroy(color);
}
