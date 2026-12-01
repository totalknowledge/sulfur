#define _POSIX_C_SOURCE 200809L
#include "examples/visual_example.h"

#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/format/svg.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/network.h>
#include <sulfur/math/hash.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <pthread.h>
#include <time.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define ARCHIVE "https://www.web3d.org/x3d/content/examples/X3dForWebAuthors/"
#define ARCHIVE_LICENSE "https://www.web3d.org/x3d/content/examples/license.txt"
#define HEADER "Chapter01TechnicalOverview/"
#define PRIMITIVES "Chapter02GeometryPrimitives/"
#define GROUPING "Chapter03Grouping/"
#define MATERIALS "Chapter05AppearanceMaterialTextures/"
#define INDEXED "Chapter06GeometryPointsLinesPolygons/"
#define TRIANGLES "Chapter13GeometryTrianglesQuadrilaterals/"
#define ENTRY(title, chapter, file, category, milestone) {title, ARCHIVE chapter file ".x3d", file ".x3d", category, \
    milestone, "Web3D · X3D for Web Authors", ARCHIVE_LICENSE}

static const struct gallery_entry {
    const char *title, *url, *file, *category, *milestone, *source, *license;
} manifest[] = {
    ENTRY("Empty Scene", HEADER, "EmptyScene", "Document", "XML inspection"),
    ENTRY("Header, Profile, Component, Unit and Meta", HEADER, "HeaderProfileComponentUnitMetaExample", "Metadata", "XML inspection"),
    ENTRY("Box", PRIMITIVES, "BoxExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Sphere", PRIMITIVES, "SphereExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Cylinder", PRIMITIVES, "CylinderExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Cone", PRIMITIVES, "ConeExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Group", GROUPING, "GroupExample", "Grouping", "Grouping"),
    ENTRY("Transform", GROUPING, "TransformExample", "Grouping", "Grouping"),
    ENTRY("Order of Operations 1", GROUPING, "OrderOfOperations1", "Transformation order", "Grouping"),
    ENTRY("Order of Operations 2", GROUPING, "OrderOfOperations2", "Transformation order", "Grouping"),
    ENTRY("Transform Center Offset for Rotation", GROUPING, "TransformCenterOffsetForRotation", "Rotation center", "Grouping"),
    ENTRY("Indexed Face Set", INDEXED, "IndexedFaceSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Indexed Line Set", INDEXED, "IndexedLineSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Line Set", INDEXED, "LineSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Line Set Comparison", INDEXED, "LineSetComparison", "Lines and polygons", "Explicit geometry"),
    ENTRY("Point Set", INDEXED, "PointSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Color Per Vertex", INDEXED, "ColorPerVertexExamples", "Lines and polygons", "Explicit geometry"),
    ENTRY("Triangle Set", TRIANGLES, "TriangleSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Set", TRIANGLES, "IndexedTriangleSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Triangle Strip Set", TRIANGLES, "TriangleStripSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Strip Set", TRIANGLES, "IndexedTriangleStripSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Triangle Fan Set", TRIANGLES, "TriangleFanSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Fan Set", TRIANGLES, "IndexedTriangleFanSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Quad Set", TRIANGLES, "QuadSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Quad Set", TRIANGLES, "IndexedQuadSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Authored Normals", TRIANGLES, "NormalExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Set Comparison", TRIANGLES, "SummaryIndexedTriangleSets", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Diffuse Color", MATERIALS, "DiffuseColor", "Materials", "Material properties"),
    ENTRY("Emissive Color", MATERIALS, "EmissiveColor", "Materials", "Material properties"),
    ENTRY("Specular Color", MATERIALS, "SpecularColor", "Materials", "Material properties"),
    ENTRY("Transparency", MATERIALS, "Transparency", "Materials", "Material properties"),
    ENTRY("Two-Sided Material", MATERIALS, "TwoSidedMaterialExample", "Materials", "Material properties"),
    {"Advanced Materials", NULL, "SulfurAdvancedMaterials.x3d", "Materials", "Material properties",
        "Sulfur-authored regression scene", NULL},
    ENTRY("Image Textures on Primitives", MATERIALS, "GeometryPrimitiveNodesImageTexture", "Textures", "ImageTexture"),
    ENTRY("Grayscale Checkerboard", MATERIALS, "PixelTextureBW", "Textures", "PixelTexture"),
    ENTRY("Pixel Texture Components", MATERIALS, "PixelTextureComponentExamples", "Textures", "PixelTexture"),
    ENTRY("Pixel Textures on Primitives", MATERIALS, "PixelTextureExample", "Textures", "PixelTexture"),
    ENTRY("Textured Snowman", MATERIALS, "PixelTextureSnowman", "Textures", "PixelTexture"),
    ENTRY("Packed Pixel Values", MATERIALS, "Table5_18PixelTexture", "Textures", "PixelTexture"),
    {"Texture Sampling", NULL, "SulfurTextureSampling.x3d", "Textures", "ImageTexture and PixelTexture",
        "Sulfur-authored regression scene", NULL},
    ENTRY("Pixel Texture Scaling", MATERIALS, "PixelTextureTransformScale", "Textures", "TextureTransform"),
    ENTRY("Transformed Cone Textures", MATERIALS, "TextureTransformExample", "Textures", "TextureTransform"),
    ENTRY("Combined Texture Transform", MATERIALS, "TextureTransformFull", "Textures", "TextureTransform"),
    ENTRY("Texture Scaling and Centers", MATERIALS, "TextureTransformScale", "Textures", "TextureTransform"),
    ENTRY("Texture Translation", MATERIALS, "TextureTransformTranslation", "Textures", "TextureTransform"),
    ENTRY("Primitives and Text", PRIMITIVES, "GeometryPrimitiveNodes", "Text", "Text and FontStyle"),
    ENTRY("Primitives and Text on White", PRIMITIVES, "GeometryPrimitiveNodesWhiteBackground", "Text", "Text and FontStyle"),
    ENTRY("Have Fun with X3D", PRIMITIVES, "TextHaveFunWithX3D", "Text", "Text and FontStyle"),
    ENTRY("Text Length and Extent", PRIMITIVES, "TextLengthMaxExtent", "Text", "Text and FontStyle"),
    ENTRY("Text Special Characters", PRIMITIVES, "TextSpecialCharacters", "Text", "Text and FontStyle"),
    {"Spatial Text", NULL, "SulfurSpatialText.x3d", "Text", "Text and FontStyle",
        "Sulfur-authored regression scene", NULL},
};

enum { SCENE_COUNT = sizeof(manifest) / sizeof(manifest[0]), MAX_DOCUMENT_BYTES = 16 << 20 };
enum { PREVIOUS, NEXT, REFRESH, BUTTON_COUNT };
enum { GALLERY_MARGIN = 24, PANEL_TOP = 91, FOOTER_HEIGHT = 68 };

struct gallery_load {
    pthread_t thread;
    atomic_bool cancelled, done;
    size_t selection, image_bytes;
    unsigned image_requests;
    bool offline, refresh, allow_online;
    char cache_dir[PATH_MAX], fixture_dir[PATH_MAX], base_url[PATH_MAX];
    const char *label;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_status status;
};

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_ui_button *buttons[BUTTON_COUNT];
    sulfur_svg *arrows[2];
    struct gallery_load *load, *shown_load;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_graphics_context *graphics;
    sulfur_pane *scene_pane;
    sulfur_graphics_target *scene_target;
    sulfur_window_rect scene_bounds;
    uint32_t viewpoint;
    bool scene_dirty, inspect;
    size_t selected, shown, scroll, last_scroll;
    bool offline, redraw, load_pending, refresh, error;
    uint64_t window_id;
    char status[384];
    char cache_dir[PATH_MAX], fixture_dir[PATH_MAX];
} gallery;

static void note(gallery *state, bool error, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(state->status, sizeof(state->status), format, args);
    va_end(args);
    state->error = error;
    state->redraw = true;
}

static bool make_directory(const char *path)
{
    if (mkdir(path, 0700) == 0) {
        return true;
    }
    struct stat existing;
    return errno == EEXIST && lstat(path, &existing) == 0 && S_ISDIR(existing.st_mode);
}

static void set_cache_directory(gallery *state, const char *custom)
{
    const char *root = custom != NULL ? custom : getenv("XDG_CACHE_HOME");
    const char *home = getenv("HOME");
    int length;
    if (custom != NULL) {
        length = snprintf(state->cache_dir, sizeof(state->cache_dir), "%s", custom);
        if (length <= 0 || (size_t)length >= sizeof(state->cache_dir) || !make_directory(state->cache_dir)) {
            state->cache_dir[0] = '\0';
        }
        return;
    }
    if ((root == NULL || *root == '\0') && home != NULL) {
        length = snprintf(state->cache_dir, sizeof(state->cache_dir), "%s/.cache", home);
        if (length <= 0 || (size_t)length >= sizeof(state->cache_dir) || !make_directory(state->cache_dir)) {
            state->cache_dir[0] = '\0';
            return;
        }
    } else if (root != NULL) {
        length = snprintf(state->cache_dir, sizeof(state->cache_dir), "%s", root);
        if (length <= 0 || (size_t)length >= sizeof(state->cache_dir)) {
            state->cache_dir[0] = '\0';
            return;
        }
    } else {
        return;
    }
    size_t used = strlen(state->cache_dir);
    length = snprintf(state->cache_dir + used, sizeof(state->cache_dir) - used, "/sulfur");
    if (length < 0 || (size_t)length >= sizeof(state->cache_dir) - used || !make_directory(state->cache_dir)) {
        state->cache_dir[0] = '\0';
        return;
    }
    used += (size_t)length;
    length = snprintf(state->cache_dir + used, sizeof(state->cache_dir) - used, "/x3d");
    if (length < 0 || (size_t)length >= sizeof(state->cache_dir) - used || !make_directory(state->cache_dir)) {
        state->cache_dir[0] = '\0';
    }
}

static bool source_line(FILE *file, char *line, size_t capacity)
{
    if (fgets(line, (int)capacity, file) == NULL) {
        return false;
    }
    char *newline = strchr(line, '\n');
    if (newline == NULL) {
        return false;
    }
    *newline = '\0';
    return true;
}

static sulfur_status release_scene(gallery *state)
{
    if (state->renderer != NULL) {
        if (state->scene_target != NULL) {
            const sulfur_status status = sulfur_graphics_target_wait(state->scene_target);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        const sulfur_status status = sulfur_graphics_scene_renderer_destroy(state->renderer);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) {
            return status;
        }
        state->renderer = NULL;
    }
    sulfur_scene_instance_destroy(state->instance);
    sulfur_x3d_destroy(state->model);
    state->instance = NULL;
    state->model = NULL;
    return SULFUR_STATUS_SUCCESS;
}

static bool show_document(gallery *state, sulfur_x3d_document *document, sulfur_x3d *model, const char *source)
{
    sulfur_scene_instance *instance = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    if (status == SULFUR_STATUS_SUCCESS && asset->mesh_count != 0) {
        status = sulfur_scene_instance_create(asset, &instance);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_x3d_select_viewpoint(model, instance, 0);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_create(state->graphics, instance, &renderer);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = release_scene(state);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (renderer != NULL) {
            (void)sulfur_graphics_scene_renderer_destroy(renderer);
        }
        sulfur_scene_instance_destroy(instance);
        sulfur_x3d_destroy(model);
        sulfur_x3d_document_destroy(document);
        note(state, true, "Scene preparation failed · %s", sulfur_status_string(status));
        return false;
    }

    sulfur_x3d_document_destroy(state->document);
    state->document = document;
    state->model = model;
    state->instance = instance;
    state->renderer = renderer;
    state->viewpoint = 0;
    state->scene_dirty = true;
    state->inspect = false;
    state->shown = state->selected;
    state->scroll = 0;
    state->last_scroll = 0;
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
    const sulfur_x3d_scene_info *scene = sulfur_x3d_get_scene_info(model);
    const char *milestone = renderer == NULL ? "Parsed only" :
        scene->unsupported_count != 0 ? "Partially supported" : "Rendered";
    if (scene->unsupported_count != 0) {
        const sulfur_x3d_document_diagnostic *unsupported = &scene->first_unsupported;
        note(state, false, "%s · %zu unsupported · %s%s%s at %zu:%zu · %s", milestone, scene->unsupported_count,
            unsupported->node, unsupported->field[0] == '\0' ? "" : ".", unsupported->field,
            unsupported->line, unsupported->column, unsupported->reason);
    } else if (scene->mapping_fallback_count != 0) {
        note(state, false, "%s · %zu mapping fallbacks · %s", milestone, scene->mapping_fallback_count,
            scene->first_mapping_fallback.reason);
    } else {
        note(state, false, "%s · %s", milestone, source);
    }
    printf("X3D %zu/%d %s: %s, version %s, %s, %u meshes\n", state->shown + 1, SCENE_COUNT,
        manifest[state->shown].title, source, info->version, milestone, asset->mesh_count);
    fflush(stdout);
    return true;
}

static void web_config(sulfur_http_config *config, size_t limit)
{
    static const char *const hosts[] = {"www.web3d.org", "web3d.org"};
    sulfur_http_config_default(config);
    config->require_https = true;
    config->allowed_hosts = hosts;
    config->allowed_host_count = sizeof(hosts) / sizeof(*hosts);
    config->max_response_bytes = limit;
}

static sulfur_status fetch_scene_resource(const struct gallery_load *job, const char *url, size_t limit,
    sulfur_http_response *response)
{
    *response = (sulfur_http_response){0};
    if (atomic_load_explicit(&job->cancelled, memory_order_relaxed)) return SULFUR_STATUS_TRANSFER_FAILED;
    sulfur_http_config config;
    web_config(&config, limit);
    config.connect_timeout_ms = 3000;
    config.transfer_timeout_ms = 7000;
    sulfur_http_request *request = NULL;
    sulfur_status status = sulfur_http_get(url, &config, &request);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    do {
        if (atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
            sulfur_http_cancel(request);
            status = SULFUR_STATUS_TRANSFER_FAILED;
            break;
        }
        status = sulfur_http_poll(request, response);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) nanosleep(&(const struct timespec){0, 10000000}, NULL);
    } while (status == SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_http_request_destroy(request);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (response->result == SULFUR_HTTP_RESPONSE_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
    return response->result == SULFUR_HTTP_COMPLETE && response->status_code == 200 && response->size != 0 ?
        SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

static void release_buffer(const void *data, void *user)
{
    (void)user;
    free((void *)data);
}

static sulfur_status read_payload(const char *filename, const char *requested, size_t limit,
    char effective[PATH_MAX], sulfur_asset_resource *output)
{
    *output = (sulfur_asset_resource){0};
    const int fd = open(filename, O_RDONLY | O_CLOEXEC | O_NONBLOCK | (requested != NULL ? O_NOFOLLOW : 0));
    if (fd < 0) return SULFUR_STATUS_TRANSFER_FAILED;
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 1) {
        close(fd);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if ((uintmax_t)info.st_size > (uintmax_t)limit + (requested != NULL ? 2U * PATH_MAX : 0U)) {
        close(fd);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    FILE *file = fdopen(fd, "rb");
    if (file == NULL) {
        close(fd);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    char source[PATH_MAX];
    if (requested == NULL || (source_line(file, source, sizeof(source)) && strcmp(source, requested) == 0 &&
        source_line(file, effective, PATH_MAX))) {
        const off_t start = ftello(file);
        if (start >= 0 && info.st_size > start && (uintmax_t)(info.st_size - start) <= limit) {
            const size_t size = (size_t)(info.st_size - start);
            unsigned char *bytes = malloc(size);
            if (bytes == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else if (fread(bytes, 1, size, file) == size && fgetc(file) == EOF && !ferror(file)) {
                *output = (sulfur_asset_resource){bytes, size, release_buffer, NULL};
                status = SULFUR_STATUS_SUCCESS;
            } else {
                free(bytes);
            }
        } else if (start >= 0 && info.st_size > start) {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
    }
    fclose(file);
    return status;
}

static bool write_cache(const char *filename, const char *requested, const char *effective,
    const void *bytes, size_t size)
{
    char temporary[PATH_MAX];
    if (strlen(requested) >= PATH_MAX - 1 || strlen(effective) >= PATH_MAX - 1 ||
        strpbrk(requested, "\r\n") != NULL || strpbrk(effective, "\r\n") != NULL) return false;
    const int length = snprintf(temporary, sizeof(temporary), "%s.XXXXXX", filename);
    if (length <= 0 || (size_t)length >= sizeof(temporary)) return false;
    const int fd = mkstemp(temporary);
    if (fd < 0) return false;
    FILE *file = fdopen(fd, "wb");
    bool written = false;
    if (file != NULL) {
        written = fprintf(file, "%s\n%s\n", requested, effective) > 0 && fwrite(bytes, 1, size, file) == size;
        written = fclose(file) == 0 && written;
    } else {
        close(fd);
    }
    if (written && rename(temporary, filename) == 0) return true;
    unlink(temporary);
    return false;
}

static bool image_cache_path(const struct gallery_load *job, const char *url, char filename[PATH_MAX])
{
    if (job->cache_dir[0] == '\0') return false;
    sulfur_sha256_digest digest;
    if (sulfur_sha256_single(url, strlen(url), &digest) != SULFUR_STATUS_SUCCESS) return false;
    static const char hex[] = "0123456789abcdef";
    char name[2 * sizeof(digest.bytes) + 1];
    for (size_t i = 0; i < sizeof(digest.bytes); ++i) {
        name[2*i] = hex[digest.bytes[i] >> 4U];
        name[2*i+1] = hex[digest.bytes[i] & 15U];
    }
    name[sizeof(name)-1] = '\0';
    const int length = snprintf(filename, PATH_MAX, "%s/image-%s.cache", job->cache_dir, name);
    return length > 0 && length < PATH_MAX;
}

static sulfur_status resolve_gallery_image(const char *reference, size_t limit, void *user, sulfur_asset_resource *output)
{
    struct gallery_load *job = user;
    enum { MAX_IMAGE_DOWNLOADS = 20, MAX_IMAGE_TRANSFER = 48 << 20 };
    if (atomic_load_explicit(&job->cancelled, memory_order_relaxed)) return SULFUR_STATUS_TRANSFER_FAILED;
    sulfur_http_config config;
    web_config(&config, limit);
    char *url = NULL;
    sulfur_status status = sulfur_http_resolve_url(job->base_url, reference, &config, &url);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    char cache[PATH_MAX], effective[PATH_MAX];
    const bool cached = image_cache_path(job, url, cache);
    status = cached ? read_payload(cache, url, limit, effective, output) : SULFUR_STATUS_TRANSFER_FAILED;
    if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_ALLOCATION_FAILED && job->allow_online) {
        const size_t available = MAX_IMAGE_TRANSFER - job->image_bytes;
        if (job->image_requests < MAX_IMAGE_DOWNLOADS && available != 0) {
            ++job->image_requests;
            sulfur_http_response response;
            status = fetch_scene_resource(job, url, limit < available ? limit : available, &response);
            job->image_bytes += response.size <= available ? response.size : available;
            if (status == SULFUR_STATUS_SUCCESS) {
                if (cached) (void)write_cache(cache, url, response.effective_url != NULL ? response.effective_url : url,
                    response.body, response.size);
                *output = (sulfur_asset_resource){response.body, response.size, release_buffer, NULL};
                response.body = NULL;
            }
            sulfur_http_response_destroy(&response);
        } else {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_ALLOCATION_FAILED && job->fixture_dir[0] != '\0') {
        const char *name = NULL;
        if (strcmp(url, ARCHIVE HEADER "earth-topo.png") == 0) name = "earth-topo.png";
        if (strcmp(url, ARCHIVE HEADER "earth-topo.jpg") == 0) name = "earth-topo.jpg";
        if (name != NULL) {
            char filename[PATH_MAX];
            const int length = snprintf(filename, sizeof(filename), "%s/%s", job->fixture_dir, name);
            if (length > 0 && (size_t)length < sizeof(filename)) status = read_payload(filename, NULL, limit, NULL, output);
        }
    }
    free(url);
    return status;
}

static sulfur_status open_gallery_document(struct gallery_load *job, const char *source, const void *bytes, size_t size,
    const char *label)
{
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.resolve = resolve_gallery_image;
    config.resolve_user = job;
    job->label = label;
    return bytes != NULL ? sulfur_x3d_document_load_memory(bytes, size, source, &config, &job->diagnostic, &job->document) :
        sulfur_x3d_document_load_file(source, &config, &job->diagnostic, &job->document);
}

static void *load_scene_worker(void *user)
{
    struct gallery_load *job = user;
    const struct gallery_entry *entry = &manifest[job->selection];
    sulfur_http_response response = {0};
    char cache[PATH_MAX] = {0};
    const int length = snprintf(cache, sizeof(cache), "%s/%s.cache", job->cache_dir, entry->file);
    const bool cache_available = entry->url != NULL && job->cache_dir[0] != '\0' &&
        length > 0 && (size_t)length < sizeof(cache);
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    if (cache_available && (!job->refresh || job->offline)) {
        sulfur_asset_resource payload;
        status = read_payload(cache, entry->url, MAX_DOCUMENT_BYTES, job->base_url, &payload);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_http_config config;
            web_config(&config, MAX_DOCUMENT_BYTES);
            char *authorized = NULL;
            status = sulfur_http_resolve_url(entry->url, job->base_url, &config, &authorized);
            if (status == SULFUR_STATUS_SUCCESS) {
                snprintf(job->base_url, sizeof(job->base_url), "%s", authorized);
                status = open_gallery_document(job, job->base_url, payload.data, payload.size, "cached XML");
            }
            free(authorized);
            payload.release(payload.data, payload.user);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS && entry->url != NULL && !job->offline &&
        !atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
        status = fetch_scene_resource(job, entry->url, MAX_DOCUMENT_BYTES, &response);
        if (status == SULFUR_STATUS_SUCCESS) {
            snprintf(job->base_url, sizeof(job->base_url), "%s", response.effective_url != NULL ?
                response.effective_url : entry->url);
            job->allow_online = true;
            status = open_gallery_document(job, job->base_url, response.body, response.size, "downloaded XML");
        }
    }
    if (status != SULFUR_STATUS_SUCCESS && job->fixture_dir[0] != '\0' &&
        !atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
        char filename[PATH_MAX];
        const int path_length = snprintf(filename, sizeof(filename), "%s/%s", job->fixture_dir, entry->file);
        if (path_length > 0 && (size_t)path_length < sizeof(filename)) {
            job->allow_online = false;
            if (entry->url != NULL) snprintf(job->base_url, sizeof(job->base_url), "%s", entry->url);
            else snprintf(job->base_url, sizeof(job->base_url), "%s%s", ARCHIVE MATERIALS, entry->file);
            status = open_gallery_document(job, filename, NULL, 0, "bundled XML");
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
        status = sulfur_x3d_document_convert(job->document, &job->diagnostic, &job->model);
        if (status == SULFUR_STATUS_SUCCESS && cache_available && response.body != NULL &&
            strcmp(job->label, "downloaded XML") == 0 &&
            !atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
            (void)write_cache(cache, entry->url, job->base_url, response.body, response.size);
        }
    }
    sulfur_http_response_destroy(&response);
    job->status = status;
    atomic_store_explicit(&job->done, true, memory_order_release);
    return NULL;
}

static void start_scene_load(gallery *state)
{
    state->load_pending = false;
    struct gallery_load *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        note(state, true, "Could not allocate scene load");
        return;
    }
    job->selection = state->selected;
    job->offline = state->offline;
    job->refresh = state->refresh;
    job->allow_online = manifest[job->selection].url != NULL && !job->offline;
    job->label = "X3D";
    atomic_init(&job->done, false);
    atomic_init(&job->cancelled, false);
    memcpy(job->cache_dir, state->cache_dir, sizeof(job->cache_dir));
    memcpy(job->fixture_dir, state->fixture_dir, sizeof(job->fixture_dir));
    if (pthread_create(&job->thread, NULL, load_scene_worker, job) != 0) {
        free(job);
        note(state, true, "Could not start scene load");
        return;
    }
    state->load = job;
}

static void select_scene(gallery *state, size_t selection, bool refresh)
{
    state->selected = selection;
    state->refresh = refresh;
    note(state, false, "Loading X3D and associated images...");
    if (state->load != NULL) {
        atomic_store_explicit(&state->load->cancelled, true, memory_order_relaxed);
        state->load_pending = true;
    } else {
        start_scene_load(state);
    }
}

static void poll_scene_load(gallery *state)
{
    struct gallery_load *job = state->load;
    if (job == NULL || !atomic_load_explicit(&job->done, memory_order_acquire)) return;
    pthread_join(job->thread, NULL);
    state->load = NULL;
    if (!atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
        if (job->status == SULFUR_STATUS_SUCCESS) {
            const bool shown = show_document(state, job->document, job->model, job->label);
            job->document = NULL;
            job->model = NULL;
            if (shown) {
                free(state->shown_load);
                state->shown_load = job;
                job = NULL;
            }
        } else {
            const sulfur_x3d_document_diagnostic *failure = &job->diagnostic;
            note(state, true, "%s at %zu:%zu %s%s%s · %s", job->label, failure->line, failure->column,
                failure->node, failure->field[0] == '\0' ? "" : ".", failure->field,
                failure->reason[0] == '\0' ? sulfur_status_string(job->status) : failure->reason);
        }
    }
    if (job != NULL) {
        sulfur_x3d_destroy(job->model);
        sulfur_x3d_document_destroy(job->document);
        free(job);
    }
    if (state->load_pending) start_scene_load(state);
}

static void fixture_directory(gallery *state)
{
    const char *roots[] = {getenv("RUNFILES_DIR"), getenv("TEST_SRCDIR"), getenv("BUILD_WORKSPACE_DIRECTORY"), "."};
    for (size_t i = 0; i < sizeof(roots) / sizeof(*roots); ++i) {
        if (roots[i] == NULL || *roots[i] == '\0') continue;
        const int length = snprintf(state->fixture_dir, sizeof(state->fixture_dir), "%s/%sexamples/graphics/x3d_fixtures",
            roots[i], i < 2 ? "_main/" : "");
        char sentinel[PATH_MAX];
        if (length > 0 && (size_t)length < sizeof(state->fixture_dir)) {
            const int end = snprintf(sentinel, sizeof(sentinel), "%s/EmptyScene.x3d", state->fixture_dir);
            if (end > 0 && (size_t)end < sizeof(sentinel) && access(sentinel, R_OK) == 0) return;
        }
    }
    state->fixture_dir[0] = '\0';
}

static sulfur_event_flow activated(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    gallery *state = user;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        for (size_t i = 0; i < BUTTON_COUNT; ++i) {
            if (event->control_id != sulfur_ui_control_id(sulfur_ui_button_control(state->buttons[i]))) {
                continue;
            }
            size_t next = state->selected;
            if (i == PREVIOUS) {
                next = (next + SCENE_COUNT - 1) % SCENE_COUNT;
            }
            if (i == NEXT) {
                next = (next + 1) % SCENE_COUNT;
            }
            select_scene(state, next, i == REFRESH);
            break;
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    gallery *state = user;
    if (event->window == state->window) {
        state->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow input_event(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    gallery *state = user;
    if (event->window_id != state->window_id) {
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED && state->renderer != NULL) {
        if (event->control_index == KEY_I) {
            state->inspect = !state->inspect;
            state->redraw = true;
        } else if (event->control_index == KEY_V) {
            const sulfur_x3d_scene_info *scene = sulfur_x3d_get_scene_info(state->model);
            const uint32_t next = (state->viewpoint + 1) % scene->viewpoint_count;
            sulfur_status status = sulfur_x3d_select_viewpoint(state->model, state->instance, next);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_scene_renderer_prepare(state->renderer, SULFUR_DEFORMATION_AUTO);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                state->viewpoint = next;
                state->scene_dirty = true;
                state->redraw = true;
            } else {
                if (sulfur_x3d_select_viewpoint(state->model, state->instance, state->viewpoint) == SULFUR_STATUS_SUCCESS) {
                    (void)sulfur_graphics_scene_renderer_prepare(state->renderer, SULFUR_DEFORMATION_AUTO);
                }
                note(state, true, "Viewpoint change failed · %s", sulfur_status_string(status));
            }
        }
    }
    if (event->kind == SULFUR_INPUT_SCROLLED && event->control_index == 0 && event->value != 0) {
        if (event->value > 0) {
            state->scroll = state->scroll < 3 ? 0 : state->scroll - 3;
        } else {
            state->scroll = state->last_scroll - state->scroll < 3 ? state->last_scroll : state->scroll + 3;
        }
        state->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static const sulfur_graphics_color
    background = {.047f, .067f, .098f, 1},
    panel = {.074f, .106f, .15f, 1},
    divider = {.15f, .22f, .30f, 1},
    bright = {.93f, .96f, 1, 1},
    muted = {.65f, .74f, .84f, 1},
    accent = {.41f, .82f, .80f, 1},
    warning = {1, .73f, .48f, 1};

typedef struct inspector {
    sulfur_graphics_target *target;
    sulfur_status status;
    float x, baseline, width;
    size_t row, offset, capacity;
} inspector;

static void label(inspector *view, sulfur_graphics_color color, float x, float y, float size, float max,
    const char *format, ...)
{
    if (view->status != SULFUR_STATUS_SUCCESS || max <= 0) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    for (size_t i = 0; buffer[i] != '\0'; ++i) {
        if ((unsigned char)buffer[i] < 32) {
            buffer[i] = ' ';
        }
    }
    view->status = sulfur_graphics_draw_text(view->target, buffer, x, y, size, max, color);
}

static void row(inspector *view, sulfur_graphics_color color, unsigned indent, const char *format, ...)
{
    const size_t index = view->row++;
    if (index < view->offset || index - view->offset >= view->capacity) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    const float x = indent > 12 ? 144.0f : 12.0f * indent;
    label(view, color, view->x + x, view->baseline + 21 * (float)(index - view->offset),
        15, view->width - x, "%s", buffer);
}

static void details(gallery *state, inspector *tree, inspector *fields, const sulfur_x3d_info *info)
{
    if (info->node_count == 0) {
        row(tree, muted, 0, "Scene has no nodes");
    }
    for (uint32_t i = 0; i < info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(state->document, i);
        const char *container = node->container_field;
        const char *suffix = !node->recognized ? "   [unsupported]" : "";
        const sulfur_graphics_color color = node->recognized ? bright : warning;
        if (node->use != NULL) {
            const sulfur_x3d_node *target = sulfur_x3d_get_node(state->document, node->use_target);
            row(tree, color, node->depth, "%s USE %s -> #%u%s", node->type, node->use, target->id, suffix);
        } else if (node->def != NULL) {
            row(tree, color, node->depth, "#%u %s DEF %s%s", i, node->type, node->def, suffix);
        } else {
            row(tree, color, node->depth, "%s%s%s%s", node->type,
                container != NULL ? " · " : "", container != NULL ? container : "", suffix);
        }
    }
    for (size_t i = 0; i < info->metadata_count; ++i) {
        const sulfur_x3d_metadata *entry = sulfur_x3d_get_metadata(state->document, i);
        if (entry->kind == SULFUR_X3D_META) {
            row(fields, muted, 0, "%s = %.180s", entry->name, entry->content);
        } else if (entry->kind == SULFUR_X3D_COMPONENT) {
            row(fields, accent, 0, "Component %s · level %d", entry->name, entry->level);
        } else {
            row(fields, accent, 0, "Unit %s · %s x %.10g", entry->category, entry->name, entry->conversion_factor);
        }
    }
    for (uint32_t i = 0; i < info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(state->document, i);
        for (size_t j = 0; j < node->field_count; ++j) {
            const sulfur_x3d_field *field = sulfur_x3d_get_field(state->document, node->first_field + j);
            if (strcmp(field->name, "DEF") == 0 || strcmp(field->name, "USE") == 0) {
                continue;
            }
            row(fields, field->type == SULFUR_X3D_RAW ? warning : muted, 0, "%s.%s = %.180s%s",
                node->type, field->name, field->raw, field->type == SULFUR_X3D_RAW ? "   [raw]" : "");
        }
    }
    if (fields->row == 0) {
        row(fields, muted, 0, "No authored fields or resource URLs");
    }
}

static sulfur_status draw(gallery *state, sulfur_graphics_target *target, const sulfur_window_info *info)
{
    const float width = (float)info->logical_width, height = (float)info->logical_height;
    const float left = GALLERY_MARGIN, middle = width * .46f, panel_top = PANEL_TOP, panel_bottom = height - FOOTER_HEIGHT;
    inspector view = {.target = target, .status = sulfur_graphics_clear(target, background)};
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_set_orthographic(target, 0, width, 0, height);
    }
    const bool inspecting = state->renderer == NULL || state->inspect;
    if (inspecting && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, left, panel_top, width - 2 * left, panel_bottom - panel_top, panel);
    }
    if (inspecting && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, middle, panel_top + 10, 1, panel_bottom - panel_top - 20, divider);
    }
    const struct gallery_entry *entry = &manifest[state->document != NULL ? state->shown : state->selected];
    const float available = width - 2 * left;
    const float filename_x = left + available * .29f, camera_x = left + available * .66f;
    label(&view, bright, 136, 40, 18, width - 270, "%zu / %d   %s",
        state->selected + 1, SCENE_COUNT, manifest[state->selected].title);
    label(&view, accent, left, 77, 15, filename_x - left - 12, state->renderer == NULL ? "%s" : "%s · I Inspect",
        state->renderer == NULL ? "XML inspection" : entry->milestone);
    label(&view, muted, filename_x, 77, 15, camera_x - filename_x - 12, "%s%s",
        state->document != NULL && state->shown != state->selected ? "Previous · " : "", entry->file);
    const sulfur_x3d_info *document = sulfur_x3d_get_info(state->document);
    if (state->renderer != NULL) {
        const sulfur_x3d_scene_info *scene = sulfur_x3d_get_scene_info(state->model);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(state->model);
        uint32_t occurrence;
        if (view.status == SULFUR_STATUS_SUCCESS) {
            view.status = sulfur_x3d_get_viewpoint(state->model, state->viewpoint, &occurrence);
        }
        if (view.status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scene_camera *camera = &asset->cameras[asset->nodes[occurrence].camera];
            label(&view, bright, camera_x, 77, 15, width - left - camera_x, "%sView %u/%u · %s",
                scene->viewpoint_count > 1 ? "V · " : "", state->viewpoint + 1, scene->viewpoint_count, camera->name);
        }
        if (!inspecting) {
            label(&view, muted, left, height - 17, 13, available,
                "%s · X3D %s %s · %u meshes · %u occurrences · %zu unsupported", entry->source,
                document->version, document->profile, asset->mesh_count, asset->node_count, scene->unsupported_count);
        }
    } else if (document != NULL) {
        label(&view, muted, camera_x, 77, 15, width - left - camera_x, "X3D %s · %s · %u nodes",
            document->version, document->profile, document->node_count);
    }
    if (inspecting && document != NULL) {
        label(&view, accent, left + 14, panel_top + 29, 16, middle - left - 22, "Scene hierarchy");
        label(&view, accent, middle + 14, panel_top + 29, 16, width - left - middle - 24,
            "Fields, metadata and resource URLs");
        const size_t rows = (size_t)((panel_bottom - panel_top - 62) / 21);
        inspector tree = {.target = target, .status = view.status, .x = left + 14, .baseline = panel_top + 54,
            .width = middle - left - 24, .offset = state->scroll, .capacity = rows};
        inspector fields = tree;
        fields.x = middle + 14;
        fields.width = width - left - middle - 24;
        details(state, &tree, &fields, document);
        if (view.status == SULFUR_STATUS_SUCCESS) {
            view.status = tree.status != SULFUR_STATUS_SUCCESS ? tree.status : fields.status;
        }
        const size_t longest = tree.row > fields.row ? tree.row : fields.row;
        state->last_scroll = longest > rows ? longest - rows : 0;
        if (state->scroll > state->last_scroll) {
            state->scroll = state->last_scroll;
            state->redraw = true;
        }
        label(&view, muted, left, height - 17, 13, width - 2 * left,
            "%s · %s · %u unsupported nodes, %zu raw fields%s", entry->source, entry->category,
            document->unsupported_nodes, document->unsupported_fields, state->last_scroll == 0 ? "" : " · Scroll for more");
    } else if (state->document == NULL) {
        label(&view, muted, left + 14, panel_top + 31, 16, width - 2 * left - 28, "Waiting for a parsed document");
    }
    label(&view, state->error ? warning : accent, left, height - 43, 15, width - 2 * left, "%s%s",
        state->offline ? "Offline · " : "", state->status);
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_ui_render(state->ui, target, info->display_scale);
    }
    return view.status;
}

static sulfur_status controls(gallery *state, const sulfur_window_info *info)
{
    sulfur_status status = sulfur_ui_set_region(state->ui, info->id, 0, 0, info->logical_width, info->logical_height);
    const sulfur_ui_rect bounds[] = {{GALLERY_MARGIN, 12, 42, 42}, {78, 12, 42, 42},
        {(double)info->logical_width - 122, 12, 98, 42}};
    for (size_t i = 0; i < BUTTON_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_set_bounds(state->buttons[i], bounds[i]);
    }
    const sulfur_window_rect bounds3d = {GALLERY_MARGIN, PANEL_TOP, info->logical_width - 2 * GALLERY_MARGIN,
        info->logical_height - PANEL_TOP - FOOTER_HEIGHT};
    if (status == SULFUR_STATUS_SUCCESS) {
        if (state->scene_pane == NULL) {
            const sulfur_pane_config config = {.bounds = bounds3d, .stacking_order = 1, .buffered = true};
            status = sulfur_pane_create(state->window, &config, &state->scene_pane);
        } else {
            status = sulfur_pane_set_bounds(state->scene_pane, &bounds3d);
        }
        state->scene_bounds = bounds3d;
        state->scene_dirty = true;
    }
    return status;
}

static sulfur_status render_scene(gallery *state)
{
    if (!state->scene_dirty) {
        const sulfur_status reuse = sulfur_pane_frame_reuse(state->scene_pane);
        if (reuse != SULFUR_STATUS_RESOURCE_BUSY) {
            return reuse;
        }
    }

    uint32_t occurrence;
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    sulfur_status status = sulfur_x3d_get_viewpoint(state->model, state->viewpoint, &occurrence);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_camera_prepare(state->instance, occurrence,
            (float)state->scene_bounds.width / (float)state->scene_bounds.height, &draw.camera);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(state->scene_pane, &state->scene_target);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_vec3f rgb = sulfur_x3d_get_scene_info(state->model)->background;
    status = sulfur_graphics_clear(state->scene_target, (sulfur_graphics_color){rgb.x, rgb.y, rgb.z, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_draw(state->renderer, state->scene_target, &draw);
    }
    const sulfur_status end = sulfur_pane_frame_end(state->scene_pane);
    if (status == SULFUR_STATUS_SUCCESS && end == SULFUR_STATUS_SUCCESS) {
        state->scene_dirty = false;
    }
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status frame(gallery *state, sulfur_pane *pane, const sulfur_window_info *info)
{
    sulfur_graphics_target *target;
    sulfur_status status = sulfur_window_frame_begin(state->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_pane_frame_begin(pane, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw(state, target, info);
        const sulfur_status end = sulfur_pane_frame_end(pane);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    const bool show_scene = state->renderer != NULL && !state->inspect;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_visible(state->scene_pane, show_scene);
    }
    if (status == SULFUR_STATUS_SUCCESS && show_scene) {
        status = render_scene(state);
    }
    const sulfur_status end = sulfur_window_frame_end(state->window);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    gallery state = {.redraw = true};
    uint32_t limit = 0;
    const char *cache = NULL;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--offline") == 0) {
            state.offline = true;
        } else if (strcmp(argv[i], "--window") == 0) {
            continue;
        } else if (strcmp(argv[i], "--once") == 0) {
            limit = 1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &limit)) {
            ++i;
        } else if (strcmp(argv[i], "--cache-dir") == 0 && i + 1 < argc && argv[i + 1][0] != '\0') {
            cache = argv[++i];
        } else {
            fputs("Usage: x3d [--offline] [--frames N] [--cache-dir DIRECTORY]\n", stderr);
            return 1;
        }
    }
    set_cache_directory(&state, cache);
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_input_context *input = NULL;
    sulfur_pane *pane = NULL;
    sulfur_window_info info;
    sulfur_window_config window;
    sulfur_window_config_default(&window);
    window.title = "Sulfur X3D Gallery";
    window.width = 1024;
    window.height = 680;
    window.min_width = 650;
    window.min_height = 380;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
#define STEP(expression) if (status == SULFUR_STATUS_SUCCESS) status = (expression)
    STEP(sulfur_event_loop_create(events, NULL, &loop));
    STEP(sulfur_window_context_create(&windows));
    STEP(sulfur_window_attach_event_loop(windows, loop));
    STEP(sulfur_input_context_create(&input));
    STEP(sulfur_window_attach_input(windows, input));
    STEP(sulfur_window_create(windows, &window, &state.window));
    STEP(sulfur_window_context_get_graphics(windows, &state.graphics));
    STEP(sulfur_window_get_default_pane(state.window, &pane));
    STEP(sulfur_window_get_info(state.window, &info));
    if (status == SULFUR_STATUS_SUCCESS) {
        state.window_id = info.id;
        const sulfur_ui_config ui = {.events = events, .loop = loop, .input = input, .graphics = state.graphics,
            .context_id = 1, .window_id = info.id, .width = info.logical_width, .height = info.logical_height};
        status = sulfur_ui_context_create(&ui, &state.ui);
    }
    STEP(sulfur_ui_set_theme(state.ui, SULFUR_UI_THEME_DARK));
    static const char *const arrow_svg[] = {
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='M19 12H5m6-6-6 6 6 6' fill='none' stroke='#eef3ff' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'/></svg>",
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='M5 12h14m-6-6 6 6-6 6' fill='none' stroke='#eef3ff' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'/></svg>",
    };
    static const char *const accessibility[] = {"Previous scene", "Next scene", "Refresh selected scene"};
    for (size_t i = 0; i < BUTTON_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_create(state.ui, &state.buttons[i]);
        if (i == REFRESH) {
            STEP(sulfur_ui_button_set_text(state.buttons[i], "Refresh"));
        } else {
            STEP(sulfur_svg_load_string(arrow_svg[i], &state.arrows[i]));
            STEP(sulfur_ui_button_set_svg_icon(state.buttons[i], state.arrows[i], 22, 22));
            STEP(sulfur_ui_button_set_content_layout(state.buttons[i], SULFUR_UI_CONTENT_IMAGE_ONLY));
            STEP(sulfur_ui_button_set_alignment(state.buttons[i], SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER));
        }
        STEP(sulfur_ui_control_set_accessibility(sulfur_ui_button_control(state.buttons[i]), accessibility[i], NULL));
    }
    sulfur_event_subscription subscription;
    STEP(sulfur_event_on(events, &sulfur_ui_event_type, 0, activated, &state, &subscription));
    STEP(sulfur_event_on(events, &sulfur_window_event_type, 0, window_changed, &state, &subscription));
    STEP(sulfur_event_on(events, &sulfur_input_event_type, 0, input_event, &state, &subscription));
    STEP(controls(&state, &info));
    if (status == SULFUR_STATUS_SUCCESS) {
        fixture_directory(&state);
        select_scene(&state, 0, false);
    }
    uint32_t frames = 0;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(state.window)) {
        sulfur_window_info previous = info;
        status = sulfur_window_get_info(state.window, &info);
        if (status == SULFUR_STATUS_SUCCESS && (info.logical_width != previous.logical_width ||
            info.logical_height != previous.logical_height)) {
            status = controls(&state, &info);
            state.redraw = true;
        }
        const bool finite_render = limit != 0 && state.load == NULL;
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized &&
            (state.redraw || sulfur_ui_is_dirty(state.ui) || finite_render)) {
            state.redraw = false;
            status = frame(&state, pane, &info);
            if (status == SULFUR_STATUS_SUCCESS && finite_render && ++frames >= limit) {
                break;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = finite_render && !info.minimized ? sulfur_event_loop_poll(loop) :
                state.load != NULL || state.redraw ? sulfur_event_loop_wait_timeout(loop, 25000000) :
                sulfur_event_loop_wait(loop);
        }
        size_t pending = 0;
        do {
            STEP(sulfur_event_loop_dispatch(loop, 0, NULL));
            STEP(sulfur_event_pending(events, &pending, NULL));
        } while (status == SULFUR_STATUS_SUCCESS && pending != 0);
        STEP(sulfur_ui_last_error(state.ui));
        poll_scene_load(&state);
    }
#undef STEP
    if (state.load != NULL) {
        atomic_store_explicit(&state.load->cancelled, true, memory_order_relaxed);
        pthread_join(state.load->thread, NULL);
        sulfur_x3d_destroy(state.load->model);
        sulfur_x3d_document_destroy(state.load->document);
        free(state.load);
    }
    const sulfur_status release = release_scene(&state);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = release;
    }
    sulfur_ui_context_destroy(state.ui);
    sulfur_svg_destroy(state.arrows[0]);
    sulfur_svg_destroy(state.arrows[1]);
    sulfur_window_destroy(state.window);
    sulfur_window_context_destroy(windows);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_x3d_document_destroy(state.document);
    free(state.shown_load);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "X3D gallery: %s\n", sulfur_status_string(status));
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
