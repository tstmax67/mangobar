#ifndef MANGOBAR_STYLE_H
#define MANGOBAR_STYLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MANGOBAR_MAX_STYLE_RULES 512
#define MANGOBAR_MAX_SELECTORS 16
#define MANGOBAR_MAX_VARS 64

#define MANGOBAR_MAX_TRANSITIONS 4
#define MANGOBAR_MAX_KEYFRAMES 16
#define MANGOBAR_MAX_FRAMES 8

// Timing function: cubic-bezier(x1,y1,x2,y2), or steps() when steps > 0
typedef struct {
    double x1, y1, x2, y2;
    int steps;
    bool step_start;
} Easing;

typedef struct {
    unsigned props; // bit per animatable property (see anim.c)
    int duration_ms, delay_ms;
    Easing easing;
} TransitionItem;

typedef struct {
    TransitionItem items[MANGOBAR_MAX_TRANSITIONS];
    int count;
} TransitionList;

typedef struct {
    char name[32]; // empty = none
    int duration_ms, delay_ms;
    int iterations; // -1 = infinite
    int direction; // 0=normal 1=reverse 2=alternate 3=alternate-reverse
    Easing easing;
} AnimationSpec;

// Single style declaration block
typedef struct {
    uint32_t color; // ARGB foreground
    uint32_t background; // ARGB background
    uint32_t gradient_start; // the gradient is a layer over `background`
    bool image_set;          // gradient layer set (or cleared)
    uint32_t gradient_end; // ARGB end color for linear-gradient backgrounds
    float grad_in1, grad_in2; // stop insets (0..1) from the start / end
    int gradient_dir; // 0=to bottom (default) 1=to top 2=to left 3=to right
    bool bg_gradient; // background is a linear gradient (start = background)
    uint32_t border_color; // ARGB border (menu)
    int padding_left;
    int padding_right;
    int margin_top;
    int margin_left;
    int margin_right;
    int radius; // corner radius; -1 = pill, >=0 explicit (0 = square)
    int min_width; // minimum module width
    int max_width; // maximum module width (text is ellipsized); 0 = none
    int width; // fixed outer width (border-box, incl. margins); 0 = auto
    int text_align; // 1=left 2=center 3=right (valid when text_align_set)
    bool color_set;
    bool background_set;
    bool border_color_set;
    bool padding_left_set;
    bool padding_right_set;
    bool margin_top_set;
    bool margin_left_set;
    bool margin_right_set;
    bool radius_set;
    bool min_width_set;
    bool max_width_set;
    bool width_set;
    bool text_align_set;
    // Per-side borders, index 0=top 1=right 2=bottom 3=left. Colors are
    // 0xRRGGBBAA; the *_set masks hold one bit per side.
    int border_w[4];
    uint32_t border_c[4];
    unsigned char border_w_set;
    unsigned char border_c_set;
    TransitionList transition;
    AnimationSpec animation;
    bool transition_set;
    bool animation_set;
    char font_weight[24]; // per-rule font-weight; empty = inherit the global one
    bool font_weight_set;
} Style;

typedef struct {
    double offset; // 0..1
    Style style;
} KeyFrame;

typedef struct {
    char name[32];
    KeyFrame frames[MANGOBAR_MAX_FRAMES];
    int count; // sorted by offset
} Keyframes;

// One selector rule
typedef struct {
    char module[32]; // module name, "*" = all
    char state[64]; // state (active/occupied/urgent/...), empty = none
    char parent[32]; // scoping ancestor from "#parent #module" / "#parent > #module"
    // #tooltip font overrides carried by a scoped rule (0/empty = unset)
    int tip_font_size;
    char tip_font_family[128];
    char tip_font_weight[32];
    Style style;
} StyleRule;

typedef struct {
    StyleRule rules[MANGOBAR_MAX_STYLE_RULES];
    int rule_count;
    Keyframes keyframes[MANGOBAR_MAX_KEYFRAMES];
    int keyframes_count;
    // Global font settings (last font-* wins)
    char font_family[128];
    double font_size; // 0 = unset
    char font_weight[32]; // global weight (from `*` / #bar); empty = unset
    char menu_font_weight[32]; // `menu` rules; empty = follow the global one
    bool font_set;
    // CSS variables (@define-color)
    char var_names[MANGOBAR_MAX_VARS][64];
    char var_values[MANGOBAR_MAX_VARS][64];
    int var_count;
    // Tray context menu styles
    Style menu;
    Style menuitem;
    Style menuitem_hover;
    int menu_font_size; // 0 = use default
    // #tooltip font overrides (empty/0 = follow the global font)
    int tooltip_font_size;
    char tooltip_font_family[128];
    char tooltip_font_weight[32];
    int menu_radius; // 0 = use default 10
    bool loaded;
} StyleSheet;

// Init style sheet (zeroed)
void style_sheet_init(StyleSheet *ss);

// Load CSS from file; 0 on success, -1 on failure
int style_sheet_load(StyleSheet *ss, const char *path);
// Files read by the last style_sheet_load(): the sheet itself plus every
// @import. Paths are tilde-expanded.
int style_loaded_file_count(void);
const char *style_loaded_file(int i);
// Parse CSS text into the style sheet; returns 0 on success
int style_sheet_parse(StyleSheet *ss, const char *buf);

// Resolve final style for module+state in cascade order:
// "*", "#module", "#module.state"; later rules override earlier ones
Style style_resolve(const StyleSheet *ss, const char *module, const char *state);

// Resolve only the #module / #module.state rules (skip "*"), so aliases like
// #workspaces can be overlaid without re-applying the global defaults.
Style style_resolve_module_only(const StyleSheet *ss, const char *module,
                                const char *state);

// Only the "#module:state" rules (no base rules), e.g. "#cpu:hover".
Style style_resolve_state_only(const StyleSheet *ss, const char *module,
                               const char *state);

// Like style_resolve_module_only(), then overlays the rules scoped to `parent`
// (selectors such as "#cpu #tooltip" or "#cpu > #tooltip").
Style style_resolve_scoped(const StyleSheet *ss, const char *parent,
                           const char *module, const char *state);

// Overlay the font settings of "#parent #tooltip" rules onto *size/*family/
// *weight (callers pre-load the global #tooltip values).
void style_tooltip_font(const StyleSheet *ss, const char *parent, int *size,
                        const char **family, const char **weight);

// Overlay `over` on top of `base`: fields set in `over` replace base values.
Style style_overlay(const Style *base, const Style *over);

// Unset in `dst` every property that `by` sets, so that overlaying `dst`
// afterwards leaves those properties alone.
void style_mask(Style *dst, const Style *by);

// Rules of `module` whose classes (".a", ".a.b", ".a:not(.b)") match the active
// `classes`. `hover` selects the ":hover" rules instead of the normal ones.
Style style_resolve_classes(const StyleSheet *ss, const char *module,
                            const char *const *classes, int count, bool hover);

// Composite color `top` over `bottom` (both 0xRRGGBBAA).
uint32_t style_over(uint32_t top, uint32_t bottom);

// Fall back to the gradient's first color when no background color is set.
void style_solid_bg(Style *s);

// Build an fcft font string from CSS font settings.
// Returns fallback when no font is set. Static buffer.
const char *style_font_string(const StyleSheet *ss, const char *fallback);
// Rewrite the style=/weight= parts of an fcft font name for another weight.
void style_font_with_weight(const char *base, const char *weight, char *out,
                            size_t outsz);

// Find default style file path; 0 found (fills out), -1 not found
int style_find_default_path(char *out, size_t outsz);

#endif
