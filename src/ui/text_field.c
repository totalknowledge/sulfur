#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"
#include "text/font_internal.h"

#include <float.h>
#include <limits.h>
#include <stdio.h>

#include "input/input_codes.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char utf8_mime[] = "text/plain;charset=utf-8";

static const struct grapheme_property {
    uint32_t first, last;
    uint8_t flags;
} grapheme_properties[] = {
    {0x0, 0x9, 3}, {0xa, 0xa, 2}, {0xb, 0xc, 3}, {0xd, 0xd, 1},
    {0xe, 0x1f, 3}, {0x7f, 0x9f, 3}, {0xa9, 0xa9, 16}, {0xad, 0xad, 3},
    {0xae, 0xae, 16}, {0x300, 0x36f, 100}, {0x483, 0x489, 100}, {0x591, 0x5bd, 100},
    {0x5bf, 0x5bf, 100}, {0x5c1, 0x5c2, 100}, {0x5c4, 0x5c5, 100}, {0x5c7, 0x5c7, 100},
    {0x600, 0x605, 7}, {0x610, 0x61a, 100}, {0x61c, 0x61c, 3}, {0x64b, 0x65f, 100},
    {0x670, 0x670, 100}, {0x6d6, 0x6dc, 100}, {0x6dd, 0x6dd, 7}, {0x6df, 0x6e4, 100},
    {0x6e7, 0x6e8, 100}, {0x6ea, 0x6ed, 100}, {0x70f, 0x70f, 7}, {0x711, 0x711, 100},
    {0x730, 0x74a, 100}, {0x7a6, 0x7b0, 100}, {0x7eb, 0x7f3, 100}, {0x7fd, 0x7fd, 100},
    {0x816, 0x819, 100}, {0x81b, 0x823, 100}, {0x825, 0x827, 100}, {0x829, 0x82d, 100},
    {0x859, 0x85b, 100}, {0x890, 0x891, 7}, {0x897, 0x89f, 100}, {0x8ca, 0x8e1, 100},
    {0x8e2, 0x8e2, 7}, {0x8e3, 0x902, 100}, {0x903, 0x903, 8}, {0x915, 0x939, 32},
    {0x93a, 0x93a, 100}, {0x93b, 0x93b, 8}, {0x93c, 0x93c, 100}, {0x93e, 0x940, 8},
    {0x941, 0x948, 100}, {0x949, 0x94c, 8}, {0x94d, 0x94d, 68}, {0x94e, 0x94f, 8},
    {0x951, 0x957, 100}, {0x958, 0x95f, 32}, {0x962, 0x963, 100}, {0x978, 0x97f, 32},
    {0x981, 0x981, 100}, {0x982, 0x983, 8}, {0x995, 0x9a8, 32}, {0x9aa, 0x9b0, 32},
    {0x9b2, 0x9b2, 32}, {0x9b6, 0x9b9, 32}, {0x9bc, 0x9bc, 100}, {0x9be, 0x9be, 100},
    {0x9bf, 0x9c0, 8}, {0x9c1, 0x9c4, 100}, {0x9c7, 0x9c8, 8}, {0x9cb, 0x9cc, 8},
    {0x9cd, 0x9cd, 68}, {0x9d7, 0x9d7, 100}, {0x9dc, 0x9dd, 32}, {0x9df, 0x9df, 32},
    {0x9e2, 0x9e3, 100}, {0x9f0, 0x9f1, 32}, {0x9fe, 0x9fe, 100}, {0xa01, 0xa02, 100},
    {0xa03, 0xa03, 8}, {0xa3c, 0xa3c, 100}, {0xa3e, 0xa40, 8}, {0xa41, 0xa42, 100},
    {0xa47, 0xa48, 100}, {0xa4b, 0xa4d, 100}, {0xa51, 0xa51, 100}, {0xa70, 0xa71, 100},
    {0xa75, 0xa75, 100}, {0xa81, 0xa82, 100}, {0xa83, 0xa83, 8}, {0xa95, 0xaa8, 32},
    {0xaaa, 0xab0, 32}, {0xab2, 0xab3, 32}, {0xab5, 0xab9, 32}, {0xabc, 0xabc, 100},
    {0xabe, 0xac0, 8}, {0xac1, 0xac5, 100}, {0xac7, 0xac8, 100}, {0xac9, 0xac9, 8},
    {0xacb, 0xacc, 8}, {0xacd, 0xacd, 68}, {0xae2, 0xae3, 100}, {0xaf9, 0xaf9, 32},
    {0xafa, 0xaff, 100}, {0xb01, 0xb01, 100}, {0xb02, 0xb03, 8}, {0xb15, 0xb28, 32},
    {0xb2a, 0xb30, 32}, {0xb32, 0xb33, 32}, {0xb35, 0xb39, 32}, {0xb3c, 0xb3c, 100},
    {0xb3e, 0xb3f, 100}, {0xb40, 0xb40, 8}, {0xb41, 0xb44, 100}, {0xb47, 0xb48, 8},
    {0xb4b, 0xb4c, 8}, {0xb4d, 0xb4d, 68}, {0xb55, 0xb57, 100}, {0xb5c, 0xb5d, 32},
    {0xb5f, 0xb5f, 32}, {0xb62, 0xb63, 100}, {0xb71, 0xb71, 32}, {0xb82, 0xb82, 100},
    {0xbbe, 0xbbe, 100}, {0xbbf, 0xbbf, 8}, {0xbc0, 0xbc0, 100}, {0xbc1, 0xbc2, 8},
    {0xbc6, 0xbc8, 8}, {0xbca, 0xbcc, 8}, {0xbcd, 0xbcd, 100}, {0xbd7, 0xbd7, 100},
    {0xc00, 0xc00, 100}, {0xc01, 0xc03, 8}, {0xc04, 0xc04, 100}, {0xc15, 0xc28, 32},
    {0xc2a, 0xc39, 32}, {0xc3c, 0xc3c, 100}, {0xc3e, 0xc40, 100}, {0xc41, 0xc44, 8},
    {0xc46, 0xc48, 100}, {0xc4a, 0xc4c, 100}, {0xc4d, 0xc4d, 68}, {0xc55, 0xc56, 100},
    {0xc58, 0xc5a, 32}, {0xc62, 0xc63, 100}, {0xc81, 0xc81, 100}, {0xc82, 0xc83, 8},
    {0xcbc, 0xcbc, 100}, {0xcbe, 0xcbe, 8}, {0xcbf, 0xcc0, 100}, {0xcc1, 0xcc1, 8},
    {0xcc2, 0xcc2, 100}, {0xcc3, 0xcc4, 8}, {0xcc6, 0xcc8, 100}, {0xcca, 0xccd, 100},
    {0xcd5, 0xcd6, 100}, {0xce2, 0xce3, 100}, {0xcf3, 0xcf3, 8}, {0xd00, 0xd01, 100},
    {0xd02, 0xd03, 8}, {0xd15, 0xd3a, 32}, {0xd3b, 0xd3c, 100}, {0xd3e, 0xd3e, 100},
    {0xd3f, 0xd40, 8}, {0xd41, 0xd44, 100}, {0xd46, 0xd48, 8}, {0xd4a, 0xd4c, 8},
    {0xd4d, 0xd4d, 68}, {0xd4e, 0xd4e, 7}, {0xd57, 0xd57, 100}, {0xd62, 0xd63, 100},
    {0xd81, 0xd81, 100}, {0xd82, 0xd83, 8}, {0xdca, 0xdca, 100}, {0xdcf, 0xdcf, 100},
    {0xdd0, 0xdd1, 8}, {0xdd2, 0xdd4, 100}, {0xdd6, 0xdd6, 100}, {0xdd8, 0xdde, 8},
    {0xddf, 0xddf, 100}, {0xdf2, 0xdf3, 8}, {0xe31, 0xe31, 100}, {0xe33, 0xe33, 8},
    {0xe34, 0xe3a, 100}, {0xe47, 0xe4e, 100}, {0xeb1, 0xeb1, 100}, {0xeb3, 0xeb3, 8},
    {0xeb4, 0xebc, 100}, {0xec8, 0xece, 100}, {0xf18, 0xf19, 100}, {0xf35, 0xf35, 100},
    {0xf37, 0xf37, 100}, {0xf39, 0xf39, 100}, {0xf3e, 0xf3f, 8}, {0xf71, 0xf7e, 100},
    {0xf7f, 0xf7f, 8}, {0xf80, 0xf84, 100}, {0xf86, 0xf87, 100}, {0xf8d, 0xf97, 100},
    {0xf99, 0xfbc, 100}, {0xfc6, 0xfc6, 100}, {0x102d, 0x1030, 100}, {0x1031, 0x1031, 8},
    {0x1032, 0x1037, 100}, {0x1039, 0x103a, 100}, {0x103b, 0x103c, 8}, {0x103d, 0x103e, 100},
    {0x1056, 0x1057, 8}, {0x1058, 0x1059, 100}, {0x105e, 0x1060, 100}, {0x1071, 0x1074, 100},
    {0x1082, 0x1082, 100}, {0x1084, 0x1084, 8}, {0x1085, 0x1086, 100}, {0x108d, 0x108d, 100},
    {0x109d, 0x109d, 100}, {0x1100, 0x115f, 9}, {0x1160, 0x11a7, 10}, {0x11a8, 0x11ff, 11},
    {0x135d, 0x135f, 100}, {0x1712, 0x1715, 100}, {0x1732, 0x1734, 100}, {0x1752, 0x1753, 100},
    {0x1772, 0x1773, 100}, {0x17b4, 0x17b5, 100}, {0x17b6, 0x17b6, 8}, {0x17b7, 0x17bd, 100},
    {0x17be, 0x17c5, 8}, {0x17c6, 0x17c6, 100}, {0x17c7, 0x17c8, 8}, {0x17c9, 0x17d3, 100},
    {0x17dd, 0x17dd, 100}, {0x180b, 0x180d, 100}, {0x180e, 0x180e, 3}, {0x180f, 0x180f, 100},
    {0x1885, 0x1886, 100}, {0x18a9, 0x18a9, 100}, {0x1920, 0x1922, 100}, {0x1923, 0x1926, 8},
    {0x1927, 0x1928, 100}, {0x1929, 0x192b, 8}, {0x1930, 0x1931, 8}, {0x1932, 0x1932, 100},
    {0x1933, 0x1938, 8}, {0x1939, 0x193b, 100}, {0x1a17, 0x1a18, 100}, {0x1a19, 0x1a1a, 8},
    {0x1a1b, 0x1a1b, 100}, {0x1a55, 0x1a55, 8}, {0x1a56, 0x1a56, 100}, {0x1a57, 0x1a57, 8},
    {0x1a58, 0x1a5e, 100}, {0x1a60, 0x1a60, 100}, {0x1a62, 0x1a62, 100}, {0x1a65, 0x1a6c, 100},
    {0x1a6d, 0x1a72, 8}, {0x1a73, 0x1a7c, 100}, {0x1a7f, 0x1a7f, 100}, {0x1ab0, 0x1ace, 100},
    {0x1b00, 0x1b03, 100}, {0x1b04, 0x1b04, 8}, {0x1b34, 0x1b3d, 100}, {0x1b3e, 0x1b41, 8},
    {0x1b42, 0x1b44, 100}, {0x1b6b, 0x1b73, 100}, {0x1b80, 0x1b81, 100}, {0x1b82, 0x1b82, 8},
    {0x1ba1, 0x1ba1, 8}, {0x1ba2, 0x1ba5, 100}, {0x1ba6, 0x1ba7, 8}, {0x1ba8, 0x1bad, 100},
    {0x1be6, 0x1be6, 100}, {0x1be7, 0x1be7, 8}, {0x1be8, 0x1be9, 100}, {0x1bea, 0x1bec, 8},
    {0x1bed, 0x1bed, 100}, {0x1bee, 0x1bee, 8}, {0x1bef, 0x1bf3, 100}, {0x1c24, 0x1c2b, 8},
    {0x1c2c, 0x1c33, 100}, {0x1c34, 0x1c35, 8}, {0x1c36, 0x1c37, 100}, {0x1cd0, 0x1cd2, 100},
    {0x1cd4, 0x1ce0, 100}, {0x1ce1, 0x1ce1, 8}, {0x1ce2, 0x1ce8, 100}, {0x1ced, 0x1ced, 100},
    {0x1cf4, 0x1cf4, 100}, {0x1cf7, 0x1cf7, 8}, {0x1cf8, 0x1cf9, 100}, {0x1dc0, 0x1dff, 100},
    {0x200b, 0x200b, 3}, {0x200c, 0x200c, 4}, {0x200d, 0x200d, 101}, {0x200e, 0x200f, 3},
    {0x2028, 0x202e, 3}, {0x203c, 0x203c, 16}, {0x2049, 0x2049, 16}, {0x2060, 0x206f, 3},
    {0x20d0, 0x20f0, 100}, {0x2122, 0x2122, 16}, {0x2139, 0x2139, 16}, {0x2194, 0x2199, 16},
    {0x21a9, 0x21aa, 16}, {0x231a, 0x231b, 16}, {0x2328, 0x2328, 16}, {0x2388, 0x2388, 16},
    {0x23cf, 0x23cf, 16}, {0x23e9, 0x23f3, 16}, {0x23f8, 0x23fa, 16}, {0x24c2, 0x24c2, 16},
    {0x25aa, 0x25ab, 16}, {0x25b6, 0x25b6, 16}, {0x25c0, 0x25c0, 16}, {0x25fb, 0x25fe, 16},
    {0x2600, 0x2605, 16}, {0x2607, 0x2612, 16}, {0x2614, 0x2685, 16}, {0x2690, 0x2705, 16},
    {0x2708, 0x2712, 16}, {0x2714, 0x2714, 16}, {0x2716, 0x2716, 16}, {0x271d, 0x271d, 16},
    {0x2721, 0x2721, 16}, {0x2728, 0x2728, 16}, {0x2733, 0x2734, 16}, {0x2744, 0x2744, 16},
    {0x2747, 0x2747, 16}, {0x274c, 0x274c, 16}, {0x274e, 0x274e, 16}, {0x2753, 0x2755, 16},
    {0x2757, 0x2757, 16}, {0x2763, 0x2767, 16}, {0x2795, 0x2797, 16}, {0x27a1, 0x27a1, 16},
    {0x27b0, 0x27b0, 16}, {0x27bf, 0x27bf, 16}, {0x2934, 0x2935, 16}, {0x2b05, 0x2b07, 16},
    {0x2b1b, 0x2b1c, 16}, {0x2b50, 0x2b50, 16}, {0x2b55, 0x2b55, 16}, {0x2cef, 0x2cf1, 100},
    {0x2d7f, 0x2d7f, 100}, {0x2de0, 0x2dff, 100}, {0x302a, 0x302f, 100}, {0x3030, 0x3030, 16},
    {0x303d, 0x303d, 16}, {0x3099, 0x309a, 100}, {0x3297, 0x3297, 16}, {0x3299, 0x3299, 16},
    {0xa66f, 0xa672, 100}, {0xa674, 0xa67d, 100}, {0xa69e, 0xa69f, 100}, {0xa6f0, 0xa6f1, 100},
    {0xa802, 0xa802, 100}, {0xa806, 0xa806, 100}, {0xa80b, 0xa80b, 100}, {0xa823, 0xa824, 8},
    {0xa825, 0xa826, 100}, {0xa827, 0xa827, 8}, {0xa82c, 0xa82c, 100}, {0xa880, 0xa881, 8},
    {0xa8b4, 0xa8c3, 8}, {0xa8c4, 0xa8c5, 100}, {0xa8e0, 0xa8f1, 100}, {0xa8ff, 0xa8ff, 100},
    {0xa926, 0xa92d, 100}, {0xa947, 0xa951, 100}, {0xa952, 0xa952, 8}, {0xa953, 0xa953, 100},
    {0xa960, 0xa97c, 9}, {0xa980, 0xa982, 100}, {0xa983, 0xa983, 8}, {0xa9b3, 0xa9b3, 100},
    {0xa9b4, 0xa9b5, 8}, {0xa9b6, 0xa9b9, 100}, {0xa9ba, 0xa9bb, 8}, {0xa9bc, 0xa9bd, 100},
    {0xa9be, 0xa9bf, 8}, {0xa9c0, 0xa9c0, 100}, {0xa9e5, 0xa9e5, 100}, {0xaa29, 0xaa2e, 100},
    {0xaa2f, 0xaa30, 8}, {0xaa31, 0xaa32, 100}, {0xaa33, 0xaa34, 8}, {0xaa35, 0xaa36, 100},
    {0xaa43, 0xaa43, 100}, {0xaa4c, 0xaa4c, 100}, {0xaa4d, 0xaa4d, 8}, {0xaa7c, 0xaa7c, 100},
    {0xaab0, 0xaab0, 100}, {0xaab2, 0xaab4, 100}, {0xaab7, 0xaab8, 100}, {0xaabe, 0xaabf, 100},
    {0xaac1, 0xaac1, 100}, {0xaaeb, 0xaaeb, 8}, {0xaaec, 0xaaed, 100}, {0xaaee, 0xaaef, 8},
    {0xaaf5, 0xaaf5, 8}, {0xaaf6, 0xaaf6, 100}, {0xabe3, 0xabe4, 8}, {0xabe5, 0xabe5, 100},
    {0xabe6, 0xabe7, 8}, {0xabe8, 0xabe8, 100}, {0xabe9, 0xabea, 8}, {0xabec, 0xabec, 8},
    {0xabed, 0xabed, 100}, {0xd7b0, 0xd7c6, 10}, {0xd7cb, 0xd7fb, 11}, {0xfb1e, 0xfb1e, 100},
    {0xfe00, 0xfe0f, 100}, {0xfe20, 0xfe2f, 100}, {0xfeff, 0xfeff, 3}, {0xff9e, 0xff9f, 100},
    {0xfff0, 0xfffb, 3}, {0x101fd, 0x101fd, 100}, {0x102e0, 0x102e0, 100}, {0x10376, 0x1037a, 100},
    {0x10a01, 0x10a03, 100}, {0x10a05, 0x10a06, 100}, {0x10a0c, 0x10a0f, 100}, {0x10a38, 0x10a3a, 100},
    {0x10a3f, 0x10a3f, 100}, {0x10ae5, 0x10ae6, 100}, {0x10d24, 0x10d27, 100}, {0x10d69, 0x10d6d, 100},
    {0x10eab, 0x10eac, 100}, {0x10efc, 0x10eff, 100}, {0x10f46, 0x10f50, 100}, {0x10f82, 0x10f85, 100},
    {0x11000, 0x11000, 8}, {0x11001, 0x11001, 100}, {0x11002, 0x11002, 8}, {0x11038, 0x11046, 100},
    {0x11070, 0x11070, 100}, {0x11073, 0x11074, 100}, {0x1107f, 0x11081, 100}, {0x11082, 0x11082, 8},
    {0x110b0, 0x110b2, 8}, {0x110b3, 0x110b6, 100}, {0x110b7, 0x110b8, 8}, {0x110b9, 0x110ba, 100},
    {0x110bd, 0x110bd, 7}, {0x110c2, 0x110c2, 100}, {0x110cd, 0x110cd, 7}, {0x11100, 0x11102, 100},
    {0x11127, 0x1112b, 100}, {0x1112c, 0x1112c, 8}, {0x1112d, 0x11134, 100}, {0x11145, 0x11146, 8},
    {0x11173, 0x11173, 100}, {0x11180, 0x11181, 100}, {0x11182, 0x11182, 8}, {0x111b3, 0x111b5, 8},
    {0x111b6, 0x111be, 100}, {0x111bf, 0x111bf, 8}, {0x111c0, 0x111c0, 100}, {0x111c2, 0x111c3, 7},
    {0x111c9, 0x111cc, 100}, {0x111ce, 0x111ce, 8}, {0x111cf, 0x111cf, 100}, {0x1122c, 0x1122e, 8},
    {0x1122f, 0x11231, 100}, {0x11232, 0x11233, 8}, {0x11234, 0x11237, 100}, {0x1123e, 0x1123e, 100},
    {0x11241, 0x11241, 100}, {0x112df, 0x112df, 100}, {0x112e0, 0x112e2, 8}, {0x112e3, 0x112ea, 100},
    {0x11300, 0x11301, 100}, {0x11302, 0x11303, 8}, {0x1133b, 0x1133c, 100}, {0x1133e, 0x1133e, 100},
    {0x1133f, 0x1133f, 8}, {0x11340, 0x11340, 100}, {0x11341, 0x11344, 8}, {0x11347, 0x11348, 8},
    {0x1134b, 0x1134c, 8}, {0x1134d, 0x1134d, 100}, {0x11357, 0x11357, 100}, {0x11362, 0x11363, 8},
    {0x11366, 0x1136c, 100}, {0x11370, 0x11374, 100}, {0x113b8, 0x113b8, 100}, {0x113b9, 0x113ba, 8},
    {0x113bb, 0x113c0, 100}, {0x113c2, 0x113c2, 100}, {0x113c5, 0x113c5, 100}, {0x113c7, 0x113c9, 100},
    {0x113ca, 0x113ca, 8}, {0x113cc, 0x113cd, 8}, {0x113ce, 0x113d0, 100}, {0x113d1, 0x113d1, 7},
    {0x113d2, 0x113d2, 100}, {0x113e1, 0x113e2, 100}, {0x11435, 0x11437, 8}, {0x11438, 0x1143f, 100},
    {0x11440, 0x11441, 8}, {0x11442, 0x11444, 100}, {0x11445, 0x11445, 8}, {0x11446, 0x11446, 100},
    {0x1145e, 0x1145e, 100}, {0x114b0, 0x114b0, 100}, {0x114b1, 0x114b2, 8}, {0x114b3, 0x114b8, 100},
    {0x114b9, 0x114b9, 8}, {0x114ba, 0x114ba, 100}, {0x114bb, 0x114bc, 8}, {0x114bd, 0x114bd, 100},
    {0x114be, 0x114be, 8}, {0x114bf, 0x114c0, 100}, {0x114c1, 0x114c1, 8}, {0x114c2, 0x114c3, 100},
    {0x115af, 0x115af, 100}, {0x115b0, 0x115b1, 8}, {0x115b2, 0x115b5, 100}, {0x115b8, 0x115bb, 8},
    {0x115bc, 0x115bd, 100}, {0x115be, 0x115be, 8}, {0x115bf, 0x115c0, 100}, {0x115dc, 0x115dd, 100},
    {0x11630, 0x11632, 8}, {0x11633, 0x1163a, 100}, {0x1163b, 0x1163c, 8}, {0x1163d, 0x1163d, 100},
    {0x1163e, 0x1163e, 8}, {0x1163f, 0x11640, 100}, {0x116ab, 0x116ab, 100}, {0x116ac, 0x116ac, 8},
    {0x116ad, 0x116ad, 100}, {0x116ae, 0x116af, 8}, {0x116b0, 0x116b7, 100}, {0x1171d, 0x1171d, 100},
    {0x1171e, 0x1171e, 8}, {0x1171f, 0x1171f, 100}, {0x11722, 0x11725, 100}, {0x11726, 0x11726, 8},
    {0x11727, 0x1172b, 100}, {0x1182c, 0x1182e, 8}, {0x1182f, 0x11837, 100}, {0x11838, 0x11838, 8},
    {0x11839, 0x1183a, 100}, {0x11930, 0x11930, 100}, {0x11931, 0x11935, 8}, {0x11937, 0x11938, 8},
    {0x1193b, 0x1193e, 100}, {0x1193f, 0x1193f, 7}, {0x11940, 0x11940, 8}, {0x11941, 0x11941, 7},
    {0x11942, 0x11942, 8}, {0x11943, 0x11943, 100}, {0x119d1, 0x119d3, 8}, {0x119d4, 0x119d7, 100},
    {0x119da, 0x119db, 100}, {0x119dc, 0x119df, 8}, {0x119e0, 0x119e0, 100}, {0x119e4, 0x119e4, 8},
    {0x11a01, 0x11a0a, 100}, {0x11a33, 0x11a38, 100}, {0x11a39, 0x11a39, 8}, {0x11a3a, 0x11a3a, 7},
    {0x11a3b, 0x11a3e, 100}, {0x11a47, 0x11a47, 100}, {0x11a51, 0x11a56, 100}, {0x11a57, 0x11a58, 8},
    {0x11a59, 0x11a5b, 100}, {0x11a84, 0x11a89, 7}, {0x11a8a, 0x11a96, 100}, {0x11a97, 0x11a97, 8},
    {0x11a98, 0x11a99, 100}, {0x11c2f, 0x11c2f, 8}, {0x11c30, 0x11c36, 100}, {0x11c38, 0x11c3d, 100},
    {0x11c3e, 0x11c3e, 8}, {0x11c3f, 0x11c3f, 100}, {0x11c92, 0x11ca7, 100}, {0x11ca9, 0x11ca9, 8},
    {0x11caa, 0x11cb0, 100}, {0x11cb1, 0x11cb1, 8}, {0x11cb2, 0x11cb3, 100}, {0x11cb4, 0x11cb4, 8},
    {0x11cb5, 0x11cb6, 100}, {0x11d31, 0x11d36, 100}, {0x11d3a, 0x11d3a, 100}, {0x11d3c, 0x11d3d, 100},
    {0x11d3f, 0x11d45, 100}, {0x11d46, 0x11d46, 7}, {0x11d47, 0x11d47, 100}, {0x11d8a, 0x11d8e, 8},
    {0x11d90, 0x11d91, 100}, {0x11d93, 0x11d94, 8}, {0x11d95, 0x11d95, 100}, {0x11d96, 0x11d96, 8},
    {0x11d97, 0x11d97, 100}, {0x11ef3, 0x11ef4, 100}, {0x11ef5, 0x11ef6, 8}, {0x11f00, 0x11f01, 100},
    {0x11f02, 0x11f02, 7}, {0x11f03, 0x11f03, 8}, {0x11f34, 0x11f35, 8}, {0x11f36, 0x11f3a, 100},
    {0x11f3e, 0x11f3f, 8}, {0x11f40, 0x11f42, 100}, {0x11f5a, 0x11f5a, 100}, {0x13430, 0x1343f, 3},
    {0x13440, 0x13440, 100}, {0x13447, 0x13455, 100}, {0x1611e, 0x16129, 100}, {0x1612a, 0x1612c, 8},
    {0x1612d, 0x1612f, 100}, {0x16af0, 0x16af4, 100}, {0x16b30, 0x16b36, 100}, {0x16d63, 0x16d63, 10},
    {0x16d67, 0x16d6a, 10}, {0x16f4f, 0x16f4f, 100}, {0x16f51, 0x16f87, 8}, {0x16f8f, 0x16f92, 100},
    {0x16fe4, 0x16fe4, 100}, {0x16ff0, 0x16ff1, 100}, {0x1bc9d, 0x1bc9e, 100}, {0x1bca0, 0x1bca3, 3},
    {0x1cf00, 0x1cf2d, 100}, {0x1cf30, 0x1cf46, 100}, {0x1d165, 0x1d169, 100}, {0x1d16d, 0x1d172, 100},
    {0x1d173, 0x1d17a, 3}, {0x1d17b, 0x1d182, 100}, {0x1d185, 0x1d18b, 100}, {0x1d1aa, 0x1d1ad, 100},
    {0x1d242, 0x1d244, 100}, {0x1da00, 0x1da36, 100}, {0x1da3b, 0x1da6c, 100}, {0x1da75, 0x1da75, 100},
    {0x1da84, 0x1da84, 100}, {0x1da9b, 0x1da9f, 100}, {0x1daa1, 0x1daaf, 100}, {0x1e000, 0x1e006, 100},
    {0x1e008, 0x1e018, 100}, {0x1e01b, 0x1e021, 100}, {0x1e023, 0x1e024, 100}, {0x1e026, 0x1e02a, 100},
    {0x1e08f, 0x1e08f, 100}, {0x1e130, 0x1e136, 100}, {0x1e2ae, 0x1e2ae, 100}, {0x1e2ec, 0x1e2ef, 100},
    {0x1e4ec, 0x1e4ef, 100}, {0x1e5ee, 0x1e5ef, 100}, {0x1e8d0, 0x1e8d6, 100}, {0x1e944, 0x1e94a, 100},
    {0x1f000, 0x1f0ff, 16}, {0x1f10d, 0x1f10f, 16}, {0x1f12f, 0x1f12f, 16}, {0x1f16c, 0x1f171, 16},
    {0x1f17e, 0x1f17f, 16}, {0x1f18e, 0x1f18e, 16}, {0x1f191, 0x1f19a, 16}, {0x1f1ad, 0x1f1e5, 16},
    {0x1f1e6, 0x1f1ff, 6}, {0x1f201, 0x1f20f, 16}, {0x1f21a, 0x1f21a, 16}, {0x1f22f, 0x1f22f, 16},
    {0x1f232, 0x1f23a, 16}, {0x1f23c, 0x1f23f, 16}, {0x1f249, 0x1f3fa, 16}, {0x1f3fb, 0x1f3ff, 100},
    {0x1f400, 0x1f53d, 16}, {0x1f546, 0x1f64f, 16}, {0x1f680, 0x1f6ff, 16}, {0x1f774, 0x1f77f, 16},
    {0x1f7d5, 0x1f7ff, 16}, {0x1f80c, 0x1f80f, 16}, {0x1f848, 0x1f84f, 16}, {0x1f85a, 0x1f85f, 16},
    {0x1f888, 0x1f88f, 16}, {0x1f8ae, 0x1f8ff, 16}, {0x1f90c, 0x1f93a, 16}, {0x1f93c, 0x1f945, 16},
    {0x1f947, 0x1faff, 16}, {0x1fc00, 0x1fffd, 16}, {0xe0000, 0xe001f, 3}, {0xe0020, 0xe007f, 100},
    {0xe0080, 0xe00ff, 3}, {0xe0100, 0xe01ef, 100}, {0xe01f0, 0xe0fff, 3},
};

enum {
    GB_OTHER, GB_CR, GB_LF, GB_CONTROL, GB_EXTEND, GB_ZWJ, GB_REGIONAL, GB_PREPEND,
    GB_SPACING, GB_L, GB_V, GB_T, GB_LV, GB_LVT,
    GB_CLASS = 15, GB_PICTOGRAPH = 16, GB_INDIC = 96,
    GB_CONSONANT = 32, GB_LINKER = 64, GB_INDIC_EXTEND = 96,
};

static unsigned grapheme_property(uint32_t cp)
{
    if (cp >= 0xac00 && cp <= 0xd7a3) {
        return (cp - 0xac00) % 28 == 0 ? GB_LV : GB_LVT;
    }
    size_t first = 0, last = sizeof grapheme_properties / sizeof grapheme_properties[0];
    while (first < last) {
        size_t middle = first + (last - first) / 2;
        struct grapheme_property range = grapheme_properties[middle];
        if (cp < range.first) {
            last = middle;
        } else if (cp > range.last) {
            first = middle + 1;
        } else {
            return range.flags;
        }
    }
    return GB_OTHER;
}

static uint32_t codepoint(const char *text, size_t *offset)
{
    const char *cursor = text + *offset;
    uint32_t value = sulfur_font_next_codepoint(&cursor);
    *offset = (size_t)(cursor - text);
    return value;
}

static bool grapheme_joins(unsigned a, unsigned b, unsigned flags, size_t regional, bool emoji, unsigned indic)
{
    if (a == GB_CR && b == GB_LF) {
        return true;
    }
    if ((a >= GB_CR && a <= GB_CONTROL) || (b >= GB_CR && b <= GB_CONTROL)) {
        return false;
    }
    return (a == GB_L && (b == GB_L || b == GB_V || b == GB_LV || b == GB_LVT)) ||
        ((a == GB_LV || a == GB_V) && (b == GB_V || b == GB_T)) ||
        ((a == GB_LVT || a == GB_T) && b == GB_T) ||
        b == GB_EXTEND || b == GB_ZWJ || b == GB_SPACING || a == GB_PREPEND ||
        ((flags & GB_INDIC) == GB_CONSONANT && indic == GB_LINKER) ||
        (a == GB_ZWJ && emoji && (flags & GB_PICTOGRAPH) != 0) ||
        (a == GB_REGIONAL && b == GB_REGIONAL && regional % 2 != 0);
}

size_t next_boundary(const char *text, size_t offset)
{
    if (text[offset] == '\0') {
        return offset;
    }
    unsigned flags = grapheme_property(codepoint(text, &offset));
    unsigned prior = flags & GB_CLASS;
    unsigned indic = flags & GB_INDIC;
    bool emoji = (flags & GB_PICTOGRAPH) != 0;
    size_t regional = prior == GB_REGIONAL;
    while (text[offset] != '\0') {
        size_t after = offset;
        flags = grapheme_property(codepoint(text, &after));
        unsigned current = flags & GB_CLASS;
        if (!grapheme_joins(prior, current, flags, regional, emoji, indic)) {
            break;
        }
        if (current != GB_EXTEND && current != GB_ZWJ) {
            emoji = (flags & GB_PICTOGRAPH) != 0;
        } else if (prior == GB_ZWJ) {
            emoji = false;
        }
        unsigned property = flags & GB_INDIC;
        if (property == GB_LINKER && indic != 0) {
            indic = GB_LINKER;
        } else if (property != GB_INDIC_EXTEND) {
            indic = property == GB_CONSONANT ? GB_CONSONANT : 0U;
        }
        regional = current == GB_REGIONAL ? regional + 1U : 0U;
        prior = current;
        offset = after;
    }
    return offset;
}

sulfur_status sulfur_input_edit_text_mode(char *text, size_t capacity, size_t *length,
    size_t delete_before, const char *insert, bool multiline, bool *changed);

static sulfur_status replace_range(sulfur_ui_text_field *field, size_t begin, size_t end, const char *insert);
static void update_session(sulfur_ui_text_field *field);
static void set_edit_context(sulfur_ui_text_field *field, sulfur_ui_activation_source source, uint64_t timestamp);
static void clear_history(sulfur_ui_text_history *history);
static bool respects_limit(const char *text, size_t maximum);

static sulfur_event_flow clipboard_event(const void *payload, void *user)
{
    sulfur_ui_text_field *field = user;
    const sulfur_input_clipboard_event *event = payload;
    if (field->paste == 0U || field->paste != event->request_id) {
        return SULFUR_EVENT_CONTINUE;
    }
    field->paste = 0U;
    if (event->kind == SULFUR_INPUT_CLIPBOARD_DATA_COMPLETE && event->size < SIZE_MAX) {
        sulfur_ui_context *context = field->control->context;
        char *text = malloc(event->size + 1U);
        if (text == NULL) {
            context->last_error = SULFUR_STATUS_ALLOCATION_FAILED;
            return SULFUR_EVENT_CONTINUE;
        }
        if (event->size != 0U) {
            memcpy(text, event->data, event->size);
        }
        text[event->size] = '\0';
        size_t begin = field->caret < field->anchor ? field->caret : field->anchor;
        size_t end = field->caret > field->anchor ? field->caret : field->anchor;
        ++context->operation_depth;
        set_edit_context(field, SULFUR_UI_SOURCE_KEYBOARD, 0U);
        context->last_error = replace_range(field, begin, end, text);
        --context->operation_depth;
        free(text);
        sulfur_ui_notify_dirty(context);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_input_text_purpose field_purpose(const sulfur_ui_text_field *field)
{
    if (field->config.password) {
        return SULFUR_INPUT_TEXT_PURPOSE_PASSWORD;
    }
    if (field->digit_format != NULL) {
        return field->sensitive ? SULFUR_INPUT_TEXT_PURPOSE_PIN : SULFUR_INPUT_TEXT_PURPOSE_NUMBER;
    }
    if (field->config.numeric != NULL) {
        return field->numeric.config.decimal_places == 0 ? SULFUR_INPUT_TEXT_PURPOSE_NUMBER
            : SULFUR_INPUT_TEXT_PURPOSE_DECIMAL;
    }
    return field->config.multiline ? SULFUR_INPUT_TEXT_PURPOSE_MULTILINE
        : field->viewport != NULL ? SULFUR_INPUT_TEXT_PURPOSE_GENERAL : SULFUR_INPUT_TEXT_PURPOSE_SEARCH;
}

void sulfur_ui_text_field_focus(sulfur_ui_text_field *field, bool focused)
{
    sulfur_ui_context *context = field->control->context;
    sulfur_input_context *input = context->config.input;
    if (focused && input != NULL && !field->config.read_only && field->session == 0U &&
        context->config.window_id != 0U) {
        sulfur_input_text_configuration config = {.purpose = field_purpose(field)};
        sulfur_status status = sulfur_input_text_session_start(input, context->config.window_id,
            &config, &field->session);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_on(context->config.events, &sulfur_input_clipboard_event_type,
                context->config.input_priority, clipboard_event, field, &field->clipboard);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
            sulfur_ui_text_field_focus(field, false);
        }
        update_session(field);
    } else if (!focused) {
        if (field->session != 0U) {
            (void)sulfur_input_text_session_stop(input, field->session);
            field->session = 0U;
        }
        if (field->paste != 0U) {
            (void)sulfur_input_clipboard_cancel(input, field->paste);
            field->paste = 0U;
        }
        if (field->clipboard != 0U) {
            (void)sulfur_event_off(context->config.events, field->clipboard);
            field->clipboard = 0U;
        }
        free(field->preedit);
        field->preedit = NULL;
    }
    if (focused && field->session == 0U) {
        update_session(field);
    }
}

void sulfur_ui_text_field_release(sulfur_ui_text_field *field)
{
    sulfur_ui_text_field_focus(field, false);
    sulfur_pane_destroy(field->viewport);
    clear_history(field->undo);
    clear_history(field->redo);
    free(field->undo);
    free(field->ranges);
    free(field->placeholder);
    free(field->digit_format);
    free(field->display);
    free(field->stops);
    free(field->lines);
    free(field->text);
}

static bool digit_slot(char ch)
{
    return ch == '#' || ch == '*';
}

static bool strip_separators(const char *pattern, char *text, size_t *length)
{
    size_t written = 0;
    for (size_t i = 0; i < *length; ++i) {
        if (text[i] >= '0' && text[i] <= '9') {
            text[written++] = text[i];
        } else if (digit_slot(text[i]) || strchr(pattern, text[i]) == NULL) {
            return false;
        }
    }
    if (*length != 0 && written == 0) {
        return false;
    }
    text[written] = '\0';
    *length = written;
    return true;
}

static sulfur_status assign_text(sulfur_ui_text_field *field, const char *text, bool select_all, bool *modified)
{
    size_t length = strlen(text);
    char *copy = malloc(length + 1U);
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    copy[0] = '\0';
    size_t copied = 0U;
    bool changed;
    sulfur_status status = sulfur_input_edit_text_mode(copy, length + 1U, &copied, 0U, text,
        field->config.multiline, &changed);
    if (status != SULFUR_STATUS_SUCCESS || (!field->config.multiline && copied != length)) {
        free(copy);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (field->digit_format != NULL && !strip_separators(field->digit_format, copy, &copied)) {
        free(copy);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((field->digit_format != NULL && copied > field->digit_count) ||
        !respects_limit(copy, field->config.max_characters)) {
        free(copy);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (field->config.validate != NULL) {
        status = field->config.validate(copy, field->config.validate_user);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(copy);
            return status;
        }
    }
    if (modified != NULL) {
        *modified = strcmp(copy, field->text) != 0;
    }
    clear_history(field->undo);
    clear_history(field->redo);
    free(field->text);
    field->text = copy;
    field->dirty_at = 0;
    field->caret = copied;
    field->anchor = select_all ? 0U : copied;
    field->goal_x = NAN;
    field->trailing = false;
    field->reveal = true;
    free(field->preedit);
    field->preedit = NULL;
    update_session(field);
    if (field->viewport != NULL) {
        sulfur_ui_control_invalidate(field->control);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_text_field_set(sulfur_ui_text_field *field, const char *text, bool select_all)
{
    return assign_text(field, text, select_all, NULL);
}

static sulfur_status field_clipboard(sulfur_ui_text_field *field, uint32_t code, size_t begin, size_t end)
{
    sulfur_ui_context *context = field->control->context;
    sulfur_input_context *input = context->config.input;
    if (input == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (code == KEY_V) {
        if (field->config.read_only) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (field->paste != 0U) {
            (void)sulfur_input_clipboard_cancel(input, field->paste);
            field->paste = 0U;
        }
        sulfur_status status = sulfur_input_clipboard_request(input, context->config.window_id,
            utf8_mime, &field->paste);
        if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
            status = sulfur_input_clipboard_request(input, context->config.window_id,
                "text/plain", &field->paste);
        }
        return status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_RESOURCE_BUSY
            ? SULFUR_STATUS_SUCCESS : status;
    }
    if (begin == end || field->sensitive) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_input_clipboard_data format = {.mime_type = utf8_mime,
        .data = field->text + begin, .size = end - begin};
    sulfur_status status = sulfur_input_clipboard_offer(input, context->config.window_id, &format, 1U,
        NULL, NULL, 0U);
    if (status == SULFUR_STATUS_SUCCESS && code == KEY_X) {
        status = replace_range(field, begin, end, NULL);
    }
    /* Another application can hold the system clipboard. The text then stays uncut. */
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}


static sulfur_status reserve(void **data, size_t *capacity, size_t need, size_t item_size)
{
    if (need <= *capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t next = *capacity == 0 ? 16U : *capacity;
    while (next < need && next <= SIZE_MAX / 2U) {
        next *= 2U;
    }
    if (next < need || next > SIZE_MAX / item_size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *grown = realloc(*data, next * item_size);
    if (grown == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *data = grown;
    *capacity = next;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status measure_span(const sulfur_ui_text_field *field, const char *text, size_t length,
    bool display_newlines, double *width)
{
    char small[128];
    char *span = length < sizeof small ? small : malloc(length + 1U);
    if (span == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(span, text, length);
    span[length] = '\0';
    for (size_t i = 0; i < length; ++i) {
        if ((display_newlines && span[i] == '\n') || span[i] == '\t') {
            span[i] = ' ';
        }
    }
    float measured = 0;
    sulfur_status status = field->font == NULL ? SULFUR_STATUS_SUCCESS
        : sulfur_graphics_font_measure(field->font, span, (float)field->font_size, &measured);
    *width = field->font == NULL ? field->font_size * 0.55 * length : measured;
    if (span != small) {
        free(span);
    }
    return status;
}

static size_t find_stop(const sulfur_ui_text_field *field, size_t offset)
{
    size_t first = 0U, end = field->stop_count;
    while (first + 1U < end) {
        size_t middle = first + (end - first) / 2U;
        if (field->stops[middle].offset <= offset) {
            first = middle;
        } else {
            end = middle;
        }
    }
    return first;
}

static size_t find_line(const sulfur_ui_text_field *field, size_t stop, bool trailing)
{
    size_t first = 0U, end = field->line_count;
    while (first + 1U < end) {
        size_t middle = first + (end - first) / 2U;
        if (field->lines[middle].first <= stop) {
            first = middle;
        } else {
            end = middle;
        }
    }
    if (trailing && first > 0 && field->lines[first - 1U].last == stop) {
        --first;
    }
    return first;
}

static double span_width(const sulfur_ui_text_field *field, size_t first, size_t last)
{
    return field->stops[last].x - field->stops[first].x;
}

static bool word_break(uint32_t cp)
{
    return cp == ' ' || cp == '\t' || cp == '-' || cp == 0x200bU ||
        cp == 0x1680U || (cp >= 0x2000U && cp <= 0x200aU && cp != 0x2007U) ||
        cp == 0x205fU || cp == 0x3000U;
}

static sulfur_status position_line(sulfur_ui_text_field *field, size_t first, size_t last,
    double *width)
{
    *width = 0;
    if (first == last) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_text_stop *stops = field->stops;
    if (!field->font) {
        *width = span_width(field, first, last);
        for (size_t i = first; i < last; ++i) {
            stops[i].leading = span_width(field, first, i);
            stops[i].trailing = span_width(field, first, i + 1);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const char *display = field->display ? field->display : field->text;
    size_t begin = stops[first].display_offset;
    size_t bytes = stops[last].display_offset - begin;
    if (bytes > (SIZE_MAX - 1) / 4) return SULFUR_STATUS_INVALID_RANGE;
    char *text = malloc(4 * bytes + 1);
    sulfur_graphics_text_position *positions = calloc(last - first, sizeof(*positions));
    if (!text || !positions) {
        free(text);
        free(positions);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t written = 0;
    for (size_t i = first; i < last; ++i) {
        positions[i - first].byte_offset = written;
        for (size_t j = stops[i].display_offset; j < stops[i + 1].display_offset; ++j) {
            if (display[j] == '\t') {
                memset(text + written, ' ', 4);
                written += 4;
            } else {
                text[written++] = display[j] == '\n' ? ' ' : display[j];
            }
        }
    }
    text[written] = 0;
    sulfur_status status = sulfur_graphics_font_positions(field->font, text, (float)field->font_size,
        positions, last - first);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t i = first; i < last; ++i) {
            stops[i].leading = positions[i - first].leading;
            stops[i].trailing = positions[i - first].trailing;
            *width = fmax(*width, fmax(stops[i].leading, stops[i].trailing));
        }
    }
    free(text);
    free(positions);
    return status;
}

static double caret_position(const sulfur_ui_text_field *field, sulfur_ui_text_line line, size_t stop)
{
    if (line.first == line.last) return 0;
    return stop == line.last ? field->stops[stop - 1].trailing : field->stops[stop].leading;
}

static sulfur_status layout_text(sulfur_ui_text_field *field, double width,
    const sulfur_ui_style_values *values)
{
    sulfur_graphics_font *font = values->font;
    sulfur_graphics_context *graphics = field->control->context->config.graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (font == NULL && graphics != NULL) {
        status = sulfur_graphics_get_default_font(graphics, &font);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    bool multiline = field->config.multiline;
    sulfur_ui_text_wrap wrap = multiline ? field->config.wrap : SULFUR_UI_TEXT_WRAP_NONE;
    double limit = wrap == SULFUR_UI_TEXT_WRAP_NONE ? INFINITY : fmax(0.0, width);
    sulfur_graphics_font_metrics metrics = {
        .ascent = (float)values->font_size, .line_height = (float)(values->font_size * 1.25),
    };
    if (font != NULL) {
        status = sulfur_graphics_font_get_metrics(font, (float)values->font_size, &metrics);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    field->line_height = field->config.line_height > 0.0 ? field->config.line_height
        : fmax(1.0, metrics.line_height);
    field->baseline = (field->line_height - (metrics.ascent - metrics.descent)) * 0.5 + metrics.ascent;
    bool new_font = field->text_revision != field->control->context->text_revision ||
        field->font != font || field->font_size != values->font_size ||
        field->cached_multiline != multiline;
    if (new_font) {
        field->text_revision = field->control->context->text_revision;
        field->font = font;
        field->font_size = values->font_size;
        field->dirty_at = 0;
    }
    if (field->stop_count != 0U && field->dirty_at == SIZE_MAX &&
        field->cached_wrap == wrap && field->wrap_width == limit) {
        return SULFUR_STATUS_SUCCESS;
    }

    size_t start = 0, stable_lines = 0;
    bool same_wrap = field->cached_wrap == wrap && field->wrap_width == limit;
    if (field->stop_count != 0U && !new_font && field->dirty_at != SIZE_MAX && multiline) {
        size_t offset = field->dirty_at;
        while (offset > 0 && field->text[offset - 1U] != '\n') {
            --offset;
        }
        start = find_stop(field, offset);
        if (same_wrap && field->line_count != 0) {
            stable_lines = find_line(field, start, false);
        }
    }

    if (field->dirty_at != SIZE_MAX || field->stop_count == 0) {
        const char *pattern = field->digit_format;
        size_t display_at = 0;
        if (field->config.password || pattern != NULL) {
            size_t length = strlen(field->text);
            if (length > (SIZE_MAX - 1) / 3) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            size_t capacity = pattern != NULL ? strlen(pattern) + 1 : length * 3 + 1;
            void *display = field->display;
            status = reserve(&display, &field->display_capacity, capacity, 1);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            field->display = display;
        }
        size_t offset = start == 0 ? 0 : field->stops[start].offset;
        double x = start == 0 ? 0.0 : field->stops[start].x;
        size_t i = start;
        while (true) {
            void *stops = field->stops;
            status = reserve(&stops, &field->stop_capacity, i + 1U, sizeof(*field->stops));
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            field->stops = stops;
            size_t after_code = offset;
            uint32_t cp = field->text[offset] == '\0' ? 0 : codepoint(field->text, &after_code);
            size_t shown = field->display == NULL ? offset : display_at;
            if (cp == 0) {
                if (field->display != NULL) {
                    field->display[shown] = '\0';
                }
                field->stops[i++] = (sulfur_ui_text_stop){offset, shown, x, 0, 0, 0};
                break;
            }
            size_t after = next_boundary(field->text, offset);
            size_t bytes = after - offset;
            if (field->config.password) {
                cp = 0x2022;
                bytes = sizeof "•" - 1;
                memcpy(field->display + display_at, "•", bytes);
                display_at += bytes;
            } else if (pattern != NULL) {
                while (*pattern != '\0' && !digit_slot(*pattern)) {
                    field->display[display_at++] = *pattern++;
                }
                if (*pattern == '\0') {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                char digit = *pattern++ == '*' ? '*' : field->text[offset];
                field->display[display_at++] = digit;
                cp = (uint32_t)digit;
                bytes = display_at - shown;
            }
            field->stops[i++] = (sulfur_ui_text_stop){offset, shown, x, cp, 0, 0};
            if (!font && (cp != '\n' || !multiline)) {
                x += field->font_size * 0.55 * (cp == '\t' ? 4 : bytes);
            }
            offset = after;
        }
        field->stop_count = i;
    }

    if (font && isfinite(limit)) {
        for (size_t first = start; first < field->stop_count;) {
            size_t last = first;
            while (last + 1 < field->stop_count && field->stops[last].codepoint != '\n') ++last;
            double width_used;
            status = position_line(field, first, last, &width_used);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            field->stops[first].x = 0;
            for (size_t k = first; k < last; ++k) {
                sulfur_ui_text_stop s = field->stops[k];
                field->stops[k + 1].x = s.x + fabs(s.trailing - s.leading);
            }
            first = last + 1;
        }
    }
    size_t i = stable_lines == 0 ? 0 : start;
    size_t count = stable_lines;
    double extent = 0;
    for (size_t j = 0; j < count; ++j) {
        extent = fmax(extent, field->lines[j].width);
    }
    while (i < field->stop_count) {
        size_t first = i, last = i, break_at = i;
        while (i + 1U < field->stop_count && (!multiline || field->stops[i].codepoint != '\n')) {
            if (i > first && span_width(field, first, i + 1U) > limit) {
                i = wrap == SULFUR_UI_TEXT_WRAP_WORD && break_at > first ? break_at : i;
                break;
            }
            ++i;
            if (word_break(field->stops[i - 1U].codepoint)) {
                break_at = i;
            }
        }
        double used;
        do {
            last = i;
            status = position_line(field, first, last, &used);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (used <= limit || last <= first + 1) break;
            --i;
        } while (true);
        void *lines = field->lines;
        status = reserve(&lines, &field->line_capacity, count + 1U, sizeof(*field->lines));
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        field->lines = lines;
        field->lines[count++] = (sulfur_ui_text_line){first, last, used};
        extent = fmax(extent, used);
        if (field->stops[i].codepoint == 0 || (multiline && field->stops[i].codepoint == '\n')) {
            ++i;
        }
    }
    field->line_count = count;
    field->extent_width = extent;
    field->cached_wrap = wrap;
    field->cached_multiline = multiline;
    field->wrap_width = limit;
    field->dirty_at = SIZE_MAX;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_ui_style_values field_style(const sulfur_ui_control *control)
{
    sulfur_ui_style_values style;
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, false, false);
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &style);
    return style;
}

static sulfur_ui_insets field_padding(const sulfur_ui_control *control, const sulfur_ui_style_values *style)
{
    sulfur_ui_insets p = sulfur_ui_control_padding(control);
    return (sulfur_ui_insets){p.left + style->padding_x, p.top + style->padding_y,
        p.right + style->padding_x, p.bottom + style->padding_y};
}

static sulfur_ui_rect stepper_bounds(const sulfur_ui_control *control)
{
    sulfur_ui_rect b = control->bounds;
    double width = fmin(30, b.width / 3);
    return (sulfur_ui_rect){control->context->rtl ? b.x : b.x + b.width - width, b.y, width, b.height};
}

static sulfur_ui_rect field_content(sulfur_ui_text_field *field, const sulfur_ui_style_values *style)
{
    sulfur_ui_control *control = field->control;
    sulfur_ui_rect bounds = control->bounds;
    sulfur_ui_insets p = field_padding(control, style);
    if (field->config.numeric != NULL) {
        p.right += stepper_bounds(control).width;
    }
    return (sulfur_ui_rect){bounds.x + (control->context->rtl ? p.right : p.left), bounds.y + p.top,
        fmax(0, bounds.width - p.left - p.right), fmax(0, bounds.height - p.top - p.bottom)};
}

static sulfur_status arrange_viewport(sulfur_ui_text_field *field, sulfur_ui_rect bounds,
    const sulfur_ui_style_values *style)
{
    sulfur_pane *pane = field->viewport;
    if (pane == NULL) {
        return layout_text(field, bounds.width, style);
    }
    sulfur_layout_rect outer = {bounds.x, bounds.y, bounds.width, bounds.height};
    double saved_width = pane->layout_outer.width;
    double saved_height = pane->layout_outer.height;
    bool wraps = field->config.multiline && field->config.wrap != SULFUR_UI_TEXT_WRAP_NONE;
    bool reflow = field->text_revision != field->control->context->text_revision ||
        !field->viewport_geometry_valid || field->dirty_at != SIZE_MAX ||
        field->font_size != style->font_size || (style->font != NULL && field->font != style->font) ||
        field->cached_multiline != field->config.multiline ||
        (wraps && (field->cached_wrap != field->config.wrap || field->wrap_width != pane->layout_content.width)) ||
        saved_width != bounds.width || saved_height != bounds.height;
    if (!reflow) {
        return sulfur_pane_arrange(pane, outer);
    }
    sulfur_status status = layout_text(field, bounds.width, style);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (saved_width != bounds.width || saved_height != bounds.height) {
        /* A scroll position revealed at the old size can hide the caret at the new one. */
        field->reveal = true;
    }
    double scroll_x = pane->scroll.x, scroll_y = pane->scroll.y;
    double width = field->extent_width + 2.0;
    double height = field->line_height * field->line_count;
    double available = bounds.width;
    if (wraps && height > bounds.height) {
        available = fmax(0.0, bounds.width - 13.0);
        status = layout_text(field, available, style);
        height = field->line_height * field->line_count;
    }
    if (status == SULFUR_STATUS_SUCCESS && (pane->layout.preferred_width != (wraps ? 0 : width) ||
        pane->layout.preferred_height != height)) {
        sulfur_pane_layout layout = pane->layout;
        layout.preferred_width = wraps ? 0 : width;
        layout.preferred_height = height;
        status = sulfur_pane_set_layout(pane, &layout);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_arrange(pane, outer);
    }
    if (status == SULFUR_STATUS_SUCCESS && (scroll_x != pane->scroll.x || scroll_y != pane->scroll.y)) {
        status = sulfur_pane_set_scroll(pane, scroll_x, scroll_y);
    }
    field->viewport_geometry_valid = status == SULFUR_STATUS_SUCCESS;
    return status;
}

static double alignment_offset(sulfur_ui_alignment alignment, double extra)
{
    return fmax(0.0, extra) * (alignment == SULFUR_UI_ALIGN_END ? 1 : alignment == SULFUR_UI_ALIGN_CENTER ? 0.5 : 0);
}

static double line_x(const sulfur_ui_text_field *field, sulfur_ui_rect bounds, size_t line)
{
    sulfur_ui_text_line range = field->lines[line];
    double extra = fmax(0, bounds.width - range.width);
    double offset = alignment_offset(field->control->content->horizontal_alignment, extra);
    return bounds.x + (field->control->context->rtl ? extra - offset : offset);
}

static double text_y(const sulfur_ui_text_field *field, sulfur_ui_rect bounds)
{
    return bounds.y + alignment_offset(field->control->content->vertical_alignment,
        bounds.height - field->line_height * field->line_count);
}

static sulfur_ui_rect view_bounds(const sulfur_ui_text_field *field, sulfur_ui_rect bounds)
{
    if (field->viewport != NULL) {
        sulfur_layout_rect content = field->viewport->layout_content;
        return (sulfur_ui_rect){content.x, content.y, content.width, content.height};
    }
    return bounds;
}

static sulfur_ui_rect caret_rect(sulfur_ui_text_field *field, sulfur_ui_rect bounds, bool reveal)
{
    size_t stop = find_stop(field, field->caret);
    size_t line = find_line(field, stop, field->trailing);
    double x = line_x(field, bounds, line) + caret_position(field, field->lines[line], stop);
    double y = text_y(field, bounds) + line * field->line_height;
    sulfur_pane *pane = field->viewport;
    if (pane == NULL) {
        return (sulfur_ui_rect){fmin(x, bounds.x + fmax(0.0, bounds.width - 2.0)), y, 1, field->line_height};
    }
    double sx = pane->scroll.x, sy = pane->scroll.y;
    if (reveal && bounds.width > 0.0 && bounds.height > 0.0) {
        sx = fmin(sx, x - bounds.x);
        sx = fmax(sx, x - bounds.x + 2.0 - bounds.width);
        sy = fmin(sy, y - bounds.y);
        sy = fmax(sy, y - bounds.y + field->line_height - bounds.height);
        (void)sulfur_pane_set_scroll(pane, sx, sy);
    }
    return (sulfur_ui_rect){x - pane->scroll.x, y - pane->scroll.y, 1.0, field->line_height};
}

static void update_session(sulfur_ui_text_field *field)
{
    sulfur_ui_control *control = field->control;
    sulfur_ui_rect bounds = control->bounds;
    if (field->viewport != NULL) {
        sulfur_ui_style_values style = field_style(control);
        sulfur_ui_rect content = field_content(field, &style);
        sulfur_status status = arrange_viewport(field, content, &style);
        if (status != SULFUR_STATUS_SUCCESS) {
            control->context->last_error = status;
        } else {
            sulfur_ui_rect view = view_bounds(field, content);
            bounds = caret_rect(field, view, field->reveal);
            /* Before the first layout there is no viewport to reveal the caret in; keep the request. */
            field->reveal = field->reveal && (view.width <= 0.0 || view.height <= 0.0);
        }
    }
    if (field->session != 0U) {
        sulfur_input_text_configuration config = {
            .purpose = field_purpose(field),
            .surrounding_text = field->sensitive ? NULL : field->text,
            .caret_offset = field->sensitive ? 0 : field->caret,
            .selection_anchor_offset = field->sensitive ? 0 : field->anchor,
            .caret_rect = {bounds.x, bounds.y, bounds.width, bounds.height},
            .allow_surrounding_text = !field->sensitive,
        };
        sulfur_status status = sulfur_input_text_session_update(control->context->config.input, field->session, &config);
        if (status != SULFUR_STATUS_SUCCESS) {
            control->context->last_error = status;
        }
    }
    sulfur_ui_control_redraw(control);
}

static void set_edit_context(sulfur_ui_text_field *field, sulfur_ui_activation_source source, uint64_t timestamp)
{
    field->source = source;
    field->timestamp = timestamp;
}

static sulfur_status selection_changed(sulfur_ui_text_field *field, size_t anchor, size_t caret, bool trailing)
{
    bool changed = field->anchor != anchor || field->caret != caret;
    field->caret = caret;
    field->anchor = anchor;
    field->trailing = trailing;
    field->reveal = true;
    update_session(field);
    return !changed || field->viewport == NULL ? SULFUR_STATUS_SUCCESS
        : sulfur_ui_queue(field->control->context, field->control, SULFUR_UI_TEXT_SELECTION_CHANGED,
            field->source, field->timestamp);
}

static sulfur_ui_text_snapshot snapshot(const sulfur_ui_text_field *field)
{
    return (sulfur_ui_text_snapshot){field->text, field->anchor, field->caret};
}

static void clear_history(sulfur_ui_text_history *history)
{
    if (history != NULL) {
        while (history->count != 0) {
            free(history->items[--history->count].text);
        }
    }
}

static void push_history(sulfur_ui_text_history *history, sulfur_ui_text_snapshot entry)
{
    size_t capacity = sizeof history->items / sizeof history->items[0];
    if (history->count == capacity) {
        free(history->items[0].text);
        memmove(history->items, history->items + 1, (--history->count) * sizeof history->items[0]);
    }
    history->items[history->count++] = entry;
}

static sulfur_status prepare_history(sulfur_ui_text_field *field)
{
    if (field->undo == NULL) {
        field->undo = calloc(2U, sizeof(*field->undo));
        if (field->undo == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        field->redo = field->undo + 1;
    }
    return SULFUR_STATUS_SUCCESS;
}

static size_t grapheme_floor(const char *text, size_t offset)
{
    size_t start = offset;
    while (start > 0 && text[start - 1U] != '\n') {
        --start;
    }
    while (start < offset) {
        size_t next = next_boundary(text, start);
        if (next > offset) {
            break;
        }
        start = next;
    }
    return start;
}

static bool respects_limit(const char *text, size_t maximum)
{
    if (maximum == 0U) {
        return true;
    }
    size_t offset = 0;
    for (size_t count = 0; text[offset] != '\0'; ++count) {
        if (count == maximum) {
            return false;
        }
        offset = next_boundary(text, offset);
    }
    return true;
}

static sulfur_status committed(sulfur_ui_text_field *field, sulfur_ui_text_snapshot next, size_t from)
{
    field->text = next.text;
    field->goal_x = NAN;
    field->dirty_at = field->dirty_at < from ? field->dirty_at : from;
    sulfur_status status = selection_changed(field, next.anchor, next.caret, false);
    if (field->viewport != NULL) {
        sulfur_ui_control_invalidate(field->control);
    }
    sulfur_status change = field->change != NULL ? field->change(field->control, field->text)
        : sulfur_ui_queue(field->control->context, field->control, SULFUR_UI_TEXT_CHANGED, field->source, field->timestamp);
    return status == SULFUR_STATUS_SUCCESS ? change : status;
}

/* Keeps colored ranges on the text they covered after begin..end is replaced by inserted bytes. */
static void shift_ranges(sulfur_ui_text_field *field, size_t begin, size_t end, size_t inserted)
{
    size_t kept = 0U;
    for (size_t i = 0U; i < field->range_count; ++i) {
        sulfur_ui_text_range range = field->ranges[i];
        size_t first = range.offset, last = range.offset + range.length;
        if (last > begin) {
            if (first >= end) {
                first = first - (end - begin) + inserted;
                last = last - (end - begin) + inserted;
            } else {
                size_t start = first < begin ? first : begin + inserted;
                last = last >= end ? last - (end - begin) + inserted : first < begin ? begin : begin + inserted;
                first = start;
            }
        }
        if (last > first) {
            field->ranges[kept++] = (sulfur_ui_text_range){first, last - first, range.color};
        }
    }
    field->range_count = kept;
}

enum { numeric_capacity = 32 };
static const int64_t numeric_limit = INT64_C(1000000000000000);

static bool numeric_ticks(double value, int64_t scale, int64_t *ticks)
{
    double scaled = value * (double)scale;
    if (!isfinite(scaled) || fabs(scaled) >= numeric_limit ||
        fabs(scaled - round(scaled)) > DBL_EPSILON * fabs(scaled)) {
        return false;
    }
    *ticks = (int64_t)round(scaled);
    return true;
}

static void numeric_format(const sulfur_ui_numeric *number, int64_t ticks, char text[numeric_capacity])
{
    long long magnitude = llabs(ticks);
    int width = (int)number->config.minimum_digits;
    if (number->scale == 1) {
        (void)snprintf(text, numeric_capacity, "%s%0*lld", ticks < 0 ? "-" : "", width, magnitude);
    } else {
        (void)snprintf(text, numeric_capacity, "%s%0*lld.%0*lld", ticks < 0 ? "-" : "", width,
            magnitude / number->scale, (int)number->config.decimal_places, magnitude % number->scale);
    }
}

static sulfur_status numeric_prepare(const sulfur_ui_text_field_configuration *config,
    sulfur_ui_numeric *number, char **initial)
{
    const sulfur_ui_numeric_configuration *c = config->numeric;
    if (config->multiline || config->validate != NULL || c->decimal_places > 9 || c->minimum_digits > 15) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    number->scale = 1;
    for (unsigned i = 0; i < c->decimal_places; ++i) {
        number->scale *= 10;
    }
    if (!numeric_ticks(c->minimum, number->scale, &number->minimum) ||
        !numeric_ticks(c->maximum, number->scale, &number->maximum) ||
        !numeric_ticks(c->step, number->scale, &number->step) ||
        !numeric_ticks(c->value, number->scale, &number->value) ||
        number->minimum > number->maximum || number->step <= 0 ||
        number->value < number->minimum || number->value > number->maximum) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    number->config = *c;
    number->config.value = (double)number->value / number->scale;
    char text[numeric_capacity];
    if (config->max_characters != 0) {
        numeric_format(number, number->minimum, text);
        if (strlen(text) > config->max_characters) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        numeric_format(number, number->maximum, text);
        if (strlen(text) > config->max_characters) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    numeric_format(number, number->value, text);
    *initial = strdup(text);
    return *initial == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

static bool numeric_parse(const sulfur_ui_numeric *number, const char *text, int64_t *result)
{
    bool negative = *text == '-';
    if (negative || *text == '+') {
        ++text;
    }
    bool decimal = false, digits = false;
    int64_t value = 0;
    unsigned remaining = number->config.decimal_places;
    bool round_up = false, discarded = false;
    for (; *text != '\0'; ++text) {
        if (*text == '.' && number->scale > 1 && !decimal) {
            decimal = true;
            continue;
        }
        if (*text < '0' || *text > '9') {
            return false;
        }
        digits = true;
        if (decimal && remaining == 0) {
            if (!discarded) {
                round_up = *text >= '5';
                discarded = true;
            }
            continue;
        }
        if (decimal) {
            --remaining;
        }
        if (value < numeric_limit) {
            value = value * 10 + (*text - '0');
        }
    }
    if (result == NULL) {
        return true;
    }
    while (remaining > 0 && value < numeric_limit) {
        value *= 10;
        --remaining;
    }
    value += round_up;
    *result = negative ? -value : value;
    return digits;
}

static sulfur_status replace_range(sulfur_ui_text_field *field, size_t begin, size_t end, const char *insert)
{
    if (field->config.read_only || (begin == end && (insert == NULL || *insert == '\0'))) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t extra = insert == NULL ? 0U : strlen(insert);
    size_t suffix = strlen(field->text + end);
    if (extra >= SIZE_MAX - begin || suffix >= SIZE_MAX - begin - extra) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t capacity = begin + extra + suffix + 1U;
    char *text = malloc(capacity);
    if (text == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(text, field->text, begin);
    text[begin] = '\0';
    size_t caret = begin;
    bool changed = false;
    sulfur_status status = sulfur_input_edit_text_mode(text, capacity, &caret, 0U, insert,
        field->config.multiline, &changed);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (field->digit_format != NULL) {
            size_t digits = caret - begin;
            if (!strip_separators(field->digit_format, text + begin, &digits) ||
                begin + digits + suffix > field->digit_count) {
                free(text);
                return SULFUR_STATUS_SUCCESS;
            }
            caret = begin + digits;
        }
        memcpy(text + caret, field->text + end, suffix + 1U);
        if (strcmp(text, field->text) == 0 || !respects_limit(text, field->config.max_characters) ||
            (field->config.numeric != NULL && !numeric_parse(&field->numeric, text, NULL))) {
            free(text);
            return SULFUR_STATUS_SUCCESS;
        }
        if (field->config.validate != NULL) {
            status = field->config.validate(text, field->config.validate_user);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !field->sensitive) {
        status = prepare_history(field);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(text);
        return status;
    }
    if (field->sensitive) {
        free(field->text);
    } else {
        push_history(field->undo, snapshot(field));
        clear_history(field->redo);
    }
    shift_ranges(field, begin, end, caret - begin);
    size_t floor = grapheme_floor(text, caret);
    if (floor < caret) {
        caret = next_boundary(text, floor);
    }
    return committed(field, (sulfur_ui_text_snapshot){text, caret, caret}, begin);
}

static sulfur_status numeric_changed(sulfur_ui_text_field *field, int64_t value)
{
    sulfur_ui_numeric *number = &field->numeric;
    if (value == number->value) {
        return SULFUR_STATUS_SUCCESS;
    }
    number->value = value;
    number->config.value = (double)value / number->scale;
    return sulfur_ui_queue(field->control->context, field->control, SULFUR_UI_NUMERIC_VALUE_CHANGED,
        field->source, field->timestamp);
}

static int64_t numeric_draft(const sulfur_ui_text_field *field)
{
    const sulfur_ui_numeric *number = &field->numeric;
    int64_t value;
    if (!numeric_parse(number, field->text, &value)) {
        return number->value;
    }
    return value < number->minimum ? number->minimum : value > number->maximum ? number->maximum : value;
}

static sulfur_status numeric_commit(sulfur_ui_text_field *field, int steps, bool cancel)
{
    const sulfur_ui_numeric *number = &field->numeric;
    int64_t value = cancel ? number->value : numeric_draft(field) + steps * number->step;
    value = value < number->minimum ? number->minimum : value > number->maximum ? number->maximum : value;
    char text[numeric_capacity];
    numeric_format(number, value, text);
    if (strcmp(text, field->text) != 0) {
        sulfur_status status = replace_range(field, 0, strlen(field->text), text);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return numeric_changed(field, value);
}

static sulfur_status restore_history(sulfur_ui_text_field *field, bool redo)
{
    sulfur_ui_text_history *from = redo ? field->redo : field->undo;
    if (field->config.read_only || from == NULL || from->count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_text_snapshot next = from->items[from->count - 1U];
    if (!respects_limit(next.text, field->config.max_characters)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (field->config.validate != NULL) {
        sulfur_status status = field->config.validate(next.text, field->config.validate_user);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    --from->count;
    sulfur_ui_text_snapshot prior = snapshot(field);
    push_history(redo ? field->undo : field->redo, prior);
    return committed(field, next, 0);
}

static size_t closest_stop(const sulfur_ui_text_field *field, size_t line, double x)
{
    sulfur_ui_text_line range = field->lines[line];
    size_t closest = range.first;
    double distance = INFINITY;
    for (size_t i = range.first; i <= range.last; ++i) {
        double delta = fabs(x - caret_position(field, range, i));
        if (delta <= distance) {
            distance = delta;
            closest = i;
        }
    }
    return closest;
}

static sulfur_status move_caret(sulfur_ui_text_field *field, uint32_t key, bool shift, bool command)
{
    const sulfur_ui_input_bindings *keys = &field->control->context->config.bindings;
    sulfur_ui_style_values style = field_style(field->control);
    sulfur_ui_rect bounds = field_content(field, &style);
    sulfur_status status = arrange_viewport(field, bounds, &style);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    bounds = view_bounds(field, bounds);
    size_t stop = find_stop(field, field->caret);
    size_t line = find_line(field, stop, field->trailing);
    sulfur_ui_text_line range = field->lines[line];
    size_t last = field->stop_count - 1U;
    bool trailing = false;
    bool vertical = key == keys->up || key == keys->down || key == keys->page_up || key == keys->page_down;
    if (vertical) {
        if (!isfinite(field->goal_x)) {
            field->goal_x = line_x(field, bounds, line) + caret_position(field, range, stop);
        }
        bool back = key == keys->up || key == keys->page_up;
        size_t step = key == keys->up || key == keys->down ? 1U
            : (size_t)fmax(1.0, fmin((double)field->line_count, floor(bounds.height / field->line_height)));
        size_t next = back ? line - (step > line ? line : step)
            : line + (step >= field->line_count - line ? field->line_count - line - 1U : step);
        stop = closest_stop(field, next, field->goal_x - line_x(field, bounds, next));
        trailing = stop == field->lines[next].last && next + 1U < field->line_count &&
            field->lines[next + 1U].first == stop;
    } else {
        field->goal_x = NAN;
        bool left = key == keys->left || key == keys->home;
        if (key == keys->home || key == keys->end) {
            stop = left ? (command ? 0U : range.first) : (command ? last : range.last);
            trailing = !left && !command;
        } else if (!shift && field->caret != field->anchor && !command) {
            size_t anchor = find_stop(field, field->anchor);
            stop = left ? (anchor < stop ? anchor : stop) : (anchor > stop ? anchor : stop);
        } else if (command && left) {
            while (stop > 0 && word_break(field->stops[stop - 1U].codepoint)) {
                --stop;
            }
            while (stop > 0 && !word_break(field->stops[stop - 1U].codepoint) &&
                field->stops[stop - 1U].codepoint != '\n') {
                --stop;
            }
            if (stop > 0 && stop == find_stop(field, field->caret)) {
                --stop;
            }
        } else if (command) {
            if (stop < last && field->stops[stop].codepoint == '\n') {
                ++stop;
            }
            while (stop < last && !word_break(field->stops[stop].codepoint) && field->stops[stop].codepoint != '\n') {
                ++stop;
            }
            while (stop < last && word_break(field->stops[stop].codepoint)) {
                ++stop;
            }
        } else {
            size_t next = stop;
            double distance = INFINITY;
            double x = caret_position(field, range, stop);
            for (size_t i = range.first; i <= range.last; ++i) {
                double delta = caret_position(field, range, i) - x;
                if ((left ? delta < 0 : delta > 0) && fabs(delta) < distance) {
                    next = i;
                    distance = fabs(delta);
                }
            }
            if (next != stop) stop = next;
            else if (left && stop == range.first && stop > 0) --stop;
            else if (!left && stop == range.last && stop < last) ++stop;
            trailing = !left && stop == range.last && line + 1U < field->line_count &&
                field->lines[line + 1U].first == stop;
        }
    }
    size_t offset = field->stops[stop].offset;
    return selection_changed(field, shift ? field->anchor : offset, offset, trailing);
}

sulfur_status sulfur_ui_text_field_input(sulfur_ui_text_field *field, const sulfur_input_event *event,
    uint32_t code, bool *handled)
{
    set_edit_context(field, SULFUR_UI_SOURCE_KEYBOARD, event->monotonic_ns);
    size_t begin = field->caret < field->anchor ? field->caret : field->anchor;
    size_t end = field->caret > field->anchor ? field->caret : field->anchor;
    size_t length = strlen(field->text);
    if (event->kind == SULFUR_INPUT_TEXT_PREEDIT || event->kind == SULFUR_INPUT_TEXT_COMMITTED) {
        *handled = true;
        if (field->config.read_only || (event->text_session_id != 0U && event->text_session_id != field->session)) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (event->kind == SULFUR_INPUT_TEXT_PREEDIT) {
            const char *preedit = field->sensitive && event->text != NULL && *event->text != '\0' ? "*" : event->text;
            char *text = preedit == NULL ? NULL : strdup(preedit);
            if (event->text != NULL && text == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            free(field->preedit);
            field->preedit = text;
            field->preedit_caret = event->preedit_caret;
            field->preedit_start = event->preedit_selection_start;
            field->preedit_end = event->preedit_selection_end;
            sulfur_ui_control_redraw(field->control);
            return SULFUR_STATUS_SUCCESS;
        }
        if (field->preedit != NULL) {
            free(field->preedit);
            field->preedit = NULL;
            sulfur_ui_control_redraw(field->control);
        }
        if (event->text != NULL && event->text[0] != '\0' && (unsigned char)event->text[0] < 32U &&
            (!field->config.multiline || (event->text_session_id == 0U && event->text[1] == '\0')) &&
            event->delete_before == 0U && event->delete_after == 0U) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (event->delete_before != 0U) {
            begin = grapheme_floor(field->text, event->delete_before >= begin ? 0U : begin - event->delete_before);
        }
        if (event->delete_after != 0U) {
            end += event->delete_after > length - end ? length - end : event->delete_after;
            size_t floor = grapheme_floor(field->text, end);
            end = floor == end ? end : next_boundary(field->text, floor);
        }
        return replace_range(field, begin, end, event->text);
    }
    if (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_input_bindings *keys = &field->control->context->config.bindings;
    bool shift = (event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0U;
    bool command = (event->modifiers & SULFUR_INPUT_MOD_CONTROL) != 0U;
    if (field->config.numeric != NULL && !field->config.read_only &&
        (field->preedit == NULL || *field->preedit == '\0')) {
        int steps = (code == keys->up) - (code == keys->down) +
            10 * ((code == keys->page_up) - (code == keys->page_down));
        if (steps != 0 || code == keys->escape) {
            *handled = true;
            return numeric_commit(field, steps, code == keys->escape);
        }
        if (code == keys->enter || code == KEY_KPENTER) {
            sulfur_status status = numeric_commit(field, 0, false);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    if (command && code == KEY_A) {
        *handled = true;
        field->goal_x = NAN;
        return selection_changed(field, 0U, length, false);
    }
    if (command && (code == KEY_C || code == KEY_X || code == KEY_V)) {
        *handled = true;
        return event->kind == SULFUR_INPUT_KEY_PRESSED
            ? field_clipboard(field, code, begin, end) : SULFUR_STATUS_SUCCESS;
    }
    if (command && (code == KEY_Z || code == KEY_Y)) {
        *handled = true;
        return restore_history(field, shift || code == KEY_Y);
    }
    if (code == KEY_BACKSPACE || code == KEY_DELETE) {
        *handled = true;
        if (begin == end) {
            if (code == KEY_BACKSPACE && begin > 0) {
                begin = grapheme_floor(field->text, begin - 1U);
            } else if (code == KEY_DELETE) {
                end = next_boundary(field->text, end);
            }
        }
        return replace_range(field, begin, end, NULL);
    }
    if ((code == keys->enter || code == KEY_KPENTER) && field->viewport != NULL) {
        *handled = true;
        if (field->preedit != NULL && *field->preedit != '\0') {
            return SULFUR_STATUS_SUCCESS;
        }
        if (field->config.multiline) {
            return replace_range(field, begin, end, "\n");
        }
        return event->kind == SULFUR_INPUT_KEY_PRESSED
            ? sulfur_ui_queue(field->control->context, field->control, SULFUR_UI_ACTIVATED,
                field->source, field->timestamp) : SULFUR_STATUS_SUCCESS;
    }
    if (code == keys->tab && field->config.multiline && field->config.insert_tab &&
        !shift && !command && !field->config.read_only) {
        *handled = true;
        return replace_range(field, begin, end, "\t");
    }
    if (code == keys->left || code == keys->right || code == keys->home || code == keys->end ||
        (field->config.multiline && (code == keys->up || code == keys->down ||
        code == keys->page_up || code == keys->page_down))) {
        *handled = true;
        return move_caret(field, code, shift, command);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_span(const sulfur_ui_text_field *field, sulfur_graphics_target *target,
    const char *text, size_t length, double x, double y, sulfur_graphics_color color,
    const sulfur_graphics_text_shadow *shadow)
{
    char local[256];
    if (length > (SIZE_MAX - 1U) / 4U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t extra = 0;
    for (size_t i = 0; i < length; ++i) {
        extra += text[i] == '\t' ? 3U : 0U;
    }
    size_t bytes = length + extra + 1U;
    char *span = bytes <= sizeof local ? local : malloc(bytes);
    if (span == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t written = 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] == '\t') {
            memcpy(span + written, "    ", 4U);
            written += 4U;
        } else {
            span[written++] = text[i] == '\n' ? ' ' : text[i];
        }
    }
    span[written] = '\0';
    sulfur_status status = shadow == NULL ? SULFUR_STATUS_SUCCESS :
        sulfur_graphics_draw_text_shadow(target, field->font, span, (float)x, (float)y, (float)field->font_size,
            0, SULFUR_GRAPHICS_TEXT_LEFT, shadow);
    status = status != SULFUR_STATUS_SUCCESS ? status : field->font == NULL
        ? sulfur_graphics_draw_text(target, span, (float)x, (float)y, (float)field->font_size, 0, color)
        : sulfur_graphics_draw_font_text(target, field->font, span, (float)x, (float)y, (float)field->font_size,
            0, SULFUR_GRAPHICS_TEXT_LEFT, color);
    if (span != local) {
        free(span);
    }
    return status;
}

static bool range_color(const sulfur_ui_text_field *field, size_t offset, sulfur_graphics_color *color)
{
    for (size_t i = field->range_count; i > 0U; --i) {
        const sulfur_ui_text_range *range = &field->ranges[i - 1U];
        if (offset >= range->offset && offset - range->offset < range->length) {
            *color = range->color;
            return true;
        }
    }
    return false;
}

static size_t next_range_edge(const sulfur_ui_text_field *field, size_t offset, size_t limit)
{
    for (size_t i = 0U; i < field->range_count; ++i) {
        size_t edges[2] = {field->ranges[i].offset, field->ranges[i].offset + field->ranges[i].length};
        for (size_t j = 0U; j < 2U; ++j) {
            if (edges[j] > offset && edges[j] < limit) limit = edges[j];
        }
    }
    return limit;
}

/* Draws stops first..last of one line, origin_x being where stop 0 would sit, splitting at range edges. */
static sulfur_status draw_colored(const sulfur_ui_text_field *field, sulfur_graphics_target *target,
    size_t first, size_t last, double origin_x, double baseline, sulfur_graphics_color color, float opacity,
    const sulfur_graphics_text_shadow *shadow)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    while (status == SULFUR_STATUS_SUCCESS && first < last) {
        size_t offset = field->stops[first].offset;
        size_t next = last;
        if (field->range_count != 0U) {
            size_t edge = next_range_edge(field, offset, field->stops[last].offset);
            next = find_stop(field, edge);
            if (field->stops[next].offset < edge && next < last) ++next;
            if (next <= first) next = first + 1U;
        }
        sulfur_graphics_color span = color;
        if (range_color(field, offset, &span)) span.alpha *= opacity;
        size_t shown = field->stops[first].display_offset;
        const char *display = field->display == NULL ? field->text : field->display;
        double left = INFINITY;
        for (size_t i = first; i < next; ++i)
            left = fmin(left, fmin(field->stops[i].leading, field->stops[i].trailing));
        status = draw_span(field, target, display + shown, field->stops[next].display_offset - shown,
            origin_x + left, baseline, span, shadow);
        first = next;
    }
    return status;
}

sulfur_status sulfur_ui_text_field_draw(sulfur_ui_text_field *field, sulfur_graphics_target *target,
    sulfur_ui_rect bounds, const sulfur_ui_style_values *values)
{
    sulfur_status status = arrange_viewport(field, bounds, values);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    bounds = view_bounds(field, bounds);
    float clip[4];
    status = sulfur_graphics_get_clip_mapped(target, clip, clip + 1, clip + 2, clip + 3);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    double left = fmax(bounds.x, clip[0]), top = fmax(bounds.y, clip[1]);
    double right = fmin(bounds.x + bounds.width, clip[0] + clip[2]);
    double bottom = fmin(bounds.y + bounds.height, clip[1] + clip[3]);
    if (right <= left || bottom <= top) {
        return SULFUR_STATUS_SUCCESS;
    }
    status = sulfur_graphics_set_clip_mapped(target, (float)left, (float)top, (float)(right - left), (float)(bottom - top));
    sulfur_ui_rect caret = caret_rect(field, bounds, field->reveal);
    field->reveal = field->reveal && (bounds.width <= 0.0 || bounds.height <= 0.0);
    size_t cursor = find_stop(field, field->caret), anchor = find_stop(field, field->anchor);
    size_t first_selected = cursor < anchor ? cursor : anchor;
    size_t last_selected = cursor > anchor ? cursor : anchor;
    bool focused = field->control->focused;
    double scroll_x = field->viewport != NULL ? field->viewport->scroll.x
        : fmax(0.0, caret_position(field, field->lines[0], cursor) + 2.0 - bounds.width);
    double scroll_y = field->viewport != NULL ? field->viewport->scroll.y : 0;
    double y = text_y(field, bounds) - scroll_y;
    sulfur_graphics_color color = values->text, selection = values->focus;
    color.alpha *= (float)values->opacity;
    selection.alpha *= (float)(0.4 * values->opacity);
    sulfur_graphics_text_shadow shadow = values->text_shadow;
    shadow.color.alpha *= (float)values->opacity;
    size_t first_line = (size_t)fmin((double)field->line_count, fmax(0, floor((top - y) / field->line_height)));
    for (size_t line = first_line; status == SULFUR_STATUS_SUCCESS && line < field->line_count; ++line) {
        double line_y = y + line * field->line_height;
        if (line_y >= bottom) {
            break;
        }
        sulfur_ui_text_line range = field->lines[line];
        double x = line_x(field, bounds, line) - scroll_x;
        size_t a = first_selected > range.first ? first_selected : range.first;
        size_t b = last_selected < range.last ? last_selected : range.last;
        bool newline_selected = field->stops[range.last].codepoint == '\n' && field->config.multiline &&
            first_selected <= range.last && last_selected > range.last;
        if (focused && (a < b || newline_selected)) {
            for (size_t k = a; k < b && status == SULFUR_STATUS_SUCCESS; ++k) {
                sulfur_ui_text_stop s = field->stops[k];
                double width = fabs(s.trailing - s.leading);
                if (width > 0)
                    status = sulfur_graphics_fill_rect(target, (float)(x + fmin(s.leading, s.trailing)),
                        (float)line_y, (float)width, (float)field->line_height, selection);
            }
            if (status == SULFUR_STATUS_SUCCESS && newline_selected)
                status = sulfur_graphics_fill_rect(target, (float)(x + caret_position(field, range, range.last)),
                    (float)line_y, (float)(field->font_size * 0.32), (float)field->line_height, selection);
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (range.first != range.last) {
            status = draw_colored(field, target, range.first, range.last,
                x, line_y + field->baseline, color, (float)values->opacity, &shadow);
        } else if (field->text[0] == '\0' && field->placeholder != NULL && field->preedit == NULL) {
            double width = 0;
            size_t length = strlen(field->placeholder);
            status = measure_span(field, field->placeholder, length, true, &width);
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_graphics_color hint = color;
                hint.alpha *= 0.56f;
                status = draw_span(field, target, field->placeholder, length,
                    bounds.x + alignment_offset(field->control->content->horizontal_alignment, bounds.width - width),
                    line_y + field->baseline, hint, &shadow);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && focused && !field->config.read_only) {
        if (field->preedit != NULL && *field->preedit != '\0') {
            double before = 0, after = 0, advance = 0, cursor_x = 0;
            size_t length = strlen(field->preedit);
            size_t begin = field->preedit_start < length ? field->preedit_start : length;
            size_t end = field->preedit_end < length ? field->preedit_end : length;
            size_t cursor_offset = field->preedit_caret < length ? field->preedit_caret : length;
            status = measure_span(field, field->preedit, length, true, &advance);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = measure_span(field, field->preedit, begin, true, &before);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = measure_span(field, field->preedit, end, true, &after);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = measure_span(field, field->preedit, cursor_offset, true, &cursor_x);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_fill_rect(target, (float)caret.x, (float)caret.y,
                    (float)advance, (float)caret.height, values->background);
            }
            if (status == SULFUR_STATUS_SUCCESS && before != after) {
                status = sulfur_graphics_fill_rect(target, (float)(caret.x + fmin(before, after)), (float)caret.y,
                    (float)fabs(after - before), (float)caret.height, selection);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = draw_span(field, target, field->preedit, length, caret.x,
                    caret.y + field->baseline, values->focus, &shadow);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_fill_rect(target, (float)caret.x, (float)(caret.y + caret.height - 1),
                    (float)advance, 1, values->focus);
                caret.x += cursor_x;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_fill_rect(target, (float)caret.x, (float)caret.y, 1, (float)caret.height, color);
        }
    }
    sulfur_status restored = sulfur_graphics_set_clip_mapped(target, clip[0], clip[1], clip[2], clip[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

typedef struct text_field_control {
    sulfur_ui_binary binary;
    sulfur_ui_text_field field;
} text_field_control;

static sulfur_ui_text_field *get_field(const sulfur_ui_control *control)
{
    return &((text_field_control *)control->binary)->field;
}

static double field_preferred_height(const sulfur_ui_text_field *field, const sulfur_ui_style_values *style,
    sulfur_ui_insets padding, double scrollbar)
{
    if (!field->config.multiline) {
        return fmin(INT32_MAX, fmax(style->min_height, field->line_height + padding.top + padding.bottom));
    }
    size_t minimum = field->config.min_lines > 0 ? field->config.min_lines : 1;
    size_t lines = field->line_count < minimum ? minimum : field->line_count;
    if (field->config.max_lines != 0 && lines > field->config.max_lines) {
        lines = field->config.max_lines;
    }
    return fmin(INT32_MAX, field->line_height * lines + padding.top + padding.bottom + scrollbar);
}

static sulfur_status text_field_measure_height(sulfur_ui_control *control, double width, double *height)
{
    sulfur_ui_text_field *field = get_field(control);
    sulfur_ui_style_values style = field_style(control);
    sulfur_ui_insets padding = field_padding(control, &style);
    double inner_width = fmax(0, width - padding.left - padding.right);
    sulfur_status status = layout_text(field, inner_width, &style);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    double bar = field->config.multiline && field->config.wrap == SULFUR_UI_TEXT_WRAP_NONE &&
        field->extent_width + 2 > inner_width ? 13 : 0;
    *height = field_preferred_height(field, &style, padding, bar);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status text_field_measure(const sulfur_ui_control *control, double *width, double *height)
{
    sulfur_ui_text_field *field = get_field(control);
    sulfur_ui_style_values style = field_style(control);
    sulfur_ui_insets padding = field_padding(control, &style);
    double natural = fmin(control->max_width > 0 ? control->max_width : 320,
        field->config.multiline ? 320 : 200);
    *width = fmax(control->min_width, natural);
    if (field->viewport != NULL && field->viewport->layout_outer.width > 0 &&
        field->text_revision == field->control->context->text_revision &&
        field->dirty_at == SIZE_MAX && field->font_size == style.font_size) {
        *height = field_preferred_height(field, &style, padding, 0);
        return SULFUR_STATUS_SUCCESS;
    }
    return text_field_measure_height(field->control, *width, height);
}

static void text_field_bounds_changed(sulfur_ui_control *control)
{
    sulfur_ui_text_field *field = get_field(control);
    field->reveal = control->focused;
    update_session(field);
}

static void numeric_stop(sulfur_ui_text_field *field)
{
    sulfur_ui_numeric *number = &field->numeric;
    if (number->repeat != 0) {
        (void)sulfur_event_loop_cancel_timer(field->control->context->config.loop, number->repeat);
        number->repeat = 0;
    }
    if (number->pressed != 0) {
        number->pressed = 0;
        number->armed = false;
        sulfur_ui_control_redraw(field->control);
    }
}

static void numeric_repeat(void *user)
{
    sulfur_ui_text_field *field = user;
    sulfur_ui_context *context = field->control->context;
    if (!field->numeric.armed || context->capture != field->control) {
        return;
    }
    ++context->operation_depth;
    set_edit_context(field, context->capture_source, sulfur_event_loop_now_nanoseconds(context->config.loop));
    context->last_error = numeric_commit(field, field->numeric.pressed, false);
    if (context->last_error != SULFUR_STATUS_SUCCESS) {
        numeric_stop(field);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

static int stepper_hit(const sulfur_ui_control *control, double x, double y)
{
    sulfur_ui_rect b = stepper_bounds(control);
    if (x < b.x || x >= b.x + b.width || y < b.y || y >= b.y + b.height) {
        return 0;
    }
    return y < b.y + b.height / 2 ? 1 : -1;
}

static sulfur_status numeric_press(sulfur_ui_text_field *field, const sulfur_ui_interaction *event, int step)
{
    sulfur_ui_numeric *number = &field->numeric;
    if (event->kind == SULFUR_UI_INTERACTION_MOVE) {
        number->armed = step == number->pressed;
        sulfur_ui_control_redraw(field->control);
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind != SULFUR_UI_INTERACTION_BEGIN) {
        numeric_stop(field);
        return SULFUR_STATUS_SUCCESS;
    }
    number->pressed = step;
    number->armed = true;
    set_edit_context(field, event->source, event->timestamp);
    sulfur_status status = numeric_commit(field, step, false);
    sulfur_event_loop *loop = field->control->context->config.loop;
    if (status == SULFUR_STATUS_SUCCESS && loop != NULL) {
        status = sulfur_event_loop_every(loop, UINT64_C(80000000), numeric_repeat, field, &number->repeat);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_loop_reschedule_timer(loop, number->repeat, UINT64_C(400000000));
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        numeric_stop(field);
    }
    sulfur_ui_control_redraw(field->control);
    return status;
}

static sulfur_status text_field_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    sulfur_ui_text_field *field = get_field(control);
    if (field->config.numeric != NULL && !field->config.read_only) {
        int step = stepper_hit(control, interaction->x, interaction->y);
        if (field->numeric.pressed != 0 || (interaction->kind == SULFUR_UI_INTERACTION_BEGIN && step != 0)) {
            *handled = true;
            return numeric_press(field, interaction, step);
        }
    }
    if (interaction->kind == SULFUR_UI_INTERACTION_CANCEL ||
        interaction->kind == SULFUR_UI_INTERACTION_CONTACT_CANCEL) {
        field->dragging = false;
        *handled = true;
        return SULFUR_STATUS_SUCCESS;
    }
    bool begin = interaction->kind == SULFUR_UI_INTERACTION_BEGIN;
    if (!begin && !field->dragging) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_style_values style = field_style(control);
    sulfur_ui_rect bounds = field_content(field, &style);
    sulfur_status status = arrange_viewport(field, bounds, &style);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    bounds = view_bounds(field, bounds);
    double y = interaction->y + field->viewport->scroll.y - text_y(field, bounds);
    size_t line = (size_t)fmax(0, fmin((double)(field->line_count - 1U), floor(y / field->line_height)));
    double x = interaction->x + field->viewport->scroll.x - line_x(field, bounds, line);
    size_t stop = closest_stop(field, line, x);
    size_t offset = field->stops[stop].offset;
    bool extend = !begin || control->context->shift_down;
    field->dragging = interaction->kind != SULFUR_UI_INTERACTION_RELEASE;
    field->goal_x = NAN;
    set_edit_context(field, interaction->source, interaction->timestamp);
    *handled = true;
    return selection_changed(field, extend ? field->anchor : offset, offset, stop == field->lines[line].last);
}

static sulfur_status text_field_route(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_text_field *field = get_field(control);
    if (event->kind == SULFUR_INPUT_SCROLLED && isfinite(event->value)) {
        sulfur_ui_style_values style = field_style(control);
        sulfur_status status = arrange_viewport(field, field_content(field, &style), &style);
        if (status == SULFUR_STATUS_SUCCESS) {
            bool vertical = event->control_index == 0 && field->viewport->scroll.max_y > 0;
            double delta = event->value * field->line_height * 1.5;
            *handled = sulfur_pane_scroll_by(field->viewport, vertical, delta) != delta;
            if (*handled) {
                sulfur_ui_control_redraw(control);
            }
        }
        return status;
    }
    return source == SULFUR_UI_SOURCE_KEYBOARD
        ? sulfur_ui_text_field_input(field, event, code, handled) : SULFUR_STATUS_SUCCESS;
}

static void text_field_on_focus(sulfur_ui_control *control, bool focused)
{
    sulfur_ui_text_field *field = get_field(control);
    if (!control->destroying && field->config.numeric != NULL && !field->config.read_only) {
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (!focused) {
            status = numeric_commit(field, 0, false);
        } else if (control->focus_visible) {
            set_edit_context(field, SULFUR_UI_SOURCE_KEYBOARD, 0);
            status = selection_changed(field, 0, strlen(field->text), false);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            control->context->last_error = status;
        }
    }
    field->reveal = focused;
    sulfur_ui_text_field_focus(field, focused);
}

static void text_field_hidden(sulfur_ui_control *control)
{
    sulfur_ui_text_field *field = get_field(control);
    numeric_stop(field);
    if (field->session != 0U) {
        sulfur_ui_text_field_focus(field, false);
    }
}

static sulfur_status draw_stepper(sulfur_ui_text_field *field, sulfur_graphics_target *target,
    double scale, const sulfur_ui_style_values *style)
{
    sulfur_ui_control *control = field->control;
    sulfur_ui_rect b = stepper_bounds(control);
    if (b.width < 10 || b.height < 10) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_color line = style->border;
    line.alpha *= (float)style->opacity;
    double divider = control->context->rtl ? b.x + b.width - 1 : b.x;
    sulfur_status status = sulfur_graphics_fill_rect(target, divider, b.y + 2, 1, b.height - 4, line);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, b.x + 1, b.y + b.height / 2, b.width - 3, 1, line);
    }
    int64_t draft = numeric_draft(field);
    int hover = control->context->hovered == control ? stepper_hit(control,
        control->context->pointer_x - control->context->config.origin_x,
        control->context->pointer_y - control->context->config.origin_y) : 0;
    b.height /= 2;
    for (int step = 1; step >= -1 && status == SULFUR_STATUS_SUCCESS; step -= 2) {
        bool pressed = field->numeric.armed && field->numeric.pressed == step;
        sulfur_ui_visual visual = sulfur_ui_control_visual(control, pressed, false);
        visual.hovered = step == hover;
        visual.enabled = visual.enabled && !field->config.read_only &&
            (step > 0 ? draft < field->numeric.maximum : draft > field->numeric.minimum);
        if (visual.enabled && (pressed || visual.hovered)) {
            sulfur_graphics_color tint = style->focus;
            tint.alpha *= pressed ? 0.38f : 0.18f;
            status = sulfur_graphics_fill_rounded_rect(target, b.x + 2, b.y + 2,
                b.width - 4, b.height - 4, fmin(3, (b.height - 4) / 2), tint);
        }
        bool drawn = false;
        double opacity = style->opacity * (visual.enabled ? 1 : 0.4);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_artwork_draw(control->binary,
                step > 0 ? SULFUR_UI_ARTWORK_INCREMENT : SULFUR_UI_ARTWORK_DECREMENT,
                &visual, b, target, scale, opacity, &drawn);
        }
        if (status == SULFUR_STATUS_SUCCESS && !drawn) {
            sulfur_graphics_color color = style->text;
            color.alpha *= (float)opacity;
            double size = fmin(12, fmin(b.width, b.height));
            status = sulfur_ui_draw_disclosure(target, (sulfur_ui_rect){
                b.x + (b.width - size) / 2, b.y + (b.height - size) / 2, size, size}, -step, color);
        }
        b.y += b.height;
    }
    return status;
}

static void text_field_pointer_moved(sulfur_ui_control *control, double x, double y)
{
    (void)x;
    (void)y;
    if (get_field(control)->config.numeric != NULL) {
        sulfur_ui_control_redraw(control);
    }
}

static void text_field_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_numeric_configuration *number = get_field(control)->config.numeric;
    if (number != NULL) {
        info->role = SULFUR_UI_ROLE_SPIN_BUTTON;
        info->has_numeric_value = true;
        info->minimum_value = number->minimum;
        info->maximum_value = number->maximum;
        info->current_value = number->value;
        info->step_size = number->step;
        info->vertical = true;
    }
}

static sulfur_status text_field_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_text_field *field = get_field(control);
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, false, false);
    sulfur_ui_style_values values = field_style(control);
    bool drawn;
    sulfur_ui_rect bounds = control->bounds;
    sulfur_status status = sulfur_ui_artwork_draw(control->binary, SULFUR_UI_ARTWORK_BACKGROUND,
        &visual, bounds, target, scale, values.opacity, &drawn);
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        status = sulfur_ui_indicator_draw_surface(bounds, values.radius, 1.0, &values, target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_text_field_draw(field, target, field_content(field, &values), &values);
    }
    if (status == SULFUR_STATUS_SUCCESS && field->config.numeric != NULL) {
        status = draw_stepper(field, target, scale, &values);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(control->binary, SULFUR_UI_ARTWORK_OVERLAY,
            &visual, bounds, target, scale, values.opacity, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && visual.focus_visible) {
        status = sulfur_ui_artwork_draw(control->binary, SULFUR_UI_ARTWORK_FOCUS,
            &visual, bounds, target, scale, values.opacity, &drawn);
        if (status == SULFUR_STATUS_SUCCESS && !drawn && values.focus_width > 0 && bounds.width > 2 && bounds.height > 2) {
            status = sulfur_ui_draw_focus_ring(target, bounds, values.radius,
                values.focus_width, SULFUR_UI_CORNERS_ALL, values.focus);
        }
    }
    return status;
}

static void destroy_text_field(sulfur_ui_control *control)
{
    numeric_stop(get_field(control));
    sulfur_ui_text_field_release(get_field(control));
    sulfur_ui_binary_destroy(control);
}

static sulfur_status text_field_set_content(sulfur_ui_control *control, const char *text)
{
    return sulfur_ui_text_field_set_text(get_field(control), text);
}

sulfur_status sulfur_ui_text_field_set_ranges(sulfur_ui_text_field *field,
    const sulfur_ui_text_range *ranges, size_t count)
{
    if (field == NULL || (ranges == NULL && count != 0U) || count > SIZE_MAX / sizeof *ranges) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < count; ++i) {
        sulfur_graphics_color c = ranges[i].color;
        if (ranges[i].length > SIZE_MAX - ranges[i].offset ||
            !(c.red >= 0.0f && c.red <= 1.0f) || !(c.green >= 0.0f && c.green <= 1.0f) ||
            !(c.blue >= 0.0f && c.blue <= 1.0f) || !(c.alpha >= 0.0f && c.alpha <= 1.0f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_ui_text_range *copy = NULL;
    if (count != 0U) {
        copy = malloc(count * sizeof *copy);
        if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(copy, ranges, count * sizeof *copy);
    }
    free(field->ranges);
    field->ranges = copy;
    field->range_count = count;
    sulfur_ui_control_redraw(field->control);
    return SULFUR_STATUS_SUCCESS;
}

size_t sulfur_ui_text_field_range_count(const sulfur_ui_text_field *field)
{
    return field == NULL ? 0U : field->range_count;
}

sulfur_status sulfur_ui_text_field_get_range(const sulfur_ui_text_field *field, size_t index,
    sulfur_ui_text_range *range)
{
    if (field == NULL || range == NULL || index >= field->range_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    *range = field->ranges[index];
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_ui_control_ops text_field_ops = {
    .destroy = destroy_text_field, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = text_field_measure, .height_for_width = text_field_measure_height,
    .bounds_changed = text_field_bounds_changed, .set_text = text_field_set_content,
    .render = text_field_render, .input = text_field_route,
    .accessibility = text_field_accessibility, .pointer_moved = text_field_pointer_moved,
    .interact = text_field_interact, .focus_changed = text_field_on_focus, .hidden = text_field_hidden,
};

static sulfur_ui_scrollbar_configuration text_bar_config(bool visible)
{
    return (sulfur_ui_scrollbar_configuration){.visibility = visible ? SULFUR_UI_SCROLLBAR_AUTO : SULFUR_UI_SCROLLBAR_HIDDEN,
        .thickness = 13, .minimum_thumb = 16, .thumb_inset = 2, .step = 26};
}

sulfur_status sulfur_ui_text_field_create(sulfur_ui_context *context, sulfur_ui_text_field **field)
{
    if (context == NULL || field == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *field = NULL;
    text_field_control *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_binary_init(context, &created->binary, &text_field_ops,
        SULFUR_UI_ROLE_TEXT_FIELD, (sulfur_ui_indicator){0},
        (1U << SULFUR_UI_ARTWORK_INCREMENT) | (1U << SULFUR_UI_ARTWORK_DECREMENT));
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        --context->operation_depth;
        return status;
    }
    created->binary.style.states[SULFUR_UI_VISUAL_NORMAL].fields &= ~SULFUR_UI_STYLE_MIN_SIZE;
    sulfur_ui_text_field *edit = &created->field;
    edit->control = &created->binary.control;
    edit->control->content->horizontal_alignment = SULFUR_UI_ALIGN_START;
    edit->control->content->vertical_alignment = SULFUR_UI_ALIGN_CENTER;
    edit->goal_x = NAN;
    edit->text = strdup("");
    status = edit->text == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : sulfur_pane_create_detached(&edit->viewport);
    sulfur_ui_scrollbar_configuration bar = text_bar_config(false);
    for (unsigned i = 0; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_scrollbar **slot = i == 0U ? &edit->horizontal_bar : &edit->vertical_bar;
        status = sulfur_ui_scrollbar_create(context, edit->viewport, i != 0U, &bar, slot);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_ui_control *control = sulfur_ui_scrollbar_control(*slot);
            control->viewport_owner = edit->control;
            control->focusable = false;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(edit->control, (sulfur_ui_rect){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *field = edit;
    } else {
        sulfur_ui_control_destroy(edit->control);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

void sulfur_ui_text_field_destroy(sulfur_ui_text_field *field)
{
    if (field != NULL) {
        sulfur_ui_control_destroy(field->control);
    }
}

sulfur_ui_control *sulfur_ui_text_field_control(sulfur_ui_text_field *field)
{
    return field == NULL ? NULL : field->control;
}

sulfur_status sulfur_ui_text_field_configure(sulfur_ui_text_field *field, const sulfur_ui_text_field_configuration *config)
{
    if (field == NULL || config == NULL || config->wrap < SULFUR_UI_TEXT_WRAP_WORD ||
        config->wrap > SULFUR_UI_TEXT_WRAP_NONE || (config->max_lines > 0 && config->min_lines > config->max_lines) ||
        !isfinite(config->line_height) || config->line_height < 0.0 || config->line_height > INT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool formatted = config->password || config->digit_format != NULL;
    if (formatted && (config->multiline || config->numeric != NULL ||
        (config->password && config->digit_format != NULL))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t slots = 0;
    if (config->digit_format != NULL) {
        const char *pattern = config->digit_format;
        for (size_t i = 0; pattern[i] != '\0'; ++i) {
            if (digit_slot(pattern[i])) {
                ++slots;
            } else if (strchr(" ()-+./", pattern[i]) == NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (slots == 0 || !digit_slot(pattern[strlen(pattern) - 1]) ||
            field->text[strspn(field->text, "0123456789")] != '\0') {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (strlen(field->text) > slots) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    sulfur_ui_numeric numeric = {0};
    char *initial = NULL;
    if (config->numeric != NULL) {
        sulfur_status status = numeric_prepare(config, &numeric, &initial);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    } else if (!respects_limit(field->text, config->max_characters)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char *placeholder = config->placeholder == NULL ? NULL : strdup(config->placeholder);
    if (config->placeholder != NULL && placeholder == NULL) {
        free(initial);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    char *pattern = config->digit_format != NULL ? strdup(config->digit_format) : NULL;
    if (config->digit_format != NULL && pattern == NULL) {
        free(placeholder);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_context *context = field->control->context;
    ++context->operation_depth;
    sulfur_ui_scrollbar_configuration bar = text_bar_config(config->multiline);
    sulfur_status status = sulfur_ui_scrollbar_configure(field->vertical_bar, &bar);
    if (status == SULFUR_STATUS_SUCCESS) {
        bar = text_bar_config(config->multiline && config->wrap == SULFUR_UI_TEXT_WRAP_NONE);
        status = sulfur_ui_scrollbar_configure(field->horizontal_bar, &bar);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        bool change_mode = formatted || field->config.password || field->digit_format != NULL ||
            config->numeric != NULL || field->config.numeric != NULL;
        if ((config->read_only != field->config.read_only || change_mode) && field->control->focused) {
            sulfur_ui_text_field_focus(field, false);
        }
        numeric_stop(field);
        if (change_mode) {
            clear_history(field->undo);
            clear_history(field->redo);
            free(field->display);
            field->display = NULL;
            field->display_capacity = 0;
            field->dirty_at = 0;
        }
        free(field->digit_format);
        field->digit_format = pattern;
        field->digit_count = slots;
        field->sensitive = config->password || (pattern != NULL && strchr(pattern, '*') != NULL);
        if (initial != NULL) {
            field->range_count = 0;
            free(field->text);
            field->text = initial;
            field->caret = field->anchor = strlen(initial);
            field->dirty_at = 0;
        }
        free(field->placeholder);
        field->placeholder = placeholder;
        field->numeric = numeric;
        field->config = *config;
        field->config.numeric = initial != NULL ? &field->numeric.config : NULL;
        field->config.digit_format = pattern;
        field->config.placeholder = field->placeholder;
        field->goal_x = NAN;
        field->reveal = field->control->focused;
        field->viewport_geometry_valid = false;
        if (field->control->focused && field->session == 0U && !config->read_only) {
            sulfur_ui_text_field_focus(field, true);
        } else {
            update_session(field);
        }
        sulfur_ui_control_invalidate(field->control);
    } else {
        free(initial);
        free(pattern);
        free(placeholder);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

static sulfur_status field_set_programmatic(sulfur_ui_text_field *field, const char *text, int64_t value)
{
    char formatted[numeric_capacity];
    if (field->config.numeric != NULL) {
        numeric_format(&field->numeric, value, formatted);
        text = formatted;
    }
    sulfur_ui_context *context = field->control->context;
    ++context->operation_depth;
    bool changed = false;
    size_t prior_caret = field->caret, prior_anchor = field->anchor;
    sulfur_status status = assign_text(field, text, false, &changed);
    if (status == SULFUR_STATUS_SUCCESS && field->config.numeric != NULL) {
        set_edit_context(field, SULFUR_UI_SOURCE_PROGRAMMATIC, 0);
        status = numeric_changed(field, value);
    }
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        status = sulfur_ui_queue(context, field->control, SULFUR_UI_TEXT_CHANGED, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    }
    if (status == SULFUR_STATUS_SUCCESS && (prior_caret != field->caret || prior_anchor != field->anchor)) {
        status = sulfur_ui_queue(context, field->control, SULFUR_UI_TEXT_SELECTION_CHANGED,
            SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_text_field_set_text(sulfur_ui_text_field *field, const char *text)
{
    if (field == NULL || text == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    int64_t value = 0;
    if (field->config.numeric != NULL) {
        if (!numeric_parse(&field->numeric, text, &value)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (value < field->numeric.minimum || value > field->numeric.maximum) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    return field_set_programmatic(field, text, value);
}

sulfur_status sulfur_ui_text_field_get_value(const sulfur_ui_text_field *field, double *value)
{
    if (field == NULL || field->config.numeric == NULL || value == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = field->numeric.config.value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_text_field_set_value(sulfur_ui_text_field *field, double value)
{
    if (field == NULL || field->config.numeric == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    int64_t ticks;
    if (!numeric_ticks(value, field->numeric.scale, &ticks) ||
        ticks < field->numeric.minimum || ticks > field->numeric.maximum) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return field_set_programmatic(field, NULL, ticks);
}

const char *sulfur_ui_text_field_text(const sulfur_ui_text_field *field)
{
    return field == NULL ? NULL : field->text;
}

const char *sulfur_ui_text_field_display_text(const sulfur_ui_text_field *field)
{
    if (field == NULL) {
        return NULL;
    }
    if (field->config.password || field->digit_format != NULL) {
        return field->dirty_at == SIZE_MAX ? field->display : NULL;
    }
    return field->text;
}

sulfur_status sulfur_ui_text_field_set_selection(sulfur_ui_text_field *field, size_t anchor, size_t caret)
{
    if (field == NULL || anchor > strlen(field->text) || caret > strlen(field->text) ||
        grapheme_floor(field->text, anchor) != anchor || grapheme_floor(field->text, caret) != caret) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = field->control->context;
    ++context->operation_depth;
    field->goal_x = NAN;
    set_edit_context(field, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    sulfur_status status = selection_changed(field, anchor, caret, false);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_text_field_get_selection(const sulfur_ui_text_field *field, size_t *anchor, size_t *caret)
{
    if (field == NULL || anchor == NULL || caret == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *anchor = field->anchor;
    *caret = field->caret;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_pane *sulfur_ui_text_field_viewport(const sulfur_ui_text_field *field)
{
    return field == NULL ? NULL : field->viewport;
}
