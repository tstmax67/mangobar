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
  // #tray-item ignores width / min-width (see tray_item_style), so a match()
  // of them there must not switch the width-matching pass on.
  for (int i = 0; i < ss->rule_count; i++)
    if (!ss->rules[i].parent[0] &&
        strcmp(ss->rules[i].module, "tray-item") != 0 &&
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

int style_sheet_load_over(StyleSheet *ss, const char *path) {
  int n0 = ss->rule_count;
  int ret = style_sheet_load(ss, path);
  for (int i = n0; i < ss->rule_count; i++)
    ss->rules[i].user = true;
  if (ss->rule_count > n0)
    ss->has_user = true;
  return ret;
}

int style_sheet_load(StyleSheet *ss, const char *path) {
  g_loaded_file_count = 0;
  char stack[MANGOBAR_MAX_IMPORT_DEPTH][PATH_MAX];
  int ret = style_load_recursive(ss, path, stack, 0);
  match_check_loops(ss);
  return ret;
}
