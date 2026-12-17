#define _GNU_SOURCE
#include <math.h>
#include "style.h"

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MANGOBAR_MAX_IMPORT_DEPTH 8
#define MANGOBAR_MAX_LOADED_FILES 32

static void apply_rule(Style *dst, const StyleRule *r);
static int style_parse_internal(StyleSheet *ss, const char *buf,
                                const char *base_dir, char (*stack)[PATH_MAX],
                                int depth);
static int style_load_recursive(StyleSheet *ss, const char *path,
                                char (*stack)[PATH_MAX], int depth);

// The implementation is split across css/*.inc.c. These are not separate
// translation units: they are included here, in this order, so static linkage
// and inlining work as in a single file. Don't add them to meson.build.
#include "css/values.inc.c" // file import, colors, gradients

#include "css/motion.inc.c" // transition and animation

#include "css/box_rules.inc.c" // borders and match() declarations

#include "css/parser.inc.c" // declarations, selectors, keyframes

#include "css/loader.inc.c" // match() loop checks, loading

#include "css/resolve.inc.c" // cascade, fonts, lookup
