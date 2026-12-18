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
static const uint32_t mpd_fg_color_hex = 0xC68A93FF;
static const uint32_t mpd_bg_color_hex = 0x201B14FF;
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

// Copy at most max_chars UTF-8 characters of src; when src is longer, append
// `ellipsis` (NULL = "..."; "" = plain cut).
static void truncate_utf8_string(char *dest, const char *src, size_t dest_size,
                                 int max_chars, const char *ellipsis) {
  if (!ellipsis)
    ellipsis = "...";
  size_t ellen = strlen(ellipsis);
  if (!src || !dest || dest_size == 0)
    return;
  if (max_chars <= 0) {
    dest[0] = '\0';
    return;
  }
  uint32_t state = 0, codepoint = 0;
  int chars = 0;
  size_t i = 0, last_valid_len = 0;
  while (src[i] && i + ellen + 1 < dest_size) {
    dest[i] = src[i];
    if (utf8_decode(&state, &codepoint, (uint8_t)src[i]) == 0) {
      chars++;
      last_valid_len = i + 1;
      if (chars == max_chars && src[i + 1] != '\0') {
        memcpy(dest + last_valid_len, ellipsis, ellen + 1);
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
