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
