// True while parsing a #tooltip rule: only then padding-top/bottom apply and
// `padding` follows CSS (1-4 values).
static bool s_decl_tooltip = false;

// Parse up to 4 whitespace-separated integers; returns the count (>= 1).
static int parse_int_list(const char *s, int v[4]) {
  int n = 0;
  const char *p = s;
  while (n < 4) {
    while (*p && !isdigit((unsigned char)*p) && *p != '-' && *p != '+')
      p++;
    if (!*p)
      break;
    v[n++] = parse_int(p);
    while (*p && !isspace((unsigned char)*p))
      p++;
  }
  if (!n)
    v[n++] = parse_int(s);
  return n;
}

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
    int v[4], t = 0, r, bt = 0, l;
    int n = parse_int_list(val, v);
    if (s_decl_tooltip) { // CSS order: top right bottom left
      t = v[0];
      r = n >= 2 ? v[1] : v[0];
      bt = n >= 3 ? v[2] : v[0];
      l = n >= 4 ? v[3] : r;
      st->padding_top = t;
      st->padding_bottom = bt;
      st->padding_top_set = st->padding_bottom_set = true;
    } else { // 1 value: both sides; 2+: right = 1st, left = 2nd
      r = v[0];
      l = n >= 2 ? v[1] : v[0];
    }
    st->padding_left = l;
    st->padding_right = r;
    st->padding_left_set = st->padding_right_set = true;
    st->padding_left_match = st->padding_right_match = 0;
  } else if (strcmp(prop, "padding-top") == 0) {
    if (s_decl_tooltip) {
      st->padding_top = parse_int(val);
      st->padding_top_set = true;
    }
  } else if (strcmp(prop, "padding-bottom") == 0) {
    if (s_decl_tooltip) {
      st->padding_bottom = parse_int(val);
      st->padding_bottom_set = true;
    }
  } else if (strcmp(prop, "padding-left") == 0) {
    st->padding_left = parse_int(val);
    st->padding_left_set = true;
    st->padding_left_match = 0;
  } else if (strcmp(prop, "padding-right") == 0) {
    st->padding_right = parse_int(val);
    st->padding_right_set = true;
    st->padding_right_match = 0;
  } else if (strcmp(prop, "margin") == 0) {
    // 1 value: both sides; 2+: right = 1st, left = 2nd; the rest is ignored
    int v[4];
    int n = parse_int_list(val, v);
    st->margin_right = v[0];
    st->margin_left = n >= 2 ? v[1] : v[0];
    st->margin_left_set = st->margin_right_set = true;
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
  // The last compound is an #id, or "*" under #bar / #modules-<side>
  bool star = n >= 2 && toks[n - 1][0] == '*';
  if (n < 2 || (toks[n - 1][0] != '#' && !star) || toks[n - 2][0] != '#')
    return false;
  // Nearest ancestor only; deeper ancestors (#bar ...) are accepted and ignored
  const char *a = toks[n - 2] + 1;
  size_t al = strcspn(a, ".:");
  if (al == 0 || al >= psz)
    return false;
  memcpy(parent, a, al);
  parent[al] = '\0';
  if (star && strcmp(parent, "bar") != 0 &&
      strncmp(parent, "modules-", 8) != 0)
    return false;
  const char *m = toks[n - 1] + (star ? 0 : 1);
  size_t ml = strcspn(m, ".:");
  if (ml == 0 || ml >= msz)
    return false;
  memcpy(module, m, ml);
  module[ml] = '\0';
  state[0] = '\0';
  if (m[ml]) {
    snprintf(state, ssz, "%s", m + ml + 1);
  }
  // "#bar #cpu" / "#bar > #cpu": the bar is the implicit root, not a scope.
  // "#bar *" keeps its scope: it sits between "*" and "#module".
  if ((strcmp(parent, "bar") == 0 && strcmp(module, "*") != 0) ||
      strcmp(parent, "*") == 0)
    parent[0] = '\0';
  return true;
}

// True when any selector of the list is "#bar *" / "#modules-<side> *"
// (with or without ">"), i.e. a scoped wildcard over the child modules.
static bool selector_is_scoped_star(const char *sel) {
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
    const char *l = e;
    while (l > s && !isspace((unsigned char)l[-1]) && l[-1] != '>')
      l--;
    if (e > s && *s == '#' && l > s && *l == '*')
      return true;
  }
  return false;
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

// True when any selector of the list is `*`, i.e. addresses the whole bar
// rather than one module. Used to scope the global font-weight.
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
    if (n == 1 && *s == '*')
      return true;
  }
  return false;
}

// True when any selector of the list is `#bar` itself (optionally with a
// :state or .class suffix), not a descendant such as `#bar #tooltip`.
static bool selector_is_bar(const char *sel) {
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
    if (n >= 4 && strncmp(s, "#bar", 4) == 0 &&
        (n == 4 || s[4] == ':' || s[4] == '.'))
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
    s_decl_tooltip = false;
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
    s_decl_tooltip = is_tooltip_rule;
    s_font_weight_global = selector_targets_whole_bar(selector);
    bool is_box_rule = strstr(selector, "#modules-") != NULL ||
                       selector_is_scoped_star(selector);
    bool is_bar_rule = selector_is_bar(selector);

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
      // Fonts are not supported in #bar rules: silently ignored
      if (is_bar_rule && strncmp(prop, "font-", 5) == 0)
        continue;
      if (is_box_rule && (strcmp(prop, "font-size") == 0 ||
                          strcmp(prop, "font-family") == 0)) {
        style_warn_once("'%s' is not supported in #modules-* / #bar * rules (ignored)",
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
