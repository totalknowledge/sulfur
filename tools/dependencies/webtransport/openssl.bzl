load("@rules_cc//cc/common:cc_common.bzl", "cc_common")
load("@rules_cc//cc/common:cc_info.bzl", "CcInfo")

def _openssl_shared_impl(ctx):
    headers = ctx.actions.declare_directory(ctx.label.name + "_headers")
    libraries = [ctx.outputs.crypto, ctx.outputs.ssl]
    ctx.actions.run_shell(
        inputs = ctx.files.srcs,
        outputs = [headers] + libraries,
        arguments = [ctx.file.configure.dirname, headers.path] + [library.path for library in libraries],
        command = """
set -eu
root="$PWD"
source="$1"
headers="$2"
crypto="$3"
ssl="$4"
work="$(mktemp -d "$root/$(dirname "$crypto")/openssl-build.XXXXXX")"
trap 'rm -rf "$work"' EXIT
cp -RL "$source/." "$work"
chmod -R u+w "$work"
cd "$work"
CC=cc perl Configure linux-x86_64 shared no-tests --prefix=/usr --openssldir=/etc/ssl --libdir=lib
TMPDIR="$work" make -s -j8 build_libs
mkdir -p "$root/$headers/openssl"
cp include/openssl/*.h "$root/$headers/openssl/"
cp libcrypto.so.3 "$root/$crypto"
cp libssl.so.3 "$root/$ssl"
""",
        use_default_shell_env = True,
        mnemonic = "WebTransportOpenSSL",
        progress_message = "Building pinned OpenSSL shared libraries for %{label}",
    )
    compilation = cc_common.create_compilation_context(
        headers = depset([headers]),
        system_includes = depset([headers.path]),
    )
    return [DefaultInfo(files = depset([headers] + libraries)), CcInfo(compilation_context = compilation)]

openssl_shared = rule(
    implementation = _openssl_shared_impl,
    attrs = {
        "srcs": attr.label_list(allow_files = True, mandatory = True),
        "configure": attr.label(allow_single_file = True, mandatory = True),
        "crypto": attr.output(mandatory = True),
        "ssl": attr.output(mandatory = True),
    },
)
