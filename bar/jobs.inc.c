// Background jobs written in C. Included by panel.inc.c.
extern char **environ;

enum { JOB_OUT, JOB_ERR, JOB_BOTH };

// Like timeout(1): run argv, capture output, kill after `secs` (returns 124)
static int job_run(char *const argv[], char *out, size_t cap, int secs, int what) {
  char sink[512];
  size_t len = 0;
  int p[2], st = 0;
  if (out)
    out[0] = '\0';
  if (pipe2(p, O_CLOEXEC) < 0)
    return 127;
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  for (int fd = 1; fd <= 2; fd++) {
    if (what == JOB_BOTH || what == (fd == 1 ? JOB_OUT : JOB_ERR))
      posix_spawn_file_actions_adddup2(&fa, p[1], fd);
    else
      posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", O_WRONLY, 0);
  }
  pid_t pid;
  int err = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  close(p[1]);
  if (err) {
    close(p[0]);
    return 127;
  }
  uint64_t end = now_ms() + (uint64_t)secs * 1000;
  struct pollfd pf = {.fd = p[0], .events = POLLIN};
  bool late = false;
  for (;;) {
    uint64_t now = now_ms();
    if ((late = now >= end))
      break;
    int r = poll(&pf, 1, (int)(end - now));
    if (r < 0 && errno != EINTR)
      break;
    if (r <= 0)
      continue;
    ssize_t n = read(p[0], sink, sizeof(sink));
    if (n <= 0)
      break;
    if (out && len + 1 < cap) {
      size_t k = (size_t)n < cap - 1 - len ? (size_t)n : cap - 1 - len;
      memcpy(out + len, sink, k);
      out[len += k] = '\0';
    }
  }
  close(p[0]);
  pid_t w = 0;
  while (!late && !(w = waitpid(pid, &st, WNOHANG))) {
    late = now_ms() >= end;
    usleep(10000);
  }
  if (late) {
    kill(pid, SIGTERM);
    usleep(200000);
    if (!waitpid(pid, &st, WNOHANG)) {
      kill(pid, SIGKILL);
      waitpid(pid, &st, 0);
    }
    return 124;
  }
  return w == pid && WIFEXITED(st) ? WEXITSTATUS(st) : 127;
}
#define RUN(out, cap, secs, what, ...)                                         \
  job_run((char *[]){"env", "LC_ALL=C", __VA_ARGS__, NULL}, out, cap, secs, what)

static void job_chomp(char *s) {
  size_t n = strlen(s);
  while (n && s[n - 1] == '\n')
    s[--n] = '\0';
}

// Like panel_pipe, but the child runs a C function
static pid_t panel_job_pid; // child of the latest panel_job

static int panel_job(void (*fn)(const char *), const char *arg) {
  int p[2];
  if (pipe2(p, O_CLOEXEC) < 0)
    return -1;
  fflush(stdout); // or the child repeats buffered text into the pipe
  pid_t pid = fork();
  if (pid == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    dup2(p[1], 1);
    close(p[0]);
    fn(arg);
    fflush(stdout);
    _exit(0);
  }
  panel_job_pid = pid;
  close(p[1]);
  if (pid < 0) {
    close(p[0]);
    return -1;
  }
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  return p[0];
}

// ----- network lists -----
static bool job_has(const char *name) {
  const char *p = getenv("PATH");
  while (p && *p) {
    size_t n = strcspn(p, ":");
    char f[512];
    snprintf(f, sizeof(f), "%.*s/%s", (int)n, p, name);
    if (!access(f, X_OK))
      return true;
    p += n + (p[n] == ':');
  }
  return false;
}

static bool job_has_word(const char *s, const char *word) { // grep -iw
  size_t n = strlen(word);
  for (const char *p = s; (p = strcasestr(p, word)); p++)
    if ((p == s || (!isalnum((unsigned char)p[-1]) && p[-1] != '_')) &&
        !isalnum((unsigned char)p[n]) && p[n] != '_')
      return true;
  return false;
}

static void job_fetch(const char *script, bool saved) {
  pid_t pid = fork();
  if (pid == 0) {
    execl("/bin/sh", "sh", "-c", script, (char *)NULL);
    _exit(127);
  }
  if (pid > 0)
    waitpid(pid, NULL, 0);
  char out[8192];
  if (job_has("riseup-vpn"))
    puts(if_nametoindex("tun0")
             ? "ext-riseup:Secure Tunnel:activated:0:Riseup VPN"
             : "ext-riseup:App Open / Connecting::0:Riseup VPN");
  if (job_has("tailscale"))
    printf("ext-tailscale:Mesh VPN:%s:0:Tailscale\n",
           !RUN(out, sizeof(out), 3, JOB_OUT, "tailscale", "status") &&
                   !strstr(out, "Tailscale is stopped")
               ? "activated" : "");
  if (job_has("mullvad")) {
    RUN(out, sizeof(out), 3, JOB_OUT, "mullvad", "status");
    printf("ext-mullvad:WireGuard/OpenVPN:%s:0:Mullvad VPN\n",
           job_has_word(out, "connected") ? "activated" : "");
  }
  if (!saved)
    return;
  puts("@@");
  RUN(out, sizeof(out), 10, JOB_OUT, "nmcli", "-t", "-f", "UUID,TYPE", "connection", "show");
  char *save;
  for (char *l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
    char *t = strchr(l, ':'), ssid[128];
    if (!t || strcmp(t, ":802-11-wireless"))
      continue;
    *t = '\0';
    RUN(ssid, sizeof(ssid), 10, JOB_OUT, "nmcli", "-g", "802-11-wireless.ssid",
        "connection", "show", "uuid", l);
    job_chomp(ssid);
    printf("%s:%s\n", l, ssid);
  }
}

// DNS servers of the first connected Wi-Fi device
static void job_dns(int fd) {
  char out[2048], dev[64] = "", *save;
  RUN(out, sizeof(out), 10, JOB_OUT, "nmcli", "-t", "-f", "DEVICE,TYPE,STATE", "device");
  for (char *l = strtok_r(out, "\n", &save); l && !dev[0]; l = strtok_r(NULL, "\n", &save)) {
    char *t = strchr(l, ':');
    if (t && !strncmp(t, ":wifi:connected", 15))
      snprintf(dev, sizeof(dev), "%.*s", (int)(t - l), l);
  }
  if (!dev[0])
    return;
  RUN(out, sizeof(out), 10, JOB_OUT, "nmcli", "-e", "no", "-t", "-f", "IP4.DNS,IP6.DNS",
      "device", "show", dev);
  for (char *l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
    char *v = strchr(l, ':');
    dprintf(fd, "%s\n", v ? v + 1 : l);
  }
}

// ----- Wi-Fi QR text -----
static void job_get(const char *uuid, const char *key, char *out, size_t cap) {
  RUN(out, cap, 10, JOB_OUT, "nmcli", "-e", "no", "-s", "-g", (char *)key,
      "connection", "show", "uuid", (char *)uuid);
  job_chomp(out);
}

static void job_qr_esc(const char *s) {
  for (; *s; s++) {
    if (strchr("\\;,:\"", *s))
      putchar('\\');
    putchar(*s);
  }
}

static void job_qr(const char *dev) {
  char uuid[64], mgmt[32], ssid[128], pw[128] = "", hidden[8];
  RUN(uuid, sizeof(uuid), 10, JOB_OUT, "nmcli", "-g", "GENERAL.CON-UUID", "device", "show", (char *)dev);
  job_chomp(uuid);
  if (!uuid[0]) {
    puts("ERR Not connected");
    return;
  }
  job_get(uuid, "802-11-wireless.ssid", ssid, sizeof(ssid));
  job_get(uuid, "802-11-wireless-security.key-mgmt", mgmt, sizeof(mgmt));
  const char *t = "nopass", *key = NULL;
  if (!strcmp(mgmt, "wpa-psk") || !strcmp(mgmt, "sae"))
    t = "WPA", key = "802-11-wireless-security.psk";
  else if (!strcmp(mgmt, "none"))
    t = "WEP", key = "802-11-wireless-security.wep-key0";
  else if (mgmt[0] && strcmp(mgmt, "owe")) {
    puts("ERR Enterprise networks cannot be shared");
    return;
  }
  if (key) {
    job_get(uuid, key, pw, sizeof(pw));
    if (!pw[0]) {
      puts("ERR Password is not readable");
      return;
    }
  }
  job_get(uuid, "802-11-wireless.hidden", hidden, sizeof(hidden));
  printf("WIFI:T:%s;S:", t);
  job_qr_esc(ssid);
  printf(";P:");
  job_qr_esc(pw);
  printf(";%s;", strcmp(hidden, "yes") ? "" : "H:true;");
}

// ----- VPN up / down -----
static void job_vpn(const char *id, bool up) {
  char out[1024];
  if (!strcmp(id, "ext-riseup")) {
    if (up) {
      if (fork() == 0) { // detached, like nohup
        setsid();
        signal(SIGHUP, SIG_IGN);
        int null = open("/dev/null", O_RDWR);
        for (int fd = 0; fd <= 2; fd++)
          dup2(null, fd);
        execlp("riseup-vpn", "riseup-vpn", "-n", "-w", "--start-vpn", "on", (char *)NULL);
        _exit(127);
      }
    } else {
      RUN(NULL, 0, 10, JOB_OUT, "pkill", "riseup-vpn");
      sleep(1);
      RUN(NULL, 0, 60, JOB_OUT, "pkexec", "/usr/sbin/bitmask-root", "firewall", "stop");
    }
    puts("OK");
    return;
  }
  const char *app = !strcmp(id, "ext-tailscale") ? "tailscale"
                    : !strcmp(id, "ext-mullvad") ? "mullvad" : NULL;
  if (app) { // 20 s limit for a pending browser login
    const char *verb = !strcmp(app, "mullvad") ? (up ? "connect" : "disconnect")
                                               : (up ? "up" : "down");
    int rc = RUN(out, sizeof(out), 20, JOB_ERR, (char *)app, (char *)verb);
    out[strcspn(out, "\n")] = '\0';
    if (!rc) {
      usleep(500000);
      puts("OK");
    } else if (rc == 124)
      printf("%s %s timed out (waiting for login?)\n", app, verb);
    else
      printf("%s %s: %s\n", app, verb, out);
    return;
  }
  int rc = up ? RUN(out, sizeof(out), 35, JOB_BOTH, "nmcli", "--wait", "30", "connection", "up", "uuid", (char *)id)
              : RUN(out, sizeof(out), 95, JOB_BOTH, "nmcli", "connection", "down", "uuid", (char *)id);
  if (!rc) {
    puts("OK");
    return;
  }
  char *e = out;
  while (e && strncmp(e, "Error", 5))
    e = (e = strchr(e, '\n')) ? e + 1 : NULL;
  if (e)
    printf("%.*s\n", (int)strcspn(e, "\n"), e);
  else
    puts(up ? "Connection failed" : "Disconnect failed");
}
static void job_vpn_up(const char *id) { job_vpn(id, true); }
static void job_vpn_down(const char *id) { job_vpn(id, false); }
