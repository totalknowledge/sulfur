def _release_impl(ctx):
    version = ctx.read(ctx.attr.module).split('version = "')[1].split('"')[0]
    parts = version.split(".")
    if len(parts) not in (3, 4) or (len(parts) == 4 and not parts[3].isdigit()):
        fail("release version must be major.YY.MMDD or major.YY.MMDD.patch: " + version)
    major, year, date = parts[0], parts[1], parts[2]
    ctx.file("release.bzl", 'SULFUR_RELEASE_VERSION = "%s"\nSULFUR_RELEASE_MAJOR = "%s"\n' % (version, major))
    ctx.file("include/sulfur/version_values.h", """#ifndef SULFUR_VERSION_VALUES_H
#define SULFUR_VERSION_VALUES_H

#define SULFUR_VERSION_MAJOR %d
#define SULFUR_VERSION_YEAR %d
#define SULFUR_VERSION_MONTH %d
#define SULFUR_VERSION_DAY %d
#define SULFUR_VERSION_STRING "%s"

#endif
""" % (int(major), int(year), int(date[:2]), int(date[2:]), version))
    ctx.file("BUILD.bazel", """
load("@rules_cc//cc:cc_library.bzl", "cc_library")

exports_files(["release.bzl", "include/sulfur/version_values.h"])

cc_library(
    name = "version_values",
    hdrs = ["include/sulfur/version_values.h"],
    strip_include_prefix = "include",
    visibility = ["//visibility:public"],
)
""")

release_configuration = repository_rule(
    implementation = _release_impl,
    attrs = {"module": attr.label(mandatory = True, allow_single_file = True)},
)
