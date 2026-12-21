static bool set_backlight_value(const char *device, unsigned int value) {
  char path[256], text[16];
  snprintf(path, sizeof(path), "/sys/class/backlight/%.63s/brightness",
           device);
  if (access(path, W_OK) == 0) {
    FILE *f = fopen(path, "w");
    if (f) {
      int len = snprintf(text, sizeof(text), "%u", value);
      bool written =
          len > 0 && fwrite(text, 1, (size_t)len, f) == (size_t)len;
      if (fclose(f) != 0)
        written = false;
      if (written)
        return true;
    }
  }

  // Match brightnessctl's fallback for backlights that are not writable by
  // the user session.
  sd_bus *bus = NULL;
  int ret = sd_bus_default_system(&bus);
  if (ret >= 0) {
    ret = sd_bus_call_method(
        bus, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
        "org.freedesktop.login1.Session", "SetBrightness", NULL, NULL, "ssu",
        "backlight", device, value);
    sd_bus_unref(bus);
  }
  IPC_LOG("[brightness] logind set device=%s value=%u ret=%d\n", device,
          value, ret);
  return ret >= 0;
}

static void adjust_brightness_scroll(Bar *bar, int direction) {
  if (!bar || !bar->profile)
    return;
  g_cfg_ptr = &bar->profile->config;
  ProfileRuntime *rt = bar->rt;
  if (!rt)
    return;
  if (!rt->brightness_dev_init)
    update_brightness();
  if (!rt->brightness_dev[0])
    return;

  double step = g_cfg.brightness_scroll_step;
  if (step <= 0.0 || !isfinite(step))
    return;

  char path[256], max_path[256];
  snprintf(path, sizeof(path), "/sys/class/backlight/%.63s/brightness",
           rt->brightness_dev);
  snprintf(max_path, sizeof(max_path),
           "/sys/class/backlight/%.63s/max_brightness", rt->brightness_dev);
  unsigned int current = 0, maximum = 0;
  FILE *f = fopen(path, "r");
  if (f) {
    if (fscanf(f, "%u", &current) != 1)
      current = 0;
    fclose(f);
  }
  f = fopen(max_path, "r");
  if (f) {
    if (fscanf(f, "%u", &maximum) != 1)
      maximum = 0;
    fclose(f);
  }
  if (maximum == 0)
    return;

  long delta = lround(step * (double)maximum / 100.0);
  if (delta < 1)
    delta = 1;
  long target = (long)current + (direction > 0 ? delta : -delta);
  if (target < 0)
    target = 0;
  if (target > (long)maximum)
    target = maximum;
  if (set_backlight_value(rt->brightness_dev, (unsigned int)target))
    brightness_dirty = true;
}

// Battery via UPower (D-Bus): the first power-supply battery is used.
static void fmt_duration(int64_t secs, char *out, size_t n) {
  int64_t m = (secs + 30) / 60, h = m / 60;
  m %= 60;
  if (h == 0 && m == 0)
    snprintf(out, n, "less than a minute");
  else if (h == 0)
    snprintf(out, n, "%d minute%s", (int)m, m == 1 ? "" : "s");
  else if (m == 0)
    snprintf(out, n, "%d hour%s", (int)h, h == 1 ? "" : "s");
  else
    snprintf(out, n, "%d hour%s %d minute%s", (int)h, h == 1 ? "" : "s",
             (int)m, m == 1 ? "" : "s");
}

static sd_bus *g_batt_bus;
static bool g_batt_match;

typedef struct {
  bool have, on_ac;
  int fail; // -1 ok, 0 no battery, 1 upower unavailable
  int pct;
  double watts;
  char status[64];
} BatInfo;

static bool battery_matches(sd_bus *bus, const char *path, const char *want) {
  if (!want[0])
    return true;
  if (strcmp(path, want) == 0)
    return true;
  const char *base = strrchr(path, '/');
  if (base && (strcmp(base + 1, want) == 0 ||
               (strncmp(base + 1, "battery_", 8) == 0 &&
                strcmp(base + 9, want) == 0)))
    return true;
  char *np = NULL;
  bool ok = sd_bus_get_property_string(bus, "org.freedesktop.UPower", path,
                                       "org.freedesktop.UPower.Device",
                                       "NativePath", NULL, &np) >= 0 &&
            np && strcmp(np, want) == 0;
  free(np);
  return ok;
}

// Query UPower for the battery matching `want` ("" = first battery).
static void query_battery(sd_bus **busp, const char *want, BatInfo *o) {
  const char *U = "org.freedesktop.UPower", *UI = "org.freedesktop.UPower.Device";
  memset(o, 0, sizeof(*o));
  o->fail = -1;
  snprintf(o->status, sizeof(o->status), "Unknown");
  if (!*busp && sd_bus_default_system(busp) < 0)
    *busp = NULL;
  sd_bus *bus = *busp;
  if (!bus) {
    o->fail = 1;
    return;
  }
  sd_bus_error err = SD_BUS_ERROR_NULL;
  sd_bus_message *reply = NULL;
  char dev[256] = "";
  if (sd_bus_call_method(bus, U, "/org/freedesktop/UPower", U,
                         "EnumerateDevices", &err, &reply, "") < 0) {
    sd_bus_error_free(&err);
    o->fail = 1;
    sd_bus_unref(bus); // drop a stale connection, retry next update
    *busp = NULL;
    g_batt_match = false;
    return;
  }
  sd_bus_message_enter_container(reply, 'a', "o");
  const char *path;
  while (!dev[0] && sd_bus_message_read(reply, "o", &path) > 0) {
    uint32_t type = 0;
    int ps = 0;
    if (sd_bus_get_property_trivial(bus, U, path, UI, "Type", NULL, 'u',
                                    &type) >= 0 && type == 2 &&
        sd_bus_get_property_trivial(bus, U, path, UI, "PowerSupply", NULL, 'b',
                                    &ps) >= 0 && ps &&
        battery_matches(bus, path, want))
      snprintf(dev, sizeof(dev), "%s", path);
  }
  sd_bus_message_unref(reply);
  if (!dev[0]) {
    o->fail = 0;
    return;
  }
  double p = 0;
  uint32_t st = 0;
  int64_t tte = 0, ttf = 0;
  int ob = 1;
  sd_bus_get_property_trivial(bus, U, dev, UI, "Percentage", NULL, 'd', &p);
  sd_bus_get_property_trivial(bus, U, dev, UI, "State", NULL, 'u', &st);
  sd_bus_get_property_trivial(bus, U, dev, UI, "TimeToEmpty", NULL, 'x', &tte);
  sd_bus_get_property_trivial(bus, U, dev, UI, "TimeToFull", NULL, 'x', &ttf);
  sd_bus_get_property_trivial(bus, U, dev, UI, "EnergyRate", NULL, 'd',
                              &o->watts);
  sd_bus_get_property_trivial(bus, U, "/org/freedesktop/UPower", U, "OnBattery",
                              NULL, 'b', &ob);
  o->on_ac = !ob;
  o->pct = p < 0 ? 0 : p > 100 ? 100 : (int)(p + 0.5);
  o->have = true;
  char t[48];
  char *S = o->status;
  size_t N = sizeof(o->status);
  switch (st) {
  case 1:
    if (ttf > 0) {
      fmt_duration(ttf, t, sizeof(t));
      snprintf(S, N, "Charging, %s until full", t);
    } else
      snprintf(S, N, "Charging, time unknown");
    break;
  case 2:
    if (tte > 0) {
      fmt_duration(tte, t, sizeof(t));
      snprintf(S, N, "Discharging, %s remaining", t);
    } else
      snprintf(S, N, "Discharging, time unknown");
    break;
  case 3:
    snprintf(S, N, "Battery empty");
    break;
  case 4:
    snprintf(S, N, "Fully charged");
    break;
  case 5:
  case 6:
    snprintf(S, N, o->on_ac ? "Plugged in, not charging"
                            : "Discharging, time unknown");
    break;
  }
}

static void update_battery(void) {
  if (!(g_used & USE_BATTERY))
    return;
  static unsigned warned; // bit i: no battery for instance i; bit 31: upower
  struct { char dev[32]; BatInfo info; } cache[MANGOBAR_MAX_BATTERIES];
  int nc = 0;

  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->profile)
      continue;
    const MangoConfig *cfg = &b->profile->config;
    for (int i = 0; i < cfg->battery_count; i++) {
      const char *want = cfg->batteries[i].device;
      int c = 0;
      while (c < nc && strcmp(cache[c].dev, want) != 0)
        c++;
      if (c == nc && nc < MANGOBAR_MAX_BATTERIES) {
        snprintf(cache[nc].dev, sizeof(cache[nc].dev), "%s", want);
        query_battery(&g_batt_bus, want, &cache[nc].info);
        nc++;
      }
      if (c >= nc)
        c = nc - 1;
      const BatInfo *o = &cache[c].info;
      unsigned bit = 1u << i;
      if (o->have) {
        warned &= ~(bit | (1u << 31));
      } else if (o->fail == 1) {
        if (!(warned & (1u << 31)))
          fprintf(stderr, "mangobar: warning: UPower is not available or not "
                          "running, battery module is empty\n");
        warned |= 1u << 31;
      } else if (!(warned & bit)) {
        warned |= bit;
        fprintf(stderr, "mangobar: warning: no battery%s%s found via UPower, "
                        "battery module is empty\n",
                want[0] ? " " : "", want);
      }
      b->battery_present[i] = o->have;
      b->battery_pct[i] = o->pct;
      b->battery_watts[i] = o->watts;
      b->battery_on_ac[i] = o->have && o->on_ac;
      snprintf(b->battery_status[i], sizeof(b->battery_status[i]), "%s",
               o->status);
    }
  }
}

// Subscribe to UPower signals so state changes (plugged -> charging, ...) show
// up immediately instead of waiting for the next poll. Returns the bus fd.
static int battery_bus_prepare(void) {
  if (!g_batt_bus && sd_bus_default_system(&g_batt_bus) < 0) {
    g_batt_bus = NULL;
    return -1;
  }
  if (!g_batt_match) {
    if (sd_bus_add_match(g_batt_bus, NULL,
                         "type='signal',sender='org.freedesktop.UPower'", NULL,
                         NULL) < 0)
      return -1;
    g_batt_match = true;
  }
  return sd_bus_get_fd(g_batt_bus);
}

// Drain pending bus messages; returns true if the battery should be re-read.
static bool battery_bus_drain(void) {
  bool any = false;
  int r;
  if (!g_batt_bus)
    return false;
  while ((r = sd_bus_process(g_batt_bus, NULL)) > 0)
    any = true;
  if (r < 0) { // connection lost: reconnect on the next loop
    sd_bus_unref(g_batt_bus);
    g_batt_bus = NULL;
    g_batt_match = false;
    any = true;
  }
  return any;
}

// CPU load/usage. The percentage is a rate, so sampling windows shorter than
// 500ms are skipped to avoid noisy spikes from scroll-triggered refreshes.
static void update_cpu(void) {
  if (!(g_used & USE_CPU))
    return;
  uint64_t ms = now_ms();
  if (ms - last_cpu_ms < 500)
    return;
  last_cpu_ms = ms;
  static int stat_fd = -1, load_fd = -1;
  char sbuf[256];
  if (proc_read(&stat_fd, "/proc/stat", sbuf, sizeof(sbuf)) > 0) {
    char cpu[8];
    unsigned long long user, nice, system, idle;
    if (sscanf(sbuf, "%7s %llu %llu %llu %llu", cpu, &user, &nice, &system,
               &idle) == 5) {
      unsigned long long total = user + nice + system + idle;
      int pct = 0;
      if (cpu_prev_total && total > cpu_prev_total) {
        unsigned long long total_d = total - cpu_prev_total;
        unsigned long long idle_d = idle - cpu_prev_idle;
        if (idle_d > total_d)
          idle_d = total_d;
        pct = (int)(100 * (total_d - idle_d) / total_d);
      }
      cpu_prev_total = total;
      cpu_prev_idle = idle;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->cpu_pct = pct;
    }
  }
  char lbuf[64];
  if (proc_read(&load_fd, "/proc/loadavg", lbuf, sizeof(lbuf)) > 0) {
    double load1 = 0;
    if (sscanf(lbuf, "%lf", &load1) == 1) {
      // Round up to two decimals, matching loadavg's usual display.
      load1 = ceil(load1 * 100.0) / 100.0;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->cpu_load = load1;
    }
  }
}

static void update_mem(void) {
  if (!(g_used & USE_MEM))
    return;
  static int mem_fd = -1;
  char mbuf[2048];
  if (proc_read(&mem_fd, "/proc/meminfo", mbuf, sizeof(mbuf)) > 0) {
    long total = 0, avail = 0;
    const char *p = strstr(mbuf, "MemTotal:");
    if (p)
      total = strtol(p + 9, NULL, 10);
    p = strstr(mbuf, "MemAvailable:");
    if (p)
      avail = strtol(p + 13, NULL, 10);
    g_mem_ext = mem_fmt_ext(g_cfg.mem_format);
    g_mem_kb[0] = total, g_mem_kb[1] = avail;
    p = strstr(p ? p : mbuf, "SwapTotal:");
    g_mem_kb[2] = p ? strtol(p + 10, NULL, 10) : 0;
    p = p ? strstr(p, "SwapFree:") : NULL;
    g_mem_kb[3] = p ? strtol(p + 9, NULL, 10) : 0;
    int pct = total ? (int)(100 - (avail * 100 / total)) : 0;
    Bar *b;
    wl_list_for_each(b, &bar_list, link) b->mem_pct = pct;
  }
}

static void update_clock(void) {
  if (!(g_used & USE_CLOCK))
    return;
  const struct tm *tm = cached_tm();
  char ts[16];
  strftime(ts, sizeof(ts), "%H:%M", tm);
  Bar *b;
  wl_list_for_each(b, &bar_list, link) snprintf(b->time_str, sizeof(b->time_str), "%s", ts);
}

// Full refresh of every polled system module (startup and forced refreshes).
static void update_system_info(void) {
  update_cpu();
  update_mem();
  update_brightness();
  update_wireplumber();
  update_battery();
  update_network();
  update_clock();
}
