def _pkg_config(ctx, *arguments):
    result = ctx.execute(["pkg-config"] + list(arguments) + [ctx.attr.module])
    if result.return_code != 0:
        fail("pkg-config could not find %s; install the PipeWire development package: %s" % (ctx.attr.module, result.stderr))
    return result.stdout.strip()

def _system_pipewire_impl(ctx):
    includes = []
    for flag in _pkg_config(ctx, "--cflags-only-I").split(" "):
        if flag.startswith("-I"):
            name = "include/%d" % len(includes)
            ctx.symlink(flag[2:], name)
            includes.append(name)
    ctx.file("BUILD.bazel", """
load("@rules_cc//cc:cc_library.bzl", "cc_library")

cc_library(
    name = "libpipewire",
    hdrs = glob([{globs}]),
    includes = {includes},
    linkopts = {linkopts},
    visibility = ["//visibility:public"],
)
""".format(
        globs = ", ".join(['"%s/**/*.h"' % name for name in includes]),
        includes = repr(includes),
        linkopts = repr(_pkg_config(ctx, "--libs").split(" ")),
    ))

system_pipewire = repository_rule(
    implementation = _system_pipewire_impl,
    attrs = {"module": attr.string(default = "libpipewire-0.3")},
    environ = ["PKG_CONFIG_PATH"],
    local = True,
)
