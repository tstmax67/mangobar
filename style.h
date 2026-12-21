#ifndef MANGOBAR_STYLE_H
#define MANGOBAR_STYLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MANGOBAR_MAX_STYLE_RULES 512
#define MANGOBAR_MAX_SELECTORS 16
#define MANGOBAR_MAX_VARS 64
// Distinct `match(#module)` targets in one style sheet (further ones are ignored)
#define MANGOBAR_MAX_MATCH_IDS 16
// match() dependency graphs use 32-bit adjacency masks (+1 synthetic node)
_Static_assert(MANGOBAR_MAX_MATCH_IDS + 1 <= 32, "match() bitmask too small");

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

// match(#module) kinds that copy a value at load time (Style.vmatch[])
enum {
    MV_BG,      // background: the whole background (color + gradient)
    MV_BGCOLOR, // background-color: only the color layer
    MV_COLOR,   // color
    MV_ALIGN,   // text-align
    MV_RADIUS,  // border-radius
    MV_MLEFT,   // margin-left (also `margin`)
    MV_MRIGHT,  // margin-right (also `margin`)
    MV_MAXW,    // max-width
    MV_TRANS,   // transition
    MV_ANIM,    // animation
    MV_BW,      // border width, 4 sides (top, right, bottom, left)
    MV_BC = MV_BW + 4, // border color, 4 sides
    MV_COUNT = MV_BC + 4
};

enum { AN_NAME = 1, AN_DUR = 2, AN_DELAY = 4, AN_ITER = 8, AN_DIR = 16,
       AN_EASE = 32, AN_ALL = 63 };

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
    int padding_top;
    int padding_bottom;
    int margin_left;
    int margin_right;
    int margin_top;    // #tray-popup only
    int margin_bottom; // #tray-popup only
    int gap; // space between children (containers, #workspaces)
    int radius; // corner radius; -1 = pill, >=0 explicit (0 = square)
    int min_width; // minimum module width
    int max_width; // maximum content width (text is ellipsized); 0 = none, -1 = explicit 0
    int width; // fixed content width; 0 = auto, -1 = explicit 0 (module takes 0 width)
    int text_align; // 1=left 2=center 3=right (valid when text_align_set)
    bool color_set;
    bool background_set;
    bool border_color_set;
    bool padding_left_set;
    bool padding_right_set;
    bool padding_top_set;
    bool padding_bottom_set;
    bool margin_left_set;
    bool margin_right_set;
    bool margin_top_set, margin_bottom_set;
    bool gap_set;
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
    // Which animation sub-properties were set (AN_* bits): each one is merged
    // on its own, so a later rule replaces only what it sets.
    unsigned char anim_mask;
    char font_weight[24]; // per-rule font-weight; empty = inherit the global one
    bool font_weight_set;
    double font_size; // per-module / per-container font-size (px); 0 = inherit
    bool font_size_set;
    // match(#module): 1 + index into StyleSheet.match_ids, 0 = none. A match
    // is never stored as a number; it wins over a number set before it, and
    // a number set after it clears it. The other half of the property (the
    // *_set flag and the value) keeps the previous value for a failed match.
    unsigned char width_match, min_width_match;
    unsigned char padding_left_match, padding_right_match;
    unsigned char font_weight_match;
    unsigned char vmatch[MV_COUNT]; // same encoding, indexed by MV_*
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
    bool user; // from the user stylesheet (always beats built-in rules)
    Style style;
} StyleRule;

// rules and keyframes are heap arrays, so a sheet costs what it uses: free it
// with style_sheet_destroy(). A struct copy moves ownership of the arrays.
typedef struct {
    StyleRule *rules; // at most MANGOBAR_MAX_STYLE_RULES
    int rule_count, rule_cap;
    Keyframes *keyframes; // at most MANGOBAR_MAX_KEYFRAMES
    int keyframes_count, keyframes_cap;
    bool oom; // a rule or keyframes block was dropped: out of memory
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
    // Targets of match(#module), interned (the Style *_match fields index it)
    char match_ids[MANGOBAR_MAX_MATCH_IDS][48];
    int match_count;
    bool match_width; // some rule has a width / min-width match()
    bool loaded;
    bool has_user; // some rules come from a user stylesheet
} StyleSheet;

// Init style sheet (zeroed). Does not free: destroy a used sheet first.
void style_sheet_init(StyleSheet *ss);
// Free the sheet's arrays and zero it.
void style_sheet_destroy(StyleSheet *ss);

// Load CSS from file; 0 on success, -1 on failure
int style_sheet_load(StyleSheet *ss, const char *path);
// Load `path` on top of the rules already in `ss` (the built-in sheet). User
// rules are a layer above the built-in ones: every style is resolved over the
// built-in rules first, then the user rules, so a user "#bar" beats the
// built-in "#bar.sel" and a user "#custom-module" beats a built-in
// "#modules-left *".
int style_sheet_load_over(StyleSheet *ss, const char *path);
// Files read by the last style_sheet_load(): the sheet itself plus every
// @import. Paths are tilde-expanded.
int style_loaded_file_count(void);
const char *style_loaded_file(int i);
// Parse CSS text into the style sheet; returns 0 on success
int style_sheet_parse(StyleSheet *ss, const char *buf);

// Resolve final style for module+state in cascade order:
// "*", "#module", "#module.state"; later rules override earlier ones
Style style_resolve(const StyleSheet *ss, const char *module, const char *state);

// Like style_resolve(), with the scoped wildcard "#<container> *" applied
// between "*" and "#module" (container: "modules-left" / "-center" /
// "-right", or NULL). "#bar *" does not reach modules: it styles the
// containers themselves (style_resolve_box).
Style style_resolve_in_container(const StyleSheet *ss, const char *container,
                                 const char *module, const char *state);

// Only the "#<container> *:state" rules (e.g. :hover).
Style style_resolve_container_state(const StyleSheet *ss,
                                    const char *container, const char *state);

// Style of a container box (container: "modules-left" / "-center" /
// "-right"): "#bar *", then the "#<container>" rules. "*" does not apply.
Style style_resolve_box(const StyleSheet *ss, const char *container);

// Properties a selector takes from "*" (style_resolve_star).
enum { STAR_GAP = 1, STAR_COLOR = 2, STAR_BG = 4, STAR_BORDER = 8,
       STAR_RADIUS = 16, STAR_PAD = 32, STAR_MARGIN = 64, STAR_SIZE = 128,
       STAR_ALIGN = 256, STAR_MOTION = 512 };
// Everything a container / #workspaces group box can use.
#define STAR_BOX (STAR_GAP | STAR_BG | STAR_BORDER | STAR_RADIUS | STAR_PAD | \
                  STAR_MARGIN | STAR_SIZE | STAR_MOTION)
Style style_resolve_star(const StyleSheet *ss, unsigned caps);

// True when the sheet has a "#bar *" rule (every container gets a box).
bool style_has_bar_star(const StyleSheet *ss);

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

// Build a fontconfig font string from CSS font settings.
// Returns fallback when no font is set. Static buffer.
const char *style_font_string(const StyleSheet *ss, const char *fallback);
// Copy `base` with its size=/pixelsize= set to `size` (0 = keep) times `scale`.
void style_font_with_size(const char *base, double size, int scale, char *out,
                          size_t outsz);
// Rewrite the style=/weight= parts of a fontconfig font name for another weight.
void style_font_with_weight(const char *base, const char *weight, char *out,
                            size_t outsz);

// Target module id of a match() reference (`m` = 1 + index, as stored in the
// Style *_match fields); NULL for 0 / out of range.
const char *style_match_id(const StyleSheet *ss, int m);

// True when `s` sets MV_* property `k` to a number / color (a plain value,
// not a match()): such a value replaces a match() of the same property.
bool style_sets_numeric(const Style *s, int k);

// Print "mangobar: <msg>" to stderr, once per distinct message for the whole
// run (so redraws and reloads never repeat a warning).
void style_warn_once(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Find default style file path; 0 found (fills out), -1 not found
int style_find_default_path(char *out, size_t outsz);

#endif
