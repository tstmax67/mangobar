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
