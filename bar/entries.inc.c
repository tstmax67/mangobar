// Group spacers take space only; the begin spacer later spans the group.
static EntryGeom layout_group_entry(const ModuleEntry *e, uint32_t x) {
  return (EntryGeom){.x0 = x, .x1 = x, .x2 = x, .end = x + e->grp_w,
                     .paint = x};
}

static uint32_t module_entry_width(const ModuleEntry *e);

// Size the tag group around its buttons: group margin + padding on each side,
// plus whatever a fixed width / min-width asks for on top (split evenly into
// the two spacers). The begin spacer's `width` ends up as the group's total
// outer width.
static void group_fit(ModuleEntry *beg, ModuleEntry *end,
                      const ModuleStyle *gs) {
  uint32_t lead = (uint32_t)(gs->margin_l + module_inset_l(gs));
  uint32_t trail = (uint32_t)(gs->margin_r + module_inset_r(gs));
  uint32_t bw = beg->grp_bw, total = lead + bw + trail;
  uint32_t cw = gs->width > 0 ? (uint32_t)gs->width : bw;
  if ((int)cw < gs->min_width)
    cw = (uint32_t)gs->min_width;
  uint32_t extra = cw > bw ? cw - bw : 0;
  beg->grp_cw = bw + extra;
  beg->grp_w = lead + extra / 2;
  beg->width = total + extra; // part of the raster cache key
  end->grp_w = trail + extra - extra / 2;
}

// The tag buttons (inside the group spacers when #workspaces has rules).
// Returns the number of entries added to `ents`.
static int append_tag_entries(const Bar *bar, ModuleEntry *ents, int max) {
  int n = 0;
  bool grp = g_rt->ws_group && max - n >= 3;
  int first = n;
  if (grp)
    ents[n++] = (ModuleEntry){.text = "", .st = &g_rt->st_workspaces,
                              .module = "workspaces", .tag = -1, .grp = 1};
  int lim = grp ? max - 1 : max;
  for (int i = 0; i < bar->tag_count && n < lim; i++) {
    if (g_cfg.only_occupied && !(bar->ctags & (1 << i)) &&
        !(bar->atags & (1 << i)) && !(g_cfg.pinned_tags & (1 << i)))
      continue;
    ModuleStyle *st;
    int si; // index into st_tags / st_tag_state_hover_css
    if (bar->urg & (1 << i))
      si = 2;
    else if (bar->mtags & (1 << i))
      si = 0;
    else if (bar->ctags & (1 << i))
      si = 1;
    else
      si = 3;
    st = &g_rt->st_tags[si];
    if (bar->hover_tag == i) {
      g_rt->st_tags_hover_scratch = *st;
      // Order: state:hover > #tags:hover > state > #tags
      Style hs = g_rt->st_tag_hover_css;
      apply_css_resolved(&g_rt->st_tags_hover_scratch, hs);
      // "#tags.active:hover" etc. refine the plain "#tags:hover"
      apply_css_resolved(&g_rt->st_tags_hover_scratch,
                         g_rt->st_tag_state_hover_css[si]);
      match_refresh(&g_rt->st_tags_hover_scratch);
      st = &g_rt->st_tags_hover_scratch;
    }
    ents[n++] = (ModuleEntry){.text = g_cfg.tag_names[i], .st = st,
                              .module = "tags", .tag = i};
  }
  if (grp) {
    if (n == first + 1) {
      n = first; // no visible tags: no group box
    } else {
      uint32_t bw = 0;
      for (int k = first + 1; k < n; k++)
        bw += module_entry_width(&ents[k]);
      ents[first].grp_bw = bw;
      ents[n] = (ModuleEntry){.text = "", .st = &g_rt->st_workspaces,
                              .module = "workspaces", .tag = -1,
                              .grp = 2};
      group_fit(&ents[first], &ents[n], &g_rt->st_workspaces);
      n++;
    }
  }
  return n;
}

// Fill entries for one module id; returns the number of entries added.
static int append_module_entries(Bar *bar, int id, ModuleEntry *ents, int max,
                                 char (*texts)[256], char (*names)[96],
                                 int *text_n, int *name_n) {
  int n = 0;
  char *dst;
  const struct tm *tm = cached_tm();

  // Custom modules use ids M_CUSTOM + index, so they can't be matched by a
  // single switch case; handle them before the fixed-module switch.
  if (id >= M_CUSTOM && id < M_CUSTOM + MANGOBAR_MAX_CUSTOM) {
    int ci = id - M_CUSTOM;
    if (!custom_module_text(bar, ci, texts[(*text_n)], 256,
                            names[(*name_n)], 96))
      return 0;
    if (texts[(*text_n)][0] == '\0')
      return 0;
    ModuleEntry *me = &ents[n++];
    *me = (ModuleEntry){.text = texts[(*text_n)++],
                        .st = &g_rt->st_custom[ci],
                        .module = names[(*name_n)++],
                        .tag = -1};
    int ml = module_max_length(me->module);
    if (ml > 0)
      truncate_text_to_width((char *)me->text, me->text, 256, (uint32_t)ml,
                             me->st->font_weight);
    return n;
  }

  // Battery instances use ids M_BATTERY + index into g_cfg.batteries, so
  // "battery" and "battery#BAT0"/"battery#BAT1" can be shown separately.
  if (id >= M_BATTERY && id < M_BATTERY + MANGOBAR_MAX_BATTERIES) {
    int bi = id - M_BATTERY;
    if (bi >= g_cfg.battery_count)
      return 0;
    MangoBatteryCfg *bc = &g_cfg.batteries[bi];
    if (!bc->enabled)
      return 0;
    if (!bar->battery_present[bi]) { // keep the module visible but empty
      dst = texts[(*text_n)++];
      dst[0] = '\0';
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_battery,
                                .module = bc->name, .tag = -1};
      return n;
    }
    if (bc->hide_on_ac && bar->battery_on_ac[bi])
      return 0;
    const char *icon = battery_icon(bc, bar->battery_status[bi],
                                    bar->battery_pct[bi]);
    dst = texts[(*text_n)++];
    format_battery(module_fmt(bc->name, bc->fmt, bar), bar->battery_pct[bi],
                   bar->battery_status[bi], icon,
                   bar->battery_on_ac[bi]
                       ? (bc->icon_ac[0] ? bc->icon_ac : level_icon(bc->icons, bc->icon_count, bar->battery_pct[bi]))
                       : "",
                   bar->battery_watts[bi], dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_battery,
                              .module = bc->name, .tag = -1};
    return n;
  }

  switch (id) {
  case M_TAGS:
    if (bar->overview_mode) {
      if (max > 0)
        ents[n++] = (ModuleEntry){.text = g_cfg.overview_label,
                                  .st = &g_rt->st_overview, .module = "tags",
                                  .tag = -1};
    } else {
      n = append_tag_entries(bar, ents, max);
    }
    break;
  case M_LAYOUT:
    dst = texts[(*text_n)++];
    format_value(g_cfg.layout_format, bar->layout, "", dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_layout,
                              .module = "layout", .tag = -1};
    break;
  case M_TITLE:
    if (bar->title[0]) {
      dst = texts[(*text_n)++];
      format_value(g_cfg.title_format, bar->title, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_title,
                                .module = "title", .tag = -1};
    }
    break;
  case M_CPU:
    {
      char usagestr[16];
      char loadstr[32];
      snprintf(usagestr, sizeof(usagestr), "%d", bar->cpu_pct);
      snprintf(loadstr, sizeof(loadstr), "%.2f", bar->cpu_load);
      dst = texts[(*text_n)++];
      format_value_full(module_fmt("cpu", g_cfg.cpu_format, bar), usagestr,
                        loadstr, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_cpu,
                                .module = "cpu", .tag = -1};
    }
    break;
  case M_MEM:
    dst = texts[(*text_n)++];
    format_mem(module_fmt("mem", g_cfg.mem_format, bar), bar->mem_pct, dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_mem, .module = "mem",
                              .tag = -1};
    break;
  case M_BRIGHTNESS:
    {
      const char *bicon = level_icon(g_cfg.brightness_icons,
                                     g_cfg.brightness_icon_count,
                                     bar->brightness_pct);
      dst = texts[(*text_n)++];
      const char *bfmt = module_fmt("brightness", g_cfg.brightness_fmt, bar);
      dst[0] = '\0';
      if (bfmt[0])
        format_int(bfmt, bar->brightness_pct, bicon, dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_brightness,
                                .module = "brightness", .tag = -1};
    }
    break;
  case M_WIREPLUMBER:
    {
      int ai = alt_index("wireplumber");
      const char *fmt;
      const char *icon;
      if (!bar->wireplumber_available) {
        // WirePlumber not running / no default sink: dedicated format+icon.
        fmt = g_cfg.wireplumber_fmt_disconnected[0]
                  ? g_cfg.wireplumber_fmt_disconnected
                  : g_cfg.wireplumber_fmt;
        icon = wireplumber_disconnected_icon();
      } else if (ai >= 0 && bar->alt_on[ai]) {
        fmt = g_cfg.alts[ai].fmt;
        icon = wireplumber_level_icon(bar->wireplumber_bt,
                                      bar->wireplumber_kind,
                                      bar->wireplumber_pct);
      } else if (bar->wireplumber_muted) {
        fmt = g_cfg.wireplumber_fmt_muted[0] ? g_cfg.wireplumber_fmt_muted
                                             : g_cfg.wireplumber_fmt;
        icon = g_cfg.wireplumber_muted_icon;
      } else {
        fmt = g_cfg.wireplumber_fmt;
        icon = wireplumber_level_icon(bar->wireplumber_bt,
                                      bar->wireplumber_kind,
                                      bar->wireplumber_pct);
      }
      dst = texts[(*text_n)++];
      format_wireplumber(fmt, bar->wireplumber_pct, icon,
                    bar->wireplumber_bt ? g_cfg.wireplumber_bt_icon : "", dst, 256);
      // Nothing to show: keep the module visible with a blank (a truly empty
      // text would hide it).
      if (!dst[0])
        snprintf(dst, 256, " ");
      ents[n++] = (ModuleEntry){
          .text = dst,
          .st = !bar->wireplumber_available
                    ? &g_rt->st_wireplumber_disconnected
                    : bar->wireplumber_muted ? &g_rt->st_wireplumber_muted
                                             : &g_rt->st_wireplumber,
          .module = "wireplumber",
          .tag = -1,
          .hover_states = {!bar->wireplumber_available ? "disconnected"
                           : bar->wireplumber_muted    ? "muted"
                                                       : NULL}};
    }
    break;
  case M_CLOCK_TIME:
    dst = texts[(*text_n)++];
    strftime(dst, 256, module_fmt("clock", g_cfg.clock_time_format, bar),
             tm);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_clock, .module = "clock",
                              .tag = -1};
    break;
  case M_CLOCK_DATE:
    dst = texts[(*text_n)++];
    strftime(dst, 256, module_fmt("clock.date", g_cfg.clock_date_format, bar),
             tm);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_clock_date,
                              .module = "clock.date", .tag = -1,
                              .hover_states = {"date"}};
    break;
  case M_KEYMODE:
    dst = texts[(*text_n)++];
    format_value(module_fmt("keymode", g_cfg.keymode_format, bar), bar->keymode,
                 "", dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_keymode,
                              .module = "keymode", .tag = -1};
    break;
  case M_KBLAYOUT:
    dst = texts[(*text_n)++];
    format_keyboardlayout(
        module_fmt("keyboardlayout", g_cfg.keyboardlayout_format, bar),
        &bar->kb_layout, dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_keyboardlayout,
                              .module = "keyboardlayout", .tag = -1};
    break;
  case M_NETWORK:
    {
      int ai = alt_index("network");
      dst = texts[(*text_n)++];
      const char *status = bar->net_up ? "connected" : "disconnected";
      const char *type = !bar->net_up ? ""
                         : bar->net_kind == 2 ? "wifi"
                         : bar->net_kind == 1 ? "ethernet"
                                              : "";
      const char *signal = "";
      char strength[16] = "";
      if (bar->net_signal_valid) {
        int pct = signal_percent(bar->net_dbm);
        signal = level_icon(g_cfg.network_signal_icons,
                            g_cfg.network_signal_icon_count, pct);
        snprintf(strength, sizeof(strength), "%d", pct);
      }
      const char *icon =
          network_icon(g_cfg.network_icon_wifi, g_cfg.network_icon_ethernet,
                       g_cfg.network_icon_disconnected, bar->net_up,
                       bar->net_kind, signal);
      char down[32], up[32];
      format_speed(bar->net_rx_kbps, down, sizeof(down));
      format_speed(bar->net_tx_kbps, up, sizeof(up));
      if (ai >= 0 && bar->alt_on[ai]) {
        format_network(g_cfg.alts[ai].fmt, bar->net_ifname, bar->net_ipaddr,
                       bar->net_ssid, signal, strength, down, up, status, type,
                       icon, dst, 256);
      } else {
        const char *fmt = g_cfg.network_format;
        if (!bar->net_up) {
          if (g_cfg.network_format_disconnected[0])
            fmt = g_cfg.network_format_disconnected;
        } else if (bar->net_kind == 2) {
          if (g_cfg.network_format_wifi[0])
            fmt = g_cfg.network_format_wifi;
        } else if (bar->net_kind == 1) {
          if (g_cfg.network_format_ethernet[0])
            fmt = g_cfg.network_format_ethernet;
        }
        format_network(fmt, bar->net_ifname, bar->net_ipaddr, bar->net_ssid,
                       signal, strength, down, up, status, type, icon, dst, 256);
      }
      ModuleStyle *nst = &g_rt->st_network;
      if (!bar->net_up)
        nst = &g_rt->st_network_disconnected;
      else if (bar->net_kind == 2)
        nst = &g_rt->st_network_wifi;
      else if (bar->net_kind == 1)
        nst = &g_rt->st_network_ethernet;
      else
        nst = &g_rt->st_network_connected;
      ents[n++] = (ModuleEntry){.text = dst, .st = nst, .module = "network",
                                .tag = -1,
                                .hover_states = {status, type[0] ? type : NULL}};
    }
    break;
  case M_HIDE_CLIENTS:
    if (bar->hideclients > 0) {
      dst = texts[(*text_n)++];
      format_int(module_fmt("hideclients", g_cfg.hide_clients_format, bar),
                 bar->hideclients, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_hide_clients,
                                .module = "hideclients", .tag = -1};
    }
    break;
  case M_TRAY:
    {
      int tvis = 0;
      if (tray && tray_visible_items(tray, &tvis) && tvis > 0) {
        int tsize = g_cfg.tray_icon_size > 0
                        ? g_cfg.tray_icon_size
                        : (int)g_rt->bar_h - 2 * g_cfg.tray_pad;
        if (tsize < 8)
          tsize = 8;
        if (tsize > (int)g_rt->bar_h - 2 * g_cfg.tray_pad)
          tsize = (int)g_rt->bar_h - 2 * g_cfg.tray_pad;
        uint32_t tw = (uint32_t)(tvis * tsize + (tvis - 1) * g_cfg.tray_gap +
                                 g_rt->st_tray.pad_l + g_rt->st_tray.pad_r +
                                 g_rt->st_tray.margin_l + g_rt->st_tray.margin_r);
        ents[n++] = (ModuleEntry){.module = "tray",
                                  .st = &g_rt->st_tray,
                                  .tag = -1,
                                  .is_tray = true,
                                  .width = tw,
                                  .tray_icon_size = tsize};
      }
    }
    break;
  default:
    break;
  }
  // Apply per-module max width to the formatted text (tags keep their short
  // labels untouched).
  for (int i = 0; i < n; i++) {
    if (strcmp(ents[i].module, "tags") == 0)
      continue;
    int ml = module_max_length(ents[i].module);
    if (ml > 0)
      truncate_text_to_width((char *)ents[i].text, ents[i].text, 256,
                             (uint32_t)ml, ents[i].st->font_weight);
  }
  return n;
}

static void fit_text_width(const char *text, char *out, size_t outsz,
                           uint32_t avail, uint32_t extra, const char *weight);

// Threshold class for `value`, or NULL. `lowest` picks the lowest threshold
// >= value (battery), otherwise the highest threshold <= value.
static const char *threshold_state(const char *module, int value, bool lowest) {
  const MangoState *best = NULL;
  for (int i = 0; i < g_cfg.state_count; i++) {
    const MangoState *s = &g_cfg.states[i];
    if (strcmp(s->module, module) != 0 ||
        (lowest ? value > s->value : value < s->value))
      continue;
    if (!best || (lowest ? s->value < best->value : s->value > best->value))
      best = s;
  }
  return best ? best->name : NULL;
}

static void add_class(ModuleEntry *e, const char *name) {
  for (int i = 0; name && i < 4; i++)
    if (!e->hover_states[i]) {
      e->hover_states[i] = name;
      return;
    }
}

static int class_count(const ModuleEntry *e) {
  int n = 0;
  while (n < 4 && e->hover_states[n])
    n++;
  return n;
}

// Add the state classes of module `id` and apply their CSS rules
static void apply_states(const Bar *bar, int id, ModuleEntry *e) {
  static ModuleStyle styles[M_BATTERY + MANGOBAR_MAX_BATTERIES +
                            M_CUSTOM + MANGOBAR_MAX_CUSTOM];
  if (e->is_tray || !e->st || !e->module || strcmp(e->module, "tags") == 0 ||
      strcmp(e->module, "workspaces") == 0 || id < 0 || id >= (int)LENGTH(styles))
    return;
  // CSS name of the module
  const char *css = strcmp(e->module, "clock.date") == 0      ? "clock"
                    : strncmp(e->module, "battery#", 8) == 0 ? "battery"
                                                             : e->module;
  if (id >= M_BATTERY && id < M_BATTERY + MANGOBAR_MAX_BATTERIES) {
    int bi = id - M_BATTERY;
    const char *status = bar->battery_status[bi];
    const char *state =
        threshold_state(e->module, bar->battery_pct[bi], true);
    if (!state) // battery#<device> inherits the "battery" states
      state = threshold_state("battery", bar->battery_pct[bi], true);
    add_class(e, state);
    if (strncmp(status, "Charging", 8) == 0)
      add_class(e, "charging");
    else if (strncmp(status, "Fully", 5) == 0)
      add_class(e, "full");
    else if (strncmp(status, "Discharging", 11) == 0)
      add_class(e, "discharging");
    if (bar->battery_on_ac[bi])
      add_class(e, "plugged");
  } else if (id == M_CPU || id == M_MEM || id == M_BRIGHTNESS ||
             id == M_WIREPLUMBER) {
    add_class(e, threshold_state(css,
                                 id == M_CPU          ? bar->cpu_pct
                                 : id == M_MEM        ? bar->mem_pct
                                 : id == M_BRIGHTNESS ? bar->brightness_pct
                                                      : bar->wireplumber_pct,
                                 false));
  }
  styles[id] = *e->st;
  apply_css_resolved(&styles[id],
                     style_resolve_classes(&g_style_sheet, css, e->hover_states,
                                           class_count(e), false));
  match_refresh(&styles[id]);
  e->st = &styles[id];
}

static inline bool entry_is_tag_button(const ModuleEntry *e) {
  return e->tag >= 0 && e->module && strcmp(e->module, "tags") == 0;
}

static int g_box = -1; // container being built (0..2), -1 = none

// Give a child the container's color / font-weight / text-align, unless a rule
// of the module itself ("*" does not count) sets that property.
static void box_inherit(const Bar *bar, ModuleEntry *e, ModuleStyle *out) {
  int k = g_box;
  if (e->grp || e->is_tray || !e->st || !e->module ||
      !(g_rt->box_fg[k] || g_rt->box_fw[k] || g_rt->box_ta[k]))
    return;
  const char *css = strncmp(e->module, "clock", 5) == 0       ? "clock"
                    : strncmp(e->module, "battery#", 8) == 0 ? "battery"
                                                             : e->module;
  bool btn = entry_is_tag_button(e);
  if (!btn && strcmp(css, "tags") == 0)
    css = "overview";
  bool hover = btn ? bar->hover_tag == e->tag
                   : strcmp(e->module, bar->hover_module) == 0;
  Style own = style_resolve_module_only(&g_style_sheet, css, NULL), s;
  int n = 0;
  while (n < 4 && e->hover_states[n])
    n++;
  s = style_resolve_classes(&g_style_sheet, css, e->hover_states, n, false);
  own = style_overlay(&own, &s);
  if (strcmp(e->module, "clock.date") == 0) {
    s = style_resolve_module_only(&g_style_sheet, "clock", "date");
    own = style_overlay(&own, &s);
  }
  if (btn) {
    static const char *const names[5] = {"active", "occupied", "urgent",
                                         "empty", "inactive"};
    int i = (bar->urg & (1 << e->tag))     ? 2
            : (bar->mtags & (1 << e->tag)) ? 0
            : (bar->ctags & (1 << e->tag)) ? 1
                                           : 3;
    const char *cls = names[i];
    s = style_resolve_classes(&g_style_sheet, css, &cls, 1, false);
    own = style_overlay(&own, &s);
    if (hover) {
      s = style_resolve_classes(&g_style_sheet, css, &cls, 1, true);
      own = style_overlay(&own, &s);
    }
  }
  if (hover) {
    s = style_resolve_state_only(&g_style_sheet, css, "hover");
    own = style_overlay(&own, &s);
    s = style_resolve_classes(&g_style_sheet, css, e->hover_states, n, true);
    own = style_overlay(&own, &s);
  }
  const ModuleStyle *box = &g_rt->st_box[k];
  *out = *e->st;
  if (g_rt->box_fg[k] && !own.color_set && !own.vmatch[MV_COLOR])
    out->fg = box->fg;
  if (g_rt->box_fw[k] && !own.font_weight_set && !own.font_weight_match)
    memcpy(out->font_weight, box->font_weight, sizeof(out->font_weight));
  if (g_rt->box_ta[k] && !own.text_align_set && !own.vmatch[MV_ALIGN])
    out->text_align = box->text_align;
  e->st = out;
}

static int build_module_entries(Bar *bar, const int *order, int count,
                                ModuleEntry *ents, int max,
                                char (*texts)[256], char (*names)[96],
                                int *text_n, int *name_n) {
  int n = 0;
  for (int i = 0; i < count && n < max; i++) {
    int first = n;
    n += append_module_entries(bar, order[i], ents + n, max - n, texts, names,
                               text_n, name_n);
    for (int j = first; j < n; j++)
      apply_states(bar, order[i], &ents[j]);
    // "#module:hover": overlay the hover rules on the hovered module (only
    // one module is hovered at a time, so one scratch style is enough).
    if (bar->hover_module[0]) {
      static ModuleStyle hover_st;
      for (int j = first; j < n; j++) {
        ModuleEntry *e = &ents[j];
        if (e->is_tray || !e->st || !e->module ||
            strcmp(e->module, bar->hover_module) != 0 ||
            strcmp(e->module, "tags") == 0)
          continue;
        // The date entry is "clock.date" but styled by #clock / #clock.date.
        const char *hmod =
            strcmp(e->module, "clock.date") == 0      ? "clock"
            : strncmp(e->module, "battery#", 8) == 0 ? "battery"
                                                     : e->module;
        Style hs = style_resolve_state_only(&g_style_sheet, hmod, "hover");
        hover_st = *e->st;
        // Order: state:hover > #module:hover > state > #module
        apply_css_resolved(&hover_st, hs);
        // "#module.state:hover" (e.g. #network.disconnected:hover) refines it
        apply_css_resolved(&hover_st, style_resolve_classes(
                                          &g_style_sheet, hmod, e->hover_states,
                                          class_count(e), true));
        match_refresh(&hover_st);
        e->st = &hover_st;
      }
    }
    if (g_box >= 0) {
      static ModuleStyle inh[3][MAX_MODULE_ENTRIES];
      for (int j = first; j < n; j++)
        box_inherit(bar, &ents[j], &inh[g_box][j]);
    }
    // CSS max-width: ellipsize the text so the module box (text + padding +
    // margins) fits. Uses a spare text slot, so shared strings stay intact.
    for (int j = first; j < n; j++) {
      ModuleEntry *e = &ents[j];
      if (e->is_tray || !e->st || !e->text || !*e->text ||
          *text_n >= MAX_MODULE_ENTRIES)
        continue;
      // A fixed width wins over max-width and keeps text clear of borders.
      if (e->st->width < 0 || e->st->max_width < 0) {
        e->text = ""; // width / max-width: 0 -> the module takes no width
        continue;
      }
      int limit = e->st->width > 0 ? e->st->width : e->st->max_width;
      if (limit <= 0)
        continue;
      char *dst = texts[(*text_n)++];
      fit_text_width(e->text, dst, 256, (uint32_t)limit, 0,
                     e->st->font_weight);
      e->text = dst;
    }
  }
  return n;
}
