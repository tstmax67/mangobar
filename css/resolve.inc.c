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

// Origin layer being resolved: -1 = every rule, 0 = built-in, 1 = user.
static int s_origin = -1;

static void apply_rule(Style *dst, const StyleRule *r) {
  if (s_origin >= 0 && (int)r->user != s_origin)
    return;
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
  if (s->border_color_set) {
    dst->border_color = s->border_color;
    // a later plain border-color beats per-side colors set before it
    if (!s->border_c_set)
      dst->border_c_set = 0;
  }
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
  if (s->padding_top_set)
    dst->padding_top = s->padding_top;
  if (s->padding_bottom_set)
    dst->padding_bottom = s->padding_bottom;
  if (s->margin_left_set)
    dst->margin_left = s->margin_left;
  if (s->margin_right_set)
    dst->margin_right = s->margin_right;
  if (s->margin_top_set)
    dst->margin_top = s->margin_top;
  if (s->margin_bottom_set)
    dst->margin_bottom = s->margin_bottom;
  if (s->gap_set)
    dst->gap = s->gap;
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
  if (s->font_size_set) {
    dst->font_size = s->font_size;
    dst->font_size_set = true;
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
  dst->padding_top_set |= s->padding_top_set;
  dst->padding_bottom_set |= s->padding_bottom_set;
  dst->margin_left_set |= s->margin_left_set;
  dst->margin_right_set |= s->margin_right_set;
  dst->margin_top_set |= s->margin_top_set;
  dst->margin_bottom_set |= s->margin_bottom_set;
  dst->gap_set |= s->gap_set;
  dst->radius_set |= s->radius_set;
  dst->min_width_set |= s->min_width_set;
  dst->max_width_set |= s->max_width_set;
  dst->width_set |= s->width_set;
  dst->text_align_set |= s->text_align_set;
}

Style style_overlay(const Style *base, const Style *over) {
  Style d = *base;
  StyleRule fake = {.style = *over};
  // `over` is already resolved: it must not be filtered by the origin layer
  // (fake.user is false, so the user pass would drop it).
  int saved = s_origin;
  s_origin = -1;
  apply_rule(&d, &fake);
  s_origin = saved;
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
  if (by->padding_top_set)
    dst->padding_top_set = false;
  if (by->padding_bottom_set)
    dst->padding_bottom_set = false;
  if (by->margin_left_set)
    dst->margin_left_set = false;
  if (by->margin_right_set)
    dst->margin_right_set = false;
  if (by->margin_top_set)
    dst->margin_top_set = false;
  if (by->margin_bottom_set)
    dst->margin_bottom_set = false;
  if (by->gap_set)
    dst->gap_set = false;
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
  if (by->font_size_set)
    dst->font_size_set = false;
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

// "#custom-module" styles every "custom-<name>" module: it sits above "*" and
// "#modules-<side> *", and below the module's own "#custom-<name>" rules.
static bool is_custom_module(const char *module) {
  return strncmp(module, "custom-", 7) == 0 &&
         strcmp(module, "custom-module") != 0;
}

static Style resolve_classes_one(const StyleSheet *ss, const char *module,
                                 const char *const *classes, int count,
                                 bool hover);

static Style style_resolve_classes_impl(const StyleSheet *ss, const char *module,
                            const char *const *classes, int count,
                            bool hover) {
  Style own = resolve_classes_one(ss, module, classes, count, hover);
  if (!is_custom_module(module))
    return own;
  Style all = resolve_classes_one(ss, "custom-module", classes, count, hover);
  return style_overlay(&all, &own);
}

static Style resolve_classes_one(const StyleSheet *ss, const char *module,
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

// Apply "#scope *" rules (state-less, or matching `state`).
// Does a `*` rule's state suffix apply to `module` in `state`? Besides the
// plain state (`*:hover`) a rule can exclude modules by id: `*:not(#mpd)`,
// `*:not(#cpu):not(#mem)` (it then applies in every state).
static bool star_state_ok(const char *rs, const char *module,
                          const char *state) {
  if (!rs[0])
    return true;
  if (state && strcmp(rs, state) == 0)
    return true;
  if (strncmp(rs, "not(#", 5) != 0)
    return false;
  size_t ml = module ? strlen(module) : 0;
  for (const char *p = rs; *p;) {
    if (*p == ':')
      p++;
    if (strncmp(p, "not(#", 5) != 0)
      return false;
    p += 5;
    size_t n = strcspn(p, ")");
    if (p[n] != ')')
      return false;
    if (n == ml && strncmp(p, module, n) == 0)
      return false;
    p += n + 1;
  }
  return true;
}

static void apply_scoped_star(const StyleSheet *ss, Style *s,
                              const char *scope, const char *module,
                              const char *state) {
  if (!scope || !scope[0])
    return;
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (!r->parent[0] || strcmp(r->parent, scope) != 0 ||
        strcmp(r->module, "*") != 0)
      continue;
    if (star_state_ok(r->state, module, state))
      apply_rule(s, r);
  }
}

static Style style_resolve_in_container_impl(const StyleSheet *ss, const char *container,
                                 const char *module, const char *state) {
  Style s = {0};
  // 1. "*" rules
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0])
      continue;
    if (strcmp(r->module, "*") == 0 &&
        star_state_ok(r->state, module, state))
      apply_rule(&s, r);
  }
  // 2. "#modules-<side> *" ("#bar *" styles the containers, not modules:
  //    see style_resolve_box)
  apply_scoped_star(ss, &s, container, module, state);
  // 2b. "#custom-module" (every custom-<name> module)
  if (is_custom_module(module))
    for (int i = 0; i < ss->rule_count; i++) {
      const StyleRule *r = &ss->rules[i];
      if (!r->parent[0] && strcmp(r->module, "custom-module") == 0 &&
          (r->state[0] == '\0' || (state && strcmp(r->state, state) == 0)))
        apply_rule(&s, r);
    }
  // 3. "#module"
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0])
      continue;
    if (strcmp(r->module, module) == 0 && r->state[0] == '\0')
      apply_rule(&s, r);
  }
  // 4. "#module.state"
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

Style style_resolve(const StyleSheet *ss, const char *module,
                    const char *state) {
  return style_resolve_in_container(ss, NULL, module, state);
}

static Style style_resolve_container_state_impl(const StyleSheet *ss,
                                    const char *container,
                                    const char *state) {
  Style s = {0};
  if (!state || !state[0] || !container || !container[0])
    return s;
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0] && strcmp(r->parent, container) == 0 &&
        strcmp(r->module, "*") == 0 && strcmp(r->state, state) == 0)
      apply_rule(&s, r);
  }
  return s;
}

// True when the sheet has a state-less "#bar *" rule.
bool style_has_bar_star(const StyleSheet *ss) {
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0] && strcmp(r->parent, "bar") == 0 &&
        strcmp(r->module, "*") == 0 && r->state[0] == '\0')
      return true;
  }
  return false;
}

// The state-less "*" rules, reduced to the properties a target supports
// (STAR_* bits): "*" reaches every selector, but each one only takes what it
// can use.
static Style style_resolve_star_impl(const StyleSheet *ss, unsigned caps) {
  Style all = {0}, s = {0};
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (!r->parent[0] && strcmp(r->module, "*") == 0 && r->state[0] == '\0')
      apply_rule(&all, r);
  }
  if (caps & STAR_GAP) {
    s.gap = all.gap;
    s.gap_set = all.gap_set;
  }
  if (caps & STAR_COLOR) {
    s.color = all.color;
    s.color_set = all.color_set;
  }
  if (caps & STAR_BG) {
    s.background = all.background;
    s.background_set = all.background_set;
    s.gradient_start = all.gradient_start;
    s.gradient_end = all.gradient_end;
    s.gradient_dir = all.gradient_dir;
    s.grad_in1 = all.grad_in1;
    s.grad_in2 = all.grad_in2;
    s.bg_gradient = all.bg_gradient;
    s.image_set = all.image_set;
  }
  if (caps & STAR_BORDER) {
    s.border_color = all.border_color;
    s.border_color_set = all.border_color_set;
    memcpy(s.border_w, all.border_w, sizeof(s.border_w));
    memcpy(s.border_c, all.border_c, sizeof(s.border_c));
    s.border_w_set = all.border_w_set;
    s.border_c_set = all.border_c_set;
  }
  if (caps & STAR_RADIUS) {
    s.radius = all.radius;
    s.radius_set = all.radius_set;
  }
  if (caps & STAR_PAD) {
    s.padding_left = all.padding_left;
    s.padding_right = all.padding_right;
    s.padding_left_set = all.padding_left_set;
    s.padding_right_set = all.padding_right_set;
  }
  if (caps & STAR_MARGIN) {
    s.margin_left = all.margin_left;
    s.margin_right = all.margin_right;
    s.margin_left_set = all.margin_left_set;
    s.margin_right_set = all.margin_right_set;
  }
  if (caps & STAR_SIZE) {
    s.width = all.width;
    s.min_width = all.min_width;
    s.max_width = all.max_width;
    s.width_set = all.width_set;
    s.min_width_set = all.min_width_set;
    s.max_width_set = all.max_width_set;
  }
  if (caps & STAR_ALIGN) {
    s.text_align = all.text_align;
    s.text_align_set = all.text_align_set;
  }
  if (caps & STAR_MOTION) {
    s.transition = all.transition;
    s.transition_set = all.transition_set;
    s.animation = all.animation;
    s.animation_set = all.animation_set;
    s.anim_mask = all.anim_mask;
  }
  return s;
}

// "*" (box properties), "#bar *" (state-less: containers have no states), then the
// container's own "#modules-<side>" rules.
static Style style_resolve_box_impl(const StyleSheet *ss, const char *container) {
  Style s = style_resolve_star(ss, STAR_BOX);
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (r->parent[0] && strcmp(r->parent, "bar") == 0 &&
        strcmp(r->module, "*") == 0 && r->state[0] == '\0')
      apply_rule(&s, r);
  }
  Style own = style_resolve_module_only(ss, container, NULL);
  return style_overlay(&s, &own);
}

static Style style_resolve_module_only_impl(const StyleSheet *ss, const char *module,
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

static Style style_resolve_scoped_impl(const StyleSheet *ss, const char *parent,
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

// The font family comes from the config file (`fallback`); CSS only
// overrides the global weight and size.
const char *style_font_string(const StyleSheet *ss, const char *fallback) {
  if (!ss->font_set)
    return fallback;
  static char buf[256], tmp[256];
  const char *src = fallback;
  if (ss->font_weight[0]) {
    style_font_with_weight(src, ss->font_weight, tmp, sizeof(tmp));
    src = tmp;
  }
  if (ss->font_size > 0) {
    style_font_with_size(src, ss->font_size, 1, buf, sizeof(buf));
    src = buf;
  }
  return src;
}

void style_font_with_size(const char *base, double size, int scale, char *out,
                          size_t outsz) {
  if (!outsz)
    return;
  if (scale < 1)
    scale = 1;
  const char *colon = strchr(base, ':');
  size_t famlen = colon ? (size_t)(colon - base) : strlen(base);
  int n = snprintf(out, outsz, "%.*s", (int)famlen, base);
  bool found = false;
  const char *p = colon;
  while (p && *p == ':') {
    p++;
    const char *e = strchr(p, ':');
    size_t len = e ? (size_t)(e - p) : strlen(p);
    if (len && n >= 0 && (size_t)n < outsz) {
      int key = !strncmp(p, "size=", 5)        ? 5
                : !strncmp(p, "pixelsize=", 10) ? 10
                                                : 0;
      if (key) {
        double v = size > 0 ? size : atof(p + key);
        n += snprintf(out + n, outsz - (size_t)n, ":%.*s%g", key, p,
                      v * scale);
        found = true;
      } else {
        n += snprintf(out + n, outsz - (size_t)n, ":%.*s", (int)len, p);
      }
    }
    p = e;
  }
  if (!found && size > 0 && n >= 0 && (size_t)n < outsz)
    snprintf(out + n, outsz - (size_t)n, ":size=%g", size * scale);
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
    snprintf(out, outsz, "%s", env);
    out[outsz - 1] = '\0';
    return 0;
  }
  // 2. $XDG_CONFIG_HOME/mangobar/style.css
  const char *xdg = getenv("XDG_CONFIG_HOME");
  char path[512];
  if (xdg && *xdg) {
    snprintf(path, sizeof(path), "%s/mangobar/style.css", xdg);
    if (access(path, R_OK) == 0) {
      snprintf(out, outsz, "%s", path);
      out[outsz - 1] = '\0';
      return 0;
    }
  }
  // 3. ~/.config/mangobar/style.css
  const char *home = getenv("HOME");
  if (home && *home) {
    snprintf(path, sizeof(path), "%s/.config/mangobar/style.css", home);
    if (access(path, R_OK) == 0) {
      snprintf(out, outsz, "%s", path);
      out[outsz - 1] = '\0';
      return 0;
    }
  }
  return -1;
}

static Style style_resolve_state_only_impl(const StyleSheet *ss, const char *module,
                               const char *state) {
  Style s = {0};
  if (!state || !state[0])
    return s;
  if (is_custom_module(module))
    for (int i = 0; i < ss->rule_count; i++) {
      const StyleRule *r = &ss->rules[i];
      if (!r->parent[0] && strcmp(r->module, "custom-module") == 0 &&
          strcmp(r->state, state) == 0)
        apply_rule(&s, r);
    }
  for (int i = 0; i < ss->rule_count; i++) {
    const StyleRule *r = &ss->rules[i];
    if (!r->parent[0] && strcmp(r->module, module) == 0 &&
        strcmp(r->state, state) == 0)
      apply_rule(&s, r);
  }
  return s;
}

// Layered resolution: built-in rules first, then the user's on top.
#define LAYERED(ss, CALL)                                                      \
  do {                                                                         \
    if (s_origin >= 0 || !(ss)->has_user)                                      \
      return CALL;                                                             \
    s_origin = 0;                                                              \
    Style lo_ = CALL;                                                          \
    s_origin = 1;                                                              \
    Style hi_ = CALL;                                                          \
    s_origin = -1;                                                             \
    return style_overlay(&lo_, &hi_);                                          \
  } while (0)

Style style_resolve_classes(const StyleSheet *ss, const char *module,
                            const char *const *classes, int count,
                            bool hover) {
  LAYERED(ss, style_resolve_classes_impl(ss, module, classes, count, hover));
}
Style style_resolve_in_container(const StyleSheet *ss, const char *container,
                                 const char *module, const char *state) {
  LAYERED(ss, style_resolve_in_container_impl(ss, container, module, state));
}
Style style_resolve_container_state(const StyleSheet *ss,
                                    const char *container,
                                    const char *state) {
  LAYERED(ss, style_resolve_container_state_impl(ss, container, state));
}
Style style_resolve_star(const StyleSheet *ss, unsigned caps) {
  LAYERED(ss, style_resolve_star_impl(ss, caps));
}
Style style_resolve_box(const StyleSheet *ss, const char *container) {
  LAYERED(ss, style_resolve_box_impl(ss, container));
}
Style style_resolve_module_only(const StyleSheet *ss, const char *module,
                                const char *state) {
  LAYERED(ss, style_resolve_module_only_impl(ss, module, state));
}
Style style_resolve_scoped(const StyleSheet *ss, const char *parent,
                           const char *module, const char *state) {
  LAYERED(ss, style_resolve_scoped_impl(ss, parent, module, state));
}
Style style_resolve_state_only(const StyleSheet *ss, const char *module,
                               const char *state) {
  LAYERED(ss, style_resolve_state_only_impl(ss, module, state));
}
