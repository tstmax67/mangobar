// ---------- System info (CPU / mem / backlight / volume / time) ----------
static unsigned long long cpu_prev_total, cpu_prev_idle;

// Re-read a small procfs file through a persistent fd (no fopen/FILE malloc).
static ssize_t proc_read(int *fd, const char *path, char *buf, size_t n) {
  if (*fd < 0 && (*fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
    return -1;
  ssize_t r = pread(*fd, buf, n - 1, 0);
  if (r < 0) {
    close(*fd);
    *fd = -1;
    return -1;
  }
  buf[r] = '\0';
  return r;
}
static uint64_t last_cpu_ms;

static void update_brightness() {
  if (!(g_used & USE_BACKLIGHT))
    return;
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    if (!bar->profile || !bar->rt)
      continue;
    ProfileRuntime *rt = bar->rt;
    const MangoConfig *cfg = &bar->profile->config;
    if (!rt->brightness_dev_init) {
      rt->brightness_dev_init = true;
      if (cfg->brightness_dev[0]) {
        snprintf(rt->brightness_dev, sizeof(rt->brightness_dev), "%.63s",
                 cfg->brightness_dev);
      } else {
        DIR *d = opendir("/sys/class/backlight");
        if (d) {
          struct dirent *e;
          while ((e = readdir(d))) {
            if (e->d_name[0] == '.')
              continue;
            char mb[512];
            snprintf(mb, sizeof(mb), "/sys/class/backlight/%s/max_brightness",
                     e->d_name);
            struct stat st;
            if (stat(mb, &st) == 0) {
              snprintf(rt->brightness_dev, sizeof(rt->brightness_dev),
                       "%.63s", e->d_name);
              break;
            }
          }
          closedir(d);
        }
      }
    }
    if (!rt->brightness_dev[0])
      continue;
    char p[256], mp[256];
    snprintf(p, sizeof(p), "/sys/class/backlight/%s/brightness",
             rt->brightness_dev);
    snprintf(mp, sizeof(mp), "/sys/class/backlight/%s/max_brightness",
             rt->brightness_dev);
    long b = 0, mb = 0;
    FILE *f = fopen(p, "r");
    if (f) {
      if (fscanf(f, "%ld", &b) != 1)
        b = 0;
      fclose(f);
    }
    FILE *f2 = fopen(mp, "r");
    if (f2) {
      if (fscanf(f2, "%ld", &mb) != 1)
        mb = 0;
      fclose(f2);
    }
    // Round to nearest: truncating shows 29% for e.g. 76/255
    bar->brightness_pct = mb ? (int)lround((double)b * 100 / mb) : 0;
  }
}

static void update_network(void);

// Create the udev monitor for backlight and network changes (called once).
static void udev_init(void) {
  if (g_udev)
    return;
  g_udev = udev_new();
  if (!g_udev)
    return;
  g_udev_mon = udev_monitor_new_from_netlink(g_udev, "udev");
  if (!g_udev_mon) {
    udev_unref(g_udev);
    g_udev = NULL;
    return;
  }
  udev_monitor_filter_add_match_subsystem_devtype(g_udev_mon, "backlight",
                                                  NULL);
  udev_monitor_filter_add_match_subsystem_devtype(g_udev_mon, "net", NULL);
  udev_monitor_enable_receiving(g_udev_mon);
  g_udev_fd = udev_monitor_get_fd(g_udev_mon);
}

// Handle a uevent: backlight changes mark the module dirty, network changes
// re-detect the active interface and redraw right away.
static void udev_dispatch(void) {
  if (!g_udev_mon)
    return;
  struct udev_device *dev = udev_monitor_receive_device(g_udev_mon);
  if (!dev)
    return;
  const char *action = udev_device_get_action(dev);
  const char *sysname = udev_device_get_sysname(dev);
  const char *subsys = udev_device_get_subsystem(dev);
  if (subsys && strcmp(subsys, "net") == 0) {
    update_network();
    Bar *b;
    wl_list_for_each(b, &bar_list, link) b->redraw = true;
  } else if (action && strcmp(action, "change") == 0 && sysname) {
    for (size_t i = 0; i < g_config_set.count; i++) {
      const MangoConfig *cfg = &g_config_set.profiles[i].config;
      if (!cfg->brightness_dev[0] ||
          strcmp(sysname, cfg->brightness_dev) == 0) {
        brightness_dirty = true;
        break;
      }
    }
  }
  udev_device_unref(dev);
}

// Network interface kind, mirroring the state classes exposed to CSS.
enum {
  NET_KIND_UNKNOWN = 0,
  NET_KIND_ETHERNET = 1,
  NET_KIND_WIFI = 2,
};

// True when the link is up (carrier present and the interface is running).
static bool iface_operstate_up(const char *ifn) {
  char p[512], st[16];
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/operstate", ifn);
  FILE *f = fopen(p, "r");
  if (!f)
    return false;
  bool up = fscanf(f, "%15s", st) == 1 && strcmp(st, "up") == 0;
  fclose(f);
  return up;
}

// Wireless interfaces expose a "wireless" (or "phy80211") sysfs node; fall
// back to the usual predictable interface-name prefixes when sysfs is absent.
static bool iface_is_wireless(const char *ifn) {
  char p[512];
  struct stat sb;
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/wireless", ifn);
  if (stat(p, &sb) == 0)
    return true;
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/phy80211", ifn);
  if (stat(p, &sb) == 0)
    return true;
  return strncmp(ifn, "wl", 2) == 0 || strstr(ifn, "wlan") ||
         strstr(ifn, "wifi");
}

// Read the SSID and signal level (dBm) of an associated wireless interface via
// the legacy wireless extensions ioctls. Leaves the SSID empty and *dbm at 0
// on wired links or when the driver has no WEXT support.
static void iface_wifi_info(const char *ifn, char *ssid, size_t ssidsz,
                            int *dbm) {
  if (ssid && ssidsz)
    ssid[0] = '\0';
  if (dbm)
    *dbm = 0;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return;
  struct iwreq wrq;

  if (ssid && ssidsz) {
    memset(&wrq, 0, sizeof(wrq));
    snprintf(wrq.ifr_ifrn.ifrn_name, sizeof(wrq.ifr_ifrn.ifrn_name), "%s", ifn);
    char buf[IW_ESSID_MAX_SIZE + 1];
    memset(buf, 0, sizeof(buf));
    wrq.u.essid.pointer = buf;
    wrq.u.essid.length = IW_ESSID_MAX_SIZE;
    wrq.u.essid.flags = 0;
    if (ioctl(fd, SIOCGIWESSID, &wrq) == 0) {
      size_t n = wrq.u.essid.length;
      if (n >= sizeof(buf))
        n = sizeof(buf) - 1;
      buf[n] = '\0';
      snprintf(ssid, ssidsz, "%s", buf);
    }
  }

  if (dbm) {
    memset(&wrq, 0, sizeof(wrq));
    snprintf(wrq.ifr_ifrn.ifrn_name, sizeof(wrq.ifr_ifrn.ifrn_name), "%s", ifn);
    struct iw_statistics stats;
    memset(&stats, 0, sizeof(stats));
    wrq.u.data.pointer = &stats;
    wrq.u.data.length = sizeof(stats);
    if (ioctl(fd, SIOCGIWSTATS, &wrq) == 0) {
      if (stats.qual.updated & IW_QUAL_DBM)
        *dbm = (signed char)stats.qual.level;
      else if ((signed char)stats.qual.level < 0)
        // Level not flagged as dBm but is negative, so treat it as dBm.
        *dbm = (signed char)stats.qual.level;
      else
        // Quality-only drivers: map the 0-100 quality onto -100..-50 dBm.
        *dbm = -100 + stats.qual.qual / 2;
    }
  }
  close(fd);
}

// IPv4 address currently assigned to the interface, as a dotted quad
// (e.g. 192.168.1.10). Empty string when the interface has no IPv4 address.
static void iface_ipaddr(const char *ifn, char *out, size_t outsz) {
  if (out && outsz)
    out[0] = '\0';
  if (!ifn || !*ifn || !out || !outsz)
    return;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return;
  struct ifreq ifr;
  memset(&ifr, 0, sizeof(ifr));
  snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifn);
  if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
    const struct sockaddr_in *sin = (const struct sockaddr_in *)&ifr.ifr_addr;
    if (inet_ntop(AF_INET, &sin->sin_addr, out, outsz) == NULL)
      out[0] = '\0';
  }
  close(fd);
}

// Detect the interface currently carrying traffic. Prefer the default-route
// interface with the lowest metric (so ethernet wins over wifi when both are
// plugged in), then any other interface that is up. Re-run on every poll so a
// link change (e.g. unplugging ethernet in favor of wifi) is picked up.
static void detect_active_iface(char *out, size_t outsz, int *kind) {
  char best[64] = "";
  long best_metric = -1;

  FILE *f = fopen("/proc/net/route", "r");
  if (f) {
    char line[256];
    if (fgets(line, sizeof(line), f) == NULL)
      line[0] = '\0'; // header; bail out of the loop below
    while (fgets(line, sizeof(line), f)) {
      char ifn[64], dst[16];
      long metric;
      // Columns: Iface Destination Gateway Flags RefCnt Use Metric Mask ...
      // A default route means the interface is the one carrying traffic.
      if (sscanf(line, "%63s %15s %*s %*s %*s %*s %ld", ifn, dst, &metric) ==
              3 &&
          strcmp(dst, "00000000") == 0 &&
          (best_metric < 0 || metric < best_metric)) {
        best_metric = metric;
        snprintf(best, sizeof(best), "%.63s", ifn);
      }
    }
    fclose(f);
  }

  if (!best[0]) {
    DIR *d = opendir("/sys/class/net");
    if (d) {
      struct dirent *e;
      while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strcmp(e->d_name, "lo") == 0)
          continue;
        if (!iface_operstate_up(e->d_name))
          continue;
        snprintf(best, sizeof(best), "%.63s", e->d_name);
        break;
      }
      closedir(d);
    }
  }

  if (best[0]) {
    snprintf(out, outsz, "%s", best);
    *kind = iface_is_wireless(best) ? NET_KIND_WIFI : NET_KIND_ETHERNET;
  } else {
    out[0] = '\0';
    *kind = NET_KIND_UNKNOWN;
  }
}

// True when any network format (or the tooltip) uses {up}/{down}.
static bool net_wants_speed(bool bar_only) {
  const MangoTooltipFormat *tf = bar_only ? NULL : tooltip_cfg("network");
  const char *f[] = {g_cfg.network_format, g_cfg.network_format_wifi,
                     g_cfg.network_format_ethernet,
                     g_cfg.network_format_disconnected,
                     hover_cfg("network") ? hover_cfg("network") : "",
                     tf && tf->fmt[0] ? tf->fmt : ""};
  for (size_t i = 0; i < LENGTH(f); i++)
    if (strstr(f[i], "{up}") || strstr(f[i], "{down}"))
      return true;
  return false;
}

// Network: active interface name + link state + optional speed
static void update_network(void) {
  if (!(g_used & USE_NET))
    return;
  char ifname[64];
  int kind = NET_KIND_UNKNOWN;
  detect_active_iface(ifname, sizeof(ifname), &kind);
  bool up = ifname[0] != '\0';

  // SSID / signal strength are only meaningful for an associated wireless
  // link; both stay empty/-1 otherwise.
  char ssid[64] = "";
  int dbm = 0;
  if (up && kind == NET_KIND_WIFI)
    iface_wifi_info(ifname, ssid, sizeof(ssid), &dbm);

  // Internal IPv4 address of the active interface (empty when unaddressed).
  char ipaddr[64] = "";
  if (up)
    iface_ipaddr(ifname, ipaddr, sizeof(ipaddr));

  // Smooth the instantaneous RSSI so the icon does not flap between adjacent
  // levels; phones average the reading in much the same way.
  static int smooth_dbm;
  static char smooth_if[64];
  bool signal_valid = dbm != 0;
  if (signal_valid) {
    if (strcmp(smooth_if, ifname) != 0)
      smooth_dbm = dbm;
    else
      smooth_dbm += (dbm - smooth_dbm) / 3;
    snprintf(smooth_if, sizeof(smooth_if), "%s", ifname);
  } else {
    smooth_if[0] = '\0';
  }

  Bar *b;
  bool need_speed = net_wants_speed(false);
  g_net_bar_speed = net_wants_speed(true);
  int nai = alt_index("network");
  wl_list_for_each(b, &bar_list, link) {
    if (nai >= 0 && b->alt_on[nai])
      need_speed = true;
    snprintf(b->net_ifname, sizeof(b->net_ifname), "%s", ifname);
    snprintf(b->net_ipaddr, sizeof(b->net_ipaddr), "%s", ipaddr);
    snprintf(b->net_ssid, sizeof(b->net_ssid), "%s", ssid);
    b->net_up = up;
    b->net_kind = kind;
    b->net_signal_valid = signal_valid;
    b->net_dbm = smooth_dbm;
  }
  if (!ifname[0]) {
    wl_list_for_each(b, &bar_list, link) b->net_rx_kbps = b->net_tx_kbps = 0;
    return;
  }
  if (!need_speed)
    return;

  // Read rx/tx bytes from /proc/net/dev and compute delta speed
  static uint64_t prev_rx, prev_tx;
  static char prev_ifname[64];
  static double last_sec;
  uint64_t rx = 0, tx = 0;
  FILE *f = fopen("/proc/net/dev", "r");
  if (f) {
    char line[512];
    if (fgets(line, sizeof(line), f) == NULL ||
        fgets(line, sizeof(line), f) == NULL)
      line[0] = '\0'; // two header lines
    while (fgets(line, sizeof(line), f)) {
      char ifn[64];
      unsigned long long r, t;
      if (sscanf(line, "%31[^:]: %llu %*u %*u %*u %*u %*u %*u %*u %llu",
                 ifn, &r, &t) == 3 && strcmp(ifn, ifname) == 0) {
        rx = (uint64_t)r;
        tx = (uint64_t)t;
        break;
      }
    }
    fclose(f);
  }

  double now = (double)now_ms() / 1000.0;
  if (prev_ifname[0] && strcmp(prev_ifname, ifname) == 0 && last_sec > 0) {
    double dt = now - last_sec;
    if (dt >= 0.5) {
      double rx_kbps = (double)(rx - prev_rx) / dt / 1024.0;
      double tx_kbps = (double)(tx - prev_tx) / dt / 1024.0;
      wl_list_for_each(b, &bar_list, link) {
        b->net_rx_kbps = rx_kbps;
        b->net_tx_kbps = tx_kbps;
      }
    }
  }
  prev_rx = rx;
  prev_tx = tx;
  snprintf(prev_ifname, sizeof(prev_ifname), "%s", ifname);
  last_sec = now;
}
