load("@rules_cc//cc:cc_binary.bzl", "cc_binary")
load("@rules_cc//cc:cc_static_library.bzl", "cc_static_library")
load("@rules_cc//cc/common:cc_common.bzl", "cc_common")
load("@rules_cc//cc/common:cc_info.bzl", "CcInfo")
load("@sulfur_release//:release.bzl", "SULFUR_RELEASE_MAJOR", "SULFUR_RELEASE_VERSION")
load("//:src/distribution/libraries.bzl", "SDK_LIBRARIES")

_LINUX_X86_64 = ["@platforms//os:linux", "@platforms//cpu:x86_64"]
_X86_64 = ["@platforms//cpu:x86_64"]

# Static archives build for Linux and Windows. These libraries and owners need Linux services
# (PipeWire, isolated workers, WAMR and Java), so the Windows SDK leaves them out.
WINDOWS_UNSUPPORTED = ["audio-pipewire", "embed-webassembly", "embed-java"]
_LINUX_ONLY_OWNERS = [":sulfur_sandbox"]

def _platform_owners(owners):
    windows = [owner for owner in owners if owner not in _LINUX_ONLY_OWNERS]
    if windows == owners:
        return owners
    return select({"@platforms//os:windows": windows, "//conditions:default": owners})
_RUNTIME = {
    "embed-java": ["@temurin_embed//:lib/server/libjvm.so"],
    "embed-python": select({
        ":sulfur_python_free_threaded": ["@cpython_embed_free_threaded//:lib/libpython3.15t.so.1.0"],
        "//conditions:default": ["@cpython_embed//:lib/libpython3.15.so.1.0"],
    }),
}
_COMPANIONS = ["audio-pipewire"]
_WORKERS = {
    "embed-javascript": [],
    "embed-python": ["SULFUR_SANDBOX_PYTHON"],
    "embed-webassembly": ["SULFUR_SANDBOX_WEBASSEMBLY"],
    "embed-java": ["SULFUR_SANDBOX_JAVA"],
}

def _archive_inputs_impl(ctx):
    inputs = depset(
        transitive = [dep[CcInfo].linking_context.linker_inputs for dep in ctx.attr.deps],
        order = "topological",
    ).to_list()
    owners = {dep.label: True for dep in ctx.attr.deps}
    owned = [entry for entry in inputs if entry.owner in owners]
    retained = {entry.owner: True for entry in owned}
    missing = [owner for owner in owners if owner not in retained]
    if missing:
        fail("SDK archive owners lack linker inputs: %s" % missing)
    return [CcInfo(linking_context = cc_common.create_linking_context(
        linker_inputs = depset(owned, order = "topological"),
    ))]

archive_inputs = rule(
    implementation = _archive_inputs_impl,
    attrs = {"deps": attr.label_list(providers = [CcInfo])},
)

def _archive(stem, owners, tags = [], linux_only = False):
    compatible = _LINUX_X86_64 if linux_only else _X86_64
    archive_inputs(name = stem + "_objects", deps = _platform_owners(owners), target_compatible_with = compatible, tags = tags)
    cc_static_library(
        name = stem,
        deps = [":" + stem + "_objects"],
        tags = tags,
        target_compatible_with = compatible,
    )

def _shared(stem, archive, shared_deps, system_deps, runtime = [], tags = []):
    directory, _, basename = stem.rpartition("/")
    shared = (directory + "/" if directory else "") + "lib%s.so.%s" % (basename, SULFUR_RELEASE_VERSION)
    cc_binary(
        name = shared,
        linkshared = True,
        linkstatic = True,
        additional_linker_inputs = [archive, ":sdk_exports"] + shared_deps + runtime,
        linkopts = [
            "-Wl,-soname,lib%s.so.%s" % (stem.split("/")[-1], SULFUR_RELEASE_MAJOR),
            "-Wl,-z,defs",
            "-Wl,--undefined-version",
            "-Wl,--version-script,$(location :sdk_exports)",
            "-Wl,--whole-archive,$(location %s),--no-whole-archive" % archive,
        ] + ["$(location %s)" % dep for dep in shared_deps] + ["$(locations %s)" % dep for dep in runtime] +
             ["-Wl,-rpath,$$ORIGIN"] + system_deps,
        target_compatible_with = _LINUX_X86_64,
        tags = tags,
    )
    return ":" + shared

def _shared_label(key):
    return ":libsulfur-%s.so.%s" % (key, SULFUR_RELEASE_VERSION)

def sdk_libraries():
    monolithic_owners = []
    monolithic_linkopts = []
    for key, spec in SDK_LIBRARIES.items():
        stem = "sulfur-" + key
        optional = spec.get("optional", False)
        tags = ["manual"] if optional else []
        _archive(stem, spec["owners"], tags, linux_only = key in WINDOWS_UNSUPPORTED)
        runtime = [":sdk_" + key + "_runtime_link"] if key in _RUNTIME else []
        if key == "network-webtransport":
            runtime = ["@sulfur_webtransport_openssl//:libcrypto.so.3"]
        shared = _shared(stem, ":" + stem, [_shared_label(dep) for dep in spec["requires"]],
                         spec["linkopts"], runtime, tags)
        native.alias(name = "libsulfur_" + key.replace("-", "_") + "_shared", actual = shared, tags = tags)
        if optional:
            companions = [":monolithic/libsulfur-" + dep + ".so." + SULFUR_RELEASE_VERSION
                          for dep in spec["requires"] if SDK_LIBRARIES[dep].get("optional", False)]
            _shared("monolithic/" + stem, ":" + stem, [":libsulfur.so." + SULFUR_RELEASE_VERSION] + companions,
                    spec["linkopts"], runtime, tags)
        elif key not in _WORKERS and key not in _COMPANIONS:
            monolithic_owners.extend(spec["owners"])
            monolithic_linkopts.extend(spec["linkopts"])

    _archive("sulfur-sdk-monolithic", monolithic_owners)
    _shared("sulfur", ":sulfur-sdk-monolithic", [], depset(monolithic_linkopts).to_list())
    for key in _COMPANIONS:
        stem = "sulfur-" + key
        _shared("monolithic/" + stem, ":" + stem, [":libsulfur.so." + SULFUR_RELEASE_VERSION],
                SDK_LIBRARIES[key]["linkopts"])
    for key, local_defines in _WORKERS.items():
        stem = "sulfur-" + key
        runtime = [":sdk_" + key + "_runtime_link"] if key in _RUNTIME else []
        spec = SDK_LIBRARIES[key]
        _shared("monolithic/" + stem, ":" + stem, [":libsulfur.so." + SULFUR_RELEASE_VERSION],
                spec["linkopts"], runtime)
        worker_archives = [":" + stem, ":sulfur-embed", ":sulfur-network", ":sulfur-core"]
        cc_binary(
            name = "sdk_" + key + "_worker",
            srcs = ["src/embed/sandbox_worker.c"],
            deps = [":sdk_worker_headers"],
            additional_linker_inputs = worker_archives + runtime,
            local_defines = local_defines,
            copts = ["-std=c23", "-Wall", "-Wextra", "-Wpedantic", "-Werror"],
            linkopts = ["$(location %s)" % dep for dep in worker_archives] +
                       ["$(locations %s)" % dep for dep in runtime] +
                       spec["linkopts"] + SDK_LIBRARIES["embed"]["linkopts"] + SDK_LIBRARIES["network"]["linkopts"],
            target_compatible_with = _LINUX_X86_64,
        )

    for key, srcs in _RUNTIME.items():
        native.filegroup(name = "sdk_" + key + "_runtime_link", srcs = srcs)
