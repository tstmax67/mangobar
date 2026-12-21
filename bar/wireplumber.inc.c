// ---------- WirePlumber (native API) ----------

static void wpa_notify(void) {
  if (wpa_event_fd >= 0) {
    uint64_t one = 1;
    ssize_t wr = write(wpa_event_fd, &one, sizeof(one));
    (void)wr;
  }
}

static gboolean wpa_get_volume(guint id, double *vol, gboolean *mute) {
  GVariant *v = NULL;
  *vol = 0;
  *mute = FALSE;
  g_signal_emit_by_name(wpa_mixer, "get-volume", id, &v);
  if (!v)
    return FALSE;
  g_variant_lookup(v, "volume", "d", vol);
  g_variant_lookup(v, "mute", "b", mute);
  g_variant_unref(v);
  return TRUE;
}

// Map a port/route name or a device form-factor/icon-name to a WPA_KIND_*.
// e.g. "analog-output-headphones", "headset-output", "audio-headphones",
// "speaker-output", "analog-output-speaker", "headphone", "hifi".
static int wpa_classify(const char *s) {
  if (!s || !*s)
    return WPA_KIND_OTHER;
  if (strcasestr(s, "headphone") || strcasestr(s, "headset") ||
      strcasestr(s, "earphone") || strcasestr(s, "earbud") ||
      strcasestr(s, "hands-free") || strcasestr(s, "handsfree"))
    return WPA_KIND_HEADPHONE;
  if (strcasestr(s, "speaker") || strcasestr(s, "hifi"))
    return WPA_KIND_SPEAKER;
  return WPA_KIND_OTHER;
}

// The active output port of the sink's device (what `audio.nu`-style port
// switching changes): look up the node's device, read its "Route" param and
// pick the entry whose "device" index is the node's card.profile.device.
static int wpa_route_kind(WpPipewireObject *node) {
  const char *dev_s = wp_pipewire_object_get_property(node, "device.id");
  const char *cpd_s = wp_pipewire_object_get_property(node, "card.profile.device");
  if (!dev_s || !cpd_s)
    return WPA_KIND_OTHER;
  guint dev_id = (guint)strtoul(dev_s, NULL, 10);
  gint32 cpd = (gint32)strtol(cpd_s, NULL, 10);
  WpDevice *dev = wp_object_manager_lookup(
      wpa_om, WP_TYPE_DEVICE, WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u",
      dev_id, NULL);
  if (!dev)
    return WPA_KIND_OTHER;
  int kind = WPA_KIND_OTHER;
  WpIterator *it = wp_pipewire_object_enum_params_sync(
      WP_PIPEWIRE_OBJECT(dev), "Route", NULL);
  if (it) {
    GValue v = G_VALUE_INIT;
    while (wp_iterator_next(it, &v)) {
      WpSpaPod *pod = g_value_get_boxed(&v);
      const char *idn = NULL, *name = NULL;
      gint32 d = -1;
      if (pod && wp_spa_pod_get_object(pod, &idn, "device", "i", &d, "name",
                                       "s", &name, NULL) &&
          d == cpd && name && !strcasestr(name, "input")) {
        int k = wpa_classify(name);
        if (k != WPA_KIND_OTHER)
          kind = k;
      }
      g_value_unset(&v);
    }
    wp_iterator_unref(it);
  }
  g_object_unref(dev);
  return kind;
}

// Flag the module as disconnected/unavailable and wake the main loop.
static void wpa_set_unavailable(void) {
  atomic_store(&wpa_pct, -1);
  atomic_store(&wpa_muted, -1);
  atomic_store(&wpa_sink_bt, 0);
  atomic_store(&wpa_sink_kind, WPA_KIND_OTHER);
  atomic_store(&wpa_available, false);
  atomic_store(&wpa_dirty, true);
  wpa_notify();
}

static void wpa_schedule_recover(void);

// Re-read the default sink's volume, mute state, bluetooth-ness and device
// class (headphone/speaker).
static void wpa_refresh(void) {
  if (!wpa_mixer || !wpa_defnodes)
    return;
  guint id = G_MAXUINT32;
  g_signal_emit_by_name(wpa_defnodes, "get-default-node", "Audio/Sink", &id);
  double vol;
  gboolean mute;
  if (id == 0 || id == G_MAXUINT32 || !wpa_get_volume(id, &vol, &mute)) {
    // No default sink (or its volume is unreadable): report "disconnected".
    wpa_node_id = G_MAXUINT32;
    wpa_set_unavailable();
    // WirePlumber may have restarted without the PipeWire connection ever
    // dropping, so nothing else would wake us up again: keep retrying.
    wpa_schedule_recover();
    return;
  }
  wpa_node_id = id;
  wpa_recover_tries = 0;
  int bt = 0, kind = WPA_KIND_OTHER;
  WpNode *node = wp_object_manager_lookup(
      wpa_om, WP_TYPE_NODE, WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u", id,
      NULL);
  if (node) {
    WpPipewireObject *po = WP_PIPEWIRE_OBJECT(node);
    const char *api = wp_pipewire_object_get_property(po, "device.api");
    const char *name = wp_pipewire_object_get_property(po, "node.name");
    if ((api && strstr(api, "bluez")) || (name && strstr(name, "bluez")))
      bt = 1;
    // Active port first (headphone jack vs speaker on the same sink), then
    // the device's form factor / icon name.
    kind = wpa_route_kind(po);
    if (kind == WPA_KIND_OTHER)
      kind = wpa_classify(wp_pipewire_object_get_property(po, "device.form-factor"));
    if (kind == WPA_KIND_OTHER)
      kind = wpa_classify(wp_pipewire_object_get_property(po, "device.icon-name"));
    g_object_unref(node);
  }
  int pct = (int)lround(vol * 100.0);
  atomic_store(&wpa_pct, pct < 0 ? 0 : pct);
  atomic_store(&wpa_muted, mute ? 1 : 0);
  atomic_store(&wpa_sink_bt, bt);
  atomic_store(&wpa_sink_kind, kind);
  atomic_store(&wpa_available, true);
  atomic_store(&wpa_dirty, true);
  IPC_LOG("[wireplumber] sink pct=%d muted=%d bt=%d kind=%d\n", pct, (int)mute,
          bt, kind);
  wpa_notify();
}

static void wpa_changed_cb(gpointer obj, guint id, gpointer data) {
  wpa_refresh();
}

static void wpa_om_changed_cb(WpObjectManager *om, gpointer data) {
  wpa_refresh();
}

// A device's active route (e.g. headphones plugged in) changed.
static void wpa_params_changed_cb(WpPipewireObject *obj, const gchar *id,
                                  gpointer data) {
  if (id && strcmp(id, "Route") == 0)
    wpa_refresh();
}

static void wpa_object_added_cb(WpObjectManager *om, gpointer obj,
                                gpointer data) {
  if (WP_IS_DEVICE(obj))
    g_signal_connect(obj, "params-changed", G_CALLBACK(wpa_params_changed_cb),
                     NULL);
}

static void wpa_activated_cb(GObject *o, GAsyncResult *res, gpointer data) {
  GError *err = NULL;
  if (!wp_object_activate_finish(WP_OBJECT(o), res, &err)) {
    IPC_LOG("[wireplumber] activate failed: %s\n", err ? err->message : "?");
    g_clear_error(&err);
    wpa_schedule_recover();
    return;
  }
  if (--wpa_pending > 0)
    return;
  g_signal_connect(wpa_mixer, "changed", G_CALLBACK(wpa_changed_cb), NULL);
  g_signal_connect(wpa_defnodes, "changed", G_CALLBACK(wpa_changed_cb), NULL);
  g_signal_connect(wpa_om, "objects-changed", G_CALLBACK(wpa_om_changed_cb),
                   NULL);
  g_signal_connect(wpa_om, "object-added", G_CALLBACK(wpa_object_added_cb),
                   NULL);
  wp_core_install_object_manager(wpa_core, wpa_om);
  wpa_refresh();
}

static void wpa_loaded_cb(GObject *o, GAsyncResult *res, gpointer data) {
  GError *err = NULL;
  if (!wp_core_load_component_finish(WP_CORE(o), res, &err)) {
    IPC_LOG("[wireplumber] load failed: %s\n", err ? err->message : "?");
    g_clear_error(&err);
    wpa_schedule_recover();
    return;
  }
  if (--wpa_pending > 0)
    return;
  wpa_mixer = wp_plugin_find(wpa_core, "mixer-api");
  wpa_defnodes = wp_plugin_find(wpa_core, "default-nodes-api");
  if (!wpa_mixer || !wpa_defnodes) {
    wpa_schedule_recover();
    return;
  }
  g_object_set(wpa_mixer, "scale", 1, NULL); // cubic, like wpctl/pavucontrol
  wpa_pending = 2;
  wp_object_activate(WP_OBJECT(wpa_mixer), WP_PLUGIN_FEATURE_ENABLED, NULL,
                     wpa_activated_cb, NULL);
  wp_object_activate(WP_OBJECT(wpa_defnodes), WP_PLUGIN_FEATURE_ENABLED, NULL,
                     wpa_activated_cb, NULL);
}

static void wpa_setup(void);
static void wpa_teardown(void);

// Timeouts must be attached to wpa_ctx: g_timeout_add_seconds() would use the
// default main context, which nothing iterates, so they would never fire.
static guint wpa_add_timeout(guint ms, GSourceFunc fn) {
  GSource *src = g_timeout_source_new(ms);
  g_source_set_callback(src, fn, NULL, NULL);
  guint id = g_source_attach(src, wpa_ctx);
  g_source_unref(src);
  return id;
}

static gboolean wpa_reconnect_cb(gpointer data) {
  wpa_reconnect_src = 0;
  wpa_teardown();
  wpa_setup();
  return G_SOURCE_REMOVE;
}

static void wpa_schedule_reconnect(guint ms) {
  if (!wpa_reconnect_src)
    wpa_reconnect_src = wpa_add_timeout(ms, wpa_reconnect_cb);
}

// While there is no default sink: re-read every second, and rebuild the whole
// connection after a few failed tries (the plugins can be left bound to
// objects that died with the old WirePlumber).
static gboolean wpa_recover_cb(gpointer data) {
  wpa_recover_src = 0;
  if (atomic_load(&wpa_available)) {
    wpa_recover_tries = 0;
    return G_SOURCE_REMOVE;
  }
  if (++wpa_recover_tries >= 5) {
    wpa_recover_tries = 0;
    IPC_LOG("[wireplumber] no default sink, reconnecting\n");
    if (!wpa_reconnect_src)
      wpa_reconnect_cb(NULL);
    return G_SOURCE_REMOVE;
  }
  wpa_refresh(); // re-arms itself while still unavailable
  if (!atomic_load(&wpa_available))
    wpa_schedule_recover();
  return G_SOURCE_REMOVE;
}

static void wpa_schedule_recover(void) {
  if (!wpa_recover_src)
    wpa_recover_src = wpa_add_timeout(1000, wpa_recover_cb);
}

static void wpa_connected_cb(WpCore *core, gpointer data) {
  wpa_pending = 2;
  wp_core_load_component(core, "libwireplumber-module-default-nodes-api",
                         "module", NULL, "default-nodes-api", NULL,
                         wpa_loaded_cb, NULL);
  wp_core_load_component(core, "libwireplumber-module-mixer-api", "module",
                         NULL, "mixer-api", NULL, wpa_loaded_cb, NULL);
}

// Server went away (restart): drop everything and retry shortly.
static void wpa_disconnected_cb(WpCore *core, gpointer data) {
  IPC_LOG("[wireplumber] disconnected\n");
  wpa_set_unavailable();
  wpa_schedule_reconnect(2000);
}

static void wpa_setup(void) {
  wpa_core = wp_core_new(wpa_ctx, NULL, NULL);
  wpa_om = wp_object_manager_new();
  wp_object_manager_add_interest(wpa_om, WP_TYPE_NODE,
                                 WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY,
                                 "media.class", "=s", "Audio/Sink", NULL);
  // Devices are tracked for their "Route" param (active port: headphones vs
  // speaker), which needs the full pipewire-object features.
  wp_object_manager_add_interest(wpa_om, WP_TYPE_DEVICE, NULL);
  // The "default" metadata object holds default.configured.audio.sink, which
  // "@switch" writes to make a newly selected sink the default.
  wp_object_manager_add_interest(wpa_om, WP_TYPE_METADATA,
                                 WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY,
                                 "metadata.name", "=s", "default", NULL);
  wp_object_manager_request_object_features(
      wpa_om, WP_TYPE_GLOBAL_PROXY, WP_PIPEWIRE_OBJECT_FEATURES_MINIMAL);
  wp_object_manager_request_object_features(
      wpa_om, WP_TYPE_DEVICE, WP_PIPEWIRE_OBJECT_FEATURES_ALL);
  wp_object_manager_request_object_features(wpa_om, WP_TYPE_METADATA,
                                            WP_OBJECT_FEATURES_ALL);
  g_signal_connect(wpa_core, "connected", G_CALLBACK(wpa_connected_cb), NULL);
  g_signal_connect(wpa_core, "disconnected", G_CALLBACK(wpa_disconnected_cb),
                   NULL);
  if (!wp_core_connect(wpa_core))
    wpa_schedule_reconnect(2000);
}

static void wpa_teardown(void) {
  if (wpa_core) {
    g_signal_handlers_disconnect_by_data(wpa_core, NULL);
    wp_core_disconnect(wpa_core);
  }
  g_clear_object(&wpa_mixer);
  g_clear_object(&wpa_defnodes);
  g_clear_object(&wpa_om);
  g_clear_object(&wpa_core);
  wpa_node_id = G_MAXUINT32;
  wpa_pending = 0;
}

static void *wpa_thread_fn(void *arg) {
  g_main_context_push_thread_default(wpa_ctx);
  wpa_setup();
  g_main_loop_run(wpa_loop);
  wpa_teardown();
  g_main_context_pop_thread_default(wpa_ctx);
  return NULL;
}

typedef struct {
  int direction; // +1 = up, -1 = down
  double step;
  double max_pct;
} WpaScrollRequest;

// Runs on wpa_thread.
static gboolean wpa_scroll_cb(gpointer data) {
  WpaScrollRequest *req = data;
  double vol;
  gboolean mute;
  if (wpa_mixer && wpa_node_id != G_MAXUINT32 &&
      wpa_get_volume(wpa_node_id, &vol, &mute)) {
    double next = vol + req->direction * req->step / 100.0;
    double max = req->max_pct / 100.0;
    if (next > max)
      next = max < vol ? vol : max; // never force the volume down on "up"
    if (next < 0.0)
      next = 0.0;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "volume", g_variant_new_double(next));
    gboolean ok = FALSE;
    g_signal_emit_by_name(wpa_mixer, "set-volume", wpa_node_id,
                          g_variant_builder_end(&b), &ok);
  }
  g_free(req);
  return G_SOURCE_REMOVE;
}

static void adjust_wireplumber_scroll(Bar *bar, int direction) {
  if (!bar || !bar->profile || !wpa_ctx)
    return;
  g_cfg_ptr = &bar->profile->config;
  WpaScrollRequest *req = g_new0(WpaScrollRequest, 1);
  req->direction = direction;
  req->step = g_cfg.wireplumber_scroll_step;
  req->max_pct = g_cfg.wireplumber_max;
  if (req->step <= 0.0 || !isfinite(req->step) || !isfinite(req->max_pct)) {
    g_free(req);
    return;
  }
  g_main_context_invoke(wpa_ctx, wpa_scroll_cb, req);
}

// Runs on wpa_thread: flip the default sink's mute state.
static gboolean wpa_mute_cb(gpointer data) {
  double vol;
  gboolean mute;
  if (wpa_mixer && wpa_node_id != G_MAXUINT32 &&
      wpa_get_volume(wpa_node_id, &vol, &mute)) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "mute", g_variant_new_boolean(!mute));
    gboolean ok = FALSE;
    g_signal_emit_by_name(wpa_mixer, "set-volume", wpa_node_id,
                          g_variant_builder_end(&b), &ok);
  }
  return G_SOURCE_REMOVE;
}

// "@mute" click action: toggle mute of the default sink.
static void toggle_wireplumber_mute(void) {
  if (wpa_ctx)
    g_main_context_invoke(wpa_ctx, wpa_mute_cb, NULL);
}

// ---- "@switch": cycle the default output (sink + port) ----
//
// Same behaviour as a `cycle-audio-sink` script: walk every available output
// port of every Audio/Sink node (in node order) and select the one after the
// active port, wrapping around. The port is selected through the device's
// "Route" param (saved, so it survives restarts) and the sink is made the
// default by writing default.configured.audio.sink in the "default" metadata.

#define WPA_SWITCH_MAX 64
#define SPA_DIRECTION_OUTPUT 1
#define SPA_AVAILABLE_NO 1

typedef struct {
  guint node_id;
  char node_name[256];
  guint dev_id;      // G_MAXUINT32: the sink has no device (virtual sink)
  gint32 route_index; // -1: no route to select, only the default changes
  gint32 route_device;
  char port_desc[128];
  char dev_desc[128];
  bool active;
} WpaSwitchTarget;

static gint wpa_switch_node_cmp(gconstpointer a, gconstpointer b) {
  guint32 ia = wp_proxy_get_bound_id(WP_PROXY(*(WpNode *const *)a));
  guint32 ib = wp_proxy_get_bound_id(WP_PROXY(*(WpNode *const *)b));
  return ia < ib ? -1 : ia > ib;
}

// Whether an SPA array pod contains the given int. Array elements come out of
// the iterator as plain ints or as pods depending on the version, so accept
// both. *parsed tells whether any element could be read at all.
static bool wpa_pod_array_has_int(WpSpaPod *arr, gint32 want, bool *parsed) {
  bool found = false;
  *parsed = false;
  if (!arr)
    return false;
  WpIterator *it = wp_spa_pod_new_iterator(arr);
  GValue v = G_VALUE_INIT;
  while (it && !found && wp_iterator_next(it, &v)) {
    gint32 n = 0;
    bool got = false;
    if (G_VALUE_HOLDS(&v, WP_TYPE_SPA_POD)) {
      WpSpaPod *e = g_value_get_boxed(&v);
      got = e && wp_spa_pod_get_int(e, &n);
    } else if (G_VALUE_HOLDS_INT(&v)) {
      n = g_value_get_int(&v);
      got = true;
    } else if (G_VALUE_HOLDS_UINT(&v)) {
      n = (gint32)g_value_get_uint(&v);
      got = true;
    }
    if (got) {
      *parsed = true;
      if (n == want)
        found = true;
    }
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  return found;
}

// Index of the device's active "Route" for card device `cpd` (output only).
static gint32 wpa_dev_active_route(WpDevice *dev, gint32 cpd) {
  gint32 idx = -1;
  WpIterator *it =
      wp_pipewire_object_enum_params_sync(WP_PIPEWIRE_OBJECT(dev), "Route", NULL);
  GValue v = G_VALUE_INIT;
  while (it && wp_iterator_next(it, &v)) {
    WpSpaPod *pod = g_value_get_boxed(&v);
    WpSpaPod *dir_pod = NULL;
    gint32 i = -1, d = -1;
    guint32 dir = 0;
    if (pod && wp_spa_pod_get_object(pod, NULL, "index", "i", &i, "device", "i",
                                     &d, "direction", "P", &dir_pod, NULL)) {
      if (dir_pod && wp_spa_pod_get_id(dir_pod, &dir) &&
          dir == SPA_DIRECTION_OUTPUT && d == cpd)
        idx = i;
    }
    g_clear_pointer(&dir_pod, wp_spa_pod_unref);
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  return idx;
}

// Index of the device's active profile, -1 when unknown.
static gint32 wpa_dev_profile_index(WpDevice *dev) {
  gint32 idx = -1;
  WpIterator *it = wp_pipewire_object_enum_params_sync(WP_PIPEWIRE_OBJECT(dev),
                                                       "Profile", NULL);
  GValue v = G_VALUE_INIT;
  while (it && idx < 0 && wp_iterator_next(it, &v)) {
    WpSpaPod *pod = g_value_get_boxed(&v);
    gint32 i = -1;
    if (pod && wp_spa_pod_get_object(pod, NULL, "index", "i", &i, NULL))
      idx = i;
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  return idx;
}

// Append the selectable (node, port) pairs of one sink node.
static void wpa_switch_collect(WpNode *node, WpaSwitchTarget *t, int *n) {
  WpPipewireObject *po = WP_PIPEWIRE_OBJECT(node);
  const char *name = wp_pipewire_object_get_property(po, "node.name");
  const char *dev_s = wp_pipewire_object_get_property(po, "device.id");
  const char *cpd_s = wp_pipewire_object_get_property(po, "card.profile.device");
  guint node_id = wp_proxy_get_bound_id(WP_PROXY(node));
  if (!name || *n >= WPA_SWITCH_MAX)
    return;

  WpDevice *dev = NULL;
  gint32 cpd = cpd_s ? (gint32)strtol(cpd_s, NULL, 10) : -1;
  guint dev_id = G_MAXUINT32;
  if (dev_s && cpd_s) {
    dev_id = (guint)strtoul(dev_s, NULL, 10);
    dev = wp_object_manager_lookup(wpa_om, WP_TYPE_DEVICE,
                                   WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id",
                                   "=u", dev_id, NULL);
  }

  int first = *n;
  if (dev) {
    const char *dd = wp_pipewire_object_get_property(WP_PIPEWIRE_OBJECT(dev),
                                                     "device.description");
    gint32 prof = wpa_dev_profile_index(dev);
    gint32 cur = wpa_dev_active_route(dev, cpd);
    WpIterator *it = wp_pipewire_object_enum_params_sync(
        WP_PIPEWIRE_OBJECT(dev), "EnumRoute", NULL);
    GValue v = G_VALUE_INIT;
    while (it && wp_iterator_next(it, &v) && *n < WPA_SWITCH_MAX) {
      WpSpaPod *pod = g_value_get_boxed(&v);
      WpSpaPod *dir_pod = NULL, *av_pod = NULL, *devs = NULL, *profs = NULL;
      gint32 i = -1;
      const char *desc = NULL;
      if (pod && wp_spa_pod_get_object(pod, NULL, "index", "i", &i, "direction",
                                       "P", &dir_pod, "available", "P",
                                       &av_pod, "devices", "P", &devs,
                                       "profiles", "P", &profs, "description",
                                       "s", &desc, NULL)) {
        guint32 dir = 0, av = 0;
        bool ok = dir_pod && wp_spa_pod_get_id(dir_pod, &dir) &&
                  dir == SPA_DIRECTION_OUTPUT;
        if (ok && av_pod && wp_spa_pod_get_id(av_pod, &av) &&
            av == SPA_AVAILABLE_NO)
          ok = false;
        bool parsed = false;
        if (ok && !wpa_pod_array_has_int(devs, cpd, &parsed) && parsed)
          ok = false;
        if (ok && prof >= 0 && !wpa_pod_array_has_int(profs, prof, &parsed) &&
            parsed)
          ok = false;
        if (ok) {
          WpaSwitchTarget *x = &t[(*n)++];
          memset(x, 0, sizeof(*x));
          x->node_id = node_id;
          x->dev_id = dev_id;
          x->route_index = i;
          x->route_device = cpd;
          x->active = (node_id == wpa_node_id && i == cur);
          snprintf(x->node_name, sizeof(x->node_name), "%s", name);
          snprintf(x->port_desc, sizeof(x->port_desc), "%s", desc ? desc : "");
          snprintf(x->dev_desc, sizeof(x->dev_desc), "%s", dd ? dd : "");
        }
      }
      g_clear_pointer(&dir_pod, wp_spa_pod_unref);
      g_clear_pointer(&av_pod, wp_spa_pod_unref);
      g_clear_pointer(&devs, wp_spa_pod_unref);
      g_clear_pointer(&profs, wp_spa_pod_unref);
      g_value_unset(&v);
    }
    if (it)
      wp_iterator_unref(it);
    g_object_unref(dev);
  }

  // Sink without any selectable port (virtual sink, or no device): it still
  // counts as one entry, only the default changes.
  if (*n == first && *n < WPA_SWITCH_MAX) {
    const char *nd = wp_pipewire_object_get_property(po, "node.description");
    WpaSwitchTarget *x = &t[(*n)++];
    memset(x, 0, sizeof(*x));
    x->node_id = node_id;
    x->dev_id = G_MAXUINT32;
    x->route_index = -1;
    x->route_device = -1;
    x->active = (node_id == wpa_node_id);
    snprintf(x->node_name, sizeof(x->node_name), "%s", name);
    snprintf(x->dev_desc, sizeof(x->dev_desc), "%s", nd ? nd : name);
  }
}

// Runs on wpa_thread.
static gboolean wpa_switch_cb(gpointer data) {
  if (!wpa_om)
    return G_SOURCE_REMOVE;

  GPtrArray *nodes = g_ptr_array_new_with_free_func(g_object_unref);
  WpIterator *it =
      wp_object_manager_new_filtered_iterator(wpa_om, WP_TYPE_NODE, NULL);
  GValue v = G_VALUE_INIT;
  while (it && wp_iterator_next(it, &v)) {
    gpointer o = g_value_get_object(&v);
    if (o)
      g_ptr_array_add(nodes, g_object_ref(o));
    g_value_unset(&v);
  }
  if (it)
    wp_iterator_unref(it);
  g_ptr_array_sort(nodes, wpa_switch_node_cmp);

  WpaSwitchTarget *t = g_new0(WpaSwitchTarget, WPA_SWITCH_MAX);
  int n = 0;
  for (guint i = 0; i < nodes->len; i++)
    wpa_switch_collect(g_ptr_array_index(nodes, i), t, &n);
  g_ptr_array_free(nodes, TRUE);

  if (n < 2) {
    IPC_LOG("[switch] nothing to switch to (%d output)\n", n);
    g_free(t);
    return G_SOURCE_REMOVE;
  }

  int cur = -1;
  for (int i = 0; i < n && cur < 0; i++)
    if (t[i].active)
      cur = i;
  for (int i = 0; i < n && cur < 0; i++) // active port unknown: same sink
    if (t[i].node_id == wpa_node_id)
      cur = i;
  const WpaSwitchTarget *next = &t[(cur + 1) % n]; // cur == -1 -> first

  if (next->route_index >= 0) {
    WpDevice *dev = wp_object_manager_lookup(
        wpa_om, WP_TYPE_DEVICE, WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u",
        next->dev_id, NULL);
    if (dev) {
      WpSpaPod *pod = wp_spa_pod_new_object(
          "Spa:Pod:Object:Param:Route", "Route", "index", "i",
          next->route_index, "device", "i", next->route_device, "save", "b",
          TRUE, NULL);
      wp_pipewire_object_set_param(WP_PIPEWIRE_OBJECT(dev), "Route", 0, pod);
      g_object_unref(dev);
    }
  }

  WpMetadata *md = wp_object_manager_lookup(
      wpa_om, WP_TYPE_METADATA, WP_CONSTRAINT_TYPE_PW_GLOBAL_PROPERTY,
      "metadata.name", "=s", "default", NULL);
  if (md) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", next->node_name);
    char *json = cJSON_PrintUnformatted(o);
    if (json)
      wp_metadata_set(md, 0, "default.configured.audio.sink",
                      "Spa:String:JSON", json);
    cJSON_free(json);
    cJSON_Delete(o);
    g_object_unref(md);
  }
  IPC_LOG("[switch] output -> '%s' on '%s' (%s)\n", next->port_desc,
          next->dev_desc, next->node_name);
  g_free(t);
  return G_SOURCE_REMOVE;
}

// "@switch" click action: cycle the default audio output.
static void switch_wireplumber_output(void) {
  if (wpa_ctx)
    g_main_context_invoke(wpa_ctx, wpa_switch_cb, NULL);
}

// Start the WirePlumber client thread (called once).
static void wpa_init(void) {
  if (wpa_ctx)
    return;
  wp_init(WP_INIT_PIPEWIRE);
  wpa_event_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  wpa_ctx = g_main_context_new();
  wpa_loop = g_main_loop_new(wpa_ctx, FALSE);
  pthread_attr_t wpa_attr;
  pthread_attr_init(&wpa_attr);
  pthread_attr_setstacksize(&wpa_attr, 512 * 1024); // default is 8 MB virtual
  wpa_thread_started =
      pthread_create(&wpa_thread, &wpa_attr, wpa_thread_fn, NULL) == 0;
  pthread_attr_destroy(&wpa_attr);
}

static void update_wireplumber() {
  if (!(g_used & USE_VOLUME))
    return;
  int pct = atomic_load(&wpa_pct);
  int muted = atomic_load(&wpa_muted);
  bool avail = atomic_load(&wpa_available);
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    // WirePlumber not ready yet: keep 0% until the first sink event arrives.
    bar->wireplumber_pct = pct >= 0 ? pct : 0;
    bar->wireplumber_available = avail;
    bar->wireplumber_muted = avail && muted == 1;
    bar->wireplumber_bt = avail && atomic_load(&wpa_sink_bt);
    bar->wireplumber_kind = atomic_load(&wpa_sink_kind);
  }
}
