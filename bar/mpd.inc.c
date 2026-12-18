// ---------- MPD (idle-mode client, no polling) ----------
// One non-blocking connection (unix socket or TCP) shared by all bars. After
// the greeting we fetch "status" + "currentsong" once, then sit in "idle"
// and only wake up when MPD reports a change. The only timers are the
// elapsed-time redraw (while playing and the format shows {elapsedTime}) and
// the reconnect retry while MPD is away (retry-interval).
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

enum { MPD_STOP, MPD_PLAY, MPD_PAUSE };
enum { MP_DISCONNECTED, MP_CONNECTING, MP_GREETING, MP_AUTH, MP_QUERY, MP_IDLE };

typedef struct {
  int state;
  bool consume, random, repeat;
  int single; // 0 off, 1 on, 2 oneshot
  int volume; // -1 unknown
  double elapsed, duration;
  int song, queue_len; // song: 0-based position, -1 none
  char artist[256], album_artist[256], album[256], title[256], date[32];
  char uri[256];
} MpdData;

static struct {
  int fd;
  int phase;
  char buf[16384];
  size_t len;
  uint64_t retry_at;    // next reconnect attempt (ms)
  uint64_t phase_at;    // when the connect / handshake phase began (ms)
  bool logged;          // this outage is already reported on stderr
  uint64_t elapsed_at;  // when `d.elapsed` was true: midpoint of the
                        // status request/reply round trip (ms, monotonic)
  uint64_t query_at;    // when the status query was sent (ms)
  uint64_t resync_at;   // next forced status re-read while playing (ms)
  uint64_t elapsed_used_at; // last time a render expanded {elapsedTime} (ms)
  long drawn_sec;       // last elapsed second drawn
  char target[160];     // connected server: path or host
  int port;
  char pw[256];         // "password" or the "pw@host" form of the server
  MpdData d, next;
} g_mpd = {.fd = -1};

static bool mpd_debug(void) {
  static int on = -1;
  if (on < 0)
    on = getenv("MANGOBAR_MPD_DEBUG") != NULL;
  return on;
}

static bool mpd_connected(void) {
  return g_mpd.phase >= MP_QUERY;
}

// Server of profile 0: "mpd" "server" (path or host), "port", "password";
// else $MPD_HOST ([password@]host or path) / $MPD_PORT, else the runtime
// socket, else localhost:6600.
static void mpd_resolve_target(const MangoConfig *c, char *target, size_t tsz,
                               int *port, char *pw, size_t pwsz) {
  const char *srv = c->mpd_server[0] ? c->mpd_server : getenv("MPD_HOST");
  const char *env_port = getenv("MPD_PORT");
  pw[0] = '\0';
  *port = c->mpd_port > 0 ? c->mpd_port : env_port ? atoi(env_port) : 6600;
  if (!srv || !*srv) {
    const char *rd = getenv("XDG_RUNTIME_DIR");
    char sock[160] = "";
    if (rd)
      snprintf(sock, sizeof(sock), "%s/mpd/socket", rd);
    srv = (sock[0] && access(sock, F_OK) == 0) ? sock : "localhost";
    snprintf(target, tsz, "%s", srv);
  } else {
    const char *at = strchr(srv, '@');
    if (at && srv[0] != '/') {
      snprintf(pw, pwsz, "%.*s", (int)(at - srv), srv);
      srv = at + 1;
    }
    snprintf(target, tsz, "%s", srv);
  }
  if (c->mpd_password[0])
    snprintf(pw, pwsz, "%s", c->mpd_password);
}

static const MangoConfig *mpd_cfg(void) {
  return &g_config_set.profiles[0].config;
}

// While playing with {elapsedTime} shown, `status` is re-read this often
// ("playing-interval"). MPD sends no idle event for a seek, so this is how the
// bar notices one; it is the only polling the module does, and only then.
static uint64_t mpd_resync_ms(void) {
  int ms = mpd_cfg()->mpd_playing_interval;
  return (uint64_t)(ms < 50 ? 50 : ms);
}

static void mpd_phase(int p) {
  g_mpd.phase = p;
  g_mpd.phase_at = now_ms();
}

// Delay before the next attempt: retry-interval. A refused password (`auth`)
// waits at least 30 s: retrying every few seconds cannot fix it.
static uint64_t mpd_retry_delay(bool auth) {
  int sec = mpd_cfg()->mpd_retry_interval;
  uint64_t d = (uint64_t)(sec > 0 ? sec : 5) * 1000;
  if (auth && d < 30000)
    d = 30000;
  return d;
}

// Drop the connection and schedule the next attempt. `why` is reported once
// per outage on stderr (not on every retry).
static void mpd_close_why(const char *why, bool auth) {
  if (why && !g_mpd.logged) {
    fprintf(stderr, "mangobar: mpd: %s (will retry)\n", why);
    g_mpd.logged = true;
  }
  if (g_mpd.fd >= 0)
    close(g_mpd.fd);
  g_mpd.fd = -1;
  g_mpd.phase = MP_DISCONNECTED;
  g_mpd.len = 0;
  g_mpd.retry_at = now_ms() + mpd_retry_delay(auth);
}

static void mpd_close(void) {
  mpd_close_why(NULL, false);
}

static void mpd_send(const char *s) {
  size_t n = strlen(s);
  if (g_mpd.fd >= 0 && write(g_mpd.fd, s, n) != (ssize_t)n)
    mpd_close_why("write failed", false);
}

// "password" with the argument quoted the way MPD's protocol wants it, so
// spaces, quotes and backslashes in the password work.
static void mpd_send_password(const char *pw) {
  if (strpbrk(pw, "\r\n")) {
    mpd_close_why("password contains a newline", true);
    return;
  }
  char cmd[sizeof(g_mpd.pw) * 2 + 16];
  size_t o = (size_t)snprintf(cmd, sizeof(cmd), "password \"");
  for (const char *p = pw; *p && o + 4 < sizeof(cmd); p++) {
    if (*p == '"' || *p == '\\')
      cmd[o++] = '\\';
    cmd[o++] = *p;
  }
  cmd[o++] = '"';
  cmd[o++] = '\n';
  cmd[o] = '\0';
  mpd_send(cmd);
  explicit_bzero(cmd, sizeof(cmd));
}

static void mpd_query(void) {
  mpd_phase(MP_QUERY);
  g_mpd.query_at = now_ms();
  memset(&g_mpd.next, 0, sizeof(g_mpd.next));
  g_mpd.next.volume = -1;
  g_mpd.next.song = -1;
  mpd_send("command_list_begin\nstatus\ncurrentsong\ncommand_list_end\n");
}

static void mpd_idle(void) {
  mpd_phase(MP_IDLE);
  mpd_send("idle player mixer options playlist\n");
}

// Non-blocking connect; true when a connection is in progress or made.
static bool mpd_connect(const MangoConfig *c) {
  mpd_resolve_target(c, g_mpd.target, sizeof(g_mpd.target), &g_mpd.port,
                     g_mpd.pw, sizeof(g_mpd.pw));
  int fd = -1;
  int rc = -1;
  bool resolve_failed = false;
  if (g_mpd.target[0] == '/' || g_mpd.target[0] == '@') {
    struct sockaddr_un sa = {.sun_family = AF_UNIX};
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", g_mpd.target);
    if (sa.sun_path[0] == '@')
      sa.sun_path[0] = '\0'; // abstract socket
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd >= 0)
      rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
  } else {
    char ps[16];
    snprintf(ps, sizeof(ps), "%d", g_mpd.port);
    struct addrinfo hints = {.ai_socktype = SOCK_STREAM}, *res = NULL;
    if (getaddrinfo(g_mpd.target, ps, &hints, &res) == 0 && res) {
      fd = socket(res->ai_family,
                  res->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
      if (fd >= 0) {
        // Detect a dead peer while idle (suspend/resume, dropped link).
        int on = 1, idle = 30, intvl = 10, cnt = 3;
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
        rc = connect(fd, res->ai_addr, res->ai_addrlen);
      }
    } else {
      errno = ENOENT; // reported as "cannot resolve" below
      resolve_failed = true;
    }
    if (res)
      freeaddrinfo(res);
  }
  if (fd < 0 || (rc < 0 && errno != EINPROGRESS)) {
    char msg[256];
    int e = errno;
    if (fd >= 0)
      close(fd);
    if (resolve_failed)
      snprintf(msg, sizeof(msg), "cannot resolve '%s'", g_mpd.target);
    else
      snprintf(msg, sizeof(msg), "cannot connect to %s: %s", g_mpd.target,
               strerror(e));
    mpd_close_why(msg, false);
    return false;
  }
  g_mpd.fd = fd;
  g_mpd.len = 0;
  mpd_phase(rc == 0 ? MP_GREETING : MP_CONNECTING);
  return true;
}

// Copy `src` into `dst` (size `sz` > 0) as valid UTF-8: a multi-byte character
// that does not fit is dropped whole instead of being cut in half, and
// malformed bytes become U+FFFD. (Cut characters made Pango warn "Invalid
// UTF-8 string" on long CJK titles.)
static void mpd_copy_utf8(char *dst, size_t sz, const char *src) {
  size_t o = 0;
  while (*src) {
    const unsigned char *u = (const unsigned char *)src;
    int len = u[0] < 0x80                      ? 1
              : (u[0] >= 0xC2 && u[0] <= 0xDF) ? 2
              : (u[0] >= 0xE0 && u[0] <= 0xEF) ? 3
              : (u[0] >= 0xF0 && u[0] <= 0xF4) ? 4
                                               : 0;
    bool ok = len > 0;
    for (int i = 1; ok && i < len; i++)
      ok = (u[i] & 0xC0) == 0x80;
    if (ok && len == 3 && ((u[0] == 0xE0 && u[1] < 0xA0) ||
                           (u[0] == 0xED && u[1] >= 0xA0)))
      ok = false; // overlong / surrogate
    if (ok && len == 4 && ((u[0] == 0xF0 && u[1] < 0x90) ||
                           (u[0] == 0xF4 && u[1] >= 0x90)))
      ok = false; // overlong / above U+10FFFF
    size_t pl = ok ? (size_t)len : 3;
    if (o + pl + 1 > sz)
      break;
    memcpy(dst + o, ok ? src : "\xEF\xBF\xBD", pl);
    o += pl;
    src += ok ? len : 1;
  }
  dst[o] = '\0';
}

static void mpd_apply_pair(MpdData *d, const char *k, const char *v) {
  if (!strcasecmp(k, "state"))
    d->state = !strcmp(v, "play") ? MPD_PLAY : !strcmp(v, "pause") ? MPD_PAUSE
                                                                    : MPD_STOP;
  else if (!strcmp(k, "volume"))
    d->volume = atoi(v);
  else if (!strcmp(k, "repeat"))
    d->repeat = atoi(v) != 0;
  else if (!strcmp(k, "random"))
    d->random = atoi(v) != 0;
  else if (!strcmp(k, "consume"))
    d->consume = !strcmp(v, "1");
  else if (!strcmp(k, "single"))
    d->single = !strcmp(v, "oneshot") ? 2 : atoi(v) != 0;
  else if (!strcmp(k, "playlistlength"))
    d->queue_len = atoi(v);
  else if (!strcmp(k, "song"))
    d->song = atoi(v);
  else if (!strcmp(k, "elapsed"))
    d->elapsed = atof(v);
  else if (!strcmp(k, "duration"))
    d->duration = atof(v);
  else if (!strcmp(k, "time") && d->duration <= 0) { // "elapsed:total"
    const char *c = strchr(v, ':');
    if (c)
      d->duration = atof(c + 1);
  } else if (!strcasecmp(k, "file"))
    mpd_copy_utf8(d->uri, sizeof(d->uri), v);
  else if (!strcasecmp(k, "Artist"))
    mpd_copy_utf8(d->artist, sizeof(d->artist), v);
  else if (!strcasecmp(k, "AlbumArtist"))
    mpd_copy_utf8(d->album_artist, sizeof(d->album_artist), v);
  else if (!strcasecmp(k, "Album"))
    mpd_copy_utf8(d->album, sizeof(d->album), v);
  else if (!strcasecmp(k, "Title"))
    mpd_copy_utf8(d->title, sizeof(d->title), v);
  else if (!strcasecmp(k, "Date"))
    mpd_copy_utf8(d->date, sizeof(d->date), v);
}

// Handle one reply line; returns true when the shown data changed.
static bool mpd_line(char *line, const MangoConfig *c) {
  switch (g_mpd.phase) {
  case MP_GREETING:
    if (strncmp(line, "OK MPD", 6) != 0) {
      mpd_close_why("not an MPD server (bad greeting)", false);
      return true;
    }
    if (g_mpd.pw[0]) {
      mpd_phase(MP_AUTH);
      mpd_send_password(g_mpd.pw);
    } else {
      mpd_query();
    }
    return false;
  case MP_AUTH:
    if (strcmp(line, "OK") == 0)
      mpd_query();
    else if (strncmp(line, "ACK", 3) == 0) {
      char msg[200];
      snprintf(msg, sizeof(msg), "password refused: %.150s", line);
      mpd_close_why(msg, true);
      return true;
    }
    return false;
  case MP_QUERY:
    if (strcmp(line, "OK") == 0) {
      g_mpd.logged = false;
      MpdData old = g_mpd.d;
      uint64_t old_at = g_mpd.elapsed_at;
      g_mpd.d = g_mpd.next;
      // Same data apart from the position (a plain resync)? Then no redraw
      // is due unless the shown second changed; mpd_tick() checks that.
      double new_elapsed = g_mpd.d.elapsed;
      g_mpd.d.elapsed = old.elapsed;
      bool same = memcmp(&old, &g_mpd.d, sizeof(old)) == 0;
      g_mpd.d.elapsed = new_elapsed;
      // MPD sampled `elapsed` somewhere between our request and its reply;
      // the midpoint cancels most of the round-trip delay.
      {
        uint64_t t1 = now_ms();
        g_mpd.elapsed_at = g_mpd.query_at + (t1 - g_mpd.query_at) / 2;
        g_mpd.resync_at = t1 + mpd_resync_ms();
      }
      if (mpd_debug())
        fprintf(stderr, "[mpd] status: state=%d elapsed=%.2f\n",
                g_mpd.d.state, g_mpd.d.elapsed);
      if (old.state == MPD_PLAY && g_mpd.d.state == MPD_PLAY &&
          mpd_debug()) {
        double ex = old.elapsed + (double)(g_mpd.elapsed_at - old_at) / 1000.0;
        double dl = g_mpd.d.elapsed - ex;
        if (dl > 0.3 || dl < -0.3)
          fprintf(stderr, "[mpd] position moved %+.2fs (expected %.2f, got %.2f)\n",
                  dl, ex, g_mpd.d.elapsed);
      }
      if (!same)
        g_mpd.drawn_sec = -1;
      mpd_idle();
      return !same;
    }
    if (strncmp(line, "ACK", 3) == 0) {
      char msg[200]; // ACK [4@...]: permission, usually a missing password
      snprintf(msg, sizeof(msg), "server refused the query: %.150s", line);
      mpd_close_why(msg, strstr(line, "[4@") != NULL);
      return true;
    }
    {
      char *sep = strstr(line, ": ");
      if (sep) {
        *sep = '\0';
        mpd_apply_pair(&g_mpd.next, line, sep + 2);
      }
    }
    return false;
  case MP_IDLE:
    if (strcmp(line, "OK") == 0)
      mpd_query(); // "changed: ..." lines before it are only hints
    else if (strncmp(line, "ACK", 3) == 0) {
      char msg[200];
      snprintf(msg, sizeof(msg), "idle refused: %.150s", line);
      mpd_close_why(msg, strstr(line, "[4@") != NULL);
      return true;
    }
    return false;
  default:
    return false;
  }
}

// Socket became readable / writable. True when bars need a redraw.
static bool mpd_dispatch(void) {
  const MangoConfig *c = &g_config_set.profiles[0].config;
  bool changed = false;
  if (g_mpd.phase == MP_CONNECTING) {
    int err = 0;
    socklen_t el = sizeof(err);
    if (getsockopt(g_mpd.fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err) {
      char msg[256];
      snprintf(msg, sizeof(msg), "cannot connect to %s: %s", g_mpd.target,
               err ? strerror(err) : "socket error");
      mpd_close_why(msg, false);
      return false;
    }
    mpd_phase(MP_GREETING);
  }
  for (;;) {
    if (g_mpd.fd < 0)
      break;
    ssize_t r = read(g_mpd.fd, g_mpd.buf + g_mpd.len,
                     sizeof(g_mpd.buf) - 1 - g_mpd.len);
    if (r < 0) {
      if (errno == EINTR)
        continue;
      if (errno != EAGAIN && errno != EWOULDBLOCK) {
        bool was = mpd_connected();
        mpd_close();
        changed |= was;
      }
      break;
    }
    if (r == 0) {
      bool was = mpd_connected();
      mpd_close();
      changed |= was;
      break;
    }
    g_mpd.len += (size_t)r;
    g_mpd.buf[g_mpd.len] = '\0';
    char *start = g_mpd.buf, *nl;
    while (g_mpd.fd >= 0 && (nl = strchr(start, '\n'))) {
      *nl = '\0';
      bool was = mpd_connected();
      changed |= mpd_line(start, c);
      changed |= was && !mpd_connected();
      start = nl + 1;
    }
    if (g_mpd.fd < 0)
      break;
    g_mpd.len = (size_t)(g_mpd.buf + g_mpd.len - start);
    memmove(g_mpd.buf, start, g_mpd.len);
    if (g_mpd.len >= sizeof(g_mpd.buf) - 1) // runaway line: resync
      g_mpd.len = 0;
  }
  return changed;
}

// Does any playing format show {elapsedTime}?
static bool mpd_wants_elapsed(const MangoConfig *c) {
  if (strstr(c->mpd_format, "{elapsedTime"))
    return true;
  if (strstr(c->mpd_format_paused, "{elapsedTime"))
    return true;
  for (int i = 0; i < c->alt_count && i < MANGOBAR_MAX_ALTS; i++)
    if (!strcmp(c->alts[i].module, "mpd") &&
        strstr(c->alts[i].fmt, "{elapsedTime"))
      return true;
  return false;
}

// The bar that shows the module may use any profile (per-output configs), not
// just the first one, so look at all of them.
static bool mpd_wants_elapsed_any(void) {
  // Whatever got drawn recently is the truth, whichever profile, alt format or
  // config key it came from.
  if (g_mpd.elapsed_used_at && now_ms() - g_mpd.elapsed_used_at < 3000)
    return true;
  for (size_t i = 0; i < g_config_set.count; i++)
    if (mpd_wants_elapsed(&g_config_set.profiles[i].config))
      return true;
  return false;
}

static double mpd_elapsed_now(void) {
  double e = g_mpd.d.elapsed;
  if (g_mpd.d.state == MPD_PLAY)
    e += (double)(now_ms() - g_mpd.elapsed_at) / 1000.0;
  if (g_mpd.d.duration > 0 && e > g_mpd.d.duration)
    e = g_mpd.d.duration;
  return e;
}

// Called every loop turn: open / close / reconnect the connection and tell
// whether the elapsed-time text moved to a new second. True = redraw.
static bool mpd_tick(void) {
  const MangoConfig *c = &g_config_set.profiles[0].config;
  if (!(g_used & USE_MPD)) {
    if (g_mpd.fd >= 0)
      mpd_close();
    g_mpd.logged = false;
    return false;
  }
  if (g_mpd.fd >= 0) {
    char t[sizeof(g_mpd.target)], pw[sizeof(g_mpd.pw)];
    int port;
    mpd_resolve_target(c, t, sizeof(t), &port, pw, sizeof(pw));
    if (strcmp(t, g_mpd.target) || port != g_mpd.port || strcmp(pw, g_mpd.pw)) {
      mpd_close(); // server settings changed: reconnect right away
      g_mpd.retry_at = 0;
      return true;
    }
    // A handshake that stalls (half-dead TCP, wrong service) is abandoned.
    if (g_mpd.phase != MP_IDLE && c->mpd_connect_timeout > 0 &&
        now_ms() - g_mpd.phase_at >= (uint64_t)c->mpd_connect_timeout * 1000) {
      bool was = mpd_connected();
      mpd_close_why("timed out waiting for the server", false);
      return was;
    }
  }
  if (g_mpd.fd < 0 && now_ms() >= g_mpd.retry_at) {
    mpd_connect(c);
    return false;
  }
  if (g_mpd.phase == MP_IDLE && g_mpd.d.state == MPD_PLAY &&
      mpd_wants_elapsed_any() && now_ms() >= g_mpd.resync_at) {
    // "noidle" ends the pending idle with a bare OK, which mpd_line()
    // already answers with a fresh status query. If an event raced us and
    // idle has already ended, MPD ignores the stray noidle.
    g_mpd.resync_at = now_ms() + mpd_resync_ms();
    mpd_send("noidle\n");
  }
  if (mpd_connected() && g_mpd.d.state == MPD_PLAY && mpd_wants_elapsed_any()) {
    long s = (long)mpd_elapsed_now();
    if (s != g_mpd.drawn_sec) {
      g_mpd.drawn_sec = s;
      if (mpd_debug())
        fprintf(stderr, "[mpd] tick: now showing %lds, redraw requested\n", s);
      return true;
    }
  }
  return false;
}

// ms until the next thing the MPD module needs the loop for (cap for poll).
static int mpd_timeout_ms(void) {
  if (!(g_used & USE_MPD))
    return 60000;
  if (g_mpd.fd < 0) {
    uint64_t n = now_ms();
    return g_mpd.retry_at > n ? (int)(g_mpd.retry_at - n) + 1 : 0;
  }
  int t = 60000;
  const MangoConfig *c = &g_config_set.profiles[0].config;
  if (g_mpd.phase != MP_IDLE && c->mpd_connect_timeout > 0) {
    uint64_t n = now_ms(), dl = g_mpd.phase_at +
                                (uint64_t)c->mpd_connect_timeout * 1000;
    t = dl > n ? (int)(dl - n) + 1 : 0;
  }
  if (mpd_connected() && g_mpd.d.state == MPD_PLAY && mpd_wants_elapsed_any()) {
    double e = mpd_elapsed_now();
    int te = (int)((1.0 - (e - (long)e)) * 1000.0) + 1;
    if (te < t)
      t = te;
    if (g_mpd.phase == MP_IDLE) {
      uint64_t n = now_ms();
      int tr = g_mpd.resync_at > n ? (int)(g_mpd.resync_at - n) + 1 : 0;
      if (tr < t)
        t = tr;
    }
  }
  return t;
}

static const char *mpd_state_name(void) {
  if (!mpd_connected())
    return "disconnected";
  return g_mpd.d.state == MPD_PLAY    ? "playing"
         : g_mpd.d.state == MPD_PAUSE ? "paused"
                                      : "stopped";
}

// Format to use for the module (tooltip = false) or its tooltip. `base` is
// the playing format (or the tooltip-format) already chosen by the caller; a
// state without its own format uses `base`. An empty result shows nothing.
static const char *mpd_pick_format(const MangoConfig *c, const char *base,
                                   bool tooltip) {
  const char *s = "";
  if (!mpd_connected())
    s = tooltip ? c->mpd_tooltip_disconnected : c->mpd_format_disconnected;
  else if (g_mpd.d.state == MPD_STOP)
    s = tooltip ? c->mpd_tooltip_stopped : c->mpd_format_stopped;
  else if (g_mpd.d.state == MPD_PAUSE)
    s = tooltip ? c->mpd_tooltip_paused : c->mpd_format_paused;
  return s[0] ? s : base;
}

static const char *mpd_toggle_icon(const MangoConfig *c, int which, int v) {
  const MpdToggleIcons *t = &c->mpd_toggle[which];
  if (v == 2 && t->oneshot[0])
    return t->oneshot;
  return v ? t->on : t->off;
}

static void mpd_put(char *out, size_t n, size_t *o, const char *s) {
  size_t l = strlen(s);
  if (l > n - 1 - *o) {
    l = n - 1 - *o;
    while (l > 0 && ((unsigned char)s[l] & 0xC0) == 0x80)
      l--; // do not cut a UTF-8 character in half
  }
  memcpy(out + *o, s, l);
  *o += l;
}

// Expand the {placeholders} of `fmt`. Disconnected: all empty. Stopped: only
// the option icons. {elapsedTime[:%M:%S]} / {totalTime[:...]} take a
// strftime spec (default %H:%M:%S).
static void mpd_render(const MangoConfig *c, const char *fmt, char *out,
                       size_t n) {
  size_t o = 0;
  bool conn = mpd_connected();
  bool song = conn && g_mpd.d.state != MPD_STOP;
  const MpdData *d = &g_mpd.d;
  const char *p = fmt ? fmt : "";
  while (*p && o + 1 < n) {
    if (*p != '{') {
      out[o++] = *p++;
      continue;
    }
    const char *e = strchr(p, '}');
    if (!e) {
      out[o++] = *p++;
      continue;
    }
    char key[32] = "", spec[64] = "";
    const char *colon = memchr(p + 1, ':', (size_t)(e - p - 1));
    size_t kl = (size_t)((colon ? colon : e) - (p + 1));
    if (kl >= sizeof(key))
      kl = sizeof(key) - 1;
    memcpy(key, p + 1, kl);
    key[kl] = '\0';
    if (colon)
      snprintf(spec, sizeof(spec), "%.*s", (int)(e - colon - 1), colon + 1);
    char tmp[300] = "";
    const char *v = NULL;
    const char *unk = c->mpd_unknown_tag;
#define TAG(s) ((s)[0] ? (s) : unk)
    if (!strcmp(key, "consumeIcon"))
      v = conn ? mpd_toggle_icon(c, 0, d->consume) : "";
    else if (!strcmp(key, "randomIcon"))
      v = conn ? mpd_toggle_icon(c, 1, d->random) : "";
    else if (!strcmp(key, "repeatIcon"))
      v = conn ? mpd_toggle_icon(c, 2, d->repeat) : "";
    else if (!strcmp(key, "singleIcon"))
      v = conn ? mpd_toggle_icon(c, 3, d->single) : "";
    else if (!strcmp(key, "stateIcon"))
      v = !conn                  ? c->mpd_state_disconnected
          : d->state == MPD_PLAY  ? c->mpd_state_playing
          : d->state == MPD_PAUSE ? c->mpd_state_paused
                                  : c->mpd_state_stopped;
    else if (!strcmp(key, "artist"))
      v = song ? TAG(d->artist) : "";
    else if (!strcmp(key, "albumArtist"))
      v = song ? TAG(d->album_artist) : "";
    else if (!strcmp(key, "album"))
      v = song ? TAG(d->album) : "";
    else if (!strcmp(key, "title"))
      v = song ? TAG(d->title) : "";
    else if (!strcmp(key, "date"))
      v = song ? TAG(d->date) : "";
    else if (!strcmp(key, "uri"))
      v = song ? d->uri : "";
    else if (!strcmp(key, "filename")) {
      const char *sl = strrchr(d->uri, '/');
      v = song ? (sl ? sl + 1 : d->uri) : "";
    } else if (!strcmp(key, "volume")) {
      if (song && d->volume >= 0)
        snprintf(tmp, sizeof(tmp), "%d", d->volume);
      v = tmp;
    } else if (!strcmp(key, "songPosition")) {
      if (song && d->song >= 0)
        snprintf(tmp, sizeof(tmp), "%d", d->song + 1);
      v = tmp;
    } else if (!strcmp(key, "queueLength")) {
      if (song)
        snprintf(tmp, sizeof(tmp), "%d", d->queue_len);
      v = tmp;
    } else if (!strcmp(key, "elapsedTime") || !strcmp(key, "totalTime")) {
      if (song) {
        if (key[0] == 'e')
          g_mpd.elapsed_used_at = now_ms();
        double secs = key[0] == 'e' ? mpd_elapsed_now() : d->duration;
        time_t t = (time_t)(secs < 0 ? 0 : secs);
        struct tm tmv;
        gmtime_r(&t, &tmv);
        const char *sf = spec[0] ? spec : "%H:%M:%S";
        if (strftime(tmp, sizeof(tmp), sf, &tmv) == 0)
          tmp[0] = '\0';
      }
      v = tmp;
    }
#undef TAG
    if (!v) { // not ours: keep the text as written
      out[o++] = *p++;
      continue;
    }
    if (!*v)
      while (o > 0 && out[o - 1] == ' ')
        o--;
    mpd_put(out, n, &o, v);
    p = e + 1;
  }
  out[o] = '\0';
}
