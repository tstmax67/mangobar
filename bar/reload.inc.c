// ---------- Hot reload ----------
// The config file, the CSS file and everything it @imports are watched with
// inotify (on the containing directories, so editors that save through
// rename keep working). A change, or SIGUSR1, re-parses everything into fresh
// objects; only if all of it parses is the result swapped in. Otherwise the
// running setup is kept and the error is logged.
#define RELOAD_DEBOUNCE_MS 100
#define RELOAD_MAX_NAMES 64
static char g_watch_names[RELOAD_MAX_NAMES][NAME_MAX + 1];
static int g_watch_kinds[RELOAD_MAX_NAMES]; // RELOAD_* bits per name
static int g_watch_name_count;

static void reload_watch_file(const char *path, int kind) {
  char tmp[PATH_MAX];
  snprintf(tmp, sizeof(tmp), "%s", path);
  char *slash = strrchr(tmp, '/');
  const char *dir = ".";
  const char *base = tmp;
  if (slash) {
    *slash = '\0';
    dir = tmp[0] ? tmp : "/";
    base = slash + 1;
  }
  if (!*base || strlen(base) > NAME_MAX)
    return;
  bool known = false;
  for (int i = 0; i < g_watch_name_count; i++)
    if (strcmp(g_watch_names[i], base) == 0) {
      g_watch_kinds[i] |= kind;
      known = true;
    }
  if (!known && g_watch_name_count < RELOAD_MAX_NAMES) {
    g_watch_kinds[g_watch_name_count] = kind;
    snprintf(g_watch_names[g_watch_name_count++], NAME_MAX + 1, "%s", base);
  }
  inotify_add_watch(g_reload_fd, dir,
                    IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE |
                        IN_DELETE);
}

// Build the watch set from the config file and the CSS it loaded. Each
// file is watched under its own directory and, when it is a symlink (dotfile
// managers, nix), under its target's directory too.
static void reload_watch_rebuild(void) {
  if (g_reload_fd >= 0)
    close(g_reload_fd);
  g_reload_fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  g_watch_name_count = 0;
  if (g_reload_fd < 0)
    return;
  const char *files[1 + 32];
  int kinds[1 + 32];
  int n = 0;
  if (g_cfg_file[0]) {
    kinds[n] = RELOAD_CONFIG;
    files[n++] = g_cfg_file;
  }
  for (int i = 0; i < style_loaded_file_count() && n < 33; i++) {
    kinds[n] = RELOAD_STYLE;
    files[n++] = style_loaded_file(i);
  }
  for (int i = 0; i < n; i++) {
    reload_watch_file(files[i], kinds[i]);
    char real[PATH_MAX];
    if (realpath(files[i], real) && strcmp(real, files[i]) != 0)
      reload_watch_file(real, kinds[i]);
  }
}

static void reload_read_events(void) {
  char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
  ssize_t len;
  while ((len = read(g_reload_fd, buf, sizeof(buf))) > 0) {
    for (char *p = buf; p < buf + len;) {
      const struct inotify_event *ev = (const struct inotify_event *)p;
      p += sizeof(*ev) + ev->len;
      if (!ev->len)
        continue;
      for (int i = 0; i < g_watch_name_count; i++) {
        if (strcmp(g_watch_names[i], ev->name) == 0) {
          // Honor "hot-reload-config" / "hot-reload-style" of the running
          // config (first profile).
          const MangoConfig *c = &g_config_set.profiles[0].config;
          int k = g_watch_kinds[i];
          if (!c->hot_reload_config)
            k &= ~RELOAD_CONFIG;
          if (!c->hot_reload_style)
            k &= ~RELOAD_STYLE;
          if (k) {
            g_reload_pend |= k;
            g_reload_at = now_ms() + RELOAD_DEBOUNCE_MS; // restart quiet period
          }
          break;
        }
      }
    }
  }
}

static void reload_signal_handler(int signo) {
  if (signo == SIGUSR2)
    g_layout_sig = 1;
  else
    g_reload_sig = 1;
  if (signal_fd >= 0) {
    uint64_t one = 1;
    ssize_t r = write(signal_fd, &one, sizeof(one));
    (void)r;
  }
}

// css file for a config: -s wins, then the config's "css", then defaults.
static const char *reload_css_file(const MangoConfig *base, char *buf,
                                   size_t sz) {
  if (g_opt_css[0])
    return g_opt_css;
  if (base->css_path[0])
    return base->css_path;
  if (style_find_default_path(buf, sz) == 0)
    return buf;
  return NULL;
}

// Read a whole file into a malloc string; NULL on failure.
static char *read_text_file(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f)
    return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *buf = sz < 0 ? NULL : malloc((size_t)sz + 1);
  if (buf) {
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
  }
  fclose(f);
  return buf;
}

// do_cfg / do_css select what is re-read from disk. Whatever is not re-read
// stays as it is (the running config set, the running sheet).
static void reload_all(bool do_cfg, bool do_css) {
  char err[512];
  MangoConfigSet ns;
  memset(&ns, 0, sizeof(ns));
  ns.default_index = -1;

  // 1. Parse the new config. When it is not re-read, keep the running one
  // instead of building a second copy.
  bool new_cfg = do_cfg && g_cfg_file[0];
  if (new_cfg) {
    char *text = read_text_file(g_cfg_file);
    if (!text) {
      fprintf(stderr, "mangobar: reload: cannot read %s (keeping previous)\n",
              g_cfg_file);
      return;
    }
    int rc = mango_config_set_parse(&ns, text, err, sizeof(err));
    free(text);
    if (rc != 0) {
      fprintf(stderr, "mangobar: reload: config error: %s (keeping previous)\n",
              err);
      return;
    }
    if (ns.count == 0) {
      fprintf(stderr,
              "mangobar: reload: empty configuration (keeping previous)\n");
      mango_config_set_destroy(&ns);
      return;
    }
  }
  const MangoConfigSet *set = new_cfg ? &ns : &g_config_set;

  // 2. Parse the new style sheet, likewise only when it is re-read.
  MangoConfig *base = &set->profiles[0].config;
  StyleSheet nss;
  style_sheet_init(&nss);
  const StyleSheet *sheet = do_css ? &nss : &g_style_sheet;
  ProfileRuntime *nrt = calloc(set->count, sizeof(ProfileRuntime));
  if (!nrt) {
    fprintf(stderr, "mangobar: reload: out of memory (keeping previous)\n");
    goto fail;
  }
  if (do_css) {
    char css_buf[512];
    const char *css_file = reload_css_file(base, css_buf, sizeof(css_buf));
    style_sheet_parse(&nss, default_style_css); // base; the user file overrides
    if (css_file && style_sheet_load_over(&nss, css_file) != 0) {
      fprintf(stderr, "mangobar: reload: cannot load css %s (keeping previous)\n",
              css_file);
      goto fail;
    }
    if (nss.oom) {
      fprintf(stderr, "mangobar: reload: out of memory (keeping previous)\n");
      goto fail;
    }
  }

  // 3. Load the new font.
  char fb[sizeof(g_font_base)], cfont[sizeof(g_cfg_font)];
  font_spec_from_config(base->font, cfont, sizeof(cfont));
  snprintf(fb, sizeof(fb), "%s", style_font_string(sheet, cfont));
  BarFont *nf = bar_font_load(fb);
  if (!nf) {
    snprintf(fb, sizeof(fb), "%s", cfont);
    nf = bar_font_load(fb);
  }
  if (!nf) {
    fprintf(stderr, "mangobar: reload: failed to load font (keeping previous)\n");
    goto fail;
  }

  // 4. Everything parsed: swap it in.
  tooltip_hide();
  panel_close();
  if (popup.open)
    menu_close();

  MangoConfigSet old_set = g_config_set;
  ProfileRuntime *old_rt = g_runtimes;
  BarFont *old_font = font;

  // Keep the last output of unchanged custom modules so they do not blank
  // out until their command has run again.
  for (size_t i = 0; new_cfg && i < ns.count && i < old_set.count; i++) {
    MangoConfig *nc = &ns.profiles[i].config;
    const MangoConfig *oc = &old_set.profiles[i].config;
    for (int j = 0; j < nc->custom_count; j++)
      for (int k = 0; k < oc->custom_count; k++)
        if (!strcmp(nc->customs[j].name, oc->customs[k].name) &&
            !strcmp(nc->customs[j].exec, oc->customs[k].exec)) {
          snprintf(nc->customs[j].output, sizeof(nc->customs[j].output), "%s",
                   oc->customs[k].output);
          break;
        }
  }

  if (new_cfg)
    g_config_set = ns;
  for (size_t i = 0; i < g_config_set.count; i++)
    profile_custom_force_refresh(&g_config_set.profiles[i]);
  g_runtimes = nrt;
  if (do_css) {
    style_sheet_destroy(&g_style_sheet);
    g_style_sheet = nss; // takes over the arrays
  }
  g_cfg_ptr = &g_config_set.profiles[0].config;
  g_draw_font = NULL;
  font_cache_reset();
  font = nf;
  snprintf(g_font_base, sizeof(g_font_base), "%s", fb);
  snprintf(g_cfg_font, sizeof(g_cfg_font), "%s", cfont);
  init_runtimes();
  bar_font_free(old_font);

  // Custom module signals are indexed by profile; rebuild the map. Handlers
  // of signals no longer used stay installed (default action would kill us).
  custom_signal_count = 0;
  memset((void *)custom_signal_dirty, 0, sizeof(custom_signal_dirty));
  register_custom_signals();

  // 5. Re-attach every bar to its (new) profile. The old profile and runtime
  // are still alive here, so geometry can be compared.
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    MangoConfigProfile *op = bar->profile;
    ProfileRuntime *ort = bar->rt;
    MangoConfigProfile *np = NULL;
    MangoConfigMatch mt = bar->name
        ? mango_config_set_match(&g_config_set, bar->name, &np)
        : MANGO_CONFIG_NO_MATCH;
    memset(bar->alt_on, 0, sizeof(bar->alt_on));
    hover_text_reset(bar);
    bar->hover_module[0] = '\0';
    bar->tray_hotspot_count = 0;
    bar->hotspot_count = 0;
    if (mt == MANGO_CONFIG_MATCH_ENABLED && np) {
      ProfileRuntime *rt = &g_runtimes[np - g_config_set.profiles];
      bool same_geom = bar->active && op && ort &&
          ort->bar_h == rt->bar_h && ort->bar_top == rt->bar_top &&
          op->config.layer == np->config.layer &&
          op->config.buffer_scale == np->config.buffer_scale;
      bar->profile = np;
      bar->rt = rt;
      if (bar->active && !same_geom)
        bar_destroy_surface(bar);
      if (!bar->active) {
        bar_create_surface(bar);
      } else {
        if (op->config.tag_count != np->config.tag_count)
          bar->tag_count = np->config.tag_count;
        bar_clear_slots(bar);
        memset(&bar->anim, 0, sizeof(bar->anim));
        bar->paint_all = true;
        bar->redraw = true;
      }
    } else {
      if (bar->active)
        bar_destroy_surface(bar);
      bar->profile = NULL;
      bar->rt = NULL;
    }
  }

  if (new_cfg)
    mango_config_set_destroy(&old_set);
  free(old_rt);

  // Re-sample polled modules against the new config and watch the new files.
  sys_refresh = true;
  reload_watch_rebuild();
  fprintf(stderr, "mangobar: reloaded%s%s\n", do_cfg ? " config" : "",
          do_css ? " style" : "");
  return;

fail:
  style_sheet_destroy(&nss);
  free(nrt);
  mango_config_set_destroy(&ns);
  // The CSS loader may have replaced the watched-file list; restore it.
  reload_watch_rebuild();
}

static void reload_tick(void) {
  if (g_reload_at && now_ms() >= g_reload_at) {
    g_reload_at = 0;
    int pend = g_reload_pend;
    g_reload_pend = 0;
    if (pend)
      reload_all(pend & RELOAD_CONFIG, pend & RELOAD_STYLE);
  }
}

// Start watching after the initial load. css_file is what main() loaded (or
// NULL for the built-in style).
static void reload_init(const char *css_file) {
  (void)css_file; // the loaded file list was recorded by the style loader
  reload_watch_rebuild();
  struct sigaction sa;
  memset(&sa, 0, sizeof(sa));
  sa.sa_handler = reload_signal_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART;
  sigaction(SIGUSR1, &sa, NULL);
  sigaction(SIGUSR2, &sa, NULL);
}
