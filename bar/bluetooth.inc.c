// Bluetooth tab: power, scan, pair and connect, through BlueZ (sd-bus).
// Included by panel.inc.c. Devices that need a PIN typed here cannot pair.
#include <linux/rfkill.h>

#define PANEL_BT_MAX 48

static struct {
  int fd, job_fd, scan_fd; // list / action / discovery, -1 = idle
  int want; // power being switched to (busy until confirmed), -1 = none
  uint64_t want_ms;
  int power;      // -1 = no adapter, 0 = off, 1 = on
  bool loaded;
  uint64_t fetched_ms;
  char out[8192], job_out[256], job[24], error[64]; // job: MAC or "power"
  size_t len, job_len;
  struct { char mac[24], name[96], type[32]; bool on, paired, trusted; int battery; } dev[PANEL_BT_MAX];
  int ndev;
  int ans[2];     // pairing replies, bar -> job
  int ask;        // 0 none, 1 confirm the code, 2 type it on the device
  char code[24];
  size_t seen;    // job output already handled
  pid_t scan_pid;
  bool pairing; // the running job is pairing
  char open_mac[24]; // connected device showing its info, "" = none
} bt = {.want = -1, .fd = -1, .job_fd = -1, .scan_fd = -1, .ans = {-1, -1}};

// Drawing helpers, defined later in panel.inc.c
static void panel_box(cairo_t *cr, double x, double y, double w, double h, uint32_t color);
static void panel_subheader(cairo_t *cr, const char *s, double y);
static void panel_text(cairo_t *cr, const char *s, double x, double y, int size,
                       uint32_t color, int align, bool bold, bool icon, int max_w);
static void panel_entry_box(cairo_t *cr, int y, int h, bool hov, bool open,
                            uint32_t bg, uint32_t border);
static void panel_entry_text(cairo_t *cr, const char *part, const char *s, double x, double y,
                             int size, uint32_t color, bool bold, int max_w);
static void panel_info_box(cairo_t *cr, int y, int h, bool edge);
static void panel_info_text(cairo_t *cr, const char *s, double x, double y, int size,
                            uint32_t color, int align, bool bold, int max_w, bool hov);
static void panel_row_hl(cairo_t *cr, int x, int y, int w);
static void panel_hit_add(int x, int y, int w, int h, int id);
static void panel_vpn_card(cairo_t *cr, int y, const char *icon, const char *title,
                           const char *sub, uint32_t icon_color, uint32_t sub_color, bool hov);

static void panel_button(cairo_t *cr, int x, int y, const char *icon, int id,
                         uint32_t bg, uint32_t fg);
static void panel_border(cairo_t *cr, int x, int y, int w, int h, uint32_t color);
static void panel_wide_button(cairo_t *cr, int x, int y, int w, const char *icon,
                              const char *label, int id, uint32_t accent, bool filled);

// Above HIT_IP; each is followed by a device or row index
enum { HIT_BT_OFF = 600, HIT_BT_PAIR = 650, HIT_BT_UNPAIR = 700, HIT_BT_INFO = 800, HIT_BT_YES = 900, HIT_BT_NO, HIT_BT_ON = 950 };
#define BT_ROWS 5

// ----- BlueZ over sd-bus; these run in a panel_job child -----
typedef struct {
  char path[96], mac[24], name[96], type[32];
  int paired, connected, trusted, battery;
  bool named;
} BzDev;
static struct {
  sd_bus *bus;
  char adapter[64];
  int powered, n;
  BzDev dev[128];
} bz;

// Read one {sv} dictionary into the adapter or `d`
static void bz_props(sd_bus_message *m, const char *iface, const char *path, BzDev *d) {
  bool adapter = !strcmp(iface, "org.bluez.Adapter1") && !bz.adapter[0];
  bool device = !strcmp(iface, "org.bluez.Device1");
  if (adapter)
    snprintf(bz.adapter, sizeof(bz.adapter), "%s", path);
  if (device)
    snprintf(d->path, sizeof(d->path), "%s", path);
  sd_bus_message_enter_container(m, 'a', "{sv}");
  while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
    const char *key = "", *s;
    sd_bus_message_read(m, "s", &key);
    int b;
    uint8_t y;
    if (adapter && !strcmp(key, "Powered")) {
      if (sd_bus_message_read(m, "v", "b", &b) >= 0)
        bz.powered = b;
    } else if (device && (!strcmp(key, "Paired") || !strcmp(key, "Connected") || !strcmp(key, "Trusted"))) {
      if (sd_bus_message_read(m, "v", "b", &b) >= 0)
        *(key[0] == 'P' ? &d->paired : key[0] == 'T' ? &d->trusted : &d->connected) = b;
    } else if (device && !strcmp(key, "Address")) {
      if (sd_bus_message_read(m, "v", "s", &s) >= 0)
        snprintf(d->mac, sizeof(d->mac), "%s", s);
    } else if (device && !strcmp(key, "Icon")) { // e.g. "audio-headset"
      if (sd_bus_message_read(m, "v", "s", &s) >= 0)
        snprintf(d->type, sizeof(d->type), "%s", s);
    } else if (device && !strcmp(key, "Alias")) {
      if (sd_bus_message_read(m, "v", "s", &s) >= 0)
        snprintf(d->name, sizeof(d->name), "%s", s);
    } else if (!strcmp(iface, "org.bluez.Battery1") && !strcmp(key, "Percentage")) {
      if (sd_bus_message_read(m, "v", "y", &y) >= 0)
        d->battery = y;
    } else {
      d->named |= device && !strcmp(key, "Name");
      sd_bus_message_skip(m, "v");
    }
    sd_bus_message_exit_container(m);
  }
  sd_bus_message_exit_container(m);
}

static bool bz_load(void) {
  sd_bus_message *m = NULL;
  if (sd_bus_open_system(&bz.bus) < 0 ||
      sd_bus_call_method(bz.bus, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager",
                         "GetManagedObjects", NULL, &m, "") < 0)
    return false;
  sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}");
  while (sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0) {
    const char *path = "", *iface;
    BzDev d = {.battery = -1};
    sd_bus_message_read(m, "o", &path);
    sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
    while (sd_bus_message_enter_container(m, 'e', "sa{sv}") > 0) {
      sd_bus_message_read(m, "s", &iface);
      bz_props(m, iface, path, &d);
      sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    sd_bus_message_exit_container(m);
    if (d.path[0] && bz.n < 128)
      bz.dev[bz.n++] = d;
  }
  sd_bus_message_unref(m);
  return bz.adapter[0];
}

static bool bz_call(const char *path, const char *iface, const char *method, int secs) {
  sd_bus_message *m = NULL;
  bool ok = sd_bus_message_new_method_call(bz.bus, &m, "org.bluez", path, iface, method) >= 0 &&
            sd_bus_call(bz.bus, m, (uint64_t)secs * 1000000, NULL, NULL) >= 0;
  sd_bus_message_unref(m);
  return ok;
}

static bool bz_set(const char *path, const char *iface, const char *prop, int value) {
  return sd_bus_set_property(bz.bus, "org.bluez", path, iface, prop, NULL, "b", value) >= 0;
}

static const char *bz_find(const char *mac) {
  for (int i = 0; i < bz.n; i++)
    if (!strcmp(bz.dev[i].mac, mac))
      return bz.dev[i].path;
  return NULL;
}

static void bz_list(const char *unused) {
  if (!bz_load()) {
    puts("none");
    return;
  }
  puts(bz.powered ? "yes" : "no");
  for (int paired = 1; paired >= 0; paired--)
    for (int i = 0; i < bz.n; i++) {
      BzDev *d = &bz.dev[i];
      if (d->paired == paired && (paired || d->named))
        printf("%s|%s|%d|%s|%d|%s\n", d->mac,
               !paired ? "new" : d->connected ? "yes" : "no", d->battery,
               d->type[0] ? d->type : "N/A", d->trusted, d->name);
    }
}

static void bz_scan(const char *unused) {
  bool ok = bz_load();
  // forget earlier results, so the list shows only what is around now
  for (int i = 0; ok && i < bz.n; i++)
    if (!bz.dev[i].paired && !bz.dev[i].connected)
      sd_bus_call_method(bz.bus, "org.bluez", bz.adapter, "org.bluez.Adapter1", "RemoveDevice",
                         NULL, NULL, "o", bz.dev[i].path);
  if (ok && bz_call(bz.adapter, "org.bluez.Adapter1", "StartDiscovery", 5))
    sleep(10); // discovery stops when this process disconnects
  else
    puts("ERR");
}

static int bz_get_bool(const char *prop) { // of the adapter; -1 = unknown
  int v = -1;
  if (sd_bus_get_property_trivial(bz.bus, "org.bluez", bz.adapter,
                                  "org.bluez.Adapter1", prop, NULL, 'b', &v) < 0)
    return -1;
  return v;
}

static void bz_power(int on) {
  alarm(12); // whatever BlueZ does, this job ends and the toggle unlocks
  if (!bz_load())
    return;
  sd_bus_set_method_call_timeout(bz.bus, 3 * 1000000);
  // switching off mid-scan: let discovery wind down first (2 s at most)
  for (int i = 0; !on && i < 20 && bz_get_bool("Discovering") == 1; i++)
    usleep(100000);
  // BlueZ may refuse or not answer for a moment: retry, and trust the state
  for (int i = 0; i < 10; i++, usleep(300000)) {
    bool set = bz_set(bz.adapter, "org.bluez.Adapter1", "Powered", on);
    if (set || bz_get_bool("Powered") == on) {
      puts("OK");
      return;
    }
  }
}
static void bz_power_on(const char *unused) { bz_power(1); }
static void bz_power_off(const char *unused) { bz_power(0); }

static void bz_device(const char *mac, const char *method) {
  const char *path = bz_load() ? bz_find(mac) : NULL;
  if (path && bz_call(path, "org.bluez.Device1", method, 20))
    puts("OK");
}
static void bz_connect(const char *mac) { bz_device(mac, "Connect"); }
static void bz_disconnect(const char *mac) { bz_device(mac, "Disconnect"); }

// ----- pairing agent; BlueZ uses the agent of whoever called Pair -----
#define BZ_AGENT "/mangobar/agent"

static int bz_reject(sd_bus_message *m) {
  return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "Rejected");
}

static int ag_confirm(sd_bus_message *m, void *u, sd_bus_error *e) {
  const char *path;
  uint32_t key;
  if (sd_bus_message_read(m, "ou", &path, &key) < 0)
    return bz_reject(m);
  printf("ASK %06u\n", key);
  fflush(stdout);
  struct pollfd p = {.fd = bt.ans[0], .events = POLLIN};
  char c = 'n'; // also on timeout or a closed panel
  if (poll(&p, 1, 30000) > 0 && read(bt.ans[0], &c, 1) != 1)
    c = 'n';
  return c == 'y' ? sd_bus_reply_method_return(m, "") : bz_reject(m);
}

static int ag_show_pin(sd_bus_message *m, void *u, sd_bus_error *e) {
  const char *path, *pin;
  if (sd_bus_message_read(m, "os", &path, &pin) >= 0) {
    printf("SHOW %.16s\n", pin);
    fflush(stdout);
  }
  return sd_bus_reply_method_return(m, "");
}

static int ag_show_key(sd_bus_message *m, void *u, sd_bus_error *e) {
  static uint32_t last = UINT32_MAX; // repeated on every key typed
  const char *path;
  uint32_t key;
  uint16_t typed;
  if (sd_bus_message_read(m, "ouq", &path, &key, &typed) >= 0 && key != last) {
    printf("SHOW %06u\n", last = key);
    fflush(stdout);
  }
  return sd_bus_reply_method_return(m, "");
}

// pairing was started by the user
static int ag_ok(sd_bus_message *m, void *u, sd_bus_error *e) {
  return sd_bus_reply_method_return(m, "");
}
// entering a PIN is not supported
static int ag_no(sd_bus_message *m, void *u, sd_bus_error *e) { return bz_reject(m); }

#define AG(name, in, out, fn) SD_BUS_METHOD(name, in, out, fn, SD_BUS_VTABLE_UNPRIVILEGED)
static const sd_bus_vtable bz_agent[] = {
    SD_BUS_VTABLE_START(0),
    AG("Release", "", "", ag_ok),
    AG("RequestPinCode", "o", "s", ag_no),
    AG("DisplayPinCode", "os", "", ag_show_pin),
    AG("RequestPasskey", "o", "u", ag_no),
    AG("DisplayPasskey", "ouq", "", ag_show_key),
    AG("RequestConfirmation", "ou", "", ag_confirm),
    AG("RequestAuthorization", "o", "", ag_ok),
    AG("AuthorizeService", "os", "", ag_ok),
    AG("Cancel", "", "", ag_ok),
    SD_BUS_VTABLE_END};
#undef AG

static int bz_paired(sd_bus_message *m, void *u, sd_bus_error *e) {
  *(int *)u = !sd_bus_message_is_method_error(m, NULL);
  return 0;
}

// Pair while serving the agent's calls
static bool bz_pair_wait(const char *path) {
  int done = -1;
  if (sd_bus_add_object_vtable(bz.bus, NULL, BZ_AGENT, "org.bluez.Agent1", bz_agent, NULL) < 0 ||
      sd_bus_call_method(bz.bus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
                         NULL, NULL, "os", BZ_AGENT, "DisplayYesNo") < 0)
    return false;
  sd_bus_message *m = NULL;
  if (sd_bus_message_new_method_call(bz.bus, &m, "org.bluez", path, "org.bluez.Device1", "Pair") < 0 ||
      sd_bus_call_async(bz.bus, NULL, m, bz_paired, &done, 60 * 1000000ULL) < 0)
    return false;
  sd_bus_message_unref(m);
  while (done < 0) {
    int r = sd_bus_process(bz.bus, NULL);
    if (r < 0 || (!r && sd_bus_wait(bz.bus, UINT64_MAX) < 0))
      return false;
  }
  return done;
}

static void bz_pair(const char *mac) {
  close(bt.ans[1]); // keep only the read end, so closing the bar's side shows
  const char *path = bz_load() ? bz_find(mac) : NULL;
  if (!path)
    return;
  if (!bz_pair_wait(path))
    return;
  bz_set(path, "org.bluez.Device1", "Trusted", 1);
  if (bz_call(path, "org.bluez.Device1", "Connect", 20))
    puts("OK");
}

static void bz_unpair(const char *mac) {
  const char *path = bz_load() ? bz_find(mac) : NULL;
  if (path && sd_bus_call_method(bz.bus, "org.bluez", bz.adapter, "org.bluez.Adapter1",
                                 "RemoveDevice", NULL, NULL, "o", path) >= 0)
    puts("OK");
}

// "Powered" first, then "mac|yes, no or new|battery|type|trusted|name", paired ones first
static void panel_bt_fetch(void) {
  if (bt.fd >= 0)
    return;
  bt.len = 0;
  bt.fetched_ms = now_ms();
  bt.fd = panel_job(bz_list, NULL);
}

// True once the pipe reached its end (and was closed)
static bool panel_bt_slurp(int *fd, char *buf, size_t cap, size_t *len) {
  ssize_t r = 0;
  while (*len < cap - 1 && (r = read(*fd, buf + *len, cap - 1 - *len)) > 0)
    *len += (size_t)r;
  if (r < 0 && (errno == EAGAIN || errno == EINTR))
    return false;
  close(*fd);
  *fd = -1;
  buf[*len] = '\0';
  return true;
}

static void panel_bt_scan(void);
static void panel_bt_scan_stop(void);
static void panel_spin_stop(int tab);

static void panel_bt_read(void) {
  if (!panel_bt_slurp(&bt.fd, bt.out, sizeof(bt.out), &bt.len))
    return;
  bool was_off = bt.loaded && bt.power == 0;
  bt.loaded = true;
  bool open_off = false; // the open card's device was not connected
  for (int i = 0; i < bt.ndev; i++)
    open_off |= !bt.dev[i].on && !strcmp(bt.dev[i].mac, bt.open_mac);
  bt.ndev = 0;
  char *save, *line = strtok_r(bt.out, "\n", &save);
  bt.power = !line || !strcmp(line, "none") ? -1 : !strcmp(line, "yes");
  while ((line = strtok_r(NULL, "\n", &save)) && bt.ndev < PANEL_BT_MAX) {
    char mac[24], on[4], type[32];
    int battery, trusted, at = 0;
    if (sscanf(line, "%23[^|]|%3[^|]|%d|%31[^|]|%d|%n", mac, on, &battery, type, &trusted, &at) != 5 || !at)
      continue;
    snprintf(bt.dev[bt.ndev].mac, sizeof(bt.dev[0].mac), "%s", mac);
    snprintf(bt.dev[bt.ndev].name, sizeof(bt.dev[0].name), "%s", line + at);
    snprintf(bt.dev[bt.ndev].type, sizeof(bt.dev[0].type), "%s", type);
    bt.dev[bt.ndev].trusted = trusted;
    bt.dev[bt.ndev].on = on[0] == 'y';
    bt.dev[bt.ndev].paired = strcmp(on, "new") != 0;
    bt.dev[bt.ndev++].battery = battery;
  }
  for (int i = 0; open_off && i < bt.ndev; i++)
    if (bt.dev[i].on && !strcmp(bt.dev[i].mac, bt.open_mac))
      bt.open_mac[0] = '\0'; // just connected: collapse
  if (bt.want >= 0 && bt.job_fd < 0 &&
      (((bt.power == bt.want || (!bt.want && bt.power < 0)) &&
        now_ms() - bt.want_ms >= PANEL_BUSY_MIN_MS) ||
       now_ms() - bt.want_ms >= PANEL_WANT_MS))
    bt.want = -1; // confirmed, or given up
  if (bt.power != 1) { // turned off, here or elsewhere
    panel_bt_scan_stop();
    panel_spin_stop(1);
  }
  if (was_off && bt.power == 1)
    panel_bt_scan();
  panel_draw();
}

static void panel_bt_ask_end(void) {
  if (bt.ans[1] >= 0)
    close(bt.ans[1]);
  bt.ans[1] = -1;
  bt.ask = 0;
}

static void panel_bt_job_read(void) {
  if (!panel_bt_slurp(&bt.job_fd, bt.job_out, sizeof(bt.job_out), &bt.job_len)) {
    bt.job_out[bt.job_len] = '\0';
    char *end;
    while ((end = strchr(bt.job_out + bt.seen, '\n'))) {
      const char *line = bt.job_out + bt.seen;
      int kind = !strncmp(line, "ASK ", 4) ? 1 : !strncmp(line, "SHOW ", 5) ? 2 : 0;
      if (kind) {
        bt.ask = kind;
        const char *c = line + (kind == 1 ? 4 : 5);
        snprintf(bt.code, sizeof(bt.code), "%.*s", (int)(end - c), c);
        panel.scroll = 0;
      }
      bt.seen = (size_t)(end - bt.job_out) + 1;
    }
    panel_draw();
    return;
  }
  panel_bt_ask_end();
  if (!strstr(bt.job_out, "OK\n"))
    snprintf(bt.error, sizeof(bt.error), "Bluetooth action failed");
  if (!strcmp(bt.job, "power") && !strstr(bt.job_out, "OK\n"))
    bt.want = -1; // failed: show the real state
  if (bt.fd >= 0) { // its list may predate the change
    close(bt.fd);
    bt.fd = -1;
  }
  panel_bt_fetch();
  panel_draw();
}

// Any device action: connect, pair, disconnect or unpair
static bool panel_bt_acting(void) { return bt.job_fd >= 0 && strcmp(bt.job, "power"); }

static void panel_bt_scan(void) {
  if (bt.scan_fd >= 0 || bt.power != 1 || bt.want == 0 || panel_bt_acting() || now_ms() < scan_block[1])
    return;
  bt.error[0] = '\0';
  bt.scan_fd = panel_job(bz_scan, NULL);
  if (bt.scan_fd >= 0) {
    bt.scan_pid = panel_job_pid;
    int n = 0; // drop the old entries from the screen right away
    for (int i = 0; i < bt.ndev; i++)
      if (bt.dev[i].paired || bt.dev[i].on)
        bt.dev[n++] = bt.dev[i];
    bt.ndev = n;
    if (bt.fd >= 0) { // a list in flight would bring them back
      close(bt.fd);
      bt.fd = -1;
    }
    panel_spin(1);
  }
}

static void panel_bt_scan_stop(void) {
  if (bt.scan_fd < 0)
    return;
  kill(bt.scan_pid, SIGKILL); // discovery ends with its bus connection
  close(bt.scan_fd);
  bt.scan_fd = -1;
}

static void panel_bt_scan_read(void) {
  if (!panel_scan_done(bt.scan_fd, 1))
    return;
  close(bt.scan_fd);
  bt.scan_fd = -1;
  if (panel.open)
    panel_bt_fetch();
}

// Clear the soft block on all Bluetooth radios; failure shows up at power on
static void panel_bt_unblock(void) {
  int fd = open("/dev/rfkill", O_WRONLY | O_CLOEXEC);
  if (fd < 0)
    return;
  struct rfkill_event ev = {.type = RFKILL_TYPE_BLUETOOTH, .op = RFKILL_OP_CHANGE_ALL};
  if (write(fd, &ev, RFKILL_EVENT_SIZE_V1) < 0)
    perror("mangobar: rfkill");
  close(fd);
}

static int panel_bt_details(int i, const char *k[BT_ROWS], char v[BT_ROWS][96]) {
  static const char *keys[BT_ROWS] = {"Name", "MAC Address", "Type", "Battery", "Trusted"};
  memcpy(k, keys, sizeof(keys));
  snprintf(v[0], 96, "%s", bt.dev[i].name);
  snprintf(v[1], 96, "%s", bt.dev[i].mac);
  snprintf(v[2], 96, "%s", bt.dev[i].type);
  if (bt.dev[i].battery >= 0)
    snprintf(v[3], 96, "%d%%", bt.dev[i].battery);
  else
    snprintf(v[3], 96, "N/A");
  snprintf(v[4], 96, "%s", bt.dev[i].trusted ? "Yes" : "No");
  return BT_ROWS;
}

static void panel_bt_click(int id) {
  if (id == HIT_BT_YES || id == HIT_BT_NO) {
    if (bt.ask == 1 && write(bt.ans[1], id == HIT_BT_YES ? "y" : "n", 1) == 1)
      bt.ask = 0;
    return;
  }
  bool pair = id >= HIT_BT_PAIR && id < HIT_BT_UNPAIR;
  if (pair)
    id += HIT_BT - HIT_BT_PAIR;
  bool connect = id >= HIT_BT_ON;
  if (id >= HIT_BT_INFO && !connect) {
    const char *k[BT_ROWS];
    char v[BT_ROWS][96];
    for (int i = 0; i < bt.ndev; i++)
      if (!strcmp(bt.dev[i].mac, bt.open_mac) && id - HIT_BT_INFO < panel_bt_details(i, k, v) &&
          clip_copy(v[id - HIT_BT_INFO])) {
        panel.copied = id;
        panel.copied_ms = now_ms();
      }
    return;
  }
  bool unpair = id >= HIT_BT_UNPAIR, off = !unpair && id >= HIT_BT_OFF;
  if (connect)
    unpair = off = false;
  int i = id - (connect ? HIT_BT_ON : unpair ? HIT_BT_UNPAIR : off ? HIT_BT_OFF : HIT_BT);
  if (i >= bt.ndev || bt.power < 0)
    return;
  if (id != HIT_BT_POWER && !unpair && !off && !connect && !pair) { // open or close the info
    bool was = !strcmp(bt.open_mac, bt.dev[i].mac);
    snprintf(bt.open_mac, sizeof(bt.open_mac), "%s", was ? "" : bt.dev[i].mac);
    if (!was) { // bring the whole card into view
      panel_draw();
      int over = panel.card_bottom + 8 + panel.tab_extra - panel.view_h;
      int room = panel.card_top - PANEL_TOP;
      if (over > 0 && room > 0)
        panel.scroll += over < room ? over : room;
    }
    return;
  }
  if (bt.job_fd >= 0 || (id == HIT_BT_POWER && bt.want >= 0)) // one at a time
    return;
  void (*fn)(const char *);
  if (id == HIT_BT_POWER) {
    snprintf(bt.job, sizeof(bt.job), "power");
    fn = bt.power ? bz_power_off : bz_power_on;
  } else {
    snprintf(bt.job, sizeof(bt.job), "%s", bt.dev[i].mac);
    fn = unpair ? bz_unpair : off ? bz_disconnect : !bt.dev[i].paired ? bz_pair : bz_connect;
  }
  if (id == HIT_BT_POWER && !bt.power)
    panel_bt_unblock();
  bt.error[0] = '\0';
  bt.job_len = bt.seen = 0;
  panel_bt_ask_end();
  if (fn == bz_pair && pipe2(bt.ans, O_CLOEXEC) < 0)
    return;
  bt.pairing = fn == bz_pair;
  if (id != HIT_BT_POWER)
    panel_bt_scan_stop();
  if (bt.pairing)
    bt.open_mac[0] = '\0';
  bt.job_fd = panel_job(fn, bt.job);
  if (id == HIT_BT_POWER && bt.job_fd >= 0) {
    bt.want = !bt.power;
    bt.want_ms = now_ms();
    if (!bt.want) {
      panel_bt_scan_stop();
      panel_spin_stop(1);
    }
  }
  if (fn == bz_pair) {
    close(bt.ans[0]); // the job has its own copy
    bt.ans[0] = -1;
  }
}

static void panel_bt_close(void) { // the device list stays cached
  panel_bt_ask_end(); // rejects an open prompt
  if (bt.fd >= 0)
    close(bt.fd);
  bt.fd = -1;
  if (bt.job_fd >= 0 && strcmp(bt.job, "power")) { // a power switch goes on
    close(bt.job_fd);
    bt.job_fd = -1;
  } // and so does a scan
  bt.error[0] = '\0';
}

static int panel_bt_active(cairo_t *cr, int y, int i, const char *sub) {
  int w = PANEL_W - 20;
  bool open = !strcmp(bt.open_mac, bt.dev[i].mac);
  bool on = bt.dev[i].on;
  int act = (on ? HIT_BT_OFF : HIT_BT_ON) + i;
  bool hov = panel.hover == HIT_BT + i || panel.hover == act;
  panel_entry_box(cr, y, PANEL_ROW, hov, open, hov ? 0x393552 : 0x2a273f, open ? 0x8b5cf6 : 0x56526e);
  panel_entry_text(cr, "panel-entry-icon", "\U000F00AF", 34, y + 26, 20, on ? 0xc4a7e7 : 0x9893a5, false, 0);
  panel_entry_text(cr, "panel-entry-title", bt.dev[i].name, 58, y + 18, 13, 0xe0def4, false, 234);
  panel_entry_text(cr, "panel-entry-sub", sub, 58, y + 36, 11, 0x908caa, false, 234);
  int top = y < PANEL_TOP ? PANEL_TOP : y;
  if (y + PANEL_ROW > top)
    panel_hit_add(10, top, w, y + PANEL_ROW - top, HIT_BT + i);
  panel_button(cr, PANEL_W - 52, y + 12, on ? ICON_DISCONNECT : ICON_CONNECT, act, 0x44415a, 0xe0def4);
  if (!open)
    return PANEL_ROW;

  const char *k[BT_ROWS];
  char v[BT_ROWS][96];
  int n = panel_bt_details(i, k, v);
  int by = y + PANEL_ROW + PANEL_GAP, box_h = n * PANEL_LINE + 12;
  panel_info_box(cr, by, box_h, false);
  for (int r = 0; r < n; r++) {
    int ly = by + 16 + r * PANEL_LINE, rt = ly - PANEL_LINE / 2;
    bool done = panel.copied == HIT_BT_INFO + r && now_ms() - panel.copied_ms < 1200;
    if (panel.hover == HIT_BT_INFO + r)
      panel_row_hl(cr, 14, rt, w - 8);
    bool rh = panel.hover == HIT_BT_INFO + r;
    panel_info_text(cr, k[r], 22, ly, 11, 0x908caa, 0, false, 0, rh);
    panel_info_text(cr, done ? "Copied" : v[r], PANEL_W - 22, ly, 12, done ? 0xc4a7e7 : 0xe0def4, 1, true, 230, rh);
    if (rt >= PANEL_TOP)
      panel_hit_add(14, rt, w - 8, PANEL_LINE, HIT_BT_INFO + r);
  }
  panel_info_box(cr, by, box_h, true);
  int bty = by + box_h + PANEL_GAP;
  panel_wide_button(cr, 10, bty, w, ICON_FORGET, "Unpair", HIT_BT_UNPAIR + i, 0xeb6f92, false);
  panel.card_top = y;
  panel.card_bottom = bty + PANEL_BTN_H;
  return panel.card_bottom - y;
}

static int panel_bt_body(cairo_t *cr, int top) {
  int y = top;
  if (!bt.loaded || bt.power < 1) {
    panel_status(cr, !bt.loaded ? "Loading…" : bt.power ? "No Bluetooth adapter or service" : "Bluetooth is off",
               PANEL_W / 2, y + 30, 2, 0x908caa, 0);
    return 60;
  }
  if (bt.error[0]) {
    panel_text(cr, bt.error, 20, y + 8, 11, 0xeb6f92, 0, false, false, PANEL_W - 40);
    y += 20;
  }
  if (bt.ask) {
    const char *name = bt.job;
    for (int i = 0; i < bt.ndev; i++)
      if (!strcmp(bt.dev[i].mac, bt.job))
        name = bt.dev[i].name;
    int w = PANEL_W - 20, h = bt.ask == 1 ? 58 + PANEL_BTN_H : 52;
    char text[160];
    panel_box(cr, 10, y, w, h, 0x2a273f);
    panel_border(cr, 10, y, w, h, 0x8b5cf6);
    snprintf(text, sizeof(text), bt.ask == 1 ? "Does %s show this passkey?" : "Type this on %s, then Enter", name);
    panel_text(cr, text, PANEL_W / 2, y + 16, 12, 0x908caa, 2, false, false, w - 20);
    panel_text(cr, bt.code, PANEL_W / 2, y + 36, 16, 0xe0def4, 2, true, false, 0);
    if (bt.ask == 1) {
      int bw = (w - 16 - PANEL_GAP) / 2;
      panel_wide_button(cr, 18, y + 50, bw, "", "Cancel", HIT_BT_NO, 0xeb6f92, false);
      panel_wide_button(cr, PANEL_W - 18 - bw, y + 50, bw, "", "Confirm", HIT_BT_YES, 0xc4a7e7, true);
    }
    y += h + 10;
  }
  for (int paired = 1; paired >= 0; paired--) {
    panel_subheader(cr, paired ? "PAIRED DEVICES" : "AVAILABLE DEVICES", y + 14);
    y += 28;
    int shown = 0;
    for (int i = 0; i < bt.ndev; i++) {
      if (bt.dev[i].paired != paired ||
          (panel.search[0] && !strcasestr(bt.dev[i].name, panel.search)))
        continue;
      bool busy = bt.job_fd >= 0 && !strcmp(bt.job, bt.dev[i].mac);
      bool on = bt.dev[i].on;
      char sub[48];
      if (busy)
        snprintf(sub, sizeof(sub), "%s", !paired || bt.pairing ? "Pairing…" : on ? "Disconnecting…" : "Connecting…");
      else if (on && bt.dev[i].battery >= 0)
        snprintf(sub, sizeof(sub), "Connected · %d%%", bt.dev[i].battery);
      else
        snprintf(sub, sizeof(sub), "%s", on ? "Connected" : paired ? "Paired"
                 : strcmp(bt.dev[i].type, "N/A") ? bt.dev[i].type : bt.dev[i].mac);
      if ((on || paired) && !(busy && bt.pairing)) { // info only once pairing is over
        y += panel_bt_active(cr, y, i, sub) + 10;
        shown++;
        continue;
      }
      panel_vpn_card(cr, y, "\U000F00AF", bt.dev[i].name, sub, on ? 0xc4a7e7 : 0x9893a5, 0x908caa,
                     panel.hover == HIT_BT + i);
      int cut = y < PANEL_TOP ? PANEL_TOP : y; // not under the pinned header
      if (y + PANEL_ROW > cut)
        panel_hit_add(10, cut, PANEL_W - 20, y + PANEL_ROW - cut, HIT_BT + i);
      if (!paired && !busy && !strcmp(bt.open_mac, bt.dev[i].mac)) {
        panel.card_top = y;
        y += PANEL_ROW + PANEL_GAP;
        panel_wide_button(cr, 10, y, PANEL_W - 20, ICON_CONNECT, "Pair", HIT_BT_PAIR + i, 0xc4a7e7, false);
        panel.card_bottom = y + PANEL_BTN_H;
        y += PANEL_BTN_H + 10;
      } else {
        y += PANEL_ROW + 10;
      }
      shown++;
    }
    if (!shown) {
      panel_status(cr, panel.search[0] ? "No matches" : paired ? "No paired devices"
                     : bt.scan_fd >= 0 ? "Scanning…" : "Refresh to scan",
                 22, y + 12, 0, 0x6e6a86, 0);
      y += 28;
    }
  }
  return y - top + 10;
}
