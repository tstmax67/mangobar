#ifndef MANGOBAR_ANIM_H
#define MANGOBAR_ANIM_H

// CSS transitions and @keyframes animations for module styles.

#include <pixman.h>
#include <stdbool.h>
#include <stdint.h>

#include "style.h"

typedef struct {
  pixman_color_t fg, bg;
  pixman_color_t gradient_end;
  bool bg_gradient;
  // CSS layers that bg / gradient_end are composed from (0xRRGGBBAA)
  uint32_t base_bg, img_start, img_end;
  bool has_img;
  float grad_in1, grad_in2; // stop insets (0..1) from the start / end
  int gradient_dir; // 0=to bottom 1=to top 2=to left 3=to right
  int pad_l, pad_r;
  int margin_l, margin_r;
  int gap; // space between children (containers, #workspaces)
  int radius; // -1=pill, >=0 explicit radius (0=square)
  int min_width; // minimum content width (no padding / margins)
  int hold_w;    // content width kept while "format-hover" shows, not animated
  int outer_min; // minimum outer width (tag / layout buttons), not animated
  int max_width; // maximum content width, 0 = none
  int width; // fixed content width (no padding / margins), 0 = auto
  int text_align; // 0=default (tags/layout centered, others left) 1=left 2=center 3=right
  bool center; // center text (tag buttons)
  int border_w[4]; // top, right, bottom, left (px); 0 = none
  pixman_color_t border_c[4];
  unsigned char border_c_set; // bit per side; unset = text color
  TransitionList transition;
  AnimationSpec animation;
  char font_weight[24]; // "" = the bar's global weight
  double font_size;     // 0 = the bar's global size
  bool keep_empty; // draw the box even when the text is empty
  // match(#module) references (1 + index into the style sheet's match ids, 0 =
  // none), see style.h. Never drawn: the bar copies the target's value in.
  uint8_t width_match, min_width_match, pad_l_match, pad_r_match;
  uint8_t font_weight_match;
  uint8_t vmatch[MV_COUNT]; // color / background / border / ... (MV_*)
  bool match_static; // padding, font-weight, colors, ... match(): init time
  bool match_dim;    // width / min-width match(): resolved per layout pass
} ModuleStyle;

#define ANIM_MAX_SLOTS 64
#define ANIM_PROPS 9
#define ANIM_VALUES 18

typedef struct {
  bool active;
  uint64_t start;
  TransitionItem spec;
} AnimTrack;

typedef struct {
  char ident[112];
  bool used, seen;
  double to[ANIM_VALUES];    // latest target
  double from[ANIM_VALUES];  // transition start values
  double shown[ANIM_VALUES]; // values drawn last frame
  int gradient_dir;
  AnimTrack track[ANIM_PROPS];
  char anim_name[32];
  uint64_t anim_start;
} AnimSlot;

typedef struct {
  AnimSlot slots[ANIM_MAX_SLOTS];
  bool running; // another frame is needed
} AnimState;

void anim_frame_begin(AnimState *as);
// Write the style to draw now into *out. `ident` must be stable across frames.
void anim_apply(AnimState *as, const StyleSheet *ss, const char *ident,
                const ModuleStyle *target, int height, uint64_t now,
                ModuleStyle *out);
// Forget modules that were not drawn in this frame.
void anim_frame_end(AnimState *as);

#endif
