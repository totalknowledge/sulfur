# Downloads and releases

The Sulfur SDK targets Linux x86-64. The current source version is **{{version}}**.

{{downloads}}

The Release asset is the SDK tarball itself. [All releases and release notes](https://github.com/totalknowledge/sulfur/releases)

## Verify and extract

Download the `.tar.gz` and its matching `.tar.gz.sha256` to one directory. Substitute the downloaded version if it differs from the current source version.

```bash
archive=sulfur-{{version}}-linux-x86_64.tar.gz
sha256sum -c "$archive.sha256"
tar -xzf "$archive"
```

The top-level SDK directory contains `include/`, `lib/`, `libexec/`, `monolithic/`, `share/sulfur/licenses/`, `VERSION` and `manifest.json`. Shell tools should preserve symlinks when copying the extracted tree. The manifest identifies installed modules, external runtime ABIs, SONAMEs and artifact hashes. [Link an application](getting-started.html)

## System dependencies

The binary release is built and validated on Ubuntu 26.04 x86-64. It uses the system ELF loader, glibc, libstdc++ and the applicable system libraries. Other Linux systems need compatible library ABIs.

| Feature | Host requirements |
| --- | --- |
| GPU computation and rendering | Vulkan loader and a compatible Vulkan driver. A supported software Vulkan ICD can run offscreen smoke tests. |
| Native windows and input | Wayland session, Wayland client library and xkbcommon. libdecor is used when available for the selected decoration mode. |
| URL resources and HTTP(S) | libcurl with system certificate configuration. |
| System audio | PipeWire client library and a running PipeWire service. Offline Audio works without a service. |
| Python and Java | CPython 3.15 regular ABI with its standard library, or a compatible Java 25 runtime, when using the corresponding adapter. |
| Restricted script workers | Linux with the required Landlock and seccomp support and the system libseccomp runtime. |
| Optional WebTransport | Stage the WebTransport companion separately and provide a compatible OpenSSL 3.5 runtime. |

Python and Java runtimes are installed separately. Make their shared libraries discoverable by the loader. The worker interface accepts a runtime library directory when the system loader cannot discover it directly. See [SDK and runtime details](technical-reference.html#linux-sdk-distribution).

## Build an SDK from source

Use Bash and Bazel on Linux x86-64. This invokes the same packaging and extracted consumer checks as the release workflow.

```bash
./scripts/package-release /path/to/release-output
```

To stage a subset for local development, use the existing distribution command. It includes dependencies.

```bash
./scripts/distribute --bazel-option=--config=release --subsystem format-scene
```

See [build requirements](technical-reference.html#building) and the [release workflow](https://github.com/totalknowledge/sulfur/blob/main/.github/workflows/release.yml).
