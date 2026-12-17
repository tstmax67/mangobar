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
