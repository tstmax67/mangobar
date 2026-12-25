#define _GNU_SOURCE
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <sys/socket.h>
#include <cairo/cairo.h>
#include <cjson/cJSON.h>
#include <curl/curl.h>
#include <qrencode.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <math.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pango/pango.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-font.h>
#include <pango/pangofc-fontmap.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <getopt.h>
#include <locale.h>
#include "input-event-codes.h"
#include <linux/wireless.h>
#include <libudev.h>
#include <pixman.h>
#include <poll.h>
#include <limits.h>
#include <sys/inotify.h>
#ifdef __GLIBC__
#include <malloc.h>
#include <spawn.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#endif
#include <pthread.h>
// libwireplumber's module.h has a stray ';' after G_DECLARE_FINAL_TYPE, which
// -Wpedantic reports; it is not ours to fix.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <wp/wp.h>
#pragma GCC diagnostic pop
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-util.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbregistry.h>

#include "cursor-shape-v1-protocol.h"
#include "menu.h"
#include "defaults.h"
#include "rtconfig.h"
#include "style.h"
#include "anim.h"
#include "tray.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
#include "xdg-shell-protocol.h"

#ifndef MANGOBAR_VERSION
#define MANGOBAR_VERSION "unknown"
#endif

// The implementation is split across bar/*.inc.c. These are not separate
// translation units: they are included here, in this order, so static linkage
// and inlining work as in a single file. Don't add them to meson.build.
#include "bar/common.inc.c" // usage, default colors, UTF-8, colors, borders

#include "bar/module_style.inc.c" // module styles and match()

#include "bar/format.inc.c" // format strings

#include "bar/state.inc.c" // bar types, globals, shared helpers

#include "bar/draw_text.inc.c" // shm buffers, fonts, text

#include "bar/layout.inc.c" // module layout and painting

#include "bar/mpd.inc.c" // MPD client (idle mode)

#include "bar/entries.inc.c" // module entries

#include "bar/box_match.inc.c" // containers and match() widths

#include "bar/render.inc.c" // drawing the bar

#include "bar/wayland.inc.c" // surfaces, outputs, seat, registry

#include "bar/ipc_actions.inc.c" // IPC and click/scroll actions

#include "bar/menu.inc.c" // tray menu popup

#include "bar/tooltip.inc.c" // tooltips

#include "bar/panel.inc.c" // @panel:wifi

#include "bar/input.inc.c" // pointer and touch

#include "bar/network.inc.c" // backlight and network

#include "bar/wireplumber.inc.c" // audio

#include "bar/system.inc.c" // brightness, battery, CPU, memory, clock

#include "bar/polling.inc.c" // polling, custom modules, memory trim

#include "bar/event_loop.inc.c" // main loop

#include "bar/profiles.inc.c" // style initialization

#include "bar/reload.inc.c" // hot reload

int main(int argc, char **argv) {
  // Let the kernel coalesce nearby timer wakeups (10 ms keeps animation fallback
  // timers accurate enough).
  prctl(PR_SET_TIMERSLACK, 10UL * 1000 * 1000, 0, 0, 0);
#ifdef __GLIBC__
  // One arena (the PipeWire thread would otherwise get its own), and hand big
  // blocks straight back to the OS.
  mallopt(M_ARENA_MAX, 1);
  mallopt(M_MMAP_THRESHOLD, 64 * 1024);
  mallopt(M_TRIM_THRESHOLD, 128 * 1024);
#endif
  // Honor the user's locale for strftime (e.g. Chinese month/day names).
  setlocale(LC_TIME, "");

  // Command-line overrides.
  const char *opt_config = NULL;
  const char *opt_css = NULL;
  int opt;
  while ((opt = getopt(argc, argv, "hvc:s:")) != -1) {
    switch (opt) {
      case 'h':
        print_usage(argv[0]);
        return 0;
      case 'v':
        printf("mangobar %s\n", MANGOBAR_VERSION);
        return 0;
      case 'c':
        opt_config = optarg;
        break;
      case 's':
        opt_css = optarg;
        break;
      default:
        print_usage(argv[0]);
        return 1;
    }
  }

  if (opt_css)
    snprintf(g_opt_css, sizeof(g_opt_css), "%s", opt_css);

  // Load external JSONC config (a single object or a root array of
  // profiles).
  char err[512];
  char cfg_buf[512];
  const char *cfg_file;
  if (opt_config) {
    if (access(opt_config, R_OK) != 0) {
      fprintf(stderr, "mangobar: cannot read config file: %s\n", opt_config);
      return 1;
    }
    cfg_file = opt_config;
  } else {
    cfg_file = mango_config_find_default(cfg_buf, sizeof(cfg_buf));
  }
  if (cfg_file) {
    snprintf(g_cfg_file, sizeof(g_cfg_file), "%s", cfg_file);
    if (mango_config_set_load(&g_config_set, cfg_file, err, sizeof(err)) != 0) {
      fprintf(stderr, "mangobar: config error: %s\n", err);
      return 1;
    }
    fprintf(stderr, "Loaded config: %s\n", cfg_file);
  } else {
    if (mango_config_set_parse(&g_config_set, default_config_jsonc, err,
                               sizeof(err)) != 0) {
      fprintf(stderr, "mangobar: config error: %s\n", err);
      return 1;
    }
    fprintf(stderr, "Using built-in default config\n");
  }

  // Defensive check for an empty configuration set.
  if (g_config_set.count == 0) {
    fprintf(stderr, "mangobar: empty configuration, exiting\n");
    return 0;
  }

  // Global baseline config for shared system sampling (CPU/mem/volume/clock).
  g_cfg_ptr = &g_config_set.profiles[0].config;

  // One profile runtime per config profile.
  g_runtimes = calloc(g_config_set.count, sizeof(ProfileRuntime));
  if (!g_runtimes) {
    fprintf(stderr, "mangobar: out of memory allocating profiles\n");
    return 1;
  }

  // Load the shared CSS style sheet. A single root object keeps its inline
  // css/style path; profile arrays use shared/default CSS.
  style_sheet_init(&g_style_sheet);
  char css_buf[512];
  const char *css_file = NULL;
  MangoConfig *base = &g_config_set.profiles[0].config;
  if (opt_css) {
    if (access(opt_css, R_OK) != 0) {
      fprintf(stderr, "mangobar: cannot read css file: %s\n", opt_css);
      return 1;
    }
    css_file = opt_css;
  } else if (base->css_path[0]) {
    css_file = base->css_path;
  } else if (style_find_default_path(css_buf, sizeof(css_buf)) == 0) {
    css_file = css_buf;
  }
  // The built-in stylesheet is always the base; a user file only overrides it
  style_sheet_parse(&g_style_sheet, default_style_css);
  if (css_file) {
    style_sheet_load_over(&g_style_sheet, css_file);
  } else {
    fprintf(stderr, "Using built-in default CSS\n");
  }

  // The font is shared across outputs; fall back to the first profile's font.
  font_spec_from_config(base->font, g_cfg_font, sizeof(g_cfg_font));
  snprintf(g_font_base, sizeof(g_font_base), "%s",
           style_font_string(&g_style_sheet, g_cfg_font));
  font = bar_font_load(g_font_base);
  if (!font) {
    // Fall back to the config font if the CSS size / weight fails
    snprintf(g_font_base, sizeof(g_font_base), "%s", g_cfg_font);
    font = bar_font_load(g_font_base);
  }
  if (!font) {
    fprintf(stderr, "Failed to load fonts\n");
    return 1;
  }

  // Resolve styles and geometry for every profile.
  init_runtimes();

  display = wl_display_connect(NULL);
  if (!display)
    return 1;
  wl_list_init(&bar_list);

  struct wl_registry *registry = wl_display_get_registry(display);
  wl_registry_add_listener(registry, &registry_listener, NULL);
  wl_display_roundtrip(display);
  if (!compositor || !shm || !layer_shell || !output_manager)
    return 1;

  if (!cursor_shape_manager) {
    fprintf(stderr,
            "mangobar: compositor does not support cursor-shape-v1\n");
    return 1;
  }

  ipc_connect();
  if (ipc_fd >= 0) {
    wl_display_roundtrip(display);
    ipc_subscribe();
  }
  update_system_info();
  update_custom_modules();
  register_custom_signals();
  reload_init(css_file);
  signal(SIGTERM, exit);
  signal(SIGINT, exit);
  signal(SIGCHLD, SIG_IGN); // reap action command children
  // a dead pipe reader must not kill the bar (handler, so exec resets it)
  signal(SIGPIPE, clip_broken_pipe);

  event_loop();
  panel_close();
  if (popup.open)
    menu_close();
  if (ipc_fd >= 0)
    close(ipc_fd);
  if (tray)
    tray_destroy(tray);
  if (wpa_loop) {
    g_main_loop_quit(wpa_loop);
    if (wpa_thread_started)
      pthread_join(wpa_thread, NULL);
    g_main_loop_unref(wpa_loop);
  }
  if (wpa_ctx)
    g_main_context_unref(wpa_ctx);
  if (wpa_event_fd >= 0)
    close(wpa_event_fd);
  if (signal_fd >= 0)
    close(signal_fd);
  if (g_udev_mon)
    udev_monitor_unref(g_udev_mon);
  if (g_udev)
    udev_unref(g_udev);
  font_cache_reset();
  bar_font_free(font);
  bar_text_fini();
  wl_display_disconnect(display);
  mango_config_set_destroy(&g_config_set);
  free(g_runtimes);
  return 0;
}
