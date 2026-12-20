// ---------- Style initialization ----------
static void apply_css_resolved(ModuleStyle *ms, Style s) {
  if (s.color_set)
    hex_to_pixman(s.color, &ms->fg);
  if (s.background_set || s.image_set) {
    bg_ensure_base(ms);
    if (s.background_set)
      ms->base_bg = s.background;
    if (s.image_set) {
      ms->has_img = s.bg_gradient;
      ms->img_start = s.gradient_start;
      ms->img_end = s.gradient_end;
      ms->gradient_dir = s.gradient_dir;
      ms->grad_in1 = s.grad_in1;
      ms->grad_in2 = s.grad_in2;
    }
    bg_recompose(ms);
  }
  if (s.padding_left_set)
    ms->pad_l = s.padding_left;
  if (s.padding_right_set)
    ms->pad_r = s.padding_right;
  if (s.margin_left_set)
    ms->margin_l = s.margin_left;
  if (s.margin_right_set)
    ms->margin_r = s.margin_right;
  if (s.gap_set)
    ms->gap = s.gap;
  if (s.radius_set)
    ms->radius = s.radius;
  if (s.min_width_set)
    ms->min_width = s.min_width;
  if (s.max_width_set)
    ms->max_width = s.max_width;
  if (s.width_set)
    ms->width = s.width;
  for (int i = 0; i < 4; i++) {
    if (s.border_w_set & (1u << i))
      ms->border_w[i] = s.border_w[i];
    if (s.border_c_set & (1u << i)) {
      hex_to_pixman(s.border_c[i], &ms->border_c[i]);
      ms->border_c_set |= (unsigned char)(1u << i);
    }
  }
  if (s.text_align_set)
    ms->text_align = s.text_align;
  if (s.transition_set)
    ms->transition = s.transition;
  if (s.animation_set)
    ms->animation = s.animation;
  if (s.font_weight_set)
    snprintf(ms->font_weight, sizeof(ms->font_weight), "%s", s.font_weight);
  if (s.font_size_set)
    ms->font_size = s.font_size;
  // match(#module): a number clears it (the number is also the value a
  // failed match keeps), a match wins over a number set before it.
  if (s.width_set || s.width_match)
    ms->width_match = s.width_match;
  if (s.min_width_set || s.min_width_match)
    ms->min_width_match = s.min_width_match;
  if (s.padding_left_set || s.padding_left_match)
    ms->pad_l_match = s.padding_left_match;
  if (s.padding_right_set || s.padding_right_match)
    ms->pad_r_match = s.padding_right_match;
  if (s.font_weight_set || s.font_weight_match)
    ms->font_weight_match = s.font_weight_match;
  ms->match_dim = ms->width_match || ms->min_width_match;
  ms->match_static = ms->pad_l_match || ms->pad_r_match ||
                     ms->font_weight_match;
  for (int k = 0; k < MV_COUNT; k++) {
    if (style_sets_numeric(&s, k) || s.vmatch[k])
      ms->vmatch[k] = s.vmatch[k];
    if (ms->vmatch[k])
      ms->match_static = true;
  }
}

static ProfileRuntime *s_init_rt; // profile being initialized

// CSS name of module `id` of the profile config, "" if it has none.
static void module_css_name(const MangoConfig *c, int id, char *name,
                            size_t sz) {
  static const char *const ids[] = {
      [M_TAGS] = "tags",           [M_LAYOUT] = "layout",
      [M_TITLE] = "title",         [M_TRAY] = "tray",
      [M_CPU] = "cpu",             [M_MEM] = "mem",
      [M_BRIGHTNESS] = "brightness", [M_WIREPLUMBER] = "wireplumber",
      [M_CLOCK_TIME] = "clock",    [M_CLOCK_DATE] = "clock",
      [M_KEYMODE] = "keymode",   [M_MPD] = "mpd",     [M_KBLAYOUT] = "keyboardlayout",
      [M_NETWORK] = "network",     [M_HIDE_CLIENTS] = "hideclients",
      [M_BATTERY] = "battery"};
  name[0] = '\0';
  if (id >= M_CUSTOM && id < M_CUSTOM + MANGOBAR_MAX_CUSTOM)
    snprintf(name, sz, "custom-%s", c->customs[id - M_CUSTOM].name);
  else if (id >= M_BATTERY && id < M_BATTERY + MANGOBAR_MAX_BATTERIES)
    snprintf(name, sz, "battery");
  else if (id > M_NONE && id < M_BATTERY && ids[id])
    snprintf(name, sz, "%s", ids[id]);
}

// Container (box_ids[k]) that lists `module`, NULL if none does. A module in
// several containers takes the first (left, center, right).
static const char *module_container(const ProfileRuntime *rt,
                                    const char *module) {
  if (!rt || !rt->profile)
    return NULL;
  if (strcmp(module, "overview") == 0 || strcmp(module, "workspaces") == 0)
    module = "tags";
  const MangoConfig *c = &rt->profile->config;
  const int *order[3] = {c->left_order, c->center_order, c->right_order};
  const int count[3] = {c->left_count, c->center_count, c->right_count};
  for (int k = 0; k < 3; k++)
    for (int i = 0; i < count[k]; i++) {
      char name[96];
      module_css_name(c, order[k][i], name, sizeof(name));
      if (strcmp(name, module) == 0)
        return box_ids[k];
    }
  return NULL;
}

// "*", "#modules-<side> *" of the module's container, then the module's own
// rules. ("#bar *" styles the containers, not the modules.)
static Style resolve_module(const char *module, const char *state) {
  return style_resolve_in_container(
      &g_style_sheet, module_container(s_init_rt, module), module, state);
}

static void apply_css(ModuleStyle *ms, const char *module, const char *state) {
  apply_css_resolved(ms, resolve_module(module, state));
}

static void init_profile_styles(ProfileRuntime *rt, MangoConfigProfile *profile) {
  rt->profile = profile;
  s_init_rt = rt;
  ModuleStyle *all[] = {&rt->st_tags[0], &rt->st_tags[1], &rt->st_tags[2],
                        &rt->st_tags[3], &rt->st_tags[4], &rt->st_layout,
                        &rt->st_title,   &rt->st_clock,   &rt->st_clock_date, &rt->st_cpu,
                        &rt->st_mem,     &rt->st_brightness, &rt->st_wireplumber,
                        &rt->st_keymode, &rt->st_mpd, &rt->st_keyboardlayout, &rt->st_network,
                        &rt->st_hide_clients, &rt->st_battery, &rt->st_overview,
                        &rt->st_separator, &rt->st_tray, &rt->st_bar, &rt->st_bar_sel,
                        &rt->st_workspaces, &rt->st_box[0], &rt->st_box[1],
                        &rt->st_box[2]};
  for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
    all[i]->radius = profile->config.radius_default;
  for (int i = 0; i < MANGOBAR_MAX_CUSTOM; i++) {
    rt->st_custom[i].radius = profile->config.radius_default;
  }
  for (int i = 0; i < 5; i++)
    rt->st_tags[i].center = true;
  rt->st_layout.center = true;
  rt->st_overview.center = true;

  hex_to_pixman(active_fg_color_hex, &rt->st_tags[0].fg);
  hex_to_pixman(active_bg_color_hex, &rt->st_tags[0].bg);
  hex_to_pixman(occupied_fg_color_hex, &rt->st_tags[1].fg);
  hex_to_pixman(occupied_bg_color_hex, &rt->st_tags[1].bg);
  hex_to_pixman(urgent_fg_color_hex, &rt->st_tags[2].fg);
  hex_to_pixman(urgent_bg_color_hex, &rt->st_tags[2].bg);
  hex_to_pixman(empty_fg_color_hex, &rt->st_tags[3].fg);
  hex_to_pixman(empty_bg_color_hex, &rt->st_tags[3].bg);
  hex_to_pixman(inactive_fg_color_hex, &rt->st_tags[4].fg);
  hex_to_pixman(inactive_bg_color_hex, &rt->st_tags[4].bg);
  rt->st_tags_base = rt->st_tags[4]; // #tags as a match() target: its defaults

  hex_to_pixman(layout_fg_color_hex, &rt->st_layout.fg);
  hex_to_pixman(layout_bg_color_hex, &rt->st_layout.bg);
  hex_to_pixman(title_fg_color_hex, &rt->st_title.fg);
  hex_to_pixman(title_bg_color_hex, &rt->st_title.bg);

  hex_to_pixman(cpu_fg_color_hex, &rt->st_cpu.fg);
  hex_to_pixman(cpu_bg_color_hex, &rt->st_cpu.bg);
  hex_to_pixman(mem_fg_color_hex, &rt->st_mem.fg);
  hex_to_pixman(mem_bg_color_hex, &rt->st_mem.bg);
  hex_to_pixman(brightness_fg_color_hex, &rt->st_brightness.fg);
  hex_to_pixman(brightness_bg_color_hex, &rt->st_brightness.bg);
  hex_to_pixman(wireplumber_fg_color_hex, &rt->st_wireplumber.fg);
  hex_to_pixman(wireplumber_bg_color_hex, &rt->st_wireplumber.bg);
  rt->st_wireplumber_muted = rt->st_wireplumber;
  rt->st_wireplumber_disconnected = rt->st_wireplumber;
  hex_to_pixman(clock_fg_color_hex, &rt->st_clock.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_clock.bg);
  for (int i = 0; i < MANGOBAR_MAX_CUSTOM; i++) {
    rt->st_custom[i].fg = rt->st_clock.fg;
    rt->st_custom[i].bg = rt->st_clock.bg;
  }
  hex_to_pixman(clock_fg_color_hex, &rt->st_clock_date.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_clock_date.bg);
  hex_to_pixman(mpd_fg_color_hex, &rt->st_mpd.fg);
  hex_to_pixman(mpd_bg_color_hex, &rt->st_mpd.bg);
  hex_to_pixman(keymode_fg_color_hex, &rt->st_keymode.fg);
  hex_to_pixman(keymode_bg_color_hex, &rt->st_keymode.bg);
  hex_to_pixman(keyboardlayout_fg_color_hex, &rt->st_keyboardlayout.fg);
  hex_to_pixman(keyboardlayout_bg_color_hex, &rt->st_keyboardlayout.bg);
  hex_to_pixman(clock_fg_color_hex, &rt->st_network.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_network.bg);
  // Link-state variants inherit the base defaults; CSS states refine them.
  rt->st_network_connected = rt->st_network;
  rt->st_network_wifi = rt->st_network;
  rt->st_network_ethernet = rt->st_network;
  rt->st_network_disconnected = rt->st_network;
  hex_to_pixman(hide_clients_fg_color_hex, &rt->st_hide_clients.fg);
  hex_to_pixman(hide_clients_bg_color_hex, &rt->st_hide_clients.bg);
  hex_to_pixman(battery_fg_color_hex, &rt->st_battery.fg);
  hex_to_pixman(battery_bg_color_hex, &rt->st_battery.bg);

  hex_to_pixman(tray_fg_color_hex, &rt->st_tray.fg);
  hex_to_pixman(tray_bg_color_hex, &rt->st_tray.bg);

  hex_to_pixman(overview_fg_color_hex, &rt->st_overview.fg);
  hex_to_pixman(overview_bg_color_hex, &rt->st_overview.bg);

  hex_to_pixman(separator_fg_color_hex, &rt->st_separator.fg);
  hex_to_pixman(separator_bg_color_hex, &rt->st_separator.bg);

  hex_to_pixman(middle_bg_color_hex, &rt->st_bar.bg);
  hex_to_pixman(middle_bg_sel_color_hex, &rt->st_bar_sel.bg);
  // #bar only supports bg, padding and margin; defaults are 0.
  rt->st_bar.pad_l = rt->st_bar.pad_r = 0;
  rt->st_bar.margin_l = rt->st_bar.margin_r = 0;
  rt->st_bar_sel.pad_l = rt->st_bar_sel.pad_r = 0;
  rt->st_bar_sel.margin_l = rt->st_bar_sel.margin_r = 0;

  if (!g_style_sheet.loaded)
    return;

  apply_css(&rt->st_tags[0], "tags", "active");
  apply_css(&rt->st_tags[1], "tags", "occupied");
  apply_css(&rt->st_tags[2], "tags", "urgent");
  apply_css(&rt->st_tags[3], "tags", "empty");
  apply_css(&rt->st_tags[4], "tags", "inactive");
  apply_css(&rt->st_tags_base, "tags", NULL);
  static const char *const names[5] = {"active", "occupied", "urgent", "empty",
                                       "inactive"};
  for (int i = 0; i < 5; i++) // "#tags:not(.x)"
    apply_css_resolved(&rt->st_tags[i],
                       style_resolve_classes(&g_style_sheet, "tags", &names[i],
                                             1, false));
  // Hover overlays take only ":hover" rules: base "*" / "#tags" rules here
  // would override the colors of the tag's state (e.g. #tags.empty).
  Style hov_all = style_resolve_state_only(&g_style_sheet, "*", "hover");
  Style hov_sc = style_resolve_container_state(
      &g_style_sheet, module_container(rt, "tags"), "hover");
  hov_all = style_overlay(&hov_all, &hov_sc);
  Style hov_tags = style_resolve_state_only(&g_style_sheet, "tags", "hover");
  rt->st_tag_hover_css = style_overlay(&hov_all, &hov_tags);
  {
    static const char *const tag_states[5] = {"active", "occupied", "urgent",
                                              "empty", "inactive"};
    for (int i = 0; i < 5; i++) {
      const char *cls = tag_states[i];
      rt->st_tag_state_hover_css[i] =
          style_resolve_classes(&g_style_sheet, "tags", &cls, 1, true);
      rt->st_tag_state_css[i] =
          style_resolve_classes(&g_style_sheet, "tags", &cls, 1, false);
    }
  }
  apply_css(&rt->st_layout, "layout", NULL);
  apply_css(&rt->st_title, "title", NULL);
  apply_css(&rt->st_clock, "clock", NULL);
  apply_css(&rt->st_clock_date, "clock", NULL);
  apply_css(&rt->st_clock_date, "clock", "date");
  apply_css(&rt->st_cpu, "cpu", NULL);
  apply_css(&rt->st_mem, "mem", NULL);
  apply_css(&rt->st_brightness, "brightness", NULL);
  rt->st_brightness.keep_empty = true; // visible without a "format"
  rt->st_battery.keep_empty = true; // visible (empty) without a battery
  {
    Style wp_base = resolve_module("wireplumber", NULL);
    Style wp_muted =
        style_resolve_module_only(&g_style_sheet, "wireplumber", "muted");
    apply_css_resolved(&rt->st_wireplumber, wp_base);
    Style wp_disc = style_resolve_module_only(&g_style_sheet, "wireplumber",
                                              "disconnected");
    apply_css_resolved(&rt->st_wireplumber_muted,
                       style_overlay(&wp_base, &wp_muted));
    apply_css_resolved(&rt->st_wireplumber_disconnected,
                       style_overlay(&wp_base, &wp_disc));
  }
  apply_css(&rt->st_keymode, "keymode", NULL);
  apply_css(&rt->st_mpd, "mpd", NULL);
  apply_css(&rt->st_keyboardlayout, "keyboardlayout", NULL);
  // Network: base #network plus combinable .connected/.disconnected and
  // .wifi/.ethernet states, so a link change can restyle the module.
  {
    Style net_base = resolve_module("network", NULL);
    Style net_conn =
        style_resolve_module_only(&g_style_sheet, "network", "connected");
    Style net_wifi =
        style_resolve_module_only(&g_style_sheet, "network", "wifi");
    Style net_eth =
        style_resolve_module_only(&g_style_sheet, "network", "ethernet");
    Style net_disc =
        style_resolve_module_only(&g_style_sheet, "network", "disconnected");
    apply_css_resolved(&rt->st_network, net_base);
    Style net_connected = style_overlay(&net_base, &net_conn);
    apply_css_resolved(&rt->st_network_connected, net_connected);
    apply_css_resolved(&rt->st_network_wifi,
                       style_overlay(&net_connected, &net_wifi));
    apply_css_resolved(&rt->st_network_ethernet,
                       style_overlay(&net_connected, &net_eth));
    apply_css_resolved(&rt->st_network_disconnected,
                       style_overlay(&net_base, &net_disc));
  }
  apply_css(&rt->st_hide_clients, "hideclients", NULL);
  apply_css(&rt->st_battery, "battery", NULL);
  apply_css(&rt->st_overview, "overview", NULL);
  {
    ModuleStyle *w = &rt->st_workspaces;
    w->keep_empty = true;
    // Module-only: global "*" defaults must not leak into the group box.
    Style ws_star = style_resolve_star(&g_style_sheet, STAR_BOX);
    Style ws_own =
        style_resolve_module_only(&g_style_sheet, "workspaces", NULL);
    apply_css_resolved(w, style_overlay(&ws_star, &ws_own));
    // The group is always as wide as its tag buttons: width / min-width /
    // max-width (and match()) are silently ignored on #workspaces.
    w->width = w->min_width = w->max_width = 0;
    w->width_match = w->min_width_match = 0;
    w->match_dim = false;
    rt->ws_group = w->bg.alpha || w->bg_gradient || w->pad_l || w->pad_r ||
                   w->margin_l || w->margin_r || w->pad_l_match ||
                   w->pad_r_match;
    for (int i = 0; i < 4 && !rt->ws_group; i++)
      rt->ws_group = w->border_w[i] > 0;
    // "#modules-<side> #workspaces" / "#modules-<side> > #workspaces"
    for (int k = 0; k < 3; k++) {
      Style sc = style_resolve_scoped(&g_style_sheet, box_ids[k],
                                      "workspaces", NULL);
      rt->ws_gap[k] = sc.gap_set ? sc.gap : w->gap;
    }
  }
  for (int k = 0; k < 3; k++) {
    // "#bar *", then "#modules-<side>": "*" defaults do not apply to
    // containers.
    Style bs = style_resolve_box(&g_style_sheet, box_ids[k]);
    apply_css_resolved(&rt->st_box[k], bs);
    rt->st_box[k].keep_empty = true;
    if (style_has_bar_star(&g_style_sheet) || bs.background_set ||
        bs.image_set || bs.border_w_set || bs.padding_left_set ||
        bs.padding_right_set || bs.margin_left_set || bs.margin_right_set ||
        bs.width_set || bs.min_width_set || bs.max_width_set)
      rt->box_on[k] = true;
    for (int i = 0; i < g_style_sheet.rule_count; i++)
      if (!g_style_sheet.rules[i].parent[0] &&
          strcmp(g_style_sheet.rules[i].module, box_ids[k]) == 0)
        rt->box_on[k] = true;
  }
  apply_css(&rt->st_separator, "separator", NULL);
  apply_css(&rt->st_tray, "tray", NULL);
  // #bar takes only background / border / radius / margin from "*".
  {
    Style bstar = style_resolve_star(&g_style_sheet,
                                     STAR_BG | STAR_BORDER | STAR_RADIUS |
                                         STAR_MARGIN);
    Style bown = style_resolve_module_only(&g_style_sheet, "bar", NULL);
    Style bs = style_overlay(&bstar, &bown);
    Style bss = style_resolve_module_only(&g_style_sheet, "bar", "sel");
    bs.color_set = bss.color_set = false;
    apply_css_resolved(&rt->st_bar, bs);
    apply_css_resolved(&rt->st_bar_sel, style_overlay(&bs, &bss));
  }
  for (int i = 0; i < profile->config.custom_count; i++) {
    if (!profile->config.customs[i].enabled)
      continue;
    char sel[96];
    snprintf(sel, sizeof(sel), "custom-%s", profile->config.customs[i].name);
    apply_css(&rt->st_custom[i], sel, NULL);
  }

  // match(#module): find the targets, then copy padding /
  // font-weight into the styles that match them (widths: draw_bar)
  for (int i = 0; i < g_style_sheet.match_count; i++) {
    const char *id = style_match_id(&g_style_sheet, i + 1);
    rt->match_tgt[i] = match_target_style(rt, id);
    if (!rt->match_tgt[i])
      style_warn_once("match(#%s): unknown module, ignored", id);
  }
  if (g_style_sheet.match_count) {
    for (int k = 0; k < 3; k++) // containers first
      if (rt->st_box[k].match_static)
        match_resolve_static(rt, &rt->st_box[k], true, 0);
    ModuleStyle *every[] = {
        &rt->st_tags[0], &rt->st_tags[1], &rt->st_tags[2], &rt->st_tags[3],
        &rt->st_tags[4], &rt->st_tags_base, &rt->st_layout, &rt->st_title,
        &rt->st_clock, &rt->st_clock_date, &rt->st_cpu, &rt->st_mem,
        &rt->st_brightness, &rt->st_wireplumber, &rt->st_wireplumber_muted,
        &rt->st_wireplumber_disconnected, &rt->st_keymode, &rt->st_mpd,
        &rt->st_keyboardlayout, &rt->st_network, &rt->st_network_connected,
        &rt->st_network_wifi, &rt->st_network_ethernet,
        &rt->st_network_disconnected, &rt->st_hide_clients, &rt->st_battery,
        &rt->st_overview, &rt->st_separator, &rt->st_tray, &rt->st_bar,
        &rt->st_bar_sel, &rt->st_workspaces, &rt->st_box[0], &rt->st_box[1],
        &rt->st_box[2]};
    for (size_t i = 0; i < sizeof(every) / sizeof(every[0]); i++)
      if (every[i]->match_static)
        match_resolve_static(rt, every[i], true, 0);
    for (int i = 0; i < profile->config.custom_count; i++)
      if (rt->st_custom[i].match_static)
        match_resolve_static(rt, &rt->st_custom[i], true, 0);
  }

  Style bar_s;
  {
    Style bstar = style_resolve_star(&g_style_sheet, STAR_MARGIN);
    Style bown = style_resolve_module_only(&g_style_sheet, "bar", NULL);
    bar_s = style_overlay(&bstar, &bown);
  }
  rt->bar_top = 0;
  rt->bar_left = bar_s.margin_left_set ? (uint32_t)bar_s.margin_left : 0;
  rt->bar_right = bar_s.margin_right_set ? (uint32_t)bar_s.margin_right : 0;
  rt->bar_h = (uint32_t)profile->config.bar_height;
}


// Resolve all geometry (with the min-height / min-width constraints that depend on
// the font) for every profile. Needs g_runtimes, g_config_set, g_style_sheet
// and `font` to be set up.
static void init_runtimes(void) {
  int min_h = font->ascent + font->descent + 4;
  for (size_t i = 0; i < g_config_set.count; i++) {
    ProfileRuntime *rt = &g_runtimes[i];
    init_profile_styles(rt, &g_config_set.profiles[i]);
    // Ensure the bar is tall enough for the text (no vertical clipping).
    if ((int)rt->bar_h < min_h)
      rt->bar_h = (uint32_t)min_h;
    // Keep tag/layout buttons at least as wide as the bar is tall.
    for (int j = 0; j < 5; j++)
      rt->st_tags[j].outer_min =
          (int)rt->bar_h + rt->st_tags[j].margin_l + rt->st_tags[j].margin_r;
    rt->st_layout.outer_min =
        (int)rt->bar_h + rt->st_layout.margin_l + rt->st_layout.margin_r;
  }
}
