#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#endif
#include "examples/graphics/gltf_remote.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    MAX_CATALOG_BYTES = 4U << 20,
    MAX_DOCUMENT_BYTES = 128U << 20,
    MAX_MODEL_CACHE_BYTES = 192U << 20,
    MAX_JSON_DEPTH = 64,
    LOAD_DEADLINE_MS = 60000,
};

static const char *const supported_extensions[] = {
    "KHR_mesh_quantization",
    "KHR_meshopt_compression",
    "EXT_meshopt_compression",
    "EXT_mesh_gpu_instancing",
    "EXT_texture_webp",
    "KHR_texture_basisu",
    "KHR_draco_mesh_compression",
    "KHR_texture_transform",
    "KHR_materials_unlit",
    "KHR_lights_punctual",
    "KHR_materials_emissive_strength",
    "KHR_materials_ior",
    "KHR_materials_specular",
    "KHR_materials_clearcoat",
    "KHR_materials_sheen",
    "KHR_materials_anisotropy",
    "KHR_materials_transmission",
    "KHR_materials_volume",
    "KHR_materials_iridescence",
    "KHR_materials_dispersion",
    "KHR_materials_variants",
    "KHR_animation_pointer",
    "KHR_materials_pbrSpecularGlossiness",
    "KHR_node_visibility",
    "KHR_materials_diffuse_transmission",
    "KHR_materials_scatter",
    "KHR_xmp_json_ld",
};

void gltf_remote_http_config(sulfur_http_configuration *config)
{
    static const char *const hosts[] = {"raw.githubusercontent.com"};
    sulfur_http_configuration_default(config);
    config->require_https = true;
    config->no_cache = false;
    config->allowed_hosts = hosts;
    config->allowed_host_count = sizeof(hosts) / sizeof(*hosts);
    config->max_response_bytes = MAX_DOCUMENT_BYTES;
    config->connect_timeout_ms = 5000;
    config->transfer_timeout_ms = 20000;
}

bool gltf_extension_supported(const char *name)
{
    if (name == NULL) {
        return false;
    }
    for (size_t i = 0; i < sizeof(supported_extensions) / sizeof(*supported_extensions); ++i) {
        if (strcmp(name, supported_extensions[i]) == 0) {
            return true;
        }
    }
    return false;
}

const char *const *gltf_supported_extensions(size_t *count)
{
    if (count != NULL) {
        *count = sizeof(supported_extensions) / sizeof(*supported_extensions);
    }
    return supported_extensions;
}

static uint64_t remote_time_ms(void)
{
    struct timespec now;
    if (sulfur_monotonic_time(&now) != 0) {
        return 0;
    }
    return (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U;
}

static bool remote_load_expired(const gltf_remote_scene *job)
{
    return job->deadline_ms != 0 && remote_time_ms() >= job->deadline_ms;
}

static bool remote_cancelled(void *user)
{
    const gltf_remote_scene *job = user;
    return (job->cancelled != NULL && job->cancelled(job->cancel_user)) || remote_load_expired(job);
}

static char *dup_range(const char *text, size_t length)
{
    char *copy = malloc(length + 1U);
    if (copy != NULL) {
        if (length != 0U) {
            memcpy(copy, text, length);
        }
        copy[length] = '\0';
    }
    return copy;
}

typedef struct json_reader {
    const char *text;
    size_t size;
    size_t pos;
    unsigned depth;
} json_reader;

static void json_skip_ws(json_reader *r)
{
    while (r->pos < r->size) {
        const char c = r->text[r->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++r->pos;
        } else {
            break;
        }
    }
}

static bool json_consume(json_reader *r, char ch)
{
    json_skip_ws(r);
    if (r->pos < r->size && r->text[r->pos] == ch) {
        ++r->pos;
        return true;
    }
    return false;
}

static bool parse_hex4(const char *p, uint32_t *out)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned char c = (unsigned char)p[i];
        uint32_t digit;
        if (c >= '0' && c <= '9') {
            digit = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = 10U + (uint32_t)(c - 'a');
        } else if (c >= 'A' && c <= 'F') {
            digit = 10U + (uint32_t)(c - 'A');
        } else {
            return false;
        }
        value = (value << 4) | digit;
    }
    *out = value;
    return true;
}

static bool append_utf8(char **buffer, size_t *length, size_t *capacity, uint32_t cp)
{
    char encoded[4];
    size_t count = 0;
    if (cp <= 0x7FU) {
        encoded[count++] = (char)cp;
    } else if (cp <= 0x7FFU) {
        encoded[count++] = (char)(0xC0U | (cp >> 6));
        encoded[count++] = (char)(0x80U | (cp & 0x3FU));
    } else if (cp <= 0xFFFFU) {
        encoded[count++] = (char)(0xE0U | (cp >> 12));
        encoded[count++] = (char)(0x80U | ((cp >> 6) & 0x3FU));
        encoded[count++] = (char)(0x80U | (cp & 0x3FU));
    } else if (cp <= 0x10FFFFU) {
        encoded[count++] = (char)(0xF0U | (cp >> 18));
        encoded[count++] = (char)(0x80U | ((cp >> 12) & 0x3FU));
        encoded[count++] = (char)(0x80U | ((cp >> 6) & 0x3FU));
        encoded[count++] = (char)(0x80U | (cp & 0x3FU));
    } else {
        encoded[count++] = '?';
    }
    if (*length + count + 1U > *capacity) {
        size_t next = *capacity == 0 ? 64U : *capacity * 2U;
        while (next < *length + count + 1U) {
            if (next > SIZE_MAX / 2U) {
                return false;
            }
            next *= 2U;
        }
        char *grown = realloc(*buffer, next);
        if (grown == NULL) {
            return false;
        }
        *buffer = grown;
        *capacity = next;
    }
    memcpy(*buffer + *length, encoded, count);
    *length += count;
    (*buffer)[*length] = '\0';
    return true;
}

static bool json_decode_utf8(json_reader *r, unsigned char lead, uint32_t *cp)
{
    unsigned need;
    uint32_t minimum, value;
    if ((lead & 0xE0U) == 0xC0U) {
        need = 1U;
        value = lead & 0x1FU;
        minimum = 0x80U;
    } else if ((lead & 0xF0U) == 0xE0U) {
        need = 2U;
        value = lead & 0x0FU;
        minimum = 0x800U;
    } else if ((lead & 0xF8U) == 0xF0U && lead <= 0xF4U) {
        need = 3U;
        value = lead & 0x07U;
        minimum = 0x10000U;
    } else {
        return false;
    }
    if (r->size - r->pos < need) {
        return false;
    }
    for (unsigned i = 0U; i < need; ++i) {
        const unsigned char continuation = (unsigned char)r->text[r->pos];
        if ((continuation & 0xC0U) != 0x80U) {
            return false;
        }
        ++r->pos;
        value = (value << 6) | (uint32_t)(continuation & 0x3FU);
    }
    if (value < minimum || value > 0x10FFFFU || (value >= 0xD800U && value <= 0xDFFFU)) {
        return false;
    }
    *cp = value;
    return true;
}

static bool json_parse_string(json_reader *r, char **out)
{
    json_skip_ws(r);
    if (r->pos >= r->size || r->text[r->pos] != '"') {
        return false;
    }
    ++r->pos;
    char *buffer = NULL;
    size_t length = 0, capacity = 0;
    if (!append_utf8(&buffer, &length, &capacity, 0)) {
        return false;
    }
    length = 0;
    buffer[0] = '\0';
    while (r->pos < r->size) {
        const unsigned char c = (unsigned char)r->text[r->pos++];
        if (c == '"') {
            if (out != NULL) {
                *out = buffer;
            } else {
                free(buffer);
            }
            return true;
        }
        if (c < 0x20U) {
            free(buffer);
            return false;
        }
        if (c != '\\') {
            uint32_t cp = c;
            if (c >= 0x80U && !json_decode_utf8(r, c, &cp)) {
                free(buffer);
                return false;
            }
            if (out != NULL && !append_utf8(&buffer, &length, &capacity, cp)) {
                free(buffer);
                return false;
            }
            continue;
        }
        if (r->pos >= r->size) {
            free(buffer);
            return false;
        }
        const char esc = r->text[r->pos++];
        uint32_t cp = 0;
        switch (esc) {
        case '"': cp = '"'; break;
        case '\\': cp = '\\'; break;
        case '/': cp = '/'; break;
        case 'b': cp = '\b'; break;
        case 'f': cp = '\f'; break;
        case 'n': cp = '\n'; break;
        case 'r': cp = '\r'; break;
        case 't': cp = '\t'; break;
        case 'u':
            if (r->size - r->pos < 4U || !parse_hex4(r->text + r->pos, &cp)) {
                free(buffer);
                return false;
            }
            r->pos += 4U;
            if (cp >= 0xD800U && cp <= 0xDBFFU && r->size - r->pos >= 6U &&
                r->text[r->pos] == '\\' && r->text[r->pos + 1] == 'u') {
                uint32_t low = 0;
                if (parse_hex4(r->text + r->pos + 2, &low) && low >= 0xDC00U && low <= 0xDFFFU) {
                    r->pos += 6U;
                    cp = 0x10000U + (((cp - 0xD800U) << 10) | (low - 0xDC00U));
                }
            }
            break;
        default:
            free(buffer);
            return false;
        }
        if (out != NULL && !append_utf8(&buffer, &length, &capacity, cp)) {
            free(buffer);
            return false;
        }
    }
    free(buffer);
    return false;
}

static bool json_parse_u64(json_reader *r, uint64_t *out)
{
    json_skip_ws(r);
    if (r->pos >= r->size || !isdigit((unsigned char)r->text[r->pos])) {
        return false;
    }
    uint64_t value = 0;
    while (r->pos < r->size && isdigit((unsigned char)r->text[r->pos])) {
        const uint64_t digit = (uint64_t)(r->text[r->pos++] - '0');
        if (value > (UINT64_MAX - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
    }
    if (out != NULL) {
        *out = value;
    }
    return true;
}

static bool json_skip_value(json_reader *r)
{
    json_skip_ws(r);
    if (r->pos >= r->size || r->depth >= MAX_JSON_DEPTH) {
        return false;
    }
    const char c = r->text[r->pos];
    if (c == '"') {
        return json_parse_string(r, NULL);
    }
    if (c == '{') {
        ++r->pos;
        ++r->depth;
        if (json_consume(r, '}')) {
            --r->depth;
            return true;
        }
        for (;;) {
            if (!json_parse_string(r, NULL) || !json_consume(r, ':') || !json_skip_value(r)) {
                --r->depth;
                return false;
            }
            if (json_consume(r, ',')) {
                continue;
            }
            const bool closed = json_consume(r, '}');
            --r->depth;
            return closed;
        }
    }
    if (c == '[') {
        ++r->pos;
        ++r->depth;
        if (json_consume(r, ']')) {
            --r->depth;
            return true;
        }
        for (;;) {
            if (!json_skip_value(r)) {
                --r->depth;
                return false;
            }
            if (json_consume(r, ',')) {
                continue;
            }
            const bool closed = json_consume(r, ']');
            --r->depth;
            return closed;
        }
    }
    if (c == 't' && r->size - r->pos >= 4U && memcmp(r->text + r->pos, "true", 4U) == 0) {
        r->pos += 4U;
        return true;
    }
    if (c == 'f' && r->size - r->pos >= 5U && memcmp(r->text + r->pos, "false", 5U) == 0) {
        r->pos += 5U;
        return true;
    }
    if (c == 'n' && r->size - r->pos >= 4U && memcmp(r->text + r->pos, "null", 4U) == 0) {
        r->pos += 4U;
        return true;
    }
    if (c == '-' || isdigit((unsigned char)c)) {
        if (c == '-') {
            ++r->pos;
        }
        if (r->pos >= r->size || !isdigit((unsigned char)r->text[r->pos])) {
            return false;
        }
        while (r->pos < r->size && isdigit((unsigned char)r->text[r->pos])) {
            ++r->pos;
        }
        if (r->pos < r->size && r->text[r->pos] == '.') {
            ++r->pos;
            if (r->pos >= r->size || !isdigit((unsigned char)r->text[r->pos])) {
                return false;
            }
            while (r->pos < r->size && isdigit((unsigned char)r->text[r->pos])) {
                ++r->pos;
            }
        }
        if (r->pos < r->size && (r->text[r->pos] == 'e' || r->text[r->pos] == 'E')) {
            ++r->pos;
            if (r->pos < r->size && (r->text[r->pos] == '+' || r->text[r->pos] == '-')) {
                ++r->pos;
            }
            if (r->pos >= r->size || !isdigit((unsigned char)r->text[r->pos])) {
                return false;
            }
            while (r->pos < r->size && isdigit((unsigned char)r->text[r->pos])) {
                ++r->pos;
            }
        }
        return true;
    }
    return false;
}

static bool push_string(char ***list, size_t *count, char *value)
{
    if (*count > SIZE_MAX / sizeof(**list) - 1U) {
        free(value);
        return false;
    }
    char **grown = realloc(*list, (*count + 1U) * sizeof(**list));
    if (grown == NULL) {
        free(value);
        return false;
    }
    grown[*count] = value;
    *list = grown;
    ++(*count);
    return true;
}

static void free_string_list(char **list, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        free(list[i]);
    }
    free(list);
}

static int variant_priority(const char *kind)
{
    static const char *const order[] = {
        "glTF",
        "glTF-Binary",
        "glTF-Embedded",
        "glTF-Draco",
        "glTF-KTX-BasisU",
        "glTF-Quantized",
        "glTF-Meshopt",
    };
    for (size_t i = 0; i < sizeof(order) / sizeof(*order); ++i) {
        if (strcmp(kind, order[i]) == 0) {
            return (int)i;
        }
    }
    return (int)(sizeof(order) / sizeof(*order));
}

static int compare_variants(const void *lhs, const void *rhs)
{
    const gltf_catalog_variant *a = lhs;
    const gltf_catalog_variant *b = rhs;
    const int pa = variant_priority(a->kind);
    const int pb = variant_priority(b->kind);
    if (pa != pb) {
        return pa < pb ? -1 : 1;
    }
    return strcmp(a->kind, b->kind);
}

static void free_catalog_entry(gltf_catalog_entry *entry)
{
    free(entry->name);
    free(entry->label);
    free(entry->tags);
    for (size_t i = 0; i < entry->variant_count; ++i) {
        free(entry->variants[i].kind);
        free(entry->variants[i].filename);
    }
    free(entry->variants);
    *entry = (gltf_catalog_entry){0};
}

void gltf_catalog_destroy(gltf_catalog *catalog)
{
    if (catalog == NULL) {
        return;
    }
    for (size_t i = 0; i < catalog->count; ++i) {
        free_catalog_entry(&catalog->entries[i]);
    }
    free(catalog->entries);
    free(catalog->base_url);
    *catalog = (gltf_catalog){0};
}

static bool add_catalog_variant(gltf_catalog_entry *entry, char *kind, char *filename)
{
    if (kind == NULL || filename == NULL) {
        free(kind);
        free(filename);
        return false;
    }
    gltf_catalog_variant *grown = realloc(entry->variants, (entry->variant_count + 1U) * sizeof(*grown));
    if (grown == NULL) {
        free(kind);
        free(filename);
        return false;
    }
    grown[entry->variant_count++] = (gltf_catalog_variant){.kind = kind, .filename = filename};
    entry->variants = grown;
    return true;
}

static sulfur_status append_fallback_entry(gltf_catalog *catalog, const char *name, const char *label,
    const char *tags, bool has_gltf, bool has_glb, bool has_draco, bool has_ktx)
{
    gltf_catalog_entry entry = {0};
    entry.name = strdup(name);
    entry.label = strdup(label);
    entry.tags = strdup(tags);
    if (entry.name == NULL || entry.label == NULL || entry.tags == NULL) {
        free_catalog_entry(&entry);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    char filename[160];
    if (has_gltf) {
        snprintf(filename, sizeof(filename), "%s.gltf", name);
        if (!add_catalog_variant(&entry, strdup("glTF"), strdup(filename))) {
            free_catalog_entry(&entry);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (has_glb) {
        snprintf(filename, sizeof(filename), "%s.glb", name);
        if (!add_catalog_variant(&entry, strdup("glTF-Binary"), strdup(filename))) {
            free_catalog_entry(&entry);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (has_draco) {
        snprintf(filename, sizeof(filename), "%s.gltf", name);
        if (!add_catalog_variant(&entry, strdup("glTF-Draco"), strdup(filename))) {
            free_catalog_entry(&entry);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (has_ktx) {
        snprintf(filename, sizeof(filename), "%s.gltf", name);
        if (!add_catalog_variant(&entry, strdup("glTF-KTX-BasisU"), strdup(filename))) {
            free_catalog_entry(&entry);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    gltf_catalog_entry *grown = realloc(catalog->entries, (catalog->count + 1U) * sizeof(*grown));
    if (grown == NULL) {
        free_catalog_entry(&entry);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    grown[catalog->count++] = entry;
    catalog->entries = grown;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status gltf_catalog_init_fallback(gltf_catalog *catalog, const char *base_url)
{
    if (catalog == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    gltf_catalog_destroy(catalog);
    const char *root = base_url != NULL && base_url[0] != '\0' ? base_url : GLTF_SAMPLE_ASSETS_BASE_URL;
    catalog->base_url = strdup(root);
    if (catalog->base_url == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    static const struct {
        const char *name;
        const char *label;
        const char *tags;
        bool gltf, glb, draco, ktx;
    } curated[] = {
        {"DamagedHelmet", "Damaged Helmet", "core · pbr", true, true, false, false},
        {"Avocado", "Avocado", "core · pbr", true, true, true, false},
        {"Box", "Box", "core · geometry", true, true, false, false},
        {"BoxTextured", "Box Textured", "core · texture", true, true, false, false},
        {"BoxAnimated", "Box Animated", "core · animation", true, true, false, false},
        {"CesiumMan", "Cesium Man", "core · skinning · animation", true, true, true, false},
        {"CesiumMilkTruck", "Cesium Milk Truck", "core · animation", true, true, true, false},
        {"BrainStem", "BrainStem", "core · skinning · animation", true, true, true, false},
        {"Fox", "Fox", "core · skinning · animation", true, true, false, false},
        {"MaterialsVariantsShoe", "Materials Variants Shoe", "extension · KHR_materials_variants", true, true, false, false},
        {"Cameras", "Cameras", "core · cameras", true, false, false, false},
        {"LightsPunctualLamp", "Lights Punctual Lamp", "extension · KHR_lights_punctual", true, true, false, false},
        {"AntiqueCamera", "Antique Camera", "core · pbr", true, true, false, false},
        {"FlightHelmet", "Flight Helmet", "core · pbr", true, false, false, true},
        {"WaterBottle", "Water Bottle", "core · pbr", true, true, true, false},
        {"Lantern", "Lantern", "core · pbr", true, true, true, false},
        {"BoomBox", "Boom Box", "core · pbr", true, true, true, false},
        {"Duck", "Duck", "core · camera", true, true, true, false},
        {"ABeautifulGame", "A Beautiful Game", "extension · transmission · volume", true, false, false, false},
        {"ToyCar", "Toy Car", "extension · clearcoat · sheen · transmission", true, true, false, false},
        {"MosquitoInAmber", "Mosquito in Amber", "extension · transmission · volume · ior", true, true, false, false},
        {"DragonAttenuation", "Dragon Attenuation", "extension · transmission · volume", true, true, false, false},
        {"IridescenceLamp", "Iridescence Lamp", "extension · iridescence", true, true, false, false},
        {"SheenChair", "Sheen Chair", "extension · sheen · variants", true, true, false, false},
        {"ClearCoatTest", "ClearCoat Test", "extension · clearcoat", true, true, false, false},
        {"AnisotropyBarnLamp", "Anisotropy Barn Lamp", "extension · anisotropy", true, true, false, false},
        {"CarConcept", "Car Concept", "extension · clearcoat · transmission · variants", true, true, false, false},
        {"StainedGlassLamp", "Stained Glass Lamp", "extension · variants · transmission", true, false, false, false},
        {"AnimatedMorphCube", "Animated Morph Cube", "core · morph · animation", true, true, false, false},
        {"MorphPrimitivesTest", "Morph Primitives Test", "core · morph · animation", true, true, false, false},
        {"RiggedSimple", "Rigged Simple", "core · skinning · animation", true, true, false, false},
        {"InterpolationTest", "Interpolation Test", "core · animation", true, true, false, false},
        {"MultiUVTest", "Multi UV Test", "core · texcoord", true, true, false, false},
        {"TextureTransformMultiTest", "Texture Transform Multi Test", "extension · KHR_texture_transform", true, true, false, false},
        {"UnlitTest", "Unlit Test", "extension · KHR_materials_unlit", true, true, false, false},
        {"SimpleInstancing", "Simple Instancing", "extension · EXT_mesh_gpu_instancing", true, false, false, false},
        {"PotOfCoalsAnimationPointer", "Pot of Coals (Animation Pointer)", "extension · KHR_animation_pointer", true, true, false, false},
        {"SciFiHelmet", "Sci-Fi Helmet", "core · pbr", true, false, false, false},
        {"Sponza", "Sponza", "core · architecture", true, false, false, false},
        {"BarramundiFish", "Barramundi Fish", "core · pbr", true, true, true, false},
        {"Corset", "Corset", "core · pbr", true, true, true, false},
        {"Buggy", "Buggy", "core · complex", true, true, true, false},
        {"2CylinderEngine", "2-Cylinder Engine", "core · animation", true, true, true, false},
        {"Suzanne", "Suzanne", "core · geometry", true, false, false, false},
    };
    for (size_t i = 0; i < sizeof(curated) / sizeof(*curated); ++i) {
        const sulfur_status status = append_fallback_entry(catalog, curated[i].name, curated[i].label,
            curated[i].tags, curated[i].gltf, curated[i].glb, curated[i].draco, curated[i].ktx);
        if (status != SULFUR_STATUS_SUCCESS) {
            gltf_catalog_destroy(catalog);
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool parse_tags_array(json_reader *r, char **out)
{
    if (!json_consume(r, '[')) {
        return false;
    }
    char *joined = NULL;
    size_t used = 0, capacity = 0;
    if (json_consume(r, ']')) {
        *out = strdup("");
        return *out != NULL;
    }
    for (;;) {
        char *tag = NULL;
        if (!json_parse_string(r, &tag)) {
            free(joined);
            return false;
        }
        const size_t tag_len = strlen(tag);
        const char *sep = used == 0 ? "" : " · ";
        const size_t sep_len = strlen(sep);
        if (used + sep_len + tag_len + 1U > capacity) {
            size_t next = capacity == 0 ? 64U : capacity * 2U;
            while (next < used + sep_len + tag_len + 1U) {
                next *= 2U;
            }
            char *grown = realloc(joined, next);
            if (grown == NULL) {
                free(tag);
                free(joined);
                return false;
            }
            joined = grown;
            capacity = next;
        }
        memcpy(joined + used, sep, sep_len);
        used += sep_len;
        memcpy(joined + used, tag, tag_len);
        used += tag_len;
        joined[used] = '\0';
        free(tag);
        if (json_consume(r, ',')) {
            continue;
        }
        if (!json_consume(r, ']')) {
            free(joined);
            return false;
        }
        *out = joined != NULL ? joined : strdup("");
        return *out != NULL;
    }
}

static bool parse_variants_object(json_reader *r, gltf_catalog_entry *entry)
{
    if (!json_consume(r, '{')) {
        return false;
    }
    if (json_consume(r, '}')) {
        return true;
    }
    for (;;) {
        char *kind = NULL;
        char *filename = NULL;
        if (!json_parse_string(r, &kind) || !json_consume(r, ':') || !json_parse_string(r, &filename)) {
            free(kind);
            free(filename);
            return false;
        }
        if (!add_catalog_variant(entry, kind, filename)) {
            return false;
        }
        if (json_consume(r, ',')) {
            continue;
        }
        if (!json_consume(r, '}')) {
            return false;
        }
        if (entry->variant_count > 1U) {
            qsort(entry->variants, entry->variant_count, sizeof(*entry->variants), compare_variants);
        }
        return true;
    }
}

static bool parse_catalog_object(json_reader *r, gltf_catalog_entry *entry)
{
    *entry = (gltf_catalog_entry){0};
    if (!json_consume(r, '{')) {
        return false;
    }
    if (json_consume(r, '}')) {
        return true;
    }
    for (;;) {
        char *key = NULL;
        if (!json_parse_string(r, &key) || !json_consume(r, ':')) {
            free(key);
            free_catalog_entry(entry);
            return false;
        }
        bool ok = true;
        if (strcmp(key, "name") == 0) {
            free(entry->name);
            entry->name = NULL;
            ok = json_parse_string(r, &entry->name);
        } else if (strcmp(key, "label") == 0) {
            free(entry->label);
            entry->label = NULL;
            ok = json_parse_string(r, &entry->label);
        } else if (strcmp(key, "tags") == 0) {
            free(entry->tags);
            entry->tags = NULL;
            ok = parse_tags_array(r, &entry->tags);
        } else if (strcmp(key, "variants") == 0) {
            ok = parse_variants_object(r, entry);
        } else {
            ok = json_skip_value(r);
        }
        free(key);
        if (!ok) {
            free_catalog_entry(entry);
            return false;
        }
        if (json_consume(r, ',')) {
            continue;
        }
        if (!json_consume(r, '}')) {
            free_catalog_entry(entry);
            return false;
        }
        return true;
    }
}

sulfur_status gltf_catalog_parse_json(const char *json, size_t size, const char *base_url, gltf_catalog *catalog)
{
    if (json == NULL || size == 0U || catalog == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (size >= 3U && (unsigned char)json[0] == 0xEFU && (unsigned char)json[1] == 0xBBU &&
        (unsigned char)json[2] == 0xBFU) {
        json += 3U;
        size -= 3U;
    }
    gltf_catalog parsed = {0};
    const char *root = base_url != NULL && base_url[0] != '\0' ? base_url : GLTF_SAMPLE_ASSETS_BASE_URL;
    parsed.base_url = strdup(root);
    if (parsed.base_url == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    json_reader r = {.text = json, .size = size};
    if (!json_consume(&r, '[')) {
        gltf_catalog_destroy(&parsed);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!json_consume(&r, ']')) {
        for (;;) {
            gltf_catalog_entry entry = {0};
            if (!parse_catalog_object(&r, &entry)) {
                gltf_catalog_destroy(&parsed);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (entry.name != NULL && entry.name[0] != '\0' && entry.variant_count != 0U) {
                if (entry.label == NULL || entry.label[0] == '\0') {
                    free(entry.label);
                    entry.label = strdup(entry.name);
                }
                if (entry.tags == NULL) {
                    entry.tags = strdup("glTF 2.0");
                }
                gltf_catalog_entry *grown = realloc(parsed.entries, (parsed.count + 1U) * sizeof(*grown));
                if (grown == NULL || entry.label == NULL || entry.tags == NULL) {
                    free_catalog_entry(&entry);
                    gltf_catalog_destroy(&parsed);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                grown[parsed.count++] = entry;
                parsed.entries = grown;
            } else {
                free_catalog_entry(&entry);
            }
            if (json_consume(&r, ',')) {
                continue;
            }
            if (!json_consume(&r, ']')) {
                gltf_catalog_destroy(&parsed);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            break;
        }
    }
    if (parsed.count == 0U) {
        gltf_catalog_destroy(&parsed);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    parsed.from_remote_index = true;
    gltf_catalog_destroy(catalog);
    *catalog = parsed;
    return SULFUR_STATUS_SUCCESS;
}

static bool is_remote_url(const char *location)
{
    return location != NULL && (strncasecmp(location, "https:", 6U) == 0 ||
        strncasecmp(location, "http:", 5U) == 0 || strncmp(location, "//", 2U) == 0);
}

sulfur_status gltf_catalog_fetch(const sulfur_http_configuration *http, const char *index_url,
    bool (*cancelled)(void *), void *cancel_user, gltf_catalog *catalog, char diagnostic[256])
{
    if (diagnostic != NULL) {
        diagnostic[0] = '\0';
    }
    if (catalog == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const char *target = index_url != NULL && index_url[0] != '\0' ? index_url : GLTF_SAMPLE_ASSETS_INDEX_URL;
    const sulfur_asset_load_options options = {
        .http = is_remote_url(target) ? http : NULL,
        .cancelled = cancelled, .cancel_user = cancel_user, .max_duration_ms = 15000,
    };
    sulfur_asset_resource resource = {0};
    sulfur_asset_location location = {0};
    sulfur_status status = sulfur_asset_resolve(NULL, target, MAX_CATALOG_BYTES, &options, &resource, &location);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic != NULL) {
            snprintf(diagnostic, 256, "%s",
                location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        }
        return status;
    }
    const char *effective = location.effective != NULL ? location.effective :
        location.resolved != NULL ? location.resolved : target;
    const char *slash = strrchr(effective, '/');
    char *base = slash != NULL ? dup_range(effective, (size_t)(slash - effective) + 1U) :
        strdup(GLTF_SAMPLE_ASSETS_BASE_URL);
    if (base == NULL) {
        sulfur_asset_resource_release(&resource);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    status = gltf_catalog_parse_json((const char *)resource.data, resource.size, base, catalog);
    if (status != SULFUR_STATUS_SUCCESS && diagnostic != NULL) {
        snprintf(diagnostic, 256, "Invalid model-index.json catalog format");
    }
    free(base);
    sulfur_asset_resource_release(&resource);
    return status;
}

static bool append_url_component(char *buffer, size_t capacity, size_t *used, const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const unsigned char c = (unsigned char)text[i];
        const bool unreserved = isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/';
        if (unreserved) {
            if (*used + 1U >= capacity) {
                return false;
            }
            buffer[(*used)++] = (char)c;
        } else {
            if (*used + 3U >= capacity) {
                return false;
            }
            buffer[(*used)++] = '%';
            buffer[(*used)++] = hex[c >> 4];
            buffer[(*used)++] = hex[c & 0x0FU];
        }
    }
    buffer[*used] = '\0';
    return true;
}

bool gltf_catalog_model_url(const gltf_catalog *catalog, size_t model_index, size_t variant_index,
    char *buffer, size_t capacity)
{
    if (catalog == NULL || buffer == NULL || capacity == 0U || model_index >= catalog->count) {
        return false;
    }
    const gltf_catalog_entry *entry = &catalog->entries[model_index];
    if (variant_index >= entry->variant_count) {
        return false;
    }
    const gltf_catalog_variant *variant = &entry->variants[variant_index];
    const char *base = catalog->base_url != NULL ? catalog->base_url : GLTF_SAMPLE_ASSETS_BASE_URL;
    const size_t base_len = strlen(base);
    if (base_len + 4U >= capacity) {
        return false;
    }
    memcpy(buffer, base, base_len);
    size_t used = base_len;
    if (used > 0U && buffer[used - 1U] != '/') {
        buffer[used++] = '/';
    }
    buffer[used] = '\0';
    if (!append_url_component(buffer, capacity, &used, entry->name)) {
        return false;
    }
    if (used + 1U >= capacity) {
        return false;
    }
    buffer[used++] = '/';
    buffer[used] = '\0';
    if (!append_url_component(buffer, capacity, &used, variant->kind)) {
        return false;
    }
    if (used + 1U >= capacity) {
        return false;
    }
    buffer[used++] = '/';
    buffer[used] = '\0';
    return append_url_component(buffer, capacity, &used, variant->filename);
}

size_t gltf_catalog_find_model(const gltf_catalog *catalog, const char *query)
{
    if (catalog == NULL || query == NULL || query[0] == '\0') {
        return SIZE_MAX;
    }
    for (size_t i = 0; i < catalog->count; ++i) {
        if (strcasecmp(catalog->entries[i].name, query) == 0 ||
            strcasecmp(catalog->entries[i].label, query) == 0) {
            return i;
        }
    }
    if (query[0] >= '1' && query[0] <= '9') {
        char *end = NULL;
        const unsigned long index = strtoul(query, &end, 10);
        if (end != query && *end == '\0' && index >= 1UL && index <= catalog->count) {
            return (size_t)(index - 1UL);
        }
    }
    return SIZE_MAX;
}

size_t gltf_catalog_find_variant(const gltf_catalog_entry *entry, const char *preferred)
{
    if (entry == NULL || entry->variant_count == 0U) {
        return 0U;
    }
    if (preferred != NULL && preferred[0] != '\0') {
        for (size_t i = 0; i < entry->variant_count; ++i) {
            if (strcasecmp(entry->variants[i].kind, preferred) == 0) {
                return i;
            }
        }
    }
    return 0U;
}

static uint32_t read_le32(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static bool parse_string_array(json_reader *r, char ***out_list, size_t *out_count)
{
    if (!json_consume(r, '[')) {
        return false;
    }
    if (json_consume(r, ']')) {
        return true;
    }
    for (;;) {
        char *item = NULL;
        if (!json_parse_string(r, &item)) {
            return false;
        }
        if (!push_string(out_list, out_count, item)) {
            return false;
        }
        if (json_consume(r, ',')) {
            continue;
        }
        return json_consume(r, ']');
    }
}

static bool parse_asset_object(json_reader *r, gltf_metadata *meta)
{
    if (!json_consume(r, '{')) {
        return false;
    }
    if (json_consume(r, '}')) {
        return true;
    }
    for (;;) {
        char *key = NULL;
        if (!json_parse_string(r, &key) || !json_consume(r, ':')) {
            free(key);
            return false;
        }
        bool ok = true;
        if (strcmp(key, "version") == 0 || strcmp(key, "minVersion") == 0 ||
            strcmp(key, "generator") == 0 || strcmp(key, "copyright") == 0) {
            char *value = NULL;
            ok = json_parse_string(r, &value);
            if (ok && value != NULL) {
                if (strcmp(key, "version") == 0) {
                    snprintf(meta->version, sizeof(meta->version), "%s", value);
                } else if (strcmp(key, "minVersion") == 0) {
                    snprintf(meta->min_version, sizeof(meta->min_version), "%s", value);
                } else if (strcmp(key, "generator") == 0) {
                    snprintf(meta->generator, sizeof(meta->generator), "%s", value);
                } else {
                    snprintf(meta->copyright, sizeof(meta->copyright), "%s", value);
                }
            }
            free(value);
        } else {
            ok = json_skip_value(r);
        }
        free(key);
        if (!ok) {
            return false;
        }
        if (json_consume(r, ',')) {
            continue;
        }
        return json_consume(r, '}');
    }
}

static bool parse_scenes_array(json_reader *r, gltf_metadata *meta)
{
    if (!json_consume(r, '[')) {
        return false;
    }
    if (json_consume(r, ']')) {
        return true;
    }
    for (;;) {
        char *name = NULL;
        if (!json_consume(r, '{')) {
            return false;
        }
        if (!json_consume(r, '}')) {
            for (;;) {
                char *key = NULL;
                if (!json_parse_string(r, &key) || !json_consume(r, ':')) {
                    free(key);
                    free(name);
                    return false;
                }
                bool ok = true;
                if (strcmp(key, "name") == 0) {
                    free(name);
                    name = NULL;
                    ok = json_parse_string(r, &name);
                } else {
                    ok = json_skip_value(r);
                }
                free(key);
                if (!ok) {
                    free(name);
                    return false;
                }
                if (json_consume(r, ',')) {
                    continue;
                }
                if (!json_consume(r, '}')) {
                    free(name);
                    return false;
                }
                break;
            }
        }
        if (name == NULL || name[0] == '\0') {
            free(name);
            char fallback[32];
            snprintf(fallback, sizeof(fallback), "Scene %zu", meta->scene_count + 1U);
            name = strdup(fallback);
            if (name == NULL) {
                return false;
            }
        }
        if (!push_string(&meta->scene_names, &meta->scene_count, name)) {
            return false;
        }
        if (json_consume(r, ',')) {
            continue;
        }
        return json_consume(r, ']');
    }
}

static bool parse_buffers_array(json_reader *r, gltf_metadata *meta)
{
    if (!json_consume(r, '[')) {
        return false;
    }
    if (json_consume(r, ']')) {
        return true;
    }
    for (;;) {
        if (!json_consume(r, '{')) {
            return false;
        }
        ++meta->buffer_count;
        if (!json_consume(r, '}')) {
            for (;;) {
                char *key = NULL;
                if (!json_parse_string(r, &key) || !json_consume(r, ':')) {
                    free(key);
                    return false;
                }
                bool ok = true;
                if (strcmp(key, "byteLength") == 0) {
                    uint64_t bytes = 0;
                    ok = json_parse_u64(r, &bytes);
                    if (ok && bytes <= UINT64_MAX - meta->declared_buffer_bytes) {
                        meta->declared_buffer_bytes += bytes;
                    }
                } else {
                    ok = json_skip_value(r);
                }
                free(key);
                if (!ok) {
                    return false;
                }
                if (json_consume(r, ',')) {
                    continue;
                }
                if (!json_consume(r, '}')) {
                    return false;
                }
                break;
            }
        }
        if (json_consume(r, ',')) {
            continue;
        }
        return json_consume(r, ']');
    }
}

static bool count_json_array(json_reader *r, size_t *out_count)
{
    if (!json_consume(r, '[')) {
        return false;
    }
    size_t count = 0;
    if (json_consume(r, ']')) {
        *out_count = 0;
        return true;
    }
    for (;;) {
        if (!json_skip_value(r)) {
            return false;
        }
        ++count;
        if (json_consume(r, ',')) {
            continue;
        }
        if (!json_consume(r, ']')) {
            return false;
        }
        *out_count = count;
        return true;
    }
}

static bool parse_root_extensions(json_reader *r, gltf_metadata *meta)
{
    if (!json_consume(r, '{')) {
        return false;
    }
    if (json_consume(r, '}')) {
        return true;
    }
    for (;;) {
        char *ext = NULL;
        if (!json_parse_string(r, &ext) || !json_consume(r, ':')) {
            free(ext);
            return false;
        }
        bool ok = true;
        if (strcmp(ext, "KHR_materials_variants") == 0) {
            ok = json_consume(r, '{');
            if (ok && !json_consume(r, '}')) {
                for (;;) {
                    char *field = NULL;
                    if (!json_parse_string(r, &field) || !json_consume(r, ':')) {
                        free(field);
                        ok = false;
                        break;
                    }
                    if (strcmp(field, "variants") == 0) {
                        ok = count_json_array(r, &meta->variant_count);
                    } else {
                        ok = json_skip_value(r);
                    }
                    free(field);
                    if (!ok) {
                        break;
                    }
                    if (json_consume(r, ',')) {
                        continue;
                    }
                    ok = json_consume(r, '}');
                    break;
                }
            }
        } else {
            ok = json_skip_value(r);
        }
        free(ext);
        if (!ok) {
            return false;
        }
        if (json_consume(r, ',')) {
            continue;
        }
        return json_consume(r, '}');
    }
}

void gltf_metadata_destroy(gltf_metadata *meta)
{
    if (meta == NULL) {
        return;
    }
    free_string_list(meta->scene_names, meta->scene_count);
    free_string_list(meta->extensions_used, meta->extensions_used_count);
    free_string_list(meta->extensions_required, meta->extensions_required_count);
    *meta = (gltf_metadata){.default_scene = SIZE_MAX};
}

sulfur_status gltf_metadata_parse(const void *data, size_t size, gltf_metadata *out)
{
    if (data == NULL || size == 0U || out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    gltf_metadata_destroy(out);
    const unsigned char *bytes = data;
    const char *json = (const char *)bytes;
    size_t json_size = size;
    bool is_glb = false;
    if (size >= 20U && memcmp(bytes, "glTF", 4U) == 0) {
        is_glb = true;
        const uint32_t chunk_len = read_le32(bytes + 12);
        if (memcmp(bytes + 16, "JSON", 4U) != 0 || chunk_len == 0U || chunk_len > size - 20U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        json = (const char *)(bytes + 20);
        json_size = chunk_len;
    } else if (size >= 3U && bytes[0] == 0xEFU && bytes[1] == 0xBBU && bytes[2] == 0xBFU) {
        json += 3U;
        json_size -= 3U;
    }

    gltf_metadata parsed = {.is_glb = is_glb, .default_scene = SIZE_MAX};
    json_reader r = {.text = json, .size = json_size};
    if (!json_consume(&r, '{')) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!json_consume(&r, '}')) {
        for (;;) {
            char *key = NULL;
            if (!json_parse_string(&r, &key) || !json_consume(&r, ':')) {
                free(key);
                gltf_metadata_destroy(&parsed);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            bool ok = true;
            if (strcmp(key, "asset") == 0) {
                ok = parse_asset_object(&r, &parsed);
            } else if (strcmp(key, "scene") == 0) {
                uint64_t def = 0;
                ok = json_parse_u64(&r, &def);
                if (ok) {
                    parsed.default_scene = (size_t)def;
                }
            } else if (strcmp(key, "scenes") == 0) {
                ok = parse_scenes_array(&r, &parsed);
            } else if (strcmp(key, "extensionsUsed") == 0) {
                ok = parse_string_array(&r, &parsed.extensions_used, &parsed.extensions_used_count);
            } else if (strcmp(key, "extensionsRequired") == 0) {
                ok = parse_string_array(&r, &parsed.extensions_required, &parsed.extensions_required_count);
            } else if (strcmp(key, "buffers") == 0) {
                ok = parse_buffers_array(&r, &parsed);
            } else if (strcmp(key, "bufferViews") == 0) {
                ok = count_json_array(&r, &parsed.buffer_view_count);
            } else if (strcmp(key, "accessors") == 0) {
                ok = count_json_array(&r, &parsed.accessor_count);
            } else if (strcmp(key, "textures") == 0) {
                ok = count_json_array(&r, &parsed.texture_count);
            } else if (strcmp(key, "images") == 0) {
                ok = count_json_array(&r, &parsed.image_count);
            } else if (strcmp(key, "samplers") == 0) {
                ok = count_json_array(&r, &parsed.sampler_count);
            } else if (strcmp(key, "materials") == 0) {
                ok = count_json_array(&r, &parsed.material_count);
            } else if (strcmp(key, "meshes") == 0) {
                ok = count_json_array(&r, &parsed.mesh_count);
            } else if (strcmp(key, "nodes") == 0) {
                ok = count_json_array(&r, &parsed.node_count);
            } else if (strcmp(key, "cameras") == 0) {
                ok = count_json_array(&r, &parsed.camera_count);
            } else if (strcmp(key, "skins") == 0) {
                ok = count_json_array(&r, &parsed.skin_count);
            } else if (strcmp(key, "animations") == 0) {
                ok = count_json_array(&r, &parsed.animation_count);
            } else if (strcmp(key, "extensions") == 0) {
                ok = parse_root_extensions(&r, &parsed);
            } else {
                ok = json_skip_value(&r);
            }
            free(key);
            if (!ok) {
                gltf_metadata_destroy(&parsed);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (json_consume(&r, ',')) {
                continue;
            }
            if (!json_consume(&r, '}')) {
                gltf_metadata_destroy(&parsed);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            break;
        }
    }
    for (size_t i = 0; i < parsed.extensions_used_count; ++i) {
        if (gltf_extension_supported(parsed.extensions_used[i])) {
            ++parsed.supported_used_count;
        } else {
            ++parsed.unsupported_used_count;
        }
    }
    for (size_t i = 0; i < parsed.extensions_required_count; ++i) {
        if (!gltf_extension_supported(parsed.extensions_required[i])) {
            ++parsed.unsupported_required_count;
        }
    }
    parsed.parsed = true;
    *out = parsed;
    return SULFUR_STATUS_SUCCESS;
}

static void free_transfers(gltf_remote_scene *scene)
{
    for (size_t i = 0; i < scene->transfer_count; ++i) {
        free(scene->transfers[i].reference);
        free(scene->transfers[i].resolved_url);
        free(scene->transfers[i].effective_url);
        free(scene->transfers[i].data);
    }
    free(scene->transfers);
    scene->transfers = NULL;
    scene->transfer_count = 0;
    scene->transfer_capacity = 0;
    scene->cached_bytes = 0;
    scene->total_downloaded_bytes = 0;
    scene->external_requests = 0;
    scene->cache_hits = 0;
}

static gltf_transfer_record *find_cached_transfer(gltf_remote_scene *scene, const char *reference)
{
    for (size_t i = 0; i < scene->transfer_count; ++i) {
        gltf_transfer_record *rec = &scene->transfers[i];
        if (rec->status == SULFUR_STATUS_SUCCESS && rec->data != NULL && rec->reference != NULL &&
            strcmp(rec->reference, reference) == 0) {
            return rec;
        }
    }
    return NULL;
}

static gltf_transfer_record *append_transfer(gltf_remote_scene *scene, const char *reference, bool external)
{
    if (scene->transfer_count == scene->transfer_capacity) {
        const size_t next = scene->transfer_capacity == 0 ? 16U : scene->transfer_capacity * 2U;
        if (next > SIZE_MAX / sizeof(*scene->transfers)) {
            return NULL;
        }
        gltf_transfer_record *grown = realloc(scene->transfers, next * sizeof(*grown));
        if (grown == NULL) {
            return NULL;
        }
        scene->transfers = grown;
        scene->transfer_capacity = next;
    }
    gltf_transfer_record *rec = &scene->transfers[scene->transfer_count++];
    *rec = (gltf_transfer_record){
        .reference = strdup(reference != NULL ? reference : ""),
        .external = external,
        .status = SULFUR_STATUS_SUCCESS,
    };
    return rec;
}

static sulfur_status resolve_gallery_asset(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    gltf_remote_scene *scene = user;
    if (scene == NULL || reference == NULL || resource == NULL || location == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *resource = (sulfur_asset_resource){0};
    *location = (sulfur_asset_location){0};
    gltf_transfer_record *cached = find_cached_transfer(scene, reference);
    if (cached != NULL) {
        if (cached->size > limit) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        ++scene->cache_hits;
        *resource = (sulfur_asset_resource){.data = cached->data, .size = cached->size};
        location->resolved = cached->resolved_url;
        location->effective = cached->effective_url != NULL ? cached->effective_url : cached->resolved_url;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_asset_load_options options = {
        .http = is_remote_url(source) || is_remote_url(reference) ? &scene->http : NULL,
        .cancelled = remote_cancelled,
        .cancel_user = scene,
    };
    sulfur_asset_resource fetched = {0};
    sulfur_asset_location fetched_loc = {0};
    const sulfur_status status = sulfur_asset_resolve(source, reference, limit, &options, &fetched, &fetched_loc);
    ++scene->external_requests;
    gltf_transfer_record *rec = append_transfer(scene, reference, true);
    if (rec != NULL) {
        rec->status = status;
        if (fetched_loc.resolved != NULL) {
            rec->resolved_url = strdup(fetched_loc.resolved);
        } else if (fetched_loc.failure_url[0] != '\0') {
            rec->resolved_url = strdup(fetched_loc.failure_url);
        }
        if (fetched_loc.effective != NULL) {
            rec->effective_url = strdup(fetched_loc.effective);
        }
        snprintf(rec->failure_reason, sizeof(rec->failure_reason), "%s", fetched_loc.failure_reason);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        *location = fetched_loc;
        return status;
    }
    scene->total_downloaded_bytes += fetched.size;
    if (rec != NULL) {
        rec->size = fetched.size;
        if (fetched.size <= MAX_MODEL_CACHE_BYTES - scene->cached_bytes) {
            unsigned char *copy = malloc(fetched.size != 0U ? fetched.size : 1U);
            if (copy != NULL) {
                if (fetched.size != 0U) {
                    memcpy(copy, fetched.data, fetched.size);
                }
                rec->data = copy;
                scene->cached_bytes += fetched.size;
                sulfur_asset_resource_release(&fetched);
                *resource = (sulfur_asset_resource){.data = rec->data, .size = rec->size};
                location->resolved = rec->resolved_url;
                location->effective = rec->effective_url != NULL ? rec->effective_url : rec->resolved_url;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    *resource = fetched;
    *location = fetched_loc;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status load_document_from_root(gltf_remote_scene *job, size_t scene_selection)
{
    if (job->transfer_count == 0U || job->transfers[0].data == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const gltf_transfer_record *root = &job->transfers[0];
    const char *source = job->effective_url[0] != '\0' ? job->effective_url : job->source_url;
    sulfur_gltf_configuration gltf_cfg;
    sulfur_gltf_configuration_default(&gltf_cfg);
    gltf_cfg.limits.max_duration_ms = LOAD_DEADLINE_MS;
    const sulfur_model_configuration model_cfg = {
        .gltf = &gltf_cfg,
        .gltf_scene_selection = scene_selection,
    };
    const sulfur_scene_document_configuration doc_cfg = {
        .format = SULFUR_SCENE_DOCUMENT_AUTO,
        .model = &model_cfg,
        .resolver = {.relative = resolve_gallery_asset, .user = job},
        .cancelled = remote_cancelled,
        .cancel_user = job,
    };
    sulfur_scene_document *loaded = NULL;
    sulfur_scene_document_diagnostic diag = {0};
    sulfur_status status = sulfur_scene_document_load_memory(root->data, root->size, source, &doc_cfg, &diag, &loaded);
    const bool expired = remote_load_expired(job);
    if (expired) {
        status = SULFUR_STATUS_INVALID_RANGE;
        diag.kind = SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT;
        snprintf(diag.source, sizeof(diag.source), "%s", source);
        snprintf(diag.reason, sizeof(diag.reason), "Gallery load duration limit exceeded");
        sulfur_scene_document_destroy(loaded);
        loaded = NULL;
    }
    job->diagnostic = diag;
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_document_destroy(job->document);
        job->document = loaded;
        job->scene_selection = scene_selection;
        const bool remote = is_remote_url(source);
        job->label = job->metadata.is_glb ? (remote ? "remote GLB" : "local GLB") :
            (remote ? "remote glTF" : "local glTF");
    } else if (job->document == NULL) {
        job->label = "Failed";
    }
    return status;
}

sulfur_status gltf_remote_open(gltf_remote_scene *job, const char *location, size_t scene_selection)
{
    if (job == NULL || location == NULL || location[0] == '\0' || job->document != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    gltf_metadata_destroy(&job->metadata);
    free_transfers(job);
    job->diagnostic = (sulfur_scene_document_diagnostic){0};
    snprintf(job->source_url, sizeof(job->source_url), "%s", location);
    job->effective_url[0] = '\0';
    job->scene_selection = scene_selection;
    job->load_ms = 0.0;

    const uint64_t started = remote_time_ms();
    job->deadline_ms = started != 0U ? started + LOAD_DEADLINE_MS : 0U;

    const sulfur_asset_load_options options = {
        .http = is_remote_url(location) ? &job->http : NULL,
        .cancelled = remote_cancelled,
        .cancel_user = job,
    };
    sulfur_asset_resource root = {0};
    sulfur_asset_location root_loc = {0};
    sulfur_status status = sulfur_asset_resolve(NULL, location, MAX_DOCUMENT_BYTES, &options, &root, &root_loc);
    if (status != SULFUR_STATUS_SUCCESS) {
        const bool expired = remote_load_expired(job);
        job->deadline_ms = 0U;
        if (expired) {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
        job->diagnostic = (sulfur_scene_document_diagnostic){
            .kind = expired ? SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT : SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE,
            .status = status,
        };
        snprintf(job->diagnostic.source, sizeof(job->diagnostic.source), "%s",
            root_loc.failure_url[0] != '\0' ? root_loc.failure_url : location);
        snprintf(job->diagnostic.reason, sizeof(job->diagnostic.reason), "%s",
            expired ? "Gallery load duration limit exceeded" :
            root_loc.failure_reason[0] != '\0' ? root_loc.failure_reason : sulfur_status_string(status));
        job->label = "Failed";
        const uint64_t finished = remote_time_ms();
        job->load_ms = started != 0U && finished >= started ? (double)(finished - started) : 0.0;
        return status;
    }

    const char *effective = root_loc.effective != NULL ? root_loc.effective :
        root_loc.resolved != NULL ? root_loc.resolved : location;
    snprintf(job->effective_url, sizeof(job->effective_url), "%s", effective);

    gltf_transfer_record *rec = append_transfer(job, location, false);
    unsigned char *copy = malloc(root.size != 0U ? root.size : 1U);
    if (rec == NULL || copy == NULL) {
        free(copy);
        sulfur_asset_resource_release(&root);
        job->deadline_ms = 0U;
        job->diagnostic = (sulfur_scene_document_diagnostic){
            .kind = SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE,
            .status = SULFUR_STATUS_ALLOCATION_FAILED,
        };
        snprintf(job->diagnostic.source, sizeof(job->diagnostic.source), "%s", effective);
        snprintf(job->diagnostic.reason, sizeof(job->diagnostic.reason), "Out of memory storing model");
        job->label = "Failed";
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (root.size != 0U) {
        memcpy(copy, root.data, root.size);
    }
    rec->data = copy;
    rec->size = root.size;
    rec->resolved_url = strdup(root_loc.resolved != NULL ? root_loc.resolved : location);
    rec->effective_url = strdup(effective);
    job->cached_bytes += root.size;
    job->total_downloaded_bytes += root.size;
    sulfur_asset_resource_release(&root);

    (void)gltf_metadata_parse(rec->data, rec->size, &job->metadata);
    status = load_document_from_root(job, scene_selection);
    job->deadline_ms = 0U;
    const uint64_t finished = remote_time_ms();
    job->load_ms = started != 0U && finished >= started ? (double)(finished - started) : 0.0;
    return status;
}

sulfur_status gltf_remote_reopen_scene(gltf_remote_scene *job, size_t scene_selection)
{
    if (job == NULL || job->transfer_count == 0U || job->transfers[0].data == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t started = remote_time_ms();
    job->deadline_ms = started != 0U ? started + LOAD_DEADLINE_MS : 0U;
    const sulfur_status status = load_document_from_root(job, scene_selection);
    job->deadline_ms = 0U;
    const uint64_t finished = remote_time_ms();
    if (status == SULFUR_STATUS_SUCCESS && started != 0U && finished >= started) {
        job->load_ms = (double)(finished - started);
    }
    return status;
}

void gltf_remote_close(gltf_remote_scene *job)
{
    if (job == NULL) {
        return;
    }
    sulfur_scene_document_destroy(job->document);
    job->document = NULL;
    gltf_metadata_destroy(&job->metadata);
    free_transfers(job);
}
