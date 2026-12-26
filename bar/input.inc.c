// ---------- Pointer input ----------
static void cursor_shape_device_create(void) {
  if (!cursor_shape_manager || !pointer)
    return;
  cursor_shape_device_destroy();
  cursor_shape_device =
      wp_cursor_shape_manager_v1_get_pointer(cursor_shape_manager, pointer);
}

static void cursor_shape_device_destroy(void) {
  if (!cursor_shape_device)
    return;
  wp_cursor_shape_device_v1_destroy(cursor_shape_device);
  cursor_shape_device = NULL;
}

static void wl_pointer_enter(void *data, struct wl_pointer *wl_pointer,
                             uint32_t serial, struct wl_surface *surface,
                             wl_fixed_t surface_x, wl_fixed_t surface_y) {
  pointer_x = wl_fixed_to_double(surface_x);
  pointer_y = wl_fixed_to_double(surface_y);
  if (panel.open && (surface == panel.surf || surface == panel.grab)) {
    panel.focus = surface == panel.surf ? 1 : 2;
    pointer_bar = NULL;
    if (cursor_shape_device)
      wp_cursor_shape_device_v1_set_shape(
          cursor_shape_device, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    panel_motion(pointer_x, pointer_y);
    return;
  }
  if (popup.open) {
    if (surface == popup.surface) {
      popup_pointer = true;
      pointer_on_sub = false;
      popup.outside_since = 0;
      update_menu_hover(pointer_y);
    } else if (popup.sub_open && surface == popup.sub_surface) {
      popup_pointer = true;
      pointer_on_sub = true;
      popup.outside_since = 0;
      update_submenu_hover(pointer_y);
    } else if (popup.grab_surface && surface == popup.grab_surface) {
      // Grab layer: keep the menu open; button handler closes it
      popup_pointer = false;
      pointer_on_sub = false;
      popup.outside_since = 0;
      // Grab coords match the bar (same output origin) for tray hit-testing
      Bar *gb;
      wl_list_for_each(gb, &bar_list, link)
          if (gb->wl_output == popup.output) {
            pointer_bar = gb;
            break;
          }
    } else {
      // Moving to the bar keeps it open; other windows count as outside
      bool is_bar = false;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) if (b->wl_surface == surface) {
        is_bar = true;
        break;
      }
      if (is_bar) {
        popup_pointer = false;
        pointer_on_sub = false;
        popup.outside_since = 0;
      } else {
        menu_close();
      }
    }
  } else {
    popup_pointer = false;
    pointer_on_sub = false;
  }
  Bar *b;
  wl_list_for_each(b, &bar_list, link) if (b->wl_surface == surface) {
    pointer_bar = b;
    break;
  }
  if (cursor_shape_device)
    wp_cursor_shape_device_v1_set_shape(
        cursor_shape_device, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
}

static void wl_pointer_leave(void *data, struct wl_pointer *wl_pointer,
                             uint32_t serial, struct wl_surface *surface) {
  if (popup.open) {
    // Pointer left our surfaces; close after the outside threshold.
    popup.outside_since = now_ms();
    popup_pointer = false;
    pointer_on_sub = false;
  }
  // Scrolling state only makes sense while the pointer is on the bar. Drop
  // any unconsumed distance so re-entering cannot fire stale scroll actions.
  memset(axis_smooth_remainder, 0, sizeof(axis_smooth_remainder));
  frame_has_axis = false;
  axis_stop_mask = 0;
  if (panel.focus) {
    panel.focus = 0;
    panel_motion(-1, -1);
  }
  tooltip_hide();
  if (pointer_bar) {
    pointer_bar->hover_tag = -1;
    pointer_bar->hover_module[0] = '\0';
    pointer_bar->hover_tray[0] = '\0';
    hover_text_reset(pointer_bar);
    pointer_bar->redraw = true;
  }
  pointer_bar = NULL;
}

static void wl_pointer_motion(void *data, struct wl_pointer *wl_pointer,
                              uint32_t time, wl_fixed_t surface_x,
                              wl_fixed_t surface_y) {
  pointer_x = wl_fixed_to_double(surface_x);
  pointer_y = wl_fixed_to_double(surface_y);
  if (panel.focus) {
    panel_motion(pointer_x, pointer_y);
    return;
  }
  if (pointer_bar) {
    int hover = -1;
    for (int i = 0; i < pointer_bar->hotspot_count; i++) {
      const Hotspot *h = &pointer_bar->hotspots[i];
      if (pointer_x >= h->x1 && pointer_x < h->x2 &&
          strcmp(h->module, "tags") == 0 && h->tag >= 0) {
        hover = h->tag;
        break;
      }
    }
    if (hover != pointer_bar->hover_tag) {
      pointer_bar->hover_tag = hover;
      pointer_bar->redraw = true;
    }
    // Any other module under the pointer, for "#module:hover"
    char hm[64] = "";
    for (int i = 0; i < pointer_bar->hotspot_count; i++) {
      const Hotspot *h = &pointer_bar->hotspots[i];
      if (pointer_x >= h->x1 && pointer_x < h->x2) {
        if (strcmp(h->module, "tags") != 0)
          snprintf(hm, sizeof(hm), "%s", h->module);
        break;
      }
    }
    if (strcmp(hm, pointer_bar->hover_module) != 0) {
      snprintf(pointer_bar->hover_module, sizeof(pointer_bar->hover_module),
               "%s", hm);
      hover_text_reset(pointer_bar);
      if (hm[0])
        pointer_bar->hover_since = now_ms();
      pointer_bar->redraw = true;
    }
    // Pinned tray icon under the pointer, for "#tray-item:hover"
    char ht[128] = "";
    for (int i = 0; i < pointer_bar->tray_hotspot_count; i++) {
      const TrayHotspot *h = &pointer_bar->tray_hotspots[i];
      const char *id = tray_item_id(h->item);
      if (pointer_x >= h->x1 && pointer_x < h->x2 && id) {
        snprintf(ht, sizeof(ht), "%s", id);
        break;
      }
    }
    if (strcmp(ht, pointer_bar->hover_tray) != 0) {
      snprintf(pointer_bar->hover_tray, sizeof(pointer_bar->hover_tray), "%s",
               ht);
      pointer_bar->redraw = true;
    }
  }
  // Over the tray popup's icons the tooltip follows the hovered icon
  // (update_icon_hover); anywhere else on a popup there is none.
  if (!(popup_pointer && popup.icons))
    tooltip_motion(popup_pointer ? NULL : pointer_bar, pointer_x);
  if (popup_pointer && pointer_on_sub) {
    update_submenu_hover(pointer_y);
  } else if (popup_pointer && popup.icons) {
    update_icon_hover(pointer_x, pointer_y);
  } else if (popup_pointer) {
    update_menu_hover(pointer_y);
  }
}

static void wl_pointer_button(void *data, struct wl_pointer *wl_pointer,
                              uint32_t serial, uint32_t time, uint32_t button,
                              uint32_t state) {
  if (state != WL_POINTER_BUTTON_STATE_PRESSED)
    return;
  tooltip_hide();
  // A click brings the normal text back (and shows what it toggled)
  if (pointer_bar)
    hover_text_reset(pointer_bar);
  IPC_LOG("[pointer] button=%u x=%.1f y=%.1f bar=%s popup=%d\n", button,
          pointer_x, pointer_y, pointer_bar ? pointer_bar->name : "-",
          popup.open);
  if (popup.open) {
    if (popup_pointer && pointer_on_sub && popup.sub_open) {
      menu_activate_submenu_row(popup.sub_hover);
    } else if (popup_pointer && popup.icons) {
      icon_activate(pointer_x, pointer_y, button);
    } else if (popup_pointer) {
      menu_activate_row(popup.hover);
    } else {
      menu_close();
      // Right-click a tray item: close old menu, open the new one
      if (pointer_bar && button == BTN_RIGHT)
        tray_right_click(pointer_bar, pointer_x, pointer_y);
    }
    return;
  }
  if (panel.focus) {
    clip_serial = serial;
    panel_click(button);
    return;
  }
  // A click on the bar dismisses the panel (and @panel must not reopen it)
  panel_just_closed = panel.open;
  panel_close();
  if (pointer_bar)
    dispatch_pointer_event(pointer_bar, pointer_x, pointer_y, button);
  panel_just_closed = false;
}

static void wl_pointer_axis(void *data, struct wl_pointer *wl_pointer,
                            uint32_t time, uint32_t axis, wl_fixed_t value) {
  if (axis < 2) {
    axis_value[axis] += value;
    frame_has_axis = true;
  }
}

static void wl_pointer_axis_discrete(void *data, struct wl_pointer *wl_pointer,
                                     uint32_t axis, int32_t discrete) {
  // discrete sign is the scroll direction (positive = down/right)
  if (axis < 2)
    axis_steps[axis] += discrete;
}

static void wl_pointer_frame(void *data, struct wl_pointer *wl_pointer) {
  // Axis events can arrive after the pointer left the bar. They do not belong
  // to a hotspot, so discard this frame without contaminating a later one.
  if (panel.focus == 1) {
    if (frame_has_axis)
      panel_scroll_by(wl_fixed_to_double(axis_value[0]) * 3);
  }
  if (!pointer_bar) {
    memset(axis_steps, 0, sizeof(axis_steps));
    memset(axis_value, 0, sizeof(axis_value));
    frame_has_axis = false;
    axis_stop_mask = 0;
    return;
  }

  // Only frames that actually carried axis events may touch the smooth
  // remainder; motion, button and enter frames must not drain it.
  bool has_axis = frame_has_axis;
  frame_has_axis = false;

  double threshold = smooth_scroll_threshold_at(pointer_bar, pointer_x);

  for (int a = 0; a < 2; a++) {
    int steps = axis_steps[a];
    int n = 0;
    int dir = 0; // -1=up/left, 1=down/right

    // Mouse wheels supply a discrete count alongside their continuous value.
    // Prefer that exact count and do not fold its companion value into the
    // smooth-scroll remainder.
    if (steps != 0) {
      dir = steps < 0 ? -1 : 1;
      n = abs(steps);
    } else if (has_axis) {
      axis_smooth_remainder[a] += wl_fixed_to_double(axis_value[a]);
      double remainder = axis_smooth_remainder[a];
      if (remainder != 0.0) {
        dir = remainder < 0.0 ? -1 : 1;
        n = (int)(fabs(remainder) / threshold);
      }
    }

    // Limit a single Wayland frame, but retain any additional distance for
    // subsequent frames instead of dropping it.
    if (n > 4)
      n = 4;
    if (has_axis && steps == 0 && n > 0)
      axis_smooth_remainder[a] -=
          dir * n * threshold;

    if (pointer_bar && n > 0 && dir != 0) {
      for (int i = 0; i < n; i++) {
        uint32_t btn = (a == 0) ? (dir < 0 ? 4 : 5) : (dir < 0 ? 6 : 7);
        dispatch_pointer_event(pointer_bar, pointer_x, pointer_y, btn);
      }
    }

    // axis_* values describe only this wl_pointer.frame. The smooth remainder
    // above is intentionally persistent and is consumed one threshold at a
    // time.
    axis_steps[a] = 0;
    axis_value[a] = 0;
  }

  // The compositor reports the end of a continuous gesture (e.g. fingers
  // lifted) with axis_stop, which arrives before this frame. Drop whatever
  // distance the last frame could not consume; it must not fire stale scrolls
  // after the gesture is over.
  for (int a = 0; a < 2; a++)
    if (axis_stop_mask & (1u << a))
      axis_smooth_remainder[a] = 0.0;
  axis_stop_mask = 0;
}

static void wl_pointer_axis_source(void *data, struct wl_pointer *wl_pointer,
                                   uint32_t axis_source) {
}

static void wl_pointer_axis_stop(void *data, struct wl_pointer *wl_pointer,
                                 uint32_t time, uint32_t axis) {
  if (axis < 2)
    axis_stop_mask |= 1u << axis;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = wl_pointer_enter,
    .leave = wl_pointer_leave,
    .motion = wl_pointer_motion,
    .button = wl_pointer_button,
    .axis = wl_pointer_axis,
    .frame = wl_pointer_frame,
    .axis_source = wl_pointer_axis_source,
    .axis_stop = wl_pointer_axis_stop,
    .axis_discrete = wl_pointer_axis_discrete,
};

// ---------- Touch input ----------
#define TOUCH_TAP_SLOP 16.0

static Bar *bar_for_surface(struct wl_surface *surface) {
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) if (bar->wl_surface == surface)
      return bar;
  return NULL;
}

static TouchTarget touch_target_at(struct wl_surface *surface, Bar **bar) {
  *bar = NULL;
  if (!surface)
    return TOUCH_TARGET_NONE;
  if (popup.open) {
    if (surface == popup.surface)
      return TOUCH_TARGET_MENU;
    if (popup.sub_open && surface == popup.sub_surface)
      return TOUCH_TARGET_SUBMENU;
    if (surface == popup.grab_surface)
      return TOUCH_TARGET_GRAB;
  }
  *bar = bar_for_surface(surface);
  return *bar ? TOUCH_TARGET_BAR : TOUCH_TARGET_NONE;
}

static void touch_activate_tap(void) {
  switch (touch_state.target) {
  case TOUCH_TARGET_BAR:
    // A tap while a tray menu is open dismisses it, matching a left click.
    if (touch_state.dismiss_menu || popup.open)
      menu_close();
    else if (touch_state.bar)
      dispatch_pointer_event(touch_state.bar, touch_state.last_x,
                             touch_state.last_y, BTN_LEFT);
    break;
  case TOUCH_TARGET_MENU:
    if (popup.open && popup.icons && touch_state.surface == popup.surface) {
      icon_activate(touch_state.last_x, touch_state.last_y, BTN_LEFT);
    } else if (popup.open && touch_state.surface == popup.surface) {
      update_menu_hover(touch_state.last_y);
      if (popup.hover >= 0)
        menu_activate_row(popup.hover);
    }
    break;
  case TOUCH_TARGET_SUBMENU:
    if (popup.open && popup.sub_open &&
        touch_state.surface == popup.sub_surface) {
      update_submenu_hover(touch_state.last_y);
      if (popup.sub_hover >= 0)
        menu_activate_submenu_row(popup.sub_hover);
    }
    break;
  case TOUCH_TARGET_GRAB:
    if (popup.open)
      menu_close();
    break;
  case TOUCH_TARGET_NONE:
    break;
  }
}

static void wl_touch_down(void *data, struct wl_touch *wl_touch,
                          uint32_t serial, uint32_t time,
                          struct wl_surface *surface, int32_t id,
                          wl_fixed_t surface_x, wl_fixed_t surface_y) {
  if (touch_state.active) {
    IPC_LOG("[touch] down id=%d ignored while id=%d is active\n", id,
            touch_state.id);
    return;
  }
  double x = wl_fixed_to_double(surface_x);
  double y = wl_fixed_to_double(surface_y);
  if (panel.open && (surface == panel.surf || surface == panel.grab)) {
    panel.focus = surface == panel.surf ? 1 : 2;
    panel.px = x;
    panel.py = y;
    clip_serial = serial;
    panel_click(BTN_LEFT);
    panel.focus = 0;
    return;
  }
  Bar *bar = NULL;
  TouchTarget target = touch_target_at(surface, &bar);
  touch_state.active = true;
  touch_state.id = id;
  touch_state.surface = surface;
  touch_state.bar = bar;
  touch_state.target = target;
  touch_state.down_x = touch_state.last_x = x;
  touch_state.down_y = touch_state.last_y = y;
  touch_state.dismiss_menu = target == TOUCH_TARGET_BAR && popup.open;
  touch_state.moved = false;
  IPC_LOG("[touch] down id=%d x=%.1f y=%.1f bar=%s target=%d\n", id, x, y,
          bar ? bar->name : "-", target);
  if (target == TOUCH_TARGET_MENU)
    update_menu_hover(y);
  else if (target == TOUCH_TARGET_SUBMENU)
    update_submenu_hover(y);
}

static void wl_touch_up(void *data, struct wl_touch *wl_touch,
                        uint32_t serial, uint32_t time, int32_t id) {
  if (!touch_state.active || touch_state.id != id)
    return;
  IPC_LOG("[touch] up id=%d x=%.1f y=%.1f target=%d moved=%d\n", id,
          touch_state.last_x, touch_state.last_y, touch_state.target,
          touch_state.moved);
  if (!touch_state.moved)
    touch_activate_tap();
  touch_state_reset();
}

static void wl_touch_motion(void *data, struct wl_touch *wl_touch,
                            uint32_t time, int32_t id, wl_fixed_t surface_x,
                            wl_fixed_t surface_y) {
  if (!touch_state.active || touch_state.id != id)
    return;
  double x = wl_fixed_to_double(surface_x);
  double y = wl_fixed_to_double(surface_y);
  double dx = x - touch_state.down_x;
  double dy = y - touch_state.down_y;
  touch_state.last_x = x;
  touch_state.last_y = y;
  if (dx * dx + dy * dy > TOUCH_TAP_SLOP * TOUCH_TAP_SLOP) {
    touch_state.moved = true;
    return;
  }
  if (touch_state.target == TOUCH_TARGET_MENU)
    update_menu_hover(y);
  else if (touch_state.target == TOUCH_TARGET_SUBMENU)
    update_submenu_hover(y);
}

static void wl_touch_frame(void *data, struct wl_touch *wl_touch) {
}

static void wl_touch_cancel(void *data, struct wl_touch *wl_touch) {
  if (touch_state.active)
    IPC_LOG("[touch] cancel id=%d target=%d\n", touch_state.id,
            touch_state.target);
  touch_state_reset();
}

static void wl_touch_shape(void *data, struct wl_touch *wl_touch, int32_t id,
                           wl_fixed_t major, wl_fixed_t minor) {
}

static void wl_touch_orientation(void *data, struct wl_touch *wl_touch,
                                 int32_t id, wl_fixed_t orientation) {
}

static const struct wl_touch_listener touch_listener = {
    .down = wl_touch_down,
    .up = wl_touch_up,
    .motion = wl_touch_motion,
    .frame = wl_touch_frame,
    .cancel = wl_touch_cancel,
    .shape = wl_touch_shape,
    .orientation = wl_touch_orientation,
};
