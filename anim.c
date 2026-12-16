#include "anim.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// Value layout: fg[0..3] bg[4..7] gradient_end[8..11] then one value each.
static const struct {
  int off, len;
} prop_range[ANIM_PROPS] = {{0, 4},  {4, 8},  {12, 1}, {13, 1}, {14, 1},
                            {15, 1}, {16, 1}, {17, 1}, {0, 0}};
enum { P_FG, P_BG, P_RADIUS, P_PADL, P_PADR, P_MARL, P_MARR, P_MINW };

// Colors are interpolated with premultiplied alpha, as CSS does.
static void put_color(double *v, double r, double g, double b, double a) {
  v[0] = r * a;
  v[1] = g * a;
  v[2] = b * a;
  v[3] = a;
}

static void put_pixman(double *v, const pixman_color_t *c) {
  put_color(v, c->red / 65535.0, c->green / 65535.0, c->blue / 65535.0,
            c->alpha / 65535.0);
}

static void put_rgba(double *v, uint32_t c) {
  put_color(v, ((c >> 24) & 0xff) / 255.0, ((c >> 16) & 0xff) / 255.0,
            ((c >> 8) & 0xff) / 255.0, (c & 0xff) / 255.0);
}

static uint16_t channel(double x) {
  if (x < 0)
    x = 0;
  if (x > 1)
    x = 1;
  return (uint16_t)(x * 65535.0 + 0.5);
}

static void get_pixman(const double *v, pixman_color_t *c) {
  double a = v[3] > 0 ? v[3] : 0;
  c->red = channel(a > 0 ? v[0] / a : 0);
  c->green = channel(a > 0 ? v[1] / a : 0);
  c->blue = channel(a > 0 ? v[2] / a : 0);
  c->alpha = channel(a);
}

// -1 (pill) and oversized radii become half the height so they interpolate.
static double radius_px(int r, int height) {
  return r < 0 || r > height / 2 ? height / 2 : r;
}

static void unpack(const ModuleStyle *st, int height, double *v) {
  put_pixman(v, &st->fg);
  put_pixman(v + 4, &st->bg);
  put_pixman(v + 8, st->bg_gradient ? &st->gradient_end : &st->bg);
  v[12] = radius_px(st->radius, height);
  v[13] = st->pad_l;
  v[14] = st->pad_r;
  v[15] = st->margin_l;
  v[16] = st->margin_r;
  v[17] = st->min_width;
}

static double bezier(double a, double b, double t) {
  double u = 1 - t;
  return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t;
}

static double ease(const Easing *e, double t) {
  if (t <= 0)
    t = 0;
  if (t >= 1)
    return 1;
  if (e->steps > 0) {
    double s = floor(t * e->steps) + (e->step_start ? 1 : 0);
    return s / e->steps;
  }
  if (e->x1 == e->y1 && e->x2 == e->y2) // linear
    return t;
  double m = t;
  for (int i = 0; i < 4; i++) { // Newton: converges in 1-3 steps
    double x = bezier(e->x1, e->x2, m) - t;
    if (fabs(x) < 1e-6)
      return bezier(e->y1, e->y2, m);
    double u = 1 - m;
    double d = 3 * u * u * e->x1 + 6 * u * m * (e->x2 - e->x1) +
               3 * m * m * (1 - e->x2);
    if (fabs(d) < 1e-6)
      break;
    m -= x / d;
  }
  double lo = 0, hi = 1;
  m = t;
  for (int i = 0; i < 20; i++) { // fallback: bisection
    m = (lo + hi) / 2;
    if (bezier(e->x1, e->x2, m) < t)
      lo = m;
    else
      hi = m;
  }
  return bezier(e->y1, e->y2, m);
}

static const Keyframes *find_keyframes(const StyleSheet *ss, const char *name) {
  for (int i = ss->keyframes_count - 1; i >= 0; i--)
    if (strcmp(ss->keyframes[i].name, name) == 0)
      return &ss->keyframes[i];
  return NULL;
}

// Read property p of one keyframe into v; false if the frame doesn't set it.
static bool frame_value(const Style *s, const ModuleStyle *target, int p,
                        int height, double *v) {
  switch (p) {
  case P_FG:
    if (!s->color_set)
      return false;
    put_rgba(v, s->color);
    return true;
  case P_BG:
    if (!s->background_set && !s->image_set)
      return false;
    { // layers the frame doesn't set come from the element's own style
      uint32_t base = s->background_set ? s->background : target->base_bg;
      bool img = s->image_set ? s->bg_gradient : target->has_img;
      uint32_t c1 = s->image_set ? s->gradient_start : target->img_start;
      uint32_t c2 = s->image_set ? s->gradient_end : target->img_end;
      put_rgba(v, img ? style_over(c1, base) : base);
      put_rgba(v + 4, img ? style_over(c2, base) : base);
    }
    return true;
  case P_RADIUS:
    v[0] = radius_px(s->radius, height);
    return s->radius_set;
  case P_PADL:
    v[0] = s->padding_left;
    return s->padding_left_set;
  case P_PADR:
    v[0] = s->padding_right;
    return s->padding_right_set;
  case P_MARL:
    v[0] = s->margin_left;
    return s->margin_left_set;
  case P_MARR:
    v[0] = s->margin_right;
    return s->margin_right_set;
  case P_MINW:
    v[0] = s->min_width;
    return s->min_width_set;
  default:
    return false;
  }
}

// Overlay the keyframe values at iteration progress t (0..1) onto v.
static void sample(const Keyframes *kf, const ModuleStyle *target, const Easing *e, double t, int height,
                   double *v, int *gradient_dir) {
  for (int p = 0; p < P_MINW + 1; p++) {
    int off = prop_range[p].off, len = prop_range[p].len;
    double a[8], b[8], tmp[8];
    double at = 0, bt = 1;
    bool have = false;
    memcpy(a, v + off, sizeof(double) * (size_t)len); // implicit 0%
    memcpy(b, v + off, sizeof(double) * (size_t)len); // implicit 100%
    bool b_found = false;
    for (int i = 0; i < kf->count; i++) { // sorted by offset
      const KeyFrame *f = &kf->frames[i];
      if (!frame_value(&f->style, target, p, height, tmp))
        continue;
      have = true;
      if (f->offset <= t) {
        at = f->offset;
        memcpy(a, tmp, sizeof(double) * (size_t)len);
        if (p == P_BG && f->style.bg_gradient)
          *gradient_dir = f->style.gradient_dir;
      } else if (!b_found) {
        bt = f->offset;
        b_found = true;
        memcpy(b, tmp, sizeof(double) * (size_t)len);
      }
    }
    if (!have)
      continue;
    // Past the last keyframe with nothing after it: fade to the base at 100%.
    double k = bt > at ? ease(e, (t - at) / (bt - at)) : 0;
    for (int i = 0; i < len; i++)
      v[off + i] = a[i] + (b[i] - a[i]) * k;
  }
}

static const TransitionItem *transition_for(const TransitionList *l, int p) {
  for (int i = l->count - 1; i >= 0; i--)
    if (l->items[i].props & (1u << p))
      return &l->items[i];
  return NULL;
}

void anim_frame_begin(AnimState *as) {
  as->running = false;
  for (int i = 0; i < ANIM_MAX_SLOTS; i++)
    as->slots[i].seen = false;
}

void anim_frame_end(AnimState *as) {
  for (int i = 0; i < ANIM_MAX_SLOTS; i++)
    if (!as->slots[i].seen)
      as->slots[i].used = false;
}

void anim_apply(AnimState *as, const StyleSheet *ss, const char *ident,
                const ModuleStyle *target, int height, uint64_t now,
                ModuleStyle *out) {
  *out = *target;
  AnimSlot *s = NULL, *spare = NULL;
  for (int i = 0; i < ANIM_MAX_SLOTS; i++) {
    AnimSlot *c = &as->slots[i];
    if (c->used && strcmp(c->ident, ident) == 0) {
      s = c;
      break;
    }
    if (!c->used && !spare)
      spare = c;
  }
  double tv[ANIM_VALUES];
  unpack(target, height, tv);
  if (!s) {
    if (!spare)
      return;
    s = spare;
    memset(s, 0, sizeof(*s));
    s->used = true;
    snprintf(s->ident, sizeof(s->ident), "%s", ident);
    memcpy(s->to, tv, sizeof(tv));
    memcpy(s->shown, tv, sizeof(tv));
    s->gradient_dir = target->gradient_dir;
  }
  s->seen = true;
  if (target->bg_gradient)
    s->gradient_dir = target->gradient_dir;

  double v[ANIM_VALUES];
  memcpy(v, tv, sizeof(v));
  for (int p = 0; p <= P_MINW; p++) {
    int off = prop_range[p].off, len = prop_range[p].len;
    size_t sz = sizeof(double) * (size_t)len;
    AnimTrack *tr = &s->track[p];
    if (memcmp(s->to + off, tv + off, sz) != 0) {
      const TransitionItem *it = transition_for(&target->transition, p);
      tr->active = it && it->duration_ms + it->delay_ms > 0;
      if (tr->active) {
        tr->spec = *it;
        tr->start = now;
        memcpy(s->from + off, s->shown + off, sz);
      }
      memcpy(s->to + off, tv + off, sz);
    }
    if (!tr->active)
      continue;
    double el = (double)(now - tr->start) - tr->spec.delay_ms;
    if (el >= tr->spec.duration_ms) {
      tr->active = false;
      continue;
    }
    double k = el <= 0 ? 0 : ease(&tr->spec.easing, el / tr->spec.duration_ms);
    for (int i = off; i < off + len; i++)
      v[i] = s->from[i] + (tv[i] - s->from[i]) * k;
    as->running = true;
  }

  int dir = s->gradient_dir;
  const AnimationSpec *a = &target->animation;
  if (strcmp(s->anim_name, a->name) != 0) {
    snprintf(s->anim_name, sizeof(s->anim_name), "%s", a->name);
    s->anim_start = now;
  }
  const Keyframes *kf = a->name[0] ? find_keyframes(ss, a->name) : NULL;
  if (kf && a->duration_ms > 0) {
    double el = (double)(now - s->anim_start) - a->delay_ms;
    double n = el / a->duration_ms;
    if (a->iterations < 0 || n < a->iterations) {
      as->running = true;
      if (el >= 0) {
        long iter = (long)n;
        double t = n - (double)iter;
        bool rev = a->direction == 1 || (a->direction == 2 && (iter & 1)) ||
                   (a->direction == 3 && !(iter & 1));
        sample(kf, target, &a->easing, rev ? 1 - t : t, height, v, &dir);
      }
    }
  }

  memcpy(s->shown, v, sizeof(v));
  get_pixman(v, &out->fg);
  get_pixman(v + 4, &out->bg);
  get_pixman(v + 8, &out->gradient_end);
  out->bg_gradient = memcmp(v + 4, v + 8, sizeof(double) * 4) != 0;
  out->gradient_dir = dir;
  if (v[12] != radius_px(target->radius, height))
    out->radius = (int)lround(v[12]);
  out->pad_l = (int)lround(v[13]);
  out->pad_r = (int)lround(v[14]);
  out->margin_l = (int)lround(v[15]);
  out->margin_r = (int)lround(v[16]);
  out->min_width = (int)lround(v[17]);
}
