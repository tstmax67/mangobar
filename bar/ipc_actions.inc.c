static Bar *find_bar(const char *name) {
  Bar *b;
  wl_list_for_each(b, &bar_list,
                   link) if (b->name && strcmp(b->name, name) == 0) return b;
  return NULL;
}

static void update_bar_json(Bar *bar, cJSON *json) {
  cJSON *item;
  IPC_LOG("[ipc] update %s start\n", bar->name);
  if ((item = cJSON_GetObjectItem(json, "hide_clients")) && cJSON_IsNumber(item))
    bar->hideclients = item->valueint;
  if ((item = cJSON_GetObjectItem(json, "active")))
    bar->sel = cJSON_IsTrue(item);
  if ((item = cJSON_GetObjectItem(json, "layout_symbol")))
    snprintf(bar->layout, sizeof(bar->layout), "%s", item->valuestring);
  if ((item = cJSON_GetObjectItem(json, "tag_num")) && cJSON_IsNumber(item)) {
    int n = item->valueint;
    if (n >= 1 && n <= MANGOBAR_MAX_TAGS)
      bar->tag_count = n;
  }

  cJSON *client = cJSON_GetObjectItem(json, "active_client");
  if (client && !cJSON_IsNull(client)) {
    cJSON *t = cJSON_GetObjectItem(client, "title");
    cJSON *a = cJSON_GetObjectItem(client, "appid");
    const char *title_str = (t && cJSON_IsString(t)) ? t->valuestring : "";
    const char *appid_str = (a && cJSON_IsString(a)) ? a->valuestring : "";
    // Keep the full title; pixel limits are applied when the module text is
    // built and drawn (truncate_utf8_string only guards the buffer boundary).
    truncate_utf8_string(bar->title, title_str, sizeof(bar->title), 250, "...");
    snprintf(bar->appid, sizeof(bar->appid), "%s", appid_str);
  } else {
    bar->title[0] = '\0';
    bar->appid[0] = '\0';
  }

  cJSON *tags = cJSON_GetObjectItem(json, "tags");
  if (tags && cJSON_IsArray(tags)) {
    bar->mtags = bar->ctags = bar->urg = 0;
    cJSON *tobj;
    cJSON_ArrayForEach(tobj, tags) {
      int idx = cJSON_GetObjectItem(tobj, "index")->valueint - 1;
      if (idx < 0 || idx >= bar->tag_count)
        continue;
      if (cJSON_IsTrue(cJSON_GetObjectItem(tobj, "is_active")))
        bar->mtags |= 1 << idx;
      if (cJSON_IsTrue(cJSON_GetObjectItem(tobj, "is_urgent")))
        bar->urg |= 1 << idx;
      if (cJSON_GetObjectItem(tobj, "client_count")->valueint > 0)
        bar->ctags |= 1 << idx;
    }
  }

  // Parse active_tags into atags and overview_mode
  bar->atags = 0;
  bar->overview_mode = false; // default
  cJSON *active_tags = cJSON_GetObjectItem(json, "active_tags");
  if (active_tags && cJSON_IsArray(active_tags)) {
    int len = cJSON_GetArraySize(active_tags);
    if (len == 1) {
      cJSON *item0 = cJSON_GetArrayItem(active_tags, 0);
      if (cJSON_IsNumber(item0) && item0->valueint == 0) {
        bar->overview_mode = true;
      } else {
        int idx = item0->valueint - 1;
        if (idx >= 0 && idx < bar->tag_count)
          bar->atags |= (1 << idx);
      }
    } else {
      cJSON *elem;
      cJSON_ArrayForEach(elem, active_tags) {
        if (cJSON_IsNumber(elem)) {
          int idx = elem->valueint - 1;
          if (idx >= 0 && idx < bar->tag_count)
            bar->atags |= (1 << idx);
        }
      }
    }
  }

  bar->redraw = true;
  IPC_LOG("[ipc] update %s atags=%x ctags=%x mtags=%x title='%s'\n", bar->name,
          bar->atags, bar->ctags, bar->mtags, bar->title);
}

static void process_ipc_msg(const char *msg) {
  cJSON *json = cJSON_Parse(msg);
  if (!json) {
    IPC_LOG("[ipc] parse FAIL: %.100s\n", msg);
    return;
  }

  cJSON *monitors = cJSON_GetObjectItem(json, "monitors");
  if (monitors && cJSON_IsArray(monitors)) {
    IPC_LOG("[ipc] msg monitors=%d\n", cJSON_GetArraySize(monitors));
    cJSON *monitor;
    cJSON_ArrayForEach(monitor, monitors) {
      cJSON *name = cJSON_GetObjectItem(monitor, "name");
      if (cJSON_IsString(name)) {
        Bar *bar = find_bar(name->valuestring);
        if (bar)
          update_bar_json(bar, monitor);
      }
      cJSON *km = cJSON_GetObjectItem(monitor, "keymode");
      cJSON *kl = cJSON_GetObjectItem(monitor, "keyboardlayout");
      Bar *b;
      wl_list_for_each(b, &bar_list, link) {
        if (km)
          snprintf(b->keymode, sizeof(b->keymode), "%s", km->valuestring);
        if (kl)
          keyboard_layout_update(&b->kb_layout, kl->valuestring);
        b->redraw = true;
      }
    }
  } else {
    cJSON *name = cJSON_GetObjectItem(json, "name");
    if (cJSON_IsString(name)) {
      Bar *bar = find_bar(name->valuestring);
      if (bar)
        update_bar_json(bar, json);
    }
    cJSON *km = cJSON_GetObjectItem(json, "keymode");
    cJSON *kl = cJSON_GetObjectItem(json, "keyboardlayout");
    if (km || kl) {
      Bar *b;
      wl_list_for_each(b, &bar_list, link) {
        if (km)
          snprintf(b->keymode, sizeof(b->keymode), "%s", km->valuestring);
        if (kl)
          keyboard_layout_update(&b->kb_layout, kl->valuestring);
        b->redraw = true;
      }
    }
  }
  cJSON_Delete(json);
}

static void process_ipc_data() {
  char *line = ipc_buf, *end;
  while ((end = memchr(line, '\n', ipc_buf_len - (line - ipc_buf)))) {
    *end = '\0';
    process_ipc_msg(line);
    line = end + 1;
  }
  size_t rem = ipc_buf_len - (line - ipc_buf);
  memmove(ipc_buf, line, rem);
  ipc_buf_len = rem;
}

static void ipc_connect() {
  const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
  if (!path) {
    IPC_LOG("[ipc] connect: MANGO_INSTANCE_SIGNATURE not set\n");
    return;
  }
  ipc_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (ipc_fd < 0) {
    IPC_LOG("[ipc] connect: socket failed\n");
    return;
  }
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
  if (connect(ipc_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    IPC_LOG("[ipc] connect: connect %s failed\n", path);
    close(ipc_fd);
    ipc_fd = -1;
    return;
  }
  fcntl(ipc_fd, F_SETFL, fcntl(ipc_fd, F_GETFL) | O_NONBLOCK);
  IPC_LOG("[ipc] connect ok fd=%d path=%s\n", ipc_fd, path);
}

static void ipc_subscribe(void) {
  if (ipc_fd < 0)
    return;
  const char *msg = "watch all-monitors\n";
  ssize_t n = send(ipc_fd, msg, strlen(msg), MSG_NOSIGNAL);
  IPC_LOG("[ipc] subscribe sent=%zd\n", n);
}

static void ipc_send_command(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);

  // Use a fresh connection for commands.
  const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
  if (!path) {
    IPC_LOG("[cmd] no socket path, cmd='%s'\n", buf);
    return;
  }
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    IPC_LOG("[cmd] socket failed, cmd='%s'\n", buf);
    return;
  }
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    IPC_LOG("[cmd] connect failed, cmd='%s'\n", buf);
    close(fd);
    return;
  }
  // Don't block the event loop: wait at most 200ms for the response
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  ssize_t sn = send(fd, buf, strlen(buf), MSG_NOSIGNAL);
  struct pollfd pfd = {.fd = fd, .events = POLLIN};
  int pr = poll(&pfd, 1, 200);
  char tmp[256];
  ssize_t rn, total = 0;
  if (pr > 0)
    while ((rn = recv(fd, tmp, sizeof(tmp), 0)) > 0)
      total += rn;
  else
    rn = pr;
  clock_gettime(CLOCK_MONOTONIC, &t1);
  double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 +
              (t1.tv_nsec - t0.tv_nsec) / 1e6;
  IPC_LOG("[cmd] '%s' sent=%zd poll=%d recv=%zd total=%d %.2fms\n", buf, sn,
          pr, rn, (int)total, ms);
  close(fd);
}

static void run_command(const char *cmd) {
  if (!cmd || !*cmd)
    return;
  pid_t pid = fork();
  if (pid == 0) {
    setsid();
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, 0);
      dup2(devnull, 1);
      dup2(devnull, 2);
      if (devnull > 2)
        close(devnull);
    }
    // A Wayland bar must not force X11 toolkits onto spawned GUI apps
    // (e.g. GDK_BACKEND=x11 makes wlogout/satty fall back to XWayland).
    if (getenv("WAYLAND_DISPLAY")) {
      const char *gdk = getenv("GDK_BACKEND");
      if (gdk && strstr(gdk, "x11") && !strstr(gdk, "wayland"))
        unsetenv("GDK_BACKEND");
    }
    // Don't leak mangobar's sockets/pipes into GUI children.
#ifdef SYS_close_range
    syscall(SYS_close_range, 3, ~0U, 0);
#else
    for (int fd = 3; fd < 1024; fd++)
      close(fd);
#endif
    execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
    _exit(127);
  }
}

// ---------- Module actions ----------
static const MangoAction *find_action(const char *module) {
  for (int i = 0; i < g_cfg.action_count; i++)
    if (strcmp(g_cfg.actions[i].module, module) == 0)
      return &g_cfg.actions[i];
  return NULL;
}

// Per-module scroll debounce: scrolls inside the interval reset the timer,
// so a continuous scroll only triggers the first event.
static uint64_t now_ms(void);
#define MAX_SCROLL_TRACK 128
static char scroll_track_module[MAX_SCROLL_TRACK][32];
static uint64_t scroll_track_last[MAX_SCROLL_TRACK];
static int scroll_track_count;

static bool scroll_debounced(const char *module) {
  int interval = g_cfg.scroll_interval;
  const MangoAction *ma = find_action(module);
  if (ma && ma->scroll_interval >= 0)
    interval = ma->scroll_interval;
  if (interval <= 0)
    return false;
  uint64_t now = now_ms();
  for (int i = 0; i < scroll_track_count; i++) {
    if (strcmp(scroll_track_module[i], module) == 0) {
      bool blocked = now - scroll_track_last[i] < (uint64_t)interval;
      scroll_track_last[i] = now; // keep resetting while scrolling
      return blocked;
    }
  }
  if (scroll_track_count < MAX_SCROLL_TRACK) {
    snprintf(scroll_track_module[scroll_track_count], 32, "%s", module);
    scroll_track_last[scroll_track_count] = now;
    scroll_track_count++;
  }
  return false;
}

static void adjust_brightness_scroll(Bar *bar, int direction);
static void adjust_wireplumber_scroll(Bar *bar, int direction);
static void toggle_wireplumber_mute(void);
static void switch_wireplumber_output(void);

static void panel_toggle(Bar *bar, const char *name);

static void run_action(Bar *bar, const char *module, const char *cmd) {
  // "@layout:<target>[; <command>]": run the command, then switch
  if (strncmp(cmd, "@layout:", 8) == 0) {
    char target[32];
    const char *arg = cmd + 8, *semi = strchr(arg, ';');
    int len = semi ? (int)(semi - arg) : (int)strlen(arg);
    while (len > 0 && arg[len - 1] == ' ')
      len--;
    snprintf(target, sizeof(target), "%.*s", len, arg);
    if (semi) {
      const char *then = semi + 1 + strspn(semi + 1, " ");
      if (*then)
        run_action(bar, module, then);
    }
    layout_switch(bar, target);
    return;
  }
  if (strncmp(cmd, "@panel:", 7) == 0) {
    panel_toggle(bar, cmd + 7);
    return;
  }
  if (strcmp(cmd, "@mute") == 0) {
    toggle_wireplumber_mute();
    return;
  }
  if (strcmp(cmd, "@switch") == 0) {
    switch_wireplumber_output();
    return;
  }
  if (strncmp(cmd, "@ipc:", 5) == 0) {
    ipc_send_command("%s\n", cmd + 5);
    return;
  }
  run_command(cmd);
  // Refresh immediately after brightness/volume changes
  if (strcmp(module, "brightness") == 0 || strcmp(module, "wireplumber") == 0)
    sys_refresh = true;
}

static void handle_module_action(Bar *bar, const char *module, int tag,
                                 uint32_t button) {
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  // Left click toggles format-alt when the module defines one.
  int ai = alt_index(module);
  if (ai >= 0 && button == BTN_LEFT) {
    bar->alt_on[ai] = !bar->alt_on[ai];
    bar->redraw = true;
    IPC_LOG("[click] %s alt=%d\n", module, bar->alt_on[ai]);
    if (strcmp(module, "network") == 0)
      sys_refresh = true; // start/refresh speed sampling promptly
  }
  const MangoAction *ma = find_action(module);
  bool scroll = button == 4 || button == 5;
  bool custom_scroll =
      ma && (ma->scroll_up[0] != '\0' || ma->scroll_down[0] != '\0');
  if (scroll && !custom_scroll) {
    if (scroll_debounced(module))
      return;
    int direction = button == 4 ? 1 : -1;
    if (strcmp(module, "brightness") == 0)
      adjust_brightness_scroll(bar, direction);
    else if (strcmp(module, "wireplumber") == 0)
      adjust_wireplumber_scroll(bar, direction);
    return;
  }
  if (!ma)
    return;
  const char *cmd = NULL;
  if (button == 4)
    cmd = ma->scroll_up;
  else if (button == 5)
    cmd = ma->scroll_down;
  else if (button == BTN_LEFT)
    cmd = ma->left;
  else if (button == BTN_RIGHT)
    cmd = ma->right;
  else if (button == BTN_MIDDLE)
    cmd = ma->middle;
  if (!cmd)
    return;
  IPC_LOG("[click] module=%s tag=%d button=%u cmd='%s'\n", module, tag, button,
          cmd);
  if ((button == 4 || button == 5) && scroll_debounced(module))
    return;

  if (strcmp(module, "tags") == 0 && tag < 0) {
    // Overview button
    if (strcmp(cmd, "@view") == 0 || strcmp(cmd, "@toggle") == 0) {
      ipc_send_command("dispatch toggleoverview\n");
      return;
    }
  }

  if (tag >= 0 && strcmp(module, "tags") == 0) {
    if (strcmp(cmd, "@view") == 0) {
      ipc_send_command("dispatch view,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@toggle") == 0) {
      ipc_send_command("dispatch toggleview,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@tag") == 0) {
      ipc_send_command("dispatch tag,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@toggletag") == 0) {
      ipc_send_command("dispatch toggletag,%d\n", tag + 1);
      return;
    }
  }
  run_action(bar, module, cmd);
}

static void menu_open(Bar *bar, MangobarTrayItem *item, double lx, double ly);
static void tray_right_click(Bar *bar, double x, double y);

static double smooth_scroll_threshold_at(const Bar *bar, double x) {
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  for (int i = 0; i < bar->hotspot_count; i++) {
    const Hotspot *h = &bar->hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      const MangoAction *ma = find_action(h->module);
      if (ma && ma->smooth_scroll_threshold > 0.0)
        return ma->smooth_scroll_threshold;
      break;
    }
  }
  return g_cfg.smooth_scroll_threshold;
}

static void dispatch_pointer_event(Bar *bar, double x, double y,
                                   uint32_t button) {
  if (!bar)
    return;
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  for (int i = 0; i < bar->tray_hotspot_count; i++) {
    TrayHotspot *h = &bar->tray_hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      if (button == BTN_RIGHT) {
        tray_right_click(bar, x, y);
      } else {
        // Other clicks get global coordinates
        tray_handle_click(tray, h->item, bar->out_x + x, bar->out_y + y,
                          button);
      }
      return;
    }
  }
  for (int i = 0; i < bar->hotspot_count; i++) {
    Hotspot *h = &bar->hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      if (strcmp(h->module, "tray") == 0) {
        if (button == BTN_LEFT)
          tray_popup_toggle(bar, (h->x1 + h->x2) / 2.0);
        return;
      }
      handle_module_action(bar, h->module, h->tag, button);
      return;
    }
  }
  handle_module_action(bar, "bar", -1, button);
}
