import re
import sys
from pathlib import Path

defaults, header, source = map(Path, sys.argv[1:4])
flags = dict(re.findall(
    r"set_aom_(?:config|detect)_var\(\s*(\w+)\s+(\d+)\b",
    defaults.read_text(),
))
flags.update(
    HAVE_PTHREAD_H=1,
    HAVE_UNISTD_H=1,
    CONFIG_GCC=1,
    CONFIG_LIBYUV=0,
    CONFIG_OS_SUPPORT=1,
    CONFIG_PIC=1,
    CONFIG_RUNTIME_CPU_DETECT=0,
    CONFIG_SVT_AV1=0,
    CONFIG_WEBM_IO=0,
    CONFIG_SIZE_LIMIT=1,
    DECODE_WIDTH_LIMIT=8192,
    DECODE_HEIGHT_LIMIT=8192,
)
if sys.argv[4] == "windows":
    flags.update(HAVE_PTHREAD_H=0, HAVE_UNISTD_H=0, CONFIG_GCC=0, CONFIG_MSVS=1)
header.write_text(
    "#ifndef AOM_CONFIG_H_\n#define AOM_CONFIG_H_\n"
    + "".join(f"#define {key} {value}\n" for key, value in sorted(flags.items()))
    + "#endif\n"
)
source.write_text(
    '#include "aom/aom_codec.h"\n'
    'const char *aom_codec_build_config(void) { return "Sulfur Bazel generic"; }\n'
)
