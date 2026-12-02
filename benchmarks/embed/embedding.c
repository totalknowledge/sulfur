#define _POSIX_C_SOURCE 200809L

#include <sulfur/embed/binding.h>
#include <sulfur/embed/javascript.h>
#include <sulfur/embed/python.h>

#include "examples/embed/sandbox_workloads.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t now(void)
{
    struct timespec ts = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static double rss_mib(void)
{
    FILE *file = fopen("/proc/self/statm", "r");
    long pages = 0, mapped = 0;
    if (file != NULL) {
        if (fscanf(file, "%ld %ld", &mapped, &pages) != 2) {
            pages = 0;
        }
        fclose(file);
    }
    return (double)pages * (double)sysconf(_SC_PAGESIZE) / (1024.0 * 1024.0);
}

static sulfur_status increment(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *out,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)diagnostic;
    (void)user;
    int64_t number = 0;
    if (count != 1U || sulfur_embed_value_to_i64(args, &number) != SULFUR_STATUS_SUCCESS || number == INT64_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = number + 1};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status run(const sulfur_embed_adapter *adapter, bool python)
{
    const size_t iterations = 100000U;
    const double before = rss_mib();
    const uint64_t begin = now();
    sulfur_embed_context *context = NULL;
    sulfur_status status = sulfur_embed_context_create(adapter, NULL, &context, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_context_initialize(context);
    }
    uint64_t startup = now() - begin;
    const double memory = rss_mib() - before;
    const sulfur_embed_binding binding = {
        .name = "increment", .kind = SULFUR_EMBED_BIND_FUNCTION, .as.function.call = increment,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_register_bindings(context, &binding, 1U);
    }
    const char *functions = python
        ? "def add(a): return a + 1\n"
          "def callbacks(n):\n    value = 0\n    for _ in range(n): value = increment(value)\n    return value\n"
          "def compute(n):\n    value = 0\n    for i in range(n): value += i % 3\n    return value\n"
        : "function add(a) { return a+1; }"
          "function callbacks(n) { let v=0; for(let i=0;i<n;i++) v=increment(v); return v; }"
          "function compute(n) { let v=0; for(let i=0;i<n;i++) v+=i%3; return v; }";
    const sulfur_embed_request setup = {
        .operation = SULFUR_EMBED_EVALUATE, .as.evaluate = {functions, strlen(functions), "benchmark", false},
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_execute(context, &setup, NULL);
    }
    sulfur_embed_value arg = {.kind = SULFUR_EMBED_I64, .as.i64 = 40};
    sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {"add", NULL, &arg, 1U}};
    sulfur_embed_value result = {0};
    uint64_t started = now();
    for (size_t i = 0; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_embed_execute(context, &call, &result);
    }
    double native_to_runtime = (double)(now() - started) / (double)iterations;
    int64_t value = 0;
    if (status == SULFUR_STATUS_SUCCESS &&
        (sulfur_embed_value_to_i64(&result, &value) != SULFUR_STATUS_SUCCESS || value != 41)) {
        status = SULFUR_STATUS_INVALID_PROGRAM;
    }
    sulfur_embed_value_release(&result);
    arg.as.i64 = (int64_t)iterations;
    call.as.call.name = "callbacks";
    started = now();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_execute(context, &call, &result);
    }
    double runtime_to_native = (double)(now() - started) / (double)iterations;
    if (status == SULFUR_STATUS_SUCCESS &&
        (sulfur_embed_value_to_i64(&result, &value) != SULFUR_STATUS_SUCCESS || value != (int64_t)iterations)) {
        status = SULFUR_STATUS_INVALID_PROGRAM;
    }
    sulfur_embed_value_release(&result);
    call.as.call.name = "compute";
    started = now();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_execute(context, &call, &result);
    }
    double script_ns = (double)(now() - started);
    sulfur_embed_value_release(&result);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("%s: startup %.3f ms, RSS change %+.2f MiB, host call %.1f ns, script callback %.1f ns, "
            "script %.3f ms (%.2f M iterations/s)\n",
            adapter->name, (double)startup / 1e6, memory, native_to_runtime, runtime_to_native,
            script_ns / 1e6, (double)iterations * 1e3 / script_ns);
    } else {
        const sulfur_embed_diagnostic *diagnostic = sulfur_embed_last_diagnostic(context);
        fprintf(stderr, "%s benchmark failed (%d): %s\n", adapter->name, status,
                diagnostic == NULL ? "" : diagnostic->message);
    }
    sulfur_status destroyed = sulfur_embed_context_destroy(context);
    return status == SULFUR_STATUS_SUCCESS ? destroyed : status;
}

int main(int argc, char **argv)
{
    sulfur_status js = run(sulfur_embed_javascript_adapter(), false);
    sulfur_status python = run(sulfur_embed_python_adapter(), true);
    const int sandboxed = argc != 0 ? sulfur_embed_sandbox_workloads(argv[0], true) : 1;
    return js == SULFUR_STATUS_SUCCESS && python == SULFUR_STATUS_SUCCESS ? sandboxed : 1;
}
