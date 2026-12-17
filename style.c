#define _GNU_SOURCE
#include <math.h>
#include "style.h"

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MANGOBAR_MAX_IMPORT_DEPTH 8
#define MANGOBAR_MAX_LOADED_FILES 32

static void apply_rule(Style *dst, const StyleRule *r);
static int style_parse_internal(StyleSheet *ss, const char *buf,
                                const char *base_dir, char (*stack)[PATH_MAX],
                                int depth);
static int style_load_recursive(StyleSheet *ss, const char *path,
                                char (*stack)[PATH_MAX], int depth);

static char *read_file(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f)
    return NULL;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return NULL;
  }
  long sz = ftell(f);
  if (sz < 0) {
    fclose(f);
    return NULL;
  }
  rewind(f);
  char *buf = malloc((size_t)sz + 1);
  if (!buf) {
    fclose(f);
    return NULL;
  }
  size_t rd = fread(buf, 1, (size_t)sz, f);
  buf[rd] = '\0';
  fclose(f);
  return buf;
}

static int parse_import_url(const char **pp, char *out, size_t outsz) {
  const char *p = *pp;
  while (*p && isspace((unsigned char)*p))
    p++;
  out[0] = '\0';
  if (*p == '"' || *p == '\'') {
    char q = *p++;
    size_t n = 0;
    while (*p && *p != q && n + 1 < outsz)
      out[n++] = *p++;
    out[n] = '\0';
    if (*p == q)
      p++;
    *pp = p;
    return 1;
  }
  if (strncmp(p, "url(", 4) == 0) {
    p += 4;
    while (*p && isspace((unsigned char)*p))
      p++;
    char q = 0;
    if (*p == '"' || *p == '\'')
      q = *p++;
    size_t n = 0;
    if (q) {
      while (*p && *p != q && n + 1 < outsz)
        out[n++] = *p++;
      if (*p == q)
        p++;
    } else {
      while (*p && *p != ')' && !isspace((unsigned char)*p) &&
             n + 1 < outsz)
        out[n++] = *p++;
    }
    out[n] = '\0';
    while (*p && *p != ')')
      p++;
    if (*p == ')')
      p++;
    *pp = p;
    return 1;
  }
  return 0;
}

static void expand_tilde(const char *in, char *out, size_t outsz) {
  if (in[0] == '~' && (in[1] == '/' || in[1] == '\0')) {
    const char *home = getenv("HOME");
    if (home && *home) {
      snprintf(out, outsz, "%s%s", home, in + 1);
      return;
    }
  }
  snprintf(out, outsz, "%s", in);
}

static int config_dir(char *out, size_t outsz) {
  const char *xdg = getenv("XDG_CONFIG_HOME");
  if (xdg && *xdg) {
    snprintf(out, outsz, "%s/mangobar", xdg);
    return 0;
  }
  const char *home = getenv("HOME");
  if (home && *home) {
    snprintf(out, outsz, "%s/.config/mangobar", home);
    return 0;
  }
  return -1;
}

static int try_load(StyleSheet *ss, const char *full, char (*stack)[PATH_MAX],
                    int depth) {
  if (access(full, R_OK) != 0)
    return -1;
  return style_load_recursive(ss, full, stack, depth + 1) == 0 ? 0 : -1;
}

static int join_path(char *out, size_t outsz, const char *dir,
                     const char *file) {
  size_t dl = strlen(dir), fl = strlen(file);
  if (dl + 1 + fl + 1 > outsz)
    return -1;
  memcpy(out, dir, dl);
  out[dl] = '/';
  memcpy(out + dl + 1, file, fl + 1);
  return 0;
}

static void import_css(StyleSheet *ss, const char *base_dir, const char *url,
                       char (*stack)[PATH_MAX], int depth) {
  char full[PATH_MAX];
  if (url[0] == '~' || url[0] == '/') {
    expand_tilde(url, full, sizeof(full));
    if (try_load(ss, full, stack, depth) != 0)
      fprintf(stderr, "mangobar: failed to import css: %s\n", full);
    return;
  }
  char cfg[PATH_MAX];
  int have_cfg = config_dir(cfg, sizeof(cfg)) == 0;
  const char *dirs[3] = {base_dir, have_cfg ? cfg : NULL, "."};
  for (int i = 0; i < 3; i++) {
    if (!dirs[i] || !*dirs[i])
      continue;
    if (join_path(full, sizeof(full), dirs[i], url) != 0)
      continue;
    if (try_load(ss, full, stack, depth) == 0)
      return;
  }
  fprintf(stderr, "mangobar: failed to import css: %s\n", url);
}

static void skip_ws_comments(const char **p) {
  for (;;) {
    const char *s = *p;
    while (*s && isspace((unsigned char)*s))
      s++;
    if (s[0] == '/' && s[1] == '*') {
      s += 2;
      while (*s && !(s[0] == '*' && s[1] == '/'))
        s++;
      if (*s)
        s += 2;
      *p = s;
    } else {
      *p = s;
      return;
    }
  }
}

// Parse #RGB / #RGBA / #RRGGBB / #AARRGGBB -> ARGB (uint32)
static int parse_hex_color(const char *s, uint32_t *out) {
  if (*s == '#')
    s++;
  size_t n = strlen(s);
  if (n != 3 && n != 4 && n != 6 && n != 8)
    return 0;
  for (size_t i = 0; i < n; i++)
    if (!isxdigit((unsigned char)s[i]))
      return 0;
  char buf[16];
  int b = 0;
  if (n == 3 || n == 4) {
    for (size_t i = 0; i < n; i++) {
      buf[b++] = s[i];
      buf[b++] = s[i];
    }
    buf[b] = '\0';
  } else {
    strcpy(buf, s);
    b = (int)n;
  }
  unsigned long v = strtoul(buf, NULL, 16);
  if (b == 6)
    v = (v << 8) | 0xFFu; // fill alpha when absent
  *out = (uint32_t)v;
  return 1;
}

static int parse_int(const char *s) {
  while (*s && !isdigit((unsigned char)*s))
    s++;
  if (!isdigit((unsigned char)*s))
    return 0;
  int sign = 1;
  const char *q = s;
  while (q > s && (q[-1] == '-' || q[-1] == '+')) {
    if (q[-1] == '-')
      sign = -sign;
    q--;
  }
  return sign * atoi(s);
}

static const char *find_var(const StyleSheet *ss, const char *name) {
  for (int i = 0; i < ss->var_count; i++)
    if (strcmp(ss->var_names[i], name) == 0)
      return ss->var_values[i];
  return NULL;
}

// True when `p` starts with the whole CSS keyword `kw` (case-insensitive).
static int css_keyword(const char *p, const char *kw) {
  size_t n = strlen(kw);
  return strncasecmp(p, kw, n) == 0 && !isalnum((unsigned char)p[n]) &&
         p[n] != '-' && p[n] != '_';
}

// Resolve a color value to hex:
// supports #hex, @var, mix()/shade(), linear-gradient(...) (first color),
// transparent / none (fully transparent)
static int parse_color_token(const StyleSheet *ss, const char *tok,
                             uint32_t *out, int depth);
static int resolve_color_value(const StyleSheet *ss, const char *val,
                               char *out, size_t outsz) {
  const char *p = val;
  while (*p && isspace((unsigned char)*p))
    p++;
  if (css_keyword(p, "none") || css_keyword(p, "transparent")) {
    snprintf(out, outsz, "#00000000");
    return 1;
  }
  if (strncmp(p, "mix(", 4) == 0 || strncmp(p, "shade(", 6) == 0 ||
      strncmp(p, "alpha(", 6) == 0) {
    uint32_t fc;
    if (!parse_color_token(ss, p, &fc, 0))
      return 0;
    snprintf(out, outsz, "#%08x", fc);
    return 1;
  }
  if (*p == '#') {
    snprintf(out, outsz, "%s", p);
    return 1;
  }
  if (*p == '@') {
    p++;
    char name[64];
    size_t n = 0;
    while (p[n] && !isspace((unsigned char)p[n]) && p[n] != ';' &&
           p[n] != ')' && n + 1 < sizeof(name))
      {
        name[n] = p[n];
        n++;
      }
    name[n] = '\0';
    const char *v = find_var(ss, name);
    if (!v)
      return 0;
    // A variable may hold a keyword (transparent) or mix()/shade() too.
    while (*v && isspace((unsigned char)*v))
      v++;
    uint32_t vc;
    if (*v != '#' && parse_color_token(ss, v, &vc, 1)) {
      snprintf(out, outsz, "#%08x", vc);
      return 1;
    }
    snprintf(out, outsz, "%s", v);
    return 1;
  }
  // Find first #hex or @var inside parentheses
  while (*p) {
    if (*p == '#') {
      const char *q = p;
      while (*q && !isspace((unsigned char)*q) && *q != ')' && *q != ',')
        q++;
      size_t n = (size_t)(q - p);
      if (n < outsz) {
        memcpy(out, p, n);
        out[n] = '\0';
        return 1;
      }
      return 0;
    }
    if (*p == '@') {
      p++;
      char name[64];
      size_t n = 0;
      while (p[n] && !isspace((unsigned char)p[n]) && p[n] != ')' &&
             p[n] != ',' && n + 1 < sizeof(name))
        {
          name[n] = p[n];
          n++;
        }
      name[n] = '\0';
      const char *v = find_var(ss, name);
      if (v) {
        snprintf(out, outsz, "%s", v);
        return 1;
      }
      return 0;
    }
    p++;
  }
  return 0;
}

// Mix two ARGB colors with ratio t (0..1), interpolating each channel.
static uint32_t mix_colors(uint32_t a, uint32_t b, double t) {
  if (t < 0.0)
    t = 0.0;
  if (t > 1.0)
    t = 1.0;
  uint32_t out = 0;
  for (int sh = 0; sh < 32; sh += 8) {
    double ca = (a >> sh) & 0xFF;
    double cb = (b >> sh) & 0xFF;
    out |= (uint32_t)(ca + (cb - ca) * t + 0.5) << sh;
  }
  return out;
}

// Resolve a single color token: #hex, @var, or mix(color, color, t).
// GTK-style shade(): scale lightness and saturation (HLS) by `f`, keep alpha.
static uint32_t shade_color(uint32_t col, double f) {
  double r = ((col >> 24) & 0xff) / 255.0, g = ((col >> 16) & 0xff) / 255.0,
         b = ((col >> 8) & 0xff) / 255.0;
  double mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
  double mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
  double l = (mx + mn) / 2, s = 0, h = 0;
  if (mx != mn) {
    double d = mx - mn;
    s = l <= 0.5 ? d / (mx + mn) : d / (2 - mx - mn);
    if (mx == r)
      h = (g - b) / d + (g < b ? 6 : 0);
    else if (mx == g)
      h = (b - r) / d + 2;
    else
      h = (r - g) / d + 4;
  }
  l *= f;
  s *= f;
  l = l < 0 ? 0 : l > 1 ? 1 : l;
  s = s < 0 ? 0 : s > 1 ? 1 : s;
  double m2 = l <= 0.5 ? l * (1 + s) : l + s - l * s, m1 = 2 * l - m2;
  double out[3];
  for (int i = 0; i < 3; i++) {
    double t = h + (1 - i) * 2; // r: h+2, g: h, b: h-2 (in sextants)
    t = fmod(t + 12, 6);
    double v;
    if (s == 0)
      v = l;
    else if (t < 1)
      v = m1 + (m2 - m1) * t;
    else if (t < 3)
      v = m2;
    else if (t < 4)
      v = m1 + (m2 - m1) * (4 - t);
    else
      v = m1;
    out[i] = v;
  }
  uint32_t o = col & 0xff;
  for (int i = 0; i < 3; i++) {
    int q = (int)(out[i] * 255.0 + 0.5);
    q = q < 0 ? 0 : q > 255 ? 255 : q;
    o |= (uint32_t)q << (24 - 8 * i);
  }
  return o;
}

static int parse_color_token(const StyleSheet *ss, const char *tok,
                             uint32_t *out, int depth) {
  if (depth > 8)
    return 0;
  while (*tok && isspace((unsigned char)*tok))
    tok++;
  if (strncmp(tok, "alpha(", 6) == 0) {
    // alpha(<color>, <factor>): multiply the color's opacity
    const char *start = tok + 6, *p = start;
    for (int d = 0; *p && (d || *p != ',') ; p++)
      d += *p == '(' ? 1 : *p == ')' ? -1 : 0;
    char cbuf[96];
    size_t n = (size_t)(p - start);
    uint32_t base;
    if (*p != ',' || n >= sizeof(cbuf))
      return 0;
    memcpy(cbuf, start, n);
    cbuf[n] = '\0';
    if (!parse_color_token(ss, cbuf, &base, depth + 1))
      return 0;
    double a = (base & 0xff) * atof(p + 1);
    a = a > 255 ? 255 : a > 0 ? a : 0;
    *out = (base & ~0xffu) | (uint32_t)(a + 0.5);
    return 1;
  }
  if (strncmp(tok, "shade(", 6) == 0) {
    // shade(<color>, <factor>): factor > 1 lightens, < 1 darkens
    const char *p = tok + 6, *comma = NULL;
    int d = 0;
    for (; *p; p++) {
      if (*p == '(')
        d++;
      else if (*p == ')') {
        if (d == 0)
          break;
        d--;
      } else if (*p == ',' && d == 0 && !comma)
        comma = p;
    }
    if (!comma)
      return 0;
    char cbuf[96];
    size_t n = (size_t)(comma - (tok + 6));
    if (n >= sizeof(cbuf))
      return 0;
    memcpy(cbuf, tok + 6, n);
    cbuf[n] = '\0';
    uint32_t base;
    if (!parse_color_token(ss, cbuf, &base, depth + 1))
      return 0;
    *out = shade_color(base, atof(comma + 1));
    return 1;
  }
  if (strncmp(tok, "mix(", 4) == 0) {
    const char *p = tok + 4;
    // Split the arguments on top-level commas (track paren depth).
    const char *args[3] = {NULL, NULL, NULL};
    int ai = 0;
    int depth2 = 0;
    const char *start = p;
    for (; *p && ai < 3; p++) {
      if (*p == '(')
        depth2++;
      else if (*p == ')') {
        if (depth2 == 0)
          break;
        depth2--;
      } else if (*p == ',' && depth2 == 0) {
        if (ai < 3)
          args[ai++] = start;
        start = p + 1;
      }
    }
    if (ai == 2) {
      args[2] = start;
      char tbuf[32] = {0};
      uint32_t c1, c2;
      const char *q = args[2];
      size_t n = 0;
      while (*q && *q != ')' && n + 1 < sizeof(tbuf))
        tbuf[n++] = *q++;
      if (parse_color_token(ss, args[0], &c1, depth + 1) &&
          parse_color_token(ss, args[1], &c2, depth + 1)) {
        *out = mix_colors(c1, c2, atof(tbuf));
        return 1;
      }
    }
    return 0;
  }
  if (*tok == '@') {
    char name[64];
    size_t n = 0;
    tok++;
    while (tok[n] && !isspace((unsigned char)tok[n]) && tok[n] != ',' &&
           tok[n] != ')' && n + 1 < sizeof(name))
      {
        name[n] = tok[n];
        n++;
      }
    name[n] = '\0';
    const char *v = find_var(ss, name);
    return v ? parse_color_token(ss, v, out, depth + 1) : 0;
  }
  if (*tok == '#') {
    // Truncate at delimiters so a trailing ')' from a gradient is ignored.
    char buf[16];
    size_t n = 0;
    while (tok[n] && n + 1 < sizeof(buf) &&
           !isspace((unsigned char)tok[n]) && tok[n] != ')' && tok[n] != ',')
      {
        buf[n] = tok[n];
        n++;
      }
    buf[n] = '\0';
    return parse_hex_color(buf, out);
  }
  if (css_keyword(tok, "transparent") || css_keyword(tok, "none")) {
    *out = 0;
    return 1;
  }
  return 0;
}

// Position ("30%") of the color stop starting at `s`, or `def` if it has none.
static double stop_position(const char *s, double def) {
  int depth = 0;
  for (const char *p = s; *p && (depth || *p != ','); p++) {
    if (*p == '(')
      depth++;
    else if (*p == ')')
      depth--;
    else if (*p == '%' && !depth) {
      const char *q = p;
      while (q > s && (isdigit((unsigned char)q[-1]) || q[-1] == '.'))
        q--;
      double v = atof(q) / 100.0;
      return v > 1 ? 1 : v;
    }
  }
  return def;
}

// Parse "linear-gradient(to top, c1, c2)" (or to bottom/left/right; plain
// two-color gradients; stops may use @vars and mix()). Fills start/end ARGB
// and direction. Returns 1 on success.
static int parse_linear_gradient(const StyleSheet *ss, const char *val,
                                 uint32_t *c1, uint32_t *c2, int *dir,
                                 float *in1, float *in2) {
  const char *p = val;
  while (*p && isspace((unsigned char)*p))
    p++;
  if (strncasecmp(p, "linear-gradient", 15) != 0)
    return 0;
  p += 15;
  while (*p && isspace((unsigned char)*p))
    p++;
  if (*p != '(')
    return 0;
  p++;

  // Everything until the matching ')' is the argument list.
  int depth = 1;
  const char *start = p;
  while (*p && depth > 0) {
    if (*p == '(')
      depth++;
    else if (*p == ')')
      depth--;
    if (depth > 0)
      p++;
  }
  size_t len = (size_t)(p - start);
  if (len == 0)
    return 0;
  char argbuf[512];
  if (len >= sizeof(argbuf))
    len = sizeof(argbuf) - 1;
  memcpy(argbuf, start, len);
  argbuf[len] = '\0';

  *dir = 0; // default: to bottom
  char *q = argbuf;
  while (*q && isspace((unsigned char)*q))
    q++;
  if (strncmp(q, "to ", 3) == 0) {
    q += 3;
    while (*q && isspace((unsigned char)*q))
      q++;
    if (strncmp(q, "top", 3) == 0) {
      *dir = 1;
      q += 3;
    } else if (strncmp(q, "bottom", 6) == 0) {
      *dir = 0;
      q += 6;
    } else if (strncmp(q, "left", 4) == 0) {
      *dir = 2;
      q += 4;
    } else if (strncmp(q, "right", 5) == 0) {
      *dir = 3;
      q += 5;
    }
    while (*q && *q != ',')
      q++;
    if (*q == ',')
      q++;
  }

  // Split the two color stops on top-level commas.
  const char *stops[2] = {q, NULL};
  int si = 1;
  int d2 = 0;
  char *s = q;
  for (; *s && si < 2; s++) {
    if (*s == '(')
      d2++;
    else if (*s == ')') {
      if (d2 > 0)
        d2--;
    } else if (*s == ',' && d2 == 0) {
      stops[si++] = s + 1;
      *s = '\0';
    }
  }
  if (si < 2)
    return 0;
  double p1 = stop_position(stops[0], 0), p2 = stop_position(stops[1], 1);
  *in1 = (float)p1;
  *in2 = (float)(1 - (p2 < p1 ? p1 : p2)); // CSS: stops never go backwards
  return parse_color_token(ss, stops[0], c1, 0) &&
         parse_color_token(ss, stops[1], c2, 0);
}

// Parse 1-2 ints: one value -> all sides; two -> vertical, horizontal
static void parse_int_pair(const char *s, int *a, int *b) {
  *a = parse_int(s);
  *b = *a; // also set when the string has no digits
  const char *p = s;
  while (*p && !isdigit((unsigned char)*p))
    p++;
  if (!*p)
    return;
  while (*p && (isdigit((unsigned char)*p) || *p == '-' || *p == '+'))
    p++;
  while (*p && !isdigit((unsigned char)*p))
    p++;
  if (*p)
    *b = parse_int(p);
  else
    *b = *a;
}

// ---------- transition / animation ----------
// Split in place on top-level separators (commas, or whitespace if sep == 0).
static int split_top(char *s, char sep, char **out, int max) {
  int n = 0, depth = 0;
  char *start = s;
  for (;; s++) {
    if (*s == '(')
      depth++;
    else if (*s == ')')
      depth--;
    bool cut = !*s || (depth == 0 && (sep ? *s == sep
                                          : isspace((unsigned char)*s) != 0));
    if (!cut)
      continue;
    bool end = !*s;
    *s = '\0';
    while (isspace((unsigned char)*start))
      start++;
    if (*start && n < max)
      out[n++] = start;
    if (end)
      return n;
    start = s + 1;
  }
}

static bool parse_time(const char *s, int *ms) {
  char *end;
  double v = strtod(s, &end);
  if (end == s || !(v >= -3600000 && v <= 3600000))
    return false;
  if (strcasecmp(end, "s") == 0)
    v *= 1000;
  else if (strcasecmp(end, "ms") != 0 && !(v == 0 && !*end))
    return false;
  if (!(v >= -3600000 && v <= 3600000))
    return false;
  *ms = (int)v;
  return true;
}

static bool parse_easing(const char *s, Easing *e) {
  static const struct {
    const char *name;
    double x1, y1, x2, y2;
  } named[] = {{"linear", 0, 0, 1, 1},        {"ease", .25, .1, .25, 1},
               {"ease-in", .42, 0, 1, 1},     {"ease-out", 0, 0, .58, 1},
               {"ease-in-out", .42, 0, .58, 1}};
  for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++)
    if (strcmp(s, named[i].name) == 0) {
      *e = (Easing){named[i].x1, named[i].y1, named[i].x2, named[i].y2, 0, false};
      return true;
    }
  double a, b, c, d;
  if (sscanf(s, "cubic-bezier( %lf , %lf , %lf , %lf )", &a, &b, &c, &d) == 4) {
    *e = (Easing){a, b, c, d, 0, false};
    return true;
  }
  int n;
  if (sscanf(s, "steps( %d", &n) == 1 && n > 0) {
    *e = (Easing){0, 0, 1, 1, n, strstr(s, "start") != NULL};
    return true;
  }
  return false;
}

static unsigned transition_props(const char *s) {
  // Order matches the property indices in anim.c
  static const char *names[] = {"color",        "background",  "border-radius",
                                "padding-left", "padding-right", "margin-left",
                                "margin-right", "min-width"};
  if (strcmp(s, "all") == 0)
    return 0xff;
  if (strcmp(s, "background-color") == 0)
    return 1u << 1;
  if (strcmp(s, "padding") == 0)
    return (1u << 3) | (1u << 4);
  if (strcmp(s, "margin") == 0)
    return (1u << 5) | (1u << 6);
  for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    if (strcmp(s, names[i]) == 0)
      return 1u << i;
  return 0;
}

static void anim_defaults(AnimationSpec *a) {
  memset(a, 0, sizeof(*a));
  a->iterations = 1;
  a->easing = (Easing){.25, .1, .25, 1, 0, false};
}

// Merge `src` into `dst` per property: every property `src` names replaces
// that property's entry, the others keep theirs. An empty src (`none`) clears.
static void transition_merge(TransitionList *dst, const TransitionList *src) {
  if (!src->count) {
    dst->count = 0;
    return;
  }
  unsigned mask = 0;
  for (int i = 0; i < src->count; i++)
    mask |= src->items[i].props;
  int n = 0;
  for (int i = 0; i < dst->count; i++) {
    dst->items[i].props &= ~mask;
    if (dst->items[i].props)
      dst->items[n++] = dst->items[i];
  }
  dst->count = n;
  for (int i = 0; i < src->count && dst->count < MANGOBAR_MAX_TRANSITIONS; i++)
    dst->items[dst->count++] = src->items[i];
}

static void parse_transition(const char *val, TransitionList *list) {
  char buf[512];
  snprintf(buf, sizeof(buf), "%s", val);
  char *items[MANGOBAR_MAX_TRANSITIONS];
  int n = split_top(buf, ',', items, MANGOBAR_MAX_TRANSITIONS);
  memset(list, 0, sizeof(*list));
  for (int i = 0; i < n; i++) {
    char *tok[8];
    int nt = split_top(items[i], 0, tok, 8);
    TransitionItem it = {.props = 0xff, .easing = {.25, .1, .25, 1, 0, false}};
    int times = 0, ms;
    for (int j = 0; j < nt; j++) {
      if (parse_time(tok[j], &ms)) {
        if (times++ == 0)
          it.duration_ms = ms > 0 ? ms : 0;
        else
          it.delay_ms = ms;
      } else if (!parse_easing(tok[j], &it.easing)) {
        it.props = transition_props(tok[j]); // "none"/unknown -> 0
      }
    }
    if (it.props)
      list->items[list->count++] = it;
  }
}

// width / max-width value: a literal 0 is kept as -1 (content 0 wide, wins
// over everything); `auto` / `none` / negative mean unset (0).
static int zero_width_value(const char *val, int n) {
  while (isspace((unsigned char)*val))
    val++;
  if (isalpha((unsigned char)*val) || n < 0)
    return 0;
  return n == 0 ? -1 : n;
}

// Only the first animation of a comma-separated list is used.
static void parse_animation(const char *val, AnimationSpec *a) {
  char buf[512];
  snprintf(buf, sizeof(buf), "%s", val);
  char *first[1], *tok[10];
  memset(a, 0, sizeof(*a));
  a->iterations = 1;
  a->easing = (Easing){.25, .1, .25, 1, 0, false};
  if (split_top(buf, ',', first, 1) != 1)
    return;
  int nt = split_top(first[0], 0, tok, 10);
  static const char *dirs[] = {"normal", "reverse", "alternate",
                               "alternate-reverse"};
  int times = 0, ms;
  for (int j = 0; j < nt; j++) {
    char *end;
    double num = strtod(tok[j], &end);
    int dir = -1;
    for (int k = 0; k < 4; k++)
      if (strcmp(tok[j], dirs[k]) == 0)
        dir = k;
    if (parse_time(tok[j], &ms) && !(ms == 0 && !strchr(tok[j], 's'))) {
      if (times++ == 0)
        a->duration_ms = ms > 0 ? ms : 0;
      else
        a->delay_ms = ms;
    } else if (strcmp(tok[j], "infinite") == 0) {
      a->iterations = -1;
    } else if (end != tok[j] && !*end && num >= 0 && num <= 1000000) {
      a->iterations = (int)num;
    } else if (dir >= 0) {
      a->direction = dir;
    } else if (!parse_easing(tok[j], &a->easing) && strcmp(tok[j], "none")) {
      snprintf(a->name, sizeof(a->name), "%s", tok[j]);
    }
  }
}

// ---- borders ----
// Split a CSS value on whitespace outside parentheses (for "mix(a, b, 0.3)").
static int split_css_tokens(const char *s, char tok[][96], int max) {
  int n = 0, depth = 0;
  size_t len = 0;
  for (const char *p = s;; p++) {
    bool end = *p == '\0' || *p == ';' || *p == '!';
    if (end || (isspace((unsigned char)*p) && depth == 0)) {
      if (len && n < max) {
        tok[n][len] = '\0';
        n++;
      }
      len = 0;
      if (end)
        break;
      continue;
    }
    if (*p == '(')
      depth++;
    else if (*p == ')' && depth > 0)
      depth--;
    if (len + 1 < 96 && n < max)
      tok[n][len++] = *p;
  }
  return n;
}

static void border_put_w(Style *st, unsigned mask, int w) {
  for (int i = 0; i < 4; i++)
    if (mask & (1u << i)) {
      st->border_w[i] = w < 0 ? 0 : w;
      st->border_w_set |= (unsigned char)(1u << i);
      st->vmatch[MV_BW + i] = 0; // a number replaces an earlier match()
    }
}

static void border_put_c(Style *st, unsigned mask, uint32_t c) {
  for (int i = 0; i < 4; i++)
    if (mask & (1u << i)) {
      st->border_c[i] = c;
      st->border_c_set |= (unsigned char)(1u << i);
      st->vmatch[MV_BC + i] = 0;
    }
  if (mask == 0xf) {
    st->border_color = c; // legacy: menu and tooltip read this
    st->border_color_set = true;
  }
}

// Width token: "2px", "2", thin/medium/thick. Returns false if not a width.
static bool border_width_token(const char *t, int *w) {
  if (!strcasecmp(t, "thin"))
    *w = 1;
  else if (!strcasecmp(t, "medium"))
    *w = 3;
  else if (!strcasecmp(t, "thick"))
    *w = 5;
  else if (isdigit((unsigned char)t[0]) || t[0] == '.')
    *w = parse_int(t);
  else
    return false;
  return true;
}

static bool border_style_token(const char *t) {
  static const char *k[] = {"none",   "hidden", "solid",  "dashed", "dotted",
                            "double", "groove", "ridge",  "inset",  "outset"};
  for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
    if (!strcasecmp(t, k[i]))
      return true;
  return false;
}

// "border: <width> <style> <color>" for the sides in `mask`. Omitted width
// defaults to 1px, "none"/"hidden" gives 0.
static void border_shorthand(const StyleSheet *ss, Style *st, unsigned mask,
                             const char *val) {
  char tok[4][96];
  int n = split_css_tokens(val, tok, 4);
  int w = 1;
  bool none = false;
  for (int i = 0; i < n; i++) {
    int tw;
    char cb[64];
    uint32_t col;
    if (border_width_token(tok[i], &tw))
      w = tw;
    else if (border_style_token(tok[i]))
      none = !strcasecmp(tok[i], "none") || !strcasecmp(tok[i], "hidden");
    else if (resolve_color_value(ss, tok[i], cb, sizeof(cb)) &&
             parse_hex_color(cb, &col))
      border_put_c(st, mask, col);
  }
  border_put_w(st, mask, none ? 0 : w);
}

// Side mask for "border-<side>"-style names; 0 if `s` is not a side.
static unsigned border_side_mask(const char *s, size_t len) {
  if (len == 3 && !strncmp(s, "top", 3))
    return 1;
  if (len == 5 && !strncmp(s, "right", 5))
    return 2;
  if (len == 6 && !strncmp(s, "bottom", 6))
    return 4;
  if (len == 4 && !strncmp(s, "left", 4))
    return 8;
  return 0;
}

// Handles border, border-width/-style/-color and the per-side forms
// (border-top, border-top-width, ...). Returns true when `prop` was a border
// property.
static bool apply_border_decl(const StyleSheet *ss, Style *st,
                              const char *prop, const char *val) {
  if (strncmp(prop, "border", 6) != 0)
    return false;
  const char *r = prop + 6;
  if (!*r) {
    border_shorthand(ss, st, 0xf, val);
    return true;
  }
  if (*r != '-')
    return false;
  r++;
  unsigned mask = 0xf;
  const char *dash = strchr(r, '-');
  size_t sl = dash ? (size_t)(dash - r) : strlen(r);
  unsigned sm = border_side_mask(r, sl);
  const char *kind;
  if (sm) {
    mask = sm;
    kind = dash ? dash + 1 : "";
  } else {
    kind = r;
  }
  if (!*kind) { // border-top
    border_shorthand(ss, st, mask, val);
    return true;
  }
  if (strcmp(kind, "width") == 0) {
    char tok[4][96];
    int n = split_css_tokens(val, tok, 4), w[4] = {0};
    if (n == 0)
      return true;
    for (int i = 0; i < n; i++)
      if (!border_width_token(tok[i], &w[i]))
        return true;
    if (sm) { // single side: first value only
      border_put_w(st, mask, w[0]);
      return true;
    }
    // CSS order: 1 = all, 2 = vertical/horizontal, 3 = top/horizontal/bottom
    int t = w[0], rt = n > 1 ? w[1] : w[0];
    int b = n > 2 ? w[2] : w[0], l = n > 3 ? w[3] : rt;
    border_put_w(st, 1, t);
    border_put_w(st, 2, rt);
    border_put_w(st, 4, b);
    border_put_w(st, 8, l);
    return true;
  }
  if (strcmp(kind, "style") == 0) {
    char tok[1][96];
    if (split_css_tokens(val, tok, 1) &&
        (!strcasecmp(tok[0], "none") || !strcasecmp(tok[0], "hidden")))
      border_put_w(st, mask, 0);
    return true;
  }
  if (strcmp(kind, "color") == 0) {
    char cb[64];
    uint32_t col;
    if (resolve_color_value(ss, val, cb, sizeof(cb)) &&
        parse_hex_color(cb, &col))
      border_put_c(st, mask, col);
    return true;
  }
  return false; // border-radius etc.
}

void style_warn_once(const char *fmt, ...) {
  static char seen[48][160];
  static int n;
  char msg[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  for (int i = 0; i < n; i++)
    if (strcmp(seen[i], msg) == 0)
      return;
  if (n < (int)(sizeof(seen) / sizeof(seen[0])))
    snprintf(seen[n++], sizeof(seen[0]), "%s", msg);
  fprintf(stderr, "mangobar: %s\n", msg);
}

const char *style_match_id(const StyleSheet *ss, int m) {
  return m >= 1 && m <= ss->match_count ? ss->match_ids[m - 1] : NULL;
}

// "match( #module )" -> "module"; false when `val` is not a match() call.
// *ok is false for a malformed one (no / odd target).
static bool parse_match_value(const char *val, char *id, size_t idsz,
                              bool *ok) {
  while (isspace((unsigned char)*val))
    val++;
  if (strncmp(val, "match", 5) != 0)
    return false;
  const char *p = val + 5;
  while (isspace((unsigned char)*p))
    p++;
  if (*p != '(')
    return false;
  p++;
  while (isspace((unsigned char)*p))
    p++;
  const char *e = strrchr(p, ')');
  *ok = false;
  if (!e || *p != '#')
    return true;
  for (const char *q = e + 1; *q; q++)
    if (!isspace((unsigned char)*q))
      return true; // junk after the closing parenthesis
  p++;
  while (e > p && isspace((unsigned char)e[-1]))
    e--;
  size_t n = (size_t)(e - p);
  if (n == 0 || n >= idsz)
    return true;
  for (size_t i = 0; i < n; i++)
    if (isspace((unsigned char)p[i]) || p[i] == '(' || p[i] == ')' ||
        p[i] == ',')
      return true;
  memcpy(id, p, n);
  id[n] = '\0';
  *ok = true;
  return true;
}

bool style_sets_numeric(const Style *s, int k) {
  switch (k) {
  case MV_BG:
    return s->background_set || s->image_set;
  case MV_BGCOLOR:
    return s->background_set;
  case MV_COLOR:
    return s->color_set;
  case MV_ALIGN:
    return s->text_align_set;
  case MV_RADIUS:
    return s->radius_set;
  case MV_MLEFT:
    return s->margin_left_set;
  case MV_MRIGHT:
    return s->margin_right_set;
  case MV_MAXW:
    return s->max_width_set;
  case MV_TRANS:
    return s->transition_set;
  case MV_ANIM:
    return s->animation_set;
  default:
    return k >= MV_BC ? (s->border_c_set >> (k - MV_BC)) & 1
                      : (s->border_w_set >> (k - MV_BW)) & 1;
  }
}

static bool style_has_vmatch(const Style *s) {
  for (int k = 0; k < MV_COUNT; k++)
    if (s->vmatch[k])
      return true;
  return false;
}

// MV_* kinds of a border property (border, border-width, border-top-color,
// ...) into out[]; returns the count, 0 when `prop` is not one (or border-style).
static int border_match_kinds(const char *prop, int out[8]) {
  if (strncmp(prop, "border", 6) != 0 || (prop[6] && prop[6] != '-'))
    return 0;
  const char *r = prop[6] ? prop + 7 : "";
  unsigned mask = 0xf;
  const char *dash = strchr(r, '-');
  size_t sl = dash ? (size_t)(dash - r) : strlen(r);
  unsigned sm = border_side_mask(r, sl);
  const char *kind = r;
  if (sm) {
    mask = sm;
    kind = dash ? dash + 1 : "";
  }
  bool w = !*kind || strcmp(kind, "width") == 0;
  bool c = !*kind || strcmp(kind, "color") == 0;
  if (!w && !c)
    return 0;
  int n = 0;
  for (int i = 0; i < 4; i++)
    if (mask & (1u << i)) {
      if (w)
        out[n++] = MV_BW + i;
      if (c)
        out[n++] = MV_BC + i;
    }
  return n;
}

static int match_intern(StyleSheet *ss, const char *id) {
  for (int i = 0; i < ss->match_count; i++)
    if (strcmp(ss->match_ids[i], id) == 0)
      return i + 1;
  if (ss->match_count >= MANGOBAR_MAX_MATCH_IDS) {
    style_warn_once("match(#%s): too many different match() targets, ignored",
                    id);
    return 0;
  }
  snprintf(ss->match_ids[ss->match_count], sizeof(ss->match_ids[0]), "%s", id);
  return ++ss->match_count;
}

// Handle `prop: match(#id)`. Returns true when the value was a match() call.
static bool apply_match_decl(StyleSheet *ss, Style *st, const char *prop,
                             const char *val) {
  char id[48];
  bool ok;
  if (!parse_match_value(val, id, sizeof(id), &ok))
    return false;
  if (ok && (strcmp(id, "bar") == 0 || strcmp(id, "tooltip") == 0)) {
    style_warn_once("match(#%s) is not supported: #bar and #tooltip cannot be "
                    "match() targets (ignored)",
                    id);
    return true;
  }
  unsigned char *a = NULL, *b = NULL;
  int vk[8], vn = 0;
  if (strcmp(prop, "color") == 0)
    vk[vn++] = MV_COLOR;
  else if (strcmp(prop, "background") == 0)
    vk[vn++] = MV_BG;
  else if (strcmp(prop, "background-color") == 0)
    vk[vn++] = MV_BGCOLOR;
  else if (strcmp(prop, "text-align") == 0)
    vk[vn++] = MV_ALIGN;
  else if (strcmp(prop, "border-radius") == 0)
    vk[vn++] = MV_RADIUS;
  else if (strcmp(prop, "margin") == 0) {
    vk[vn++] = MV_MLEFT;
    vk[vn++] = MV_MRIGHT;
  } else if (strcmp(prop, "margin-left") == 0)
    vk[vn++] = MV_MLEFT;
  else if (strcmp(prop, "margin-right") == 0)
    vk[vn++] = MV_MRIGHT;
  else if (strcmp(prop, "max-width") == 0)
    vk[vn++] = MV_MAXW;
  else if (strcmp(prop, "transition") == 0)
    vk[vn++] = MV_TRANS;
  else if (strcmp(prop, "animation") == 0)
    vk[vn++] = MV_ANIM;
  else
    vn = border_match_kinds(prop, vk);
  if (vn) {
    if (!ok) {
      style_warn_once("invalid match() value '%s' for '%s' (ignored)", val,
                      prop);
      return true;
    }
    int m = match_intern(ss, id);
    if (m)
      for (int i = 0; i < vn; i++)
        st->vmatch[vk[i]] = (unsigned char)m;
    return true;
  }
  if (strcmp(prop, "width") == 0)
    a = &st->width_match;
  else if (strcmp(prop, "min-width") == 0)
    a = &st->min_width_match;
  else if (strcmp(prop, "padding") == 0) {
    a = &st->padding_left_match;
    b = &st->padding_right_match;
  } else if (strcmp(prop, "padding-left") == 0)
    a = &st->padding_left_match;
  else if (strcmp(prop, "padding-right") == 0)
    a = &st->padding_right_match;
  else if (strcmp(prop, "font-weight") == 0)
    a = &st->font_weight_match;
  if (!a) {
    style_warn_once("match() is not supported for '%s' (ignored)", prop);
    return true;
  }
  if (!ok) {
    style_warn_once("invalid match() value '%s' for '%s' (ignored)", val, prop);
    return true;
  }
  int m = match_intern(ss, id);
  if (m) {
    *a = (unsigned char)m;
    if (b)
      *b = (unsigned char)m;
  }
  return true;
}

// font-weight is per module. Only rules that target the whole bar (`*`,
// `#bar`) also set the global weight (the default for every module); the
// parser sets this before each declaration block.
static bool s_font_weight_global = true;

static void apply_decl(StyleSheet *ss, Style *st, const char *prop,
                       const char *val) {
  uint32_t c;
  char color_buf[64];
  if (apply_match_decl(ss, st, prop, val))
    return;
  // A plain value written after a match() replaces it (borders: border_put_*)
  if (strcmp(prop, "color") == 0)
    st->vmatch[MV_COLOR] = 0;
  else if (strcmp(prop, "background") == 0 ||
           strcmp(prop, "background-color") == 0)
    st->vmatch[MV_BG] = st->vmatch[MV_BGCOLOR] = 0;
  else if (strcmp(prop, "text-align") == 0)
    st->vmatch[MV_ALIGN] = 0;
  else if (strcmp(prop, "border-radius") == 0)
    st->vmatch[MV_RADIUS] = 0;
  else if (strcmp(prop, "margin") == 0)
    st->vmatch[MV_MLEFT] = st->vmatch[MV_MRIGHT] = 0;
  else if (strcmp(prop, "margin-left") == 0)
    st->vmatch[MV_MLEFT] = 0;
  else if (strcmp(prop, "margin-right") == 0)
    st->vmatch[MV_MRIGHT] = 0;
  else if (strcmp(prop, "max-width") == 0)
    st->vmatch[MV_MAXW] = 0;
  else if (strncmp(prop, "transition", 10) == 0)
    st->vmatch[MV_TRANS] = 0;
  else if (strncmp(prop, "animation", 9) == 0)
    st->vmatch[MV_ANIM] = 0;
  if (apply_border_decl(ss, st, prop, val))
    return;
  if (strcmp(prop, "transition") == 0) {
    TransitionList tl;
    parse_transition(val, &tl);
    transition_merge(&st->transition, &tl);
    st->transition_set = true;
  } else if (strcmp(prop, "animation") == 0) {
    parse_animation(val, &st->animation);
    st->animation_set = true;
    st->anim_mask = AN_ALL;
  } else if (strcmp(prop, "color") == 0 &&
      resolve_color_value(ss, val, color_buf, sizeof(color_buf)) &&
      parse_hex_color(color_buf, &c)) {
    st->color = c;
    st->color_set = true;
  } else if (strncmp(prop, "animation-", 10) == 0) {
    AnimationSpec *an = &st->animation;
    if (!st->animation_set) {
      anim_defaults(an);
      st->animation_set = true;
    }
    const char *k = prop + 10;
    int ms;
    st->anim_mask |= strcmp(k, "name") == 0              ? AN_NAME
                     : strcmp(k, "duration") == 0        ? AN_DUR
                     : strcmp(k, "delay") == 0           ? AN_DELAY
                     : strcmp(k, "timing-function") == 0 ? AN_EASE
                     : strcmp(k, "iteration-count") == 0 ? AN_ITER
                     : strcmp(k, "direction") == 0       ? AN_DIR
                                                         : 0;
    if (strcmp(k, "name") == 0)
      snprintf(an->name, sizeof(an->name), "%s",
               strcmp(val, "none") ? val : "");
    else if (strcmp(k, "duration") == 0 && parse_time(val, &ms))
      an->duration_ms = ms > 0 ? ms : 0;
    else if (strcmp(k, "delay") == 0 && parse_time(val, &ms))
      an->delay_ms = ms;
    else if (strcmp(k, "timing-function") == 0)
      parse_easing(val, &an->easing);
    else if (strcmp(k, "iteration-count") == 0)
      an->iterations = strcmp(val, "infinite") ? atoi(val) : -1;
    else if (strcmp(k, "direction") == 0)
      an->direction = strcmp(val, "reverse") == 0             ? 1
                      : strcmp(val, "alternate") == 0         ? 2
                      : strcmp(val, "alternate-reverse") == 0 ? 3
                                                              : 0;
  } else if (strcmp(prop, "background") == 0 ||
             strcmp(prop, "background-color") == 0 ||
             strcmp(prop, "background-image") == 0) {
    // A gradient is a layer over the background color. A plain `background`
    // resets both; background-color / background-image set only their own.
    bool shorthand = strcmp(prop, "background") == 0;
    bool image_only = strcmp(prop, "background-image") == 0;
    uint32_t c1, c2;
    int dir;
    float in1, in2;
    if (strcmp(prop, "background-color") != 0 &&
        parse_linear_gradient(ss, val, &c1, &c2, &dir, &in1, &in2)) {
      st->grad_in1 = in1;
      st->grad_in2 = in2;
      st->gradient_start = c1;
      st->gradient_end = c2;
      st->gradient_dir = dir;
      st->bg_gradient = true;
      st->image_set = true;
    } else if (resolve_color_value(ss, val, color_buf, sizeof(color_buf)) &&
               parse_hex_color(color_buf, &c)) {
      if (!image_only) {
        st->background = c;
        st->background_set = true;
      }
      if (shorthand || (image_only && !(c & 0xff))) { // "none"
        st->bg_gradient = false;
        st->image_set = true;
      }
    }
  } else if (strcmp(prop, "border-radius") == 0) {
    st->radius = parse_int(val);
    st->radius_set = true;
  } else if (strcmp(prop, "text-align") == 0) {
    const char *v = val;
    while (*v && isspace((unsigned char)*v))
      v++;
    if (!strncasecmp(v, "left", 4) || !strncasecmp(v, "start", 5))
      st->text_align = 1;
    else if (!strncasecmp(v, "center", 6))
      st->text_align = 2;
    else if (!strncasecmp(v, "right", 5) || !strncasecmp(v, "end", 3))
      st->text_align = 3;
    else
      st->text_align = 0;
    st->text_align_set = st->text_align != 0;
  } else if (strcmp(prop, "width") == 0) {
    // Fixed content width (padding, border and margins come on top). `auto`
    // clears it; an explicit 0 is stored as -1 and makes the content 0 wide.
    // It wins over min-width / max-width wherever it is set.
    int w = parse_int(val);
    st->width = zero_width_value(val, w);
    st->width_set = true;
    st->width_match = 0;
  } else if (strcmp(prop, "max-width") == 0) {
    st->max_width = zero_width_value(val, parse_int(val));
    st->max_width_set = true;
  } else if (strcmp(prop, "min-width") == 0) {
    st->min_width = parse_int(val);
    st->min_width_set = true;
    st->min_width_match = 0;
  } else if (strcmp(prop, "padding") == 0) {
    int a, b;
    parse_int_pair(val, &a, &b);
    st->padding_left = st->padding_right = b;
    st->padding_left_set = st->padding_right_set = true;
    st->padding_left_match = st->padding_right_match = 0;
  } else if (strcmp(prop, "padding-left") == 0) {
    st->padding_left = parse_int(val);
    st->padding_left_set = true;
    st->padding_left_match = 0;
  } else if (strcmp(prop, "padding-right") == 0) {
    st->padding_right = parse_int(val);
    st->padding_right_set = true;
    st->padding_right_match = 0;
  } else if (strcmp(prop, "margin") == 0) {
    int a, b;
    parse_int_pair(val, &a, &b);
    st->margin_top = a;
    st->margin_top_set = true;
    st->margin_left = st->margin_right = b;
    st->margin_left_set = st->margin_right_set = true;
  } else if (strcmp(prop, "margin-top") == 0) {
    st->margin_top = parse_int(val);
    st->margin_top_set = true;
  } else if (strcmp(prop, "margin-left") == 0) {
    st->margin_left = parse_int(val);
    st->margin_left_set = true;
  } else if (strcmp(prop, "margin-right") == 0) {
    st->margin_right = parse_int(val);
    st->margin_right_set = true;
  } else if (strcmp(prop, "font-family") == 0) {
    if (val[0]) {
      // Take only the first family name, strip quotes and fallbacks
      const char *p = val;
      while (*p && isspace((unsigned char)*p))
        p++;
      char fam[sizeof(ss->font_family)];
      size_t n = 0;
      bool quoted = false;
      if (*p == '"' || *p == '\'') {
        quoted = true;
        p++;
      }
      while (*p && n + 1 < sizeof(fam)) {
        if (quoted && (*p == '"' || *p == '\'')) {
          p++;
          break;
        }
        if (!quoted && *p == ',')
          break;
        fam[n++] = *p++;
      }
      while (n > 0 && isspace((unsigned char)fam[n - 1]))
        n--;
      fam[n] = '\0';
      if (fam[0]) {
        strncpy(ss->font_family, fam, sizeof(ss->font_family) - 1);
        ss->font_family[sizeof(ss->font_family) - 1] = '\0';
        ss->font_set = true;
      }
    }
  } else if (strcmp(prop, "font-size") == 0) {
    ss->font_size = atof(val);
    if (ss->font_size > 0)
      ss->font_set = true;
  } else if (strcmp(prop, "font-weight") == 0) {
    if (val[0]) {
      snprintf(st->font_weight, sizeof(st->font_weight), "%s", val);
      st->font_weight_set = true;
      st->font_weight_match = 0;
      if (s_font_weight_global) {
        strncpy(ss->font_weight, val, sizeof(ss->font_weight) - 1);
        ss->font_weight[sizeof(ss->font_weight) - 1] = '\0';
        ss->font_set = true;
      }
    }
  }
  // Ignore: font shorthand, opacity, etc.
}

void style_sheet_init(StyleSheet *ss) {
  memset(ss, 0, sizeof(*ss));
}

// Parse a selector string (with optional state) into module / state
// Parse "#a #b", "#a > #b", "#a.state > #b.state" (last compound must be an
// #id). Fills parent/module/state; returns false for anything else so the
// legacy single-selector parser handles it.
static bool parse_chain_selector(const char *sel, char *parent, size_t psz,
                                 char *module, size_t msz, char *state,
                                 size_t ssz) {
  char buf[256];
  snprintf(buf, sizeof(buf), "%s", sel);
  for (char *q = buf; *q; q++)
    if (*q == '>')
      *q = ' ';
  char *toks[8];
  int n = 0;
  char *save = NULL;
  for (char *t = strtok_r(buf, " \t\r\n", &save); t && n < 8;
       t = strtok_r(NULL, " \t\r\n", &save))
    toks[n++] = t;
  if (n < 2 || toks[n - 1][0] != '#' || toks[n - 2][0] != '#')
    return false;
  // Nearest ancestor only; deeper ancestors (#bar ...) are accepted and ignored
  const char *a = toks[n - 2] + 1;
  size_t al = strcspn(a, ".:");
  if (al == 0 || al >= psz)
    return false;
  memcpy(parent, a, al);
  parent[al] = '\0';
  const char *m = toks[n - 1] + 1;
  size_t ml = strcspn(m, ".:");
  if (ml == 0 || ml >= msz)
    return false;
  memcpy(module, m, ml);
  module[ml] = '\0';
  state[0] = '\0';
  if (m[ml]) {
    snprintf(state, ssz, "%s", m + ml + 1);
  }
  // "#bar #cpu" / "#bar > #cpu": the bar is the implicit root, not a scope
  if (strcmp(parent, "bar") == 0 || strcmp(parent, "*") == 0)
    parent[0] = '\0';
  return true;
}

static void parse_selector(const char *sel, char *module, size_t msz,
                           char *state, size_t ssz) {
  module[0] = state[0] = '\0';
  const char *p = sel;
  while (*p && isspace((unsigned char)*p))
    p++;
  if (*p == '*') {
    strncpy(module, "*", msz - 1);
    p++;
  } else if (*p == '#') {
    p++;
    const char *q = p;
    while (*q && *q != '.' && *q != ':' && !isspace((unsigned char)*q) &&
           *q != '{')
      q++;
    size_t n = (size_t)(q - p);
    if (n >= msz)
      n = msz - 1;
    memcpy(module, p, n);
    module[n] = '\0';
    p = q;
  } else if (strncmp(p, "menuitem", 8) == 0) {
    strncpy(module, "menuitem", msz - 1);
    p += 8;
    while (*p && isspace((unsigned char)*p))
      p++;
    if (*p == ':') {
      p++;
      const char *q = p;
      while (*q && !isspace((unsigned char)*q) && *q != '{' && *q != '}')
        q++;
      size_t n = (size_t)(q - p);
      if (n >= ssz)
        n = ssz - 1;
      memcpy(state, p, n);
      state[n] = '\0';
    }
    return;
  } else if (strncmp(p, "menu", 4) == 0) {
    strncpy(module, "menu", msz - 1);
    return;
  }
  // Skip child prefixes like "button"
  while (*p && isspace((unsigned char)*p))
    p++;
  if (*p == '>') {
    // Child rules like #tray > .passive don't apply to the module
    module[0] = '\0';
    return;
  }
  if (strncmp(p, "button", 6) == 0)
    p += 6;
  while (*p && isspace((unsigned char)*p))
    p++;
  if (*p == '.') {
    p++;
    const char *q = p;
    while (*q && !isspace((unsigned char)*q) && *q != '{' && *q != '}')
      q++;
    size_t n = (size_t)(q - p);
    if (n >= ssz)
      n = ssz - 1;
    memcpy(state, p, n);
    state[n] = '\0';
  } else if (*p == ':') {
    p++;
    const char *q = p;
    while (*q && !isspace((unsigned char)*q) && *q != '{' && *q != '}')
      q++;
    size_t n = (size_t)(q - p);
    if (n >= ssz)
      n = ssz - 1;
    memcpy(state, p, n);
    state[n] = '\0';
  }
}

// True when any selector of the list is `*` or `#bar`, i.e. addresses the whole
// bar rather than one module. Used to scope the global font-weight.
static bool selector_targets_whole_bar(const char *sel) {
  const char *p = sel;
  while (*p) {
    while (*p && (isspace((unsigned char)*p) || *p == ','))
      p++;
    const char *s = p;
    while (*p && *p != ',')
      p++;
    const char *e = p;
    while (e > s && isspace((unsigned char)e[-1]))
      e--;
    size_t n = (size_t)(e - s);
    if ((n == 1 && *s == '*') || (n == 4 && strncmp(s, "#bar", 4) == 0))
      return true;
  }
  return false;
}

// Read one "prop: value" from a block; false at the closing brace or EOF.
static bool next_decl(const char **pp, char *prop, size_t psz, char *val,
                      size_t vsz, char **vp) {
  const char *p = *pp;
  skip_ws_comments(&p);
  if (!*p || *p == '}') {
    *pp = *p ? p + 1 : p;
    return false;
  }
  size_t pl = 0;
  while (*p && *p != ':' && *p != ';' && *p != '}' && pl < psz - 1)
    prop[pl++] = *p++;
  while (pl > 0 && isspace((unsigned char)prop[pl - 1]))
    pl--;
  prop[pl] = '\0';
  while (*p && *p != ':' && *p != ';' && *p != '}')
    p++;
  if (*p == ':')
    p++;
  skip_ws_comments(&p);
  size_t vl = 0;
  while (*p && *p != ';' && *p != '}' && vl < vsz - 1)
    val[vl++] = *p++;
  while (vl > 0 && isspace((unsigned char)val[vl - 1]))
    vl--;
  val[vl] = '\0';
  *vp = val;
  if (*p == ';')
    p++;
  *pp = p;
  return true;
}

static void add_frame(Keyframes *kf, double offset, const Style *decl) {
  int i = 0;
  while (i < kf->count && kf->frames[i].offset < offset)
    i++;
  if (i < kf->count && kf->frames[i].offset == offset) {
    kf->frames[i].style = style_overlay(&kf->frames[i].style, decl);
    return;
  }
  if (kf->count >= MANGOBAR_MAX_FRAMES)
    return;
  memmove(&kf->frames[i + 1], &kf->frames[i],
          sizeof(KeyFrame) * (size_t)(kf->count - i));
  kf->frames[i] = (KeyFrame){offset, *decl};
  kf->count++;
}

// *pp points just past "@keyframes".
static void parse_keyframes(StyleSheet *ss, const char **pp) {
  s_font_weight_global = false;
  const char *p = *pp;
  skip_ws_comments(&p);
  Keyframes kf = {0};
  size_t nl = 0;
  while (*p && *p != '{' && !isspace((unsigned char)*p)) {
    if (nl < sizeof(kf.name) - 1)
      kf.name[nl++] = *p;
    p++;
  }
  while (*p && *p != '{')
    p++;
  if (*p)
    p++;
  for (;;) {
    skip_ws_comments(&p);
    if (!*p || *p == '}')
      break;
    char sel[128];
    size_t sl = 0;
    while (*p && *p != '{') {
      if (sl < sizeof(sel) - 1)
        sel[sl++] = *p;
      p++;
    }
    sel[sl] = '\0';
    if (*p)
      p++;
    Style decl = {0};
    char prop[64], val[512], *vp;
    while (next_decl(&p, prop, sizeof(prop), val, sizeof(val), &vp))
      if (strncmp(prop, "font-", 5) != 0) // fonts are global, not animatable
        apply_decl(ss, &decl, prop, vp);
    char *items[MANGOBAR_MAX_FRAMES];
    int n = split_top(sel, ',', items, MANGOBAR_MAX_FRAMES);
    for (int i = 0; i < n; i++) {
      double off;
      if (strncmp(items[i], "from", 4) == 0)
        off = 0;
      else if (strncmp(items[i], "to", 2) == 0)
        off = 1;
      else
        off = atof(items[i]) / 100.0;
      if (off >= 0 && off <= 1)
        add_frame(&kf, off, &decl);
    }
  }
  if (*p == '}')
    p++;
  *pp = p;
  if (kf.name[0] && kf.count && ss->keyframes_count < MANGOBAR_MAX_KEYFRAMES)
    ss->keyframes[ss->keyframes_count++] = kf;
}

static int style_parse_internal(StyleSheet *ss, const char *buf,
                                const char *base_dir, char (*stack)[PATH_MAX],
                                int depth) {
  const char *p = buf;
  for (;;) {
    skip_ws_comments(&p);
    if (!*p)
      break;

    if (strncmp(p, "@import", 7) == 0 &&
        !(isalnum((unsigned char)p[7]) || p[7] == '-' || p[7] == '_')) {
      p += 7;
      char url[PATH_MAX];
      if (parse_import_url(&p, url, sizeof(url)) && url[0]) {
        while (*p && *p != ';')
          p++;
        if (*p == ';')
          p++;
        import_css(ss, base_dir, url, stack, depth);
      } else {
        while (*p && *p != ';')
          p++;
        if (*p == ';')
          p++;
      }
      continue;
    }

    // @define-color name value;
    if (strncmp(p, "@define-color", 13) == 0) {
      p += 13;
      while (*p && isspace((unsigned char)*p))
        p++;
      char name[64];
      size_t nl = 0;
      while (*p && !isspace((unsigned char)*p) && *p != ';' &&
             nl + 1 < sizeof(name))
        name[nl++] = *p++;
      name[nl] = '\0';
      while (*p && isspace((unsigned char)*p))
        p++;
      char val[64];
      size_t vl = 0;
      while (*p && *p != ';' && vl + 1 < sizeof(val))
        val[vl++] = *p++;
      val[vl] = '\0';
      if (*p == ';')
        p++;
      if (nl && vl && ss->var_count < MANGOBAR_MAX_VARS) {
        snprintf(ss->var_names[ss->var_count], sizeof(ss->var_names[0]), "%s",
                 name);
        snprintf(ss->var_values[ss->var_count], sizeof(ss->var_values[0]),
                 "%s", val);
        ss->var_count++;
      }
      continue;
    }

    if (strncmp(p, "@keyframes", 10) == 0) {
      p += 10;
      parse_keyframes(ss, &p);
      continue;
    }

    // Selector list
    char selector[2048];
    size_t sl = 0;
    while (*p && *p != '{' && sl < sizeof(selector) - 1)
      selector[sl++] = *p++;
    selector[sl] = '\0';
    if (*p == '{')
      p++;
    bool is_menu_rule = strstr(selector, "menu") != NULL;
    bool is_tooltip_rule = strstr(selector, "#tooltip") != NULL;
    s_font_weight_global = selector_targets_whole_bar(selector);
    bool is_box_rule = strstr(selector, "#modules-") != NULL;

    // Declaration block
    Style decl = {0};
    int tfs = 0;
    char tff[128] = "", tfw[32] = "";
    for (;;) {
      char prop[64], val[512];
      char *vp;
      if (!next_decl(&p, prop, sizeof(prop), val, sizeof(val), &vp))
        break;
      // Fonts other than the weight are global: a container must not set them
      if (is_box_rule && (strcmp(prop, "font-size") == 0 ||
                          strcmp(prop, "font-family") == 0)) {
        style_warn_once("'%s' is not supported in #modules-* rules (ignored)",
                        prop);
        continue;
      }
      if (prop[0]) {
        if (is_tooltip_rule && strcmp(prop, "font-size") == 0)
          tfs = parse_int(vp);
        else if (is_tooltip_rule && (strcmp(prop, "font-family") == 0 ||
                                     strcmp(prop, "font-weight") == 0)) {
          // Parse with the shared code, keep the result for the tooltip only
          // and restore the bar's global font.
          char of[sizeof(ss->font_family)], ow[sizeof(ss->font_weight)];
          bool os = ss->font_set;
          memcpy(of, ss->font_family, sizeof(of));
          memcpy(ow, ss->font_weight, sizeof(ow));
          apply_decl(ss, &decl, prop, vp);
          if (strcmp(prop, "font-family") == 0)
            snprintf(tff, sizeof(tff), "%s", ss->font_family);
          else
            snprintf(tfw, sizeof(tfw), "%s", decl.font_weight);
          memcpy(ss->font_family, of, sizeof(of));
          memcpy(ss->font_weight, ow, sizeof(ow));
          ss->font_set = os;
        }
        else if (is_menu_rule && strcmp(prop, "font-size") == 0)
          ss->menu_font_size = parse_int(vp);
        else if (is_menu_rule && strcmp(prop, "font-weight") == 0)
          snprintf(ss->menu_font_weight, sizeof(ss->menu_font_weight), "%s",
                   vp);
        else
          apply_decl(ss, &decl, prop, vp);
      }
    }

    // Split comma-separated selectors
    char *cs = strdup(selector);
    if (!cs)
      continue;
    char *tok = strtok(cs, ",");
    while (tok && ss->rule_count < MANGOBAR_MAX_STYLE_RULES) {
      StyleRule *r = &ss->rules[ss->rule_count++];
      memset(r, 0, sizeof(*r));
      if (!parse_chain_selector(tok, r->parent, sizeof(r->parent), r->module,
                                sizeof(r->module), r->state,
                                sizeof(r->state)))
        parse_selector(tok, r->module, sizeof(r->module), r->state,
                       sizeof(r->state));
      r->style = decl;
      bool bar_tip = strcmp(r->module, "bar") == 0 ||
                     strcmp(r->module, "tooltip") == 0;
      if ((strcmp(r->module, "*") == 0 || bar_tip) &&
          (decl.width_match || decl.min_width_match ||
           decl.padding_left_match || decl.padding_right_match ||
           decl.font_weight_match || style_has_vmatch(&decl))) {
        // "*" also covers the target itself: there is nothing sensible to match
        if (bar_tip)
          style_warn_once("match() is not supported in '#%s' rules (ignored)",
                          r->module);
        else
          style_warn_once("match() is not supported in '*' rules (ignored)");
        r->style.width_match = r->style.min_width_match = 0;
        r->style.padding_left_match = r->style.padding_right_match = 0;
        r->style.font_weight_match = 0;
        memset(r->style.vmatch, 0, sizeof(r->style.vmatch));
      }
      if (strcmp(r->module, "tooltip") == 0) {
        if (r->parent[0]) {
          r->tip_font_size = tfs;
          snprintf(r->tip_font_family, sizeof(r->tip_font_family), "%s", tff);
          snprintf(r->tip_font_weight, sizeof(r->tip_font_weight), "%s", tfw);
        } else {
          if (tfs)
            ss->tooltip_font_size = tfs;
          if (tff[0])
            snprintf(ss->tooltip_font_family,
                     sizeof(ss->tooltip_font_family), "%s", tff);
          if (tfw[0])
            snprintf(ss->tooltip_font_weight,
                     sizeof(ss->tooltip_font_weight), "%s", tfw);
        }
      }
      if (!r->parent[0] && strcmp(r->module, "menu") == 0 &&
          r->state[0] == '\0') {
        apply_rule(&ss->menu, r);
        style_solid_bg(&ss->menu);
        if (r->style.radius_set)
          ss->menu_radius = r->style.radius;
      } else if (strcmp(r->module, "menuitem") == 0 &&
                 r->state[0] == '\0') {
        apply_rule(&ss->menuitem, r);
        style_solid_bg(&ss->menuitem);
      } else if (strcmp(r->module, "menuitem") == 0 &&
                 strcmp(r->state, "hover") == 0) {
        apply_rule(&ss->menuitem_hover, r);
        style_solid_bg(&ss->menuitem_hover);
      }
      tok = strtok(NULL, ",");
    }
    free(cs);
  }
  ss->loaded = true;
  return 0;
}

// ---- match() loops ----
// Styles that share a module's rules: the clock date and every battery#<name>
// are styled by #clock / #battery, so for dependencies they are that module.
static void match_canon(const char *id, char *out, size_t outsz) {
  size_t n = strlen(id);
  if (strcmp(id, "clock.date") == 0)
    n = 5;
  else if (strncmp(id, "battery#", 8) == 0)
    n = 7;
  if (n >= outsz)
    n = outsz - 1;
  memcpy(out, id, n);
  out[n] = '\0';
}

enum { MK_WIDTH, MK_PADL, MK_PADR, MK_FWEIGHT, MK_V0, MK_COUNT = MK_V0 + MV_COUNT };

// The match field of `kind`. width and min-width are two fields but one
// dependency kind (the matched thing is the module's outer width): `sub`
// picks one of them.
static unsigned char *match_ref(Style *st, int kind, int sub) {
  switch (kind) {
  case MK_WIDTH:
    return sub ? &st->min_width_match : &st->width_match;
  case MK_PADL:
    return &st->padding_left_match;
  case MK_PADR:
    return &st->padding_right_match;
  case MK_FWEIGHT:
    return &st->font_weight_match;
  default:
    return &st->vmatch[kind - MK_V0];
  }
}

static bool is_container(const char *id) {
  return strcmp(id, "modules-left") == 0 || strcmp(id, "modules-center") == 0 ||
         strcmp(id, "modules-right") == 0;
}

// Containers may only match() containers, and modules only modules.
static void match_check_containers(StyleSheet *ss) {
  for (int i = 0; i < ss->rule_count; i++) {
    StyleRule *r = &ss->rules[i];
    for (int kind = 0; kind < MK_COUNT; kind++)
      for (int sb = 0; sb < (kind == MK_WIDTH ? 2 : 1); sb++) {
        unsigned char *m = match_ref(&r->style, kind, sb);
        if (*m && is_container(ss->match_ids[*m - 1]) != is_container(r->module)) {
          style_warn_once("match(#%s) in '#%s': containers and modules cannot "
                          "match() each other (ignored)",
                          ss->match_ids[*m - 1], r->module);
          *m = 0;
        }
      }
  }
}

// Depth-first search for a cycle of kind `kind`; fills path[] / *plen.
static bool match_dfs(unsigned adj[], unsigned char state[], int n, int u,
                      int path[], int *plen) {
  state[u] = 1;
  path[(*plen)++] = u;
  for (int v = 0; v < n; v++) {
    if (!(adj[u] & (1u << v)))
      continue;
    if (state[v] == 1) { // back edge: the cycle is path[from v .. end]
      int k = 0;
      while (path[k] != v)
        k++;
      memmove(path, path + k, sizeof(int) * (size_t)(*plen - k));
      *plen -= k;
      return true;
    }
    if (state[v] == 0 && match_dfs(adj, state, n, v, path, plen))
      return true;
  }
  (*plen)--;
  state[u] = 2;
  return false;
}

// Drop every match() that is part of a reference loop (each distinct loop is
// reported once), then note whether a width match is left.
static void match_check_loops(StyleSheet *ss) {
  match_check_containers(ss);
  int n = ss->match_count;
  if (!n) {
    ss->match_width = false;
    return;
  }
  char canon[MANGOBAR_MAX_MATCH_IDS + 1][48];
  for (int i = 0; i < n; i++)
    match_canon(ss->match_ids[i], canon[i], sizeof(canon[i]));
  // The tag group is as wide as its buttons: #workspaces depends on #tags
  int ws = -1, tg = -1;
  for (int i = 0; i < n; i++) {
    if (strcmp(canon[i], "workspaces") == 0)
      ws = i;
    if (strcmp(canon[i], "tags") == 0)
      tg = i;
  }
  if (ws >= 0 && tg < 0) {
    snprintf(canon[n], sizeof(canon[n]), "tags");
    tg = n++;
  }
  for (int kind = 0; kind < MK_COUNT; kind++) {
    for (;;) {
      unsigned adj[MANGOBAR_MAX_MATCH_IDS + 1] = {0};
      if (kind == MK_WIDTH && ws >= 0)
        adj[ws] |= 1u << tg;
      for (int i = 0; i < ss->rule_count; i++) {
        StyleRule *r = &ss->rules[i];
        if (r->parent[0])
          continue;
        int src = -1;
        for (int k = 0; k < n && src < 0; k++)
          if (strcmp(r->module, canon[k]) == 0)
            src = k;
        if (src < 0)
          continue;
        for (int sub = 0; sub < (kind == MK_WIDTH ? 2 : 1); sub++) {
          int m = *match_ref(&r->style, kind, sub);
          if (m) {
            for (int k = 0; k < n; k++)
              if (strcmp(canon[m - 1], canon[k]) == 0)
                adj[src] |= 1u << k;
          }
        }
      }
      unsigned char state[MANGOBAR_MAX_MATCH_IDS + 1] = {0};
      int path[MANGOBAR_MAX_MATCH_IDS + 2], plen = 0;
      bool found = false;
      for (int u = 0; u < n && !found; u++)
        if (state[u] == 0)
          found = match_dfs(adj, state, n, u, path, &plen);
      if (!found)
        break;
      char msg[160];
      int o = snprintf(msg, sizeof(msg), "match() loop:");
      for (int k = 0; k <= plen && o > 0 && (size_t)o < sizeof(msg); k++)
        o += snprintf(msg + o, sizeof(msg) - (size_t)o, " #%s%s",
                      canon[path[k % plen]], k < plen ? " ->" : "");
      style_warn_once("%s ignored", msg);
      // Clear the edges of the cycle (path[k] -> path[k + 1])
      for (int k = 0; k < plen; k++) {
        const char *from = canon[path[k]], *to = canon[path[(k + 1) % plen]];
        for (int i = 0; i < ss->rule_count; i++) {
          StyleRule *r = &ss->rules[i];
          if (r->parent[0] || strcmp(r->module, from) != 0)
            continue;
          for (int sub = 0; sub < (kind == MK_WIDTH ? 2 : 1); sub++) {
            int m = *match_ref(&r->style, kind, sub);
            char t[48];
            if (m) {
              match_canon(ss->match_ids[m - 1], t, sizeof(t));
              if (strcmp(t, to) == 0)
                *match_ref(&r->style, kind, sub) = 0;
            }
          }
        }
      }
    }
  }
  ss->match_width = false;
  for (int i = 0; i < ss->rule_count; i++)
    if (!ss->rules[i].parent[0] &&
        (ss->rules[i].style.width_match || ss->rules[i].style.min_width_match))
      ss->match_width = true;
}

static char g_loaded_files[MANGOBAR_MAX_LOADED_FILES][PATH_MAX];
static int g_loaded_file_count;

int style_loaded_file_count(void) { return g_loaded_file_count; }

const char *style_loaded_file(int i) {
  return i >= 0 && i < g_loaded_file_count ? g_loaded_files[i] : NULL;
}

static void note_loaded_file(const char *path) {
  for (int i = 0; i < g_loaded_file_count; i++)
    if (strcmp(g_loaded_files[i], path) == 0)
      return;
  if (g_loaded_file_count < MANGOBAR_MAX_LOADED_FILES)
    snprintf(g_loaded_files[g_loaded_file_count++], PATH_MAX, "%s", path);
}

static int style_load_recursive(StyleSheet *ss, const char *path,
                                char (*stack)[PATH_MAX], int depth) {
  if (depth >= MANGOBAR_MAX_IMPORT_DEPTH) {
    fprintf(stderr, "mangobar: css @import nested too deeply: %s\n", path);
    return -1;
  }
  char real[PATH_MAX];
  expand_tilde(path, real, sizeof(real));
  char canon[PATH_MAX];
  if (!realpath(real, canon))
    snprintf(canon, sizeof(canon), "%s", real);
  for (int i = 0; i < depth; i++) {
    if (strcmp(stack[i], canon) == 0) {
      fprintf(stderr, "mangobar: css @import cycle ignored: %s\n", canon);
      return -1;
    }
  }
  snprintf(stack[depth], PATH_MAX, "%s", canon);

  // Remember the file even when unreadable so that creating it later
  // triggers a reload.
  note_loaded_file(real);
  char *buf = read_file(real);
  if (!buf) {
    fprintf(stderr, "mangobar: cannot read css file: %s\n", real);
    return -1;
  }
  char base_dir[PATH_MAX];
  snprintf(base_dir, sizeof(base_dir), "%s", real);
  char *slash = strrchr(base_dir, '/');
  if (slash)
    *slash = '\0';
  else
    snprintf(base_dir, sizeof(base_dir), ".");

  int ret = style_parse_internal(ss, buf, base_dir, stack, depth);
  free(buf);
  return ret;
}

int style_sheet_parse(StyleSheet *ss, const char *buf) {
  char stack[MANGOBAR_MAX_IMPORT_DEPTH][PATH_MAX];
  int ret = style_parse_internal(ss, buf, NULL, stack, 0);
  match_check_loops(ss);
  return ret;
}

int style_sheet_load(StyleSheet *ss, const char *path) {
  g_loaded_file_count = 0;
  char stack[MANGOBAR_MAX_IMPORT_DEPTH][PATH_MAX];
  int ret = style_load_recursive(ss, path, stack, 0);
  match_check_loops(ss);
  return ret;
}

uint32_t style_over(uint32_t top, uint32_t bottom) {
  double ta = (top & 0xff) / 255.0, ba = (bottom & 0xff) / 255.0 * (1 - ta);
  double a = ta + ba;
  if (a <= 0)
    return 0;
  uint32_t out = (uint32_t)(a * 255 + 0.5);
  for (int sh = 8; sh < 32; sh += 8)
    out |= (uint32_t)((((top >> sh) & 0xff) * ta +
                       ((bottom >> sh) & 0xff) * ba) / a + 0.5) << sh;
  return out;
}

// Menus and tooltips draw one color: use the gradient's first one if needed
void style_solid_bg(Style *s) {
  if (s->bg_gradient && !s->background_set) {
    s->background = s->gradient_start;
    s->background_set = true;
  }
}

static void apply_rule(Style *dst, const StyleRule *r) {
  const Style *s = &r->style;
  if (s->color_set)
    dst->color = s->color;
  if (s->background_set)
    dst->background = s->background;
  if (s->image_set) {
    dst->gradient_start = s->gradient_start;
    dst->gradient_end = s->gradient_end;
    dst->gradient_dir = s->gradient_dir;
    dst->grad_in1 = s->grad_in1;
    dst->grad_in2 = s->grad_in2;
    dst->bg_gradient = s->bg_gradient;
    dst->image_set = true;
  }
  if (s->border_color_set)
    dst->border_color = s->border_color;
  for (int i = 0; i < 4; i++) {
    if (s->border_w_set & (1u << i))
      dst->border_w[i] = s->border_w[i];
    if (s->border_c_set & (1u << i))
      dst->border_c[i] = s->border_c[i];
  }
  dst->border_w_set |= s->border_w_set;
  dst->border_c_set |= s->border_c_set;
  if (s->padding_left_set)
    dst->padding_left = s->padding_left;
  if (s->padding_right_set)
    dst->padding_right = s->padding_right;
  if (s->margin_top_set)
    dst->margin_top = s->margin_top;
  if (s->margin_left_set)
    dst->margin_left = s->margin_left;
  if (s->margin_right_set)
    dst->margin_right = s->margin_right;
  if (s->radius_set)
    dst->radius = s->radius;
  if (s->min_width_set)
    dst->min_width = s->min_width;
  if (s->max_width_set)
    dst->max_width = s->max_width;
  if (s->width_set)
    dst->width = s->width;
  if (s->text_align_set)
    dst->text_align = s->text_align;
  if (s->transition_set)
    transition_merge(&dst->transition, &s->transition);
  if (s->animation_set) {
    if (!dst->animation_set)
      anim_defaults(&dst->animation);
    AnimationSpec *d = &dst->animation;
    const AnimationSpec *a = &s->animation;
    if (s->anim_mask & AN_NAME)
      memcpy(d->name, a->name, sizeof(d->name));
    if (s->anim_mask & AN_DUR)
      d->duration_ms = a->duration_ms;
    if (s->anim_mask & AN_DELAY)
      d->delay_ms = a->delay_ms;
    if (s->anim_mask & AN_ITER)
      d->iterations = a->iterations;
    if (s->anim_mask & AN_DIR)
      d->direction = a->direction;
    if (s->anim_mask & AN_EASE)
      d->easing = a->easing;
    dst->anim_mask |= s->anim_mask;
  }
  dst->transition_set |= s->transition_set;
  dst->animation_set |= s->animation_set;
  if (s->font_weight_set) {
    memcpy(dst->font_weight, s->font_weight, sizeof(dst->font_weight));
    dst->font_weight_set = true;
  }
  // A number clears an earlier match(), a match wins over an earlier number
  if (s->width_set || s->width_match)
    dst->width_match = s->width_match;
  if (s->min_width_set || s->min_width_match)
    dst->min_width_match = s->min_width_match;
  if (s->padding_left_set || s->padding_left_match)
    dst->padding_left_match = s->padding_left_match;
  if (s->padding_right_set || s->padding_right_match)
    dst->padding_right_match = s->padding_right_match;
  if (s->font_weight_set || s->font_weight_match)
    dst->font_weight_match = s->font_weight_match;
  for (int k = 0; k < MV_COUNT; k++)
    if (style_sets_numeric(s, k) || s->vmatch[k])
      dst->vmatch[k] = s->vmatch[k];
  dst->color_set |= s->color_set;
  dst->background_set |= s->background_set;
  dst->border_color_set |= s->border_color_set;
  dst->padding_left_set |= s->padding_left_set;
  dst->padding_right_set |= s->padding_right_set;
  dst->margin_top_set |= s->margin_top_set;
  dst->margin_left_set |= s->margin_left_set;
  dst->margin_right_set |= s->margin_right_set;
  dst->radius_set |= s->radius_set;
  dst->min_width_set |= s->min_width_set;
  dst->max_width_set |= s->max_width_set;
  dst->width_set |= s->width_set;
  dst->text_align_set |= s->text_align_set;
}

Style style_overlay(const Style *base, const Style *over) {
  Style d = *base;
  StyleRule fake = {.style = *over};
  apply_rule(&d, &fake);
  return d;
}

void style_mask(Style *dst, const Style *by) {
  if (by->color_set)
    dst->color_set = false;
  if (by->image_set)
    dst->image_set = false;
  if (by->background_set)
    dst->background_set = false;
  if (by->border_color_set)
    dst->border_color_set = false;
  if (by->padding_left_set)
    dst->padding_left_set = false;
  if (by->padding_right_set)
    dst->padding_right_set = false;
  if (by->margin_top_set)
    dst->margin_top_set = false;
  if (by->margin_left_set)
    dst->margin_left_set = false;
  if (by->margin_right_set)
    dst->margin_right_set = false;
  if (by->radius_set)
    dst->radius_set = false;
  if (by->min_width_set)
    dst->min_width_set = false;
  if (by->max_width_set)
    dst->max_width_set = false;
  if (by->width_set)
    dst->width_set = false;
  if (by->text_align_set)
    dst->text_align_set = false;
  if (by->transition_set)
    dst->transition_set = false;
  if (by->animation_set) {
    dst->anim_mask &= (unsigned char)~by->anim_mask;
    dst->animation_set = dst->anim_mask != 0;
  }
  if (by->font_weight_set)
    dst->font_weight_set = false;
  if (by->width_set || by->width_match)
    dst->width_match = 0;
  if (by->min_width_set || by->min_width_match)
    dst->min_width_match = 0;
  if (by->padding_left_set || by->padding_left_match)
    dst->padding_left_match = 0;
  if (by->padding_right_set || by->padding_right_match)
    dst->padding_right_match = 0;
  if (by->font_weight_set || by->font_weight_match)
    dst->font_weight_match = 0;
  for (int k = 0; k < MV_COUNT; k++)
    if (style_sets_numeric(by, k) || by->vmatch[k])
      dst->vmatch[k] = 0;
  dst->border_w_set &= (unsigned char)~by->border_w_set;
  dst->border_c_set &= (unsigned char)~by->border_c_set;
}

// Number of class conditions in `sel` if it matches, else 0.
static int match_classes(const char *sel, const char *const *classes, int count,
                         bool hover) {
  int spec = 0;
  bool is_hover = false;
  for (const char *p = sel; *p;) {
    bool negate = false;
    if (strncmp(p, ":hover", 6) == 0 || (p == sel && strcmp(p, "hover") == 0)) {
      is_hover = true;
      p += *p == ':' ? 6 : 5;
      continue;
    }
    // The selector parser drops the colon of a leading ":not"
    if (strncmp(p, ":not(.", 6) == 0 ||
        (p == sel && strncmp(p, "not(.", 5) == 0)) {
      negate = true;
      p += *p == ':' ? 6 : 5;
    } else if (*p == '.') {
      p++;
    }
    size_t len = strcspn(p, ".:)");
    if (!len)
      return 0;
    bool found = false;
    for (int i = 0; i < count; i++)
      if (strlen(classes[i]) == len && strncmp(classes[i], p, len) == 0)
        found = true;
    if (found == negate)
      return 0;
    p += len;
    if (negate && *p++ != ')')
      return 0;
    spec++;
  }
  return is_hover == hover ? spec : 0;
}

Style style_resolve_classes(const StyleSheet *ss, const char *module,
                            const char *const *classes, int count,
                            bool hover) {
  Style s = {0};
  // More class conditions win, then file order. Match each rule once.
  int idx[128];
  unsigned char sp[128];
  int n = 0;
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0] || strcmp(r->module, module) != 0)
      continue;
    int m = match_classes(r->state, classes, count, hover);
    if (m < 1 || m > 4)
      continue;
    if (n == 128) { // pathological sheet: slow exact path
      Style t = {0};
      for (int spec = 1; spec <= 4; spec++)
        for (int j = 0; j < ss->rule_count; j++) {
          const StyleRule *q = &ss->rules[j];
          if (!q->parent[0] && strcmp(q->module, module) == 0 &&
              match_classes(q->state, classes, count, hover) == spec)
            apply_rule(&t, q);
        }
      return t;
    }
    idx[n] = i;
    sp[n++] = (unsigned char)m;
  }
  for (int spec = 1; spec <= 4; spec++)
    for (int k = 0; k < n; k++)
      if (sp[k] == spec)
        apply_rule(&s, &ss->rules[idx[k]]);
  return s;
}

Style style_resolve(const StyleSheet *ss, const char *module,
                    const char *state) {
  Style s = {0};
  // 1. "*" rules
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0])
      continue;
    if (strcmp(r->module, "*") == 0 &&
        (r->state[0] == '\0' ||
         (state && strcmp(r->state, state) == 0)))
      apply_rule(&s, r);
  }
  // 2. "#module"
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0])
      continue;
    if (strcmp(r->module, module) == 0 && r->state[0] == '\0')
      apply_rule(&s, r);
  }
  // 3. "#module.state"
  if (state && state[0]) {
    for (int i = 0; i < ss->rule_count; i++) {
      const StyleRule *r = &ss->rules[i];
      if (r->parent[0])
        continue;
      if (strcmp(r->module, module) == 0 &&
          strcmp(r->state, state) == 0)
        apply_rule(&s, r);
    }
  }
  return s;
}

Style style_resolve_module_only(const StyleSheet *ss, const char *module,
                                const char *state) {
  Style s = {0};
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0])
      continue;
    if (strcmp(r->module, module) == 0 && r->state[0] == '\0')
      apply_rule(&s, r);
  }
  if (state && state[0]) {
    for (int i = 0; i < ss->rule_count; i++) {
      const StyleRule *r = &ss->rules[i];
      if (r->parent[0])
        continue;
      if (strcmp(r->module, module) == 0 && strcmp(r->state, state) == 0)
        apply_rule(&s, r);
    }
  }
  return s;
}

Style style_resolve_scoped(const StyleSheet *ss, const char *parent,
                           const char *module, const char *state) {
  Style s = style_resolve_module_only(ss, module, state);
  if (!parent || !parent[0])
    return s;
  // Plain rules first, then state rules, so "#p #m.state" beats "#p #m"
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < ss->rule_count; i++) {
      const StyleRule *r = &ss->rules[i];
      if (!r->parent[0] || strcmp(r->parent, parent) != 0 ||
          strcmp(r->module, module) != 0)
        continue;
      if (pass == 0 ? r->state[0] == '\0'
                    : (state && state[0] && strcmp(r->state, state) == 0))
        apply_rule(&s, r);
    }
  }
  return s;
}

void style_tooltip_font(const StyleSheet *ss, const char *parent, int *size,
                        const char **family, const char **weight) {
  if (!parent || !parent[0])
    return;
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (!r->parent[0] || strcmp(r->parent, parent) != 0 ||
        strcmp(r->module, "tooltip") != 0)
      continue;
    if (r->tip_font_size)
      *size = r->tip_font_size;
    if (r->tip_font_family[0])
      *family = r->tip_font_family;
    if (r->tip_font_weight[0])
      *weight = r->tip_font_weight;
  }
}

// Map a CSS font-weight (keyword or number) to a fontconfig weight name.
// Unknown values are passed through so fontconfig names still work.
static const char *css_weight_to_fc(const char *w) {
  if (!w || !*w || !strcasecmp(w, "normal") || !strcasecmp(w, "regular") ||
      !strcmp(w, "400"))
    return "regular";
  if (!strcasecmp(w, "bold") || !strcmp(w, "700"))
    return "bold";
  if (!strcmp(w, "100") || !strcmp(w, "200"))
    return "light";
  if (!strcmp(w, "300"))
    return "light";
  if (!strcmp(w, "500"))
    return "medium";
  if (!strcmp(w, "600"))
    return "demibold";
  if (!strcmp(w, "800") || !strcmp(w, "900"))
    return "extrabold";
  return w;
}

const char *style_font_string(const StyleSheet *ss, const char *fallback) {
  if (!ss->font_set || !ss->font_family[0])
    return fallback;
  static char buf[256];
  const char *weight = ss->font_weight[0] ? ss->font_weight : "Regular";
  double size = ss->font_size > 0 ? ss->font_size : 12;
  // fcft format: family:style=Name:weight=fc-weight:size=N
  // `style=` only matches a face literally named so (e.g. "Bold"), and is not
  // applied to fallback fonts (such as a Nerd Font symbols font with only a
  // Regular face). `weight=` is a real fontconfig weight, so fallback fonts
  // are matched by weight and fontconfig can synthesize bold for them.
  snprintf(buf, sizeof(buf), "%s:style=%s:weight=%s:size=%g", ss->font_family,
           weight, css_weight_to_fc(weight), size);
  return buf;
}

void style_font_with_weight(const char *base, const char *weight, char *out,
                            size_t outsz) {
  if (!outsz)
    return;
  const char *colon = strchr(base, ':');
  size_t famlen = colon ? (size_t)(colon - base) : strlen(base);
  const char *fc = css_weight_to_fc(weight);
  const char *style = strcmp(fc, "regular") == 0 ? "Regular" : weight;
  int n = snprintf(out, outsz, "%.*s:style=%s:weight=%s", (int)famlen, base,
                   style, fc);
  // Keep every other token (size=, pixelsize=, ...), drop the old style/weight.
  const char *p = colon;
  while (p && *p == ':') {
    p++;
    const char *e = strchr(p, ':');
    size_t len = e ? (size_t)(e - p) : strlen(p);
    if (len && strncmp(p, "style=", 6) && strncmp(p, "weight=", 7) && n >= 0 &&
        (size_t)n < outsz)
      n += snprintf(out + n, outsz - (size_t)n, ":%.*s", (int)len, p);
    p = e;
  }
}

int style_find_default_path(char *out, size_t outsz) {
  // 1. $MANGOBAR_CSS
  const char *env = getenv("MANGOBAR_CSS");
  if (env && *env && access(env, R_OK) == 0) {
    strncpy(out, env, outsz - 1);
    out[outsz - 1] = '\0';
    return 0;
  }
  // 2. $XDG_CONFIG_HOME/mangobar/style.css
  const char *xdg = getenv("XDG_CONFIG_HOME");
  char path[512];
  if (xdg && *xdg) {
    snprintf(path, sizeof(path), "%s/mangobar/style.css", xdg);
    if (access(path, R_OK) == 0) {
      strncpy(out, path, outsz - 1);
      out[outsz - 1] = '\0';
      return 0;
    }
  }
  // 3. ~/.config/mangobar/style.css
  const char *home = getenv("HOME");
  if (home && *home) {
    snprintf(path, sizeof(path), "%s/.config/mangobar/style.css", home);
    if (access(path, R_OK) == 0) {
      strncpy(out, path, outsz - 1);
      out[outsz - 1] = '\0';
      return 0;
    }
  }
  return -1;
}

Style style_resolve_state_only(const StyleSheet *ss, const char *module,
                               const char *state) {
  Style s = {0};
  if (!state || !state[0])
    return s;
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (!r->parent[0] && strcmp(r->module, module) == 0 &&
        strcmp(r->state, state) == 0)
      apply_rule(&s, r);
  }
  return s;
}
