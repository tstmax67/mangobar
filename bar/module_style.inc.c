// ---------- Module style ----------

static void apply_css_resolved(ModuleStyle *ms, Style s);
static uint64_t now_ms(void);

// Tag states: 0=active 1=occupied 2=urgent 3=empty 4=inactive
// Per-profile module styles and bar geometry. The StyleSheet itself is shared
// across all outputs, but the resolved ModuleStyle values depend on each
// profile's bar_height and custom module set.
typedef struct {
  ModuleStyle st_tags[5];
  ModuleStyle st_tags_hover_scratch;
  Style st_tag_hover_css;
  Style st_tag_state_hover_css[5]; // "#tags.<state>:hover", per st_tags index
  Style st_tag_state_css[5];       // "#tags.<state>", per st_tags index
  ModuleStyle st_layout, st_title, st_clock, st_clock_date, st_cpu, st_mem;
  ModuleStyle st_network, st_network_connected, st_network_wifi;
  ModuleStyle st_network_ethernet, st_network_disconnected;
  ModuleStyle st_hide_clients, st_battery;
  ModuleStyle st_brightness, st_wireplumber, st_wireplumber_muted;
  ModuleStyle st_wireplumber_disconnected;
  ModuleStyle st_keymode, st_keyboardlayout, st_mpd;
  ModuleStyle st_custom[MANGOBAR_MAX_CUSTOM];
  ModuleStyle st_overview, st_separator, st_tray, st_bar, st_bar_sel;
  ModuleStyle st_workspaces; // whole tag group (#workspaces)
  int ws_gap[3]; // #workspaces gap per container ("#modules-left #workspaces")
  ModuleStyle st_box[3]; // #modules-left / -center / -right
  bool box_on[3]; // has rules
  ModuleStyle st_tags_base;  // plain #tags rule: what match(#tags) refers to
  // match(#id) targets, by StyleSheet.match_ids index; NULL = unknown module
  ModuleStyle *match_tgt[MANGOBAR_MAX_MATCH_IDS];
  bool ws_group;             // #workspaces has rules: draw the group box
  int bar_top;
  uint32_t bar_h;
  uint32_t bar_left, bar_right;
  char brightness_dev[64];
  bool brightness_dev_init;
  MangoConfigProfile *profile;
} ProfileRuntime;

static StyleSheet g_style_sheet;
static cairo_t *bar_bg_cr; // cairo context for module backgrounds
static ProfileRuntime *g_rt; // profile runtime for the bar being drawn
static MangoConfigSet g_config_set;
static ProfileRuntime *g_runtimes; // one per profile, indexed by pointer diff

static const char *const box_ids[3] = {"modules-left", "modules-center",
                                       "modules-right"};

// ---------- match(#module) ----------
// Style of the module a match(#id) refers to; the one place that maps a CSS
// id to its ModuleStyle. #tags is its plain rule (not one tag state), and
// every battery#<name> shares #battery. NULL for an unknown module.
static ModuleStyle *match_target_style(ProfileRuntime *rt, const char *id) {
  static const struct {
    const char *id;
    size_t off;
  } tbl[] = {
      {"tags", offsetof(ProfileRuntime, st_tags_base)},
      {"workspaces", offsetof(ProfileRuntime, st_workspaces)},
      {"modules-left", offsetof(ProfileRuntime, st_box[0])},
      {"modules-center", offsetof(ProfileRuntime, st_box[1])},
      {"modules-right", offsetof(ProfileRuntime, st_box[2])},
      {"overview", offsetof(ProfileRuntime, st_overview)},
      {"layout", offsetof(ProfileRuntime, st_layout)},
      {"title", offsetof(ProfileRuntime, st_title)},
      {"clock", offsetof(ProfileRuntime, st_clock)},
      {"clock.date", offsetof(ProfileRuntime, st_clock_date)},
      {"cpu", offsetof(ProfileRuntime, st_cpu)},
      {"mem", offsetof(ProfileRuntime, st_mem)},
      {"brightness", offsetof(ProfileRuntime, st_brightness)},
      {"wireplumber", offsetof(ProfileRuntime, st_wireplumber)},
      {"keymode", offsetof(ProfileRuntime, st_keymode)},
      {"mpd", offsetof(ProfileRuntime, st_mpd)},
      {"keyboardlayout", offsetof(ProfileRuntime, st_keyboardlayout)},
      {"network", offsetof(ProfileRuntime, st_network)},
      {"hideclients", offsetof(ProfileRuntime, st_hide_clients)},
      {"battery", offsetof(ProfileRuntime, st_battery)},
      {"tray", offsetof(ProfileRuntime, st_tray)},
      {"separator", offsetof(ProfileRuntime, st_separator)},
  };
  for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++)
    if (strcmp(id, tbl[i].id) == 0)
      return (ModuleStyle *)((char *)rt + tbl[i].off);
  if (strncmp(id, "battery#", 8) == 0)
    return &rt->st_battery;
  if (strncmp(id, "custom-", 7) == 0 && rt->profile)
    for (int i = 0; i < rt->profile->config.custom_count; i++)
      if (strcmp(id + 7, rt->profile->config.customs[i].name) == 0)
        return &rt->st_custom[i];
  return NULL;
}

// Copy the padding / font-weight a style matches from its targets.
// `deep` first resolves targets that match something themselves (init time,
// dependency order; loops were removed by the CSS parser). At draw time the
// targets are already resolved, so state / hover overlays pass deep = false.
static void match_resolve_static(const ProfileRuntime *rt, ModuleStyle *ms,
                                 bool deep, int depth) {
  const uint8_t ref[3] = {ms->pad_l_match, ms->pad_r_match,
                          ms->font_weight_match};
  for (int k = 0; k < 3; k++) {
    if (!ref[k])
      continue;
    ModuleStyle *t = rt->match_tgt[ref[k] - 1];
    if (!t || t == ms)
      continue;
    if (deep && t->match_static && depth < MANGOBAR_MAX_MATCH_IDS)
      match_resolve_static(rt, t, true, depth + 1);
    switch (k) {
    case 0:
      ms->pad_l = t->pad_l;
      break;
    case 1:
      ms->pad_r = t->pad_r;
      break;
    default:
      memcpy(ms->font_weight, t->font_weight, sizeof(ms->font_weight));
    }
  }
  for (int k = 0; k < MV_COUNT; k++) { // colors, background, borders, ...
    if (!ms->vmatch[k])
      continue;
    ModuleStyle *t = rt->match_tgt[ms->vmatch[k] - 1];
    if (!t || t == ms)
      continue;
    if (deep && t->match_static && depth < MANGOBAR_MAX_MATCH_IDS)
      match_resolve_static(rt, t, true, depth + 1);
    switch (k) {
    case MV_BG:
    case MV_BGCOLOR:
      // The color layer of the target as drawn (its base_bg is only kept up
      // to date when a rule sets a gradient)
      ms->base_bg = t->has_img ? t->base_bg : pixman_to_rgba(&t->bg);
      if (k == MV_BG) {
        ms->has_img = t->has_img;
        ms->img_start = t->img_start;
        ms->img_end = t->img_end;
        ms->gradient_dir = t->gradient_dir;
        ms->grad_in1 = t->grad_in1;
        ms->grad_in2 = t->grad_in2;
      }
      bg_recompose(ms);
      break;
    case MV_COLOR:
      ms->fg = t->fg;
      break;
    case MV_ALIGN: // an unset align is centered for tags / layout, else left
      ms->text_align = t->text_align ? t->text_align : t->center ? 2 : 1;
      break;
    case MV_RADIUS:
      ms->radius = t->radius;
      break;
    case MV_MLEFT:
      ms->margin_l = t->margin_l;
      break;
    case MV_MRIGHT:
      ms->margin_r = t->margin_r;
      break;
    case MV_MAXW:
      // The target's max-width; unset (0) counts as an explicit 0 (-1), so
      // the module takes no width, as `max-width: 0` does.
      ms->max_width = t->max_width > 0 ? t->max_width : -1;
      break;
    case MV_TRANS:
      ms->transition = t->transition;
      break;
    case MV_ANIM:
      ms->animation = t->animation;
      break;
    default:
      if (k >= MV_BC) {
        int i = k - MV_BC;
        ms->border_c[i] = t->border_c[i];
        if (t->border_c_set & (1u << i))
          ms->border_c_set |= (unsigned char)(1u << i);
        else
          ms->border_c_set &= (unsigned char)~(1u << i);
      } else {
        ms->border_w[k - MV_BW] = t->border_w[k - MV_BW];
      }
    }
  }
}

// Draw-time overlays (state / hover rules) can bring a match() in.
static inline void match_refresh(ModuleStyle *ms) {
  if (ms->match_static)
    match_resolve_static(g_rt, ms, false, 0);
}
