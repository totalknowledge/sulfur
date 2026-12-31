#!/usr/bin/env python3
"""Test the packaged Windows Sulfur SDK with external clang-cl consumers.

Extracts the .zip, compiles every public header in one translation unit, builds and runs a version
program against sulfur-core.lib, and links each static library alone with the libraries and link
inputs its manifest entry declares, plus the monolithic sulfur.lib with every primary subsystem and
each companion against sulfur.lib. A missing library, undeclared dependency or missing import
library fails the link.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from distribution import LIBRARIES, VERSION, WINDOWS_NAME, WINDOWS_PRIMARY
from test_distribution import MATH_CLIENT, MIXED_CLIENT


def compile_and_link(sdk, work, name, source, libraries, runtime_kind):
    source_path = work / f"{name}.c"
    source_path.write_text(source)
    executable = work / f"{name}.exe"
    kinds = [runtime_kind] if runtime_kind else ["MD", "MT"]
    errors = []
    for kind in kinds:
        command = [os.environ.get("CC", "clang-cl"), "/nologo", f"/{kind}", "/clang:-std=c23", "-fuse-ld=lld",
                   "/I", str(sdk / "include"), str(source_path), f"/Fe{executable}",
                   "/link", f"/LIBPATH:{sdk / 'lib'}", *libraries]
        result = subprocess.run(command, cwd=work, text=True, capture_output=True)
        if result.returncode == 0:
            return executable
        errors.append(f"/{kind}: {' '.join(command)}\n{result.stdout}{result.stderr}")
    raise ValueError(f"{name} failed to build:\n" + "\n".join(errors))


def closure(manifest, names):
    entries = {entry["subsystem"]: entry for entry in manifest["libraries"]}
    seen, pending = [], list(names)
    while pending:
        name = pending.pop(0)
        if name not in seen:
            seen.append(name)
            pending.extend(entries[name]["requires"])
    libraries, link = [], []
    for name in seen:
        libraries.append(Path(entries[name]["static"]).name)
        link += [Path(item).name if "/" in item else item for item in entries[name]["link"]]
    return list(dict.fromkeys(libraries + link))


def references(names):
    symbols = [LIBRARIES[name]["symbol"] for name in names]
    declarations = "".join(f"void {symbol}(void);\n" for symbol in symbols)
    table = ", ".join(f"(void (*)(void)){symbol}" for symbol in symbols)
    return f"""#include <stdio.h>
{declarations}
int main(void)
{{
    void (*volatile functions[])(void) = {{{table}}};
    printf("%zu symbols\\n", sizeof(functions) / sizeof(functions[0]));
    return functions[0] == 0;
}}
"""


def check_workers(sdk, work, manifest, runtime_kind, environment, fixtures):
    source = r"""
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdlib.h>
#include <sulfur/embed/sandbox.h>
#include <sulfur/embed/binding.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void wait_for(sulfur_sandbox *worker, sulfur_sandbox_state expected)
{
    sulfur_sandbox_state state;
    while ((state = sulfur_sandbox_poll(worker)) == SULFUR_SANDBOX_PENDING ||
           state == SULFUR_SANDBOX_STARTING) Sleep(1);
    if (state != expected) {
        sulfur_sandbox_diagnostic d = sulfur_sandbox_last_diagnostic(worker);
        fprintf(stderr, "state %d failure %d error %d exit %#x\n", d.state, d.failure, d.system_error, d.exit_code);
        exit(1);
    }
}

static sulfur_execution_policy policy;
static const sulfur_execution_grant grants[] = {
    {.access = SULFUR_EXECUTION_BINDING, .name = "test.double"},
    {.access = SULFUR_EXECUTION_MODULE, .name = "test"},
};

static sulfur_status twice(sulfur_embed_context *context, void *object, const sulfur_embed_value *args,
    size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user)
{
    assert(!context && !object && count == 1 && args[0].kind == SULFUR_EMBED_I64);
    ++*(size_t *)user;
    *result = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = args[0].as.i64 * 2};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_sandbox *start(const char *path)
{
    assert(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD,
        SULFUR_EXECUTION_PERSISTENT, &policy) == SULFUR_STATUS_SUCCESS);
    policy.grants = grants;
    policy.grant_count = 2;
    policy.limits.memory_bytes = (size_t)1536 << 20;
    policy.session.startup_wall_ns = 8000000000ULL;
    policy.session.startup_cpu_ns = 2000000000ULL;
    policy.session.cpu_ns.burst = 2000000000ULL;
    sulfur_sandbox *worker;
    sulfur_sandbox_diagnostic d;
    if (sulfur_sandbox_create(path, &policy, &worker, &d) != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s launch failure %d error %d\n", path, d.failure, d.system_error);
        exit(1);
    }
    wait_for(worker, SULFUR_SANDBOX_IDLE);
    return worker;
}

static sulfur_embed_value execute(sulfur_sandbox *worker, sulfur_embed_request request)
{
    assert(sulfur_embed_sandbox_submit_request(worker, &request) == SULFUR_STATUS_SUCCESS);
    wait_for(worker, SULFUR_SANDBOX_REPLY);
    sulfur_status operation;
    sulfur_embed_value value = {0};
    sulfur_embed_diagnostic d;
    assert(sulfur_embed_sandbox_take_execution(worker, &operation, &value, &d) == SULFUR_STATUS_SUCCESS);
    if (operation != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "operation %d %s %s\n", operation, d.message, d.detail);
        exit(1);
    }
    return value;
}

typedef struct probe {
    char path[MAX_PATH];
    struct sockaddr_in address;
} probe;

static sulfur_status check_access(sulfur_sandbox_worker *worker, const void *request, size_t size,
    void *reply, size_t capacity, size_t *written, void *user)
{
    (void)worker;
    (void)reply;
    (void)capacity;
    (void)user;
    if (!size) {
        RaiseException(0xe0000145, EXCEPTION_NONCONTINUABLE, 0, NULL);
        ExitProcess(77);
    }
    assert(size == sizeof(probe));
    const probe *input = request;
    HANDLE file = CreateFileA(input->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_ACCESS_DENIED) ExitProcess(91);
    file = CreateFileA(input->path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_ACCESS_DENIED) ExitProcess(91);
    WSADATA data;
    assert(WSAStartup(MAKEWORD(2,2), &data) == 0);
    SOCKET client = socket(AF_INET, SOCK_STREAM, 0);
    if (client == INVALID_SOCKET) ExitProcess(92);
    u_long nonblocking = 1;
    if (ioctlsocket(client, FIONBIO, &nonblocking)) ExitProcess(93);
    if (!connect(client, (const struct sockaddr *)&input->address, sizeof(input->address))) ExitProcess(94);
    int error = WSAGetLastError();
    if (error == WSAEWOULDBLOCK) {
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(client, &writable);
        struct timeval timeout = {.tv_usec = 500000};
        if (select(0, NULL, &writable, NULL, &timeout) != 0) ExitProcess(95);
    } else if (error != WSAEACCES) ExitProcess(error);
    if (client != INVALID_SOCKET) closesocket(client);
    WSACleanup();
    *written = 0;
    return SULFUR_STATUS_SUCCESS;
}

static void probe_worker(const char *path, const char *private_path)
{
    WSADATA data;
    assert(WSAStartup(MAKEWORD(2,2), &data) == 0);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, 0);
    probe input = {.address = {.sin_family = AF_INET}};
    strcpy_s(input.path, sizeof(input.path), private_path);
    input.address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof(input.address);
    assert(bind(listener, (struct sockaddr *)&input.address, length) == 0);
    assert(listen(listener, 1) == 0);
    assert(getsockname(listener, (struct sockaddr *)&input.address, &length) == 0);
    SOCKET control = socket(AF_INET, SOCK_STREAM, 0);
    assert(control != INVALID_SOCKET && connect(control, (struct sockaddr *)&input.address, length) == 0);
    SOCKET accepted = accept(listener, NULL, NULL);
    assert(accepted != INVALID_SOCKET);
    closesocket(accepted);
    closesocket(control);
    assert(GetFileAttributesA(private_path) != INVALID_FILE_ATTRIBUTES);
    sulfur_sandbox *worker = start(path);
    assert(sulfur_sandbox_submit(worker, &input, sizeof(input)) == 0);
    wait_for(worker, SULFUR_SANDBOX_REPLY);
    sulfur_sandbox_reply reply;
    assert(sulfur_sandbox_take_reply(worker, &reply) == 0 && reply.status == 0);
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(listener, &readable);
    struct timeval poll = {0};
    assert(select(0, &readable, NULL, NULL, &poll) == 0);
    assert(sulfur_sandbox_submit(worker, NULL, 0) == 0);
    wait_for(worker, SULFUR_SANDBOX_STOPPED);
    sulfur_sandbox_diagnostic d = sulfur_sandbox_last_diagnostic(worker);
    assert(d.failure == SULFUR_SANDBOX_WORKER_EXIT && (DWORD)d.exit_code == 0xe0000145);
    sulfur_sandbox_destroy(worker);
    worker = start(path);
    sulfur_sandbox_destroy(worker);
    sulfur_execution_grant denied = {.access = SULFUR_EXECUTION_PROCESS};
    policy.grants = &denied;
    policy.grant_count = 1;
    assert(sulfur_sandbox_create(path, &policy, &worker, &d) == SULFUR_STATUS_UNSUPPORTED);
    assert(!worker && d.failure == SULFUR_SANDBOX_POLICY);
    policy.grants = grants;
    assert(sulfur_sandbox_create(private_path, &policy, &worker, &d) == SULFUR_STATUS_INITIALIZATION_FAILED);
    assert(!worker && d.failure == SULFUR_SANDBOX_LAUNCH);
    closesocket(listener);
    WSACleanup();
}

int main(int argc, char **argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 5) return sulfur_sandbox_worker_run(argc, argv, check_access, NULL);
    if (argc == 2) {
        probe_worker(argv[0], argv[1]);
        return 0;
    }
    assert(argc == 3 || argc == 4);
    sulfur_sandbox *worker = start(argv[1]);
    assert(sulfur_sandbox_submit(worker, NULL, 0) == SULFUR_STATUS_SUCCESS);
    wait_for(worker, SULFUR_SANDBOX_REPLY);
    sulfur_sandbox_reply reply;
    assert(sulfur_sandbox_take_reply(worker, &reply) == SULFUR_STATUS_SUCCESS && !reply.status);
    {
        sulfur_embed_sandbox_broker *broker;
        assert(sulfur_embed_sandbox_broker_create(&policy, &broker) == SULFUR_STATUS_SUCCESS);
        size_t calls = 0;
        sulfur_embed_binding binding = {.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "denied", .space = "test",
            .as.function = {.call = twice, .user = &calls}};
        sulfur_embed_request bind_request = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
            .as.bind = {.bindings = &binding, .count = 1}};
        assert(sulfur_embed_sandbox_submit_request(worker, &bind_request) == SULFUR_STATUS_UNSUPPORTED);
        binding.name = "double";
        const sulfur_embed_value_kind type = SULFUR_EMBED_I64;
        assert(sulfur_embed_sandbox_broker_add(broker, &binding, &type, 1, type) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_sandbox_set_broker(worker, sulfur_embed_sandbox_broker_handle, broker) == SULFUR_STATUS_SUCCESS);
        bool wasm = !strcmp(argv[2], "webassembly");
        if (wasm) {
            assert(sulfur_embed_sandbox_export_wasm_import(worker, &binding, "(i)i") == SULFUR_STATUS_SUCCESS);
            wait_for(worker, SULFUR_SANDBOX_REPLY);
            sulfur_status operation;
            assert(sulfur_embed_sandbox_take_execution(worker, &operation, NULL, NULL) == SULFUR_STATUS_SUCCESS);
            assert(operation == SULFUR_STATUS_SUCCESS);
        } else {
            sulfur_embed_value registration = execute(worker, bind_request);
            sulfur_embed_value_release(&registration);
        }
        if (argc == 4) {
            FILE *file = fopen(argv[3], "rb");
            assert(file);
            unsigned char bytes[16384];
            size_t size = fread(bytes, 1, sizeof(bytes), file);
            assert(size && feof(file));
            fclose(file);
            sulfur_embed_value loaded = execute(worker, (sulfur_embed_request){
                .operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {bytes, size}});
            sulfur_embed_value_release(&loaded);
            sulfur_embed_value number = {.kind = SULFUR_EMBED_I64, .as.i64 = 21};
            sulfur_embed_value result = execute(worker, (sulfur_embed_request){.operation = SULFUR_EMBED_CALL,
                .as.call = {.name = wasm ? "through_host" : "throughHost", .arguments = &number, .count = 1}});
            assert(result.kind == SULFUR_EMBED_I64 && result.as.i64 == 42 && calls == 1);
            sulfur_embed_value_release(&result);
            assert(sulfur_sandbox_close(worker) == SULFUR_STATUS_SUCCESS);
            sulfur_sandbox_destroy(worker);
            sulfur_embed_sandbox_broker_destroy(broker);
            return 0;
        }
        const char *source = !strcmp(argv[2], "python") ? "answer = test.double(21)" : "var answer = test.double(21);";
        sulfur_embed_value result = execute(worker, (sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE,
            .as.evaluate = {.source = source, .size = strlen(source)}});
        sulfur_embed_value_release(&result);
        assert(calls == 1 && sulfur_sandbox_get_usage(worker).broker_calls == 1);
        sulfur_embed_request read = {.operation = SULFUR_EMBED_READ, .as.variable.name = "answer"};
        sulfur_embed_value saved = execute(worker, read);
        sulfur_embed_pair pair = {"answer", 6, saved};
        sulfur_embed_value state = {.kind = SULFUR_EMBED_MAP, .as.map = {&pair, 1}};
        unsigned char encoded[256];
        size_t size;
        assert(sulfur_embed_state_encode(&state, encoded, sizeof(encoded), &size) == SULFUR_STATUS_SUCCESS);
        sulfur_embed_value_release(&saved);
        sulfur_sandbox_destroy(worker);
        sulfur_embed_sandbox_broker_destroy(broker);
        worker = start(argv[1]);
        sulfur_embed_value restored = {0};
        assert(sulfur_embed_state_decode(encoded, size, &restored) == SULFUR_STATUS_SUCCESS);
        assert(restored.kind == SULFUR_EMBED_MAP && restored.as.map.count == 1);
        result = execute(worker, (sulfur_embed_request){.operation = SULFUR_EMBED_WRITE,
            .as.variable = {.name = "answer", .value = &restored.as.map.items[0].value}});
        sulfur_embed_value_release(&result);
        sulfur_embed_value_release(&restored);
        result = execute(worker, read);
        assert((result.kind == SULFUR_EMBED_I64 && result.as.i64 == 42) ||
            (result.kind == SULFUR_EMBED_U64 && result.as.u64 == 42) ||
            (result.kind == SULFUR_EMBED_F64 && result.as.f64 == 42));
        sulfur_embed_value_release(&result);
    }
    if (!strcmp(argv[2], "javascript")) {
        const char spin[] = "while(true){}";
        assert(sulfur_embed_sandbox_submit_request(worker, &(sulfur_embed_request){
            .operation = SULFUR_EMBED_EVALUATE, .as.evaluate = {.source = spin, .size = sizeof(spin)-1}}) == 0);
        wait_for(worker, SULFUR_SANDBOX_STOPPED);
        sulfur_sandbox_failure failure = sulfur_sandbox_last_diagnostic(worker).failure;
        assert(failure == SULFUR_SANDBOX_CPU_TIMEOUT || failure == SULFUR_SANDBOX_WALL_TIMEOUT);
        assert(sulfur_sandbox_get_usage(worker).reaped);
        sulfur_sandbox_destroy(worker);
        worker = start(argv[1]);
    }
    assert(sulfur_sandbox_close(worker) == SULFUR_STATUS_SUCCESS);
    sulfur_sandbox_destroy(worker);
    return 0;
}
"""
    program = compile_and_link(sdk, work, "workers", source, closure(manifest, ["embed"]) + ["ws2_32.lib"], runtime_kind)
    subprocess.run(["icacls", sdk, "/grant", "*S-1-15-2-1:(OI)(CI)RX"], check=True)
    program = program.replace(sdk / "bin" / program.name)
    subprocess.run(["icacls", program, "/grant", "*S-1-15-2-1:RX"], check=True)
    subprocess.run([program, work / "workers.c"], check=True, env=environment, timeout=30)
    print("PASS: file and network denial, crash recovery and fail-closed launch")
    programs = {"java": [fixtures / "Workload.class"], "webassembly": [fixtures / "workload.wasm"]}
    for language in ("javascript", "python", "webassembly", "java"):
        folder = sdk / ("bin/server" if language == "java" else "bin")
        worker = folder / f"sulfur_embed_{language}_worker.exe"
        subprocess.run([program, worker, language, *programs.get(language, [])], check=True, env=environment, timeout=30)
        print(f"PASS: {language} sandbox worker")


def check_webtransport(sdk, work, manifest, runtime_kind, fixtures):
    entry = next(item for item in manifest["libraries"] if item["subsystem"] == "network-webtransport")
    if "bin/libcrypto-3-x64.dll" not in entry["runtime"] or "lib/libcrypto.lib" not in entry["link"]:
        raise ValueError("WebTransport requires the packaged OpenSSL import library and runtime")
    source = (Path(__file__).resolve().parents[2] / "tests/integration/distribution/webtransport_consumer.c").read_text()
    arguments = [fixtures / f"webtransport-{name}" for name in
                 ("ca.pem", "server.pem", "server.key", "unrelated.pem")]
    system = Path(os.environ["SystemRoot"]) / "System32"
    environment = {**os.environ, "PATH": os.pathsep.join([str(sdk / "bin"), str(system)])}
    for name in ("network-webtransport", "network-webtransport-audio"):
        prefix = "#define SULFUR_WEBTRANSPORT_TEST_AUDIO 1" + chr(10) if name.endswith("-audio") else ""
        program = compile_and_link(sdk, work, name, prefix + source, closure(manifest, [name]), runtime_kind)
        subprocess.run([program, *arguments], cwd=work, env=environment, timeout=120, check=True)
        print(f"PASS: {name} streams, datagrams, reconnect and TLS rejection")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="sulfur-windows-consumer-") as directory:
            temporary = Path(directory)
            with zipfile.ZipFile(args.archive) as archive:
                archive.extractall(temporary)
            sdk = temporary / WINDOWS_NAME
            manifest = json.loads((sdk / "manifest.json").read_text())
            if manifest["version"] != VERSION:
                raise ValueError(f"manifest version {manifest['version']} is not {VERSION}")
            runtime_kind = manifest.get("msvc_runtime")
            work = temporary / "work"
            work.mkdir()

            headers = "".join(f"#include <{header.removeprefix('include/')}>\n"
                              for header in manifest["public_headers"] if header.startswith("include/sulfur/"))
            source = headers + """#include <stdio.h>
int main(void)
{
    printf("%s\\n", SULFUR_VERSION_STRING);
    return 0;
}
"""
            program = compile_and_link(sdk, work, "version", source, closure(manifest, ["core"]), runtime_kind)
            environment = {**os.environ, "PATH": str(sdk / "bin") + os.pathsep + os.environ.get("PATH", "")}
            bazel = os.environ.get("BAZEL", "bazel")
            root = Path(__file__).resolve().parents[2]
            subprocess.run([bazel, "build", "//:webtransport_test_credentials", "//examples/embed:java_workload", "//examples/embed:webassembly_workload"],
                           cwd=root, check=True)
            fixtures = Path(subprocess.check_output([bazel, "info", "bazel-bin"], cwd=root, text=True).strip())
            check_webtransport(sdk, work, manifest, runtime_kind, fixtures)
            check_workers(sdk, work, manifest, runtime_kind, environment, fixtures / "examples/embed")
            printed = subprocess.run([program], text=True, capture_output=True, check=True, env=environment).stdout.strip()
            if printed != VERSION:
                raise ValueError(f"version program printed {printed!r}, not {VERSION}")
            print(f"PASS: every public header compiles with clang-cl and sulfur-core.lib reports {printed}")

            for entry in manifest["libraries"]:
                name = entry["subsystem"]
                if name == "monolithic":
                    continue
                compile_and_link(sdk, work, f"link-{name}", references([name]), closure(manifest, [name]), runtime_kind)
                print(f"PASS: sulfur-{name}.lib links with its declared dependencies")

            monolithic = next(entry for entry in manifest["libraries"] if entry["subsystem"] == "monolithic")
            mono_link = ["sulfur.lib", *(Path(item).name if "/" in item else item for item in monolithic["link"])]
            system = Path(os.environ["SystemRoot"]) / "System32"
            runtime = {**os.environ, "PATH": os.pathsep.join([str(sdk / "bin"), str(system)])}
            for model, libraries in (("modular", closure(manifest, WINDOWS_PRIMARY)), ("monolithic", mono_link)):
                for name, source in (("scheduled-math", MATH_CLIENT), ("mixed-math", MIXED_CLIENT)):
                    program = compile_and_link(sdk, work, f"{name}-{model}", source, libraries, runtime_kind)
                    subprocess.run([program], cwd=work, check=True, env=runtime)
                    print(f"PASS: {model} {name} dispatched scheduled work")
            compile_and_link(sdk, work, "link-monolithic", references(WINDOWS_PRIMARY), mono_link, runtime_kind)
            print(f"PASS: sulfur.lib links all {len(WINDOWS_PRIMARY)} primary subsystems")
            for entry in manifest["libraries"]:
                name = entry["subsystem"]
                if name == "monolithic" or name in WINDOWS_PRIMARY:
                    continue
                companion = [Path(entry["static"]).name, *(Path(item).name if "/" in item else item for item in entry["link"])]
                companion += [item for item in mono_link if item not in companion]
                entries = {item["subsystem"]: item for item in manifest["libraries"]}
                for dependency in entry["requires"]:
                    if dependency not in WINDOWS_PRIMARY:
                        companion.append(Path(entries[dependency]["static"]).name)
                        companion += [Path(item).name if "/" in item else item for item in entries[dependency]["link"]]
                compile_and_link(sdk, work, f"link-monolithic-{name}", references([name]),
                                 list(dict.fromkeys(companion)), runtime_kind)
                print(f"PASS: sulfur-{name}.lib links against sulfur.lib")
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
