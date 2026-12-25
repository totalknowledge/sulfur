_PYTHON = "@rules_python//python:toolchain_type"

_VALIDATE = """import shutil, subprocess, sys
validator, environment, shader, output = sys.argv[1:]
subprocess.run([validator, "--target-env", environment, shader], check=True)
shutil.copyfile(shader, output)
"""

_EMBED = r"""from pathlib import Path
import sys

source, output, symbol, prefix = sys.argv[1:]
data = Path(source).read_bytes()
rows = [
    "    " + ", ".join(f"0x{byte:02x}" for byte in data[start:start + 12]) + ","
    for start in range(0, len(data), 12)
]
header = f"{prefix}static const unsigned char {symbol}[] = {{\n"
Path(output).write_bytes((header + "\n".join(rows) + "\n};\n").encode("ascii"))
"""

def _run_python(ctx, code, arguments, inputs, output, mnemonic):
    runtime = ctx.toolchains[_PYTHON].py3_runtime
    executable = runtime.interpreter if runtime.interpreter else runtime.interpreter_path
    ctx.actions.run(
        executable = executable,
        inputs = depset(inputs, transitive = [runtime.files] if runtime.files else []),
        outputs = [output],
        arguments = ["-c", code] + arguments,
        mnemonic = mnemonic,
    )

def _compile(ctx):
    shader = ctx.actions.declare_file(ctx.label.name + ".unvalidated.spv")
    source = ctx.files.srcs[0]
    ctx.actions.run(
        executable = ctx.file._compiler,
        inputs = ctx.files.srcs,
        tools = ctx.files._runtime,
        outputs = [shader],
        arguments = ["--target-env=" + ctx.attr.target_env] +
                    [flag for flag in ctx.attr.flags.split(" ") if flag] +
                    [source.path, "-o", shader.path],
        mnemonic = "CompileSpirv",
    )
    _run_python(ctx, _VALIDATE,
                [ctx.file._validator.path, ctx.attr.target_env, shader.path, ctx.outputs.out.path],
                [shader, ctx.file._validator] + ctx.files._runtime, ctx.outputs.out, "ValidateSpirv")

spirv_compile = rule(
    implementation = _compile,
    attrs = {
        "srcs": attr.label_list(allow_files = True, mandatory = True, allow_empty = False),
        "out": attr.output(mandatory = True),
        "flags": attr.string(),
        "target_env": attr.string(default = "vulkan1.0"),
        "_compiler": attr.label(default = Label("//tools/dependencies/vulkan:glslc"), cfg = "exec", allow_single_file = True),
        "_validator": attr.label(default = Label("//tools/dependencies/vulkan:spirv_val"), cfg = "exec", allow_single_file = True),
        "_runtime": attr.label(default = Label("//tools/dependencies/vulkan:shader_runtime"), cfg = "exec"),
    },
    toolchains = [_PYTHON],
)

def _embed(ctx):
    prefix = "alignas(4) " if ctx.attr.aligned else ""
    _run_python(ctx, _EMBED, [ctx.file.src.path, ctx.outputs.out.path, ctx.attr.symbol, prefix],
                [ctx.file.src], ctx.outputs.out, "EmbedSpirv")

spirv_embed = rule(
    implementation = _embed,
    attrs = {
        "src": attr.label(allow_single_file = True, mandatory = True),
        "out": attr.output(mandatory = True),
        "symbol": attr.string(mandatory = True),
        "aligned": attr.bool(default = False),
    },
    toolchains = [_PYTHON],
)

_WINDOWS_TOOLS = {
    "shaderc-2026.5-hbf7fae3_0": "c85e13f2cfc6c0bc6672d7a43b7baaf175a3fe295e4d45ef2aaadf2876b04849",
    "spirv-tools-2026.5-ha52be66_0": "720b222d90cb8948ad4a3820b31245995881b50e3949ae38c05e47486b32f14a",
}

_WINDOWS_TARGET = {
    "libvulkan-headers-1.4.363.0-h18f690b_0": "8e9a9c4e6893daf19d36516eb9aa9fa7944e7cd0e88209fbae8e7e31ada22cdc",
    "libvulkan-loader-1.4.363.0-h477610d_0": "058eff01ef821a297f1c4c418890c652f91cd7e10f7a422a3fe09d8c57de97ee",
}

def _windows_sdk_impl(ctx):
    sdk = ctx.getenv("VULKAN_SDK")
    if sdk:
        root = ctx.path(sdk)
        files = ["Bin/glslc.exe", "Bin/spirv-val.exe"] if ctx.attr.tools else [
            "Include/vulkan/vulkan.h",
            "Lib/vulkan-1.lib",
        ]
        for file in files:
            if not root.get_child(file).exists:
                fail("VULKAN_SDK does not contain " + file + ": " + str(root))
        if ctx.attr.tools:
            ctx.symlink(root.get_child("Bin"), "bin")
        else:
            ctx.symlink(root.get_child("Include"), "include")
            ctx.symlink(root.get_child("Lib/vulkan-1.lib"), "lib/vulkan-1.lib")
    else:
        packages = _WINDOWS_TOOLS if ctx.attr.tools else _WINDOWS_TARGET
        for name, sha256 in packages.items():
            ctx.download_and_extract(
                url = "https://conda.anaconda.org/conda-forge/win-64/" + name + ".conda",
                sha256 = sha256,
                type = "zip",
                output = "archive",
            )
            ctx.extract("archive/pkg-" + name + ".tar.zst", stripPrefix = "Library")
            ctx.delete("archive")

    if ctx.attr.tools:
        ctx.file("BUILD.bazel", """
exports_files(["bin/glslc.exe", "bin/spirv-val.exe"])

filegroup(
    name = "runtime",
    srcs = glob(["bin/shaderc.dll", "bin/SPIRV-Tools.dll", "bin/SPIRV-Tools-opt.dll"], allow_empty = True),
    visibility = ["//visibility:public"],
)
""")
        return

    ctx.file("BUILD.bazel", """
load("@rules_cc//cc:cc_import.bzl", "cc_import")
load("@rules_cc//cc:cc_library.bzl", "cc_library")

cc_library(
    name = "headers",
    hdrs = glob(["include/vulkan/**/*.h", "include/vk_video/**/*.h"]),
    includes = ["include"],
    strip_include_prefix = "include",
    visibility = ["//visibility:public"],
)

exports_files(["lib/vulkan-1.lib"])

filegroup(
    name = "distribution_headers",
    srcs = glob(["include/vulkan/**/*.h", "include/vk_video/**/*.h"]),
    visibility = ["//visibility:public"],
)

cc_import(
    name = "loader",
    interface_library = "lib/vulkan-1.lib",
    system_provided = True,
    visibility = ["//visibility:public"],
)
""")

windows_vulkan_sdk = repository_rule(
    implementation = _windows_sdk_impl,
    attrs = {"tools": attr.bool(default = False)},
    configure = True,
)
