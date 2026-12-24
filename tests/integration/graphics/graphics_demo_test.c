#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int case_exit_status(const char *demo, char *const args[], FILE *trace, int trace_fd)
{
    pid_t child = fork();
    if (child < 0) {
        return -1;
    }
    if (child == 0) {
        if (trace != NULL && dup2(fileno(trace), trace_fd) < 0) {
            _exit(126);
        }
        execv(demo, args);
        _exit(127);
    }
    int result = 0;
    while (waitpid(child, &result, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    return WIFEXITED(result) ? WEXITSTATUS(result) : -1;
}

static bool run_case(const char *demo, char *const args[], int expected, FILE *trace)
{
    return case_exit_status(demo, args, trace, STDERR_FILENO) == expected;
}

static const char *const graphics_demos[] = {
    "graphics_demo", "mixed_coordinates", "planetary_frames", "custom_coordinates",
    "procedural_forest", "shared_buildings", "shared_animation",
};

static bool showcase_page_cases(char *demo)
{
    for (size_t i = 0; i < sizeof(graphics_demos) / sizeof(*graphics_demos); ++i) {
        char page[16];
        snprintf(page, sizeof(page), "%zu", i + 1);
        char *args[] = {demo, "--headless", "--frames", "2", "--demo", page, NULL};
        FILE *trace = tmpfile();
        if (trace == NULL) return false;
        const int result = case_exit_status(demo, args, trace, STDOUT_FILENO);
        char expected[128], line[256];
        snprintf(expected, sizeof(expected), "Rendered 2 %s frames offscreen\n", graphics_demos[i]);
        rewind(trace);
        bool matched = false;
        while (fgets(line, sizeof(line), trace) != NULL) {
            if (strcmp(line, expected) == 0) matched = true;
        }
        fclose(trace);
        if (result != 0 || !matched) {
            fprintf(stderr, "Showcase page %s failed to render %s.\n", page, graphics_demos[i]);
            return false;
        }
    }
    return true;
}

/* Mutter rejects a window geometry committed on a surface that has no buffer. */
static bool geometry_has_buffers(FILE *trace)
{
    enum { OBJECT_LIMIT = 1024 };
    unsigned xdg_owner[OBJECT_LIMIT] = {0};
    bool geometry[OBJECT_LIMIT] = {false};
    bool buffer[OBJECT_LIMIT] = {false};
    rewind(trace);
    char line[4096];
    while (fgets(line, sizeof(line), trace) != NULL) {
        const char *request = strstr(line, " -> ");
        if (request == NULL) {
            continue;
        }
        request += 4;
        unsigned id, surface;
        const char *role = strstr(request, ".get_xdg_surface(new id xdg_surface#");
        if (role != NULL) {
            if (sscanf(role, ".get_xdg_surface(new id xdg_surface#%u, wl_surface#%u)", &id, &surface) != 2 ||
                id >= OBJECT_LIMIT || surface >= OBJECT_LIMIT) {
                return false;
            }
            xdg_owner[id] = surface;
            geometry[surface] = false;
        } else if (sscanf(request, "xdg_surface#%u.", &id) == 1 && id < OBJECT_LIMIT) {
            if (strstr(request, ".set_window_geometry(") != NULL) {
                geometry[xdg_owner[id]] = true;
            }
        } else if (sscanf(request, "wl_surface#%u.", &surface) == 1 && surface < OBJECT_LIMIT) {
            if (strstr(request, ".attach(wl_buffer#") != NULL) {
                buffer[surface] = true;
            } else if (strstr(request, ".destroy()") != NULL || strstr(request, ".attach(nil") != NULL) {
                buffer[surface] = false;
            } else if (strstr(request, ".commit()") != NULL && geometry[surface] && !buffer[surface]) {
                fprintf(stderr, "wl_surface#%u committed a window geometry without a buffer.\n", surface);
                return false;
            }
        }
    }
    return true;
}

/* Mutter 50 can crash when both surfaces of a decorated window queue FIFO barriers. */
static bool one_fifo_surface(FILE *trace)
{
    enum { OBJECT_LIMIT = 1024 };
    unsigned fifo_surface[OBJECT_LIMIT] = {0};
    unsigned parent[OBJECT_LIMIT] = {0};
    bool barrier[OBJECT_LIMIT] = {false};
    rewind(trace);
    char line[4096];
    while (fgets(line, sizeof(line), trace) != NULL) {
        const char *request = strstr(line, " -> ");
        if (request == NULL) {
            continue;
        }
        request += 4;
        unsigned id, surface, owner;
        const char *fifo = strstr(request, ".get_fifo(");
        const char *subsurface = strstr(request, ".get_subsurface(");
        if (fifo != NULL) {
            if (sscanf(fifo, ".get_fifo(new id wp_fifo_v1#%u, wl_surface#%u)", &id, &surface) != 2 ||
                id >= OBJECT_LIMIT || surface >= OBJECT_LIMIT) {
                return false;
            }
            fifo_surface[id] = surface;
        } else if (subsurface != NULL) {
            if (sscanf(subsurface, ".get_subsurface(new id wl_subsurface#%u, wl_surface#%u, wl_surface#%u)",
                       &id, &surface, &owner) != 3 || surface >= OBJECT_LIMIT || owner >= OBJECT_LIMIT) {
                return false;
            }
            parent[surface] = owner;
        } else if (sscanf(request, "wp_fifo_v1#%u.", &id) == 1 && id < OBJECT_LIMIT) {
            if (strstr(request, ".set_barrier()") != NULL) {
                barrier[fifo_surface[id]] = true;
            }
        } else if (sscanf(request, "wl_surface#%u.", &surface) == 1 && surface < OBJECT_LIMIT &&
                   strstr(request, ".destroy()") != NULL) {
            barrier[surface] = false;
            parent[surface] = 0U;
        }
        for (surface = 1U; surface < OBJECT_LIMIT; ++surface) {
            if (barrier[surface] && parent[surface] != 0U && barrier[parent[surface]]) {
                fprintf(stderr, "wl_surface#%u and its parent wl_surface#%u both queue FIFO barriers.\n",
                        surface, parent[surface]);
                return false;
            }
        }
    }
    return true;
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
    return native && buffers >= 3U && geometry_has_buffers(trace) && one_fifo_surface(trace);
}

static bool binds_advertised_pointer(FILE *trace)
{
    rewind(trace);
    char line[4096];
    char request[64] = {0};
    while (fgets(line, sizeof(line), trace) != NULL) {
        if (request[0] != '\0') {
            if (strstr(line, request) != NULL) {
                return true;
            }
        } else {
            const char *seat = strstr(line, "wl_seat#");
            unsigned id, capabilities;
            if (seat != NULL && sscanf(seat, "wl_seat#%u.capabilities(%u)", &id, &capabilities) == 2 &&
                (capabilities & 1U) != 0U) {
                snprintf(request, sizeof(request), "wl_seat#%u.get_pointer(", id);
            }
        }
    }
    return request[0] == '\0';
}

static bool example_path(const char *runfiles, const char *name, char path[PATH_MAX])
{
    const int length = snprintf(path, PATH_MAX, "%s/_main/%s", runfiles, name);
    return length >= 0 && length < PATH_MAX;
}

static void print_diagnostics(FILE *trace)
{
    rewind(trace);
    char line[4096];
    while (fgets(line, sizeof(line), trace) != NULL) {
        if (strstr(line, " -> ") == NULL && line[0] != '[') {
            fputs(line, stderr);
        }
    }
}

static bool window_decoration_cases(char *demo)
{
    char *help[] = {demo, "--help", NULL};
    char *conflict[] = {demo, "--borderless", "--sulfur", NULL};
    char *invalid_frames[] = {demo, "--frames", "0", NULL};
    if (!run_case(demo, help, 0, NULL) || !run_case(demo, conflict, 2, NULL) ||
        !run_case(demo, invalid_frames, 2, NULL)) {
        return false;
    }
    const char *const modes[] = {"--borderless", "--sulfur", "--native", NULL};
    for (size_t i = 0; i < sizeof(modes) / sizeof(*modes); ++i) {
        char *args[] = {demo, "--demo", "window", "--frames", "2", (char *)modes[i], NULL};
        FILE *trace = tmpfile();
        if (trace == NULL) {
            return false;
        }
        int result = case_exit_status(demo, args, trace, STDERR_FILENO);
        const bool passed = result == 0 && submitted_buffers(trace);
        if (!passed) {
            print_diagnostics(trace);
        }
        fclose(trace);
        if (!passed) {
            fprintf(stderr, "Window decoration case %s failed.\n", modes[i] != NULL ? modes[i] : "Automatic");
            return false;
        }
    }
    return true;
}

static bool native_environment(const char *display)
{
    return display != NULL && *display != '\0' && unsetenv("WAYLAND_SOCKET") == 0 &&
        unsetenv("DISPLAY") == 0 && setenv("WAYLAND_DISPLAY", display, 1) == 0 &&
        setenv("WAYLAND_DEBUG", "client", 1) == 0;
}

static bool write_x3d_fixture(const char *path, const char *body)
{
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        return false;
    }
    const bool written = fprintf(file, "<X3D profile='Immersive' version='4.0'><Scene>%s</Scene></X3D>", body) > 0;
    return fclose(file) == 0 && written;
}

static bool x3d_diagnostics(char *demo)
{
    const char *temporary = getenv("TEST_TMPDIR");
    char directory[PATH_MAX], previous[PATH_MAX];
    if (temporary == NULL || getcwd(previous, sizeof(previous)) == NULL) {
        return false;
    }
    const int length = snprintf(directory, sizeof(directory), "%s/x3d-diagnostics.XXXXXX", temporary);
    if (length < 0 || (size_t)length >= sizeof(directory) || mkdtemp(directory) == NULL) {
        return false;
    }
    if (chdir(directory) != 0) {
        rmdir(directory);
        return false;
    }
    const char *fixture = "examples/graphics/elevation_grid/SulfurElevationGrid.x3d";
    const char *child = "examples/graphics/elevation_grid/child.x3d";
    const char *legacy = "examples/graphics/elevation_grid/legacy.wrl";
    bool passed = mkdir("examples", 0700) == 0 && mkdir("examples/graphics", 0700) == 0 &&
        mkdir("examples/graphics/elevation_grid", 0700) == 0 && write_x3d_fixture(child, "<Shape><Box/></Shape>");
    if (passed) {
        FILE *file = fopen(legacy, "w");
        passed = file != NULL;
        if (file != NULL) {
            const bool written = fputs("#VRML V2.0 utf8\nShape { geometry Box {} }\n", file) >= 0;
            passed = fclose(file) == 0 && written;
        }
    }
#define BOX "<Shape><Box/></Shape>"
#define MISSING "<Shape><Appearance><ImageTexture url='\"missing.png\"'/></Appearance><Box/></Shape>"
#define FALLBACK "<Inline url='\"legacy.wrl\" \"child.x3d\"'/>"
#define INLINE_SCRIPT(url) BOX "<Inline DEF='Target' url='\"child.x3d\"'/>" \
    "<Script DEF='DiagnosticScript'><field name='selection' type='MFString' accessType='outputOnly'/>" \
    "<![CDATA[ecmascript:function initialize() { selection = new MFString(\"" url "\"); }]]></Script>" \
    "<ROUTE fromNode='DiagnosticScript' fromField='selection' toNode='Target' toField='set_url'/>"
    const struct { const char *body, *summary; bool live; } cases[] = {
        {NULL, "Resource load failed", false},
        {"", "Parsed only · 0 warnings · 0 unsupported · 0 retrieval failures", false},
        {BOX, "Supported · 0 warnings · 0 unsupported · 0 retrieval failures", false},
        {MISSING, "Retrieval incomplete · 0 warnings · 0 unsupported · 1 retrieval failure", false},
        /* The gallery leaves out alternatives that a later one recovered, and loads the fallback document. */
        {FALLBACK, "2 documents, Supported · 0 warnings · 0 unsupported · 0 retrieval failures", false},
        {MISSING MISSING FALLBACK "<FutureNode/>",
            "2 documents, Partially supported · 0 warnings · 1 unsupported · 2 retrieval failures", false},
        {BOX "<Script><![CDATA[ecmascript:function initialize() { throw new Error('fixture'); }]]></Script>",
            "Supported · 1 warning · 0 unsupported · 0 retrieval failures", true},
        {INLINE_SCRIPT("missing.x3d"), "Retrieval incomplete · 0 warnings · 0 unsupported · 1 retrieval failure", true},
        {INLINE_SCRIPT("legacy.wrl"), "Partially supported · 0 warnings · 1 unsupported · 0 retrieval failures", true},
    };
#undef BOX
#undef MISSING
#undef FALLBACK
#undef INLINE_SCRIPT
    for (size_t i = 0; passed && i < sizeof(cases) / sizeof(*cases); ++i) {
        FILE *trace = tmpfile();
        if (trace == NULL) {
            passed = false;
            break;
        }
        const bool missing = cases[i].body == NULL;
        char *args[] = {demo, "--scene", "60", "--frames", cases[i].live ? "20" : "2", "--no-audio", NULL};
        passed = (missing || write_x3d_fixture(fixture, cases[i].body)) &&
            case_exit_status(demo, args, trace, missing ? STDERR_FILENO : STDOUT_FILENO) == (missing ? 1 : 0);
        rewind(trace);
        char line[4096];
        bool matched = false;
        while (!matched && fgets(line, sizeof(line), trace) != NULL) {
            matched = strstr(line, cases[i].summary) != NULL;
        }
        if (!passed || !matched) {
            print_diagnostics(trace);
            fprintf(stderr, "Expected X3D diagnostic summary: %s\n", cases[i].summary);
        }
        passed = passed && matched;
        fclose(trace);
    }
    unlink(fixture);
    unlink(child);
    unlink(legacy);
    rmdir("examples/graphics/elevation_grid");
    rmdir("examples/graphics");
    rmdir("examples");
    const bool restored = chdir(previous) == 0;
    return rmdir(directory) == 0 && restored && passed;
}

static int x3d_network(int argc, char **argv, const char *runfiles)
{
    const char *display = getenv("SULFUR_TEST_WAYLAND_DISPLAY");
    if (display == NULL) {
        display = getenv("WAYLAND_DISPLAY");
    }
    char demo[PATH_MAX];
    if (argc != 3 || !example_path(runfiles, argv[2], demo) || !native_environment(display)) {
        fputs("X3D network integration needs a Wayland display.\n", stderr);
        return 1;
    }
    if (unsetenv("WAYLAND_DEBUG") != 0 || !x3d_diagnostics(demo) || setenv("WAYLAND_DEBUG", "client", 1) != 0) {
        return 1;
    }
    const char *const scenes[] = {"3", "33", "56"};
    for (size_t i = 0; i < sizeof(scenes) / sizeof(*scenes); ++i) {
        FILE *trace = tmpfile();
        if (trace == NULL) {
            return 1;
        }
        char *args[] = {demo, "--scene", (char *)scenes[i], "--frames", "3", NULL};
        const bool passed = run_case(demo, args, 0, trace) && submitted_buffers(trace);
        if (!passed) {
            print_diagnostics(trace);
        }
        fclose(trace);
        if (!passed) {
            fprintf(stderr, "Remote X3D scene %s failed.\n", scenes[i]);
            return 1;
        }
    }
    return 0;
}

static bool gltf_exercise(char *demo)
{
    char path[] = "/tmp/sulfur-gltf-exercise-XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) {
        return false;
    }
    FILE *fixture = fdopen(fd, "w");
    if (fixture == NULL) {
        close(fd);
        unlink(path);
        return false;
    }
    const bool written = fputs("{\"asset\":{\"version\":\"2.0\"},"
        "\"accessors\":[{\"count\":1,\"componentType\":5126,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[0,0,0]}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"mode\":0}]}],"
        "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]},{}],\"scene\":1}", fixture) >= 0;
    bool success = fclose(fixture) == 0 && written;
    FILE *trace = tmpfile();
    if (success && trace != NULL) {
        char *args[] = {demo, "--headless", "--exercise", "--file", path, "--scene", "1", "--frames", "2", NULL};
        success = case_exit_status(demo, args, trace, STDOUT_FILENO) == 0;
        rewind(trace);
        char line[4096];
        bool matched = false;
        while (fgets(line, sizeof(line), trace) != NULL) {
            matched |= strstr(line, "glTF exercise scene 1/2 · 0 clip samples · 0 variants · 0 cameras · "
                "2 mesh draws · framebuffer checksum") != NULL;
        }
        success &= matched;
        if (!success) {
            print_diagnostics(trace);
        }
    } else {
        success = false;
    }
    if (trace != NULL) {
        fclose(trace);
    }
    return unlink(path) == 0 && success;
}

static int gltf_network(int argc, char **argv, const char *runfiles)
{
    const char *display = getenv("SULFUR_TEST_WAYLAND_DISPLAY");
    if (display == NULL) {
        display = getenv("WAYLAND_DISPLAY");
    }
    char demo[PATH_MAX];
    if (argc != 3 || !example_path(runfiles, argv[2], demo) || !native_environment(display)) {
        fputs("glTF network integration needs a Wayland display.\n", stderr);
        return 1;
    }
    if (!gltf_exercise(demo)) {
        fputs("glTF headless scene selection and framebuffer check failed.\n", stderr);
        return 1;
    }
    const char *const models[] = {"DamagedHelmet", "BoxAnimated", "MaterialsVariantsShoe"};
    for (size_t i = 0; i < sizeof(models) / sizeof(*models); ++i) {
        FILE *trace = tmpfile();
        if (trace == NULL) {
            return 1;
        }
        char *args[] = {demo, "--model", (char *)models[i], "--frames", "3", NULL};
        const bool passed = run_case(demo, args, 0, trace) && submitted_buffers(trace);
        if (!passed) {
            print_diagnostics(trace);
        }
        fclose(trace);
        if (!passed) {
            fprintf(stderr, "Remote glTF model %s failed.\n", models[i]);
            return 1;
        }
    }
    return 0;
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
            if (!native_environment(compositor)) {
                return 1;
            }
            offscreen = false;
            continue;
        }
        char demo[PATH_MAX];
        if (!example_path(runfiles, argv[i], demo)) {
            return 1;
        }
        const bool showcase = strcmp(argv[i], "examples/graphics/showcase") == 0;
        if (!offscreen && showcase && !window_decoration_cases(demo)) return 1;
        static const char *const showcase_demos[] = {
            "graphics_demo", "mixed_coordinates", "planetary_frames", "custom_coordinates",
            "procedural_forest", "shared_buildings", "shared_animation",
            "dimensions", "panes", "buffered_panes", "hybrid", "virtual_pane",
            "text", "sprite_geometry", "textures", "coordinates", "geometry", "spatial", "polygons",
            "balls", "window", "vulkan_interop", "physics_3d", "shader_resources", "particles", "post_processing",
            "charts",
        };
        const bool images = strcmp(argv[i], "examples/graphics/images") == 0;
        const bool geometry = strcmp(argv[i], "examples/graphics/geometry") == 0;
        static const char *const image_demos[] = {"png", "jpeg", "svg", "webp"};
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
        const char *const *sub_demos = showcase ? showcase_demos : images ? image_demos : geometry ? geometry_demos : NULL;
        const size_t case_count = showcase ? sizeof(showcase_demos) / sizeof(*showcase_demos) : images ? sizeof(image_demos) / sizeof(*image_demos) :
            (geometry ? sizeof(geometry_demos) / sizeof(*geometry_demos) : 1U);
        for (size_t c = 0U; c < case_count; ++c) {
            char *readback[] = {demo, "--headless", "--frames", "2",
                sub_demos != NULL ? "--demo" : NULL,
                sub_demos != NULL ? (char *)sub_demos[c] : NULL, NULL};
            char *native[] = {demo, "--frames", "2", sub_demos != NULL ? "--demo" : NULL,
                sub_demos != NULL ? (char *)sub_demos[c] : NULL, NULL};
            FILE *trace = offscreen ? NULL : tmpfile();
            bool passed = (offscreen || trace != NULL) &&
                run_case(demo, offscreen ? readback : native, 0, trace) &&
                (offscreen || submitted_buffers(trace));
            if (trace != NULL) {
                if (passed && strcmp(argv[i], "examples/ui/buttons") == 0 && !binds_advertised_pointer(trace)) {
                    fputs("Sulfur Buttons did not bind the advertised Wayland pointer.\n", stderr);
                    passed = false;
                }
                if (!passed) {
                    print_diagnostics(trace);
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
    if (strcmp(argv[1], "--x3d-network") == 0) {
        return x3d_network(argc, argv, runfiles);
    }
    if (strcmp(argv[1], "--gltf-network") == 0) {
        return gltf_network(argc, argv, runfiles);
    }
    char demo[PATH_MAX];
    if (argc != 2 || !example_path(runfiles, argv[1], demo)) {
        return 1;
    }
    char *direct[] = {demo, "--demo", "graphics_demo", "--headless", "--frames", "12",
                      "--retention", "0.0", NULL};
    char *buffered[] = {demo, "--demo", "1", "--headless", "--frames", "12",
                        "--retention", "1.0", NULL};
    char *invalid[] = {demo, "--headless", "--retention", "1.1", NULL};
    char *unknown[] = {demo, "--demo", "999", NULL};
    char *charts[] = {demo, "--demo", "charts", "--headless", "--frames", "2", NULL};
    if (!run_case(demo, unknown, 2, NULL) || !run_case(demo, direct, 0, NULL) || !run_case(demo, buffered, 0, NULL) ||
        !run_case(demo, invalid, 2, NULL) || !run_case(demo, charts, 0, NULL) || !showcase_page_cases(demo)) {
        fprintf(stderr, "Graphics showcase integration cases failed: %s\n",
                strerror(errno));
        return 1;
    }
    return 0;
}
