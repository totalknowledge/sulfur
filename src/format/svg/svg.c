#include <sulfur/format.h>
#include "../asset_io_internal.h"
#include <sulfur/math/arithmetic.h>
#include "svg_internal.h"

#include <expat.h>

#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct svg_xml_attribute {
    char *name;
    char *value;
    struct svg_xml_attribute *next;
} svg_xml_attribute;

typedef struct svg_css_var {
    char *name;
    char *value;
} svg_css_var;

typedef struct svg_node_style_cache {
    uint64_t revision;
    sulfur_svg_computed_style style;
    svg_css_var *vars;
    size_t var_count;
} svg_node_style_cache;

struct sulfur_svg_node {
    char *name;
    const char *local_name;
    bool is_svg_ns;
    char *text;
    size_t text_length;
    size_t text_capacity;
    size_t text_offset_before;
    svg_xml_attribute *attributes;
    struct sulfur_svg_node *parent;
    struct sulfur_svg_node *children;
    struct sulfur_svg_node *last_child;
    struct sulfur_svg_node *next;
    svg_node_style_cache *cache;
};

typedef enum svg_css_combinator {
    SVG_CSS_COMB_NONE = 0,
    SVG_CSS_COMB_DESCENDANT,
    SVG_CSS_COMB_CHILD,
} svg_css_combinator;

typedef struct svg_css_attr_match {
    char *name;
    char *value;
} svg_css_attr_match;

typedef struct svg_css_compound {
    char *tag;
    bool universal;
    char **ids;
    size_t id_count;
    char **classes;
    size_t class_count;
    svg_css_attr_match *attrs;
    size_t attr_count;
    svg_css_combinator combinator_to_parent;
} svg_css_compound;

typedef struct svg_css_decl {
    char *name;
    char *value;
    bool important;
} svg_css_decl;

typedef struct svg_css_rule {
    svg_css_compound *chain;
    size_t chain_count;
    uint32_t specificity;
    uint32_t order;
    svg_css_decl *decls;
    size_t decl_count;
} svg_css_rule;

typedef struct svg_css_sheet {
    svg_css_rule *rules;
    size_t count;
    size_t capacity;
} svg_css_sheet;

typedef struct svg_xml_state {
    XML_Parser parser;
    sulfur_svg_node *root;
    sulfur_svg_node *current;
    size_t retained_bytes;
    size_t element_count;
    size_t identifier_count;
    size_t depth;
    sulfur_status status;
    const sulfur_svg_configuration *config;
    char diagnostic[256];
} svg_xml_state;

struct sulfur_svg {
    sulfur_svg_node *document;
    sulfur_svg_node **id_index;
    size_t id_index_capacity;
    size_t base_retained_bytes;
    sulfur_svg_configuration config;
    sulfur_svg_information info;
    char *stylesheet, *source;
    svg_css_sheet doc_sheet;
    svg_css_sheet ext_sheet;
    uint64_t revision;
    char diagnostic[256];
};

static bool svg_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static char svg_tolower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int svg_strcasecmp(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        int ca = (unsigned char)svg_tolower(*a);
        int cb = (unsigned char)svg_tolower(*b);
        if (ca != cb) {
            return ca - cb;
        }
        ++a;
        ++b;
    }
    return (int)(unsigned char)svg_tolower(*a) -
           (int)(unsigned char)svg_tolower(*b);
}

static int svg_strncasecmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0U; i < n; ++i) {
        int ca = (unsigned char)svg_tolower(a[i]);
        int cb = (unsigned char)svg_tolower(b[i]);
        if (ca != cb || a[i] == '\0') {
            return ca - cb;
        }
    }
    return 0;
}

static char *svg_strndup_plain(const char *src, size_t len)
{
    char *out = malloc(len + 1U);
    if (out == NULL) {
        return NULL;
    }
    if (len > 0U) {
        memcpy(out, src, len);
    }
    out[len] = '\0';
    return out;
}

static void svg_set_diag(char dst[256], const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    (void)vsnprintf(dst, 256U, fmt, args);
    va_end(args);
}

bool sulfur_svg_parse_number(const char *text, double *value, const char **end)
{
    if (text == NULL || value == NULL) {
        return false;
    }
    const char *p = text;
    bool neg = false;
    if (*p == '+' || *p == '-') {
        neg = (*p == '-');
        ++p;
    }
    uint64_t mantissa = 0U;
    size_t sig_digits = 0U;
    size_t total_digits = 0U;
    int64_t exp10 = 0;

    while (*p >= '0' && *p <= '9') {
        ++total_digits;
        if (mantissa != 0U || *p != '0') {
            if (sig_digits < 19U) {
                mantissa = mantissa * 10U + (uint64_t)(*p - '0');
                ++sig_digits;
            } else {
                ++exp10;
            }
        }
        ++p;
    }
    if (*p == '.') {
        ++p;
        while (*p >= '0' && *p <= '9') {
            ++total_digits;
            if (mantissa != 0U || *p != '0') {
                if (sig_digits < 19U) {
                    mantissa = mantissa * 10U + (uint64_t)(*p - '0');
                    ++sig_digits;
                    --exp10;
                }
            } else {
                --exp10;
            }
            ++p;
        }
    }
    if (total_digits == 0U) {
        return false;
    }
    const char *after_mantissa = p;
    if (*p == 'e' || *p == 'E') {
        const char *ep = p + 1;
        bool exp_neg = false;
        if (*ep == '+' || *ep == '-') {
            exp_neg = (*ep == '-');
            ++ep;
        }
        if (*ep >= '0' && *ep <= '9') {
            int64_t parsed_exp = 0;
            while (*ep >= '0' && *ep <= '9') {
                if (parsed_exp < 10000) {
                    parsed_exp = parsed_exp * 10 + (*ep - '0');
                }
                ++ep;
            }
            exp10 += exp_neg ? -parsed_exp : parsed_exp;
            p = ep;
        } else {
            p = after_mantissa;
        }
    }

    double result = 0.0;
    if (mantissa != 0U) {
        if (exp10 > 308) {
            return false;
        }
        if (exp10 < -340) {
            result = 0.0;
        } else {
            result = (double)mantissa;
            static const double pow10_table[23] = {
                1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22,
            };
            if (exp10 >= 0 && exp10 <= 22) {
                result *= pow10_table[exp10];
            } else if (exp10 < 0 && exp10 >= -22) {
                result /= pow10_table[-exp10];
            } else {
                result *= pow(10.0, (double)exp10);
            }
        }
    }
    if (!isfinite(result)) {
        return false;
    }
    *value = neg ? -result : result;
    if (end != NULL) {
        *end = p;
    }
    return true;
}

bool sulfur_svg_parse_length(const char *text, bool allow_negative,
                             sulfur_svg_length *out)
{
    if (text == NULL || out == NULL) {
        return false;
    }
    while (svg_is_space(*text)) {
        ++text;
    }
    const char *end = NULL;
    double value = 0.0;
    if (!sulfur_svg_parse_number(text, &value, &end)) {
        return false;
    }
    if (!allow_negative && value < 0.0) {
        return false;
    }
    while (svg_is_space(*end)) {
        ++end;
    }
    const char *unit_end = end + strlen(end);
    while (unit_end > end && svg_is_space(unit_end[-1])) {
        --unit_end;
    }
    size_t unit_len = (size_t)(unit_end - end);
    sulfur_svg_unit unit = SULFUR_SVG_UNIT_UNKNOWN;
    if (unit_len == 0U || (unit_len == 2U && svg_strncasecmp(end, "px", 2U) == 0)) {
        unit = SULFUR_SVG_UNIT_PX;
    } else if (unit_len == 1U && *end == '%') {
        unit = SULFUR_SVG_UNIT_PERCENT;
    } else if (unit_len == 2U && svg_strncasecmp(end, "em", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_EM;
    } else if (unit_len == 2U && svg_strncasecmp(end, "ex", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_EX;
    } else if (unit_len == 2U && svg_strncasecmp(end, "in", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_IN;
    } else if (unit_len == 2U && svg_strncasecmp(end, "cm", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_CM;
    } else if (unit_len == 2U && svg_strncasecmp(end, "mm", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_MM;
    } else if (unit_len == 2U && svg_strncasecmp(end, "pt", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_PT;
    } else if (unit_len == 2U && svg_strncasecmp(end, "pc", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_PC;
    } else if (unit_len == 2U && svg_strncasecmp(end, "ch", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_CH;
    } else {
        return false;
    }
    *out = (sulfur_svg_length){.value = value, .unit = unit};
    return true;
}

double sulfur_svg_viewport_diag(double vw, double vh)
{
    return hypot(vw, vh) / 1.4142135623730950488;
}

double sulfur_svg_resolve_length(sulfur_svg_length len, double dpi,
                                 double font_size, double ref_extent)
{
    if (dpi <= 0.0 || !isfinite(dpi)) {
        dpi = 96.0;
    }
    if (font_size <= 0.0 || !isfinite(font_size)) {
        font_size = 16.0;
    }
    switch (len.unit) {
    case SULFUR_SVG_UNIT_PX:
        return len.value;
    case SULFUR_SVG_UNIT_PERCENT:
        return len.value * 0.01 * ref_extent;
    case SULFUR_SVG_UNIT_EM:
        return len.value * font_size;
    case SULFUR_SVG_UNIT_EX:
    case SULFUR_SVG_UNIT_CH:
        return len.value * font_size * 0.5;
    case SULFUR_SVG_UNIT_IN:
        return len.value * dpi;
    case SULFUR_SVG_UNIT_CM:
        return len.value * (dpi / 2.54);
    case SULFUR_SVG_UNIT_MM:
        return len.value * (dpi / 25.4);
    case SULFUR_SVG_UNIT_PT:
        return len.value * (dpi / 72.0);
    case SULFUR_SVG_UNIT_PC:
        return len.value * (dpi / 6.0);
    default:
        return 0.0;
    }
}

bool sulfur_svg_attr_has(const sulfur_svg_node *node, const char *name)
{
    return sulfur_svg_node_attribute(node, name) != NULL;
}

double sulfur_svg_attr_length(const sulfur_svg_node *node, const char *name,
                              double dpi, double font_size, double ref_extent,
                              double fallback)
{
    const char *val = sulfur_svg_node_attribute(node, name);
    if (val == NULL) {
        return fallback;
    }
    sulfur_svg_length len;
    if (!sulfur_svg_parse_length(val, true, &len)) {
        return fallback;
    }
    return sulfur_svg_resolve_length(len, dpi, font_size, ref_extent);
}

typedef struct svg_named_color {
    const char *name;
    uint32_t rgb;
} svg_named_color;

static const svg_named_color k_named_colors[] = {
    {"aliceblue", 0xf0f8ffU},            {"antiquewhite", 0xfaebd7U},
    {"aqua", 0x00ffffU},                 {"aquamarine", 0x7fffd4U},
    {"azure", 0xf0ffffU},                {"beige", 0xf5f5dcU},
    {"bisque", 0xffe4c4U},               {"black", 0x000000U},
    {"blanchedalmond", 0xffebcdU},       {"blue", 0x0000ffU},
    {"blueviolet", 0x8a2be2U},           {"brown", 0xa52a2aU},
    {"burlywood", 0xdeb887U},            {"cadetblue", 0x5f9ea0U},
    {"chartreuse", 0x7fff00U},           {"chocolate", 0xd2691eU},
    {"coral", 0xff7f50U},                {"cornflowerblue", 0x6495edU},
    {"cornsilk", 0xfff8dcU},             {"crimson", 0xdc143cU},
    {"cyan", 0x00ffffU},                 {"darkblue", 0x00008bU},
    {"darkcyan", 0x008b8bU},             {"darkgoldenrod", 0xb8860bU},
    {"darkgray", 0xa9a9a9U},             {"darkgreen", 0x006400U},
    {"darkgrey", 0xa9a9a9U},             {"darkkhaki", 0xbdb76bU},
    {"darkmagenta", 0x8b008bU},          {"darkolivegreen", 0x556b2fU},
    {"darkorange", 0xff8c00U},           {"darkorchid", 0x9932ccU},
    {"darkred", 0x8b0000U},              {"darksalmon", 0xe9967aU},
    {"darkseagreen", 0x8fbc8fU},         {"darkslateblue", 0x483d8bU},
    {"darkslategray", 0x2f4f4fU},        {"darkslategrey", 0x2f4f4fU},
    {"darkturquoise", 0x00ced1U},        {"darkviolet", 0x9400d3U},
    {"deeppink", 0xff1493U},             {"deepskyblue", 0x00bfffU},
    {"dimgray", 0x696969U},              {"dimgrey", 0x696969U},
    {"dodgerblue", 0x1e90ffU},           {"firebrick", 0xb22222U},
    {"floralwhite", 0xfffaf0U},          {"forestgreen", 0x228b22U},
    {"fuchsia", 0xff00ffU},              {"gainsboro", 0xdcdcdcU},
    {"ghostwhite", 0xf8f8ffU},           {"gold", 0xffd700U},
    {"goldenrod", 0xdaa520U},            {"gray", 0x808080U},
    {"green", 0x008000U},                {"greenyellow", 0xadff2fU},
    {"grey", 0x808080U},                 {"honeydew", 0xf0fff0U},
    {"hotpink", 0xff69b4U},              {"indianred", 0xcd5c5cU},
    {"indigo", 0x4b0082U},               {"ivory", 0xfffff0U},
    {"khaki", 0xf0e68cU},                {"lavender", 0xe6e6faU},
    {"lavenderblush", 0xfff0f5U},        {"lawngreen", 0x7cfc00U},
    {"lemonchiffon", 0xfffacdU},         {"lightblue", 0xadd8e6U},
    {"lightcoral", 0xf08080U},           {"lightcyan", 0xe0ffffU},
    {"lightgoldenrodyellow", 0xfafad2U}, {"lightgray", 0xd3d3d3U},
    {"lightgreen", 0x90ee90U},           {"lightgrey", 0xd3d3d3U},
    {"lightpink", 0xffb6c1U},            {"lightsalmon", 0xffa07aU},
    {"lightseagreen", 0x20b2aaU},        {"lightskyblue", 0x87cefaU},
    {"lightslategray", 0x778899U},       {"lightslategrey", 0x778899U},
    {"lightsteelblue", 0xb0c4deU},       {"lightyellow", 0xffffe0U},
    {"lime", 0x00ff00U},                 {"limegreen", 0x32cd32U},
    {"linen", 0xfaf0e6U},                {"magenta", 0xff00ffU},
    {"maroon", 0x800000U},               {"mediumaquamarine", 0x66cdaaU},
    {"mediumblue", 0x0000cdU},           {"mediumorchid", 0xba55d3U},
    {"mediumpurple", 0x9370dbU},         {"mediumseagreen", 0x3cb371U},
    {"mediumslateblue", 0x7b68eeU},      {"mediumspringgreen", 0x00fa9aU},
    {"mediumturquoise", 0x48d1ccU},      {"mediumvioletred", 0xc71585U},
    {"midnightblue", 0x191970U},         {"mintcream", 0xf5fffaU},
    {"mistyrose", 0xffe4e1U},            {"moccasin", 0xffe4b5U},
    {"navajowhite", 0xffdeadU},          {"navy", 0x000080U},
    {"oldlace", 0xfdf5e6U},              {"olive", 0x808000U},
    {"olivedrab", 0x6b8e23U},            {"orange", 0xffa500U},
    {"orangered", 0xff4500U},            {"orchid", 0xda70d6U},
    {"palegoldenrod", 0xeee8aaU},        {"palegreen", 0x98fb98U},
    {"paleturquoise", 0xafeeeeU},        {"palevioletred", 0xdb7093U},
    {"papayawhip", 0xffefd5U},           {"peachpuff", 0xffdab9U},
    {"peru", 0xcd853fU},                 {"pink", 0xffc0cbU},
    {"plum", 0xdda0ddU},                 {"powderblue", 0xb0e0e6U},
    {"purple", 0x800080U},               {"rebeccapurple", 0x663399U},
    {"red", 0xff0000U},                  {"rosybrown", 0xbc8f8fU},
    {"royalblue", 0x4169e1U},            {"saddlebrown", 0x8b4513U},
    {"salmon", 0xfa8072U},               {"sandybrown", 0xf4a460U},
    {"seagreen", 0x2e8b57U},             {"seashell", 0xfff5eeU},
    {"sienna", 0xa0522dU},               {"silver", 0xc0c0c0U},
    {"skyblue", 0x87ceebU},              {"slateblue", 0x6a5acdU},
    {"slategray", 0x708090U},            {"slategrey", 0x708090U},
    {"snow", 0xfffafaU},                 {"springgreen", 0x00ff7fU},
    {"steelblue", 0x4682b4U},            {"tan", 0xd2b48cU},
    {"teal", 0x008080U},                 {"thistle", 0xd8bfd8U},
    {"tomato", 0xff6347U},               {"turquoise", 0x40e0d0U},
    {"violet", 0xee82eeU},               {"wheat", 0xf5deb3U},
    {"white", 0xffffffU},                {"whitesmoke", 0xf5f5f5U},
    {"yellow", 0xffff00U},               {"yellowgreen", 0x9acd32U},
};

static int svg_hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool sulfur_svg_parse_color(const char *text, const float current_rgba[4],
                            float rgba_out[4])
{
    if (text == NULL || rgba_out == NULL) {
        return false;
    }
    while (svg_is_space(*text)) {
        ++text;
    }
    const char *end_trim = text + strlen(text);
    while (end_trim > text && svg_is_space(end_trim[-1])) {
        --end_trim;
    }
    size_t len = (size_t)(end_trim - text);
    if (len == 0U) {
        return false;
    }
    if (len == 12U && svg_strncasecmp(text, "currentcolor", 12U) == 0) {
        if (current_rgba != NULL) {
            memcpy(rgba_out, current_rgba, 4U * sizeof(float));
        } else {
            rgba_out[0] = 0.0f;
            rgba_out[1] = 0.0f;
            rgba_out[2] = 0.0f;
            rgba_out[3] = 1.0f;
        }
        return true;
    }
    if (len == 11U && svg_strncasecmp(text, "transparent", 11U) == 0) {
        rgba_out[0] = 0.0f;
        rgba_out[1] = 0.0f;
        rgba_out[2] = 0.0f;
        rgba_out[3] = 0.0f;
        return true;
    }
    if (text[0] == '#') {
        size_t hex_len = len - 1U;
        if (hex_len != 3U && hex_len != 4U && hex_len != 6U && hex_len != 8U) {
            return false;
        }
        size_t step = hex_len <= 4U ? 1U : 2U;
        unsigned ch_vals[4] = {0U, 0U, 0U, 255U};
        for (size_t i = 0U; i < hex_len / step; ++i) {
            unsigned v = 0U;
            for (size_t j = 0U; j < step; ++j) {
                int d = svg_hex_digit(text[1U + i * step + j]);
                if (d < 0) {
                    return false;
                }
                v = (v << 4U) | (unsigned)d;
            }
            ch_vals[i] = step == 1U ? v * 17U : v;
        }
        for (size_t i = 0U; i < 4U; ++i) {
            rgba_out[i] = (float)ch_vals[i] / 255.0f;
        }
        return true;
    }
    if ((len > 5U && svg_strncasecmp(text, "rgb(", 4U) == 0 && end_trim[-1] == ')') ||
        (len > 6U && svg_strncasecmp(text, "rgba(", 5U) == 0 && end_trim[-1] == ')')) {
        const char *p = strchr(text, '(') + 1;
        float comp[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        for (size_t i = 0U; i < 3U; ++i) {
            while (p < end_trim - 1 && (svg_is_space(*p) || *p == ',')) {
                ++p;
            }
            const char *num_end = NULL;
            double v = 0.0;
            if (!sulfur_svg_parse_number(p, &v, &num_end)) {
                return false;
            }
            p = num_end;
            if (p < end_trim - 1 && *p == '%') {
                ++p;
                v = v * 0.01;
            } else {
                v = v / 255.0;
            }
            comp[i] = (float)sulfur_math_clamp_f64(v, 0.0, 1.0);
        }
        while (p < end_trim - 1 && (svg_is_space(*p) || *p == ',' || *p == '/')) {
            ++p;
        }
        if (p < end_trim - 1) {
            const char *num_end = NULL;
            double a = 1.0;
            if (!sulfur_svg_parse_number(p, &a, &num_end)) {
                return false;
            }
            p = num_end;
            if (p < end_trim - 1 && *p == '%') {
                ++p;
                a *= 0.01;
            }
            comp[3] = (float)sulfur_math_clamp_f64(a, 0.0, 1.0);
            while (p < end_trim - 1 && svg_is_space(*p)) {
                ++p;
            }
            if (p != end_trim - 1) {
                return false;
            }
        }
        memcpy(rgba_out, comp, sizeof(comp));
        return true;
    }

    if (len < 64U) {
        char key[64];
        for (size_t i = 0U; i < len; ++i) {
            key[i] = svg_tolower(text[i]);
        }
        key[len] = '\0';
        size_t lo = 0U;
        size_t hi = sizeof(k_named_colors) / sizeof(k_named_colors[0]);
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2U;
            int cmp = strcmp(key, k_named_colors[mid].name);
            if (cmp == 0) {
                uint32_t rgb = k_named_colors[mid].rgb;
                rgba_out[0] = (float)((rgb >> 16U) & 0xffU) / 255.0f;
                rgba_out[1] = (float)((rgb >> 8U) & 0xffU) / 255.0f;
                rgba_out[2] = (float)(rgb & 0xffU) / 255.0f;
                rgba_out[3] = 1.0f;
                return true;
            }
            if (cmp < 0) {
                hi = mid;
            } else {
                lo = mid + 1U;
            }
        }
    }
    return false;
}

bool sulfur_svg_parse_url_id(const char *text, char id_out[128],
                             const char **rest_out)
{
    if (text == NULL || id_out == NULL) {
        return false;
    }
    while (svg_is_space(*text)) {
        ++text;
    }
    if (svg_strncasecmp(text, "url(", 4U) != 0) {
        return false;
    }
    const char *p = text + 4;
    while (svg_is_space(*p)) {
        ++p;
    }
    char quote = '\0';
    if (*p == '\'' || *p == '"') {
        quote = *p++;
    }
    if (*p != '#') {
        return false;
    }
    ++p;
    const char *id_start = p;
    while (*p != '\0' && *p != ')' && *p != quote && !svg_is_space(*p)) {
        ++p;
    }
    size_t id_len = (size_t)(p - id_start);
    if (id_len == 0U || id_len >= 128U) {
        return false;
    }
    if (quote != '\0') {
        if (*p != quote) {
            return false;
        }
        ++p;
    }
    while (svg_is_space(*p)) {
        ++p;
    }
    if (*p != ')') {
        return false;
    }
    ++p;
    memcpy(id_out, id_start, id_len);
    id_out[id_len] = '\0';
    if (rest_out != NULL) {
        *rest_out = p;
    }
    return true;
}

static bool svg_parse_paint(const char *text, const float current_rgba[4],
                            sulfur_svg_paint *out)
{
    if (text == NULL || out == NULL) {
        return false;
    }
    while (svg_is_space(*text)) {
        ++text;
    }
    const char *end = text + strlen(text);
    while (end > text && svg_is_space(end[-1])) {
        --end;
    }
    size_t len = (size_t)(end - text);
    if (len == 4U && svg_strncasecmp(text, "none", 4U) == 0) {
        *out = (sulfur_svg_paint){.kind = SULFUR_SVG_PAINT_NONE};
        return true;
    }
    const char *rest = NULL;
    char id_buf[128];
    if (sulfur_svg_parse_url_id(text, id_buf, &rest)) {
        sulfur_svg_paint paint = {.kind = SULFUR_SVG_PAINT_URL};
        memcpy(paint.ref_id, id_buf, sizeof(id_buf));
        while (rest != NULL && svg_is_space(*rest)) {
            ++rest;
        }
        if (rest != NULL && *rest != '\0') {
            if (svg_strcasecmp(rest, "none") == 0) {
                paint.has_fallback = true;
                paint.fallback_kind = SULFUR_SVG_PAINT_NONE;
            } else if (sulfur_svg_parse_color(rest, current_rgba, paint.rgba)) {
                paint.has_fallback = true;
                paint.fallback_kind = SULFUR_SVG_PAINT_COLOR;
            } else {
                return false;
            }
        }
        *out = paint;
        return true;
    }
    float rgba[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    if (sulfur_svg_parse_color(text, current_rgba, rgba)) {
        *out = (sulfur_svg_paint){
            .kind = SULFUR_SVG_PAINT_COLOR,
            .rgba = {rgba[0], rgba[1], rgba[2], rgba[3]},
        };
        return true;
    }
    return false;
}

sulfur_status sulfur_svg_parse_transform(const char *text, sulfur_mat3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = sulfur_mat3d_identity();
    if (text == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *p = text;
    while (svg_is_space(*p)) {
        ++p;
    }
    if (*p == '\0' || svg_strcasecmp(p, "none") == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mat3d acc = sulfur_mat3d_identity();
    while (*p != '\0') {
        while (svg_is_space(*p) || *p == ',') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        const char *fn = p;
        while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
            ++p;
        }
        size_t fn_len = (size_t)(p - fn);
        if (fn_len == 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        while (svg_is_space(*p)) {
            ++p;
        }
        if (*p != '(') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        ++p;
        double vals[6] = {0.0};
        size_t count = 0U;
        while (*p != '\0' && *p != ')') {
            while (svg_is_space(*p) || *p == ',') {
                ++p;
            }
            if (*p == ')') {
                break;
            }
            if (count >= 6U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const char *num_end = NULL;
            if (!sulfur_svg_parse_number(p, &vals[count], &num_end)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            p = num_end;
            if (svg_strncasecmp(p, "deg", 3U) == 0) {
                p += 3;
            } else if (svg_strncasecmp(p, "rad", 3U) == 0) {
                vals[count] = sulfur_math_rad_to_deg_f64(vals[count]);
                p += 3;
            } else if (svg_strncasecmp(p, "px", 2U) == 0) {
                p += 2;
            }
            ++count;
        }
        if (*p != ')') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        ++p;
        sulfur_mat3d step = sulfur_mat3d_identity();
        if (fn_len == 9U && svg_strncasecmp(fn, "translate", 9U) == 0 &&
            (count == 1U || count == 2U)) {
            step = sulfur_transform_2d_translation_f64(
                vals[0], count == 2U ? vals[1] : 0.0);
        } else if (fn_len == 5U && svg_strncasecmp(fn, "scale", 5U) == 0 &&
                   (count == 1U || count == 2U)) {
            step = sulfur_transform_2d_scale_f64(
                vals[0], count == 2U ? vals[1] : vals[0]);
        } else if (fn_len == 6U && svg_strncasecmp(fn, "rotate", 6U) == 0 &&
                   (count == 1U || count == 3U)) {
            double rad = sulfur_math_deg_to_rad_f64(vals[0]);
            step = count == 3U
                       ? sulfur_transform_2d_rotation_about_f64(rad, vals[1], vals[2])
                       : sulfur_transform_2d_rotation_f64(rad);
        } else if (fn_len == 5U && svg_strncasecmp(fn, "skewX", 5U) == 0 &&
                   count == 1U) {
            double rad = sulfur_math_deg_to_rad_f64(vals[0]);
            if (fabs(cos(rad)) < 1.0e-12) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            step = sulfur_transform_2d_skew_x_f64(rad);
        } else if (fn_len == 5U && svg_strncasecmp(fn, "skewY", 5U) == 0 &&
                   count == 1U) {
            double rad = sulfur_math_deg_to_rad_f64(vals[0]);
            if (fabs(cos(rad)) < 1.0e-12) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            step = sulfur_transform_2d_skew_y_f64(rad);
        } else if (fn_len == 6U && svg_strncasecmp(fn, "matrix", 6U) == 0 &&
                   count == 6U) {
            step = sulfur_transform_2d_matrix_f64(
                vals[0], vals[1], vals[2], vals[3], vals[4], vals[5]);
        } else {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        acc = sulfur_mat3d_multiply(acc, step);
    }
    for (size_t i = 0U; i < 9U; ++i) {
        if (!isfinite(acc.m[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *out = acc;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_svg_parse_viewbox(const char *text, sulfur_svg_rect *out)
{
    if (text == NULL || out == NULL) {
        return false;
    }
    double vals[4] = {0.0};
    const char *p = text;
    for (size_t i = 0U; i < 4U; ++i) {
        while (svg_is_space(*p) || *p == ',') {
            ++p;
        }
        const char *end = NULL;
        if (!sulfur_svg_parse_number(p, &vals[i], &end)) {
            return false;
        }
        p = end;
    }
    while (svg_is_space(*p)) {
        ++p;
    }
    if (*p != '\0' || vals[2] <= 0.0 || vals[3] <= 0.0) {
        return false;
    }
    *out = (sulfur_svg_rect){
        .x = vals[0],
        .y = vals[1],
        .width = vals[2],
        .height = vals[3],
    };
    return true;
}

sulfur_svg_preserve_aspect sulfur_svg_parse_aspect(const char *text)
{
    sulfur_svg_preserve_aspect out = {
        .defer = false,
        .none = false,
        .slice = false,
        .align_x = 1,
        .align_y = 1,
    };
    if (text == NULL) {
        return out;
    }
    const char *p = text;
    while (svg_is_space(*p)) {
        ++p;
    }
    if (strncmp(p, "defer", 5U) == 0 && svg_is_space(p[5])) {
        out.defer = true;
        p += 5;
        while (svg_is_space(*p)) {
            ++p;
        }
    }
    const char *tok = p;
    while (*p != '\0' && !svg_is_space(*p)) {
        ++p;
    }
    size_t tok_len = (size_t)(p - tok);
    if (tok_len == 4U && strncmp(tok, "none", 4U) == 0) {
        out.none = true;
        return out;
    }
    if (tok_len == 8U && tok[0] == 'x' && tok[4] == 'Y') {
        if (strncmp(tok + 1, "Min", 3U) == 0) {
            out.align_x = 0;
        } else if (strncmp(tok + 1, "Mid", 3U) == 0) {
            out.align_x = 1;
        } else if (strncmp(tok + 1, "Max", 3U) == 0) {
            out.align_x = 2;
        }
        if (strncmp(tok + 5, "Min", 3U) == 0) {
            out.align_y = 0;
        } else if (strncmp(tok + 5, "Mid", 3U) == 0) {
            out.align_y = 1;
        } else if (strncmp(tok + 5, "Max", 3U) == 0) {
            out.align_y = 2;
        }
    }
    while (svg_is_space(*p)) {
        ++p;
    }
    if (strncmp(p, "slice", 5U) == 0 &&
        (p[5] == '\0' || svg_is_space(p[5]))) {
        out.slice = true;
    }
    return out;
}

sulfur_mat3d sulfur_svg_viewbox_transform(sulfur_svg_rect viewport,
                                          sulfur_svg_rect viewbox,
                                          sulfur_svg_preserve_aspect aspect)
{
    if (viewbox.width <= 0.0 || viewbox.height <= 0.0 ||
        viewport.width <= 0.0 || viewport.height <= 0.0) {
        return sulfur_transform_2d_translation_f64(viewport.x, viewport.y);
    }
    double sx = viewport.width / viewbox.width;
    double sy = viewport.height / viewbox.height;
    if (aspect.none) {
        double tx = viewport.x - viewbox.x * sx;
        double ty = viewport.y - viewbox.y * sy;
        return sulfur_transform_2d_matrix_f64(sx, 0.0, 0.0, sy, tx, ty);
    }
    double scale = aspect.slice ? fmax(sx, sy) : fmin(sx, sy);
    double rem_x = viewport.width - viewbox.width * scale;
    double rem_y = viewport.height - viewbox.height * scale;
    double ax = aspect.align_x == 0 ? 0.0 : (aspect.align_x == 2 ? rem_x : rem_x * 0.5);
    double ay = aspect.align_y == 0 ? 0.0 : (aspect.align_y == 2 ? rem_y : rem_y * 0.5);
    double tx = viewport.x + ax - viewbox.x * scale;
    double ty = viewport.y + ay - viewbox.y * scale;
    return sulfur_transform_2d_matrix_f64(scale, 0.0, 0.0, scale, tx, ty);
}

static void svg_css_compound_free(svg_css_compound *comp)
{
    free(comp->tag);
    for (size_t i = 0U; i < comp->id_count; ++i) {
        free(comp->ids[i]);
    }
    free(comp->ids);
    for (size_t i = 0U; i < comp->class_count; ++i) {
        free(comp->classes[i]);
    }
    free(comp->classes);
    for (size_t i = 0U; i < comp->attr_count; ++i) {
        free(comp->attrs[i].name);
        free(comp->attrs[i].value);
    }
    free(comp->attrs);
}

static void svg_css_sheet_free(svg_css_sheet *sheet)
{
    if (sheet == NULL) {
        return;
    }
    for (size_t i = 0U; i < sheet->count; ++i) {
        svg_css_rule *rule = &sheet->rules[i];
        for (size_t j = 0U; j < rule->chain_count; ++j) {
            svg_css_compound_free(&rule->chain[j]);
        }
        free(rule->chain);
        for (size_t j = 0U; j < rule->decl_count; ++j) {
            free(rule->decls[j].name);
            free(rule->decls[j].value);
        }
        free(rule->decls);
    }
    free(sheet->rules);
    *sheet = (svg_css_sheet){0};
}

static char *svg_strip_css_comments(const char *src, size_t len)
{
    char *out = malloc(len + 1U);
    if (out == NULL) {
        return NULL;
    }
    size_t w = 0U;
    size_t i = 0U;
    char quote = '\0';
    while (i < len) {
        if (quote != '\0') {
            if (src[i] == '\\' && i + 1U < len) {
                out[w++] = src[i++];
                out[w++] = src[i++];
                continue;
            }
            if (src[i] == quote) {
                quote = '\0';
            }
            out[w++] = src[i++];
            continue;
        }
        if (src[i] == '\'' || src[i] == '"') {
            quote = src[i];
            out[w++] = src[i++];
            continue;
        }
        if (src[i] == '/' && i + 1U < len && src[i + 1U] == '*') {
            i += 2U;
            while (i + 1U < len && !(src[i] == '*' && src[i + 1U] == '/')) {
                ++i;
            }
            i = (i + 1U < len) ? i + 2U : len;
            out[w++] = ' ';
            continue;
        }
        out[w++] = src[i++];
    }
    out[w] = '\0';
    return out;
}

static bool svg_is_ident_char(char c)
{
    unsigned char u = (unsigned char)c;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || u >= 0x80U;
}

static bool svg_parse_decls(const char *text, size_t len,
                            svg_css_decl **decls_out, size_t *count_out)
{
    *decls_out = NULL;
    *count_out = 0U;
    svg_css_decl *decls = NULL;
    size_t count = 0U;
    size_t cap = 0U;
    size_t i = 0U;
    while (i < len) {
        while (i < len && (svg_is_space(text[i]) || text[i] == ';')) {
            ++i;
        }
        if (i >= len) {
            break;
        }
        size_t name_start = i;
        while (i < len && text[i] != ':' && text[i] != ';') {
            ++i;
        }
        if (i >= len || text[i] != ':') {
            while (i < len && text[i] != ';') {
                ++i;
            }
            continue;
        }
        size_t name_end = i++;
        while (name_end > name_start && svg_is_space(text[name_end - 1U])) {
            --name_end;
        }
        while (i < len && svg_is_space(text[i])) {
            ++i;
        }
        size_t val_start = i;
        int paren_depth = 0;
        char quote = '\0';
        while (i < len) {
            char c = text[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1U < len) {
                    i += 2U;
                    continue;
                }
                if (c == quote) {
                    quote = '\0';
                }
            } else if (c == '\'' || c == '"') {
                quote = c;
            } else if (c == '(') {
                ++paren_depth;
            } else if (c == ')' && paren_depth > 0) {
                --paren_depth;
            } else if (c == ';' && paren_depth == 0) {
                break;
            }
            ++i;
        }
        size_t val_end = i;
        while (val_end > val_start && svg_is_space(text[val_end - 1U])) {
            --val_end;
        }
        bool important = false;
        if (val_end - val_start >= 10U) {
            size_t bang = val_end - 9U;
            if (svg_strncasecmp(text + bang, "important", 9U) == 0) {
                size_t scan = bang;
                while (scan > val_start && svg_is_space(text[scan - 1U])) {
                    --scan;
                }
                if (scan > val_start && text[scan - 1U] == '!') {
                    important = true;
                    val_end = scan - 1U;
                    while (val_end > val_start && svg_is_space(text[val_end - 1U])) {
                        --val_end;
                    }
                }
            }
        }
        if (name_end > name_start && val_end > val_start) {
            if (count == cap) {
                size_t next_cap = cap == 0U ? 8U : cap * 2U;
                svg_css_decl *grown = realloc(decls, next_cap * sizeof(*decls));
                if (grown == NULL) {
                    for (size_t k = 0U; k < count; ++k) {
                        free(decls[k].name);
                        free(decls[k].value);
                    }
                    free(decls);
                    return false;
                }
                decls = grown;
                cap = next_cap;
            }
            char *nm = svg_strndup_plain(text + name_start, name_end - name_start);
            char *vl = svg_strndup_plain(text + val_start, val_end - val_start);
            if (nm == NULL || vl == NULL) {
                free(nm);
                free(vl);
                for (size_t k = 0U; k < count; ++k) {
                    free(decls[k].name);
                    free(decls[k].value);
                }
                free(decls);
                return false;
            }
            if (!(nm[0] == '-' && nm[1] == '-')) {
                for (char *c = nm; *c != '\0'; ++c) {
                    *c = svg_tolower(*c);
                }
            }
            decls[count++] = (svg_css_decl){
                .name = nm,
                .value = vl,
                .important = important,
            };
        }
    }
    *decls_out = decls;
    *count_out = count;
    return true;
}

static bool svg_parse_selector(const char *sel, size_t len,
                               svg_css_compound **chain_out,
                               size_t *chain_count_out,
                               uint32_t *spec_out,
                               bool *oom_out)
{
    *chain_out = NULL;
    *chain_count_out = 0U;
    *spec_out = 0U;
    *oom_out = false;

    size_t i = 0U;
    while (i < len && svg_is_space(sel[i])) {
        ++i;
    }
    while (len > i && svg_is_space(sel[len - 1U])) {
        --len;
    }
    if (i >= len) {
        return false;
    }

    svg_css_compound *chain = NULL;
    size_t count = 0U;
    size_t cap = 0U;
    uint32_t ids = 0U;
    uint32_t classes = 0U;
    uint32_t tags = 0U;
    svg_css_combinator next_comb = SVG_CSS_COMB_NONE;

    while (i < len) {
        svg_css_compound comp = {.combinator_to_parent = next_comb};
        bool has_part = false;
        while (i < len && !svg_is_space(sel[i]) && sel[i] != '>') {
            if (sel[i] == '*') {
                comp.universal = true;
                has_part = true;
                ++i;
            } else if (sel[i] == '#' || sel[i] == '.') {
                bool is_id = (sel[i] == '#');
                ++i;
                size_t s = i;
                while (i < len && svg_is_ident_char(sel[i])) {
                    ++i;
                }
                if (i == s) {
                    svg_css_compound_free(&comp);
                    goto fail_syntax;
                }
                char *tok = svg_strndup_plain(sel + s, i - s);
                if (tok == NULL) {
                    svg_css_compound_free(&comp);
                    *oom_out = true;
                    goto fail_syntax;
                }
                if (is_id) {
                    char **arr = realloc(comp.ids, (comp.id_count + 1U) * sizeof(*arr));
                    if (arr == NULL) {
                        free(tok);
                        svg_css_compound_free(&comp);
                        *oom_out = true;
                        goto fail_syntax;
                    }
                    comp.ids = arr;
                    comp.ids[comp.id_count++] = tok;
                    ++ids;
                } else {
                    char **arr = realloc(comp.classes, (comp.class_count + 1U) * sizeof(*arr));
                    if (arr == NULL) {
                        free(tok);
                        svg_css_compound_free(&comp);
                        *oom_out = true;
                        goto fail_syntax;
                    }
                    comp.classes = arr;
                    comp.classes[comp.class_count++] = tok;
                    ++classes;
                }
                has_part = true;
            } else if (sel[i] == '[') {
                ++i;
                while (i < len && svg_is_space(sel[i])) {
                    ++i;
                }
                size_t ns = i;
                while (i < len && svg_is_ident_char(sel[i])) {
                    ++i;
                }
                if (i == ns) {
                    svg_css_compound_free(&comp);
                    goto fail_syntax;
                }
                char *aname = svg_strndup_plain(sel + ns, i - ns);
                if (aname == NULL) {
                    svg_css_compound_free(&comp);
                    *oom_out = true;
                    goto fail_syntax;
                }
                while (i < len && svg_is_space(sel[i])) {
                    ++i;
                }
                char *aval = NULL;
                if (i < len && sel[i] == '=') {
                    ++i;
                    while (i < len && svg_is_space(sel[i])) {
                        ++i;
                    }
                    char q = '\0';
                    if (i < len && (sel[i] == '\'' || sel[i] == '"')) {
                        q = sel[i++];
                    }
                    size_t vs = i;
                    while (i < len && ((q != '\0' && sel[i] != q) ||
                                       (q == '\0' && sel[i] != ']' && !svg_is_space(sel[i])))) {
                        ++i;
                    }
                    aval = svg_strndup_plain(sel + vs, i - vs);
                    if (aval == NULL) {
                        free(aname);
                        svg_css_compound_free(&comp);
                        *oom_out = true;
                        goto fail_syntax;
                    }
                    if (q != '\0' && i < len && sel[i] == q) {
                        ++i;
                    }
                    while (i < len && svg_is_space(sel[i])) {
                        ++i;
                    }
                }
                if (i >= len || sel[i] != ']') {
                    free(aname);
                    free(aval);
                    svg_css_compound_free(&comp);
                    goto fail_syntax;
                }
                ++i;
                svg_css_attr_match *arr = realloc(
                    comp.attrs, (comp.attr_count + 1U) * sizeof(*arr));
                if (arr == NULL) {
                    free(aname);
                    free(aval);
                    svg_css_compound_free(&comp);
                    *oom_out = true;
                    goto fail_syntax;
                }
                comp.attrs = arr;
                comp.attrs[comp.attr_count++] = (svg_css_attr_match){
                    .name = aname,
                    .value = aval,
                };
                ++classes;
                has_part = true;
            } else if (svg_is_ident_char(sel[i])) {
                if (comp.tag != NULL || comp.universal) {
                    svg_css_compound_free(&comp);
                    goto fail_syntax;
                }
                size_t s = i;
                while (i < len && svg_is_ident_char(sel[i])) {
                    ++i;
                }
                comp.tag = svg_strndup_plain(sel + s, i - s);
                if (comp.tag == NULL) {
                    svg_css_compound_free(&comp);
                    *oom_out = true;
                    goto fail_syntax;
                }
                ++tags;
                has_part = true;
            } else {
                svg_css_compound_free(&comp);
                goto fail_syntax;
            }
        }
        if (!has_part) {
            svg_css_compound_free(&comp);
            goto fail_syntax;
        }
        if (count == cap) {
            size_t next_cap = cap == 0U ? 4U : cap * 2U;
            svg_css_compound *grown = realloc(chain, next_cap * sizeof(*grown));
            if (grown == NULL) {
                svg_css_compound_free(&comp);
                *oom_out = true;
                goto fail_syntax;
            }
            chain = grown;
            cap = next_cap;
        }
        chain[count++] = comp;
        bool saw_space = false;
        while (i < len && svg_is_space(sel[i])) {
            saw_space = true;
            ++i;
        }
        if (i >= len) {
            break;
        }
        if (sel[i] == '>') {
            next_comb = SVG_CSS_COMB_CHILD;
            ++i;
            while (i < len && svg_is_space(sel[i])) {
                ++i;
            }
            if (i >= len) {
                goto fail_syntax;
            }
        } else if (saw_space) {
            next_comb = SVG_CSS_COMB_DESCENDANT;
        } else {
            goto fail_syntax;
        }
    }

    if (ids > 1023U) {
        ids = 1023U;
    }
    if (classes > 1023U) {
        classes = 1023U;
    }
    if (tags > 1023U) {
        tags = 1023U;
    }
    *chain_out = chain;
    *chain_count_out = count;
    *spec_out = (ids << 20U) | (classes << 10U) | tags;
    return true;

fail_syntax:
    for (size_t k = 0U; k < count; ++k) {
        svg_css_compound_free(&chain[k]);
    }
    free(chain);
    return false;
}

static sulfur_status svg_parse_stylesheet(const char *css, size_t len,
                                          uint32_t *order_counter,
                                          svg_css_sheet *sheet)
{
    if (len == 0U || css == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    char *clean = svg_strip_css_comments(css, len);
    if (clean == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t clen = strlen(clean);
    size_t i = 0U;
    while (i < clen) {
        while (i < clen && svg_is_space(clean[i])) {
            ++i;
        }
        if (i >= clen) {
            break;
        }
        if (clean[i] == '@') {
            int brace = 0;
            while (i < clen) {
                if (clean[i] == '{') {
                    ++brace;
                } else if (clean[i] == '}') {
                    --brace;
                    if (brace <= 0) {
                        ++i;
                        break;
                    }
                } else if (clean[i] == ';' && brace == 0) {
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }
        size_t sel_start = i;
        while (i < clen && clean[i] != '{' && clean[i] != '}') {
            ++i;
        }
        if (i >= clen || clean[i] != '{') {
            if (i < clen) {
                ++i;
            }
            continue;
        }
        size_t sel_end = i++;
        size_t body_start = i;
        int brace = 1;
        char quote = '\0';
        while (i < clen && brace > 0) {
            if (quote != '\0') {
                if (clean[i] == '\\' && i + 1U < clen) {
                    i += 2U;
                    continue;
                }
                if (clean[i] == quote) {
                    quote = '\0';
                }
            } else if (clean[i] == '\'' || clean[i] == '"') {
                quote = clean[i];
            } else if (clean[i] == '{') {
                ++brace;
            } else if (clean[i] == '}') {
                --brace;
                if (brace == 0) {
                    break;
                }
            }
            ++i;
        }
        size_t body_end = i;
        if (i < clen && clean[i] == '}') {
            ++i;
        }

        svg_css_decl *shared_decls = NULL;
        size_t shared_decl_count = 0U;
        if (!svg_parse_decls(clean + body_start, body_end - body_start,
                             &shared_decls, &shared_decl_count)) {
            free(clean);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (shared_decl_count == 0U) {
            free(shared_decls);
            continue;
        }

        size_t s = sel_start;
        while (s < sel_end) {
            size_t comma = s;
            int bracket = 0;
            while (comma < sel_end) {
                if (clean[comma] == '[') {
                    ++bracket;
                } else if (clean[comma] == ']' && bracket > 0) {
                    --bracket;
                } else if (clean[comma] == ',' && bracket == 0) {
                    break;
                }
                ++comma;
            }
            svg_css_compound *chain = NULL;
            size_t chain_count = 0U;
            uint32_t spec = 0U;
            bool oom = false;
            if (svg_parse_selector(clean + s, comma - s, &chain, &chain_count,
                                   &spec, &oom)) {
                if (sheet->count == sheet->capacity) {
                    size_t next_cap = sheet->capacity == 0U ? 16U : sheet->capacity * 2U;
                    svg_css_rule *grown = realloc(sheet->rules, next_cap * sizeof(*grown));
                    if (grown == NULL) {
                        oom = true;
                    } else {
                        sheet->rules = grown;
                        sheet->capacity = next_cap;
                    }
                }
                svg_css_decl *copied_decls = NULL;
                if (!oom) {
                    copied_decls = calloc(shared_decl_count, sizeof(*copied_decls));
                    if (copied_decls == NULL) {
                        oom = true;
                    } else {
                        for (size_t d = 0U; d < shared_decl_count; ++d) {
                            copied_decls[d].name = svg_strndup_plain(
                                shared_decls[d].name, strlen(shared_decls[d].name));
                            copied_decls[d].value = svg_strndup_plain(
                                shared_decls[d].value, strlen(shared_decls[d].value));
                            copied_decls[d].important = shared_decls[d].important;
                            if (copied_decls[d].name == NULL || copied_decls[d].value == NULL) {
                                oom = true;
                                break;
                            }
                        }
                    }
                }
                if (oom) {
                    for (size_t k = 0U; k < chain_count; ++k) {
                        svg_css_compound_free(&chain[k]);
                    }
                    free(chain);
                    if (copied_decls != NULL) {
                        for (size_t d = 0U; d < shared_decl_count; ++d) {
                            free(copied_decls[d].name);
                            free(copied_decls[d].value);
                        }
                        free(copied_decls);
                    }
                    for (size_t d = 0U; d < shared_decl_count; ++d) {
                        free(shared_decls[d].name);
                        free(shared_decls[d].value);
                    }
                    free(shared_decls);
                    free(clean);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                sheet->rules[sheet->count++] = (svg_css_rule){
                    .chain = chain,
                    .chain_count = chain_count,
                    .specificity = spec,
                    .order = (*order_counter)++,
                    .decls = copied_decls,
                    .decl_count = shared_decl_count,
                };
            } else if (oom) {
                for (size_t d = 0U; d < shared_decl_count; ++d) {
                    free(shared_decls[d].name);
                    free(shared_decls[d].value);
                }
                free(shared_decls);
                free(clean);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            s = (comma < sel_end) ? comma + 1U : sel_end;
        }
        for (size_t d = 0U; d < shared_decl_count; ++d) {
            free(shared_decls[d].name);
            free(shared_decls[d].value);
        }
        free(shared_decls);
    }
    free(clean);
    return SULFUR_STATUS_SUCCESS;
}

static bool svg_node_has_class(const sulfur_svg_node *node, const char *cls)
{
    const char *attr = sulfur_svg_node_attribute(node, "class");
    if (attr == NULL) {
        return false;
    }
    size_t clen = strlen(cls);
    const char *p = attr;
    while (*p != '\0') {
        while (svg_is_space(*p)) {
            ++p;
        }
        const char *start = p;
        while (*p != '\0' && !svg_is_space(*p)) {
            ++p;
        }
        if ((size_t)(p - start) == clen && strncmp(start, cls, clen) == 0) {
            return true;
        }
    }
    return false;
}

static bool svg_match_compound(const sulfur_svg_node *node,
                               const svg_css_compound *comp)
{
    if (node == NULL || !node->is_svg_ns) {
        return false;
    }
    if (comp->tag != NULL && strcmp(node->local_name, comp->tag) != 0) {
        return false;
    }
    if (comp->id_count > 0U) {
        const char *id = sulfur_svg_node_attribute(node, "id");
        if (id == NULL) {
            return false;
        }
        for (size_t i = 0U; i < comp->id_count; ++i) {
            if (strcmp(id, comp->ids[i]) != 0) {
                return false;
            }
        }
    }
    for (size_t i = 0U; i < comp->class_count; ++i) {
        if (!svg_node_has_class(node, comp->classes[i])) {
            return false;
        }
    }
    for (size_t i = 0U; i < comp->attr_count; ++i) {
        const char *v = sulfur_svg_node_attribute(node, comp->attrs[i].name);
        if (v == NULL) {
            return false;
        }
        if (comp->attrs[i].value != NULL && strcmp(v, comp->attrs[i].value) != 0) {
            return false;
        }
    }
    return true;
}

static const sulfur_svg_node *svg_effective_parent(
    const sulfur_svg_node *node, const sulfur_svg_node *root_drawn,
    const sulfur_svg_node *override_parent)
{
    if (node == root_drawn && override_parent != NULL) {
        return override_parent;
    }
    return node->parent;
}

static bool svg_match_rule(const sulfur_svg_node *node,
                           const svg_css_rule *rule,
                           const sulfur_svg_node *root_drawn,
                           const sulfur_svg_node *override_parent)
{
    if (rule->chain_count == 0U) {
        return false;
    }
    size_t idx = rule->chain_count - 1U;
    if (!svg_match_compound(node, &rule->chain[idx])) {
        return false;
    }
    const sulfur_svg_node *cur = node;
    while (idx > 0U) {
        svg_css_combinator comb = rule->chain[idx].combinator_to_parent;
        --idx;
        const sulfur_svg_node *par =
            svg_effective_parent(cur, root_drawn, override_parent);
        if (comb == SVG_CSS_COMB_CHILD) {
            if (par == NULL || !svg_match_compound(par, &rule->chain[idx])) {
                return false;
            }
            cur = par;
        } else {
            bool found = false;
            while (par != NULL) {
                if (svg_match_compound(par, &rule->chain[idx])) {
                    cur = par;
                    found = true;
                    break;
                }
                par = svg_effective_parent(par, root_drawn, override_parent);
            }
            if (!found) {
                return false;
            }
        }
    }
    return true;
}

void sulfur_svg_style_init_root(sulfur_svg_computed_style *style)
{
    *style = (sulfur_svg_computed_style){
        .color_rgba = {0.0f, 0.0f, 0.0f, 1.0f},
        .fill = {.kind = SULFUR_SVG_PAINT_COLOR, .rgba = {0.0f, 0.0f, 0.0f, 1.0f}},
        .fill_opacity = 1.0f,
        .fill_rule = 0,
        .clip_rule = 0,
        .stroke = {.kind = SULFUR_SVG_PAINT_NONE},
        .stroke_opacity = 1.0f,
        .stroke_width = {.value = 1.0, .unit = SULFUR_SVG_UNIT_PX},
        .stroke_linecap = SULFUR_LINE_CAP_BUTT,
        .stroke_linejoin = SULFUR_LINE_JOIN_MITER,
        .stroke_miterlimit = 4.0,
        .dash_array = NULL,
        .dash_count = 0U,
        .dash_offset = {.value = 0.0, .unit = SULFUR_SVG_UNIT_PX},
        .non_scaling_stroke = false,
        .opacity = 1.0f,
        .display_none = false,
        .visibility_hidden = false,
        .overflow_hidden = false,
        .mask_type = 0,
        .color_interpolation = 0,
        .color_interpolation_filters = 1,
        .stop_color_rgba = {0.0f, 0.0f, 0.0f, 1.0f},
        .stop_opacity = 1.0f,
        .flood_color_rgba = {0.0f, 0.0f, 0.0f, 1.0f},
        .flood_opacity = 1.0f,
        .lighting_color_rgba = {1.0f, 1.0f, 1.0f, 1.0f},
        .font_size = 16.0,
        .text_anchor = 0,
        .css_transform = sulfur_mat3d_identity(),
    };
}

void sulfur_svg_style_free(sulfur_svg_computed_style *style)
{
    if (style != NULL) {
        free(style->dash_array);
        style->dash_array = NULL;
        style->dash_count = 0U;
    }
}

sulfur_status sulfur_svg_style_clone(const sulfur_svg_computed_style *src,
                                     sulfur_svg_computed_style *dst)
{
    *dst = *src;
    dst->dash_array = NULL;
    dst->dash_count = 0U;
    if (src->dash_count > 0U && src->dash_array != NULL) {
        dst->dash_array = malloc(src->dash_count * sizeof(*dst->dash_array));
        if (dst->dash_array == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(dst->dash_array, src->dash_array,
               src->dash_count * sizeof(*dst->dash_array));
        dst->dash_count = src->dash_count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_inherit_from_parent(
    const sulfur_svg_computed_style *parent, const sulfur_svg_node *node,
    sulfur_svg_computed_style *out)
{
    if (parent == NULL) {
        sulfur_svg_style_init_root(out);
    } else {
        sulfur_status st = sulfur_svg_style_clone(parent, out);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        out->opacity = 1.0f;
        out->display_none = false;
        out->non_scaling_stroke = false;
        out->mask_type = 0;
        out->stop_color_rgba[0] = 0.0f;
        out->stop_color_rgba[1] = 0.0f;
        out->stop_color_rgba[2] = 0.0f;
        out->stop_color_rgba[3] = 1.0f;
        out->stop_opacity = 1.0f;
        out->flood_color_rgba[0] = 0.0f;
        out->flood_color_rgba[1] = 0.0f;
        out->flood_color_rgba[2] = 0.0f;
        out->flood_color_rgba[3] = 1.0f;
        out->flood_opacity = 1.0f;
        out->lighting_color_rgba[0] = 1.0f;
        out->lighting_color_rgba[1] = 1.0f;
        out->lighting_color_rgba[2] = 1.0f;
        out->lighting_color_rgba[3] = 1.0f;
        out->clip_path_id[0] = '\0';
        out->mask_id[0] = '\0';
        out->filter_id[0] = '\0';
        out->has_css_transform = false;
        out->css_transform = sulfur_mat3d_identity();
    }
    bool nested_viewport =
        node != NULL && node->parent != NULL &&
        (strcmp(node->local_name, "svg") == 0 ||
         strcmp(node->local_name, "symbol") == 0 ||
         strcmp(node->local_name, "image") == 0 ||
         strcmp(node->local_name, "pattern") == 0 ||
         strcmp(node->local_name, "marker") == 0);
    out->overflow_hidden = nested_viewport;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct svg_winner_decl {
    const char *name;
    const char *value;
    uint64_t rank;
} svg_winner_decl;

static uint64_t svg_make_rank(bool important, uint32_t origin,
                              uint32_t specificity, uint32_t order)
{
    uint64_t imp = important ? 1U : 0U;
    return (imp << 62U) | ((uint64_t)(origin & 0x7U) << 59U) |
           ((uint64_t)(specificity & 0x3fffffffU) << 28U) |
           (uint64_t)(order & 0x0fffffffU);
}

static bool svg_winner_put(svg_winner_decl **list, size_t *count, size_t *cap,
                           const char *name, const char *value, uint64_t rank)
{
    for (size_t i = 0U; i < *count; ++i) {
        if (strcmp((*list)[i].name, name) == 0) {
            if (rank >= (*list)[i].rank) {
                (*list)[i].value = value;
                (*list)[i].rank = rank;
            }
            return true;
        }
    }
    if (*count == *cap) {
        size_t next = *cap == 0U ? 16U : *cap * 2U;
        svg_winner_decl *grown = realloc(*list, next * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        *list = grown;
        *cap = next;
    }
    (*list)[(*count)++] = (svg_winner_decl){
        .name = name,
        .value = value,
        .rank = rank,
    };
    return true;
}

static const char *svg_lookup_var(const svg_css_var *vars, size_t var_count,
                                  const char *name, size_t name_len)
{
    for (size_t i = var_count; i-- > 0U;) {
        if (strlen(vars[i].name) == name_len &&
            strncmp(vars[i].name, name, name_len) == 0) {
            return vars[i].value;
        }
    }
    return NULL;
}

static char *svg_expand_vars(const char *val, const svg_css_var *vars,
                             size_t var_count, unsigned depth, bool *valid_out)
{
    if (depth > 16U) {
        *valid_out = false;
        return NULL;
    }
    if (strstr(val, "var(") == NULL && strstr(val, "VAR(") == NULL) {
        *valid_out = true;
        return svg_strndup_plain(val, strlen(val));
    }
    size_t cap = strlen(val) + 64U;
    char *out = malloc(cap);
    if (out == NULL) {
        *valid_out = false;
        return NULL;
    }
    size_t w = 0U;
    size_t len = strlen(val);
    size_t i = 0U;
    while (i < len) {
        if (i + 4U <= len && svg_strncasecmp(val + i, "var(", 4U) == 0 &&
            (i == 0U || !svg_is_ident_char(val[i - 1U]))) {
            size_t p = i + 4U;
            int paren = 1;
            size_t comma = SIZE_MAX;
            while (p < len && paren > 0) {
                if (val[p] == '(') {
                    ++paren;
                } else if (val[p] == ')') {
                    --paren;
                    if (paren == 0) {
                        break;
                    }
                } else if (val[p] == ',' && paren == 1 && comma == SIZE_MAX) {
                    comma = p;
                }
                ++p;
            }
            if (p >= len || val[p] != ')') {
                free(out);
                *valid_out = false;
                return NULL;
            }
            size_t name_end = comma != SIZE_MAX ? comma : p;
            size_t ns = i + 4U;
            while (ns < name_end && svg_is_space(val[ns])) {
                ++ns;
            }
            while (name_end > ns && svg_is_space(val[name_end - 1U])) {
                --name_end;
            }
            if (name_end - ns < 3U || val[ns] != '-' || val[ns + 1U] != '-') {
                free(out);
                *valid_out = false;
                return NULL;
            }
            const char *found = svg_lookup_var(vars, var_count, val + ns, name_end - ns);
            char *sub = NULL;
            if (found != NULL) {
                bool sub_ok = false;
                sub = svg_expand_vars(found, vars, var_count, depth + 1U, &sub_ok);
                if (!sub_ok) {
                    free(out);
                    *valid_out = false;
                    return NULL;
                }
            } else if (comma != SIZE_MAX) {
                size_t fs = comma + 1U;
                size_t fe = p;
                while (fs < fe && svg_is_space(val[fs])) {
                    ++fs;
                }
                while (fe > fs && svg_is_space(val[fe - 1U])) {
                    --fe;
                }
                char *fb = svg_strndup_plain(val + fs, fe - fs);
                if (fb == NULL) {
                    free(out);
                    *valid_out = false;
                    return NULL;
                }
                bool sub_ok = false;
                sub = svg_expand_vars(fb, vars, var_count, depth + 1U, &sub_ok);
                free(fb);
                if (!sub_ok) {
                    free(out);
                    *valid_out = false;
                    return NULL;
                }
            } else {
                free(out);
                *valid_out = false;
                return NULL;
            }
            size_t slen = strlen(sub);
            if (w + slen + 1U > cap) {
                size_t ncap = (cap + slen + 64U) * 2U;
                char *grown = realloc(out, ncap);
                if (grown == NULL) {
                    free(sub);
                    free(out);
                    *valid_out = false;
                    return NULL;
                }
                out = grown;
                cap = ncap;
            }
            memcpy(out + w, sub, slen);
            w += slen;
            free(sub);
            i = p + 1U;
            continue;
        }
        if (w + 2U > cap) {
            size_t ncap = cap * 2U;
            char *grown = realloc(out, ncap);
            if (grown == NULL) {
                free(out);
                *valid_out = false;
                return NULL;
            }
            out = grown;
            cap = ncap;
        }
        out[w++] = val[i++];
    }
    out[w] = '\0';
    *valid_out = true;
    return out;
}

static bool svg_parse_opacity_val(const char *val, float *out)
{
    while (svg_is_space(*val)) {
        ++val;
    }
    const char *end = NULL;
    double v = 1.0;
    if (!sulfur_svg_parse_number(val, &v, &end)) {
        return false;
    }
    if (*end == '%') {
        ++end;
        v *= 0.01;
    }
    while (svg_is_space(*end)) {
        ++end;
    }
    if (*end != '\0') {
        return false;
    }
    *out = (float)sulfur_math_clamp_f64(v, 0.0, 1.0);
    return true;
}

static sulfur_status svg_apply_property(
    const sulfur_svg *svg, sulfur_svg_computed_style *style,
    const sulfur_svg_computed_style *parent_style,
    const char *name, const char *raw_value)
{
    const char *val = raw_value;
    while (svg_is_space(*val)) {
        ++val;
    }
    const char *vend = val + strlen(val);
    while (vend > val && svg_is_space(vend[-1])) {
        --vend;
    }
    size_t vlen = (size_t)(vend - val);
    bool is_inherit = (vlen == 7U && svg_strncasecmp(val, "inherit", 7U) == 0);

    if (strcmp(name, "color") == 0) {
        if (is_inherit && parent_style != NULL) {
            memcpy(style->color_rgba, parent_style->color_rgba, sizeof(style->color_rgba));
        } else {
            float c[4];
            if (sulfur_svg_parse_color(val, style->color_rgba, c)) {
                memcpy(style->color_rgba, c, sizeof(c));
            }
        }
    } else if (strcmp(name, "fill") == 0) {
        if (is_inherit && parent_style != NULL) {
            style->fill = parent_style->fill;
        } else {
            sulfur_svg_paint p;
            if (svg_parse_paint(val, style->color_rgba, &p)) {
                style->fill = p;
            }
        }
    } else if (strcmp(name, "fill-opacity") == 0) {
        if (is_inherit && parent_style != NULL) {
            style->fill_opacity = parent_style->fill_opacity;
        } else {
            (void)svg_parse_opacity_val(val, &style->fill_opacity);
        }
    } else if (strcmp(name, "fill-rule") == 0) {
        if (vlen == 7U && svg_strncasecmp(val, "evenodd", 7U) == 0) {
            style->fill_rule = 1;
        } else if (vlen == 7U && svg_strncasecmp(val, "nonzero", 7U) == 0) {
            style->fill_rule = 0;
        }
    } else if (strcmp(name, "clip-rule") == 0) {
        if (vlen == 7U && svg_strncasecmp(val, "evenodd", 7U) == 0) {
            style->clip_rule = 1;
        } else if (vlen == 7U && svg_strncasecmp(val, "nonzero", 7U) == 0) {
            style->clip_rule = 0;
        }
    } else if (strcmp(name, "stroke") == 0) {
        if (is_inherit && parent_style != NULL) {
            style->stroke = parent_style->stroke;
        } else {
            sulfur_svg_paint p;
            if (svg_parse_paint(val, style->color_rgba, &p)) {
                style->stroke = p;
            }
        }
    } else if (strcmp(name, "stroke-opacity") == 0) {
        if (is_inherit && parent_style != NULL) {
            style->stroke_opacity = parent_style->stroke_opacity;
        } else {
            (void)svg_parse_opacity_val(val, &style->stroke_opacity);
        }
    } else if (strcmp(name, "stroke-width") == 0) {
        sulfur_svg_length len;
        if (sulfur_svg_parse_length(val, false, &len)) {
            style->stroke_width = len;
        }
    } else if (strcmp(name, "stroke-linecap") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "butt", 4U) == 0) {
            style->stroke_linecap = SULFUR_LINE_CAP_BUTT;
        } else if (vlen == 5U && svg_strncasecmp(val, "round", 5U) == 0) {
            style->stroke_linecap = SULFUR_LINE_CAP_ROUND;
        } else if (vlen == 6U && svg_strncasecmp(val, "square", 6U) == 0) {
            style->stroke_linecap = SULFUR_LINE_CAP_SQUARE;
        }
    } else if (strcmp(name, "stroke-linejoin") == 0) {
        if (vlen == 5U && svg_strncasecmp(val, "miter", 5U) == 0) {
            style->stroke_linejoin = SULFUR_LINE_JOIN_MITER;
        } else if (vlen == 5U && svg_strncasecmp(val, "round", 5U) == 0) {
            style->stroke_linejoin = SULFUR_LINE_JOIN_ROUND;
        } else if (vlen == 5U && svg_strncasecmp(val, "bevel", 5U) == 0) {
            style->stroke_linejoin = SULFUR_LINE_JOIN_BEVEL;
        }
    } else if (strcmp(name, "stroke-miterlimit") == 0) {
        const char *end = NULL;
        double ml = 4.0;
        if (sulfur_svg_parse_number(val, &ml, &end) && ml >= 1.0) {
            style->stroke_miterlimit = ml;
        }
    } else if (strcmp(name, "stroke-dasharray") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            free(style->dash_array);
            style->dash_array = NULL;
            style->dash_count = 0U;
        } else {
            sulfur_svg_length *arr = NULL;
            size_t cnt = 0U;
            size_t cap = 0U;
            const char *p = val;
            bool ok = true;
            while (p < vend) {
                while (p < vend && (svg_is_space(*p) || *p == ',')) {
                    ++p;
                }
                if (p >= vend) {
                    break;
                }
                const char *tok_s = p;
                while (p < vend && !svg_is_space(*p) && *p != ',') {
                    ++p;
                }
                char buf[64];
                if ((size_t)(p - tok_s) >= sizeof(buf)) {
                    ok = false;
                    break;
                }
                memcpy(buf, tok_s, (size_t)(p - tok_s));
                buf[p - tok_s] = '\0';
                sulfur_svg_length dl;
                if (!sulfur_svg_parse_length(buf, false, &dl)) {
                    ok = false;
                    break;
                }
                if (cnt == cap) {
                    size_t ncap = cap == 0U ? 8U : cap * 2U;
                    sulfur_svg_length *grown = realloc(arr, ncap * sizeof(*arr));
                    if (grown == NULL) {
                        free(arr);
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                    arr = grown;
                    cap = ncap;
                }
                arr[cnt++] = dl;
            }
            if (ok && cnt > 0U) {
                double sum = 0.0;
                for (size_t i = 0U; i < cnt; ++i) {
                    sum += arr[i].value;
                }
                free(style->dash_array);
                if (sum <= 0.0) {
                    free(arr);
                    style->dash_array = NULL;
                    style->dash_count = 0U;
                } else {
                    style->dash_array = arr;
                    style->dash_count = cnt;
                }
            } else {
                free(arr);
            }
        }
    } else if (strcmp(name, "stroke-dashoffset") == 0) {
        sulfur_svg_length dl;
        if (sulfur_svg_parse_length(val, true, &dl)) {
            style->dash_offset = dl;
        }
    } else if (strcmp(name, "vector-effect") == 0) {
        if (vlen == 18U && svg_strncasecmp(val, "non-scaling-stroke", 18U) == 0) {
            style->non_scaling_stroke = true;
        } else if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->non_scaling_stroke = false;
        }
    } else if (strcmp(name, "opacity") == 0) {
        if (is_inherit && parent_style != NULL) {
            style->opacity = parent_style->opacity;
        } else {
            (void)svg_parse_opacity_val(val, &style->opacity);
        }
    } else if (strcmp(name, "display") == 0) {
        style->display_none = (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0);
    } else if (strcmp(name, "visibility") == 0) {
        if (vlen == 7U && svg_strncasecmp(val, "visible", 7U) == 0) {
            style->visibility_hidden = false;
        } else if ((vlen == 6U && svg_strncasecmp(val, "hidden", 6U) == 0) ||
                   (vlen == 8U && svg_strncasecmp(val, "collapse", 8U) == 0)) {
            style->visibility_hidden = true;
        }
    } else if (strcmp(name, "overflow") == 0) {
        if (vlen == 7U && svg_strncasecmp(val, "visible", 7U) == 0) {
            style->overflow_hidden = false;
        } else if ((vlen == 6U && svg_strncasecmp(val, "hidden", 6U) == 0) ||
                   (vlen == 6U && svg_strncasecmp(val, "scroll", 6U) == 0) ||
                   (vlen == 4U && svg_strncasecmp(val, "clip", 4U) == 0)) {
            style->overflow_hidden = true;
        }
    } else if (strcmp(name, "mask-type") == 0) {
        if (vlen == 5U && svg_strncasecmp(val, "alpha", 5U) == 0) {
            style->mask_type = 1;
        } else if (vlen == 9U && svg_strncasecmp(val, "luminance", 9U) == 0) {
            style->mask_type = 0;
        }
    } else if (strcmp(name, "color-interpolation") == 0) {
        if (vlen == 9U && svg_strncasecmp(val, "linearrgb", 9U) == 0) {
            style->color_interpolation = 1;
        } else if (vlen == 4U && svg_strncasecmp(val, "srgb", 4U) == 0) {
            style->color_interpolation = 0;
        }
    } else if (strcmp(name, "color-interpolation-filters") == 0) {
        if (vlen == 9U && svg_strncasecmp(val, "linearrgb", 9U) == 0) {
            style->color_interpolation_filters = 1;
        } else if (vlen == 4U && svg_strncasecmp(val, "srgb", 4U) == 0) {
            style->color_interpolation_filters = 0;
        }
    } else if (strcmp(name, "stop-color") == 0) {
        float c[4];
        if (sulfur_svg_parse_color(val, style->color_rgba, c)) {
            memcpy(style->stop_color_rgba, c, sizeof(c));
        }
    } else if (strcmp(name, "stop-opacity") == 0) {
        (void)svg_parse_opacity_val(val, &style->stop_opacity);
    } else if (strcmp(name, "flood-color") == 0) {
        float c[4];
        if (sulfur_svg_parse_color(val, style->color_rgba, c)) {
            memcpy(style->flood_color_rgba, c, sizeof(c));
        }
    } else if (strcmp(name, "flood-opacity") == 0) {
        (void)svg_parse_opacity_val(val, &style->flood_opacity);
    } else if (strcmp(name, "lighting-color") == 0) {
        float c[4];
        if (sulfur_svg_parse_color(val, style->color_rgba, c)) {
            memcpy(style->lighting_color_rgba, c, sizeof(c));
        }
    } else if (strcmp(name, "font-size") == 0) {
        double parent_fs = parent_style != NULL ? parent_style->font_size : 16.0;
        sulfur_svg_length fl;
        if (sulfur_svg_parse_length(val, false, &fl)) {
            double resolved = sulfur_svg_resolve_length(
                fl, svg != NULL ? svg->config.dpi : 96.0, parent_fs, parent_fs);
            if (resolved > 0.0 && isfinite(resolved)) {
                style->font_size = resolved;
            }
        }
    } else if (strcmp(name, "text-anchor") == 0) {
        if (vlen == 5U && svg_strncasecmp(val, "start", 5U) == 0) {
            style->text_anchor = 0;
        } else if (vlen == 6U && svg_strncasecmp(val, "middle", 6U) == 0) {
            style->text_anchor = 1;
        } else if (vlen == 3U && svg_strncasecmp(val, "end", 3U) == 0) {
            style->text_anchor = 2;
        }
    } else if (strcmp(name, "font-family") == 0) {
        size_t copy_len = vlen < sizeof(style->font_family) - 1U
                              ? vlen
                              : sizeof(style->font_family) - 1U;
        memcpy(style->font_family, val, copy_len);
        style->font_family[copy_len] = '\0';
    } else if (strcmp(name, "clip-path") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->clip_path_id[0] = '\0';
        } else if (!sulfur_svg_parse_url_id(val, style->clip_path_id, NULL)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    } else if (strcmp(name, "mask") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->mask_id[0] = '\0';
        } else if (!sulfur_svg_parse_url_id(val, style->mask_id, NULL)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    } else if (strcmp(name, "filter") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->filter_id[0] = '\0';
        } else if (!sulfur_svg_parse_url_id(val, style->filter_id, NULL)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    } else if (strcmp(name, "marker") == 0) {
        char id[128] = {0};
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->marker_start_id[0] = '\0';
            style->marker_mid_id[0] = '\0';
            style->marker_end_id[0] = '\0';
        } else if (sulfur_svg_parse_url_id(val, id, NULL)) {
            memcpy(style->marker_start_id, id, sizeof(id));
            memcpy(style->marker_mid_id, id, sizeof(id));
            memcpy(style->marker_end_id, id, sizeof(id));
        }
    } else if (strcmp(name, "marker-start") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->marker_start_id[0] = '\0';
        } else {
            (void)sulfur_svg_parse_url_id(val, style->marker_start_id, NULL);
        }
    } else if (strcmp(name, "marker-mid") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->marker_mid_id[0] = '\0';
        } else {
            (void)sulfur_svg_parse_url_id(val, style->marker_mid_id, NULL);
        }
    } else if (strcmp(name, "marker-end") == 0) {
        if (vlen == 4U && svg_strncasecmp(val, "none", 4U) == 0) {
            style->marker_end_id[0] = '\0';
        } else {
            (void)sulfur_svg_parse_url_id(val, style->marker_end_id, NULL);
        }
    } else if (strcmp(name, "transform") == 0) {
        sulfur_mat3d m;
        if (sulfur_svg_parse_transform(val, &m) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        style->has_css_transform = true;
        style->css_transform = m;
    } else if (strcmp(name, "paint-order") == 0 || strcmp(name, "mix-blend-mode") == 0 ||
               strcmp(name, "transform-origin") == 0 || strcmp(name, "transform-box") == 0 ||
               strcmp(name, "isolation") == 0 || strcmp(name, "mask-image") == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool svg_is_presentation_attr(const char *name)
{
    static const char *const k_attrs[] = {
        "color",                      "fill",
        "fill-opacity",               "fill-rule",
        "clip-rule",                  "stroke",
        "stroke-opacity",             "stroke-width",
        "stroke-linecap",             "stroke-linejoin",
        "stroke-miterlimit",          "stroke-dasharray",
        "stroke-dashoffset",          "vector-effect",
        "opacity",                    "display",
        "visibility",                 "overflow",
        "mask-type",                  "color-interpolation",
        "color-interpolation-filters","stop-color",
        "stop-opacity",               "flood-color",
        "flood-opacity",              "lighting-color",
        "font-size",                  "font-family",
        "text-anchor",                "clip-path",
        "mask",                       "filter",
        "marker",                     "marker-start",
        "marker-mid",                 "marker-end",
        "paint-order",                "mix-blend-mode",
        "transform-origin",           "transform-box",
        "isolation",                  "mask-image",
    };
    for (size_t i = 0U; i < sizeof(k_attrs) / sizeof(k_attrs[0]); ++i) {
        if (strcmp(name, k_attrs[i]) == 0) {
            return true;
        }
    }
    return false;
}

static void svg_free_vars(svg_css_var *vars, size_t count)
{
    for (size_t i = 0U; i < count; ++i) {
        free(vars[i].name);
        free(vars[i].value);
    }
    free(vars);
}

static bool svg_put_var(svg_css_var **vars, size_t *count, size_t *cap,
                        const char *name, const char *val)
{
    for (size_t i = 0U; i < *count; ++i) {
        if (strcmp((*vars)[i].name, name) == 0) {
            char *nv = svg_strndup_plain(val, strlen(val));
            if (nv == NULL) {
                return false;
            }
            free((*vars)[i].value);
            (*vars)[i].value = nv;
            return true;
        }
    }
    if (*count == *cap) {
        size_t ncap = *cap == 0U ? 8U : *cap * 2U;
        svg_css_var *grown = realloc(*vars, ncap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        *vars = grown;
        *cap = ncap;
    }
    char *nn = svg_strndup_plain(name, strlen(name));
    char *nv = svg_strndup_plain(val, strlen(val));
    if (nn == NULL || nv == NULL) {
        free(nn);
        free(nv);
        return false;
    }
    (*vars)[(*count)++] = (svg_css_var){.name = nn, .value = nv};
    return true;
}

sulfur_status sulfur_svg_resolve_node_style(
    const sulfur_svg *svg, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *parent_style,
    const sulfur_svg_node *selector_parent_override,
    sulfur_svg_computed_style *out)
{
    if (node == NULL || out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool can_cache = (selector_parent_override == NULL && svg != NULL);
    if (can_cache && node->cache != NULL &&
        node->cache->revision == svg->revision) {
        return sulfur_svg_style_clone(&node->cache->style, out);
    }

    sulfur_svg_computed_style parent_resolved = {0};
    bool free_parent_resolved = false;
    if (parent_style == NULL && node->parent != NULL && selector_parent_override == NULL) {
        sulfur_status pst = sulfur_svg_resolve_node_style(
            svg, node->parent, NULL, NULL, &parent_resolved);
        if (pst != SULFUR_STATUS_SUCCESS) {
            return pst;
        }
        parent_style = &parent_resolved;
        free_parent_resolved = true;
    }

    sulfur_svg_computed_style computed = {0};
    sulfur_status st = svg_inherit_from_parent(parent_style, node, &computed);
    if (st != SULFUR_STATUS_SUCCESS) {
        if (free_parent_resolved) {
            sulfur_svg_style_free(&parent_resolved);
        }
        return st;
    }

    svg_winner_decl *winners = NULL;
    size_t win_count = 0U;
    size_t win_cap = 0U;
    svg_css_decl *inline_decls = NULL;
    size_t inline_count = 0U;
    char *clean_inline = NULL;

    uint32_t pres_order = 0U;
    for (const svg_xml_attribute *attr = node->attributes; attr != NULL;
         attr = attr->next) {
        if (svg_is_presentation_attr(attr->name)) {
            if (!svg_winner_put(&winners, &win_count, &win_cap, attr->name,
                                attr->value,
                                svg_make_rank(false, 1U, 0U, pres_order++))) {
                st = SULFUR_STATUS_ALLOCATION_FAILED;
                goto done;
            }
        }
    }

    if (svg != NULL) {
        const svg_css_sheet *sheets[2] = {&svg->doc_sheet, &svg->ext_sheet};
        for (uint32_t s_idx = 0U; s_idx < 2U; ++s_idx) {
            const svg_css_sheet *sh = sheets[s_idx];
            uint32_t origin = 2U + s_idx;
            for (size_t r = 0U; r < sh->count; ++r) {
                const svg_css_rule *rule = &sh->rules[r];
                if (svg_match_rule(node, rule,
                                   selector_parent_override != NULL ? node : NULL,
                                   selector_parent_override)) {
                    for (size_t d = 0U; d < rule->decl_count; ++d) {
                        uint64_t rank = svg_make_rank(
                            rule->decls[d].important, origin, rule->specificity,
                            rule->order * 256U + (uint32_t)d);
                        if (!svg_winner_put(&winners, &win_count, &win_cap,
                                            rule->decls[d].name,
                                            rule->decls[d].value, rank)) {
                            st = SULFUR_STATUS_ALLOCATION_FAILED;
                            goto done;
                        }
                    }
                }
            }
        }
    }

    const char *inline_style = sulfur_svg_node_attribute(node, "style");
    if (inline_style != NULL && inline_style[0] != '\0') {
        clean_inline = svg_strip_css_comments(inline_style, strlen(inline_style));
        if (clean_inline == NULL ||
            !svg_parse_decls(clean_inline, strlen(clean_inline),
                             &inline_decls, &inline_count)) {
            st = SULFUR_STATUS_ALLOCATION_FAILED;
            goto done;
        }
        for (size_t d = 0U; d < inline_count; ++d) {
            uint64_t rank = svg_make_rank(inline_decls[d].important, 4U, 0U, (uint32_t)d);
            if (!svg_winner_put(&winners, &win_count, &win_cap,
                                inline_decls[d].name, inline_decls[d].value, rank)) {
                st = SULFUR_STATUS_ALLOCATION_FAILED;
                goto done;
            }
        }
    }

    svg_css_var *vars = NULL;
    size_t var_count = 0U;
    size_t var_cap = 0U;
    const sulfur_svg_node *var_parent =
        selector_parent_override != NULL ? selector_parent_override : node->parent;
    if (var_parent != NULL && var_parent->cache != NULL &&
        svg != NULL && var_parent->cache->revision == svg->revision) {
        for (size_t i = 0U; i < var_parent->cache->var_count; ++i) {
            if (!svg_put_var(&vars, &var_count, &var_cap,
                             var_parent->cache->vars[i].name,
                             var_parent->cache->vars[i].value)) {
                svg_free_vars(vars, var_count);
                st = SULFUR_STATUS_ALLOCATION_FAILED;
                goto done;
            }
        }
    }
    for (size_t i = 0U; i < win_count; ++i) {
        if (winners[i].name[0] == '-' && winners[i].name[1] == '-') {
            if (!svg_put_var(&vars, &var_count, &var_cap,
                             winners[i].name, winners[i].value)) {
                svg_free_vars(vars, var_count);
                st = SULFUR_STATUS_ALLOCATION_FAILED;
                goto done;
            }
        }
    }

    for (size_t pass = 0U; pass < 2U; ++pass) {
        for (size_t i = 0U; i < win_count; ++i) {
            const char *pname = winners[i].name;
            if (pname[0] == '-' && pname[1] == '-') {
                continue;
            }
            bool is_first_pass = (strcmp(pname, "color") == 0 ||
                                  strcmp(pname, "font-size") == 0);
            if ((pass == 0U) != is_first_pass) {
                continue;
            }
            bool ok = false;
            char *expanded = svg_expand_vars(winners[i].value, vars, var_count, 0U, &ok);
            if (!ok || expanded == NULL) {
                free(expanded);
                continue;
            }
            st = svg_apply_property(svg, &computed, parent_style, pname, expanded);
            free(expanded);
            if (st != SULFUR_STATUS_SUCCESS) {
                if (st == SULFUR_STATUS_UNSUPPORTED && svg != NULL) {
                    svg_set_diag(((sulfur_svg *)svg)->diagnostic,
                                 "unsupported SVG graphical property: %s", pname);
                }
                svg_free_vars(vars, var_count);
                goto done;
            }
        }
    }

    if (can_cache) {
        sulfur_svg_node *mut_node = (sulfur_svg_node *)node;
        if (mut_node->cache == NULL) {
            mut_node->cache = calloc(1U, sizeof(*mut_node->cache));
        } else {
            sulfur_svg_style_free(&mut_node->cache->style);
            svg_free_vars(mut_node->cache->vars, mut_node->cache->var_count);
            mut_node->cache->vars = NULL;
            mut_node->cache->var_count = 0U;
        }
        if (mut_node->cache != NULL) {
            if (sulfur_svg_style_clone(&computed, &mut_node->cache->style) ==
                SULFUR_STATUS_SUCCESS) {
                mut_node->cache->revision = svg->revision;
                mut_node->cache->vars = vars;
                mut_node->cache->var_count = var_count;
                vars = NULL;
                var_count = 0U;
            }
        }
    }
    svg_free_vars(vars, var_count);

done:
    for (size_t d = 0U; d < inline_count; ++d) {
        free(inline_decls[d].name);
        free(inline_decls[d].value);
    }
    free(inline_decls);
    free(clean_inline);
    free(winners);
    if (free_parent_resolved) {
        sulfur_svg_style_free(&parent_resolved);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        *out = computed;
    } else {
        sulfur_svg_style_free(&computed);
    }
    return st;
}

sulfur_status sulfur_svg_node_local_transform(
    const sulfur_svg_node *node, const sulfur_svg_computed_style *style,
    sulfur_mat3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (style != NULL && style->has_css_transform) {
        *out = style->css_transform;
        return SULFUR_STATUS_SUCCESS;
    }
    const char *attr = sulfur_svg_node_attribute(node, "transform");
    return sulfur_svg_parse_transform(attr, out);
}

static sulfur_status svg_path_push(sulfur_svg_path *path, sulfur_svg_path_cmd cmd)
{
    for (size_t i = 0U; i < 6U; ++i) {
        if (!isfinite(cmd.p[i]) || fabs(cmd.p[i]) > 1.0e12) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (path->count >= 262144U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (path->count == path->capacity) {
        size_t ncap = path->capacity == 0U ? 32U : path->capacity * 2U;
        sulfur_svg_path_cmd *grown = realloc(path->cmds, ncap * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        path->cmds = grown;
        path->capacity = ncap;
    }
    path->cmds[path->count++] = cmd;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_svg_path_free(sulfur_svg_path *path)
{
    if (path != NULL) {
        free(path->cmds);
        *path = (sulfur_svg_path){0};
    }
}

static sulfur_status svg_path_arc(sulfur_svg_path *path, double x0, double y0,
                                  double rx, double ry, double x_axis_deg,
                                  bool large_arc, bool sweep,
                                  double x1, double y1)
{
    sulfur_vec2d cubics[12];
    size_t seg_count = 0U;
    sulfur_status st = sulfur_arc_to_cubics_f64(
        (sulfur_vec2d){x0, y0}, rx, ry, x_axis_deg, large_arc, sweep,
        (sulfur_vec2d){x1, y1}, cubics, &seg_count);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    if (seg_count == 0U) {
        if (x0 != x1 || y0 != y1) {
            return svg_path_push(path, (sulfur_svg_path_cmd){
                .type = SULFUR_SVG_CMD_LINE,
                .p = {x1, y1},
            });
        }
        return SULFUR_STATUS_SUCCESS;
    }
    for (size_t i = 0U; i < seg_count; ++i) {
        const sulfur_vec2d *c = &cubics[i * 3U];
        st = svg_path_push(path, (sulfur_svg_path_cmd){
            .type = SULFUR_SVG_CMD_CUBIC,
            .p = {c[0].x, c[0].y, c[1].x, c[1].y, c[2].x, c[2].y},
        });
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void svg_skip_wsp_comma(const char **p)
{
    while (svg_is_space(**p)) {
        ++(*p);
    }
    if (**p == ',') {
        ++(*p);
        while (svg_is_space(**p)) {
            ++(*p);
        }
    }
}

static bool svg_parse_flag(const char **p, bool *flag_out)
{
    svg_skip_wsp_comma(p);
    if (**p == '0' || **p == '1') {
        *flag_out = (**p == '1');
        ++(*p);
        return true;
    }
    return false;
}

static bool svg_is_cmd_char(char c)
{
    switch (c) {
    case 'M': case 'm': case 'L': case 'l': case 'H': case 'h':
    case 'V': case 'v': case 'C': case 'c': case 'S': case 's':
    case 'Q': case 'q': case 'T': case 't': case 'A': case 'a':
    case 'Z': case 'z':
        return true;
    default:
        return false;
    }
}

sulfur_status sulfur_svg_parse_path_data(const char *data,
                                         sulfur_svg_path *path_out)
{
    if (path_out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *path_out = (sulfur_svg_path){0};
    if (data == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *p = data;
    while (svg_is_space(*p)) {
        ++p;
    }
    if (*p == '\0') {
        return SULFUR_STATUS_SUCCESS;
    }

    double cur_x = 0.0;
    double cur_y = 0.0;
    double sub_x = 0.0;
    double sub_y = 0.0;
    double ctrl_x = 0.0;
    double ctrl_y = 0.0;
    char prev_cmd = '\0';
    char cmd = '\0';
    bool has_subpath = false;
    sulfur_status st = SULFUR_STATUS_SUCCESS;

    while (*p != '\0') {
        while (svg_is_space(*p) || *p == ',') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        if (svg_is_cmd_char(*p)) {
            cmd = *p++;
            if (!has_subpath && cmd != 'M' && cmd != 'm') {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            if (cmd == 'Z' || cmd == 'z') {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                    .type = SULFUR_SVG_CMD_CLOSE,
                    .p = {sub_x, sub_y},
                });
                if (st != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                cur_x = sub_x;
                cur_y = sub_y;
                prev_cmd = 'Z';
                cmd = '\0';
                continue;
            }
        } else if (cmd == '\0') {
            st = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }

        bool rel = (cmd >= 'a' && cmd <= 'z');
        char up = rel ? (char)(cmd - 'a' + 'A') : cmd;

        if (up == 'M' || up == 'L' || up == 'T') {
            double x = 0.0, y = 0.0;
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &x, &p)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &y, &p)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            if (rel) {
                x += cur_x;
                y += cur_y;
            }
            if (up == 'M') {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                    .type = SULFUR_SVG_CMD_MOVE,
                    .p = {x, y},
                });
                sub_x = x;
                sub_y = y;
                has_subpath = true;
                cmd = rel ? 'l' : 'L';
                prev_cmd = 'M';
            } else if (up == 'L') {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                    .type = SULFUR_SVG_CMD_LINE,
                    .p = {x, y},
                });
                prev_cmd = 'L';
            } else {
                double qx = (prev_cmd == 'Q' || prev_cmd == 'T')
                                ? (2.0 * cur_x - ctrl_x)
                                : cur_x;
                double qy = (prev_cmd == 'Q' || prev_cmd == 'T')
                                ? (2.0 * cur_y - ctrl_y)
                                : cur_y;
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                    .type = SULFUR_SVG_CMD_QUAD,
                    .p = {qx, qy, x, y},
                });
                ctrl_x = qx;
                ctrl_y = qy;
                prev_cmd = 'T';
            }
            cur_x = x;
            cur_y = y;
        } else if (up == 'H' || up == 'V') {
            double v = 0.0;
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &v, &p)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            double nx = (up == 'H') ? (rel ? cur_x + v : v) : cur_x;
            double ny = (up == 'V') ? (rel ? cur_y + v : v) : cur_y;
            st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                .type = SULFUR_SVG_CMD_LINE,
                .p = {nx, ny},
            });
            cur_x = nx;
            cur_y = ny;
            prev_cmd = up;
        } else if (up == 'C') {
            double v[6] = {0.0};
            for (size_t i = 0U; i < 6U; ++i) {
                svg_skip_wsp_comma(&p);
                if (!sulfur_svg_parse_number(p, &v[i], &p)) {
                    st = SULFUR_STATUS_INVALID_ARGUMENT;
                    break;
                }
            }
            if (st != SULFUR_STATUS_SUCCESS) {
                break;
            }
            if (rel) {
                for (size_t i = 0U; i < 6U; i += 2U) {
                    v[i] += cur_x;
                    v[i + 1U] += cur_y;
                }
            }
            st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                .type = SULFUR_SVG_CMD_CUBIC,
                .p = {v[0], v[1], v[2], v[3], v[4], v[5]},
            });
            ctrl_x = v[2];
            ctrl_y = v[3];
            cur_x = v[4];
            cur_y = v[5];
            prev_cmd = 'C';
        } else if (up == 'S' || up == 'Q') {
            double v[4] = {0.0};
            for (size_t i = 0U; i < 4U; ++i) {
                svg_skip_wsp_comma(&p);
                if (!sulfur_svg_parse_number(p, &v[i], &p)) {
                    st = SULFUR_STATUS_INVALID_ARGUMENT;
                    break;
                }
            }
            if (st != SULFUR_STATUS_SUCCESS) {
                break;
            }
            if (rel) {
                for (size_t i = 0U; i < 4U; i += 2U) {
                    v[i] += cur_x;
                    v[i + 1U] += cur_y;
                }
            }
            if (up == 'S') {
                double c1x = (prev_cmd == 'C' || prev_cmd == 'S')
                                 ? (2.0 * cur_x - ctrl_x)
                                 : cur_x;
                double c1y = (prev_cmd == 'C' || prev_cmd == 'S')
                                 ? (2.0 * cur_y - ctrl_y)
                                 : cur_y;
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                    .type = SULFUR_SVG_CMD_CUBIC,
                    .p = {c1x, c1y, v[0], v[1], v[2], v[3]},
                });
                ctrl_x = v[0];
                ctrl_y = v[1];
                prev_cmd = 'S';
            } else {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                    .type = SULFUR_SVG_CMD_QUAD,
                    .p = {v[0], v[1], v[2], v[3]},
                });
                ctrl_x = v[0];
                ctrl_y = v[1];
                prev_cmd = 'Q';
            }
            cur_x = v[2];
            cur_y = v[3];
        } else if (up == 'A') {
            double rx = 0.0, ry = 0.0, rot = 0.0, x = 0.0, y = 0.0;
            bool large_arc = false, sweep = false;
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &rx, &p)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &ry, &p)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &rot, &p) ||
                !svg_parse_flag(&p, &large_arc) ||
                !svg_parse_flag(&p, &sweep)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &x, &p)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            svg_skip_wsp_comma(&p);
            if (!sulfur_svg_parse_number(p, &y, &p)) {
                st = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            if (rel) {
                x += cur_x;
                y += cur_y;
            }
            st = svg_path_arc(path_out, cur_x, cur_y, rx, ry, rot,
                              large_arc, sweep, x, y);
            cur_x = x;
            cur_y = y;
            prev_cmd = 'A';
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            break;
        }
    }

    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_path_free(path_out);
    }
    return st;
}

static sulfur_status svg_parse_points_shape(const char *pts, bool close_poly,
                                            sulfur_svg_path *path_out,
                                            bool *drawable_out)
{
    *drawable_out = false;
    if (pts == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *p = pts;
    size_t pair_count = 0U;
    double first_x = 0.0, first_y = 0.0;
    while (*p != '\0') {
        while (svg_is_space(*p) || *p == ',') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        double x = 0.0, y = 0.0;
        if (!sulfur_svg_parse_number(p, &x, &p)) {
            sulfur_svg_path_free(path_out);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        svg_skip_wsp_comma(&p);
        if (!sulfur_svg_parse_number(p, &y, &p)) {
            sulfur_svg_path_free(path_out);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status st;
        if (pair_count == 0U) {
            first_x = x;
            first_y = y;
            st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                .type = SULFUR_SVG_CMD_MOVE,
                .p = {x, y},
            });
        } else {
            st = svg_path_push(path_out, (sulfur_svg_path_cmd){
                .type = SULFUR_SVG_CMD_LINE,
                .p = {x, y},
            });
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_path_free(path_out);
            return st;
        }
        ++pair_count;
    }
    if (pair_count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (close_poly) {
        sulfur_status st = svg_path_push(path_out, (sulfur_svg_path_cmd){
            .type = SULFUR_SVG_CMD_CLOSE,
            .p = {first_x, first_y},
        });
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_path_free(path_out);
            return st;
        }
    }
    *drawable_out = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_build_shape_path(const sulfur_svg *svg,
                                          const sulfur_svg_node *node,
                                          double font_size,
                                          double vw, double vh,
                                          sulfur_svg_path *path_out,
                                          bool *drawable_out)
{
    if (node == NULL || path_out == NULL || drawable_out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *path_out = (sulfur_svg_path){0};
    *drawable_out = false;
    if (!node->is_svg_ns) {
        return SULFUR_STATUS_SUCCESS;
    }
    double dpi = svg != NULL ? svg->config.dpi : 96.0;
    double diag = sulfur_svg_viewport_diag(vw, vh);
    const char *tag = node->local_name;

    if (strcmp(tag, "path") == 0) {
        const char *d = sulfur_svg_node_attribute(node, "d");
        if (d == NULL || d[0] == '\0') {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_status st = sulfur_svg_parse_path_data(d, path_out);
        if (st == SULFUR_STATUS_SUCCESS && path_out->count > 0U) {
            *drawable_out = true;
        }
        return st;
    }
    if (strcmp(tag, "rect") == 0) {
        double x = sulfur_svg_attr_length(node, "x", dpi, font_size, vw, 0.0);
        double y = sulfur_svg_attr_length(node, "y", dpi, font_size, vh, 0.0);
        const char *w_attr = sulfur_svg_node_attribute(node, "width");
        const char *h_attr = sulfur_svg_node_attribute(node, "height");
        if (w_attr == NULL || h_attr == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_svg_length wl, hl;
        if (!sulfur_svg_parse_length(w_attr, false, &wl) ||
            !sulfur_svg_parse_length(h_attr, false, &hl)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        double w = sulfur_svg_resolve_length(wl, dpi, font_size, vw);
        double h = sulfur_svg_resolve_length(hl, dpi, font_size, vh);
        if (w == 0.0 || h == 0.0) {
            return SULFUR_STATUS_SUCCESS;
        }
        const char *rx_s = sulfur_svg_node_attribute(node, "rx");
        const char *ry_s = sulfur_svg_node_attribute(node, "ry");
        bool has_rx = rx_s != NULL && svg_strcasecmp(rx_s, "auto") != 0;
        bool has_ry = ry_s != NULL && svg_strcasecmp(ry_s, "auto") != 0;
        double rx = 0.0, ry = 0.0;
        if (has_rx) {
            sulfur_svg_length rl;
            if (!sulfur_svg_parse_length(rx_s, false, &rl)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            rx = sulfur_svg_resolve_length(rl, dpi, font_size, vw);
        }
        if (has_ry) {
            sulfur_svg_length rl;
            if (!sulfur_svg_parse_length(ry_s, false, &rl)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            ry = sulfur_svg_resolve_length(rl, dpi, font_size, vh);
        }
        if (has_rx && !has_ry) {
            ry = rx;
        } else if (!has_rx && has_ry) {
            rx = ry;
        }
        if (rx > w * 0.5) {
            rx = w * 0.5;
        }
        if (ry > h * 0.5) {
            ry = h * 0.5;
        }
        sulfur_status st = SULFUR_STATUS_SUCCESS;
        if (rx <= 0.0 || ry <= 0.0) {
            st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_MOVE, {x, y}});
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x + w, y}});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x + w, y + h}});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x, y + h}});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_CLOSE, {x, y}});
            }
        } else {
            st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_MOVE, {x + rx, y}});
            if (st == SULFUR_STATUS_SUCCESS && x + w - rx > x + rx) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x + w - rx, y}});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_arc(path_out, x + w - rx, y, rx, ry, 0.0, false, true, x + w, y + ry);
            }
            if (st == SULFUR_STATUS_SUCCESS && y + h - ry > y + ry) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x + w, y + h - ry}});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_arc(path_out, x + w, y + h - ry, rx, ry, 0.0, false, true, x + w - rx, y + h);
            }
            if (st == SULFUR_STATUS_SUCCESS && x + w - rx > x + rx) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x + rx, y + h}});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_arc(path_out, x + rx, y + h, rx, ry, 0.0, false, true, x, y + h - ry);
            }
            if (st == SULFUR_STATUS_SUCCESS && y + h - ry > y + ry) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x, y + ry}});
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_arc(path_out, x, y + ry, rx, ry, 0.0, false, true, x + rx, y);
            }
            if (st == SULFUR_STATUS_SUCCESS) {
                st = svg_path_push(path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_CLOSE, {x + rx, y}});
            }
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_path_free(path_out);
            return st;
        }
        *drawable_out = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(tag, "circle") == 0 || strcmp(tag, "ellipse") == 0) {
        double cx = sulfur_svg_attr_length(node, "cx", dpi, font_size, vw, 0.0);
        double cy = sulfur_svg_attr_length(node, "cy", dpi, font_size, vh, 0.0);
        double rx = 0.0, ry = 0.0;
        if (strcmp(tag, "circle") == 0) {
            const char *r_s = sulfur_svg_node_attribute(node, "r");
            if (r_s == NULL) {
                return SULFUR_STATUS_SUCCESS;
            }
            sulfur_svg_length rl;
            if (!sulfur_svg_parse_length(r_s, false, &rl)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            rx = ry = sulfur_svg_resolve_length(rl, dpi, font_size, diag);
        } else {
            const char *rx_s = sulfur_svg_node_attribute(node, "rx");
            const char *ry_s = sulfur_svg_node_attribute(node, "ry");
            bool has_rx = rx_s != NULL && svg_strcasecmp(rx_s, "auto") != 0;
            bool has_ry = ry_s != NULL && svg_strcasecmp(ry_s, "auto") != 0;
            if (!has_rx && !has_ry) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (has_rx) {
                sulfur_svg_length rl;
                if (!sulfur_svg_parse_length(rx_s, false, &rl)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                rx = sulfur_svg_resolve_length(rl, dpi, font_size, vw);
            }
            if (has_ry) {
                sulfur_svg_length rl;
                if (!sulfur_svg_parse_length(ry_s, false, &rl)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                ry = sulfur_svg_resolve_length(rl, dpi, font_size, vh);
            }
            if (has_rx && !has_ry) {
                ry = rx;
            } else if (!has_rx && has_ry) {
                rx = ry;
            }
        }
        if (rx == 0.0 || ry == 0.0) {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_status st = svg_path_push(
            path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_MOVE, {cx + rx, cy}});
        if (st == SULFUR_STATUS_SUCCESS) {
            st = svg_path_arc(path_out, cx + rx, cy, rx, ry, 0.0, false, true, cx - rx, cy);
        }
        if (st == SULFUR_STATUS_SUCCESS) {
            st = svg_path_arc(path_out, cx - rx, cy, rx, ry, 0.0, false, true, cx + rx, cy);
        }
        if (st == SULFUR_STATUS_SUCCESS) {
            st = svg_path_push(
                path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_CLOSE, {cx + rx, cy}});
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_path_free(path_out);
            return st;
        }
        *drawable_out = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(tag, "line") == 0) {
        double x1 = sulfur_svg_attr_length(node, "x1", dpi, font_size, vw, 0.0);
        double y1 = sulfur_svg_attr_length(node, "y1", dpi, font_size, vh, 0.0);
        double x2 = sulfur_svg_attr_length(node, "x2", dpi, font_size, vw, 0.0);
        double y2 = sulfur_svg_attr_length(node, "y2", dpi, font_size, vh, 0.0);
        sulfur_status st = svg_path_push(
            path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_MOVE, {x1, y1}});
        if (st == SULFUR_STATUS_SUCCESS) {
            st = svg_path_push(
                path_out, (sulfur_svg_path_cmd){SULFUR_SVG_CMD_LINE, {x2, y2}});
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_path_free(path_out);
            return st;
        }
        *drawable_out = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(tag, "polyline") == 0 || strcmp(tag, "polygon") == 0) {
        return svg_parse_points_shape(
            sulfur_svg_node_attribute(node, "points"),
            strcmp(tag, "polygon") == 0, path_out, drawable_out);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_path_flatten(const sulfur_svg_path *path,
                                      sulfur_mat3d screen_transform,
                                      double tolerance,
                                      sulfur_contour_f64 **contours_out,
                                      size_t *count_out)
{
    if (path == NULL || contours_out == NULL || count_out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *contours_out = NULL;
    *count_out = 0U;
    if (path->count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_contour_f64 *contours = NULL;
    size_t c_count = 0U;
    size_t c_cap = 0U;

    sulfur_vec2d *pts = NULL;
    size_t p_count = 0U;
    size_t p_cap = 0U;
    bool closed = false;
    sulfur_vec2d cur = {0.0, 0.0};
    sulfur_vec2d sub = {0.0, 0.0};
    double mat2x3[6] = {
        screen_transform.m[0], screen_transform.m[1], screen_transform.m[2],
        screen_transform.m[3], screen_transform.m[4], screen_transform.m[5],
    };
    sulfur_status st = SULFUR_STATUS_SUCCESS;

    for (size_t i = 0U; i <= path->count; ++i) {
        bool flush = (i == path->count) ||
                     (path->cmds[i].type == SULFUR_SVG_CMD_MOVE && p_count > 0U);
        if (flush && p_count > 0U) {
            if (c_count == c_cap) {
                size_t ncap = c_cap == 0U ? 8U : c_cap * 2U;
                sulfur_contour_f64 *grown = realloc(contours, ncap * sizeof(*grown));
                if (grown == NULL) {
                    st = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                contours = grown;
                c_cap = ncap;
            }
            contours[c_count++] = (sulfur_contour_f64){
                .points = pts,
                .count = p_count,
                .closed = closed,
            };
            pts = NULL;
            p_count = 0U;
            p_cap = 0U;
            closed = false;
        }
        if (i == path->count) {
            break;
        }
        sulfur_svg_path_cmd cmd = path->cmds[i];
        if (cmd.type == SULFUR_SVG_CMD_MOVE) {
            cur = (sulfur_vec2d){cmd.p[0], cmd.p[1]};
            sub = cur;
            pts = malloc(16U * sizeof(*pts));
            if (pts == NULL) {
                st = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            p_cap = 16U;
            pts[0] = cur;
            p_count = 1U;
            closed = false;
        } else if (cmd.type == SULFUR_SVG_CMD_LINE) {
            if (p_count == p_cap) {
                size_t ncap = p_cap == 0U ? 16U : p_cap * 2U;
                if (ncap > 262144U) {
                    st = SULFUR_STATUS_INVALID_RANGE;
                    break;
                }
                sulfur_vec2d *grown = realloc(pts, ncap * sizeof(*grown));
                if (grown == NULL) {
                    st = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                pts = grown;
                p_cap = ncap;
            }
            cur = (sulfur_vec2d){cmd.p[0], cmd.p[1]};
            pts[p_count++] = cur;
        } else if (cmd.type == SULFUR_SVG_CMD_QUAD) {
            st = sulfur_bezier_quadratic_flatten_f64(
                cur, (sulfur_vec2d){cmd.p[0], cmd.p[1]},
                (sulfur_vec2d){cmd.p[2], cmd.p[3]},
                mat2x3, tolerance, &pts, &p_count, &p_cap, 262144U);
            if (st != SULFUR_STATUS_SUCCESS) {
                break;
            }
            cur = (sulfur_vec2d){cmd.p[2], cmd.p[3]};
        } else if (cmd.type == SULFUR_SVG_CMD_CUBIC) {
            st = sulfur_bezier_cubic_flatten_f64(
                cur, (sulfur_vec2d){cmd.p[0], cmd.p[1]},
                (sulfur_vec2d){cmd.p[2], cmd.p[3]},
                (sulfur_vec2d){cmd.p[4], cmd.p[5]},
                mat2x3, tolerance, &pts, &p_count, &p_cap, 262144U);
            if (st != SULFUR_STATUS_SUCCESS) {
                break;
            }
            cur = (sulfur_vec2d){cmd.p[4], cmd.p[5]};
        } else if (cmd.type == SULFUR_SVG_CMD_CLOSE) {
            closed = true;
            cur = sub;
            if (i + 1U < path->count && path->cmds[i + 1U].type != SULFUR_SVG_CMD_MOVE) {
                if (c_count == c_cap) {
                    size_t ncap = c_cap == 0U ? 8U : c_cap * 2U;
                    sulfur_contour_f64 *grown = realloc(contours, ncap * sizeof(*grown));
                    if (grown == NULL) {
                        st = SULFUR_STATUS_ALLOCATION_FAILED;
                        break;
                    }
                    contours = grown;
                    c_cap = ncap;
                }
                contours[c_count++] = (sulfur_contour_f64){
                    .points = pts,
                    .count = p_count,
                    .closed = true,
                };
                pts = malloc(16U * sizeof(*pts));
                if (pts == NULL) {
                    st = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                p_cap = 16U;
                pts[0] = sub;
                p_count = 1U;
                closed = false;
            }
        }
    }
    free(pts);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_contours_free_f64(contours, c_count);
        return st;
    }
    *contours_out = contours;
    *count_out = c_count;
    return SULFUR_STATUS_SUCCESS;
}

static void svg_accum_point(double x, double y, bool *has,
                            double *min_x, double *min_y,
                            double *max_x, double *max_y)
{
    if (!*has) {
        *min_x = *max_x = x;
        *min_y = *max_y = y;
        *has = true;
    } else {
        if (x < *min_x) {
            *min_x = x;
        }
        if (y < *min_y) {
            *min_y = y;
        }
        if (x > *max_x) {
            *max_x = x;
        }
        if (y > *max_y) {
            *max_y = y;
        }
    }
}

bool sulfur_svg_path_bounds(const sulfur_svg_path *path,
                            sulfur_mat3d transform,
                            sulfur_svg_rect *bounds_out)
{
    if (path == NULL || bounds_out == NULL || path->count == 0U) {
        return false;
    }
    bool has = false;
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    sulfur_vec2d cur = {0.0, 0.0};
    sulfur_vec2d sub = {0.0, 0.0};

    for (size_t i = 0U; i < path->count; ++i) {
        sulfur_svg_path_cmd cmd = path->cmds[i];
        if (cmd.type == SULFUR_SVG_CMD_MOVE) {
            cur = (sulfur_vec2d){cmd.p[0], cmd.p[1]};
            sub = cur;
            sulfur_vec2d tp = sulfur_transform_2d_point_f64(transform, cur);
            svg_accum_point(tp.x, tp.y, &has, &x0, &y0, &x1, &y1);
        } else if (cmd.type == SULFUR_SVG_CMD_LINE) {
            cur = (sulfur_vec2d){cmd.p[0], cmd.p[1]};
            sulfur_vec2d tp = sulfur_transform_2d_point_f64(transform, cur);
            svg_accum_point(tp.x, tp.y, &has, &x0, &y0, &x1, &y1);
        } else if (cmd.type == SULFUR_SVG_CMD_QUAD) {
            sulfur_vec2d p0 = sulfur_transform_2d_point_f64(transform, cur);
            sulfur_vec2d p1 = sulfur_transform_2d_point_f64(
                transform, (sulfur_vec2d){cmd.p[0], cmd.p[1]});
            sulfur_vec2d p2 = sulfur_transform_2d_point_f64(
                transform, (sulfur_vec2d){cmd.p[2], cmd.p[3]});
            sulfur_vec2d bmin, bmax;
            sulfur_bezier_quadratic_bounds_f64(p0, p1, p2, &bmin, &bmax);
            svg_accum_point(bmin.x, bmin.y, &has, &x0, &y0, &x1, &y1);
            svg_accum_point(bmax.x, bmax.y, &has, &x0, &y0, &x1, &y1);
            cur = (sulfur_vec2d){cmd.p[2], cmd.p[3]};
        } else if (cmd.type == SULFUR_SVG_CMD_CUBIC) {
            sulfur_vec2d p0 = sulfur_transform_2d_point_f64(transform, cur);
            sulfur_vec2d p1 = sulfur_transform_2d_point_f64(transform, (sulfur_vec2d){cmd.p[0], cmd.p[1]});
            sulfur_vec2d p2 = sulfur_transform_2d_point_f64(transform, (sulfur_vec2d){cmd.p[2], cmd.p[3]});
            sulfur_vec2d p3 = sulfur_transform_2d_point_f64(transform, (sulfur_vec2d){cmd.p[4], cmd.p[5]});
            sulfur_vec2d bmin, bmax;
            sulfur_bezier_cubic_bounds_f64(p0, p1, p2, p3, &bmin, &bmax);
            svg_accum_point(bmin.x, bmin.y, &has, &x0, &y0, &x1, &y1);
            svg_accum_point(bmax.x, bmax.y, &has, &x0, &y0, &x1, &y1);
            cur = (sulfur_vec2d){cmd.p[4], cmd.p[5]};
        } else if (cmd.type == SULFUR_SVG_CMD_CLOSE) {
            cur = sub;
        }
    }
    if (!has) {
        return false;
    }
    *bounds_out = (sulfur_svg_rect){
        .x = x0,
        .y = y0,
        .width = x1 - x0,
        .height = y1 - y0,
    };
    return true;
}

static void svg_xml_destroy(sulfur_svg_node *node)
{
    while (node != NULL) {
        sulfur_svg_node *next = node->next;
        svg_xml_destroy(node->children);
        svg_xml_attribute *attribute = node->attributes;
        while (attribute != NULL) {
            svg_xml_attribute *next_attribute = attribute->next;
            free(attribute->name);
            free(attribute->value);
            free(attribute);
            attribute = next_attribute;
        }
        if (node->cache != NULL) {
            sulfur_svg_style_free(&node->cache->style);
            svg_free_vars(node->cache->vars, node->cache->var_count);
            free(node->cache);
        }
        free(node->name);
        free(node->text);
        free(node);
        node = next;
    }
}

static void svg_invalidate_node_caches(sulfur_svg_node *node)
{
    while (node != NULL) {
        if (node->cache != NULL) {
            node->cache->revision = 0U;
        }
        svg_invalidate_node_caches(node->children);
        node = node->next;
    }
}

static bool svg_charge_retained(svg_xml_state *state, size_t bytes)
{
    if (bytes > state->config->max_retained_bytes - state->retained_bytes) {
        state->status = SULFUR_STATUS_INVALID_RANGE;
        svg_set_diag(state->diagnostic, "exceeded max_retained_bytes");
        return false;
    }
    state->retained_bytes += bytes;
    return true;
}

static char *svg_xml_copy(svg_xml_state *state, const char *value, size_t length)
{
    if (length == SIZE_MAX || !svg_charge_retained(state, length + 1U)) {
        return NULL;
    }
    char *copy = malloc(length + 1U);
    if (copy == NULL) {
        state->status = SULFUR_STATUS_ALLOCATION_FAILED;
        return NULL;
    }
    memcpy(copy, value, length);
    copy[length] = '\0';
    return copy;
}

static void svg_xml_abort(svg_xml_state *state)
{
    XML_StopParser(state->parser, XML_FALSE);
}

static bool svg_is_disallowed_event_attr(const char *attr_name)
{
    const char *sep = strrchr(attr_name, '|');
    const char *local = sep == NULL ? attr_name : sep + 1;
    return svg_strncasecmp(local, "on", 2U) == 0 && local[2] != '\0';
}

static void svg_xml_start(void *user_data, const XML_Char *name,
                          const XML_Char **attributes)
{
    svg_xml_state *state = user_data;
    if (state->depth >= state->config->max_xml_depth ||
        state->element_count >= state->config->max_elements) {
        state->status = SULFUR_STATUS_INVALID_RANGE;
        svg_set_diag(state->diagnostic, "exceeded XML depth or element limit");
        svg_xml_abort(state);
        return;
    }

    const char *sep = strrchr(name, '|');
    const char *local = sep == NULL ? name : sep + 1;
    bool is_svg_ns = (sep == NULL) ||
                     ((size_t)(sep - name) == 26U &&
                      strncmp(name, "http://www.w3.org/2000/svg", 26U) == 0);

    if (state->root == NULL && (!is_svg_ns || strcmp(local, "svg") != 0)) {
        state->status = SULFUR_STATUS_INVALID_ARGUMENT;
        svg_set_diag(state->diagnostic, "root element must be <svg>");
        svg_xml_abort(state);
        return;
    }
    if (svg_strcasecmp(local, "script") == 0) {
        state->status = SULFUR_STATUS_INVALID_ARGUMENT;
        svg_set_diag(state->diagnostic, "<script> element is disallowed");
        svg_xml_abort(state);
        return;
    }
    if (!svg_charge_retained(state, sizeof(sulfur_svg_node))) {
        svg_xml_abort(state);
        return;
    }
    sulfur_svg_node *node = calloc(1U, sizeof(*node));
    if (node == NULL) {
        state->status = SULFUR_STATUS_ALLOCATION_FAILED;
        svg_xml_abort(state);
        return;
    }
    if (state->root == NULL) {
        state->root = node;
    } else {
        node->parent = state->current;
        node->text_offset_before = state->current->text_length;
        if (state->current->last_child != NULL) {
            state->current->last_child->next = node;
        } else {
            state->current->children = node;
        }
        state->current->last_child = node;
    }
    state->current = node;
    state->depth++;
    state->element_count++;
    node->name = svg_xml_copy(state, name, strlen(name));
    if (node->name == NULL) {
        svg_xml_abort(state);
        return;
    }
    const char *copied_sep = strrchr(node->name, '|');
    node->local_name = copied_sep == NULL ? node->name : copied_sep + 1;
    node->is_svg_ns = is_svg_ns;

    size_t count = 0U;
    for (const XML_Char **pair = attributes; *pair != NULL; pair += 2) {
        if (count++ >= state->config->max_attributes_per_element) {
            state->status = SULFUR_STATUS_INVALID_RANGE;
            svg_set_diag(state->diagnostic, "exceeded max_attributes_per_element");
            svg_xml_abort(state);
            return;
        }
        if (svg_is_disallowed_event_attr(pair[0])) {
            state->status = SULFUR_STATUS_INVALID_ARGUMENT;
            svg_set_diag(state->diagnostic, "event handler attribute disallowed");
            svg_xml_abort(state);
            return;
        }
        if (!svg_charge_retained(state, sizeof(svg_xml_attribute))) {
            svg_xml_abort(state);
            return;
        }
        svg_xml_attribute *attribute = calloc(1U, sizeof(*attribute));
        if (attribute == NULL) {
            state->status = SULFUR_STATUS_ALLOCATION_FAILED;
            svg_xml_abort(state);
            return;
        }
        attribute->next = node->attributes;
        node->attributes = attribute;
        attribute->name = svg_xml_copy(state, pair[0], strlen(pair[0]));
        if (attribute->name == NULL) {
            svg_xml_abort(state);
            return;
        }
        attribute->value = svg_xml_copy(state, pair[1], strlen(pair[1]));
        if (attribute->value == NULL) {
            svg_xml_abort(state);
            return;
        }
        if (strcmp(attribute->name, "id") == 0 && attribute->value[0] != '\0' &&
            ++state->identifier_count > state->config->max_identifiers) {
            state->status = SULFUR_STATUS_INVALID_RANGE;
            svg_set_diag(state->diagnostic, "exceeded max_identifiers");
            svg_xml_abort(state);
            return;
        }
    }
}

static void svg_xml_end(void *user_data, const XML_Char *name)
{
    svg_xml_state *state = user_data;
    (void)name;
    state->current = state->current->parent;
    state->depth--;
}

static void svg_xml_text(void *user_data, const XML_Char *text, int length)
{
    svg_xml_state *state = user_data;
    sulfur_svg_node *node = state->current;
    if (node == NULL || length <= 0) {
        return;
    }
    size_t count = (size_t)length;
    if (count > SIZE_MAX - node->text_length - 1U ||
        !svg_charge_retained(state, count)) {
        if (state->status == SULFUR_STATUS_SUCCESS) {
            state->status = SULFUR_STATUS_INVALID_RANGE;
        }
        svg_xml_abort(state);
        return;
    }
    size_t needed = node->text_length + count + 1U;
    if (needed > node->text_capacity) {
        size_t capacity = node->text_capacity == 0U ? 64U : node->text_capacity;
        while (capacity < needed) {
            if (capacity > SIZE_MAX / 2U) {
                capacity = needed;
                break;
            }
            capacity *= 2U;
        }
        char *grown = realloc(node->text, capacity);
        if (grown == NULL) {
            state->status = SULFUR_STATUS_ALLOCATION_FAILED;
            svg_xml_abort(state);
            return;
        }
        node->text = grown;
        node->text_capacity = capacity;
    }
    memcpy(node->text + node->text_length, text, count);
    node->text_length += count;
    node->text[node->text_length] = '\0';
}

static void svg_xml_doctype(void *user_data, const XML_Char *name,
                            const XML_Char *system_id,
                            const XML_Char *public_id, int internal_subset)
{
    svg_xml_state *state = user_data;
    (void)name;
    (void)system_id;
    (void)public_id;
    (void)internal_subset;
    state->status = SULFUR_STATUS_INVALID_ARGUMENT;
    svg_set_diag(state->diagnostic, "DOCTYPE declarations are disallowed");
    svg_xml_abort(state);
}

static int svg_xml_external(XML_Parser parser, const XML_Char *context,
                            const XML_Char *base, const XML_Char *system_id,
                            const XML_Char *public_id)
{
    (void)parser;
    (void)context;
    (void)base;
    (void)system_id;
    (void)public_id;
    return XML_STATUS_ERROR;
}

static sulfur_status svg_xml_parse(const void *data, size_t byte_count,
                                   const sulfur_svg_configuration *config,
                                   sulfur_svg_node **document,
                                   size_t *identifier_count,
                                   size_t *retained_out,
                                   char diagnostic_out[256])
{
    *document = NULL;
    *identifier_count = 0U;
    *retained_out = 0U;
    diagnostic_out[0] = '\0';
    svg_xml_state state = {.config = config, .status = SULFUR_STATUS_SUCCESS};
    state.parser = XML_ParserCreateNS(NULL, '|');
    if (state.parser == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    XML_SetUserData(state.parser, &state);
    XML_SetElementHandler(state.parser, svg_xml_start, svg_xml_end);
    XML_SetCharacterDataHandler(state.parser, svg_xml_text);
    XML_SetStartDoctypeDeclHandler(state.parser, svg_xml_doctype);
    XML_SetExternalEntityRefHandler(state.parser, svg_xml_external);
    XML_SetParamEntityParsing(state.parser, XML_PARAM_ENTITY_PARSING_NEVER);
    size_t offset = 0U;
    while (offset < byte_count && state.status == SULFUR_STATUS_SUCCESS) {
        size_t chunk = byte_count - offset;
        if (chunk > 65536U) {
            chunk = 65536U;
        }
        int last = chunk == byte_count - offset;
        if (XML_Parse(state.parser, (const char *)data + offset, (int)chunk,
                      last) != XML_STATUS_OK) {
            if (state.status == SULFUR_STATUS_SUCCESS) {
                state.status = SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (state.diagnostic[0] == '\0') {
                svg_set_diag(state.diagnostic,
                             "XML error at line %" PRIu64 ", column %" PRIu64 ": %s",
                             XML_GetCurrentLineNumber64(state.parser),
                             XML_GetCurrentColumnNumber64(state.parser),
                             XML_ErrorString(XML_GetErrorCode(state.parser)));
            }
        }
        offset += chunk;
    }
    if (state.status == SULFUR_STATUS_SUCCESS && state.root == NULL) {
        state.status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memcpy(diagnostic_out, state.diagnostic, 256U);
    if (state.status == SULFUR_STATUS_SUCCESS) {
        *document = state.root;
        *identifier_count = state.identifier_count;
        *retained_out = state.retained_bytes;
    } else {
        svg_xml_destroy(state.root);
    }
    XML_ParserFree(state.parser);
    return state.status;
}

static const char *svg_xml_id(const sulfur_svg_node *node)
{
    if (!node->is_svg_ns) {
        return NULL;
    }
    for (const svg_xml_attribute *attribute = node->attributes;
         attribute != NULL; attribute = attribute->next) {
        if (strcmp(attribute->name, "id") == 0 && attribute->value[0] != '\0') {
            return attribute->value;
        }
    }
    return NULL;
}

static size_t svg_xml_id_hash(const char *id)
{
    size_t hash = (size_t)2166136261U;
    for (const unsigned char *character = (const unsigned char *)id;
         *character != '\0'; ++character) {
        hash = (hash ^ *character) * (size_t)16777619U;
    }
    return hash;
}

static void svg_xml_index_nodes(sulfur_svg *svg, sulfur_svg_node *node)
{
    for (sulfur_svg_node *current = node; current != NULL;
         current = current->next) {
        const char *id = svg_xml_id(current);
        if (id != NULL) {
            size_t slot = svg_xml_id_hash(id) & (svg->id_index_capacity - 1U);
            while (svg->id_index[slot] != NULL) {
                if (strcmp(svg_xml_id(svg->id_index[slot]), id) == 0) {
                    break;
                }
                slot = (slot + 1U) & (svg->id_index_capacity - 1U);
            }
            if (svg->id_index[slot] == NULL) {
                svg->id_index[slot] = current;
            }
        }
        svg_xml_index_nodes(svg, current->children);
    }
}

static const sulfur_svg_node *svg_xml_find_id(const sulfur_svg *svg, const char *id)
{
    if (svg == NULL || id == NULL || svg->id_index_capacity == 0U) {
        return NULL;
    }
    size_t slot = svg_xml_id_hash(id) & (svg->id_index_capacity - 1U);
    while (svg->id_index[slot] != NULL) {
        if (strcmp(svg_xml_id(svg->id_index[slot]), id) == 0) {
            return svg->id_index[slot];
        }
        slot = (slot + 1U) & (svg->id_index_capacity - 1U);
    }
    return NULL;
}

static sulfur_status svg_collect_doc_styles(sulfur_svg *svg,
                                            const sulfur_svg_node *node,
                                            uint32_t *order_counter)
{
    for (const sulfur_svg_node *cur = node; cur != NULL; cur = cur->next) {
        if (cur->is_svg_ns && strcmp(cur->local_name, "style") == 0 &&
            cur->text != NULL && cur->text_length > 0U) {
            const char *type = sulfur_svg_node_attribute(cur, "type");
            if (type == NULL || type[0] == '\0' ||
                svg_strcasecmp(type, "text/css") == 0) {
                sulfur_status st = svg_parse_stylesheet(
                    cur->text, cur->text_length, order_counter, &svg->doc_sheet);
                if (st != SULFUR_STATUS_SUCCESS) {
                    return st;
                }
            }
        }
        sulfur_status st = svg_collect_doc_styles(svg, cur->children, order_counter);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_svg_configuration_default(sulfur_svg_configuration *config)
{
    if (config == NULL) {
        return;
    }
    *config = (sulfur_svg_configuration){
        .max_source_bytes = 16U * 1024U * 1024U,
        .max_retained_bytes = 16U * 1024U * 1024U,
        .max_elements = 100000U,
        .max_identifiers = 100000U,
        .max_xml_depth = 256U,
        .max_attributes_per_element = 128U,
        .max_output_dimension = 16384U,
        .max_output_pixels = 64U * 1024U * 1024U,
        .max_output_bytes = 256U * 1024U * 1024U,
        .dpi = 96.0,
    };
}

static bool pixel_length(sulfur_svg_length length, double dpi, double *pixels)
{
    double factor = 0.0;
    switch (length.unit) {
    case SULFUR_SVG_UNIT_PX: factor = 1.0; break;
    case SULFUR_SVG_UNIT_IN: factor = dpi; break;
    case SULFUR_SVG_UNIT_CM: factor = dpi / 2.54; break;
    case SULFUR_SVG_UNIT_MM: factor = dpi / 25.4; break;
    case SULFUR_SVG_UNIT_PT: factor = dpi / 72.0; break;
    case SULFUR_SVG_UNIT_PC: factor = dpi / 6.0; break;
    case SULFUR_SVG_UNIT_EM: factor = 16.0; break;
    case SULFUR_SVG_UNIT_EX:
    case SULFUR_SVG_UNIT_CH: factor = 8.0; break;
    default: return false;
    }
    *pixels = length.value * factor;
    return isfinite(*pixels) && *pixels > 0.0;
}

static sulfur_status read_info(sulfur_svg *svg)
{
    const char *width = sulfur_svg_node_attribute(svg->document, "width");
    const char *height = sulfur_svg_node_attribute(svg->document, "height");
    const char *viewbox = sulfur_svg_node_attribute(svg->document, "viewBox");
    if (width != NULL) {
        svg->info.has_width = sulfur_svg_parse_length(width, false, &svg->info.width);
        if (!svg->info.has_width) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (height != NULL) {
        svg->info.has_height = sulfur_svg_parse_length(height, false, &svg->info.height);
        if (!svg->info.has_height) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (viewbox != NULL) {
        if (!sulfur_svg_parse_viewbox(viewbox, &svg->info.viewbox)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        svg->info.has_viewbox = true;
    }
    svg->info.has_intrinsic_pixels = svg->info.has_width && svg->info.has_height &&
        pixel_length(svg->info.width, svg->config.dpi, &svg->info.intrinsic_pixel_width) &&
        pixel_length(svg->info.height, svg->config.dpi, &svg->info.intrinsic_pixel_height);
    if (svg->info.has_viewbox) {
        svg->info.has_aspect_ratio = true;
        svg->info.aspect_ratio = svg->info.viewbox.width / svg->info.viewbox.height;
    } else if (svg->info.has_intrinsic_pixels) {
        svg->info.has_aspect_ratio = true;
        svg->info.aspect_ratio = svg->info.intrinsic_pixel_width /
                                 svg->info.intrinsic_pixel_height;
    }
    svg->info.requires_viewport = !svg->info.has_intrinsic_pixels;
    if (svg->info.has_aspect_ratio &&
        (!isfinite(svg->info.aspect_ratio) || svg->info.aspect_ratio <= 0.0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_load_memory_configuration(const void *data, size_t byte_count,
                                             const sulfur_svg_configuration *config,
                                             sulfur_svg **svg)
{
    if (svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *svg = NULL;
    sulfur_svg_configuration defaults;
    sulfur_svg_configuration_default(&defaults);
    sulfur_svg_configuration effective = defaults;
    if (config != NULL) {
        effective = *config;
        if (effective.max_retained_bytes == 0U) {
            effective.max_retained_bytes = defaults.max_retained_bytes;
        }
        if (effective.max_elements == 0U) {
            effective.max_elements = defaults.max_elements;
        }
        if (effective.max_identifiers == 0U) {
            effective.max_identifiers = defaults.max_identifiers;
        }
        if (effective.max_xml_depth == 0U) {
            effective.max_xml_depth = defaults.max_xml_depth;
        }
        if (effective.max_attributes_per_element == 0U) {
            effective.max_attributes_per_element = defaults.max_attributes_per_element;
        }
    }
    if (data == NULL || byte_count == 0U || effective.max_source_bytes == 0U ||
        effective.max_output_dimension == 0U || effective.max_output_pixels == 0U ||
        effective.max_output_bytes == 0U || !isfinite(effective.dpi) ||
        effective.dpi <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > effective.max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_svg_node *document = NULL;
    size_t identifier_count = 0U;
    size_t retained = 0U;
    char diag[256];
    sulfur_status parse_status = svg_xml_parse(
        data, byte_count, &effective, &document, &identifier_count, &retained, diag);
    if (parse_status != SULFUR_STATUS_SUCCESS) {
        return parse_status;
    }
    sulfur_svg *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        svg_xml_destroy(document);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->document = document;
    created->config = effective;
    created->base_retained_bytes = retained;
    created->revision = 1U;
    memcpy(created->diagnostic, diag, sizeof(diag));

    if (identifier_count > 0U) {
        size_t capacity = 2U;
        if (identifier_count > SIZE_MAX / 2U) {
            sulfur_svg_destroy(created);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        while (capacity <= identifier_count * 2U) {
            if (capacity > SIZE_MAX / 2U) {
                sulfur_svg_destroy(created);
                return SULFUR_STATUS_INVALID_RANGE;
            }
            capacity *= 2U;
        }
        created->id_index = calloc(capacity, sizeof(*created->id_index));
        if (created->id_index == NULL) {
            sulfur_svg_destroy(created);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        created->id_index_capacity = capacity;
        svg_xml_index_nodes(created, created->document);
    }
    sulfur_status info_status = read_info(created);
    if (info_status != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_destroy(created);
        return info_status;
    }
    uint32_t order_counter = 0U;
    sulfur_status css_status = svg_collect_doc_styles(
        created, created->document, &order_counter);
    if (css_status != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_destroy(created);
        return css_status;
    }
    *svg = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_load_memory(const void *data, size_t byte_count,
                                      sulfur_svg **svg)
{
    return sulfur_svg_load_memory_configuration(data, byte_count, NULL, svg);
}

sulfur_status sulfur_svg_load_string(const char *markup, sulfur_svg **svg)
{
    if (markup == NULL) {
        if (svg != NULL) {
            *svg = NULL;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_svg_load_memory(markup, strlen(markup), svg);
}

sulfur_status svg_load_memory_from(const void *data, size_t size, const char *source,
    const sulfur_svg_configuration *config, sulfur_svg **svg)
{
    sulfur_status status = sulfur_svg_load_memory_configuration(data, size, config, svg);
    if (status != SULFUR_STATUS_SUCCESS || source == NULL) {
        return status;
    }
    const size_t bytes = strlen(source) + 1U;
    if (bytes > (*svg)->config.max_retained_bytes - (*svg)->base_retained_bytes) {
        status = SULFUR_STATUS_INVALID_RANGE;
    } else {
        (*svg)->source = malloc(bytes);
        if ((*svg)->source != NULL) {
            memcpy((*svg)->source, source, bytes);
            (*svg)->base_retained_bytes += bytes;
        } else {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_destroy(*svg);
        *svg = NULL;
    }
    return status;
}

const char *svg_source_location(const sulfur_svg *svg)
{
    return svg->source;
}

sulfur_status sulfur_svg_load(const char *location, const sulfur_svg_configuration *config, sulfur_svg **svg)
{
    if (svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *svg = NULL;
    sulfur_svg_configuration effective;
    sulfur_svg_configuration_default(&effective);
    if (config != NULL) {
        effective = *config;
    }
    if (effective.max_source_bytes == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_asset_resource resource;
    sulfur_asset_location identity;
    sulfur_status status = asset_load_location(location, effective.max_source_bytes, NULL, &resource, &identity);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = svg_load_memory_from(resource.data, resource.size, identity.effective, &effective, svg);
    }
    sulfur_asset_resource_release(&resource);
    return status;
}

sulfur_status sulfur_visual_load_memory(const void *data, size_t size, const char *source, sulfur_visual **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (data == NULL || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_visual *visual = calloc(1U, sizeof(*visual));
    if (visual == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const unsigned char *bytes = data;
    size_t first = size >= 3U && memcmp(bytes, "\xEF\xBB\xBF", 3U) == 0 ? 3U : 0U;
    while (first < size && (bytes[first] == ' ' || bytes[first] == '\t' ||
        bytes[first] == '\n' || bytes[first] == '\r')) {
        ++first;
    }
    const bool xml = (first < size && bytes[first] == '<') ||
        (size >= 2U && (memcmp(bytes, "\xff\xfe", 2U) == 0 || memcmp(bytes, "\xfe\xff", 2U) == 0 ||
        (bytes[0] == 0 && bytes[1] == '<')));
    const sulfur_status status = xml ? svg_load_memory_from(data, size, source, NULL, &visual->svg) :
        sulfur_image_decode_memory_with_limits(data, size, NULL, &visual->image);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = visual;
    } else {
        sulfur_visual_destroy(visual);
    }
    return status;
}

sulfur_status sulfur_visual_load(const char *location, sulfur_visual **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    sulfur_asset_resource resource;
    sulfur_asset_location identity;
    sulfur_status status = asset_load_location(location, 64U << 20U, NULL, &resource, &identity);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_visual_load_memory(resource.data, resource.size, identity.effective, out);
    }
    sulfur_asset_resource_release(&resource);
    return status;
}

const sulfur_svg *sulfur_visual_get_svg(const sulfur_visual *visual)
{
    return visual == NULL ? NULL : visual->svg;
}

const sulfur_image *sulfur_visual_get_image(const sulfur_visual *visual)
{
    return visual == NULL ? NULL : visual->image;
}

void sulfur_visual_destroy(sulfur_visual *visual)
{
    if (visual != NULL) {
        sulfur_svg_destroy(visual->svg);
        sulfur_image_destroy(visual->image);
        free(visual);
    }
}

sulfur_status sulfur_svg_load_file_configuration(const char *path, const sulfur_svg_configuration *config, sulfur_svg **svg)
{
    const sulfur_status status = sulfur_svg_load(path, config, svg);
    return status == SULFUR_STATUS_TRANSFER_FAILED ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
}

sulfur_status sulfur_svg_load_file(const char *path, sulfur_svg **svg)
{
    return sulfur_svg_load_file_configuration(path, NULL, svg);
}

void sulfur_svg_destroy(sulfur_svg *svg)
{
    if (svg == NULL) {
        return;
    }
    svg_css_sheet_free(&svg->doc_sheet);
    svg_css_sheet_free(&svg->ext_sheet);
    free(svg->id_index);
    free(svg->stylesheet);
    free(svg->source);
    svg_xml_destroy(svg->document);
    free(svg);
}

sulfur_status sulfur_svg_get_information(const sulfur_svg *svg, sulfur_svg_information *info)
{
    if (svg == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = svg->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_has_element(const sulfur_svg *svg, const char *id,
                                      bool *exists)
{
    if (svg == NULL || exists == NULL || id == NULL || id[0] == '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *exists = svg_xml_find_id(svg, id) != NULL;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct svg_ref_guard {
    const sulfur_svg_node *stack[64];
    size_t depth;
    size_t total_expansions;
} svg_ref_guard;

static sulfur_status svg_ref_enter(svg_ref_guard *guard,
                                   const sulfur_svg_node *target)
{
    for (size_t i = 0U; i < guard->depth; ++i) {
        if (guard->stack[i] == target) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (guard->depth >= 64U || guard->total_expansions >= 4096U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    guard->stack[guard->depth++] = target;
    guard->total_expansions++;
    return SULFUR_STATUS_SUCCESS;
}

static void svg_ref_leave(svg_ref_guard *guard)
{
    if (guard->depth > 0U) {
        guard->depth--;
    }
}

static bool svg_is_non_rendering_container(const char *tag)
{
    return strcmp(tag, "defs") == 0 || strcmp(tag, "symbol") == 0 ||
           strcmp(tag, "clipPath") == 0 || strcmp(tag, "mask") == 0 ||
           strcmp(tag, "pattern") == 0 || strcmp(tag, "marker") == 0 ||
           strcmp(tag, "filter") == 0 || strcmp(tag, "linearGradient") == 0 ||
           strcmp(tag, "radialGradient") == 0 || strcmp(tag, "style") == 0 ||
           strcmp(tag, "title") == 0 || strcmp(tag, "desc") == 0 ||
           strcmp(tag, "metadata") == 0 || strcmp(tag, "foreignObject") == 0;
}

static void svg_union_rect(sulfur_svg_rect *acc, bool *has_acc,
                           sulfur_svg_rect r)
{
    if (!*has_acc) {
        *acc = r;
        *has_acc = true;
    } else {
        double rx = fmax(acc->x + acc->width, r.x + r.width);
        double by = fmax(acc->y + acc->height, r.y + r.height);
        acc->x = fmin(acc->x, r.x);
        acc->y = fmin(acc->y, r.y);
        acc->width = rx - acc->x;
        acc->height = by - acc->y;
    }
}

static sulfur_status svg_eval_bounds(
    const sulfur_svg *svg, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *parent_style,
    const sulfur_svg_node *selector_parent_override,
    sulfur_mat3d ctm, double vw, double vh,
    bool include_stroke, bool is_direct_target,
    svg_ref_guard *guard,
    sulfur_svg_rect *bounds_out, bool *has_bounds_out)
{
    *has_bounds_out = false;
    if (node == NULL || !node->is_svg_ns) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *tag = node->local_name;
    if (!is_direct_target && svg_is_non_rendering_container(tag)) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_svg_computed_style style = {0};
    sulfur_status st = sulfur_svg_resolve_node_style(
        svg, node, parent_style, selector_parent_override, &style);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    if (style.display_none) {
        sulfur_svg_style_free(&style);
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_mat3d local_m = sulfur_mat3d_identity();
    st = sulfur_svg_node_local_transform(node, &style, &local_m);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&style);
        return st;
    }
    sulfur_mat3d m = sulfur_mat3d_multiply(ctm, local_m);
    double dpi = svg->config.dpi;

    if (strcmp(tag, "text") == 0 || strcmp(tag, "tspan") == 0) {
        sulfur_svg_style_free(&style);
        return include_stroke ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_SUCCESS;
    }

    if (strcmp(tag, "image") == 0) {
        double ix = sulfur_svg_attr_length(node, "x", dpi, style.font_size, vw, 0.0);
        double iy = sulfur_svg_attr_length(node, "y", dpi, style.font_size, vh, 0.0);
        double iw = sulfur_svg_attr_length(node, "width", dpi, style.font_size, vw, 0.0);
        double ih = sulfur_svg_attr_length(node, "height", dpi, style.font_size, vh, 0.0);
        if (iw > 0.0 && ih > 0.0) {
            double bx0, by0, bx1, by1;
            sulfur_transform_2d_bounds_f64(m, ix, iy, ix + iw, iy + ih,
                                           &bx0, &by0, &bx1, &by1);
            *bounds_out = (sulfur_svg_rect){bx0, by0, bx1 - bx0, by1 - by0};
            *has_bounds_out = true;
        }
        sulfur_svg_style_free(&style);
        return SULFUR_STATUS_SUCCESS;
    }

    if (strcmp(tag, "use") == 0) {
        const char *href = sulfur_svg_node_href(node);
        if (href == NULL || href[0] != '#') {
            sulfur_svg_style_free(&style);
            return href == NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_svg_node *ref = svg_xml_find_id(svg, href + 1);
        if (ref == NULL) {
            sulfur_svg_style_free(&style);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        st = svg_ref_enter(guard, ref);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&style);
            return st;
        }
        double ux = sulfur_svg_attr_length(node, "x", dpi, style.font_size, vw, 0.0);
        double uy = sulfur_svg_attr_length(node, "y", dpi, style.font_size, vh, 0.0);
        sulfur_mat3d use_m = sulfur_mat3d_multiply(m, sulfur_transform_2d_translation_f64(ux, uy));
        double child_vw = vw;
        double child_vh = vh;
        if (strcmp(ref->local_name, "symbol") == 0 || strcmp(ref->local_name, "svg") == 0) {
            double uw = sulfur_svg_attr_has(node, "width")
                            ? sulfur_svg_attr_length(node, "width", dpi, style.font_size, vw, vw)
                            : sulfur_svg_attr_length(ref, "width", dpi, style.font_size, vw, vw);
            double uh = sulfur_svg_attr_has(node, "height")
                            ? sulfur_svg_attr_length(node, "height", dpi, style.font_size, vh, vh)
                            : sulfur_svg_attr_length(ref, "height", dpi, style.font_size, vh, vh);
            child_vw = uw;
            child_vh = uh;
            sulfur_svg_rect vb;
            if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(ref, "viewBox"), &vb)) {
                sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                    sulfur_svg_node_attribute(ref, "preserveAspectRatio"));
                use_m = sulfur_mat3d_multiply(
                    use_m, sulfur_svg_viewbox_transform(
                               (sulfur_svg_rect){0.0, 0.0, uw, uh}, vb, asp));
                child_vw = vb.width;
                child_vh = vb.height;
            }
            for (const sulfur_svg_node *ch = ref->children; ch != NULL; ch = ch->next) {
                sulfur_svg_rect cb = {0};
                bool ch_has = false;
                st = svg_eval_bounds(svg, ch, &style, node, use_m,
                                     child_vw, child_vh, include_stroke, false,
                                     guard, &cb, &ch_has);
                if (st != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                if (ch_has) {
                    svg_union_rect(bounds_out, has_bounds_out, cb);
                }
            }
        } else {
            st = svg_eval_bounds(svg, ref, &style, node, use_m,
                                 child_vw, child_vh, include_stroke, true,
                                 guard, bounds_out, has_bounds_out);
        }
        svg_ref_leave(guard);
        sulfur_svg_style_free(&style);
        return st;
    }

    if (strcmp(tag, "svg") == 0 || strcmp(tag, "g") == 0 ||
        strcmp(tag, "a") == 0 || strcmp(tag, "symbol") == 0 ||
        strcmp(tag, "clipPath") == 0 || strcmp(tag, "mask") == 0) {
        double sub_vw = vw;
        double sub_vh = vh;
        if (strcmp(tag, "svg") == 0 && node->parent != NULL) {
            double sx = sulfur_svg_attr_length(node, "x", dpi, style.font_size, vw, 0.0);
            double sy = sulfur_svg_attr_length(node, "y", dpi, style.font_size, vh, 0.0);
            double sw = sulfur_svg_attr_length(node, "width", dpi, style.font_size, vw, vw);
            double sh = sulfur_svg_attr_length(node, "height", dpi, style.font_size, vh, vh);
            if (sw <= 0.0 || sh <= 0.0) {
                sulfur_svg_style_free(&style);
                return SULFUR_STATUS_SUCCESS;
            }
            sulfur_svg_rect vb;
            if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(node, "viewBox"), &vb)) {
                sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                    sulfur_svg_node_attribute(node, "preserveAspectRatio"));
                m = sulfur_mat3d_multiply(
                    m, sulfur_svg_viewbox_transform(
                           (sulfur_svg_rect){sx, sy, sw, sh}, vb, asp));
                sub_vw = vb.width;
                sub_vh = vb.height;
            } else {
                m = sulfur_mat3d_multiply(m, sulfur_transform_2d_translation_f64(sx, sy));
                sub_vw = sw;
                sub_vh = sh;
            }
        }
        for (const sulfur_svg_node *ch = node->children; ch != NULL; ch = ch->next) {
            sulfur_svg_rect cb = {0};
            bool ch_has = false;
            st = svg_eval_bounds(svg, ch, &style, NULL, m, sub_vw, sub_vh,
                                 include_stroke, false, guard, &cb, &ch_has);
            if (st != SULFUR_STATUS_SUCCESS) {
                sulfur_svg_style_free(&style);
                return st;
            }
            if (ch_has) {
                svg_union_rect(bounds_out, has_bounds_out, cb);
            }
        }
        sulfur_svg_style_free(&style);
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_svg_path path = {0};
    bool drawable = false;
    st = sulfur_svg_build_shape_path(svg, node, style.font_size, vw, vh, &path, &drawable);
    if (st != SULFUR_STATUS_SUCCESS || !drawable) {
        sulfur_svg_path_free(&path);
        sulfur_svg_style_free(&style);
        return st;
    }

    double diag = sulfur_svg_viewport_diag(vw, vh);
    double sw = sulfur_svg_resolve_length(style.stroke_width, dpi, style.font_size, diag);
    bool has_stroke = include_stroke && style.stroke.kind != SULFUR_SVG_PAINT_NONE && sw > 0.0;

    if (has_stroke) {
        sulfur_contour_f64 *flat = NULL;
        size_t flat_n = 0U;
        sulfur_mat3d expand_m = style.non_scaling_stroke ? m : sulfur_mat3d_identity();
        st = sulfur_svg_path_flatten(&path, m, 0.25, &flat, &flat_n);
        if (st == SULFUR_STATUS_SUCCESS && flat_n > 0U) {
            if (style.non_scaling_stroke) {
                for (size_t c = 0U; c < flat_n; ++c) {
                    for (size_t p = 0U; p < flat[c].count; ++p) {
                        flat[c].points[p] = sulfur_transform_2d_point_f64(expand_m, flat[c].points[p]);
                    }
                }
            }
            double *dashes = NULL;
            if (style.dash_count > 0U) {
                dashes = malloc(style.dash_count * sizeof(*dashes));
                if (dashes == NULL) {
                    st = SULFUR_STATUS_ALLOCATION_FAILED;
                } else {
                    for (size_t d = 0U; d < style.dash_count; ++d) {
                        dashes[d] = sulfur_svg_resolve_length(
                            style.dash_array[d], dpi, style.font_size, diag);
                    }
                }
            }
            double dash_off = sulfur_svg_resolve_length(
                style.dash_offset, dpi, style.font_size, diag);
            sulfur_contour_f64 *stroked = NULL;
            size_t stroked_n = 0U;
            if (st == SULFUR_STATUS_SUCCESS) {
                sulfur_stroke_style_f64 sdesc = {
                    .width = sw,
                    .miter_limit = style.stroke_miterlimit,
                    .cap = style.stroke_linecap,
                    .join = style.stroke_linejoin,
                    .dash_array = dashes,
                    .dash_count = style.dash_count,
                    .dash_offset = dash_off,
                    .tolerance = 0.25,
                };
                st = sulfur_stroke_expand_contours_f64(
                    flat, flat_n, &sdesc, &stroked, &stroked_n, 262144U);
            }
            free(dashes);
            if (st == SULFUR_STATUS_SUCCESS) {
                bool has_s = false;
                double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
                for (size_t c = 0U; c < stroked_n; ++c) {
                    for (size_t p = 0U; p < stroked[c].count; ++p) {
                        sulfur_vec2d pt = style.non_scaling_stroke
                                              ? stroked[c].points[p]
                                              : sulfur_transform_2d_point_f64(m, stroked[c].points[p]);
                        svg_accum_point(pt.x, pt.y, &has_s, &x0, &y0, &x1, &y1);
                    }
                }
                if (has_s) {
                    svg_union_rect(bounds_out, has_bounds_out,
                                   (sulfur_svg_rect){x0, y0, x1 - x0, y1 - y0});
                }
            }
            sulfur_contours_free_f64(stroked, stroked_n);
        }
        sulfur_contours_free_f64(flat, flat_n);
    }

    sulfur_svg_rect fill_b = {0};
    if (st == SULFUR_STATUS_SUCCESS && sulfur_svg_path_bounds(&path, m, &fill_b)) {
        svg_union_rect(bounds_out, has_bounds_out, fill_b);
    }

    sulfur_svg_path_free(&path);
    sulfur_svg_style_free(&style);
    return st;
}

sulfur_status sulfur_svg_subtree_local_bbox(
    const sulfur_svg *svg, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *inherited_style,
    double vw, double vh,
    sulfur_svg_rect *bbox_out, bool *has_bbox_out)
{
    if (svg == NULL || node == NULL || bbox_out == NULL || has_bbox_out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    svg_ref_guard guard = {0};
    if (strcmp(node->local_name, "g") == 0 || strcmp(node->local_name, "svg") == 0 ||
        strcmp(node->local_name, "a") == 0) {
        *has_bbox_out = false;
        sulfur_svg_computed_style gstyle = {0};
        sulfur_status st = sulfur_svg_resolve_node_style(
            svg, node, inherited_style, NULL, &gstyle);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        for (const sulfur_svg_node *ch = node->children; ch != NULL; ch = ch->next) {
            sulfur_svg_rect cb = {0};
            bool ch_has = false;
            st = svg_eval_bounds(svg, ch, &gstyle, NULL, sulfur_mat3d_identity(),
                                 vw, vh, false, false, &guard, &cb, &ch_has);
            if (st != SULFUR_STATUS_SUCCESS) {
                sulfur_svg_style_free(&gstyle);
                return st;
            }
            if (ch_has) {
                svg_union_rect(bbox_out, has_bbox_out, cb);
            }
        }
        sulfur_svg_style_free(&gstyle);
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_svg_path path = {0};
    bool drawable = false;
    double fs = inherited_style != NULL ? inherited_style->font_size : 16.0;
    sulfur_status st = sulfur_svg_build_shape_path(svg, node, fs, vw, vh, &path, &drawable);
    if (st == SULFUR_STATUS_SUCCESS && drawable) {
        *has_bbox_out = sulfur_svg_path_bounds(&path, sulfur_mat3d_identity(), bbox_out);
        sulfur_svg_path_free(&path);
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_svg_path_free(&path);
    return svg_eval_bounds(svg, node, inherited_style, NULL,
                           sulfur_mat3d_identity(), vw, vh, false, true,
                           &guard, bbox_out, has_bbox_out);
}

static void svg_root_viewport(const sulfur_svg *svg, double req_w, double req_h,
                              sulfur_mat3d *root_ctm, double *vw_out, double *vh_out)
{
    double vw = svg->info.has_viewbox
                    ? svg->info.viewbox.width
                    : (svg->info.has_intrinsic_pixels ? svg->info.intrinsic_pixel_width : req_w);
    double vh = svg->info.has_viewbox
                    ? svg->info.viewbox.height
                    : (svg->info.has_intrinsic_pixels ? svg->info.intrinsic_pixel_height : req_h);
    if (svg->info.has_viewbox) {
        sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
            sulfur_svg_node_attribute(svg->document, "preserveAspectRatio"));
        *root_ctm = sulfur_svg_viewbox_transform(
            (sulfur_svg_rect){0.0, 0.0, req_w, req_h}, svg->info.viewbox, asp);
    } else {
        *root_ctm = sulfur_mat3d_identity();
    }
    *vw_out = vw;
    *vh_out = vh;
}

static sulfur_status svg_accumulate_ancestors(
    const sulfur_svg *svg, const sulfur_svg_node *target,
    double req_w, double req_h,
    sulfur_mat3d *ctm_out, double *vw_out, double *vh_out)
{
    const sulfur_svg_node *chain[256];
    size_t n = 0U;
    for (const sulfur_svg_node *p = target->parent; p != NULL; p = p->parent) {
        if (n >= 256U) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        chain[n++] = p;
    }
    sulfur_mat3d ctm = sulfur_mat3d_identity();
    double vw = req_w;
    double vh = req_h;
    svg_root_viewport(svg, req_w, req_h, &ctm, &vw, &vh);
    for (size_t i = n; i-- > 0U;) {
        const sulfur_svg_node *anc = chain[i];
        sulfur_svg_computed_style st_anc = {0};
        sulfur_status st = sulfur_svg_resolve_node_style(svg, anc, NULL, NULL, &st_anc);
        if (st != SULFUR_STATUS_SUCCESS) {
            return st;
        }
        sulfur_mat3d loc = sulfur_mat3d_identity();
        st = sulfur_svg_node_local_transform(anc, &st_anc, &loc);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&st_anc);
            return st;
        }
        ctm = sulfur_mat3d_multiply(ctm, loc);
        if (anc->parent != NULL && strcmp(anc->local_name, "svg") == 0) {
            double dpi = svg->config.dpi;
            double sx = sulfur_svg_attr_length(anc, "x", dpi, st_anc.font_size, vw, 0.0);
            double sy = sulfur_svg_attr_length(anc, "y", dpi, st_anc.font_size, vh, 0.0);
            double sw = sulfur_svg_attr_length(anc, "width", dpi, st_anc.font_size, vw, vw);
            double sh = sulfur_svg_attr_length(anc, "height", dpi, st_anc.font_size, vh, vh);
            sulfur_svg_rect vb;
            if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(anc, "viewBox"), &vb)) {
                sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                    sulfur_svg_node_attribute(anc, "preserveAspectRatio"));
                ctm = sulfur_mat3d_multiply(
                    ctm, sulfur_svg_viewbox_transform(
                             (sulfur_svg_rect){sx, sy, sw, sh}, vb, asp));
                vw = vb.width;
                vh = vb.height;
            } else {
                ctm = sulfur_mat3d_multiply(ctm, sulfur_transform_2d_translation_f64(sx, sy));
                vw = sw;
                vh = sh;
            }
        }
        sulfur_svg_style_free(&st_anc);
    }
    *ctm_out = ctm;
    *vw_out = vw;
    *vh_out = vh;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_get_bounds(const sulfur_svg *svg, const char *id,
    sulfur_svg_element_mode mode, uint32_t viewport_width,
    uint32_t viewport_height, sulfur_svg_rect *bounds)
{
    if (svg == NULL || bounds == NULL ||
        (mode != SULFUR_SVG_ELEMENT_ISOLATED && mode != SULFUR_SVG_ELEMENT_LAYER) ||
        (id != NULL && (id[0] == '\0' || svg_xml_find_id(svg, id) == NULL)) ||
        (mode == SULFUR_SVG_ELEMENT_LAYER &&
         (viewport_width == 0U || viewport_height == 0U))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_svg_node *node =
        id == NULL ? svg->document : svg_xml_find_id(svg, id);

    double req_w = viewport_width > 0U
                       ? (double)viewport_width
                       : (svg->info.has_viewbox
                              ? svg->info.viewbox.width
                              : (svg->info.has_intrinsic_pixels ? svg->info.intrinsic_pixel_width : 100.0));
    double req_h = viewport_height > 0U
                       ? (double)viewport_height
                       : (svg->info.has_viewbox
                              ? svg->info.viewbox.height
                              : (svg->info.has_intrinsic_pixels ? svg->info.intrinsic_pixel_height : 100.0));

    sulfur_mat3d ctm = sulfur_mat3d_identity();
    double vw = req_w;
    double vh = req_h;
    if (mode == SULFUR_SVG_ELEMENT_LAYER) {
        if (node == svg->document) {
            svg_root_viewport(svg, req_w, req_h, &ctm, &vw, &vh);
        } else {
            sulfur_status ast = svg_accumulate_ancestors(svg, node, req_w, req_h, &ctm, &vw, &vh);
            if (ast != SULFUR_STATUS_SUCCESS) {
                return ast;
            }
        }
    } else if (svg->info.has_viewbox) {
        vw = svg->info.viewbox.width;
        vh = svg->info.viewbox.height;
    }

    svg_ref_guard guard = {0};
    bool has_bounds = false;
    sulfur_svg_rect result = {0};
    sulfur_status status = svg_eval_bounds(
        svg, node, NULL, NULL, ctm, vw, vh, true, true,
        &guard, &result, &has_bounds);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!has_bounds) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *bounds = result;
    return SULFUR_STATUS_SUCCESS;
}

const char *svg_grad_attr(const sulfur_svg_node *const *chain,
                                 size_t chain_len, const char *name)
{
    for (size_t i = 0U; i < chain_len; ++i) {
        const char *v = sulfur_svg_node_attribute(chain[i], name);
        if (v != NULL) {
            return v;
        }
    }
    return NULL;
}

double svg_grad_coord(const sulfur_svg_node *const *chain, size_t chain_len,
                             const char *name, bool obj_bbox, double dpi,
                             double font_size, double ref_ext, double fallback)
{
    const char *v = svg_grad_attr(chain, chain_len, name);
    if (v == NULL) {
        return fallback;
    }
    sulfur_svg_length len;
    if (!sulfur_svg_parse_length(v, true, &len)) {
        return fallback;
    }
    if (obj_bbox) {
        return len.unit == SULFUR_SVG_UNIT_PERCENT ? len.value * 0.01 : len.value;
    }
    return sulfur_svg_resolve_length(len, dpi, font_size, ref_ext);
}

sulfur_status svg_build_gradient_desc(
    const sulfur_svg *svg, const sulfur_svg_node *grad_node,
    const sulfur_svg_node *painted_node, const sulfur_svg_computed_style *painted_style,
    double vw, double vh, sulfur_svg_gradient *gradient)
{
    *gradient = (sulfur_svg_gradient){0};

    const sulfur_svg_node *chain[16];
    size_t chain_len = 0U;
    const sulfur_svg_node *cur = grad_node;
    while (cur != NULL && chain_len < 16U) {
        for (size_t i = 0U; i < chain_len; ++i) {
            if (chain[i] == cur) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        chain[chain_len++] = cur;
        const char *href = sulfur_svg_node_href(cur);
        cur = (href != NULL && href[0] == '#')
                  ? sulfur_svg_find_element(svg, href + 1)
                  : NULL;
    }

    if (cur != NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    bool is_radial = strcmp(sulfur_svg_node_name(grad_node), "radialGradient") == 0;
    const char *units_s = svg_grad_attr(chain, chain_len, "gradientUnits");
    bool obj_bbox = (units_s == NULL || strcmp(units_s, "userSpaceOnUse") != 0);

    sulfur_svg_rect bbox = {0.0, 0.0, vw, vh};
    if (obj_bbox) {
        bool has_bbox = false;
        sulfur_status bst = sulfur_svg_subtree_local_bbox(
            svg, painted_node, painted_style, vw, vh, &bbox, &has_bbox);
        if (bst != SULFUR_STATUS_SUCCESS) {
            return bst;
        }
        if (!has_bbox) {
            return SULFUR_STATUS_SUCCESS;
        }
    }

    const sulfur_svg_node *stops_parent = NULL;
    for (size_t i = 0U; i < chain_len; ++i) {
        for (const sulfur_svg_node *ch = sulfur_svg_node_children(chain[i]);
             ch != NULL; ch = sulfur_svg_node_next(ch)) {
            if (sulfur_svg_node_is_svg_ns(ch) &&
                strcmp(sulfur_svg_node_name(ch), "stop") == 0) {
                stops_parent = chain[i];
                break;
            }
        }
        if (stops_parent != NULL) {
            break;
        }
    }
    if (stops_parent == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_svg_computed_style grad_style = {0};
    sulfur_status gst = sulfur_svg_resolve_node_style(
        svg, grad_node, NULL, NULL, &grad_style);
    if (gst != SULFUR_STATUS_SUCCESS) {
        return gst;
    }

    size_t stop_count = 0U;
    float prev_off = 0.0f;

    for (const sulfur_svg_node *ch = sulfur_svg_node_children(stops_parent);
         ch != NULL; ch = sulfur_svg_node_next(ch)) {
        if (!sulfur_svg_node_is_svg_ns(ch) ||
            strcmp(sulfur_svg_node_name(ch), "stop") != 0) {
            continue;
        }
        sulfur_svg_computed_style st_stop = {0};
        sulfur_status sst = sulfur_svg_resolve_node_style(
            svg, ch, stops_parent == grad_node ? &grad_style : NULL, NULL, &st_stop);
        if (sst != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&grad_style);
            return sst;
        }
        float off = 0.0f;
        const char *off_s = sulfur_svg_node_attribute(ch, "offset");
        if (off_s != NULL) {
            sulfur_svg_length ol;
            if (sulfur_svg_parse_length(off_s, true, &ol)) {
                double ov = ol.unit == SULFUR_SVG_UNIT_PERCENT
                                ? ol.value * 0.01
                                : ol.value;
                off = (float)sulfur_math_clamp_f64(ov, 0.0, 1.0);
            }
        }
        if (stop_count > 0U && off < prev_off) {
            off = prev_off;
        }
        prev_off = off;
        if (stop_count == 256U) {
            sulfur_svg_style_free(&st_stop);
            sulfur_svg_style_free(&grad_style);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        gradient->stops[stop_count++] = (sulfur_svg_gradient_stop){
            .offset = off,
            .rgba = {
                st_stop.stop_color_rgba[0],
                st_stop.stop_color_rgba[1],
                st_stop.stop_color_rgba[2],
                st_stop.stop_color_rgba[3] * st_stop.stop_opacity,
            },
        };
        sulfur_svg_style_free(&st_stop);
    }

    if (stop_count == 0U) {
        sulfur_svg_style_free(&grad_style);
        return SULFUR_STATUS_SUCCESS;
    }
    if (stop_count == 1U || (obj_bbox && (bbox.width <= 0.0 || bbox.height <= 0.0))) {
        gradient->stops[0] = gradient->stops[stop_count - 1U];
        gradient->stop_count = 1U;
        sulfur_svg_style_free(&grad_style);
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_mat3d gtrans = sulfur_mat3d_identity();
    const char *gt_s = svg_grad_attr(chain, chain_len, "gradientTransform");
    if (gt_s != NULL) {
        sulfur_status tst = sulfur_svg_parse_transform(gt_s, &gtrans);
        if (tst != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&grad_style);
            return tst;
        }
    }
    sulfur_mat3d grad_to_geom = gtrans;
    if (obj_bbox) {
        sulfur_mat3d bbox_m = sulfur_transform_2d_matrix_f64(
            bbox.width, 0.0, 0.0, bbox.height, bbox.x, bbox.y);
        grad_to_geom = sulfur_mat3d_multiply(bbox_m, gtrans);
    }

    sulfur_svg_gradient_spread spread = SULFUR_SVG_SPREAD_PAD;
    const char *sp_s = svg_grad_attr(chain, chain_len, "spreadMethod");
    if (sp_s != NULL) {
        if (strcmp(sp_s, "repeat") == 0) {
            spread = SULFUR_SVG_SPREAD_REPEAT;
        } else if (strcmp(sp_s, "reflect") == 0) {
            spread = SULFUR_SVG_SPREAD_REFLECT;
        }
    }

    double dpi = sulfur_svg_get_config(svg)->dpi;
    double fs = grad_style.font_size;
    double diag = sulfur_svg_viewport_diag(vw, vh);

    gradient->radial = is_radial;
    gradient->spread = spread;
    gradient->linear_interpolation = grad_style.color_interpolation == 1;
    gradient->gradient_to_geometry = grad_to_geom;
    gradient->stop_count = stop_count;

    if (!is_radial) {
        double x1 = svg_grad_coord(chain, chain_len, "x1", obj_bbox, dpi, fs, vw, 0.0);
        double y1 = svg_grad_coord(chain, chain_len, "y1", obj_bbox, dpi, fs, vh, 0.0);
        double x2 = svg_grad_coord(chain, chain_len, "x2", obj_bbox, dpi, fs, vw,
                                   obj_bbox ? 1.0 : vw);
        double y2 = svg_grad_coord(chain, chain_len, "y2", obj_bbox, dpi, fs, vh, 0.0);
        gradient->p0[0] = (float)x1;
        gradient->p0[1] = (float)y1;
        gradient->p1[0] = (float)x2;
        gradient->p1[1] = (float)y2;
        if (x1 == x2 && y1 == y2) {
            gradient->stops[0] = gradient->stops[stop_count - 1U];
            gradient->stop_count = 1U;
        }
    } else {
        double cx = svg_grad_coord(chain, chain_len, "cx", obj_bbox, dpi, fs, vw,
                                   obj_bbox ? 0.5 : 0.5 * vw);
        double cy = svg_grad_coord(chain, chain_len, "cy", obj_bbox, dpi, fs, vh,
                                   obj_bbox ? 0.5 : 0.5 * vh);
        double r = svg_grad_coord(chain, chain_len, "r", obj_bbox, dpi, fs, diag,
                                  obj_bbox ? 0.5 : 0.5 * diag);
        double fx = svg_grad_coord(chain, chain_len, "fx", obj_bbox, dpi, fs, vw, cx);
        double fy = svg_grad_coord(chain, chain_len, "fy", obj_bbox, dpi, fs, vh, cy);
        double fr = svg_grad_coord(chain, chain_len, "fr", obj_bbox, dpi, fs, diag, 0.0);
        if (r < 0.0 || fr < 0.0) {
            sulfur_svg_style_free(&grad_style);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        gradient->p0[0] = (float)fx;
        gradient->p0[1] = (float)fy;
        gradient->p1[0] = (float)cx;
        gradient->p1[1] = (float)cy;
        gradient->r0 = (float)fr;
        gradient->r1 = (float)r;
        if (r == 0.0) {
            gradient->stops[0] = gradient->stops[stop_count - 1U];
            gradient->stop_count = 1U;
        }
    }

    sulfur_svg_style_free(&grad_style);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_resolve_paint_alpha(
    const sulfur_svg *svg, const sulfur_svg_node *node, const sulfur_svg_computed_style *style,
    sulfur_svg_paint paint, sulfur_mat3d transform, double vw, double vh,
    sulfur_vec2d point, float *alpha)
{
    *alpha = 0.0f;
    if (paint.kind == SULFUR_SVG_PAINT_NONE) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (paint.kind == SULFUR_SVG_PAINT_COLOR) {
        *alpha = paint.rgba[3];
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_svg_node *server = svg_xml_find_id(svg, paint.ref_id);
    if (server == NULL) {
        if (paint.has_fallback) {
            *alpha = paint.fallback_kind == SULFUR_SVG_PAINT_COLOR ? paint.rgba[3] : 0.0f;
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strcmp(server->local_name, "linearGradient") != 0 &&
        strcmp(server->local_name, "radialGradient") != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_svg_gradient gradient;
    sulfur_status st = svg_build_gradient_desc(svg, server, node, style, vw, vh, &gradient);
    if (st != SULFUR_STATUS_SUCCESS || gradient.stop_count == 0U) {
        return st;
    }
    *alpha = gradient.stops[0].rgba[3];
    if (gradient.stop_count == 1U) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mat3d inverse;
    st = sulfur_mat3d_inverse(sulfur_mat3d_multiply(transform, gradient.gradient_to_geometry), &inverse);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    sulfur_vec2d p = sulfur_transform_2d_point_f64(inverse, point);
    sulfur_vec2d offset = {p.x - gradient.p0[0], p.y - gradient.p0[1]};
    sulfur_vec2d direction = {gradient.p1[0] - gradient.p0[0],
                              gradient.p1[1] - gradient.p0[1]};
    double length_squared = sulfur_vec2d_dot(direction, direction);
    double t;
    if (!gradient.radial) {
        t = length_squared > 1e-12 ? sulfur_vec2d_dot(offset, direction) / length_squared : 1.0;
    } else {
        double radius0 = gradient.r0;
        double delta = (double)gradient.r1 - radius0;
        double a = length_squared - delta * delta;
        double b = sulfur_vec2d_dot(offset, direction) + radius0 * delta;
        double c = sulfur_vec2d_dot(offset, offset) - radius0 * radius0;
        *alpha = 0.0f;
        if (fabs(a) < 1e-7) {
            if (fabs(b) < 1e-7) {
                return SULFUR_STATUS_SUCCESS;
            }
            t = c / (2.0 * b);
        } else {
            double discriminant = b * b - a * c;
            if (discriminant < 0.0) {
                return SULFUR_STATUS_SUCCESS;
            }
            double root = sqrt(discriminant);
            double first = (b + root) / a;
            double second = (b - root) / a;
            t = fmax(first, second);
            if (radius0 + t * delta < 0.0) {
                t = fmin(first, second);
            }
        }
        if (radius0 + t * delta < 0.0) {
            return SULFUR_STATUS_SUCCESS;
        }
        *alpha = gradient.stops[0].rgba[3];
    }
    if (gradient.spread == SULFUR_SVG_SPREAD_REPEAT) {
        t -= floor(t);
    } else if (gradient.spread == SULFUR_SVG_SPREAD_REFLECT) {
        t -= 2.0 * floor(t * 0.5);
        t = t > 1.0 ? 2.0 - t : t;
    } else {
        t = sulfur_math_clamp_f64(t, 0.0, 1.0);
    }

    double previous_offset = gradient.stops[0].offset;
    for (size_t i = 1U; t >= previous_offset && i < gradient.stop_count; ++i) {
        const sulfur_svg_gradient_stop *stop = &gradient.stops[i];
        if (t < stop->offset) {
            double span = stop->offset - previous_offset;
            double fraction = span > 1e-7 ? (t - previous_offset) / span : 1.0;
            *alpha = (float)(*alpha + (stop->rgba[3] - *alpha) * fraction);
            break;
        }
        previous_offset = stop->offset;
        *alpha = stop->rgba[3];
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_point_in_clip_path(
    const sulfur_svg *svg, const char *clip_id,
    const sulfur_svg_node *clipped_node,
    const sulfur_svg_computed_style *clipped_style,
    sulfur_mat3d clipped_ctm, double vw, double vh,
    sulfur_vec2d screen_pt, svg_ref_guard *guard, bool *inside_out)
{
    *inside_out = false;
    const sulfur_svg_node *cp = svg_xml_find_id(svg, clip_id);
    if (cp == NULL || !cp->is_svg_ns || strcmp(cp->local_name, "clipPath") != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status st = svg_ref_enter(guard, cp);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    sulfur_svg_computed_style cp_style = {0};
    st = sulfur_svg_resolve_node_style(svg, cp, NULL, NULL, &cp_style);
    if (st != SULFUR_STATUS_SUCCESS) {
        svg_ref_leave(guard);
        return st;
    }

    sulfur_mat3d cp_m = clipped_ctm;
    const char *units = sulfur_svg_node_attribute(cp, "clipPathUnits");
    if (units != NULL && strcmp(units, "objectBoundingBox") == 0) {
        sulfur_svg_rect bbox = {0};
        bool has_bbox = false;
        st = sulfur_svg_subtree_local_bbox(
            svg, clipped_node, clipped_style, vw, vh, &bbox, &has_bbox);
        if (st != SULFUR_STATUS_SUCCESS || !has_bbox ||
            bbox.width <= 0.0 || bbox.height <= 0.0) {
            sulfur_svg_style_free(&cp_style);
            svg_ref_leave(guard);
            return st;
        }
        cp_m = sulfur_mat3d_multiply(
            cp_m, sulfur_transform_2d_matrix_f64(
                      bbox.width, 0.0, 0.0, bbox.height, bbox.x, bbox.y));
    }
    sulfur_mat3d cp_local = sulfur_mat3d_identity();
    st = sulfur_svg_node_local_transform(cp, &cp_style, &cp_local);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&cp_style);
        svg_ref_leave(guard);
        return st;
    }
    cp_m = sulfur_mat3d_multiply(cp_m, cp_local);

    if (cp_style.clip_path_id[0] != '\0') {
        bool outer_ok = false;
        st = svg_point_in_clip_path(svg, cp_style.clip_path_id, clipped_node,
                                    clipped_style, clipped_ctm, vw, vh,
                                    screen_pt, guard, &outer_ok);
        if (st != SULFUR_STATUS_SUCCESS || !outer_ok) {
            sulfur_svg_style_free(&cp_style);
            svg_ref_leave(guard);
            return st;
        }
    }

    bool any_hit = false;
    for (const sulfur_svg_node *ch = cp->children;
         ch != NULL && !any_hit && st == SULFUR_STATUS_SUCCESS; ch = ch->next) {
        if (!ch->is_svg_ns) {
            continue;
        }
        const sulfur_svg_node *geom_node = ch;
        sulfur_mat3d ch_base = cp_m;
        if (strcmp(ch->local_name, "use") == 0) {
            const char *href = sulfur_svg_node_href(ch);
            if (href != NULL && href[0] == '#') {
                geom_node = svg_xml_find_id(svg, href + 1);
                double ux = sulfur_svg_attr_length(ch, "x", svg->config.dpi, cp_style.font_size, vw, 0.0);
                double uy = sulfur_svg_attr_length(ch, "y", svg->config.dpi, cp_style.font_size, vh, 0.0);
                ch_base = sulfur_mat3d_multiply(ch_base, sulfur_transform_2d_translation_f64(ux, uy));
            }
        }
        if (geom_node == NULL) {
            continue;
        }
        sulfur_svg_computed_style ch_st = {0};
        st = sulfur_svg_resolve_node_style(svg, geom_node, &cp_style, NULL, &ch_st);
        if (st != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (!ch_st.display_none && !ch_st.visibility_hidden) {
            sulfur_mat3d ch_loc = sulfur_mat3d_identity();
            st = sulfur_svg_node_local_transform(geom_node, &ch_st, &ch_loc);
            sulfur_mat3d full_m = sulfur_mat3d_multiply(ch_base, ch_loc);
            sulfur_svg_path path = {0};
            bool drawable = false;
            if (st == SULFUR_STATUS_SUCCESS) {
                st = sulfur_svg_build_shape_path(
                    svg, geom_node, ch_st.font_size, vw, vh, &path, &drawable);
            }
            if (st == SULFUR_STATUS_SUCCESS && drawable) {
                sulfur_contour_f64 *flat = NULL;
                size_t flat_n = 0U;
                st = sulfur_svg_path_flatten(&path, full_m, 0.25, &flat, &flat_n);
                if (st == SULFUR_STATUS_SUCCESS && flat_n > 0U) {
                    for (size_t c = 0U; c < flat_n; ++c) {
                        for (size_t p = 0U; p < flat[c].count; ++p) {
                            flat[c].points[p] = sulfur_transform_2d_point_f64(full_m, flat[c].points[p]);
                        }
                    }
                    bool in_child = sulfur_point_in_contours_f64(
                        screen_pt, flat, flat_n, ch_st.clip_rule != 0);
                    if (in_child && ch_st.clip_path_id[0] != '\0') {
                        st = svg_point_in_clip_path(
                            svg, ch_st.clip_path_id, geom_node, &ch_st,
                            full_m, vw, vh, screen_pt, guard, &in_child);
                    }
                    if (in_child) {
                        any_hit = true;
                    }
                }
                sulfur_contours_free_f64(flat, flat_n);
            }
            sulfur_svg_path_free(&path);
        }
        sulfur_svg_style_free(&ch_st);
    }

    sulfur_svg_style_free(&cp_style);
    svg_ref_leave(guard);
    *inside_out = any_hit;
    return st;
}

static sulfur_status svg_hit_eval(
    const sulfur_svg *svg, const sulfur_svg_node *node,
    const sulfur_svg_computed_style *parent_style,
    const sulfur_svg_node *selector_parent_override,
    sulfur_mat3d ctm, double vw, double vh,
    sulfur_vec2d screen_pt, bool is_direct_target,
    svg_ref_guard *guard, double *alpha_accum)
{
    if (node == NULL || !node->is_svg_ns) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *tag = node->local_name;
    if (!is_direct_target && svg_is_non_rendering_container(tag)) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_svg_computed_style style = {0};
    sulfur_status st = sulfur_svg_resolve_node_style(
        svg, node, parent_style, selector_parent_override, &style);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    if (style.display_none || style.opacity <= 0.0f) {
        sulfur_svg_style_free(&style);
        return SULFUR_STATUS_SUCCESS;
    }
    if (style.filter_id[0] != '\0' || style.mask_id[0] != '\0' ||
        strcmp(tag, "image") == 0 || strcmp(tag, "text") == 0 ||
        strcmp(tag, "tspan") == 0) {
        sulfur_svg_style_free(&style);
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_mat3d loc = sulfur_mat3d_identity();
    st = sulfur_svg_node_local_transform(node, &style, &loc);
    if (st != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_style_free(&style);
        return st;
    }
    sulfur_mat3d m = sulfur_mat3d_multiply(ctm, loc);

    if (style.clip_path_id[0] != '\0') {
        bool in_clip = false;
        st = svg_point_in_clip_path(svg, style.clip_path_id, node, &style,
                                    m, vw, vh, screen_pt, guard, &in_clip);
        if (st != SULFUR_STATUS_SUCCESS || !in_clip) {
            sulfur_svg_style_free(&style);
            return st;
        }
    }

    double dpi = svg->config.dpi;

    if (strcmp(tag, "use") == 0) {
        const char *href = sulfur_svg_node_href(node);
        if (href == NULL || href[0] != '#') {
            sulfur_svg_style_free(&style);
            return href == NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_svg_node *ref = svg_xml_find_id(svg, href + 1);
        if (ref == NULL) {
            sulfur_svg_style_free(&style);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        st = svg_ref_enter(guard, ref);
        if (st != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_style_free(&style);
            return st;
        }
        double ux = sulfur_svg_attr_length(node, "x", dpi, style.font_size, vw, 0.0);
        double uy = sulfur_svg_attr_length(node, "y", dpi, style.font_size, vh, 0.0);
        sulfur_mat3d use_m = sulfur_mat3d_multiply(m, sulfur_transform_2d_translation_f64(ux, uy));
        double sub_a = 0.0;
        if (strcmp(ref->local_name, "symbol") == 0 || strcmp(ref->local_name, "svg") == 0) {
            double uw = sulfur_svg_attr_has(node, "width")
                            ? sulfur_svg_attr_length(node, "width", dpi, style.font_size, vw, vw)
                            : sulfur_svg_attr_length(ref, "width", dpi, style.font_size, vw, vw);
            double uh = sulfur_svg_attr_has(node, "height")
                            ? sulfur_svg_attr_length(node, "height", dpi, style.font_size, vh, vh)
                            : sulfur_svg_attr_length(ref, "height", dpi, style.font_size, vh, vh);
            sulfur_svg_rect vb;
            double cvw = uw, cvh = uh;
            if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(ref, "viewBox"), &vb)) {
                sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                    sulfur_svg_node_attribute(ref, "preserveAspectRatio"));
                use_m = sulfur_mat3d_multiply(
                    use_m, sulfur_svg_viewbox_transform(
                               (sulfur_svg_rect){0.0, 0.0, uw, uh}, vb, asp));
                cvw = vb.width;
                cvh = vb.height;
            }
            for (const sulfur_svg_node *ch = ref->children;
                 ch != NULL && st == SULFUR_STATUS_SUCCESS; ch = ch->next) {
                st = svg_hit_eval(svg, ch, &style, node, use_m, cvw, cvh,
                                  screen_pt, false, guard, &sub_a);
            }
        } else {
            st = svg_hit_eval(svg, ref, &style, node, use_m, vw, vh,
                              screen_pt, true, guard, &sub_a);
        }
        svg_ref_leave(guard);
        if (st == SULFUR_STATUS_SUCCESS && sub_a > 0.0) {
            double eff = sub_a * (double)style.opacity;
            *alpha_accum = eff + *alpha_accum * (1.0 - eff);
        }
        sulfur_svg_style_free(&style);
        return st;
    }

    if (strcmp(tag, "svg") == 0 || strcmp(tag, "g") == 0 ||
        strcmp(tag, "a") == 0 || strcmp(tag, "symbol") == 0 ||
        strcmp(tag, "clipPath") == 0 || strcmp(tag, "mask") == 0) {
        double sub_vw = vw;
        double sub_vh = vh;
        if (strcmp(tag, "svg") == 0 && node->parent != NULL) {
            double sx = sulfur_svg_attr_length(node, "x", dpi, style.font_size, vw, 0.0);
            double sy = sulfur_svg_attr_length(node, "y", dpi, style.font_size, vh, 0.0);
            double sw = sulfur_svg_attr_length(node, "width", dpi, style.font_size, vw, vw);
            double sh = sulfur_svg_attr_length(node, "height", dpi, style.font_size, vh, vh);
            if (sw <= 0.0 || sh <= 0.0) {
                sulfur_svg_style_free(&style);
                return SULFUR_STATUS_SUCCESS;
            }
            if (style.overflow_hidden) {
                sulfur_mat3d inv;
                if (sulfur_mat3d_inverse(m, &inv) == SULFUR_STATUS_SUCCESS) {
                    sulfur_vec2d lp = sulfur_transform_2d_point_f64(inv, screen_pt);
                    if (lp.x < sx || lp.y < sy || lp.x > sx + sw || lp.y > sy + sh) {
                        sulfur_svg_style_free(&style);
                        return SULFUR_STATUS_SUCCESS;
                    }
                }
            }
            sulfur_svg_rect vb;
            if (sulfur_svg_parse_viewbox(sulfur_svg_node_attribute(node, "viewBox"), &vb)) {
                sulfur_svg_preserve_aspect asp = sulfur_svg_parse_aspect(
                    sulfur_svg_node_attribute(node, "preserveAspectRatio"));
                m = sulfur_mat3d_multiply(
                    m, sulfur_svg_viewbox_transform(
                           (sulfur_svg_rect){sx, sy, sw, sh}, vb, asp));
                sub_vw = vb.width;
                sub_vh = vb.height;
            } else {
                m = sulfur_mat3d_multiply(m, sulfur_transform_2d_translation_f64(sx, sy));
                sub_vw = sw;
                sub_vh = sh;
            }
        }
        double group_a = 0.0;
        for (const sulfur_svg_node *ch = node->children;
             ch != NULL && st == SULFUR_STATUS_SUCCESS; ch = ch->next) {
            st = svg_hit_eval(svg, ch, &style, NULL, m, sub_vw, sub_vh,
                              screen_pt, false, guard, &group_a);
        }
        if (st == SULFUR_STATUS_SUCCESS && group_a > 0.0) {
            double eff = group_a * (double)style.opacity;
            *alpha_accum = eff + *alpha_accum * (1.0 - eff);
        }
        sulfur_svg_style_free(&style);
        return st;
    }

    if (style.visibility_hidden) {
        sulfur_svg_style_free(&style);
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_svg_path path = {0};
    bool drawable = false;
    st = sulfur_svg_build_shape_path(svg, node, style.font_size, vw, vh, &path, &drawable);
    if (st != SULFUR_STATUS_SUCCESS || !drawable) {
        sulfur_svg_path_free(&path);
        sulfur_svg_style_free(&style);
        return st;
    }

    sulfur_contour_f64 *flat = NULL;
    size_t flat_n = 0U;
    st = sulfur_svg_path_flatten(&path, m, 0.25, &flat, &flat_n);
    if (st == SULFUR_STATUS_SUCCESS && flat_n > 0U) {
        double shape_a = 0.0;
        float fill_pa = 0.0f;
        if (style.fill_opacity > 0.0f && strcmp(tag, "line") != 0) {
            st = svg_resolve_paint_alpha(svg, node, &style, style.fill, m, vw, vh,
                                         screen_pt, &fill_pa);
            fill_pa *= style.fill_opacity;
        }
        if (st == SULFUR_STATUS_SUCCESS && fill_pa > 0.0f) {
            sulfur_contour_f64 *screen_c = calloc(flat_n, sizeof(*screen_c));
            if (screen_c == NULL) {
                st = SULFUR_STATUS_ALLOCATION_FAILED;
            } else {
                for (size_t c = 0U; c < flat_n; ++c) {
                    screen_c[c].count = flat[c].count;
                    screen_c[c].closed = flat[c].closed;
                    screen_c[c].points = malloc(flat[c].count * sizeof(sulfur_vec2d));
                    if (screen_c[c].points == NULL) {
                        st = SULFUR_STATUS_ALLOCATION_FAILED;
                        break;
                    }
                    for (size_t p = 0U; p < flat[c].count; ++p) {
                        screen_c[c].points[p] =
                            sulfur_transform_2d_point_f64(m, flat[c].points[p]);
                    }
                }
                if (st == SULFUR_STATUS_SUCCESS &&
                    sulfur_point_in_contours_f64(screen_pt, screen_c, flat_n,
                                                 style.fill_rule != 0)) {
                    shape_a = (double)fill_pa;
                }
                sulfur_contours_free_f64(screen_c, flat_n);
            }
        }

        double diag = sulfur_svg_viewport_diag(vw, vh);
        double sw = sulfur_svg_resolve_length(style.stroke_width, dpi, style.font_size, diag);
        float stroke_pa = 0.0f;
        if (st == SULFUR_STATUS_SUCCESS && style.stroke_opacity > 0.0f && sw > 0.0) {
            st = svg_resolve_paint_alpha(svg, node, &style, style.stroke, m, vw, vh,
                                         screen_pt, &stroke_pa);
            stroke_pa *= style.stroke_opacity;
        }
        if (st == SULFUR_STATUS_SUCCESS && stroke_pa > 0.0f && sw > 0.0) {
            if (style.non_scaling_stroke) {
                for (size_t c = 0U; c < flat_n; ++c) {
                    for (size_t p = 0U; p < flat[c].count; ++p) {
                        flat[c].points[p] =
                            sulfur_transform_2d_point_f64(m, flat[c].points[p]);
                    }
                }
            }
            double *dashes = NULL;
            if (style.dash_count > 0U) {
                dashes = malloc(style.dash_count * sizeof(*dashes));
                if (dashes == NULL) {
                    st = SULFUR_STATUS_ALLOCATION_FAILED;
                } else {
                    for (size_t d = 0U; d < style.dash_count; ++d) {
                        dashes[d] = sulfur_svg_resolve_length(
                            style.dash_array[d], dpi, style.font_size, diag);
                    }
                }
            }
            double dash_off = sulfur_svg_resolve_length(
                style.dash_offset, dpi, style.font_size, diag);
            sulfur_contour_f64 *stroked = NULL;
            size_t stroked_n = 0U;
            if (st == SULFUR_STATUS_SUCCESS) {
                sulfur_stroke_style_f64 sdesc = {
                    .width = sw,
                    .miter_limit = style.stroke_miterlimit,
                    .cap = style.stroke_linecap,
                    .join = style.stroke_linejoin,
                    .dash_array = dashes,
                    .dash_count = style.dash_count,
                    .dash_offset = dash_off,
                    .tolerance = 0.25,
                };
                st = sulfur_stroke_expand_contours_f64(
                    flat, flat_n, &sdesc, &stroked, &stroked_n, 262144U);
            }
            free(dashes);
            if (st == SULFUR_STATUS_SUCCESS && stroked_n > 0U) {
                if (!style.non_scaling_stroke) {
                    for (size_t c = 0U; c < stroked_n; ++c) {
                        for (size_t p = 0U; p < stroked[c].count; ++p) {
                            stroked[c].points[p] =
                                sulfur_transform_2d_point_f64(m, stroked[c].points[p]);
                        }
                    }
                }
                if (sulfur_point_in_contours_f64(screen_pt, stroked, stroked_n, false)) {
                    shape_a = (double)stroke_pa + shape_a * (1.0 - (double)stroke_pa);
                }
            }
            sulfur_contours_free_f64(stroked, stroked_n);
        }

        if (st == SULFUR_STATUS_SUCCESS && shape_a > 0.0) {
            double eff = shape_a * (double)style.opacity;
            *alpha_accum = eff + *alpha_accum * (1.0 - eff);
        }
    }
    sulfur_contours_free_f64(flat, flat_n);
    sulfur_svg_path_free(&path);
    sulfur_svg_style_free(&style);
    return st;
}

sulfur_status sulfur_svg_hit_test(const sulfur_svg *svg,
    const char *element_id, double viewport_width, double viewport_height,
    double x, double y, uint8_t alpha_threshold, bool *inside)
{
    if (svg == NULL || inside == NULL || !isfinite(viewport_width) ||
        !isfinite(viewport_height) || !isfinite(x) || !isfinite(y) ||
        viewport_width <= 0.0 || viewport_height <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *inside = false;
    const sulfur_svg_node *node =
        element_id == NULL ? svg->document : svg_xml_find_id(svg, element_id);
    if (node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (alpha_threshold == 255U || x < 0.0 || y < 0.0 ||
        x >= viewport_width || y >= viewport_height) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_mat3d ctm = sulfur_mat3d_identity();
    double vw = viewport_width;
    double vh = viewport_height;
    if (node == svg->document) {
        svg_root_viewport(svg, viewport_width, viewport_height, &ctm, &vw, &vh);
    } else {
        sulfur_status ast = svg_accumulate_ancestors(
            svg, node, viewport_width, viewport_height, &ctm, &vw, &vh);
        if (ast != SULFUR_STATUS_SUCCESS) {
            return ast;
        }
    }

    svg_ref_guard guard = {0};
    double alpha = 0.0;
    sulfur_status st = svg_hit_eval(
        svg, node, NULL, NULL, ctm, vw, vh, (sulfur_vec2d){x, y},
        true, &guard, &alpha);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    double clamped = sulfur_math_clamp_f64(alpha, 0.0, 1.0);
    uint8_t a8 = (uint8_t)llround(clamped * 255.0);
    *inside = a8 > alpha_threshold;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_set_stylesheet(sulfur_svg *svg, const void *css,
                                         size_t byte_count)
{
    if (svg == NULL || css == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > svg->config.max_source_bytes ||
        byte_count > svg->config.max_retained_bytes - svg->base_retained_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char *copy = malloc(byte_count + 1U);
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (byte_count > 0U) {
        memcpy(copy, css, byte_count);
    }
    copy[byte_count] = '\0';

    svg_css_sheet parsed = {0};
    uint32_t order_counter = 0U;
    sulfur_status st = svg_parse_stylesheet(copy, byte_count, &order_counter, &parsed);
    if (st != SULFUR_STATUS_SUCCESS) {
        free(copy);
        svg_css_sheet_free(&parsed);
        return st;
    }

    free(svg->stylesheet);
    svg->stylesheet = copy;
    svg_css_sheet_free(&svg->ext_sheet);
    svg->ext_sheet = parsed;
    svg->revision++;
    svg_invalidate_node_caches(svg->document);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_validate_output(const sulfur_svg *svg,
                                          uint32_t width, uint32_t height)
{
    if (svg == NULL || width == 0U || height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t pixels = (uint64_t)width * height;
    if (width > svg->config.max_output_dimension ||
        height > svg->config.max_output_dimension ||
        pixels > svg->config.max_output_pixels ||
        pixels > SIZE_MAX / 4U ||
        pixels * 4U > svg->config.max_output_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_svg_node *sulfur_svg_root(const sulfur_svg *svg)
{
    return svg == NULL ? NULL : svg->document;
}

const sulfur_svg_node *sulfur_svg_node_children(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->children;
}

const sulfur_svg_node *sulfur_svg_node_next(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->next;
}

const sulfur_svg_node *sulfur_svg_find_element(const sulfur_svg *svg,
                                               const char *id)
{
    return svg == NULL || id == NULL ? NULL : svg_xml_find_id(svg, id);
}

const char *sulfur_svg_node_name(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->local_name;
}

const char *sulfur_svg_node_attribute(const sulfur_svg_node *node,
                                      const char *name)
{
    if (node == NULL || name == NULL) {
        return NULL;
    }
    for (const svg_xml_attribute *attribute = node->attributes;
         attribute != NULL; attribute = attribute->next) {
        if (strcmp(attribute->name, name) == 0) {
            return attribute->value;
        }
    }
    return NULL;
}

const char *sulfur_svg_node_text(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->text;
}

const char *sulfur_svg_stylesheet(const sulfur_svg *svg)
{
    return svg == NULL ? NULL : svg->stylesheet;
}

uint64_t sulfur_svg_revision(const sulfur_svg *svg)
{
    return svg == NULL ? 0U : svg->revision;
}

const char *sulfur_svg_last_diagnostic(const sulfur_svg *svg)
{
    return svg == NULL ? "" : svg->diagnostic;
}

bool sulfur_svg_node_is_svg_ns(const sulfur_svg_node *node)
{
    return node != NULL && node->is_svg_ns;
}

const sulfur_svg_node *sulfur_svg_node_parent(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->parent;
}

size_t sulfur_svg_node_text_offset_before(const sulfur_svg_node *node)
{
    return node == NULL ? 0U : node->text_offset_before;
}

size_t sulfur_svg_node_text_length(const sulfur_svg_node *node)
{
    return node == NULL ? 0U : node->text_length;
}

const char *sulfur_svg_node_href(const sulfur_svg_node *node)
{
    const char *href = sulfur_svg_node_attribute(node, "href");
    if (href == NULL) {
        href = sulfur_svg_node_attribute(node, "http://www.w3.org/1999/xlink|href");
    }
    if (href == NULL) {
        href = sulfur_svg_node_attribute(node, "xlink:href");
    }
    return href;
}

const sulfur_svg_configuration *sulfur_svg_get_config(const sulfur_svg *svg)
{
    return svg == NULL ? NULL : &svg->config;
}

size_t sulfur_svg_retained_xml_bytes(const sulfur_svg *svg)
{
    return svg->base_retained_bytes;
}
