def _libdecor_headers(repository_ctx):
    flags = repository_ctx.execute(["pkg-config", "--cflags-only-I", "libdecor-0"])
    if flags.return_code != 0:
        fail("The libdecor-0 development headers are required to build Sulfur Windowing: " + flags.stderr.strip())
    found = False
    for flag in flags.stdout.strip().split(" "):
        if flag.startswith("-I"):
            header = repository_ctx.path(flag[2:]).get_child("libdecor.h")
            if header.exists:
                repository_ctx.symlink(header, "include/libdecor.h")
                found = True
                break
    if not found:
        fail("pkg-config did not locate libdecor.h")
    repository_ctx.file("BUILD.bazel", """
load("@rules_cc//cc:cc_library.bzl", "cc_library")
cc_library(
    name = "headers",
    hdrs = ["include/libdecor.h"],
    includes = ["include"],
    visibility = ["//visibility:public"],
)
""")

libdecor_headers = repository_rule(
    implementation = _libdecor_headers,
    environ = ["PATH", "PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR", "PKG_CONFIG_SYSROOT_DIR"],
    local = True,
    configure = True,
)
