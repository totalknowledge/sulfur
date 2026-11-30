#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static bool run_case(const char *demo, char *const args[], int expected, FILE *trace)
{
    pid_t child = fork();
    if (child < 0) {
        return false;
    }
    if (child == 0) {
        if (trace != NULL && dup2(fileno(trace), STDERR_FILENO) < 0) {
            _exit(126);
        }
        execv(demo, args);
        _exit(127);
    }
    int result = 0;
    while (waitpid(child, &result, 0) < 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    return WIFEXITED(result) && WEXITSTATUS(result) == expected;
}

static bool submitted_buffers(FILE *trace)
{
    rewind(trace);
    char line[4096];
    unsigned buffers = 0U;
    bool native = false;
    while (fgets(line, sizeof(line), trace) != NULL) {
        native |= strstr(line, ".get_xdg_surface(") != NULL;
        if (strstr(line, "wl_surface#") != NULL && strstr(line, ".attach(wl_buffer#") != NULL) {
            ++buffers;
        }
    }
    return native && buffers >= 3U;
}

static bool example_path(const char *runfiles, const char *name, char path[PATH_MAX])
{
    const int length = snprintf(path, PATH_MAX, "%s/_main/%s", runfiles, name);
    return length >= 0 && length < PATH_MAX;
}

static int visual_suite(int argc, char **argv, const char *runfiles)
{
    if (unsetenv("WAYLAND_SOCKET") != 0 || unsetenv("DISPLAY") != 0) {
        return 1;
    }
    bool offscreen = true;
    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--native") == 0) {
            const char *compositor = getenv("SULFUR_TEST_WAYLAND_DISPLAY");
            if (compositor == NULL || *compositor == '\0') {
                puts("Native frame checks skipped. Set SULFUR_TEST_WAYLAND_DISPLAY to an isolated compositor socket.");
                return 0;
            }
            if (setenv("WAYLAND_DISPLAY", compositor, 1) != 0 || setenv("WAYLAND_DEBUG", "client", 1) != 0) {
                return 1;
            }
            offscreen = false;
            continue;
        }
        char demo[PATH_MAX];
        if (!example_path(runfiles, argv[i], demo)) {
            return 1;
        }
        const bool images = strcmp(argv[i], "examples/graphics/images") == 0;
        const bool geometry = strcmp(argv[i], "examples/graphics/geometry") == 0;
        const bool x3d = strcmp(argv[i], "examples/graphics/x3d") == 0;
        static const char *const image_demos[] = {"png", "jpeg", "svg"};
        static const char *const geometry_demos[] = {
            "primitives",
            "mesh-construction",
            "normals",
            "materials-traditional",
            "materials-pbr",
            "lighting-area",
            "lighting-environment",
            "lighting-scene",
            "shadows",
        };
        const char *const *sub_demos = images ? image_demos : (geometry ? geometry_demos : NULL);
        const size_t case_count = images ? 3U : (geometry ? 9U : 1U);
        for (size_t c = 0U; c < case_count; ++c) {
            char *readback[] = {demo, "--headless", "--frames", "2",
                sub_demos != NULL ? "--demo" : NULL,
                sub_demos != NULL ? (char *)sub_demos[c] : NULL, NULL};
            char *native[] = {demo, "--frames", x3d ? "3" : "2",
                x3d ? "--offline" : (sub_demos != NULL ? "--demo" : NULL),
                sub_demos != NULL ? (char *)sub_demos[c] : NULL, NULL};
            FILE *trace = offscreen ? NULL : tmpfile();
            const bool passed = (offscreen || trace != NULL) &&
                run_case(demo, offscreen ? readback : native, 0, trace) &&
                (offscreen || submitted_buffers(trace));
            if (trace != NULL) {
                if (!passed) {
                    rewind(trace);
                    char line[4096];
                    while (fgets(line, sizeof(line), trace) != NULL) {
                        if (strstr(line, " -> ") == NULL && line[0] != '[') {
                            fputs(line, stderr);
                        }
                    }
                }
                fclose(trace);
            }
            if (!passed) {
                fprintf(stderr, "%s%s%s failed in %s mode.\n", argv[i],
                    sub_demos != NULL ? " --demo " : "",
                    sub_demos != NULL ? sub_demos[c] : "",
                    offscreen ? "offscreen readback" : "native");
                return 1;
            }
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *runfiles = getenv("TEST_SRCDIR");
    if (argc < 2 || runfiles == NULL) {
        return 1;
    }
    if (strcmp(argv[1], "--visual-suite") == 0) {
        return visual_suite(argc, argv, runfiles);
    }
    char demo[PATH_MAX];
    if (argc != 2 || !example_path(runfiles, argv[1], demo)) {
        return 1;
    }
    char *direct[] = {demo, "--headless", "--frames", "12",
                      "--retention", "0.0", NULL};
    char *buffered[] = {demo, "--headless", "--frames", "12",
                        "--retention", "1.0", NULL};
    char *invalid[] = {demo, "--headless", "--retention", "1.1", NULL};
    if (!run_case(demo, direct, 0, NULL) || !run_case(demo, buffered, 0, NULL) ||
        !run_case(demo, invalid, 2, NULL)) {
        fprintf(stderr, "Graphics demo integration cases failed: %s\n",
                strerror(errno));
        return 1;
    }
    return 0;
}
