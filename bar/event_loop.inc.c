// Rotate bars whose period elapsed. Returns ms until the next one, or -1.
static int layout_auto_tick(void) {
  int next = -1;
  uint64_t now = now_ms();
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->configured || !b->profile)
      continue;
    const MangoConfig *c = &b->profile->config;
    int period = c->rotate_interval_ms;
    if (period <= 0 || c->layout_count <= 0) {
      b->layout_due_ms = 0;
      continue;
    }
    // Never swap content under an open menu; hovering pauses by default.
    bool paused = popup.open || (c->rotate_hover_pause && pointer_bar == b);
    int wait = period;
    if (paused || !b->layout_due_ms) {
      b->layout_due_ms = now + period;
    } else if (now >= b->layout_due_ms) {
      layout_switch(b, "next");
      b->layout_due_ms = now + period;
      wait = 0; // draw right away
    } else {
      wait = (int)(b->layout_due_ms - now);
    }
    if (next < 0 || wait < next)
      next = wait;
  }
  return next;
}

static void event_loop() {
  int wl_fd = wl_display_get_fd(display);
  bool trim_pending = false;
  panel_netlink_open();
  while (running) {
    sync_used_modules();
    int tray_fd = tray ? tray_get_fd(tray) : -1;
    struct pollfd fds[21 + CUSTOM_JOBS_MAX];
    int bat_idx = -1;
    int nfds = 0, ipc_idx = -1, tray_idx = -1, wpa_idx = -1, udev_idx = -1;
    int signal_idx = -1, reload_idx = -1, mpd_idx = -1, panel_idx = -1, connect_idx = -1, scan_idx = -1, mon_idx = -1, qr_idx = -1, secret_idx = -1, vpn_idx = -1, info_idx = -1, bt_idx = -1, bt_job_idx = -1, bt_scan_idx = -1, net_idx = -1;
    fds[nfds++] =
        (struct pollfd){.fd = wl_fd, .events = POLLIN | POLLERR | POLLHUP};
    if (signal_fd >= 0) {
      signal_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = signal_fd, .events = POLLIN};
    }
    if (ipc_fd >= 0) {
      ipc_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = ipc_fd, .events = POLLIN};
    }
    if (tray_fd >= 0) {
      tray_idx = nfds;
      short tev = tray_get_events(tray);
      fds[nfds++] = (struct pollfd){.fd = tray_fd,
                                    .events = (short)(POLLIN | tev)};
    }
    if (wpa_event_fd >= 0) {
      wpa_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = wpa_event_fd, .events = POLLIN};
    }
    if (g_udev_fd >= 0) {
      udev_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = g_udev_fd, .events = POLLIN};
    }
    if (g_used & USE_BATTERY) {
      int bfd = battery_bus_prepare();
      if (bfd >= 0) {
        bat_idx = nfds;
        fds[nfds++] = (struct pollfd){.fd = bfd, .events = POLLIN};
      }
    }
    if (g_mpd.fd >= 0) {
      mpd_idx = nfds;
      fds[nfds++] = (struct pollfd){
          .fd = g_mpd.fd,
          .events = (short)(g_mpd.phase == MP_CONNECTING ? POLLOUT : POLLIN)};
    }
    if (g_reload_fd >= 0) {
      reload_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = g_reload_fd, .events = POLLIN};
    }
    if (panel.fd >= 0) {
      panel_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.fd, .events = POLLIN};
    }
    if (panel.cfd >= 0) {
      connect_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.cfd, .events = POLLIN};
    }
    if (panel.vfd >= 0) {
      vpn_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.vfd, .events = POLLIN};
    }
    if (panel.ifd >= 0) {
      info_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.ifd, .events = POLLIN};
    }
    if (bt.fd >= 0) {
      bt_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = bt.fd, .events = POLLIN};
    }
    if (bt.job_fd >= 0) {
      bt_job_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = bt.job_fd, .events = POLLIN};
    }
    if (bt.scan_fd >= 0) {
      bt_scan_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = bt.scan_fd, .events = POLLIN};
    }
    if (panel.qfd >= 0) {
      qr_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.qfd, .events = POLLIN};
    }
    if (panel.pwfd >= 0) {
      secret_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.pwfd, .events = POLLIN};
    }
    if (panel.sfd >= 0) {
      scan_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.sfd, .events = POLLIN};
    }
    if (panel.mfd >= 0) {
      mon_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = panel.mfd, .events = POLLIN};
    }
    if (g_netlink_fd >= 0) {
      net_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = g_netlink_fd, .events = POLLIN};
    }
    nfds = custom_jobs_pollfds(fds, nfds);
    // Short timeout while refreshing or the menu is open.
    int timeout =
        poll_timeout_ms(&g_config_set.profiles[0].config, trim_pending);
    cap_ms(&timeout, mpd_timeout_ms());
    cap_ms(&timeout, panel_net_timeout());
    if (panel.open)
      cap_ms(&timeout, panel.spin_ms[0] || panel.spin_ms[1] || panel.slide_ms ? 16 : panel.dirty_ms ? 100 : 500);
    int layout_ms = layout_auto_tick();
    if (layout_ms >= 0) // -1: no auto-rotation; poll() would block on it
      cap_ms(&timeout, layout_ms);
    if (sys_refresh)
      timeout = 100;
    else {
      uint64_t tn = now_ms();
      // Exact deadlines instead of a 50 ms poll while a popup is open.
      if (popup.pending_id[0]) {
        uint64_t due = popup.pending_ms + 300;
        int w = due > tn ? (int)(due - tn) + 1 : 0;
        if (w < timeout)
          timeout = w;
      }
      {
        int w = menu_hover_wait_ms();
        if (w >= 0 && w < timeout)
          timeout = w;
      }
      {
        int w = popup.open ? -1 : hover_text_wait_ms(pointer_bar);
        if (w >= 0 && w < timeout)
          timeout = w;
      }
      if (tooltip_pending()) {
        uint64_t due = tip.since + TOOLTIP_DELAY_MS;
        int w = due > tn ? (int)(due - tn) + 1 : 0;
        if (w < timeout)
          timeout = w;
      }
      if (g_reload_at) {
        int w = g_reload_at > tn ? (int)(g_reload_at - tn) + 1 : 0;
        if (w < timeout)
          timeout = w;
      }
    }
    {
      Bar *wb;
      wl_list_for_each(wb, &bar_list, link) if (wb->commit_pending) {
        if (timeout > 100) // normally woken by the buffer release event
          timeout = 100;
        break;
      }
      // ~60 fps while a transition or animation is running.
      // (paced by frame callbacks when one is outstanding)
      wl_list_for_each(wb, &bar_list, link) if (wb->anim.running && !wb->frame_cb) {
        // sleep only for what is left of this 16ms frame slot
        uint64_t el = now_ms() - wb->anim_drawn_ms;
        int w = el >= 16 ? 0 : (int)(16 - el);
        if (timeout > w)
          timeout = w;
        break;
      }
    }

    // Canonical libwayland read pattern: prepare, poll, read, dispatch.
    // Exit only when the compositor socket is gone (POLLHUP/POLLERR or a
    // failed read), not when a layer surface is closed (e.g. TTY switch).
    int prep = wl_display_prepare_read(display);
    if (prep != 0) {
      if (wl_display_dispatch_pending(display) < 0) {
        IPC_LOG("[wl] dispatch failed, exiting\n");
        break;
      }
    } else {
      if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(display);
        IPC_LOG("[wl] flush failed errno=%d, exiting\n", errno);
        break;
      }
      int ret = poll(fds, (nfds_t)nfds, timeout);
      if (ret < 0) {
        if (errno == EINTR) {
          wl_display_cancel_read(display);
          continue;
        }
        break;
      }
      if (fds[0].revents & (POLLERR | POLLHUP)) {
        wl_display_cancel_read(display);
        IPC_LOG("[wl] compositor exited, exiting\n");
        break;
      }
      if (fds[0].revents & POLLIN) {
        if (wl_display_read_events(display) < 0) {
          IPC_LOG("[wl] read failed, exiting\n");
          break;
        }
        if (wl_display_dispatch_pending(display) < 0) {
          IPC_LOG("[wl] dispatch failed, exiting\n");
          break;
        }
      } else {
        wl_display_cancel_read(display);
      }
    }
    if (signal_idx >= 0 && (fds[signal_idx].revents & POLLIN)) {
      uint64_t v;
      while (read(signal_fd, &v, sizeof(v)) > 0)
        ;
    }
    if (g_layout_sig) {
      g_layout_sig = 0;
      Bar *fb;
      wl_list_for_each(fb, &bar_list, link) layout_switch(fb, "next");
    }
    if (g_reload_sig) {
      g_reload_sig = 0;
      g_reload_pend = RELOAD_CONFIG | RELOAD_STYLE;
      g_reload_at = now_ms();
    }
    if (reload_idx >= 0 && (fds[reload_idx].revents & POLLIN))
      reload_read_events();
    if (ipc_idx >= 0 && (fds[ipc_idx].revents & POLLIN)) {
      ssize_t n = read(ipc_fd, ipc_buf + ipc_buf_len,
                       sizeof(ipc_buf) - ipc_buf_len - 1);
      if (n > 0) {
        ipc_buf_len += n;
        ipc_buf[ipc_buf_len] = '\0';
        IPC_LOG("[ipc] read n=%zd buflen=%zu\n", n, ipc_buf_len);
        process_ipc_data();
      } else if (n == 0 || (n < 0 && errno != EAGAIN)) {
        IPC_LOG("[ipc] read EOF/ERR n=%zd errno=%d, closing fd\n", n, errno);
        close(ipc_fd);
        ipc_fd = -1;
        ipc_buf_len = 0;
      }
    }
    if (tray_idx >= 0 && (fds[tray_idx].revents & (POLLIN | POLLOUT))) {
      tray_dispatch(tray);
    }
    if (wpa_idx >= 0 && (fds[wpa_idx].revents & POLLIN)) {
      uint64_t v;
      while (read(wpa_event_fd, &v, sizeof(v)) > 0)
        ;
    }
    if (udev_idx >= 0 && (fds[udev_idx].revents & POLLIN))
      udev_dispatch();
    if (bat_idx >= 0 && (fds[bat_idx].revents & POLLIN) &&
        battery_bus_drain())
      last_batt_sec = 0; // refresh the battery now
    {
      bool mpd_dirty = false;
      if (mpd_idx >= 0 && (fds[mpd_idx].revents & (POLLIN | POLLOUT | POLLERR | POLLHUP)))
        mpd_dirty = mpd_dispatch();
      if (mpd_tick())
        mpd_dirty = true;
      if (mpd_dirty) {
        Bar *b;
        wl_list_for_each(b, &bar_list, link) b->redraw = true;
      }
    }
    if (panel_idx >= 0 && panel.fd >= 0 &&
        (fds[panel_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_read();
    if (connect_idx >= 0 && panel.cfd >= 0 &&
        (fds[connect_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_connect_read();
    if (vpn_idx >= 0 && panel.vfd >= 0 &&
        (fds[vpn_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_vpn_read();
    if (info_idx >= 0 && panel.ifd >= 0 &&
        (fds[info_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_info_read();
    if (bt_idx >= 0 && bt.fd >= 0 &&
        (fds[bt_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_bt_read();
    if (bt_job_idx >= 0 && bt.job_fd >= 0 &&
        (fds[bt_job_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_bt_job_read();
    if (bt_scan_idx >= 0 && bt.scan_fd >= 0 &&
        (fds[bt_scan_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_bt_scan_read();
    if (qr_idx >= 0 && panel.qfd >= 0 &&
        (fds[qr_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_qr_read();
    if (secret_idx >= 0 && panel.pwfd >= 0 &&
        (fds[secret_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_secret_read();
    if (scan_idx >= 0 && panel.sfd >= 0 &&
        (fds[scan_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_scan_read();
    if (mon_idx >= 0 && panel.mfd >= 0 &&
        (fds[mon_idx].revents & (POLLIN | POLLHUP | POLLERR)))
      panel_monitor_read();
    if (net_idx >= 0 && (fds[net_idx].revents & (POLLIN | POLLERR)))
      panel_netlink_read();
    panel_tick();
    panel_info_tick();
    reload_tick();
    if (sys_refresh) {
      sys_refresh = false;
      update_system_info();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (atomic_exchange(&wpa_dirty, false)) {
      update_wireplumber();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (brightness_dirty) {
      brightness_dirty = false;
      update_brightness();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (update_custom_modules()) {
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    time_t sec = wall_sec();
    // Auto-reconnect the watch connection if it drops
    static time_t last_reconnect;
    if (ipc_fd < 0 && sec - last_reconnect >= g_ipc_retry_s) {
      last_reconnect = sec;
      IPC_LOG("[ipc] reconnecting...\n");
      ipc_connect();
      if (ipc_fd >= 0) {
        ipc_subscribe();
        g_ipc_retry_s = 2;
      } else if (g_ipc_retry_s < 30) {
        g_ipc_retry_s *= 2; // back off while the compositor has no IPC
      }
    }
    {
      const MangoConfig *poll_cfg = &g_config_set.profiles[0].config;
      bool sys_changed = false;
      // Event-driven fallbacks (backlight, volume), the clock and battery keep
      // refreshing on the global sys-interval.
      if ((g_used & (USE_BACKLIGHT | USE_VOLUME)) &&
          sec - last_slow_sec >= effective_interval(0)) {
        last_slow_sec = tick_grid(sec, effective_interval(0));
        update_brightness();
        update_wireplumber();
        sys_changed = true;
      }
      if ((g_used & USE_BATTERY) &&
          sec - last_batt_sec >= effective_interval(0)) {
        last_batt_sec = tick_grid(sec, effective_interval(0));
        update_battery();
        sys_changed = true;
      }
      if (g_used & USE_CLOCK) {
        bool due = clock_unit() == 1
                       ? sec - last_clock_sec >= effective_interval(0)
                       : sec / 60 != last_clock_sec / 60;
        if (due) {
          last_clock_sec = clock_unit() == 1
                               ? tick_grid(sec, effective_interval(0))
                               : sec;
          update_clock();
          sys_changed = true;
        }
      }
      // Polled modules honor their own interval when configured.
      if ((g_used & USE_CPU) &&
          sec - last_cpu_sec >= effective_interval(poll_cfg->cpu_interval)) {
        last_cpu_sec = tick_grid(sec, effective_interval(poll_cfg->cpu_interval));
        update_cpu();
        sys_changed = true;
      }
      if ((g_used & USE_MEM) &&
          sec - last_mem_sec >= effective_interval(poll_cfg->mem_interval)) {
        last_mem_sec = tick_grid(sec, effective_interval(poll_cfg->mem_interval));
        update_mem();
        sys_changed = true;
      }
      if ((g_used & USE_NET) &&
          sec - last_net_sec >= net_interval_sec(poll_cfg)) {
        last_net_sec = tick_grid(sec, net_interval_sec(poll_cfg));
        update_network();
        sys_changed = true;
      }
      if (sys_changed) {
        Bar *b;
        wl_list_for_each(b, &bar_list, link) {
          uint64_t h = bar_poll_hash(b, b->profile ? &b->profile->config
                                                   : poll_cfg);
          if (h != b->poll_hash) {
            b->poll_hash = h;
            b->redraw = true;
          }
        }
      }
    }
    // Periodically refresh the tray to rediscover items
    if (tray && sec - last_tray_refresh >= TRAY_REFRESH_S) {
      last_tray_refresh = sec;
      tray_refresh(tray);
    }
    // Auto-open submenus on hover
    menu_hover_tick();
    tooltip_tick();
    if (pointer_bar && !popup.open)
      hover_text_tick(pointer_bar, pointer_x);
    {
      // Keep an open tooltip live (clock seconds, cpu, network speed...)
      uint64_t tn = now_ms();
      if (tip.surface && tip.shown && pointer_bar && pointer_bar == tip.bar &&
          !popup.open && tn - g_last_tip_ms >= 1000) {
        g_last_tip_ms = tn;
        tooltip_motion(pointer_bar, pointer_x);
      }
    }
    shm_cache_trim(now_ms());
    trim_pending = idle_trim(now_ms());
    // Retry opening the tray menu when its property wasn't ready
    if (popup.pending_id[0] && now_ms() - popup.pending_ms >= 300) {
      MangobarTrayItem *pi = find_tray_item(popup.pending_id);
      Bar *pb = popup.pending_bar;
      int px = popup.pending_x, py = popup.pending_y;
      popup.pending_id[0] = '\0';
      popup.pending_bar = NULL;
      if (pi && pb && tray_item_has_menu(pi))
        menu_open(pb, pi, px, py);
    }
    static time_t last_tick;
    if (sec - last_tick >= 5) {
      last_tick = sec;
      Bar *bt;
      wl_list_for_each(bt, &bar_list, link)
          IPC_LOG("[tick] %s ipc_fd=%d redraw=%d\n", bt->name, ipc_fd,
                  bt->redraw);
    }
    Bar *b;
    wl_list_for_each(b, &bar_list, link) {
      if (b->anim.running && !b->frame_cb && now_ms() - b->anim_drawn_ms >= 16)
        b->redraw = true;
      if (b->redraw && b->configured) {
        b->redraw = false;
        draw_bar(b);
      }
    }
  }
}
