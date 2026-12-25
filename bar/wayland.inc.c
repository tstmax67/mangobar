static void layer_surface_configure(void *data,
                                    struct zwlr_layer_surface_v1 *surface,
                                    uint32_t serial, uint32_t w, uint32_t h) {
  Bar *bar = data;
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  if (bar->configured && w == bar->logical_w && h == bar->logical_h)
    return;
  bar->logical_w = w;
  bar->logical_h = h;
  bar->width = w * (uint32_t)bar->scale;
  bar->height = h * (uint32_t)bar->scale;
  bar->stride = bar->width * 4;
  bar->bufsize = bar->stride * bar->height;
  bar->configured = true;
  draw_bar(bar);
}

static void layer_surface_closed(void *data,
                                 struct zwlr_layer_surface_v1 *surface) {
  // The surface can be closed on TTY switches without the compositor
  // exiting, so only socket failures end the event loop.
  IPC_LOG("[wl] layer surface closed\n");
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_configure,
    .closed = layer_surface_closed,
};

static void wl_output_geometry(void *data, struct wl_output *output, int32_t x,
                               int32_t y, int32_t phys_w, int32_t phys_h,
                               int32_t subpixel, const char *make,
                               const char *model, int32_t transform) {
}

static void wl_output_mode(void *data, struct wl_output *output,
                           uint32_t flags, int32_t width, int32_t height,
                           int32_t refresh) {
}

static void wl_output_done(void *data, struct wl_output *output) {
}

static void wl_output_scale(void *data, struct wl_output *output,
                            int32_t factor) {
  Bar *bar = data;
  bar->wl_scale = factor > 0 ? factor : 1;
  int bscale = bar->profile ? bar->profile->config.buffer_scale : 1;
  if (bscale < 1)
    bscale = 1;
  int scale = bar->wl_scale * bscale;
  if (scale == bar->scale)
    return;
  bar->scale = scale;
  if (bar->configured) {
    bar->width = bar->logical_w * (uint32_t)scale;
    bar->height = bar->logical_h * (uint32_t)scale;
    bar->stride = bar->width * 4;
    bar->bufsize = bar->stride * bar->height;
    draw_bar(bar);
  }
}

static const struct wl_output_listener wl_output_listener = {
    .geometry = wl_output_geometry,
    .mode = wl_output_mode,
    .done = wl_output_done,
    .scale = wl_output_scale,
};

// Force a profile's custom modules to run on the next refresh.
static void profile_custom_force_refresh(MangoConfigProfile *profile);

// Destroy the layer surface for a bar, if any.
static void bar_destroy_surface(Bar *bar) {
  if (touch_state.surface == bar->wl_surface)
    touch_state_reset();
  bar_clear_slots(bar);
  bar_free_layers(bar);
  bar_free_buffers(bar);
  bar->dirty.n = 0;
  bar->commit_pending = false;
  if (bar->frame_cb) {
    wl_callback_destroy(bar->frame_cb);
    bar->frame_cb = NULL;
  }
  memset(&bar->anim, 0, sizeof(bar->anim));
  if (bar->layer_surface) {
    zwlr_layer_surface_v1_destroy(bar->layer_surface);
    bar->layer_surface = NULL;
  }
  if (bar->wl_surface) {
    wl_surface_destroy(bar->wl_surface);
    bar->wl_surface = NULL;
  }
  bar->configured = false;
  bar->active = false;
}

// Create the layer surface for a bar after its profile has been matched.
static void bar_create_surface(Bar *bar) {
  const MangoConfig *cfg = &bar->profile->config;
  ProfileRuntime *rt = bar->rt;
  int bscale = cfg->buffer_scale > 0 ? cfg->buffer_scale : 1;
  // The compositor may have reported wl_output.scale before the xdg-output
  // name arrived; keep that factor instead of starting over from 1.
  bar->scale = bar->wl_scale * bscale;
  bar->tag_count = cfg->tag_count;
  bar->height = (rt->bar_h + rt->bar_top) * (uint32_t)bar->scale;
  bar->wl_surface = wl_compositor_create_surface(compositor);
  bar->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, bar->wl_surface, bar->wl_output, cfg->layer, "mangobar");
  zwlr_layer_surface_v1_add_listener(bar->layer_surface,
                                     &layer_surface_listener, bar);
  zwlr_layer_surface_v1_set_size(bar->layer_surface, 0,
                                 rt->bar_h + rt->bar_top);
  zwlr_layer_surface_v1_set_anchor(bar->layer_surface,
                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
  zwlr_layer_surface_v1_set_exclusive_zone(bar->layer_surface,
                                           rt->bar_h + rt->bar_top);
  wl_surface_commit(bar->wl_surface);
  bar->active = true;
}

static void output_name_handler(void *data, struct zxdg_output_v1 *xdg_output,
                                const char *name) {
  Bar *bar = data;
  free(bar->name);
  bar->name = strdup(name);

  // Match a profile now that the stable output name is known.
  MangoConfigProfile *profile = NULL;
  MangoConfigMatch m = mango_config_set_match(&g_config_set, name, &profile);
  if (m == MANGO_CONFIG_MATCH_ENABLED && profile) {
    if (bar->active && bar->profile == profile)
      return; // repeated/unchanged name event; keep the running bar
    if (bar->active)
      bar_destroy_surface(bar); // output changed to another profile
    bar->profile = profile;
    bar->rt = &g_runtimes[profile - g_config_set.profiles];
    bar_create_surface(bar);
    profile_custom_force_refresh(profile);
  } else if (bar->active) {
    // The output stopped matching any profile: remove its bar.
    bar_destroy_surface(bar);
    bar->profile = NULL;
    bar->rt = NULL;
  } else {
    // Unmatched output: keep the listener record but no surface.
    bar->profile = NULL;
    bar->rt = NULL;
  }
}

static void output_logical_position(void *data,
                                    struct zxdg_output_v1 *xdg_output,
                                    int32_t x, int32_t y) {
  Bar *bar = data;
  bar->out_x = x;
  bar->out_y = y;
}

static void output_logical_size(void *data, struct zxdg_output_v1 *xdg_output,
                                int32_t width, int32_t height) {
  Bar *bar = data;
  bar->out_w = width;
  bar->out_h = height;
}

static void output_done(void *data, struct zxdg_output_v1 *xdg_output) {
}

static void output_description(void *data, struct zxdg_output_v1 *xdg_output,
                               const char *description) {
}

static const struct zxdg_output_v1_listener output_listener = {
    .name = output_name_handler,
    .logical_position = output_logical_position,
    .logical_size = output_logical_size,
    .done = output_done,
    .description = output_description,
};

static bool g_seat_keyboard;
static void seat_capabilities(void *data, struct wl_seat *wl_seat,
                              uint32_t capabilities) {
  g_seat_keyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
  bool has_pointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
  bool has_touch = capabilities & WL_SEAT_CAPABILITY_TOUCH;
  if (has_pointer && !pointer) {
    pointer = wl_seat_get_pointer(wl_seat);
    wl_pointer_add_listener(pointer, &pointer_listener, NULL);
    cursor_shape_device_create();
  } else if (!has_pointer && pointer) {
    cursor_shape_device_destroy();
    wl_pointer_release(pointer);
    pointer = NULL;
  }
  if (has_touch && !touch) {
    touch = wl_seat_get_touch(wl_seat);
    wl_touch_add_listener(touch, &touch_listener, NULL);
  } else if (!has_touch && touch) {
    touch_state_reset();
    wl_touch_release(touch);
    touch = NULL;
  }
}

static void seat_name(void *data, struct wl_seat *wl_seat, const char *name) {
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface,
                            uint32_t version) {
  if (strcmp(interface, wl_compositor_interface.name) == 0)
    compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
  else if (strcmp(interface, wl_shm_interface.name) == 0)
    shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0)
    layer_shell =
        wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface,
                         version < 4 ? version : 4);
  else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0) {
    cursor_shape_manager =
        wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface,
                         1);
    if (pointer)
      cursor_shape_device_create();
  } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
    output_manager =
        wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 2);
    // wl_output may have been announced before the xdg-output manager.
    Bar *b;
    wl_list_for_each(b, &bar_list, link) {
      if (!b->xdg_output) {
        b->xdg_output =
            zxdg_output_manager_v1_get_xdg_output(output_manager, b->wl_output);
        zxdg_output_v1_add_listener(b->xdg_output, &output_listener, b);
      }
    }
  }
  else if (strcmp(interface, wl_data_device_manager_interface.name) == 0)
    data_manager = wl_registry_bind(registry, name, &wl_data_device_manager_interface, 1);
  else if (strcmp(interface, wl_seat_interface.name) == 0) {
    seat = wl_registry_bind(registry, name, &wl_seat_interface, 7);
    wl_seat_add_listener(seat, &seat_listener, NULL);
  } else if (strcmp(interface, wl_output_interface.name) == 0) {
    // Defer surface creation until the xdg-output name arrives so the profile
    // can be matched first.
    Bar *bar = calloc(1, sizeof(Bar));
    bar->registry_name = name;
    bar->hover_tag = -1;
    bar->hover_module[0] = '\0';
    bar->active = false;
    bar->wl_output = wl_registry_bind(registry, name, &wl_output_interface, 2);
    wl_output_add_listener(bar->wl_output, &wl_output_listener, bar);
    if (output_manager) {
      bar->xdg_output =
          zxdg_output_manager_v1_get_xdg_output(output_manager, bar->wl_output);
      zxdg_output_v1_add_listener(bar->xdg_output, &output_listener, bar);
    }
    bar->scale = 1;
    bar->wl_scale = 1;
    bar->tag_count = MANGOBAR_MAX_TAGS;
    wl_list_insert(&bar_list, &bar->link);
  }
}

// Called when the menu/popup state references an output that is going away.
static void menu_output_removed(struct wl_output *output);
static void panel_output_removed(struct wl_output *output);
static void tooltip_hide(void);

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name) {
  Bar *bar, *tmp;
  wl_list_for_each_safe(bar, tmp, &bar_list, link) {
    if (bar->registry_name != name)
      continue;
    // Clear pointer state referencing this bar.
    if (pointer_bar == bar) {
      tooltip_hide();
      pointer_bar = NULL;
    }
    menu_output_removed(bar->wl_output);
    panel_output_removed(bar->wl_output);
    // Destroy Wayland resources.
    bar_destroy_surface(bar);
    if (bar->xdg_output)
      zxdg_output_v1_destroy(bar->xdg_output);
    if (bar->wl_output)
      wl_output_destroy(bar->wl_output);
    wl_list_remove(&bar->link);
    free(bar->name);
    free(bar);
    return;
  }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};
