static uint64_t fnv_mix(uint64_t h, const void *p, size_t n) {
  const uint8_t *b = p;
  while (n--) {
    h ^= *b++;
    h *= 1099511628211ULL;
  }
  return h;
}

// True if a strftime format shows seconds (needs a per-second redraw).
static bool fmt_has_seconds(const char *f) {
  for (; *f; f++) {
    if (*f != '%')
      continue;
    f++;
    while (*f && strchr("_-0^#EO123456789", *f))
      f++;
    if (!*f)
      break;
    if (strchr("SsTXcrN", *f))
      return true;
  }
  return false;
}

// Hash of everything the interval polls feed into the bar's text. If it did
// not change, the redraw would produce an identical frame.
static uint64_t bar_poll_hash(const Bar *b, const MangoConfig *cfg) {
  uint64_t h = 1469598103934665603ULL;
#define HMIX(x) h = fnv_mix(h, &(x), sizeof(x))
#define HSTR(x) h = fnv_mix(h, (x), strlen(x) + 1)
  int nai = alt_index("network");
  bool spd = g_net_bar_speed || (nai >= 0 && b->alt_on[nai]);
  long rx = spd ? lround(b->net_rx_kbps * 100.0) : 0;
  long tx = spd ? lround(b->net_tx_kbps * 100.0) : 0;
  long ld = lround(b->cpu_load * 100.0);
  HMIX(b->cpu_pct); HMIX(ld); HMIX(b->mem_pct); long mk[2] = {g_mem_ext ? g_mem_kb[1] >> 10 : 0, g_mem_ext ? g_mem_kb[3] >> 10 : 0}; HMIX(mk);
  HMIX(b->brightness_pct); HMIX(b->wireplumber_pct);
  HMIX(b->wireplumber_muted); HMIX(b->wireplumber_available);
  HMIX(b->wireplumber_bt); HMIX(b->wireplumber_kind);
  for (int i = 0; i < MANGOBAR_MAX_BATTERIES; i++) {
    HMIX(b->battery_pct[i]); HMIX(b->battery_present[i]);
    HMIX(b->battery_on_ac[i]); HMIX(b->battery_watts[i]); HSTR(b->battery_status[i]);
  }
  HMIX(b->net_up); HMIX(b->net_kind); HMIX(b->net_dbm);
  HMIX(b->net_signal_valid); HMIX(rx); HMIX(tx);
  HSTR(b->net_ifname); HSTR(b->net_ssid); HSTR(b->net_ipaddr);
  HSTR(b->time_str);
  bool secs = fmt_has_seconds(cfg->clock_time_format) ||
              fmt_has_seconds(cfg->clock_date_format);
  for (int i = 0; i < cfg->alt_count && i < MANGOBAR_MAX_ALTS && !secs; i++)
    secs = fmt_has_seconds(cfg->alts[i].fmt);
  for (int i = 0; i < cfg->hover_count && !secs; i++)
    secs = fmt_has_seconds(cfg->hovers[i].fmt);
  time_t t = wall_sec();
  long unit = secs ? (long)t : (long)(t / 60); // minute-level otherwise
  HMIX(unit);
#undef HMIX
#undef HSTR
  return h;
}

// Effective polling interval (seconds) for a polled module: a positive
// per-module override wins, otherwise the global "sys-interval" applies.
// Always returns at least 1 so callers can compare directly against it.
static time_t last_slow_sec, last_batt_sec, last_clock_sec;
static int g_ipc_retry_s = 2; // reconnect delay, backs off to 30 s
static uint64_t g_last_tip_ms; // last live tooltip refresh
#define TRAY_REFRESH_S 600 // safety net only: removals arrive as signals

// Round a poll time down to a multiple of its interval so polled modules with
// related intervals (1/2/5/10 s ...) become due in the same wakeup instead of
// drifting apart and waking the process separately.
static time_t tick_grid(time_t sec, int interval) {
  return interval > 1 ? sec - sec % interval : sec;
}
static int effective_interval(int override_sec) {
  int base = g_config_set.profiles[0].config.sys_interval;
  if (base <= 0)
    base = 1;
  return override_sec > 0 ? override_sec : base;
}

// ---- Custom modules run asynchronously: the command's stdout is a pipe in the
// poll set, so a slow script never blocks drawing or input. A job that is still
// running after CUSTOM_TIMEOUT_MS is killed (with its process group).
#define CUSTOM_JOBS_MAX 8
#define CUSTOM_TIMEOUT_MS 10000
extern char **environ;
typedef struct {
  pid_t pid; // 0 = free slot
  int fd;
  size_t pi;
  int ci;
  size_t len;
  uint64_t start_ms;
  char exec[256];
  char buf[256];
} CustomJob;
static CustomJob g_jobs[CUSTOM_JOBS_MAX];

static CustomJob *custom_job_find(size_t pi, int ci) {
  for (int i = 0; i < CUSTOM_JOBS_MAX; i++)
    if (g_jobs[i].pid && g_jobs[i].pi == pi && g_jobs[i].ci == ci)
      return &g_jobs[i];
  return NULL;
}

static void custom_job_start(size_t pi, int ci, MangoCustomModule *cm) {
  cm->last_run_ms = now_ms(); // paces the interval even if the spawn fails
  CustomJob *j = NULL;
  for (int i = 0; i < CUSTOM_JOBS_MAX && !j; i++)
    if (!g_jobs[i].pid)
      j = &g_jobs[i];
  if (!j)
    return;
  int p[2];
  if (pipe2(p, O_CLOEXEC | O_NONBLOCK) < 0)
    return;
  posix_spawn_file_actions_t fa;
  posix_spawnattr_t at;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&fa, p[1], 1);
  posix_spawnattr_init(&at);
  sigset_t none, def;
  sigemptyset(&none);
  sigemptyset(&def);
  sigaddset(&def, SIGCHLD); // we ignore SIGCHLD; the shell must not inherit it
  posix_spawnattr_setsigmask(&at, &none);
  posix_spawnattr_setsigdefault(&at, &def);
  posix_spawnattr_setpgroup(&at, 0);
  posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF |
                                    POSIX_SPAWN_SETPGROUP);
  char *argv[] = {"sh", "-c", cm->exec, NULL};
  pid_t pid;
  int rc = posix_spawn(&pid, "/bin/sh", &fa, &at, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&at);
  close(p[1]);
  if (rc != 0) {
    close(p[0]);
    return;
  }
  j->pid = pid;
  j->fd = p[0];
  j->pi = pi;
  j->ci = ci;
  j->len = 0;
  j->start_ms = cm->last_run_ms;
  snprintf(j->exec, sizeof(j->exec), "%s", cm->exec);
}

// Store a finished job's output. Returns true when the module text changed.
// The config may have been reloaded meanwhile: only apply to the same command.
static bool custom_job_finish(CustomJob *j) {
  size_t n = j->len;
  while (n > 0 && (j->buf[n - 1] == '\n' || j->buf[n - 1] == '\r' ||
                   j->buf[n - 1] == ' ' || j->buf[n - 1] == '\t'))
    n--;
  j->buf[n] = '\0';
  bool changed = false;
  if (j->pi < g_config_set.count) {
    MangoConfig *cfg = &g_config_set.profiles[j->pi].config;
    if (j->ci < cfg->custom_count) {
      MangoCustomModule *cm = &cfg->customs[j->ci];
      if (cm->enabled && !strcmp(cm->exec, j->exec) &&
          strcmp(cm->output, j->buf) != 0) {
        snprintf(cm->output, sizeof(cm->output), "%s", j->buf);
        changed = true;
      }
    }
  }
  close(j->fd);
  j->fd = -1;
  j->pid = 0;
  return changed;
}

// Read available output, finish jobs at EOF, kill overdue ones.
static bool custom_jobs_service(void) {
  bool changed = false;
  uint64_t now = now_ms();
  for (int i = 0; i < CUSTOM_JOBS_MAX; i++) {
    CustomJob *j = &g_jobs[i];
    if (!j->pid)
      continue;
    for (;;) {
      char tmp[256];
      ssize_t r = read(j->fd, tmp, sizeof(tmp));
      if (r > 0) {
        size_t room = sizeof(j->buf) - 1 - j->len;
        size_t c = (size_t)r < room ? (size_t)r : room;
        memcpy(j->buf + j->len, tmp, c);
        j->len += c;
        continue; // keep draining (excess output is dropped)
      }
      if (r == 0) {
        if (custom_job_finish(j))
          changed = true;
      } else if (errno == EINTR) {
        continue;
      } else if (errno != EAGAIN) {
        kill(-j->pid, SIGKILL);
        close(j->fd);
        j->fd = -1;
        j->pid = 0;
      }
      break;
    }
    if (j->pid && now - j->start_ms >= CUSTOM_TIMEOUT_MS) {
      kill(-j->pid, SIGKILL);
      close(j->fd);
      j->fd = -1;
      j->pid = 0;
    }
  }
  return changed;
}

// Add running jobs' pipes to the poll set; returns the new fd count.
static int custom_jobs_pollfds(struct pollfd *fds, int n) {
  for (int i = 0; i < CUSTOM_JOBS_MAX; i++)
    if (g_jobs[i].pid)
      fds[n++] = (struct pollfd){.fd = g_jobs[i].fd, .events = POLLIN};
  return n;
}

// True if the config places a module id in [lo, hi] in any module list.
static bool cfg_has_modules(const MangoConfig *cfg, int lo, int hi) {
  for (int f = 0; f <= cfg->layout_count; f++)
    for (int g = 0; g < 3; g++) {
      int count;
      const int *order = mango_layout_order(cfg, f, g, &count);
      for (int i = 0; i < count; i++)
        if (order[i] >= lo && order[i] <= hi)
          return true;
    }
  return false;
}

// Whether any active bar currently uses this profile.
static bool profile_has_active_bar(const MangoConfigProfile *profile) {
  Bar *b;
  wl_list_for_each(b, &bar_list, link)
    if (b->active && b->profile == profile)
      return true;
  return false;
}

// Force a profile's custom modules to run on the next refresh.
static void profile_custom_force_refresh(MangoConfigProfile *profile) {
  MangoConfig *cfg = &profile->config;
  for (int i = 0; i < cfg->custom_count; i++)
    cfg->customs[i].last_run_ms = 0;
}

// Refresh due custom modules; returns true when any output changed.
static bool update_custom_modules(void) {
  bool changed = custom_jobs_service();
  uint64_t now = now_ms();
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfigProfile *profile = &g_config_set.profiles[pi];
    if (!profile_has_active_bar(profile))
      continue;
    MangoConfig *cfg = &profile->config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || !cm->exec[0] ||
          !cfg_has_modules(cfg, M_CUSTOM + i, M_CUSTOM + i))
        continue;
      bool sig_dirty = custom_signal_dirty[pi][i];
      if (custom_job_find(pi, i))
        continue; // still running: a pending signal stays queued
      custom_signal_dirty[pi][i] = 0;
      uint64_t due = (uint64_t)(cm->interval > 0 ? cm->interval : 0) * 1000u;
      if (sig_dirty || cm->last_run_ms == 0 ||
          (due > 0 && now - cm->last_run_ms >= due))
        custom_job_start(pi, i, cm);
    }
  }
  return changed;
}

static void tray_set_dirty() {
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    b->redraw = true;
    b->tray_hotspot_count = 0;
  }
}

static void custom_signal_handler(int signo) {
  for (int i = 0; i < custom_signal_count; i++) {
    if (custom_signal_map[i].signo == signo)
      custom_signal_dirty[custom_signal_map[i].pi][custom_signal_map[i].ci] = 1;
  }
  if (signal_fd >= 0) {
    uint64_t one = 1;
    ssize_t r = write(signal_fd, &one, sizeof(one));
    (void)r;
  }
}

// Install SIGRTMIN+N handlers for custom modules that declare a "signal".
static void register_custom_signals(void) {
  if (signal_fd < 0)
    signal_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (signal_fd < 0)
    return;
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfig *cfg = &g_config_set.profiles[pi].config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || cm->signal <= 0)
        continue;
      int signo = SIGRTMIN + cm->signal;
      if (signo > SIGRTMAX) {
        IPC_LOG("[signal] config[%zu] custom-%s: signal %d out of range (max %d)\n",
                pi, cm->name, cm->signal, SIGRTMAX - SIGRTMIN);
        continue;
      }
      if (custom_signal_count <
          MANGOBAR_MAX_CONFIGS * MANGOBAR_MAX_CUSTOM) {
        custom_signal_map[custom_signal_count].signo = signo;
        custom_signal_map[custom_signal_count].pi = (int)pi;
        custom_signal_map[custom_signal_count].ci = i;
        custom_signal_count++;
      }
      struct sigaction sa;
      memset(&sa, 0, sizeof(sa));
      sa.sa_handler = custom_signal_handler;
      sigemptyset(&sa.sa_mask);
      sa.sa_flags = SA_RESTART;
      sigaction(signo, &sa, NULL);
      IPC_LOG("[signal] config[%zu] custom-%s registered on SIGRTMIN+%d (%d)\n",
              pi, cm->name, cm->signal, signo);
    }
  }
}

// Recompute g_used and start backends the first time a bar needs them
// (PipeWire thread, udev monitor, tray D-Bus host).
static void sync_used_modules(void) {
  unsigned used = 0;
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->active || !b->profile)
      continue;
    const MangoConfig *c = &b->profile->config;
#define USES(id, bit)                                                          \
  if (cfg_has_modules(c, id, id))                                              \
  used |= bit
    USES(M_CPU, USE_CPU);
    USES(M_MEM, USE_MEM);
    USES(M_NETWORK, USE_NET);
    USES(M_BRIGHTNESS, USE_BACKLIGHT);
    USES(M_WIREPLUMBER, USE_VOLUME);
    USES(M_CLOCK_TIME, USE_CLOCK);
    USES(M_CLOCK_DATE, USE_CLOCK);
    USES(M_TRAY, USE_TRAY);
    USES(M_MPD, USE_MPD);
#undef USES
    if (cfg_has_modules(c, M_BATTERY, M_BATTERY + MANGOBAR_MAX_BATTERIES - 1))
      used |= USE_BATTERY;
  }
  if (used == g_used)
    return;
  if (used & ~g_used)
    sys_refresh = true; // sample newly shown modules now
  g_used = used;
  if (used & (USE_NET | USE_BACKLIGHT))
    udev_init();
  if (used & USE_VOLUME)
    wpa_init();
  static bool tray_tried;
  if ((used & USE_TRAY) && !tray_tried) {
    tray_tried = true;
    tray = tray_init(tray_set_dirty);
  }
}

// Seconds between clock text changes on the visible bars: 1 or 60.
static int clock_unit(void) {
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->active || !b->profile)
      continue;
    const MangoConfig *c = &b->profile->config;
    if (fmt_has_seconds(c->clock_time_format) ||
        fmt_has_seconds(c->clock_date_format))
      return 1;
    for (int i = 0; i < c->alt_count && i < MANGOBAR_MAX_ALTS; i++)
      if (fmt_has_seconds(c->alts[i].fmt))
        return 1;
    for (int i = 0; i < c->hover_count; i++)
      if (fmt_has_seconds(c->hovers[i].fmt))
        return 1;
  }
  return 60;
}

static time_t last_cpu_sec, last_mem_sec, last_net_sec;
static time_t last_tray_refresh;

// ms from now until wall-clock second `due` (0 if already past).
static int ms_until(time_t due) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  long long d = (long long)due * 1000 -
                ((long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
  if (d < 0)
    d = 0;
  if (d > 60000)
    d = 60000;
  return (int)d + 2;
}

static void cap_ms(int *t, int v) {
  if (v < *t)
    *t = v;
}

// Give unused heap and library pages back to the kernel on a timer, so it does
// not depend on a tooltip or menu having been opened. After the first pass the
// size is only checked, and pages are dropped again only if it has grown.
#define TRIM_FIRST_MS 5000   // let startup finish first
#define TRIM_CHECK_MS 30000
#define TRIM_GROW_KB 1536
static uint64_t g_trim_at;  // next check, 0 = not scheduled yet
static long g_trim_base_kb; // settled size after a pass, 0 = not measured yet
static bool g_trimmed;      // the first pass has run

static long rss_kb(void) {
  static int fd = -2;
  if (fd == -2)
    fd = open("/proc/self/statm", O_RDONLY | O_CLOEXEC);
  char b[96];
  ssize_t r = fd >= 0 ? pread(fd, b, sizeof(b) - 1, 0) : -1;
  if (r <= 0)
    return 0;
  b[r] = '\0';
  long size = 0, rss = 0;
  if (sscanf(b, "%ld %ld", &size, &rss) != 2)
    rss = 0;
  return rss * (sysconf(_SC_PAGESIZE) / 1024);
}

static void release_memory(uint64_t now) {
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  drop_clean_file_pages();
  g_trimmed = true;
  g_trim_base_kb = 0; // measure once the hot pages have faulted back in
  g_trim_at = now + TRIM_CHECK_MS;
}

static void trim_tick(uint64_t now) {
  if (!g_trim_at)
    g_trim_at = now + TRIM_FIRST_MS;
  if (now < g_trim_at || tip.shown || popup.open)
    return;
  g_trim_at = now + TRIM_CHECK_MS;
  if (!g_trimmed)
    release_memory(now);
  else if (!g_trim_base_kb)
    g_trim_base_kb = rss_kb();
  else if (rss_kb() > g_trim_base_kb + TRIM_GROW_KB)
    release_memory(now);
}

// Release memory that is only needed while drawing. Returns true while more
// housekeeping is still pending (so the loop wakes for it).
static bool panel_is_open(void);
static bool idle_trim(uint64_t now) {
  bool pending = false;
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    for (int i = 1; i < MANGOBAR_BUF_POOL; i++) { // spare buffers
      if (!b->buf[i] || b->buf_busy[i])
        continue;
      if (now - b->buf_used_ms[i] >= SHM_IDLE_MS)
        bar_buf_free_one(b, i);
      else
        pending = true;
    }
  }
  if (g_pango_live) {
    if (tip.shown || popup.open || panel_is_open() || now - g_pango_ms < PANGO_IDLE_MS) {
      pending = true;
    } else {
      g_pango_live = false;
      pango_cairo_font_map_set_default(NULL); // drop the font map + caches
      release_memory(now);
    }
  }
  trim_tick(now);
  if (!g_trimmed)
    pending = true;
  for (int i = 0; i < SHM_SLOTS; i++)
    if (shm_slots[i].buf)
      pending = true;
  return pending;
}

// Longest the loop may sleep: the nearest deadline of anything that is in use.
// Network: follows net_interval, else sys_interval.
static int net_interval_sec(const MangoConfig *pc) {
  return effective_interval(pc->net_interval);
}

static int poll_timeout_ms(const MangoConfig *pc, bool trim_pending) {
  int t = 30000; // safety net (e.g. after suspend)
  time_t sec = wall_sec();
  // Backlight, volume and battery follow sys_interval (backlight/volume are
  // also event driven).
  if (g_used & (USE_BACKLIGHT | USE_VOLUME))
    cap_ms(&t, ms_until(last_slow_sec + effective_interval(0)));
  if (g_used & USE_BATTERY)
    cap_ms(&t, ms_until(last_batt_sec + effective_interval(0)));
  if (g_used & USE_CLOCK) {
    if (clock_unit() == 1)
      cap_ms(&t, ms_until(last_clock_sec + effective_interval(0)));
    else
      cap_ms(&t, ms_until((sec / 60 + 1) * 60));
  }
  if (g_used & USE_CPU)
    cap_ms(&t, ms_until(last_cpu_sec + effective_interval(pc->cpu_interval)));
  if (g_used & USE_MEM)
    cap_ms(&t, ms_until(last_mem_sec + effective_interval(pc->mem_interval)));
  if (g_used & USE_NET)
    cap_ms(&t, ms_until(last_net_sec + net_interval_sec(pc)));
  if (tray)
    cap_ms(&t, ms_until(last_tray_refresh + TRAY_REFRESH_S));
  if (ipc_fd < 0)
    cap_ms(&t, g_ipc_retry_s * 1000);
  for (int i = 0; i < CUSTOM_JOBS_MAX; i++)
    if (g_jobs[i].pid) {
      uint64_t end = g_jobs[i].start_ms + CUSTOM_TIMEOUT_MS, tn = now_ms();
      cap_ms(&t, end > tn ? (int)(end - tn) : 0);
    }
  if (trim_pending)
    cap_ms(&t, 1000);
  if (tip.surface && tip.shown && pointer_bar && pointer_bar == tip.bar &&
      !popup.open) {
    uint64_t tn = now_ms(), due = g_last_tip_ms + 1000;
    cap_ms(&t, due > tn ? (int)(due - tn) + 1 : 1);
  }
  uint64_t now = now_ms();
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfigProfile *profile = &g_config_set.profiles[pi];
    if (!profile_has_active_bar(profile))
      continue;
    MangoConfig *cfg = &profile->config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || !cm->exec[0] ||
          !cfg_has_modules(cfg, M_CUSTOM + i, M_CUSTOM + i))
        continue;
      if (!cm->last_run_ms)
        cap_ms(&t, 100);
      else if (cm->interval > 0) {
        uint64_t due = cm->last_run_ms + (uint64_t)cm->interval * 1000u;
        cap_ms(&t, due > now ? (int)(due - now < 60000 ? due - now : 60000) : 0);
      }
    }
  }
  return t;
}
