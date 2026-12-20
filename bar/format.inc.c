// ---------- Format helpers ----------

#define LENGTH(x) (sizeof(x) / sizeof((x)[0]))

typedef struct {
  const char *key;
  const char *value;
} FmtArg;

static void format_expand(const char *fmt, const FmtArg *args, size_t nargs,
                          char *out, size_t outsz) {
  size_t o = 0;
  const char *p = fmt ? fmt : "";
  while (*p && o + 1 < outsz) {
    size_t i = 0;
    while (i < nargs && strncmp(p, args[i].key, strlen(args[i].key)) != 0)
      i++;
    if (i == nargs) {
      out[o++] = *p++;
      continue;
    }
    const char *v = args[i].value ? args[i].value : "";
    if (!*v)
      while (o > 0 && out[o - 1] == ' ')
        o--;
    size_t n = strlen(v);
    if (n > outsz - 1 - o)
      n = outsz - 1 - o;
    memcpy(out + o, v, n);
    o += n;
    p += strlen(args[i].key);
  }
  out[o] = '\0';
}

// strftime() into `dst`. When strftime returns 0 (empty format, or the result
// does not fit) the buffer contents are undefined, which showed up as garbage
// characters in the clock; always leave a valid (possibly empty) string.
static void format_time(char *dst, size_t n, const char *fmt,
                        const struct tm *tm) {
  if (n == 0)
    return;
  dst[0] = '\0';
  if (!fmt || !*fmt || !tm)
    return;
  if (strftime(dst, n, fmt, tm) == 0)
    dst[0] = '\0';
}

static void format_value_full(const char *fmt, const char *value,
                              const char *load, const char *icon, char *out,
                              size_t outsz) {
  if (!fmt || !*fmt) {
    snprintf(out, outsz, "%s", value ? value : "");
    return;
  }
  const FmtArg args[] = {{"{}", value},
                         {"{percent}", value},
                         {"{load}", load ? load : value},
                         {"{usage}", value},
                         {"{volume}", value},
                         {"{title}", value},
                         {"{layout}", value},
                         {"{ifname}", value},
                         {"{icon}", icon}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

static void format_value(const char *fmt, const char *value, const char *icon,
                         char *out, size_t outsz) {
  format_value_full(fmt, value, NULL, icon, out, outsz);
}

static void format_int(const char *fmt, int value, const char *icon, char *out,
                       size_t outsz) {
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%d", value);
  format_value(fmt, tmp, icon, out, outsz);
}

// Memory (kB from /proc/meminfo): total, avail, swap total, swap free.
static long g_mem_kb[4];
static bool g_net_bar_speed; // bar formats use {up}/{down} (redraw hash only)
static bool g_mem_ext; // bar format uses sizes (redraw hash only)

static bool mem_fmt_ext(const char *f) {
  return f && (strstr(f, "{t") || strstr(f, "{u") || strstr(f, "{a") ||
               strstr(f, "{s"));
}

static void format_mem(const char *fmt, int pct, char *out, size_t outsz) {
  if (!mem_fmt_ext(fmt)) {
    format_int(fmt, pct, "", out, outsz);
    return;
  }
  const char *u = g_cfg.mem_unit;
  int prec = strcmp(u, "B") && strcmp(u, "KiB") && strcmp(u, "MiB");
  double div = !strcmp(u, "B") ? 1.0 / 1024 : !strcmp(u, "KiB") ? 1.0
             : !strcmp(u, "MiB") ? 1024.0 : !strcmp(u, "TiB") ? 1073741824.0
             : 1048576.0; // GiB (default)
  long t = g_mem_kb[0], a = g_mem_kb[1], st = g_mem_kb[2], sf = g_mem_kb[3];
  double v[6] = {t / div, (t - a) / div, a / div,
                 st / div, (st - sf) / div, sf / div};
  char b[6][24], sp[8], p[16];
  for (int i = 0; i < 6; i++)
    snprintf(b[i], sizeof(b[i]), "%.*f", prec, v[i]);
  snprintf(sp, sizeof(sp), "%ld", st ? (st - sf) * 100 / st : 0L);
  snprintf(p, sizeof(p), "%d", pct);
  const FmtArg args[] = {{"{}", p},           {"{percent}", p},
                         {"{swapPercentage}", sp}, {"{total}", b[0]},
                         {"{swapTotal}", b[3]},    {"{used}", b[1]},
                         {"{swapUsed}", b[4]},     {"{avail}", b[2]},
                         {"{swapAvail}", b[5]}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Battery format: {percent}, {icon}, {status}, {ac} (plug icon), {power} (W)
static void format_battery(const char *fmt, int percent, const char *status,
                           const char *icon, const char *ac, double watts,
                           char *out, size_t outsz) {
  char pct[16], pw[16];
  snprintf(pct, sizeof(pct), "%d", percent);
  snprintf(pw, sizeof(pw), "%.1f", watts);
  const FmtArg args[] = {{"{}", pct},
                         {"{percent}", pct},
                         {"{icon}", icon},
                         {"{status}", status},
                         {"{ac}", ac},
                         {"{power}", pw}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Pick an icon from a level array based on percent (0..100)
static const char *level_icon(const char icons[][16], int count, int pct) {
  if (count <= 0)
    return "";
  int idx = pct * count / 101;
  if (idx >= count)
    idx = count - 1;
  if (idx < 0)
    idx = 0;
  return icons[idx];
}

// Icon for the battery state; empty icon-charging/icon-full fall back to the
// level icon from "icons".
static const char *battery_icon(const MangoBatteryCfg *bc, const char *status,
                                int pct) {
  if (strncmp(status, "Charging", 8) == 0 && bc->icon_charging[0])
    return bc->icon_charging;
  if (strncmp(status, "Fully", 5) == 0 && bc->icon_full[0])
    return bc->icon_full;
  return level_icon(bc->icons, bc->icon_count, pct);
}

// Detected class of the active sink (see wpa_refresh)
enum { WPA_KIND_OTHER = 0, WPA_KIND_HEADPHONE, WPA_KIND_SPEAKER };

// Pick the "format-icons" level icon for the active sink. `kind` is the
// detected device class (WPA_KIND_*); sets missing from the config fall back
// to "default".
static const char *wireplumber_level_icon(bool bt, int kind, int pct) {
  int k = WPI_DEFAULT;
  if (bt) {
    if (kind == WPA_KIND_HEADPHONE)
      k = WPI_BT_EARPHONE;
    else if (kind == WPA_KIND_SPEAKER)
      k = WPI_BT_SPEAKER;
  } else {
    if (kind == WPA_KIND_HEADPHONE)
      k = WPI_HEADPHONE;
    else if (kind == WPA_KIND_SPEAKER)
      k = WPI_SPEAKER;
  }
  const IconSet *set = &g_cfg.wireplumber_format_icons[k];
  if (set->count <= 0)
    set = &g_cfg.wireplumber_format_icons[WPI_DEFAULT];
  return level_icon(set->icons, set->count, pct);
}

// {icon} while disconnected: the "default" entry of "format-icons" as set in
// the config (lowest level), or nothing when the config does not set it (the
// built-in default icons are not used here).
static const char *wireplumber_disconnected_icon(void) {
  const IconSet *set = &g_cfg.wireplumber_format_icons[WPI_DEFAULT];
  return g_cfg.wireplumber_default_icons_set && set->count > 0 ? set->icons[0]
                                                               : "";
}

// Volume format: {volume}/{percent}/{icon} plus {bt} (bluetooth sink)
static void format_wireplumber(const char *fmt, int pct, const char *icon,
                          const char *bt, char *out, size_t outsz) {
  char p[16];
  snprintf(p, sizeof(p), "%d", pct);
  const FmtArg args[] = {{"{}", p},
                         {"{volume}", p},
                         {"{percent}", p},
                         {"{icon}", icon},
                         {"{bluetooth}", bt},
                         {"{bt}", bt}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Speed units: KB/s under 1MB/s, otherwise MB/s
static void format_speed(double kbps, char *out, size_t outsz) {
  if (kbps >= 1024.0)
    snprintf(out, outsz, "%.1fMB/s", kbps / 1024.0);
  else
    snprintf(out, outsz, "%.0fKB/s", kbps);
}

// Expand a network format. {ifname}/{} carry the interface name, {ipaddr}/{ip}
// the interface's IPv4 address, {ssid} the wireless SSID, {signal} the strength
// icon and {strength} the strength percent, {status} is
// "connected"/"disconnected", {type} is "wifi"/"ethernet" (empty otherwise),
// {icon} is the interface icon and {down}/{up} are the speed-mode values.
static void format_network(const char *fmt, const char *ifname,
                           const char *ipaddr, const char *ssid,
                           const char *signal, const char *strength,
                           const char *down, const char *up, const char *status,
                           const char *type, const char *icon, char *out,
                           size_t outsz) {
  bool conn = status[0] == 'c';
  if (!ifname[0])
    ifname = "none";
  if (!ipaddr[0])
    ipaddr = conn ? "n/a" : "none";
  if (!ssid[0])
    ssid = conn ? "n/a" : "none";
  if (!type[0])
    type = conn ? "unknown" : "none";
  const FmtArg args[] = {
      // Longer keys first: format_expand matches by prefix.
      {"{signal-percent}", strength}, {"{}", ifname},
      {"{ifname}", ifname},           {"{ssid}", ssid},
      {"{essid}", ssid},              {"{ipaddr}", ipaddr},
      {"{ip}", ipaddr},               {"{signal}", signal},
      {"{strength}", strength},       {"{percent}", ifname},
      {"{usage}", ifname},            {"{volume}", ifname},
      {"{load}", ifname},             {"{down}", down},
      {"{up}", up},                   {"{status}", status},
      {"{type}", type},               {"{icon}", icon},
  };
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Pick the module icon for the current link state. Unset icon-* options fall
// back to signal-icons: weakest when disconnected, strongest when wired, the
// current level (or strongest) for wifi.
static const char *network_icon(const char *wifi, const char *ethernet,
                                const char *disconnected, bool up, int kind,
                                const char *signal) {
  const char *icon = !up ? disconnected : kind == 2 ? wifi
                     : kind == 1 ? ethernet : "";
  if (icon[0] || (up && kind != 1 && kind != 2))
    return icon;
  int n = g_cfg.network_signal_icon_count;
  if (n <= 0)
    return "";
  if (!up)
    return g_cfg.network_signal_icons[0];
  if (kind == 2 && signal[0])
    return signal;
  return g_cfg.network_signal_icons[n - 1];
}

// Map a dBm reading to a phone-like strength: -90 dBm and below is 0%, -70 dBm
// and above is 100%, linear in between. This matches how phones show Wi-Fi
// bars, so a "good" -70 dBm link already reports full strength.
static int signal_percent(int dbm) {
  int p = (dbm + 90) * 100 / 20;
  if (p < 0)
    p = 0;
  if (p > 100)
    p = 100;
  return p;
}
