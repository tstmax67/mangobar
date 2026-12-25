// ---------- Panels (@panel:wifi) ----------
// Data comes from nmcli (NetworkManager) through non-blocking pipes:
// `nmcli monitor` says when to re-read the state, and scans run on their own
// so that they never hold a state update back.
#define PANEL_W 360
#define PANEL_MAX_H 600
#define PANEL_TOP 146 // pinned area: tabs, search, "Wi-Fi" header
#define PANEL_VPN_TOP 52 // the VPN tab pins only the tabs
#define PANEL_ROW 52
#define PANEL_LINE 20
#define PANEL_DNS_ROW (PANEL_LINE + 8) // padded DNS table row
#define PANEL_JOIN_MS 20000 // longest wait for a joined network to get online
#define PANEL_REFRESH_MS 10000 // fallback; changes come from the monitor
#define PANEL_DEBOUNCE_MS 200
#define PANEL_SAVED_MS 10000
#define PANEL_AP_MAX 64
#define PANEL_LINK_MAX 4
#define PANEL_VPN_MAX 32
#define PANEL_NET_MS 5000
#define PANEL_SPIN_MS 700 // one turn of the refresh icon
#define PANEL_SLIDE_MS 250 // info <-> QR code
#define PANEL_GAP 6        // between the boxes of an active connection
#define PANEL_BTN_H 32
#define PANEL_QR_H 212     // box holding the QR code
#define PANEL_QR_PX 200    // largest QR code, quiet zone included
#define PANEL_ICON_FONT "Symbols Nerd Font Mono"

#define ICON_WIFI "\U000F05A9"
#define ICON_LOCK "\U000F033E"
#define ICON_ETHERNET "\U000F0200"
#define ICON_REFRESH "\U000F0450"
#define ICON_SEARCH "\U000F0349"
#define ICON_CONNECT "\U000F0337"
#define ICON_DISCONNECT "\U000F0338"
#define ICON_FORGET "\U000F09E7"
#define ICON_EYE "\U000F0208"
#define ICON_EYE_OFF "\U000F0209"
#define ICON_QR "\U000F0432"
#define ICON_INFO "\U000F02FD"
#define ICON_VPN "\U000F0582"
#define ICON_WEB "\U000F059F"
#define ICON_CLOSED "\U000F0142"
#define ICON_OPEN "\U000F0140"
#define ICON_SIGNAL_0 "\U000F092F"
#define ICON_SIGNAL_1 "\U000F091F"
#define ICON_SIGNAL_2 "\U000F0922"
#define ICON_SIGNAL_3 "\U000F0925"
#define ICON_SIGNAL_4 "\U000F0928"

enum { JOB_NONE, JOB_CONNECT, JOB_DROP };
enum { HIT_NONE, HIT_TAB, HIT_SEARCH = 4, HIT_REFRESH, HIT_TOGGLE, HIT_PW, HIT_EYE, HIT_CANCEL,
       HIT_CONNECT, HIT_DROP, HIT_ACTIVE = 20, HIT_DISCONNECT = 30, HIT_FORGET = 40, HIT_QR = 50, HIT_INFO = 60, HIT_SECRET = 70, HIT_AP = 100, HIT_JOIN = 200, HIT_VPN = 300, HIT_BT_POWER = 400, HIT_BT, HIT_IP = 500, HIT_ROW = 1000 }; // HIT_ROW: hover only

typedef struct {
  char ssid[96], security[48], bssid[24], rate[24], freq[24], chan[8];
  int signal;
  bool in_use, away; // away: saved, but not in the scan
  char uuid[40]; // saved profile, "" = none
} PanelAp;

// A connected Wi-Fi or Ethernet device
typedef struct {
  char dev[32], type[24], state[48], net[24], mac[24], ip4[64], ip6[64], gw[64], dns4[64], dns6[64];
} PanelLink;

// A tunnel profile, or a VPN app (uuid "ext-<app>")
typedef struct {
  char uuid[40], type[24], state[16], name[96];
  bool read_only; // made by another app: NetworkManager only mirrors it
} PanelVpn;

static struct {
  bool open, configured, radio, loaded;
  bool autoscan; // just opened: scan if the first list has nothing to offer
  struct wl_surface *surf, *grab;
  struct zwlr_layer_surface_v1 *layer, *grab_layer;
  struct wl_buffer *grab_buf;
  struct wl_output *output;
  struct wl_keyboard *keyboard;
  struct xkb_context *xkb;
  struct xkb_keymap *keymap;
  struct xkb_state *state;
  int scale, height, max_h, scroll, max_scroll;
  // #panel box: surface width, padding, and the visible layout height
  int w, pad_l, pad_t, pad_b, view_h;
  int tab_extra, hit_dy; // #panel-tab spacing; shifts what is below the tabs
  bool pad_b_set;
  int focus; // pointer: 0 elsewhere, 1 panel, 2 outside-click layer
  int tab, hover, expanded; // expanded: 0, HIT_ACTIVE or HIT_AP + i
  double px, py;
  char expanded_key[160], search[64];
  PanelLink link[PANEL_LINK_MAX];
  int nlink;
  PanelVpn vpn[PANEL_VPN_MAX];
  int nvpn;
  int vfd;      // VPN up / down job, -1 = idle
  bool vpn_up;  // what it is doing
  char vpn_job[40], vpn_error[128]; // its profile, and why it failed
  char vout[256];
  size_t vlen;
  // Privacy dashboard
  int ifd; // lookup job, -1 = idle
  char iout[1024], ip[64], isp[96], dns[512];
  size_t ilen;
  uint64_t info_ms, net_ms; // last lookup / last network check
  uint32_t net_sig;         // hash of the interface addresses
  int job; // what `cfd` is doing
  char job_key[160], job_dev[32];
  struct { char uuid[40], ssid[96]; } saved[PANEL_AP_MAX];
  int nsaved;
  uint64_t saved_ms;
  int sfd, mfd; // running scan / `nmcli monitor`, -1 = none; sfd outlives the panel
  pid_t mpid;
  uint64_t dirty_ms; // first unhandled change, 0 = none
  uint64_t spin_ms[2], spin_end[2]; // refresh animation per tab (Wi-Fi, Bluetooth), 0 = still
  PanelAp ap[PANEL_AP_MAX];
  int nap;
  // nmcli job
  int fd;
  char *out;
  size_t len, cap;
  uint64_t fetched_ms;
  // Connect prompt
  char pw[128], error[128];
  bool pw_show, search_focus, caret;
  int copied; // info row last copied (hit id)
  uint64_t copied_ms;
  int pwfd; // stored password job, -1 = idle
  char secret[128], secret_for[96];
  uint64_t join_ms; // joined, waiting for the connection to come up
  int cfd; // connect job, -1 = idle
  pid_t cpid; // its process group
  char cout[256];
  size_t clen;
  int card_top, card_bottom; // the expanded card, as last painted
  // QR code of the expanded active connection
  bool qr_on;           // showing (or sliding to) the code instead of the info
  double slide_from;    // 0 = info, 1 = code
  uint64_t slide_ms;    // slide animation start, 0 = still
  int qfd;              // QR text job, -1 = idle
  char qr_key[160];     // "device|ssid" the code belongs to
  char qr[16384];       // QR modules as text, or "ERR <reason>"
  size_t qr_len;
  struct { int x, y, w, h, id; } hit[PANEL_AP_MAX * 2 + 32];
  int nhit;
} panel = {.fd = -1, .cfd = -1, .sfd = -1, .mfd = -1, .qfd = -1, .pwfd = -1, .vfd = -1, .ifd = -1};
static bool panel_just_closed;

static int panel_pipe(const char *script, const char *arg, pid_t *out_pid);
static void panel_draw(void);
static void panel_status(cairo_t *cr, const char *s, double x, double y, int align,
                         uint32_t color, int max_w);
static void panel_refetch(void);
static bool panel_is_open(void) { return panel.open; }

#include "jobs.inc.c"

// ----- data -----
// One "uuid:type:state:dbus_path:name" line per VPN (path is 0 for external apps)
static const char *panel_vpn_list =
    "ts=$(command -v tailscale); "
    "nmcli -t -f UUID,TYPE,STATE,DBUS-PATH,DEVICE,NAME connection show | "
    "while IFS=: read -r u t s p d n; do "
    "case $t in vpn|wireguard|tun|ppp) ;; *) continue;; esac; "
    // Tailscale's own tun profile is replaced by the app entry below
    "[ -n \"$ts\" ] && case $n in tailscale*) continue;; esac; "
    "[ -n \"$ts\" ] && case $d in tailscale*) continue;; esac; "
    "echo \"$u:$t:$s:$p:$n\"; done";

// NetworkManager-generated (0x04) or volatile (0x08) profiles are read-only
static bool panel_vpn_read_only(sd_bus *bus, const char *path) {
  if (!bus || path[0] != '/')
    return false;
  sd_bus_message *msg = NULL, *reply = NULL;
  uint32_t flags = 0;
  if (sd_bus_message_new_method_call(bus, &msg, "org.freedesktop.NetworkManager", path,
                                     "org.freedesktop.DBus.Properties", "Get") >= 0 &&
      sd_bus_message_append(msg, "ss", "org.freedesktop.NetworkManager.Settings.Connection",
                            "Flags") >= 0 &&
      sd_bus_call(bus, msg, 500000, NULL, &reply) >= 0 && // don't stall the bar
      sd_bus_message_read(reply, "v", "u", &flags) < 0)
    flags = 0;
  sd_bus_message_unref(msg);
  sd_bus_message_unref(reply);
  return (flags & (0x04 | 0x08)) != 0;
}

// ----- clipboard -----
static uint32_t clip_serial; // last click or tap, needed to own the selection
static char clip_text[512];
static struct wl_data_device *clip_dev;
static struct wl_data_source *clip_src;

static void clip_target(void *d, struct wl_data_source *s, const char *mime) {}
static void clip_send(void *d, struct wl_data_source *s, const char *mime, int32_t fd) {
  fcntl(fd, F_SETFL, O_NONBLOCK); // never stall the bar on a slow reader
  if (write(fd, clip_text, strlen(clip_text)) < 0)
    perror("mangobar: clipboard");
  close(fd);
}
static void clip_cancelled(void *d, struct wl_data_source *s) {
  wl_data_source_destroy(s);
  if (s == clip_src) {
    clip_src = NULL;
    memset(clip_text, 0, sizeof(clip_text));
  }
}
static const struct wl_data_source_listener clip_src_listener = {
    .target = clip_target, .send = clip_send, .cancelled = clip_cancelled};

// Other clients' selections are of no interest, but their offers must be freed
static void clip_offer(void *d, struct wl_data_device *dd, struct wl_data_offer *o) {}
static void clip_enter(void *d, struct wl_data_device *dd, uint32_t serial, struct wl_surface *sf,
                       wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {}
static void clip_leave(void *d, struct wl_data_device *dd) {}
static void clip_motion(void *d, struct wl_data_device *dd, uint32_t time, wl_fixed_t x, wl_fixed_t y) {}
static void clip_drop(void *d, struct wl_data_device *dd) {}
static void clip_selection(void *d, struct wl_data_device *dd, struct wl_data_offer *o) {
  if (o)
    wl_data_offer_destroy(o);
}
static const struct wl_data_device_listener clip_dev_listener = {
    .data_offer = clip_offer, .enter = clip_enter, .leave = clip_leave,
    .motion = clip_motion, .drop = clip_drop, .selection = clip_selection};

static void clip_broken_pipe(int sig) {} // a handler, so children don't inherit "ignore"

static bool clip_copy(const char *text) {
  if (!data_manager || !seat)
    return false;
  if (!clip_dev) {
    signal(SIGPIPE, clip_broken_pipe);
    clip_dev = wl_data_device_manager_get_data_device(data_manager, seat);
    wl_data_device_add_listener(clip_dev, &clip_dev_listener, NULL);
  }
  if (clip_src)
    wl_data_source_destroy(clip_src);
  snprintf(clip_text, sizeof(clip_text), "%s", text);
  clip_src = wl_data_device_manager_create_data_source(data_manager);
  wl_data_source_add_listener(clip_src, &clip_src_listener, NULL);
  static const char *mimes[] = {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT"};
  for (size_t i = 0; i < sizeof(mimes) / sizeof(mimes[0]); i++)
    wl_data_source_offer(clip_src, mimes[i]);
  wl_data_device_set_selection(clip_dev, clip_src, clip_serial);
  return true;
}

// ----- public IP lookup, on its own thread -----
typedef struct { char s[8192]; size_t len; } InfoBody;

static size_t info_body(char *p, size_t size, size_t n, void *ud) {
  InfoBody *b = ud;
  size_t len = size * n;
  if (len >= sizeof(b->s) - b->len)
    return 0;
  memcpy(b->s + b->len, p, len);
  b->len += len;
  b->s[b->len] = '\0';
  return len;
}

static const char *info_get(cJSON *j, const char *a, const char *b, const char *c) {
  const char *keys[] = {a, b, c};
  for (int i = 0; i < 3; i++) {
    const char *v = keys[i] ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, keys[i])) : NULL;
    if (v && *v)
      return v;
  }
  return NULL;
}

// Runs in a forked job: curl/TLS memory goes back to the system when it exits
static void job_info(const char *unused) {
  (void)unused;
  curl_global_init(CURL_GLOBAL_DEFAULT);

  char ip[64] = "Unavailable", isp[96] = "Check connection";
  static const char *urls[] = {"https://ifconfig.me/all.json", "https://api.ipify.org?format=json",
                               "https://ipapi.co/json/"};
  bool done = false;
  for (int i = 0; i < 3 && !done; i++) {
    CURL *c = curl_easy_init();
    if (!c)
      break;
    InfoBody b = {.len = 0};
    curl_easy_setopt(c, CURLOPT_URL, urls[i]);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "curl/8.5.0");
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 5L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, info_body);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    cJSON *j = curl_easy_perform(c) == CURLE_OK ? cJSON_Parse(b.s) : NULL;
    if (cJSON_IsObject(j)) {
      const char *v = info_get(j, "ip", "ip_addr", NULL);
      snprintf(ip, sizeof(ip), "%s", v ? v : "Unknown");
      v = info_get(j, "org", "asn_org", "isp");
      snprintf(isp, sizeof(isp), "%s", v ? v : "Direct Connection");
      done = true;
    }
    cJSON_Delete(j);
    curl_easy_cleanup(c);
  }

  dprintf(STDOUT_FILENO, "%s\n%s\n", ip, isp);
  job_dns(STDOUT_FILENO);
}

// Public IP, ISP, then the Wi-Fi DNS servers, one per line
static void panel_info_fetch(void) {
  if (panel.ifd >= 0)
    return;
  panel.ilen = 0;
  panel.ifd = panel_job(job_info, NULL);
}

// Changes whenever a link or tunnel gains or loses an address
static uint32_t panel_net_sig(void) {
  struct ifaddrs *list, *a;
  if (getifaddrs(&list) < 0)
    return 0;
  uint32_t sum = 0;
  for (a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK))
      continue;
    int fam = a->ifa_addr->sa_family;
    const unsigned char *p;
    size_t n;
    if (fam == AF_INET)
      p = (void *)&((struct sockaddr_in *)a->ifa_addr)->sin_addr, n = 4;
    else if (fam == AF_INET6)
      p = (void *)&((struct sockaddr_in6 *)a->ifa_addr)->sin6_addr, n = 16;
    else
      continue;
    uint32_t h = 2166136261u;
    for (const char *c = a->ifa_name; *c; c++)
      h = (h ^ (unsigned char)*c) * 16777619u;
    while (n--)
      h = (h ^ *p++) * 16777619u;
    sum += h; // independent of list order
  }
  freeifaddrs(list);
  return sum;
}

// Runs with the panel closed too: look up on start, on network changes, and
// every 5 min (30 s after a failure)
// Address/link changes arrive over rtnetlink, so an idle bar needs no 5 s timer
static int g_netlink_fd = -1;
static bool g_net_event;

static void panel_netlink_open(void) {
  struct sockaddr_nl sa = {.nl_family = AF_NETLINK,
                           .nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR |
                                        RTMGRP_IPV6_IFADDR};
  int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE);
  if (fd >= 0 && bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
    close(fd);
    fd = -1;
  }
  g_netlink_fd = fd; // -1: keep polling every PANEL_NET_MS
}

static void panel_netlink_read(void) {
  char buf[256]; // content unused; panel_net_sig() decides what changed
  ssize_t n;
  while ((n = recv(g_netlink_fd, buf, sizeof(buf), 0)) > 0 ||
         (n < 0 && (errno == EINTR || errno == ENOBUFS)))
    ;
  g_net_event = true;
}

// Ms until panel_info_tick() has work to do
static int panel_net_timeout(void) {
  if (g_netlink_fd < 0 || !panel.info_ms)
    return PANEL_NET_MS;
  uint64_t now = now_ms(), due = panel.net_ms + PANEL_NET_MS; // rate limit
  uint64_t refresh =
      panel.info_ms + (strcmp(panel.ip, "Unavailable") ? 300000 : 30000);
  if (!g_net_event && refresh > due)
    due = refresh;
  return due > now ? (int)(due - now) : 0;
}

static void panel_info_tick(void) {
  uint64_t now = now_ms();
  if (panel.net_ms && now - panel.net_ms < PANEL_NET_MS)
    return;
  panel.net_ms = now;
  g_net_event = false;
  uint32_t sig = panel_net_sig();
  bool changed = sig != panel.net_sig;
  bool failed = !strcmp(panel.ip, "Unavailable");
  if (!changed && panel.info_ms && now - panel.info_ms < (failed ? 30000 : 300000))
    return;
  if (changed && panel.ifd >= 0) { // that answer would be for the old network
    close(panel.ifd);
    panel.ifd = -1;
  }
  panel.net_sig = sig;
  panel.info_ms = now;
  panel_info_fetch();
}

static void panel_fetch(void) { // state only, never scans
  if (panel.fd >= 0)
    return;
  uint64_t now = now_ms();
  // Not during a job: a half-made profile would turn the prompt into "Saved"
  bool saved = panel.cfd < 0 && (!panel.saved_ms || now - panel.saved_ms >= PANEL_SAVED_MS);
  int p[2];
  if (pipe2(p, O_CLOEXEC) < 0)
    return;
  char script[3072];
  snprintf(script, sizeof(script),
           "export LC_ALL=C; nmcli radio wifi; echo @@; "
           "nmcli -t -f GENERAL,IP4,IP6 device show; echo @@; "
           "nmcli -t -f IN-USE,SIGNAL,CHAN,FREQ,RATE,SECURITY,BSSID,SSID device wifi list --rescan no; echo @@; "
           "%s",
           panel_vpn_list);
  if (saved)
    panel.saved_ms = now;
  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    signal(SIGCHLD, SIG_DFL);
    dup2(p[1], 1);
    close(p[0]);
    job_fetch(script, saved);
    fflush(stdout);
    _exit(0);
  }
  close(p[1]);
  if (pid < 0) {
    close(p[0]);
    return;
  }
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  panel.fd = p[0];
  panel.len = 0;
  panel.fetched_ms = now_ms();
}

// Run `script` with its stdout in a non-blocking pipe; returns the read end.
static int panel_pipe(const char *script, const char *arg, pid_t *out_pid) {
  int p[2];
  if (pipe2(p, O_CLOEXEC) < 0)
    return -1;
  pid_t pid = fork();
  if (pid == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    dup2(p[1], 1);
    // a NULL `arg` simply ends the list early
    execl("/bin/sh", "sh", "-c", script, "sh", arg, (char *)NULL);
    _exit(127);
  }
  close(p[1]);
  if (pid < 0) {
    close(p[0]);
    return -1;
  }
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  if (out_pid)
    *out_pid = pid;
  return p[0];
}

// A refused scan greys out the refresh button for a while (Wi-Fi, Bluetooth)
#define PANEL_SCAN_BLOCK_MS 10000
static uint64_t scan_block[2];

static void panel_spin(int tab) {
  if (!panel.spin_ms[tab])
    panel.spin_ms[tab] = now_ms();
  panel.spin_end[tab] = 0;
}

static pid_t scan_pid; // of panel.sfd, outlives the panel like it
// Wi-Fi switch, remembered between openings (`panel` is cleared on close)
#define PANEL_WANT_MS 10000 // a switch is busy until confirmed, at most this long
#define PANEL_POLL_MS 500
#define PANEL_BUSY_MIN_MS 400 // long enough to see the .busy style
static bool wifi_on, wifi_known, wifi_want;
static uint64_t wifi_want_ms; // 0 = no switch pending

static void panel_spin_stop(int tab) {
  panel.spin_ms[tab] = panel.spin_end[tab] = 0;
}

static void panel_scan_stop(void) { // the radio went off
  if (panel.sfd >= 0) {
    kill(scan_pid, SIGKILL);
    close(panel.sfd);
    panel.sfd = -1;
  }
  panel_spin_stop(0);
}

static void panel_scan(void) {
  if (!panel.radio || panel.sfd >= 0 || panel.cfd >= 0 || now_ms() < scan_block[0])
    return;
  // returns only once the scan has finished
  // Just after power on the device is not ready yet: wait up to 5 s for it
  // (no exec: the shell must keep the pipe open while nmcli runs)
  panel.sfd = panel_pipe("for i in 1 2 3 4 5 6 7 8 9 10; do "
                         "LC_ALL=C nmcli -t -f TYPE,STATE device | grep -q '^wifi:[cd]' && break; sleep 0.5; done; "
                         "nmcli device wifi rescan >/dev/null 2>&1 && exec sleep 5; sleep 3; echo ERR", NULL, &scan_pid);
  if (panel.sfd >= 0)
    panel_spin(0);
}

// True once the pipe reached its end; the output itself is not needed.
static bool panel_drain(int fd, bool *got) {
  char buf[256];
  ssize_t r;
  while ((r = read(fd, buf, sizeof(buf))) > 0)
    *got = true;
  return !(r < 0 && (errno == EAGAIN || errno == EINTR));
}

// Scan jobs print something only when the scan was refused
static bool panel_scan_done(int fd, int tab) {
  static bool failed[2];
  if (!panel_drain(fd, &failed[tab]))
    return false;
  if (failed[tab])
    scan_block[tab] = now_ms() + PANEL_SCAN_BLOCK_MS;
  failed[tab] = false;
  return true;
}

static void panel_scan_read(void) {
  if (!panel_scan_done(panel.sfd, 0))
    return;
  close(panel.sfd);
  panel.sfd = -1;
  if (panel.open) // it may finish after the panel was closed
    panel_refetch();
}

static void panel_monitor_read(void) {
  bool got = false;
  if (panel_drain(panel.mfd, &got)) { // monitor exited: the timer still polls
    close(panel.mfd);
    panel.mfd = -1;
    panel.mpid = 0;
  }
  if (got && !panel.dirty_ms)
    panel.dirty_ms = now_ms();
}

static void panel_monitor_stop(void) {
  if (panel.mfd < 0)
    return;
  kill(panel.mpid, SIGTERM);
  close(panel.mfd);
  panel.mfd = -1;
}

// Next field of an `nmcli -t` line, undoing its backslash escapes.
static void panel_field(char **s, char *out, size_t n, bool last) {
  size_t o = 0;
  char *p = *s;
  for (; *p && (last || *p != ':'); p++) {
    if (*p == '\\' && p[1])
      p++;
    if (o + 1 < n)
      out[o++] = *p;
  }
  out[o] = '\0';
  *s = *p ? p + 1 : p;
}

static void panel_add_link(PanelLink *l) {
  // state 100 = connected
  if (panel.nlink >= PANEL_LINK_MAX || strncmp(l->state, "100", 3) ||
      (strcmp(l->type, "wifi") && strcmp(l->type, "ethernet")) ||
      (panel.job == JOB_DROP && !strcmp(l->dev, panel.job_dev)) ||
      (panel.job == JOB_CONNECT && !strcmp(l->type, "wifi")))
    return;
  l->ip4[strcspn(l->ip4, "/")] = l->ip6[strcspn(l->ip6, "/")] = '\0';
  panel.link[panel.nlink++] = *l;
}

// ----- QR code -----
static const char *panel_link_ssid(void) {
  for (int i = 0; i < panel.nap; i++)
    if (panel.ap[i].in_use)
      return panel.ap[i].ssid;
  return "";
}

static void panel_qr_reset(void) {
  if (panel.qfd >= 0)
    close(panel.qfd);
  panel.qfd = -1;
  panel.qr_on = false;
  panel.slide_from = 0;
  panel.slide_ms = 0;
  panel.qr_key[0] = '\0';
  memset(panel.qr, 0, sizeof(panel.qr)); // it encodes the password
  panel.qr_len = 0;
}

// Slide position: 0 = info, 1 = QR code.
static double panel_slide(void) {
  double to = panel.qr_on ? 1 : 0;
  if (!panel.slide_ms)
    return to;
  double t = (double)(now_ms() - panel.slide_ms) / PANEL_SLIDE_MS;
  if (t >= 1)
    return to;
  double left = 1 - t;
  return panel.slide_from + (to - panel.slide_from) * (1 - left * left * left);
}

// Ask NetworkManager for the secrets and let libqrencode draw them. The password
// only travels through pipes, never through a command line.
static void panel_qr_fetch(const char *dev) {
  panel.qr_len = 0;
  panel.qr[0] = '\0';
  panel.qfd = panel_job(job_qr, dev);
  if (panel.qfd < 0)
    snprintf(panel.qr, sizeof(panel.qr), "ERR Could not make the QR code");
}

// Replace the text in panel.qr with its code: two characters per module
static void panel_qr_encode(void) {
  QRcode *q = QRcode_encodeString8bit(panel.qr, 0, QR_ECLEVEL_M);
  memset(panel.qr, 0, sizeof(panel.qr));
  if (!q || (size_t)q->width * (q->width * 2 + 1) >= sizeof(panel.qr)) {
    snprintf(panel.qr, sizeof(panel.qr), "ERR Could not make the QR code");
  } else {
    char *o = panel.qr;
    for (int y = 0; y < q->width; y++) {
      for (int x = 0; x < q->width; x++, o += 2)
        memset(o, q->data[y * q->width + x] & 1 ? '#' : ' ', 2);
      *o++ = '\n';
    }
  }
  QRcode_free(q);
}

static void panel_qr_read(void) {
  ssize_t r = 0;
  while (panel.qr_len < sizeof(panel.qr) - 1 &&
         (r = read(panel.qfd, panel.qr + panel.qr_len, sizeof(panel.qr) - 1 - panel.qr_len)) > 0)
    panel.qr_len += (size_t)r;
  if (r < 0 && (errno == EAGAIN || errno == EINTR))
    return;
  close(panel.qfd);
  panel.qfd = -1;
  panel.qr[panel.qr_len] = '\0';
  if (!panel.qr_len)
    snprintf(panel.qr, sizeof(panel.qr), "ERR Could not make the QR code");
  else if (strncmp(panel.qr, "ERR ", 4))
    panel_qr_encode();
  panel_draw();
}

static void panel_qr_toggle(int l) {
  if (l >= panel.nlink)
    return;
  double from = panel_slide();
  char key[160];
  snprintf(key, sizeof(key), "%s|%s", panel.link[l].dev, panel_link_ssid());
  panel.qr_on = !panel.qr_on;
  panel.slide_from = from;
  panel.slide_ms = now_ms();
  if (panel.qr_on && panel.qfd < 0 &&
      (strcmp(key, panel.qr_key) || !panel.qr[0] || !strncmp(panel.qr, "ERR ", 4))) {
    snprintf(panel.qr_key, sizeof(panel.qr_key), "%s", key);
    panel_qr_fetch(panel.link[l].dev);
  }
}

static void panel_secret_reset(void) {
  if (panel.pwfd >= 0)
    close(panel.pwfd);
  panel.pwfd = -1;
  memset(panel.secret, 0, sizeof(panel.secret));
  panel.secret_for[0] = '\0';
}

// `key` is a device or a profile uuid. Only the reply carries the password.
static void panel_secret_want(const char *key) {
  if (!strcmp(key, panel.secret_for))
    return;
  panel_secret_reset();
  snprintf(panel.secret_for, sizeof(panel.secret_for), "%s", key);
  panel.pwfd = panel_pipe(
      "u=$(nmcli -g GENERAL.CON-UUID device show \"$1\" 2>/dev/null); u=${u:-$1}; "
      "get() { nmcli -e no -s -g \"802-11-wireless-security.$1\" connection show uuid \"$u\" 2>/dev/null; }; "
      "p=$(get psk); [ -n \"$p\" ] || p=$(get wep-key0); printf %s \"$p\"", key, NULL);
}

static void panel_secret_read(void) {
  // the reply is short and written at once, right before the job exits
  ssize_t r = read(panel.pwfd, panel.secret, sizeof(panel.secret) - 1);
  if (r < 0 && (errno == EAGAIN || errno == EINTR))
    return;
  panel.secret[r > 0 ? r : 0] = '\0';
  close(panel.pwfd);
  panel.pwfd = -1;
  panel_draw();
}

static void panel_parse(char *text) {
  PanelLink cur = {0};
  sd_bus *bus = NULL; // opened on the first VPN line
  int section = 0, nold = 0;
  PanelVpn old[PANEL_VPN_MAX];
  panel.nap = 0;
  panel.nlink = 0;
  for (char *line = text, *next; line && *line; line = next) {
    next = strchr(line, '\n');
    if (next)
      *next++ = '\0';
    if (!strcmp(line, "@@")) {
      if (++section == 3) {
        nold = panel.nvpn;
        memcpy(old, panel.vpn, (size_t)nold * sizeof(old[0]));
        panel.nvpn = 0;
      }
      else if (section == 4)
        panel.nsaved = 0;
    } else if (section == 0) {
      bool was = panel.radio;
      panel.radio = !strcmp(line, "enabled");
      if (wifi_want_ms) {
        uint64_t took = now_ms() - wifi_want_ms;
        if ((panel.radio == wifi_want && took >= PANEL_BUSY_MIN_MS) || took >= PANEL_WANT_MS)
          wifi_want_ms = 0; // confirmed, or given up
        else
          panel.radio = wifi_want;
      }
      wifi_on = panel.radio;
      wifi_known = true;
      if (!panel.radio)
        panel_scan_stop();
      if (!was && panel.radio) // turned on from elsewhere
        panel_scan();
    } else if (section == 1) {
      char key[48], val[96], *f = line;
      panel_field(&f, key, sizeof(key), false);
      panel_field(&f, val, sizeof(val), true);
      if (!strcmp(key, "GENERAL.DEVICE")) {
        panel_add_link(&cur);
        memset(&cur, 0, sizeof(cur));
      }
      if (!val[0])
        continue;
#define TAKE(prefix, field)                                                    \
  if (!strncmp(key, prefix, strlen(prefix)) && !cur.field[0])                  \
    snprintf(cur.field, sizeof(cur.field), "%.*s", (int)sizeof(cur.field) - 1, val);
      TAKE("GENERAL.DEVICE", dev)
      TAKE("GENERAL.TYPE", type)
      TAKE("GENERAL.STATE", state)
      TAKE("GENERAL.HWADDR", mac)
      TAKE("GENERAL.IP4-CONNECTIVITY", net)
      TAKE("IP4.ADDRESS", ip4)
      TAKE("IP4.GATEWAY", gw)
      TAKE("IP4.DNS", dns4)
      TAKE("IP6.ADDRESS", ip6)
      TAKE("IP6.DNS", dns6)
#undef TAKE
    } else if (section == 3) {
      PanelVpn p = {0};
      char *f = line;
      panel_field(&f, p.uuid, sizeof(p.uuid), false);
      panel_field(&f, p.type, sizeof(p.type), false);
      panel_field(&f, p.state, sizeof(p.state), false);
      char path[96];
      panel_field(&f, path, sizeof(path), false);
      int k = 0; // flags of a known profile are reused while the panel is open
      while (k < nold && strcmp(old[k].uuid, p.uuid))
        k++;
      if (k < nold) {
        p.read_only = old[k].read_only;
      } else {
        if (!bus && sd_bus_open_system(&bus) < 0)
          bus = NULL;
        p.read_only = panel_vpn_read_only(bus, path);
      }
      panel_field(&f, p.name, sizeof(p.name), true);
      if (p.uuid[0] && panel.nvpn < PANEL_VPN_MAX)
        panel.vpn[panel.nvpn++] = p;
    } else if (section == 4) {
      char *f = line;
      if (panel.nsaved < PANEL_AP_MAX) {
        panel_field(&f, panel.saved[panel.nsaved].uuid, sizeof(panel.saved[0].uuid), false);
        panel_field(&f, panel.saved[panel.nsaved].ssid, sizeof(panel.saved[0].ssid), true);
        panel.nsaved++;
      }
    } else if (section == 2) {
      PanelAp a = {0};
      char use[4], sig[8], *s = line;
      panel_field(&s, use, sizeof(use), false);
      panel_field(&s, sig, sizeof(sig), false);
      panel_field(&s, a.chan, sizeof(a.chan), false);
      panel_field(&s, a.freq, sizeof(a.freq), false);
      panel_field(&s, a.rate, sizeof(a.rate), false);
      panel_field(&s, a.security, sizeof(a.security), false);
      panel_field(&s, a.bssid, sizeof(a.bssid), false);
      panel_field(&s, a.ssid, sizeof(a.ssid), true);
      if (!a.ssid[0])
        continue; // hidden network
      // while joining, the old network must keep its Connect button
      a.in_use = use[0] == '*' && panel.job != JOB_CONNECT;
      a.signal = atoi(sig);
      int i = 0;
      while (i < panel.nap && (strcmp(panel.ap[i].ssid, a.ssid) ||
                               strcmp(panel.ap[i].security, a.security)))
        i++;
      if (i == panel.nap) {
        if (panel.nap < PANEL_AP_MAX)
          panel.ap[panel.nap++] = a;
      } else if (a.in_use || (!panel.ap[i].in_use && a.signal > panel.ap[i].signal)) {
        panel.ap[i] = a;
      }
    }
  }
  sd_bus_flush_close_unref(bus);
  for (int i = 0; i < panel.nap; i++)
    for (int j = 0; j < panel.nsaved; j++)
      if (!strcmp(panel.ap[i].ssid, panel.saved[j].ssid))
        snprintf(panel.ap[i].uuid, sizeof(panel.ap[i].uuid), "%s", panel.saved[j].uuid);
  // Saved networks out of range still get an entry
  for (int j = 0; j < panel.nsaved && panel.nap < PANEL_AP_MAX; j++) {
    int i = 0;
    while (i < panel.nap && strcmp(panel.ap[i].ssid, panel.saved[j].ssid))
      i++;
    if (i < panel.nap || !panel.saved[j].ssid[0])
      continue;
    PanelAp a = {.away = true};
    snprintf(a.ssid, sizeof(a.ssid), "%s", panel.saved[j].ssid);
    snprintf(a.uuid, sizeof(a.uuid), "%s", panel.saved[j].uuid);
    panel.ap[panel.nap++] = a;
  }
  // Keep the same network expanded across rescans
  if (panel.expanded >= HIT_AP) {
    panel.expanded = 0;
    for (int i = 0; i < panel.nap; i++) {
      char k[160];
      snprintf(k, sizeof(k), "%s|%s", panel.ap[i].ssid, panel.ap[i].security);
      if (!strcmp(k, panel.expanded_key))
        panel.expanded = HIT_AP + i;
    }
    if (!panel.expanded)
      panel.pw[0] = panel.error[0] = '\0';
  }
  panel_add_link(&cur);
  // Never leave a code up for a connection that changed underneath it
  if (panel.qr_key[0]) {
    int l = panel.expanded - HIT_ACTIVE;
    char key[160] = "";
    if (panel.expanded > 0 && panel.expanded < HIT_AP && l < panel.nlink)
      snprintf(key, sizeof(key), "%s|%s", panel.link[l].dev, panel_link_ssid());
    if (strcmp(key, panel.qr_key))
      panel_qr_reset();
  }
  panel.loaded = true;
}

static bool panel_wifi_up(void) {
  for (int i = 0; i < panel.nlink; i++)
    if (!strcmp(panel.link[i].type, "wifi"))
      return true;
  return false;
}

// Any network to list under "Available"?
static bool panel_has_available(void) {
  bool wifi_up = panel_wifi_up();
  for (int i = 0; i < panel.nap; i++)
    if (!panel.ap[i].away && !(panel.ap[i].in_use && wifi_up))
      return true;
  return false;
}

static void panel_read(void) {
  for (;;) {
    if (panel.cap - panel.len < 1024) {
      char *n = realloc(panel.out, panel.cap + 4096);
      if (!n)
        break;
      panel.out = n;
      panel.cap += 4096;
    }
    ssize_t r = read(panel.fd, panel.out + panel.len, panel.cap - panel.len - 1);
    if (r > 0) {
      panel.len += (size_t)r;
      continue;
    }
    if (r < 0 && (errno == EAGAIN || errno == EINTR))
      return;
    break;
  }
  close(panel.fd);
  panel.fd = -1;
  if (panel.out) {
    panel.out[panel.len] = '\0';
    panel_parse(panel.out);
    // nmcli joins a scan that is already running, so this never doubles up
    if (panel.autoscan && panel.radio && !panel_has_available())
      panel_scan();
    panel.autoscan = false;
  }
  panel_draw();
}

static void panel_cancel(void) { // closes the card; a running job goes on
  panel_qr_reset();
  panel_secret_reset();
  panel.expanded = 0;
  panel.pw[0] = panel.error[0] = '\0';
  panel.pw_show = false;
}

static void panel_ap_key(const PanelAp *a, char *out, size_t n) {
  snprintf(out, n, "%s|%s", a->ssid, a->security);
}

// Forget the state a scan in flight would report, and start over.
static void panel_refetch(void) {
  if (panel.fd >= 0) {
    close(panel.fd);
    panel.fd = -1;
    panel.saved_ms = 0;
  }
  panel_fetch();
}

// The connection being asked about, or NULL when no prompt is open.
static const PanelAp *panel_prompt(void) {
  if (panel.tab != 0 || panel.expanded < HIT_AP || panel.ap[panel.expanded - HIT_AP].in_use ||
      panel.ap[panel.expanded - HIT_AP].uuid[0])
    return NULL;
  return &panel.ap[panel.expanded - HIT_AP];
}

static bool panel_joining(const PanelAp *a) {
  char key[160];
  panel_ap_key(a, key, sizeof(key));
  return panel.job == JOB_CONNECT && !strcmp(key, panel.job_key);
}

// Run `script` as a background job; it prints OK or an error line.
static void panel_spawn(const char *script, const char *a1, const char *a2) {
  int p[2];
  if (pipe2(p, O_CLOEXEC) < 0)
    return;
  pid_t pid = fork();
  if (pid == 0) {
    setsid();
    signal(SIGCHLD, SIG_DFL);
    dup2(p[1], 1);
    execl("/bin/sh", "sh", "-c", script, "sh", a1, a2, (char *)NULL);
    _exit(127);
  }
  close(p[1]);
  if (pid < 0) {
    close(p[0]);
    return;
  }
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  panel.cfd = p[0];
  panel.cpid = pid;
  panel.clen = 0;
}

// Connect to the expanded network, or to `saved` with its stored secrets.
static void panel_connect(const PanelAp *saved) {
  const PanelAp *a = saved ? saved : panel_prompt();
  // A newer choice replaces a join that is still trying, e.g. out of range
  if (!a || (panel.cfd >= 0 && panel.job != JOB_CONNECT))
    return;
  char key[160];
  panel_ap_key(a, key, sizeof(key));
  if (panel.cfd >= 0 && !strcmp(key, panel.job_key))
    return;
  if (!saved && a->security[0] && !panel.pw[0]) {
    snprintf(panel.error, sizeof(panel.error), "Password required");
    return;
  }
  // SSID and password are passed as arguments, never pasted into the script
  static const char *up =
      "export LC_ALL=C; out=$(nmcli --wait 30 connection up uuid \"$1\" 2>&1) "
      "&& echo OK || echo \"$out\" | tail -n1";
  // A failed first attempt must not leave a "saved" profile behind
  static const char *fresh =
      "export LC_ALL=C; list() { nmcli -t -f UUID connection show; }; old=$(list); "
      "trap : TERM; " // when replaced, still clean up
      "if out=$(nmcli --wait 30 device wifi connect \"$1\" ${2:+password \"$2\"} 2>&1); then echo OK; else "
      "for u in $(list); do case \"$old\" in *\"$u\"*) ;; *) [ \"$(nmcli -e no -g 802-11-wireless.ssid connection show uuid $u)\" = \"$1\" ] && "
      "nmcli connection delete uuid $u >/dev/null 2>&1;; esac; done; "
      "echo \"$out\" | tail -n1; fi";
  panel.error[0] = '\0';
  if (panel.cfd >= 0) {
    kill(-panel.cpid, SIGTERM);
    close(panel.cfd);
    panel.cfd = -1;
    panel.job = JOB_NONE;
  }
  snprintf(panel.job_key, sizeof(panel.job_key), "%s", key);
  panel_spawn(saved ? up : fresh, saved ? a->uuid : a->ssid, panel.pw);
  if (panel.cfd < 0)
    return;
  panel.job = JOB_CONNECT;
  // Joining a network drops the current Wi-Fi: show that right away
  int n = 0;
  for (int i = 0; i < panel.nlink; i++)
    if (strcmp(panel.link[i].type, "wifi"))
      panel.link[n++] = panel.link[i];
  panel.nlink = n;
  for (int i = 0; i < panel.nap; i++)
    panel.ap[i].in_use = false;
  if (panel.expanded > 0 && panel.expanded < HIT_AP) {
    panel_qr_reset();
    panel.expanded = 0;
  }
}

// Disconnect or forget whatever is active on a device.
static void panel_link_action(int l, bool forget) {
  if (panel.cfd >= 0 || l >= panel.nlink)
    return;
  static const char *drop =
      "export LC_ALL=C; out=$(nmcli device disconnect \"$1\" 2>&1) && echo OK || echo \"$out\" | tail -n1";
  static const char *del =
      "export LC_ALL=C; u=$(nmcli -g GENERAL.CON-UUID device show \"$1\"); "
      "out=$(nmcli connection delete uuid \"$u\" 2>&1) && echo OK || echo \"$out\" | tail -n1";
  panel_cancel();
  snprintf(panel.job_dev, sizeof(panel.job_dev), "%s", panel.link[l].dev);
  panel_spawn(forget ? del : drop, panel.job_dev, "");
  if (panel.cfd < 0)
    return;
  panel.job = JOB_DROP;
  // nmcli takes a while; take the card away now
  if (!strcmp(panel.link[l].type, "wifi"))
    for (int i = 0; i < panel.nap; i++)
      if (panel.ap[i].in_use) {
        panel.ap[i].in_use = false;
        if (forget)
          panel.ap[i].uuid[0] = '\0';
      }
  memmove(&panel.link[l], &panel.link[l + 1], (size_t)(--panel.nlink - l) * sizeof(panel.link[0]));
}

// Delete a saved network that would not connect.
static void panel_drop_saved(void) {
  if (panel.cfd >= 0 || panel.expanded < HIT_AP)
    return;
  PanelAp *a = &panel.ap[panel.expanded - HIT_AP];
  panel_ap_key(a, panel.job_key, sizeof(panel.job_key));
  panel_spawn("export LC_ALL=C; out=$(nmcli connection delete uuid \"$1\" 2>&1) && echo OK || echo \"$out\" | tail -n1",
              a->uuid, "");
  if (panel.cfd < 0)
    return;
  panel.job = JOB_DROP;
  panel.job_dev[0] = '\0';
  for (int i = 0; i < panel.nsaved; i++)
    if (!strcmp(panel.saved[i].uuid, a->uuid))
      panel.saved[i].uuid[0] = panel.saved[i].ssid[0] = '\0';
  a->uuid[0] = '\0';
  panel_cancel();
}

static void panel_connect_read(void) {
  ssize_t r = 0;
  while (panel.clen < sizeof(panel.cout) - 1 &&
         (r = read(panel.cfd, panel.cout + panel.clen, sizeof(panel.cout) - 1 - panel.clen)) > 0)
    panel.clen += (size_t)r;
  if (r < 0 && (errno == EAGAIN || errno == EINTR))
    return;
  close(panel.cfd);
  panel.cfd = -1;
  panel.cout[panel.clen] = '\0';
  panel.cout[strcspn(panel.cout, "\n")] = '\0';
  bool ok = !strcmp(panel.cout, "OK"), join = panel.job == JOB_CONNECT;
  panel.job = JOB_NONE;
  panel.saved_ms = 0;
  char key[160] = "";
  if (panel.expanded >= HIT_AP)
    panel_ap_key(&panel.ap[panel.expanded - HIT_AP], key, sizeof(key));
  if (ok) {
    if (join)
      panel.join_ms = now_ms();
    // never leave a card open on a fresh connection
    if (join && (panel.expanded < HIT_AP || !strcmp(key, panel.job_key)))
      panel_cancel();
  } else {
    // Report in the card of that network, opening it if nothing else is open
    for (int i = 0; join && !panel.expanded && i < panel.nap; i++) {
      panel_ap_key(&panel.ap[i], key, sizeof(key));
      if (!strcmp(key, panel.job_key)) {
        panel.expanded = HIT_AP + i;
        snprintf(panel.expanded_key, sizeof(panel.expanded_key), "%s", key);
      }
    }
    snprintf(panel.error, sizeof(panel.error), "%.127s",
             panel.cout[0] ? panel.cout : "Connection failed");
  }
  panel_refetch();
  panel_draw();
}

// ----- VPN -----
static void panel_vpn_toggle(int i) {
  if (i >= panel.nvpn || panel.vpn[i].read_only)
    return;
  const PanelVpn *v = &panel.vpn[i];
  bool mine = panel.vfd >= 0 && !strcmp(v->uuid, panel.vpn_job);
  bool up = mine ? !panel.vpn_up : !v->state[0]; // clicking again cancels
  if (panel.vfd >= 0)
    close(panel.vfd); // the newer choice wins
  panel.vpn_up = up;
  panel.vlen = 0;
  panel.vpn_error[0] = '\0';
  snprintf(panel.vpn_job, sizeof(panel.vpn_job), "%s", v->uuid);
  panel.vfd = panel_job(up ? job_vpn_up : job_vpn_down, panel.vpn_job);
}

static void panel_vpn_read(void) {
  ssize_t r = 0;
  while (panel.vlen < sizeof(panel.vout) - 1 &&
         (r = read(panel.vfd, panel.vout + panel.vlen, sizeof(panel.vout) - 1 - panel.vlen)) > 0)
    panel.vlen += (size_t)r;
  if (r < 0 && (errno == EAGAIN || errno == EINTR))
    return;
  close(panel.vfd);
  panel.vfd = -1;
  panel.vout[panel.vlen] = '\0';
  panel.vout[strcspn(panel.vout, "\n")] = '\0';
  if (strcmp(panel.vout, "OK"))
    snprintf(panel.vpn_error, sizeof(panel.vpn_error), "VPN Action failed: %.100s", panel.vout);
  panel.saved_ms = 0;
  panel.info_ms = panel.net_ms = 0; // the public IP has likely changed
  panel_refetch();
  panel_draw();
}

static void panel_info_read(void) {
  ssize_t r = 0;
  while (panel.ilen < sizeof(panel.iout) - 1 &&
         (r = read(panel.ifd, panel.iout + panel.ilen, sizeof(panel.iout) - 1 - panel.ilen)) > 0)
    panel.ilen += (size_t)r;
  if (r < 0 && (errno == EAGAIN || errno == EINTR))
    return;
  close(panel.ifd);
  panel.ifd = -1;
  panel.iout[panel.ilen] = '\0';
  char *isp = strchr(panel.iout, '\n');
  if (isp) {
    *isp++ = '\0';
    char *dns = isp + strcspn(isp, "\n");
    if (*dns)
      *dns++ = '\0';
    snprintf(panel.ip, sizeof(panel.ip), "%.63s", panel.iout);
    snprintf(panel.isp, sizeof(panel.isp), "%.95s", isp);
    snprintf(panel.dns, sizeof(panel.dns), "%.511s", dns);
  }
  panel_draw();
}

#include "bluetooth.inc.c"

static void panel_tick(void) {
  if (!panel.open)
    return;
  bool redraw = false;
  for (int t = 0; t < 2; t++) {
    if (scan_block[t] && now_ms() >= scan_block[t]) {
      scan_block[t] = 0;
      redraw = true;
    }
    if (!panel.spin_ms[t])
      continue;
    // Turn until the scan is done, then finish the current revolution
    uint64_t now = now_ms();
    bool scanning = t ? bt.scan_fd >= 0 : panel.sfd >= 0;
    if (!scanning && !panel.spin_end[t])
      panel.spin_end[t] = panel.spin_ms[t] + ((now - panel.spin_ms[t]) / PANEL_SPIN_MS + 1) * PANEL_SPIN_MS;
    if (panel.spin_end[t] && now >= panel.spin_end[t])
      panel.spin_ms[t] = panel.spin_end[t] = 0;
    redraw = true;
  }
  if (panel.slide_ms) {
    bool done = now_ms() - panel.slide_ms >= PANEL_SLIDE_MS;
    panel_draw();
    // keep the growing card in view
    int over = panel.card_bottom + 8 + panel.tab_extra - panel.view_h;
    int room = panel.card_top - PANEL_TOP;
    if (over > 0 && room > 0) {
      panel.scroll += over < room ? over : room;
      panel_draw();
    }
    if (done)
      panel.slide_ms = 0;
  }
  bool caret = (now_ms() / 500) % 2 == 0;
  if (caret != panel.caret) {
    panel.caret = caret;
    if (panel.search_focus || panel_prompt())
      redraw = true;
  }
  uint64_t now = now_ms();
  if (panel.join_ms && now - panel.join_ms >= PANEL_JOIN_MS) {
    panel.join_ms = 0;
    redraw = true;
  }
  if (panel.copied && now - panel.copied_ms >= 1200) { // "copied" mark ends
    panel.copied = 0;
    redraw = true;
  }
  if (redraw)
    panel_draw();
  // while a switch is busy, ask for the real state often
  if (wifi_want_ms && now - panel.fetched_ms >= PANEL_POLL_MS)
    panel_fetch();
  if (bt.want >= 0 && bt.job_fd < 0 && now - bt.fetched_ms >= PANEL_POLL_MS)
    panel_bt_fetch();
  if (panel.tab == 1 && now - bt.fetched_ms >= PANEL_REFRESH_MS)
    panel_bt_fetch();
  bool quiet = !panel_prompt() || panel.cfd >= 0; // don't shuffle under a prompt
  bool changed = panel.dirty_ms && now - panel.dirty_ms >= PANEL_DEBOUNCE_MS;
  if (panel.fd < 0 && quiet && (changed || now - panel.fetched_ms >= PANEL_REFRESH_MS)) {
    panel.dirty_ms = 0;
    if (changed)
      panel.saved_ms = 0; // profiles may have changed too
    panel_fetch();
  }
}

// ----- drawing -----
static void panel_rgb(cairo_t *cr, uint32_t c) {
  cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0,
                       (c & 255) / 255.0);
}

static void panel_box(cairo_t *cr, double x, double y, double w, double h,
                      uint32_t color) {
  cairo_rectangle(cr, x, y, w, h);
  panel_rgb(cr, color);
  cairo_fill(cr);
}

// align: 0 left at x, 1 right edge at x, 2 centered on x. y is the middle.
static void panel_css_font(PangoFontDescription *fd, const Style *s);
static void panel_rgba(cairo_t *cr, uint32_t c, double alpha);

static void panel_text_styled(cairo_t *cr, const char *s, double x, double y, int size,
                              uint32_t color, int align, bool bold, bool icon, int max_w,
                              const Style *st) {
  PangoLayout *l = tracked_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  if (icon)
    pango_font_description_set_family(fd, PANEL_ICON_FONT);
  pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
  pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  if (st)
    panel_css_font(fd, st);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, s, -1);
  if (max_w > 0) {
    pango_layout_set_width(l, max_w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
  }
  int tw, th;
  pango_layout_get_pixel_size(l, &tw, &th);
  double px = x - (align == 1 ? tw : align == 2 ? tw / 2.0 : 0), py = y - th / 2.0;
  if (icon) {
    // Icon glyphs sit unevenly in their cell: centre what is actually drawn
    PangoRectangle ink;
    pango_layout_get_pixel_extents(l, &ink, NULL);
    px = x - ink.x - ink.width / 2.0;
    py = y - ink.y - ink.height / 2.0;
  }
  if (st && st->color_set)
    panel_rgba(cr, st->color, 1);
  else
    panel_rgb(cr, color);
  cairo_move_to(cr, px, py);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static void panel_text(cairo_t *cr, const char *s, double x, double y, int size,
                       uint32_t color, int align, bool bold, bool icon, int max_w) {
  panel_text_styled(cr, s, x, y, size, color, align, bold, icon, max_w, NULL);
}

// ----- CSS: #panel-tab, #panel-search, #panel-header, #panel-subheader,
// #panel-refresh. Unset properties keep the built-in look. -----
static Style panel_css(const char *id) {
  return style_resolve_module_only(&g_style_sheet, id, NULL);
}

static void panel_css_state(Style *s, const char *id, const char *state) {
  Style o = style_resolve_state_only(&g_style_sheet, id, state);
  *s = style_overlay(s, &o);
}

static void panel_rgba(cairo_t *cr, uint32_t c, double alpha) { // 0xRRGGBBAA
  cairo_set_source_rgba(cr, (c >> 24) / 255.0, ((c >> 16) & 255) / 255.0,
                        ((c >> 8) & 255) / 255.0, (c & 255) / 255.0 * alpha);
}

static void panel_css_font(PangoFontDescription *fd, const Style *s) {
  if (s->font_size_set)
    pango_font_description_set_absolute_size(fd, s->font_size * PANGO_SCALE);
  if (s->font_weight_set) {
    const char *w = s->font_weight;
    int n = !strcmp(w, "bold") ? 700 : !strcmp(w, "normal") ? 400 : atoi(w);
    if (n >= 100 && n <= 1000)
      pango_font_description_set_weight(fd, (PangoWeight)n);
  }
}

// Background (color or gradient) and border; `bg` / `border` are the built-in
// 0xRRGGBB colors, -1 = none.
static void panel_css_box(cairo_t *cr, const Style *s, double x, double y,
                          double w, double h, long bg, long border) {
  double rad = s->radius_set ? (s->radius < 0 ? h / 2 : s->radius) : 0;
  cairo_save(cr);
  cairo_rounded_rect(cr, x, y, w, h, rad);
  if (s->bg_gradient) {
    int d = s->gradient_dir;
    cairo_pattern_t *p = cairo_pattern_create_linear(
        d == 2 ? x + w : x, d == 1 ? y + h : y, d == 3 ? x + w : x, d == 0 ? y + h : y);
    uint32_t c[2] = {s->gradient_start, s->gradient_end};
    for (int i = 0; i < 2; i++)
      cairo_pattern_add_color_stop_rgba(p, i ? 1 - s->grad_in2 : s->grad_in1,
          (c[i] >> 24) / 255.0, ((c[i] >> 16) & 255) / 255.0,
          ((c[i] >> 8) & 255) / 255.0, (c[i] & 255) / 255.0);
    cairo_set_source(cr, p);
    cairo_fill(cr);
    cairo_pattern_destroy(p);
  } else if (s->background_set) {
    panel_rgba(cr, s->background, 1);
    cairo_fill(cr);
  } else if (bg >= 0) {
    panel_rgb(cr, bg);
    cairo_fill(cr);
  }
  cairo_new_path(cr);
  double bw[4], col[4][4];
  for (int i = 0; i < 4; i++) {
    // any border property replaces the built-in border
    bool own = s->border_w_set || s->border_c_set || s->border_color_set;
    bw[i] = (s->border_w_set >> i) & 1 ? s->border_w[i] : own || border >= 0 ? 1 : 0;
    uint32_t c = (s->border_c_set >> i) & 1 ? s->border_c[i]
                 : s->border_color_set      ? s->border_color
                 : border >= 0              ? ((uint32_t)border << 8) | 0xff
                 : s->color_set             ? s->color
                                            : 0x908caaff;
    for (int k = 0; k < 4; k++)
      col[i][k] = ((c >> (24 - 8 * k)) & 255) / 255.0;
  }
  draw_box_border(cr, x, y, w, h, rad, bw, col);
  cairo_restore(cr);
}

// Connection, VPN or device box: #panel-entry, .open, :hover
static void panel_entry_box(cairo_t *cr, int y, int h, bool hov, bool open,
                            uint32_t bg, uint32_t border) {
  Style st = panel_css("panel-entry");
  if (open)
    panel_css_state(&st, "panel-entry", "open");
  if (hov)
    panel_css_state(&st, "panel-entry", "hover");
  panel_css_box(cr, &st, 10, y, PANEL_W - 20, h, bg, border);
}

// Detail box: #panel-info. Fill first, `edge` (the border) over the contents.
static void panel_info_box(cairo_t *cr, int y, int h, bool edge) {
  Style st = panel_css("panel-info");
  if (edge) {
    st.background_set = st.bg_gradient = false;
  } else {
    st.border_w_set = st.border_c_set = 0;
    st.border_color_set = false;
  }
  panel_css_box(cr, &st, 10, y, PANEL_W - 20, h, edge ? -1 : 0x2a273f, edge ? 0x56526e : -1);
}

// Label or value of a detail row: #panel-info-text, :hover
static void panel_info_text(cairo_t *cr, const char *s, double x, double y, int size,
                            uint32_t color, int align, bool bold, int max_w, bool hov) {
  Style st = panel_css("panel-info-text");
  if (hov)
    panel_css_state(&st, "panel-info-text", "hover");
  panel_text_styled(cr, s, x, y, size, color, align, bold, false, max_w, &st);
}

// Built-in highlight of a hovered detail row, dropped once CSS styles the box
// behind it or the hovered text
static void panel_row_hl(cairo_t *cr, int x, int y, int w) {
  Style box = panel_css("panel-info");
  Style text = style_resolve_state_only(&g_style_sheet, "panel-info-text", "hover");
  if (!box.background_set && !box.bg_gradient && !text.color_set)
    panel_box(cr, x, y, w, PANEL_LINE, 0x393552);
}

// 38x20 switch: #panel-toggle and #panel-toggle-knob. `track` / `knob` are the
// built-in colors.
static void panel_switch(cairo_t *cr, int x, int y, bool on, bool hov, bool dis,
                         bool busy, uint32_t track, uint32_t knob) {
  static const char *ids[] = {"panel-toggle", "panel-toggle-knob"};
  Style part[2];
  for (int i = 0; i < 2; i++) {
    part[i] = panel_css(ids[i]);
    if (on)
      panel_css_state(&part[i], ids[i], "active");
    if (hov)
      panel_css_state(&part[i], ids[i], "hover");
    if (!on || dis || busy) // off looks disabled but stays clickable
      panel_css_state(&part[i], ids[i], "disabled");
    if (busy)
      panel_css_state(&part[i], ids[i], "busy");
  }
  panel_css_box(cr, &part[0], x, y, 38, 20, track, -1);
  panel_css_box(cr, &part[1], on ? x + 20 : x + 2, y + 2, 16, 16, knob, -1);
}

// `part`: "panel-entry-icon", "-icon-right", "-title" or "-sub"
static void panel_entry_text(cairo_t *cr, const char *part, const char *s, double x, double y,
                             int size, uint32_t color, bool bold, int max_w) {
  Style st = panel_css(part);
  bool icon = !strncmp(part, "panel-entry-icon", 16);
  panel_text_styled(cr, s, x, y, size, color, icon ? 2 : 0, bold, icon, max_w, &st);
}

// panel_text() with the color and font of `s`
static void panel_css_text(cairo_t *cr, const Style *s, const char *str, double x,
                           double y, int size, uint32_t color, double alpha,
                           int align, bool bold, int max_w) {
  PangoLayout *l = tracked_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
  pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  panel_css_font(fd, s);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, str, -1);
  if (max_w > 0) {
    pango_layout_set_width(l, max_w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
  }
  int tw, th;
  pango_layout_get_pixel_size(l, &tw, &th);
  if (s->color_set)
    panel_rgba(cr, s->color, alpha);
  else
    panel_rgb(cr, color);
  cairo_move_to(cr, x - (align == 2 ? tw / 2.0 : 0), y - th / 2.0);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

// Placeholder like "Scanning…" or "Not connected": #panel-status
static void panel_status(cairo_t *cr, const char *s, double x, double y, int align,
                         uint32_t color, int max_w) {
  Style st = panel_css("panel-status");
  panel_text_styled(cr, s, x, y, 12, color, align, false, false, max_w, &st);
}

static void panel_subheader(cairo_t *cr, const char *s, double y) {
  Style st = panel_css("panel-subheader");
  panel_css_text(cr, &st, s, 12, y, 11, 0x908caa, 1, 0, true, 0);
}

static void panel_caret(cairo_t *cr, const char *s, double x, double y, int size, int max_w,
                        const Style *st) {
  if (!panel.caret)
    return;
  PangoLayout *l = tracked_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
  pango_font_description_set_weight(fd, PANGO_WEIGHT_NORMAL);
  panel_css_font(fd, st);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, s, -1);
  int tw, th;
  pango_layout_get_pixel_size(l, &tw, &th);
  g_object_unref(l);
  panel_box(cr, x + (tw < max_w ? tw : max_w) + 1, y - 8, 1.5, 16, st->color_set ? st->color >> 8 : 0xe0def4);
}

// Centered on its ink so that it turns in place.
static bool panel_scan_blocked(void) { // on the current tab
  bool off = panel.tab ? bt.want == 0 || (bt.loaded && bt.power != 1) : !panel.radio;
  return off || now_ms() < scan_block[panel.tab] || (panel.tab == 1 && panel_bt_acting());
}

static void panel_refresh_icon(cairo_t *cr, double x, double y,
                               const Style *st) {
  PangoLayout *l = tracked_layout(cr);
  PangoFontDescription *fd = pango_font_description_new();
  pango_font_description_set_family(fd, PANEL_ICON_FONT);
  pango_font_description_set_absolute_size(fd, (st->font_size_set ? st->font_size : 17) * PANGO_SCALE);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, ICON_REFRESH, -1);
  PangoRectangle ink;
  pango_layout_get_pixel_extents(l, &ink, NULL);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  uint64_t spin = panel.spin_ms[panel.tab]; // only drawn on tabs 0 and 1
  if (spin)
    cairo_rotate(cr, (now_ms() - spin) % PANEL_SPIN_MS * 2 * M_PI / PANEL_SPIN_MS);
  panel_rgb(cr, spin ? 0xc4a7e7 : panel_scan_blocked() ? 0x56526e : panel.hover == HIT_REFRESH ? 0xe0def4 : 0x908caa);
  if (st->color_set)
    panel_rgba(cr, st->color, 1);
  cairo_move_to(cr, -(ink.x + ink.width / 2.0), -(ink.y + ink.height / 2.0));
  pango_cairo_show_layout(cr, l);
  cairo_restore(cr);
  g_object_unref(l);
}

static void panel_hit_add(int x, int y, int w, int h, int id) {
  if (panel.nhit < (int)LENGTH(panel.hit)) {
    panel.hit[panel.nhit].x = x;
    panel.hit[panel.nhit].y = y + panel.hit_dy;
    panel.hit[panel.nhit].w = w;
    panel.hit[panel.nhit].h = h;
    panel.hit[panel.nhit++].id = id;
  }
}

static int panel_hit_at(double x, double y) {
  if (x < 0 || y < 0)
    return HIT_NONE;
  x -= panel.pad_l - 10; // surface -> layout coordinates
  y -= panel.pad_t - 10;
  if (y >= panel.view_h)
    return HIT_NONE;
  for (int i = panel.nhit - 1; i >= 0; i--)
    if (x >= panel.hit[i].x && x < panel.hit[i].x + panel.hit[i].w &&
        y >= panel.hit[i].y && y < panel.hit[i].y + panel.hit[i].h)
      return panel.hit[i].id;
  return HIT_NONE;
}

static bool panel_shows(const PanelAp *a) {
  return !panel.search[0] || strcasestr(a->ssid, panel.search);
}

// Link speed of a connected device, "" when unknown.
static void panel_speed(const PanelLink *l, char *out, size_t n) {
  out[0] = '\0';
  if (!strcmp(l->type, "wifi")) {
    for (int i = 0; i < panel.nap; i++)
      if (panel.ap[i].in_use)
        snprintf(out, n, "%s", panel.ap[i].rate);
    return;
  }
  char path[96];
  int mbps = 0;
  snprintf(path, sizeof(path), "/sys/class/net/%s/speed", l->dev);
  FILE *f = fopen(path, "r");
  if (!f)
    return;
  if (fscanf(f, "%d", &mbps) == 1 && mbps >= 1000)
    snprintf(out, n, "%g Gbps", mbps / 1000.0);
  else if (mbps > 0)
    snprintf(out, n, "%d Mbps", mbps);
  fclose(f);
}

// Fill `k`/`v` with the detail lines of an entry; returns their count.
static int panel_details(int id, const char *k[9], char v[9][96]) {
  int n = 0;
#define ADD(key, val)                                                          \
  do {                                                                         \
    k[n] = key;                                                                \
    snprintf(v[n], 96, "%s", (val)[0] ? (val) : "N/A");                        \
    n++;                                                                       \
  } while (0)
  if (id < HIT_AP) {
    const PanelLink *l = &panel.link[id - HIT_ACTIVE];
    const char *ssid = "";
    for (int i = 0; i < panel.nap; i++)
      if (panel.ap[i].in_use)
        ssid = panel.ap[i].ssid;
    char speed[24];
    panel_speed(l, speed, sizeof(speed));
    if (!strcmp(l->type, "wifi"))
      ADD("SSID", ssid);
    else
      ADD("Interface", l->dev);
    ADD("IPv4 Address", l->ip4);
    ADD("IPv6 Address", l->ip6);
    ADD("Gateway", l->gw);
    ADD("IPv4 DNS", l->dns4);
    ADD("IPv6 DNS", l->dns6);
    ADD("MAC Address", l->mac);
    ADD("Speed", speed);
  } else {
    const PanelAp *a = &panel.ap[id - HIT_AP];
    char sig[8];
    snprintf(sig, sizeof(sig), "%d%%", a->signal);
    ADD("SSID", a->ssid);
    ADD("Security", a->security[0] ? a->security : "Open");
    ADD("Signal", sig);
    ADD("BSSID", a->bssid);
    ADD("Channel", a->chan);
    ADD("Frequency", a->freq);
    ADD("Max rate", a->rate);
  }
#undef ADD
  return n;
}

// 32x28 icon button: #panel-copy, #panel-disconnect, :hover
// Action buttons: #panel-button for all, then the button's own selector;
// :hover in the same order
static Style panel_button_css(const char *id, bool hov) {
  Style st = panel_css("panel-button"), own = panel_css(id);
  st = style_overlay(&st, &own);
  if (hov) {
    panel_css_state(&st, "panel-button", "hover");
    panel_css_state(&st, id, "hover");
  }
  return st;
}

static void panel_icon_button(cairo_t *cr, int x, int y, const char *css,
                              const char *icon, bool hov, uint32_t bg, uint32_t fg) {
  Style st = panel_css(css);
  if (hov)
    panel_css_state(&st, css, "hover");
  panel_css_box(cr, &st, x, y, 32, 28, bg, -1);
  panel_text_styled(cr, icon, x + 16, y + 14, 16, fg, 2, false, true, 0, &st);
}

// The disconnect button of a connection or device
static void panel_button(cairo_t *cr, int x, int y, const char *icon, int id,
                         uint32_t bg, uint32_t fg) {
  bool hov = panel.hover == id;
  panel_icon_button(cr, x, y, "panel-disconnect", icon, hov, hov ? 0x56526e : bg, fg);
  if (y >= PANEL_TOP)
    panel_hit_add(x, y, 32, 28, id);
}

static void panel_border(cairo_t *cr, int x, int y, int w, int h, uint32_t color) {
  cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
  panel_rgb(cr, color);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
}

// Labelled button; `filled` marks the active look.
static void panel_wide_button(cairo_t *cr, int x, int y, int w, const char *icon,
                              const char *label, int id, uint32_t accent, bool filled) {
  bool hov = panel.hover == id;
  uint32_t bg = filled ? (hov ? 0xd7c2f5 : accent) : (hov ? 0x393552 : 0x2a273f);
  uint32_t fg = filled ? 0x232136 : accent;
  const char *css = id == HIT_CANCEL || id == HIT_BT_NO ? "panel-button-cancel"
                    : id == HIT_BT_YES ? "panel-button-confirm"
                    : id >= HIT_BT_PAIR && id < HIT_BT_UNPAIR ? "panel-button-pair"
                    : id >= HIT_BT_UNPAIR && id < HIT_BT_INFO ? "panel-button-unpair"
                    : id == HIT_DROP || (id >= HIT_FORGET && id < HIT_QR) ? "panel-button-forget"
                    : id >= HIT_QR && id < HIT_SECRET ? "panel-button-qr"
                                                      : "panel-button-connect";
  Style st = panel_button_css(css, hov);
  panel_css_box(cr, &st, x, y, w, PANEL_BTN_H, bg, hov || filled ? accent : 0x44415a);
  panel_text_styled(cr, icon, x + w / 2.0 - 34, y + PANEL_BTN_H / 2.0, 15, fg, 2, false, true, 0, &st);
  panel_text_styled(cr, label, x + w / 2.0 + 10, y + PANEL_BTN_H / 2.0, 12, fg, 2, true, false, 0, &st);
  if (y >= PANEL_TOP)
    panel_hit_add(x, y, w, PANEL_BTN_H, id);
}

static const char *panel_signal_icon(int signal) {
  // same steps as nmcli's own signal bars
  return signal > 80   ? ICON_SIGNAL_4
         : signal > 55 ? ICON_SIGNAL_3
         : signal > 30 ? ICON_SIGNAL_2
         : signal > 5  ? ICON_SIGNAL_1
                       : ICON_SIGNAL_0;
}

// The QR code, or why there is none, centred in a box starting at x, y.
static void panel_qr_draw(cairo_t *cr, int x, int y, int w, int h) {
  int cx = x + w / 2, cy = y + h / 2;
  if (panel.qfd >= 0 || !panel.qr[0]) {
    panel_text(cr, "Loading…", cx, cy, 12, 0x908caa, 2, false, false, 0);
    return;
  }
  if (!strncmp(panel.qr, "ERR ", 4)) {
    char msg[96];
    snprintf(msg, sizeof(msg), "%.*s", (int)strcspn(panel.qr + 4, "\n"), panel.qr + 4);
    panel_text(cr, msg, cx, cy, 12, 0xeb6f92, 2, false, false, w - 20);
    return;
  }
  // Two characters per module, one line per row
  int n = (int)strcspn(panel.qr, "\n") / 2;
  if (n <= 0)
    return;
  int m = PANEL_QR_PX / (n + 8); // 4 modules of quiet zone on each side
  if (m < 1)
    return;
  int size = (n + 8) * m, left = cx - size / 2, top = cy - size / 2;
  panel_box(cr, left, top, size, size, 0xffffff);
  const char *line = panel.qr;
  for (int row = 0; row < n && *line; row++) {
    int len = (int)strcspn(line, "\n");
    for (int col = 0; col < n && col * 2 < len; col++)
      if (line[col * 2] == '#')
        cairo_rectangle(cr, left + (col + 4) * m, top + (row + 4) * m, m, m);
    line += len + (line[len] == '\n');
  }
  panel_rgb(cr, 0x000000);
  cairo_fill(cr);
}

// Stored password, laid out like the other info rows: a click copies it, the
// eye next to the label reveals it. `dx` and `live` follow the info slide.
static void panel_secret_row(cairo_t *cr, int ly, int dx, bool live) {
  int rt = ly - PANEL_LINE / 2;
  bool done = panel.copied == HIT_SECRET && now_ms() - panel.copied_ms < 1200;
  if (live && panel.hover == HIT_SECRET)
    panel_row_hl(cr, 14, rt, PANEL_W - 28);
  const char *text = done ? "Copied" : panel.pwfd < 0 && !panel.secret[0] ? "N/A" : "********";
  bool rh = live && panel.hover == HIT_SECRET;
  panel_info_text(cr, "Password", 22 - dx, ly, 11, 0x908caa, 0, false, 0, rh);
  panel_info_text(cr, text, PANEL_W - 22 - dx, ly, 12, done ? 0xc4a7e7 : 0xe0def4, 1, true, 230, rh);
  if (live && rt >= PANEL_TOP) {
    panel_hit_add(14, rt, PANEL_W - 28, PANEL_LINE, HIT_SECRET);
  }
}

// An active connection: header box, then (expanded) info or QR code, and the
// buttons, each in its own border. Returns the height.
static int panel_active_card(cairo_t *cr, int y, int id, const char *icon,
                             const char *title, const char *sub) {
  int off = id - HIT_ACTIVE, w = PANEL_W - 20;
  bool open = panel.expanded == id;
  bool wifi = !strcmp(panel.link[off].type, "wifi");
  bool hov = panel.hover == id || panel.hover == HIT_DISCONNECT + off;
  panel_entry_box(cr, y, PANEL_ROW, hov, open, hov ? 0x393552 : 0x2a273f, open ? 0x8b5cf6 : 0x56526e);
  panel_entry_text(cr, "panel-entry-icon", icon, 34, y + 26, 20, hov ? 0xc4a7e7 : 0x9893a5, false, 0);
  panel_entry_text(cr, "panel-entry-title", title, 58, y + 18, 13, 0xe0def4, false, 234);
  panel_entry_text(cr, "panel-entry-sub", sub, 58, y + 36, 11, 0x908caa, false, 234);
  // only the header opens and closes the card
  int top = y < PANEL_TOP ? PANEL_TOP : y;
  if (y + PANEL_ROW > top)
    panel_hit_add(10, top, w, y + PANEL_ROW - top, id);
  panel_button(cr, PANEL_W - 52, y + 12, ICON_DISCONNECT, HIT_DISCONNECT + off, 0x44415a, 0xe0def4);
  if (!open)
    return PANEL_ROW;

  const char *k[9];
  char v[9][96];
  int n = panel_details(id, k, v);
  double pos = wifi ? panel_slide() : 0;
  int info_h = (n + wifi) * PANEL_LINE + 12; // Wi-Fi adds the password row
  int box_h = info_h + (int)((PANEL_QR_H - info_h) * pos + 0.5);
  int by = y + PANEL_ROW + PANEL_GAP;
  panel_info_box(cr, by, box_h, false);

  // Info leaves to the left as the code comes in from the right
  int dx = (int)(pos * w + 0.5);
  cairo_save(cr);
  cairo_rectangle(cr, 11, by + 1, w - 2, box_h - 2);
  cairo_clip(cr);
  for (int i = 0; pos < 1 && i < n; i++) {
    int ly = by + 16 + i * PANEL_LINE;
    int rt = ly - PANEL_LINE / 2;
    bool hovr = panel.hover == HIT_INFO + i;
    bool done = panel.copied == HIT_INFO + i && now_ms() - panel.copied_ms < 1200;
    if (hovr && pos <= 0)
      panel_row_hl(cr, 14, rt, w - 8);
    panel_info_text(cr, k[i], 22 - dx, ly, 11, 0x908caa, 0, false, 0, hovr && pos <= 0);
    panel_info_text(cr, done ? "Copied" : v[i], PANEL_W - 22 - dx, ly, 12, done ? 0xc4a7e7 : 0xe0def4, 1, true, 230, hovr && pos <= 0);
    if (pos <= 0 && rt >= PANEL_TOP)
      panel_hit_add(14, rt, w - 8, PANEL_LINE, HIT_INFO + i);
  }
  if (wifi) {
    panel_secret_want(panel.link[off].dev);
    if (pos < 1)
      panel_secret_row(cr, by + 16 + n * PANEL_LINE, dx, pos <= 0);
  }
  if (pos > 0)
    panel_qr_draw(cr, 10 + w - dx, by, w, box_h);
  cairo_restore(cr);
  panel_info_box(cr, by, box_h, true);

  int bty = by + box_h + PANEL_GAP;
  if (wifi) {
    int bw = (w - PANEL_GAP) / 2;
    panel_wide_button(cr, 10, bty, bw, ICON_FORGET, "Forget", HIT_FORGET + off, 0xeb6f92, false);
    panel_wide_button(cr, 10 + w - bw, bty, bw, panel.qr_on ? ICON_INFO : ICON_QR,
                      panel.qr_on ? "Show info" : "QR code", HIT_QR + off, 0xc4a7e7, panel.qr_on);
  } else {
    panel_wide_button(cr, 10, bty, w, ICON_FORGET, "Forget", HIT_FORGET + off, 0xeb6f92, false);
  }
  int h = bty + PANEL_BTN_H - y;
  panel.card_top = y;
  panel.card_bottom = y + h;
  return h;
}

static bool ap_saved_idle(int id) {
  return panel.ap[id - HIT_AP].uuid[0] && !panel.ap[id - HIT_AP].in_use;
}

// Draw an entry card plus its details when expanded; returns the height.
static int panel_card(cairo_t *cr, int y, int id, const char *icon,
                      const char *title, const char *sub, const char *right,
                      bool right_icon) {
  const char *k[9];
  char v[9][96];
  bool open = panel.expanded == id;
  const PanelAp *p = open ? panel_prompt() : NULL;
  bool saved = ap_saved_idle(id);
  int n = open && !p && !saved ? panel_details(id, k, v) : 0;
  bool field = p && p->security[0];
  const PanelAp *ap = &panel.ap[id - HIT_AP];
  char akey[160] = "";
  panel_ap_key(ap, akey, sizeof(akey));
  bool joining = panel.job == JOB_CONNECT && !strcmp(akey, panel.job_key);
  if (joining)
    sub = "Connecting…";
  int tw = 270;
  bool hov = panel.hover == id;
  int h = PANEL_ROW;
  panel_entry_box(cr, y, h, hov, open, 0x2a273f, open ? 0x8b5cf6 : 0x56526e);
  panel_entry_text(cr, "panel-entry-icon", icon, 34, y + 26, 20, hov ? 0xc4a7e7 : 0x9893a5, false, 0);
  panel_entry_text(cr, "panel-entry-title", title, 58, y + 18, 13, 0xe0def4, p != NULL, tw);
  panel_entry_text(cr, "panel-entry-sub", sub, 58, y + 36, 11, 0x908caa, false, tw);
  if (right[0] && right_icon)
    panel_entry_text(cr, "panel-entry-icon-right", right, PANEL_W - 36, y + 26, 15, 0x908caa, false, 0);
  else if (right[0])
    panel_text(cr, right, PANEL_W - 24, y + 26, 11, 0x908caa, 1, true, false, 0);
  int top = y < PANEL_TOP ? PANEL_TOP : y; // clicks stop at the pinned area
  if (y + PANEL_ROW > top)
    panel_hit_add(10, top, PANEL_W - 20, y + PANEL_ROW - top, id);
  // Without a prompt: info box and buttons, each on its own
  if (open && !p && (saved || n)) {
    int iy = y + PANEL_ROW + PANEL_GAP;
    int box_h = (saved ? 1 : n) * PANEL_LINE + 12;
    panel_info_box(cr, iy, box_h, false);
    for (int i = 0; i < n; i++) {
      int ly = iy + 16 + i * PANEL_LINE, rt = ly - PANEL_LINE / 2;
      bool rh = panel.hover == HIT_ROW + 200 + i;
      if (rh)
        panel_row_hl(cr, 14, rt, PANEL_W - 28);
      panel_info_text(cr, k[i], 22, ly, 11, 0x908caa, 0, false, 0, rh);
      panel_info_text(cr, v[i], PANEL_W - 22, ly, 12, 0xe0def4, 1, true, 230, rh);
      if (rt >= PANEL_TOP)
        panel_hit_add(14, rt, PANEL_W - 28, PANEL_LINE, HIT_ROW + 200 + i);
    }
    if (saved) {
      panel_secret_want(ap->uuid);
      panel_secret_row(cr, iy + 16, 0, true);
    }
    panel_info_box(cr, iy, box_h, true);
    int cy = iy + box_h;
    if (saved) {
      cy += PANEL_GAP;
      if (panel.error[0]) {
        panel_text(cr, panel.error, 20, cy + 6, 11, 0xeb6f92, 0, false, false, PANEL_W - 40);
        cy += 20;
      }
      int bw = (PANEL_W - 20 - PANEL_GAP) / 2;
      panel_wide_button(cr, 10, cy, bw, ICON_FORGET, "Forget", HIT_DROP, 0xeb6f92, false);
      panel_wide_button(cr, PANEL_W - 10 - bw, cy, bw, ICON_CONNECT, "Connect",
                        HIT_JOIN + id - HIT_AP, 0xc4a7e7, false);
      cy += PANEL_BTN_H;
    }
    h = cy - y;
  }
#define HIT(x_, y_, w_, h_, id_)                                               \
  if ((y_) >= PANEL_TOP)                                                       \
  panel_hit_add(x_, y_, w_, h_, id_)
  if (p) {
    int cy = y + PANEL_ROW + PANEL_GAP;
    if (field) {
    // #panel-password works like #panel-search without :hover; the eye like
    // #panel-refresh
    bool focus = !panel.search_focus, eye = panel.hover == HIT_EYE;
    Style st = panel_css("panel-password"), str = st; // states change the box only
    if (focus)
      panel_css_state(&st, "panel-password", "focus");
    panel_css_box(cr, &st, 10, cy, PANEL_W - 20, 40, 0x2a273f,
                  focus ? 0x8b5cf6 : -1);
    char shown[sizeof(panel.pw) * 3] = "";
    for (const char *c = panel.pw; !panel.pw_show && *c; c++)
      if ((*c & 0xc0) != 0x80)
        strcat(shown, "•");
    const char *text = panel.pw_show ? panel.pw : shown;
    panel_css_text(cr, &str, panel.pw[0] ? text : "Enter password", 24, cy + 20, 12,
                   panel.pw[0] ? 0xe0def4 : 0x6e6a86, panel.pw[0] ? 1 : 0.5, 0, false,
                   PANEL_W - 82);
    if (focus)
      panel_caret(cr, text, 24, cy + 20, 12, PANEL_W - 82, &str);
    Style es = panel_css("panel-password-eye");
    if (eye)
      panel_css_state(&es, "panel-password-eye", "hover");
    panel_css_box(cr, &es, PANEL_W - 46, cy + 5, 30, 30, eye ? 0x56526e : -1, -1);
    panel_text_styled(cr, panel.pw_show ? ICON_EYE_OFF : ICON_EYE, PANEL_W - 31, cy + 20, 16,
                      eye ? 0xe0def4 : 0x908caa, 2, false, true, 0, &es);
    HIT(10, cy, PANEL_W - 20, 40, HIT_PW);
    HIT(PANEL_W - 46, cy + 5, 30, 30, HIT_EYE); // on top of the box
    cy += 40 + PANEL_GAP;
    }
    if (panel.error[0]) {
      panel_text(cr, panel.error, 20, cy + 6, 11, 0xeb6f92, 0, false, false, PANEL_W - 40);
      cy += 20;
    }
    int bw = (PANEL_W - 20 - PANEL_GAP) / 2;
    panel_wide_button(cr, 10, cy, bw, "", "Cancel", HIT_CANCEL, 0xeb6f92, false);
    panel_wide_button(cr, PANEL_W - 10 - bw, cy, bw, ICON_CONNECT, joining ? "Wait…" : "Connect",
                      HIT_CONNECT, 0xc4a7e7, false);
    h = cy + PANEL_BTN_H - y;
  }
#undef HIT
  if (open) {
    panel.card_top = y;
    panel.card_bottom = y + h;
  }
  return h;
}

// DNS row fill. Borders and radius belong to the table (#panel-dns).
static void panel_dns_fill(cairo_t *cr, const char *id, int y, int h) {
  Style st = panel_css(id);
  st.radius_set = st.color_set = st.border_color_set = false;
  st.border_w_set = st.border_c_set = 0;
  panel_css_box(cr, &st, 10, y, PANEL_W - 20, h, -1, -1);
}

static void panel_dns_text(cairo_t *cr, const char *id, const char *s, int x, int y, int size,
                           uint32_t color, int align, bool bold, int max_w) {
  Style st = panel_css(id);
  panel_text_styled(cr, s, x, y, size, color, align, bold, false, max_w, &st);
}

static const char *panel_dns_provider(const char *a, const char *ip, bool *priv) {
  static const struct { const char *prefix, *name; bool priv; } known[] = {
      {"1.1.1.", "Cloudflare", true},   {"1.0.0.", "Cloudflare", true},
      {"2606:4700:", "Cloudflare", true}, {"8.8.8.", "Google", false},
      {"8.8.4.", "Google", false},      {"2001:4860:", "Google", false},
      {"9.9.9.", "Quad9", true},        {"149.112.112.", "Quad9", true},
      {"2620:fe:", "Quad9", true},      {"2620:f3:", "Quad9", true},
      {"208.67.", "OpenDNS", false},    {"2620:119:", "OpenDNS", false},
      {"94.140.", "AdGuard", true},     {"2a10:50c0:", "AdGuard", true}};
  *priv = false;
  for (size_t i = 0; i < LENGTH(known); i++)
    if (!strncmp(a, known[i].prefix, strlen(known[i].prefix))) {
      *priv = known[i].priv;
      return known[i].name;
    }
  // Same /24 (IPv4) or /64 (IPv6) as the public address
  char sep = strchr(ip, ':') ? ':' : '.';
  int left = sep == ':' ? 4 : 3;
  size_t n = 0;
  while (ip[n] && !(ip[n] == sep && !--left))
    n++;
  return n && !strncmp(a, ip, n) ? "ISP / Router" : "Unknown";
}

// A clickable area, cut off at the pinned tabs
static void panel_vpn_hit(int x, int y, int w, int h, int id) {
  int top = y < PANEL_VPN_TOP ? PANEL_VPN_TOP : y;
  if (y + h > top)
    panel_hit_add(x, top, w, y + h - top, id);
}

static void panel_vpn_card(cairo_t *cr, int y, const char *icon, const char *title,
                           const char *sub, uint32_t icon_color, uint32_t sub_color, bool hov) {
  panel_entry_box(cr, y, PANEL_ROW, hov, false, 0x2a273f, 0x56526e);
  panel_entry_text(cr, "panel-entry-icon", icon, 34, y + 26, 20, icon_color, false, 0);
  panel_entry_text(cr, "panel-entry-title", title, 58, y + 18, 13, 0xe0def4, false, 224);
  panel_entry_text(cr, "panel-entry-sub", sub, 58, y + 36, 11, sub_color, false, 224);
}

// Privacy dashboard, then the VPNs; returns the height.
static int panel_vpn_body(cairo_t *cr, int top) {
  int y = top;
  panel_subheader(cr, "PRIVACY DASHBOARD", y + 14);
  y += 28;

  bool secure = strcasestr(panel.isp, "vpn") || strcasestr(panel.isp, "hosting");
  char title[96], sub[128];
  snprintf(title, sizeof(title), "IP: %s", panel.ip[0] ? panel.ip : "Detecting...");
  snprintf(sub, sizeof(sub), "%s%s", panel.isp[0] ? panel.isp : "Direct Connection",
           secure ? " (Secure)" : "");
  bool has_ip = panel.ip[0] && strcmp(panel.ip, "Unavailable") && strcmp(panel.ip, "Unknown");
  panel_vpn_card(cr, y, ICON_WEB, title, sub, 0xc4a7e7, secure ? 0xc4a7e7 : 0x908caa,
                 panel.hover == HIT_ROW + 199 || panel.hover == HIT_IP);
  panel_vpn_hit(10, y, PANEL_W - 20, PANEL_ROW, HIT_ROW + 199); // under copy
  if (has_ip) {
    bool done = panel.copied == HIT_IP && now_ms() - panel.copied_ms < 1200;
    int bx = PANEL_W - 50, by = y + (PANEL_ROW - 28) / 2;
    bool hov = panel.hover == HIT_IP;
    panel_icon_button(cr, bx, by, "panel-copy", done ? "\U000F012C" : "\U000F018F", hov,
                      hov ? 0x56526e : 0x393552, done ? 0xc4a7e7 : 0xe0def4);
    panel_vpn_hit(bx, by, 32, 28, HIT_IP);
  }
  y += PANEL_ROW + 6;

  // Providers without repeats, in order
  const char *seen[8];
  int nseen = 0;
  bool any_private = false, priv;
  for (const char *d = panel.dns; *d; d += strcspn(d, "\n"), d += *d == '\n') {
    char a[64];
    snprintf(a, sizeof(a), "%.*s", (int)strcspn(d, "\n"), d);
    const char *p = panel_dns_provider(a, panel.ip, &priv);
    any_private |= priv;
    int i = 0;
    while (i < nseen && strcmp(seen[i], p))
      i++;
    if (i == nseen && nseen < (int)LENGTH(seen))
      seen[nseen++] = p;
  }
  char names[96] = "";
  for (int i = 0; i < nseen; i++) {
    size_t n = strlen(names);
    snprintf(names + n, sizeof(names) - n, "%s%s", i ? " + " : "", seen[i]);
  }
  if (!panel.ip[0])
    snprintf(sub, sizeof(sub), "Detecting…");
  else if (!nseen)
    snprintf(sub, sizeof(sub), "System default");
  else
    snprintf(sub, sizeof(sub), "%s%s", names, any_private ? " · Private" : "");
  panel_subheader(cr, "DNS", y + 12);
  y += 26;
  // One box: what is in use, then the servers
  int rows = 0;
  for (const char *d = panel.dns; *d; d += strcspn(d, "\n"), d += *d == '\n')
    rows++;
  int dh = (rows + 1) * PANEL_DNS_ROW;
  int split = PANEL_W - 140, lw = split - 10, rw = PANEL_W - 10 - split;
  Style table = panel_css("panel-dns");
  table.background_set = table.bg_gradient = table.color_set = false;
  cairo_save(cr); // keeps the fills inside the table's rounded corners
  cairo_rounded_rect(cr, 10, y, PANEL_W - 20, dh,
                     !table.radius_set ? 0 : table.radius < 0 ? dh / 2.0 : table.radius);
  cairo_clip(cr);
  panel_box(cr, 10, y, PANEL_W - 20, dh, 0x2a273f);
  for (int i = 0; i <= rows; i++)
    panel_dns_fill(cr, "panel-dns-row", y + i * PANEL_DNS_ROW, PANEL_DNS_ROW);
  // Row dividers follow the table's top border
  double w = table.border_w_set & 1 ? table.border_w[0] : 1;
  uint32_t c = table.border_c_set & 1 ? table.border_c[0]
               : table.border_color_set ? table.border_color : 0x56526eff;
  for (int i = 1; i <= rows; i++) {
    cairo_rectangle(cr, 10, y + i * PANEL_DNS_ROW, PANEL_W - 20, w);
    panel_rgba(cr, c, 1);
    cairo_fill(cr);
  }
  cairo_restore(cr);
  panel_css_box(cr, &table, 10, y, PANEL_W - 20, dh, -1, 0x56526e);
  int ly = y + PANEL_DNS_ROW / 2;
  panel_dns_text(cr, "panel-dns-row-name", "In use", 22, ly, 11, 0xe0def4, 0, true, lw - 18);
  panel_dns_text(cr, "panel-dns-row-value", sub, PANEL_W - 22, ly, 10,
                 any_private ? 0xc4a7e7 : 0x908caa, 1, true, rw - 16);
  ly += PANEL_DNS_ROW;
  for (const char *d = panel.dns; *d; d += strcspn(d, "\n"), d += *d == '\n') {
    char a[64];
    snprintf(a, sizeof(a), "%.*s", (int)strcspn(d, "\n"), d);
    const char *p = panel_dns_provider(a, panel.ip, &priv);
    panel_dns_text(cr, "panel-dns-row-name", a, 22, ly, 11, 0xe0def4, 0, false, lw - 18);
    panel_dns_text(cr, "panel-dns-row-value", p, PANEL_W - 22, ly, 10, priv ? 0xc4a7e7 : 0x908caa,
                   1, false, rw - 16);
    ly += PANEL_DNS_ROW;
  }
  y += dh + 6;

  if (panel.vpn_error[0]) {
    panel_text(cr, panel.vpn_error, 20, y + 10, 11, 0xeb6f92, 0, false, false, PANEL_W - 40);
    y += 20;
  }
  if (!panel.nvpn) {
    panel_status(cr, "No VPN profiles configured", PANEL_W / 2, y + 30, 2, 0x6e6a86, 0);
    return y + 50 - top;
  }
  panel_subheader(cr, "VPN CONNECTIONS", y + 18);
  y += 32;
  for (int i = 0; i < panel.nvpn; i++) {
    const PanelVpn *v = &panel.vpn[i];
    bool on = v->state[0];
    bool up = panel.vfd >= 0 && !strcmp(v->uuid, panel.vpn_job) ? panel.vpn_up : on;
    bool app = !strncmp(v->uuid, "ext-", 4);
    snprintf(title, sizeof(title), "%.88s%s", v->name, app ? " (App)" : "");
    panel_vpn_card(cr, y, strcmp(v->uuid, "ext-tailscale") ? ICON_VPN : ICON_LOCK, title,
                   v->read_only ? "Active · managed by another app" : on ? "Connected" : v->type,
                   on ? 0xc4a7e7 : 0x9893a5, 0x908caa,
                   panel.hover == HIT_ROW + i || panel.hover == HIT_VPN + i);
    panel_vpn_hit(10, y, PANEL_W - 20, PANEL_ROW, HIT_ROW + i); // under the toggle
    bool busy = panel.vfd >= 0 && !strcmp(v->uuid, panel.vpn_job);
    panel_switch(cr, PANEL_W - 58, y + 16, up,
                 !v->read_only && !busy && panel.hover == HIT_VPN + i, v->read_only, busy,
                 !v->read_only && up ? 0xc4a7e7 : 0x44415a, v->read_only ? 0x6e6a86 : 0xe0def4);
    if (!v->read_only)
      panel_vpn_hit(PANEL_W - 64, y + 10, 50, 32, HIT_VPN + i);
    y += PANEL_ROW + 10;
  }
  return y - top + 10;
}

// Scrolling part; returns its height.
static int panel_body(cairo_t *cr, int top) {
  int y = top;
  if (panel.tab == 1)
    return panel_bt_body(cr, top);
  if (!panel.loaded) {
    panel_status(cr, "Loading…", PANEL_W / 2, y + 30, 2, 0x908caa, 0);
    return 60;
  }
  if (panel.tab == 2)
    return panel_vpn_body(cr, top);
  panel_subheader(cr, "ACTIVE CONNECTION", y + 14);
  y += 28;
  for (int i = 0; i < panel.nlink; i++) {
    const PanelLink *l = &panel.link[i];
    bool wifi = !strcmp(l->type, "wifi");
    const char *title = wifi ? "Wi-Fi" : "Ethernet";
    for (int j = 0; wifi && j < panel.nap; j++)
      if (panel.ap[j].in_use)
        title = panel.ap[j].ssid;
    char sub[128], speed[24];
    panel_speed(l, speed, sizeof(speed));
    // NetworkManager: 1 none, 2 portal, 3 limited, 4 full.
    // Device states 40..90 are still activating.
    int state = atoi(l->state);
    if (wifi && state == 100 && (l->net[0] == '4' || l->net[0] == '2'))
      panel.join_ms = 0;
    bool connecting = (state >= 40 && state < 100) ||
                      (wifi && (panel.job == JOB_CONNECT || (panel.join_ms && l->net[0] != '2')));
    if (connecting)
      snprintf(sub, sizeof(sub), "Connecting…");
    else if (l->net[0] == '1' || l->net[0] == '2' || l->net[0] == '3')
      snprintf(sub, sizeof(sub), "%s", l->net[0] == '2' ? "Sign-in required" : "No internet");
    else if (wifi)
      snprintf(sub, sizeof(sub), "Wi-Fi · %s", l->ip4);
    else
      snprintf(sub, sizeof(sub), "%s%s%s", l->ip4, speed[0] ? " - " : "", speed);
    const char *icon = wifi ? ICON_WIFI : ICON_ETHERNET;
    for (int j = 0; wifi && j < panel.nap; j++)
      if (panel.ap[j].in_use)
        icon = panel_signal_icon(panel.ap[j].signal);
    y += panel_active_card(cr, y, HIT_ACTIVE + i, icon, title, sub) + 10;
  }
  if (panel.job == JOB_DROP && panel.job_dev[0]) {
    panel_status(cr, "Disconnecting…", 22, y + 12, 0, 0x908caa, 0);
    y += 28;
  } else if (!panel.nlink) {
    bool joining = panel.job == JOB_CONNECT || panel.join_ms;
    panel_status(cr, joining ? "Connecting…" : "Not connected", 22, y + 12, 0, 0x6e6a86, 0);
    y += 28;
  }
  if (panel.error[0] && panel.expanded < HIT_AP) { // a failed disconnect / forget
    panel_text(cr, panel.error, 20, y + 8, 11, 0xeb6f92, 0, false, false, PANEL_W - 40);
    y += 20;
  }
  bool wifi_up = panel_wifi_up();
  int nsaved = 0;
  for (int i = 0; i < panel.nap; i++) {
    const PanelAp *a = &panel.ap[i];
    if (!a->uuid[0] || (a->in_use && wifi_up) || !panel_shows(a))
      continue;
    if (!nsaved++) {
      panel_subheader(cr, "SAVED NETWORKS", y + 20);
      y += 36;
    }
    y += panel_card(cr, y, HIT_AP + i, panel_signal_icon(a->signal), a->ssid,
                    a->away ? "Out of range" : "Saved", "", false) + 10;
  }
  panel_subheader(cr, "AVAILABLE NETWORKS", y + 20);
  y += 36;
  int shown = 0;
  for (int i = 0; panel.radio && i < panel.nap; i++) {
    const PanelAp *a = &panel.ap[i];
    if (a->uuid[0] || a->away || (a->in_use && wifi_up) || !panel_shows(a))
      continue;
    y += panel_card(cr, y, HIT_AP + i, panel_signal_icon(a->signal), a->ssid,
                    a->security[0] ? a->security : "Open",
                    a->security[0] ? ICON_LOCK : "", true) + 10;
    shown++;
  }
  if (!shown) {
    panel_status(cr, !panel.radio ? "Wi-Fi is off" : panel.sfd >= 0 && !panel.search[0] ? "Scanning…" : "No networks found", 22, y + 12, 0, 0x6e6a86, 0);
    y += 28;
  }
  return y - top + 10;
}

static void panel_paint(cairo_t *cr, int h) {
  panel.nhit = 0;
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); // rounded / see-through panel
  cairo_paint(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  Style box = panel_css("panel"), fill = box, edge = box;
  fill.border_w_set = fill.border_c_set = 0;
  fill.border_color_set = false;
  edge.background_set = edge.bg_gradient = false;
  panel_css_box(cr, &fill, 0, 0, panel.w, h, 0x232136, -1);
  double rad = box.radius_set ? (box.radius < 0 ? h / 2.0 : box.radius) : 0;
  cairo_rounded_rect(cr, 0, 0, panel.w, h, rad);
  cairo_clip(cr);
  cairo_save(cr);
  cairo_translate(cr, panel.pad_l - 10, panel.pad_t - 10);
  int view = panel.view_h;
  cairo_rectangle(cr, 0, 0, PANEL_W, view);
  cairo_clip(cr);

  // #panel-tab margin / padding; base rule only, so states never move the layout
  Style ts = panel_css("panel-tab");
  int mt = ts.margin_top_set ? ts.margin_top : 0, mb = ts.margin_bottom_set ? ts.margin_bottom : 0;
  int ml = ts.margin_left_set ? ts.margin_left : 0, mr = ts.margin_right_set ? ts.margin_right : 0;
  int pt = ts.padding_top_set ? ts.padding_top : 0, pb = ts.padding_bottom_set ? ts.padding_bottom : 0;
  int pl = ts.padding_left_set ? ts.padding_left : 0, pr = ts.padding_right_set ? ts.padding_right : 0;
  int ex = panel.tab_extra = mt + mb + pt + pb;
  view -= ex; // room left below the tabs, in shifted coordinates

  int top = panel.tab == 2 ? PANEL_VPN_TOP : PANEL_TOP;
  cairo_save(cr);
  cairo_translate(cr, 0, ex);
  panel.hit_dy = ex;
  cairo_rectangle(cr, 0, top, PANEL_W, view - top);
  cairo_clip(cr);
  int content = panel_body(cr, top - panel.scroll);
  cairo_restore(cr);
  if (panel.pad_b_set)
    content -= 10; // the padding takes the place of the trailing space
  panel.max_scroll = content - (view - top) > 0 ? content - (view - top) : 0;

  panel.hit_dy = 0;
  static const char *tabs[] = {"WiFi", "Bluetooth", "VPN"};
  int tw = (PANEL_W - 20) / 3;
  for (int i = 0; i < 3; i++) {
    int x = 10 + i * tw;
    int w = i == 2 ? PANEL_W - 20 - 2 * tw : tw; // take up the rounding
    bool active = panel.tab == i, hov = panel.hover == HIT_TAB + i;
    Style st = panel_css("panel-tab");
    if (hov)
      panel_css_state(&st, "panel-tab", "hover");
    if (active)
      panel_css_state(&st, "panel-tab", "active");
    int bx = x + ml, by = 10 + mt, bw = w - ml - mr, bh = 32 + pt + pb;
    panel_css_box(cr, &st, bx, by, bw, bh, active ? 0x8b5cf6 : hov ? 0x393552 : -1, -1);
    panel_css_text(cr, &st, tabs[i], bx + pl + (bw - pl - pr) / 2.0, by + pt + 16, 12, active ? 0xffffff : 0x908caa, 1, 2, true, 0);
    panel_hit_add(bx, by, bw, bh, HIT_TAB + i);
  }
  cairo_translate(cr, 0, ex); // until the restore below
  panel.hit_dy = ex;
  if (panel.tab < 2) {
    Style st = panel_css("panel-search");
    Style text = st; // :hover / :focus change the box only
    bool hov = panel.hover == HIT_SEARCH && !panel.search_focus; // focus wins
    if (hov)
      panel_css_state(&st, "panel-search", "hover");
    if (panel.search_focus)
      panel_css_state(&st, "panel-search", "focus");
    panel_css_box(cr, &st, 10, 52, PANEL_W - 20, 40,
                  hov ? 0x393552 : 0x2a273f,
                  panel.search_focus ? 0x8b5cf6 : -1);
    panel_text(cr, ICON_SEARCH, 34, 72, 16, 0x908caa, 2, false, true, 0);
    panel_css_text(cr, &text, panel.search[0] ? panel.search : panel.tab ? "Search devices..." : "Search networks...",
                   58, 72, 12, panel.search[0] ? 0xe0def4 : 0x6e6a86,
                   panel.search[0] ? 1 : 0.5, 0, false, PANEL_W - 80);
    if (panel.search_focus)
      panel_caret(cr, panel.search, 58, 72, 12, PANEL_W - 80, &text);
    panel_hit_add(10, 52, PANEL_W - 20, 40, HIT_SEARCH);

    Style head = panel_css("panel-header");
    panel_css_text(cr, &head, panel.tab ? "Bluetooth" : "Wi-Fi", 17, 120, 14, 0xe0def4, 1, 0, true, 0);
  }
  if (panel.tab < 2) {
    bool on = !panel.tab ? panel.radio : bt.want >= 0 ? bt.want : bt.power == 1;
    bool off = panel_scan_blocked(), hov = !off && panel.hover == HIT_REFRESH;
    Style st = panel_css("panel-refresh");
    if (hov)
      panel_css_state(&st, "panel-refresh", "hover");
    if (off)
      panel_css_state(&st, "panel-refresh", "disabled");
    panel_css_box(cr, &st, PANEL_W - 95, 104, 32, 32, hov ? 0x393552 : -1, -1);
    panel_refresh_icon(cr, PANEL_W - 79, 120, &st);
    if (!panel_scan_blocked())
      panel_hit_add(PANEL_W - 95, 104, 32, 32, HIT_REFRESH);
    if (panel.tab ? bt.loaded : wifi_known) {
      // .disabled: no adapter, or a device action is running (not the power switch)
      bool dis = panel.tab == 1 && (bt.power < 0 || (bt.job_fd >= 0 && strcmp(bt.job, "power")));
      bool busy = panel.tab ? bt.want >= 0 : wifi_want_ms != 0;
      bool thov = !dis && !busy && panel.hover == HIT_TOGGLE;
      panel_switch(cr, PANEL_W - 53, 110, on, thov, dis, busy,
                   on ? (thov ? 0xa48dc6 : 0xc4a7e7) : (thov ? 0x393552 : 0x44415a), 0xe0def4);
      panel_hit_add(PANEL_W - 59, 104, 50, 32, HIT_TOGGLE);
    }
  }
  panel.hit_dy = 0;
  cairo_restore(cr);
  cairo_restore(cr);
  panel_css_box(cr, &edge, 0, 0, panel.w, h, -1, 0x44415a);
}

static void panel_draw(void) {
  if (!panel.open || !panel.configured)
    return;
  int h = panel.height; // fixed while open, so the surface is never resized
  int s = panel.scale;
  uint32_t bw = panel.w * s, bh = (uint32_t)h * s;
  ShmSlot *slot = shm_acquire(bw, bh, bw * 4);
  if (!slot)
    return;
  cairo_surface_t *cs = cairo_image_surface_create_for_data(
      slot->data, CAIRO_FORMAT_ARGB32, (int)bw, (int)bh, (int)bw * 4);
  cairo_t *cr = cairo_create(cs);
  cairo_scale(cr, s, s);
  panel_paint(cr, h);
  if (panel.scroll > panel.max_scroll) {
    panel.scroll = panel.max_scroll;
    panel_paint(cr, h);
  }
  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  wl_surface_attach(panel.surf, slot->buf, 0, 0);
  wl_surface_damage_buffer(panel.surf, 0, 0, (int)bw, (int)bh);
  wl_surface_commit(panel.surf);
}

// ----- window -----
static void panel_close(void) {
  if (!panel.open)
    return;
  panel_bt_close();
  if (panel.keyboard)
    wl_keyboard_destroy(panel.keyboard);
  xkb_state_unref(panel.state);
  xkb_keymap_unref(panel.keymap);
  xkb_context_unref(panel.xkb);
  zwlr_layer_surface_v1_destroy(panel.layer);
  wl_surface_destroy(panel.surf);
  zwlr_layer_surface_v1_destroy(panel.grab_layer);
  wl_surface_destroy(panel.grab);
  if (panel.grab_buf)
    wl_buffer_destroy(panel.grab_buf);
  if (panel.fd >= 0)
    close(panel.fd);
  if (panel.cfd >= 0)
    close(panel.cfd);
  if (panel.vfd >= 0)
    close(panel.vfd);
  panel_secret_reset();
  panel_monitor_stop();
  panel_qr_reset();
  free(panel.out);
  int sfd = panel.sfd; // a running scan is picked up again on the next open
  // the IP lookup outlives the panel
  int ifd = panel.ifd;
  size_t ilen = panel.ilen;
  uint64_t info_ms = panel.info_ms, net_ms = panel.net_ms;
  uint32_t net_sig = panel.net_sig;
  char iout[sizeof(panel.iout)], ip[sizeof(panel.ip)], isp[sizeof(panel.isp)], dns[sizeof(panel.dns)];
  memcpy(iout, panel.iout, sizeof(iout));
  memcpy(ip, panel.ip, sizeof(ip));
  memcpy(isp, panel.isp, sizeof(isp));
  memcpy(dns, panel.dns, sizeof(dns));
  memset(&panel, 0, sizeof(panel));
  memcpy(panel.iout, iout, sizeof(iout));
  memcpy(panel.ip, ip, sizeof(ip));
  memcpy(panel.isp, isp, sizeof(isp));
  memcpy(panel.dns, dns, sizeof(dns));
  panel.ilen = ilen;
  panel.info_ms = info_ms;
  panel.net_ms = net_ms;
  panel.net_sig = net_sig;
  panel.fd = panel.cfd = panel.mfd = panel.qfd = panel.pwfd = panel.vfd = -1;
  panel.ifd = ifd;
  panel.sfd = sfd;
}

static void panel_configure(void *data, struct zwlr_layer_surface_v1 *s,
                            uint32_t serial, uint32_t w, uint32_t h) {
  zwlr_layer_surface_v1_ack_configure(s, serial);
  panel.configured = true;
  panel_draw();
}
static void panel_grab_configure(void *data, struct zwlr_layer_surface_v1 *s,
                                 uint32_t serial, uint32_t w, uint32_t h) {
  zwlr_layer_surface_v1_ack_configure(s, serial);
  uint32_t stride, size;
  if (panel.grab_buf)
    wl_buffer_destroy(panel.grab_buf);
  panel.grab_buf = create_transparent_buffer(w * panel.scale, h * panel.scale, &stride, &size);
  if (panel.grab_buf) {
    wl_surface_attach(panel.grab, panel.grab_buf, 0, 0);
    wl_surface_commit(panel.grab);
  }
}
static void panel_closed(void *data, struct zwlr_layer_surface_v1 *s) {
  panel_close();
}
static const struct zwlr_layer_surface_v1_listener panel_listener = {
    .configure = panel_configure, .closed = panel_closed};
static const struct zwlr_layer_surface_v1_listener panel_grab_listener = {
    .configure = panel_grab_configure, .closed = panel_closed};

// ----- keyboard (search box) -----
static void panel_kb_keymap(void *d, struct wl_keyboard *kb, uint32_t format,
                            int32_t fd, uint32_t size) {
  char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED)
    return;
  xkb_state_unref(panel.state);
  xkb_keymap_unref(panel.keymap);
  panel.keymap = xkb_keymap_new_from_string(panel.xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1,
                                            XKB_KEYMAP_COMPILE_NO_FLAGS);
  panel.state = panel.keymap ? xkb_state_new(panel.keymap) : NULL;
  munmap(map, size);
}
static void panel_kb_key(void *d, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t time, uint32_t key, uint32_t state) {
  if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !panel.state)
    return;
  xkb_keysym_t sym = xkb_state_key_get_one_sym(panel.state, key + 8);
  const PanelAp *p = panel_prompt();
  bool to_pw = p && p->security[0] && !panel.search_focus;
  char *buf = to_pw ? panel.pw : panel.search;
  size_t cap = to_pw ? sizeof(panel.pw) : sizeof(panel.search), len = strlen(buf);
  char u[8] = "";
  if (sym == XKB_KEY_Escape) {
    if (!p) {
      panel_close();
      return;
    }
    panel_cancel();
  } else if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && p) {
    panel_connect(NULL);
  } else if (panel.tab == 2 || (to_pw && panel_joining(p))) {
    return;
  } else if (sym == XKB_KEY_BackSpace) {
    while (len > 0 && (buf[--len] & 0xc0) == 0x80) {
    }
    buf[len] = '\0';
  } else if (xkb_state_key_get_utf8(panel.state, key + 8, u, sizeof(u)) > 0 &&
             (unsigned char)u[0] >= 32 && u[0] != 127 && len + strlen(u) < cap) {
    strcat(buf, u);
  } else {
    return;
  }
  if (!to_pw && sym != XKB_KEY_Escape && sym != XKB_KEY_Return && sym != XKB_KEY_KP_Enter) {
    panel.search_focus = true;
    panel.scroll = 0;
  }
  panel_draw();
}
static void panel_kb_mods(void *d, struct wl_keyboard *kb, uint32_t serial,
                          uint32_t dep, uint32_t lat, uint32_t lock, uint32_t group) {
  if (panel.state)
    xkb_state_update_mask(panel.state, dep, lat, lock, 0, 0, group);
}
static void panel_kb_enter(void *d, struct wl_keyboard *kb, uint32_t serial,
                           struct wl_surface *s, struct wl_array *keys) {}
static void panel_kb_leave(void *d, struct wl_keyboard *kb, uint32_t serial,
                           struct wl_surface *s) {
  panel.search_focus = false;
  panel_draw();
}
static void panel_kb_repeat(void *d, struct wl_keyboard *kb, int32_t rate, int32_t delay) {}
static const struct wl_keyboard_listener panel_kb_listener = {
    .keymap = panel_kb_keymap, .enter = panel_kb_enter, .leave = panel_kb_leave,
    .key = panel_kb_key, .modifiers = panel_kb_mods, .repeat_info = panel_kb_repeat};

static void panel_toggle(Bar *bar, const char *name) {
  if (panel.open || panel_just_closed) {
    panel_close();
    return;
  }
  if (strcmp(name, "wifi") != 0) {
    fprintf(stderr, "mangobar: unknown panel '%s'\n", name);
    return;
  }
  menu_close();
  tooltip_hide();
  panel.open = true;
  panel.fd = panel.cfd = panel.mfd = panel.qfd = panel.pwfd = panel.vfd = -1;
  panel.radio = !wifi_known || wifi_on;
  panel.autoscan = true;
  if (panel.sfd >= 0)
    panel_spin(0); // still scanning from last time
  if (bt.scan_fd >= 0)
    panel_spin(1);
  panel.output = bar->wl_output;
  panel.scale = bar->scale > 0 ? bar->scale : 1;

  // Same vertical position as the tooltip, centered on the click
  Style st = tooltip_style();
  int mt = st.margin_top_set ? st.margin_top : TOOLTIP_GAP;
  int bar_h = bar->logical_h ? (int)bar->logical_h : (int)(bar->height / panel.scale);
  Style box = panel_css("panel");
  panel.pad_l = box.padding_left_set ? box.padding_left : 10;
  int pad_r = box.padding_right_set ? box.padding_right : 10;
  panel.pad_t = box.padding_top_set ? box.padding_top : 10;
  panel.pad_b_set = box.padding_bottom_set;
  panel.pad_b = panel.pad_b_set ? box.padding_bottom : 10;
  panel.w = PANEL_W - 20 + panel.pad_l + pad_r;
  if (box.margin_top_set)
    mt = box.margin_top;
  int gap_l = box.margin_left_set ? box.margin_left : 4;
  int gap_r = box.margin_right_set ? box.margin_right : 4;
  int top = bar_h + mt;
  int ml = (int)pointer_x - panel.w / 2;
  if (bar->out_w > 0 && ml + panel.w > bar->out_w - gap_r)
    ml = bar->out_w - panel.w - gap_r;
  if (ml < gap_l)
    ml = gap_l;
  int gap_b = box.margin_bottom_set ? box.margin_bottom : 8;
  panel.max_h = PANEL_MAX_H;
  if (bar->out_h > 0 && bar->out_h - top - gap_b < panel.max_h)
    panel.max_h = bar->out_h - top - gap_b;
  if (panel.max_h < PANEL_TOP + 60)
    panel.max_h = PANEL_TOP + 60;
  panel.height = panel.max_h;
  panel.view_h = panel.height - (panel.pad_t - 10) - (panel.pad_b - 10) -
                 (panel.pad_b_set ? 10 : 0);

  // Outside-click layer first so the panel stacks above it
  panel.grab = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(panel.grab, panel.scale);
  panel.grab_layer = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, panel.grab, bar->wl_output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "mangobar-panel-grab");
  zwlr_layer_surface_v1_add_listener(panel.grab_layer, &panel_grab_listener, NULL);
  zwlr_layer_surface_v1_set_anchor(panel.grab_layer, 15); // all edges
  wl_surface_commit(panel.grab);

  panel.surf = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(panel.surf, panel.scale);
  panel.layer = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, panel.surf, bar->wl_output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "mangobar-panel");
  zwlr_layer_surface_v1_add_listener(panel.layer, &panel_listener, NULL);
  zwlr_layer_surface_v1_set_anchor(panel.layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                                    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
  zwlr_layer_surface_v1_set_margin(panel.layer, top, 0, 0, ml);
  zwlr_layer_surface_v1_set_size(panel.layer, panel.w, (uint32_t)panel.height);
  zwlr_layer_surface_v1_set_exclusive_zone(panel.layer, -1);
  // on_demand needs layer-shell v4; older compositors only get exclusive
  zwlr_layer_surface_v1_set_keyboard_interactivity(
      panel.layer, zwlr_layer_shell_v1_get_version(layer_shell) >= 4 ? 2 : 1);
  wl_surface_commit(panel.surf);

  panel.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (seat && g_seat_keyboard && panel.xkb) {
    panel.keyboard = wl_seat_get_keyboard(seat);
    wl_keyboard_add_listener(panel.keyboard, &panel_kb_listener, NULL);
  }
  panel.mfd = panel_pipe("exec nmcli monitor 2>/dev/null", NULL, &panel.mpid);
  panel_fetch(); // NetworkManager's cached list first
}

static void panel_output_removed(struct wl_output *output) {
  if (panel.open && panel.output == output)
    panel_close();
}

// ----- pointer -----
static void panel_motion(double x, double y) {
  panel.px = x;
  panel.py = y;
  int h = panel.focus == 1 ? panel_hit_at(x, y) : HIT_NONE;
  if (h != panel.hover) {
    panel.hover = h;
    panel_draw();
  }
}

static void panel_scroll_by(double d) {
  int s = panel.scroll + (int)d;
  s = s < 0 ? 0 : s > panel.max_scroll ? panel.max_scroll : s;
  if (s != panel.scroll) {
    panel.scroll = s;
    panel_draw();
    panel_motion(panel.px, panel.py);
  }
}

static void panel_expand(int id) {
  panel.search_focus = false;
  panel.expanded = id;
  if (id >= HIT_AP)
    snprintf(panel.expanded_key, sizeof(panel.expanded_key), "%s|%s",
             panel.ap[id - HIT_AP].ssid, panel.ap[id - HIT_AP].security);
  panel_draw(); // then bring the whole card into view
  int over = panel.card_bottom + 8 + panel.tab_extra - panel.view_h;
  int room = panel.card_top - PANEL_TOP;
  if (over > 0 && room > 0)
    panel.scroll += over < room ? over : room;
}

static void panel_click(uint32_t button) {
  if (panel.focus == 2) {
    panel_close();
    return;
  }
  if (button != BTN_LEFT)
    return;
  int id = panel_hit_at(panel.px, panel.py);
  panel.search_focus = false;
  if (id >= HIT_ROW + 200)
    id = panel.expanded; // detail rows collapse the card, as before
  if (id >= HIT_ROW) {
    panel_draw();
  } else if (id >= HIT_TAB && id < HIT_TAB + 3) {
    if (panel.tab != id - HIT_TAB) {
      panel_cancel();
      panel.search[0] = '\0';
    }
    panel.tab = id - HIT_TAB;
    panel.scroll = 0;
    if (panel.tab == 1)
      panel_bt_fetch();
  } else if (id == HIT_REFRESH && panel.tab == 1) {
    panel_bt_scan();
  } else if (id == HIT_TOGGLE && panel.tab == 1) {
    panel_bt_click(HIT_BT_POWER);
  } else if (id == HIT_REFRESH) {
    panel.saved_ms = 0;
    panel_scan();
  } else if (id == HIT_TOGGLE) {
    if (wifi_want_ms)
      return; // still switching
    panel.radio = !panel.radio;
    wifi_on = wifi_want = panel.radio;
    wifi_known = true;
    wifi_want_ms = now_ms();
    run_command(panel.radio ? "nmcli radio wifi on" : "nmcli radio wifi off");
    if (!panel.radio)
      panel_scan_stop();
    if (panel.radio)
      panel_scan();
  } else if (id == HIT_SEARCH) {
    panel.search_focus = true;
  } else if (id == HIT_PW) {
    panel.search_focus = false;
  } else if (id == HIT_SECRET) {
    if (panel.secret[0]) {
      if (clip_copy(panel.secret)) {
        panel.copied = id;
        panel.copied_ms = now_ms();
      }
    }
  } else if (id == HIT_EYE) {
    panel.pw_show = !panel.pw_show;
  } else if (id == HIT_CANCEL) {
    panel_cancel();
  } else if (id == HIT_CONNECT) {
    panel_connect(NULL);
  } else if (id == HIT_DROP) {
    panel_drop_saved();
  } else if (id >= HIT_INFO && id < HIT_INFO + 9) {
    const char *k[9];
    char v[9][96];
    int i = id - HIT_INFO;
    if (i < panel_details(panel.expanded, k, v) && strcmp(v[i], "N/A")) {
      // the value is passed as an argument, never parsed by the shell
      if (clip_copy(v[i])) {
        panel.copied = id;
        panel.copied_ms = now_ms();
      }
    }
  } else if (id >= HIT_QR && id < HIT_QR + PANEL_LINK_MAX) {
    panel_qr_toggle(id - HIT_QR);
  } else if (id >= HIT_DISCONNECT && id < HIT_FORGET + PANEL_LINK_MAX) {
    bool forget = id >= HIT_FORGET;
    int l = id - (forget ? HIT_FORGET : HIT_DISCONNECT);
    panel_link_action(l, forget);
  } else if (id == HIT_IP) {
    if (clip_copy(panel.ip)) {
      panel.copied = id;
      panel.copied_ms = now_ms();
    }
  } else if (id >= HIT_BT_POWER) {
    panel_bt_click(id);
  } else if (id >= HIT_VPN) {
    panel_vpn_toggle(id - HIT_VPN);
  } else if (id >= HIT_JOIN) {
    // The Connect button of a saved network
    int i = id - HIT_JOIN;
    if (panel.cfd < 0 || panel.job == JOB_CONNECT) {
      panel_cancel();
      panel_connect(&panel.ap[i]);
    }
  } else if (id >= HIT_ACTIVE) {
    bool close = panel.expanded == id;
    panel_cancel();
    if (!close)
      panel_expand(id);
  }
  panel_draw();
}
