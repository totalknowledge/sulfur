#define _POSIX_C_SOURCE 200809L
#include <sulfur/animation.h>
#include <sulfur/format/image.h>
#include <sulfur/format/gltf.h>
#include <sulfur/format/model.h>

#include <stdarg.h>
#include <setjmp.h>
#include <time.h>
#include <cmocka.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SUCCESS SULFUR_STATUS_SUCCESS

typedef struct fixture {
    const uint8_t *data;
    size_t size;
    unsigned requests, releases;
    bool fail, bad_pointer, cancel, delayed;
    const char *expected_source;
    const char *expected_reference;
} fixture;

static void release(const void *data, void *user)
{
    (void)data;
    ++((fixture *)user)->releases;
}

static sulfur_status resolve(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    fixture *f = user;
    ++f->requests;
    if (f->expected_source != NULL) {
        assert_string_equal(source, f->expected_source);
    }
    if (f->expected_reference != NULL) {
        assert_string_equal(reference, f->expected_reference);
    }
    if (f->delayed) {
        const struct timespec delay = {.tv_nsec = 30000000};
        nanosleep(&delay, NULL);
    }
    *resource = (sulfur_asset_resource){f->bad_pointer ? NULL : f->data, f->size, release, f};
    *location = (sulfur_asset_location){.resolved = "https://example.invalid/buffer",
        .effective = "https://example.invalid/effective"};
    if (f->fail) {
        snprintf(location->failure_reason, sizeof(location->failure_reason), "fixture transfer failed");
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    return f->size <= limit ? SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static bool cancelled(void *user)
{
    const fixture *f = user;
    return f->cancel && f->requests != 0;
}

static sulfur_status load(const char *json, const sulfur_gltf_configuration *config, sulfur_gltf_diagnostic *diag,
    sulfur_gltf_document **document)
{
    return sulfur_gltf_document_load_memory(json, strlen(json), "source.gltf", config, diag, document);
}

static void test_asset_transfer_budget(void **state)
{
    (void)state;
    sulfur_asset_transfer_budget *budget;
    assert_int_equal(sulfur_asset_transfer_budget_create((sulfur_asset_transfer_usage){3,5},
        (sulfur_asset_transfer_usage){0},&budget), SUCCESS);
    sulfur_asset_transfer_scope first = {.limit = {1,3}}, second = {.limit = {2,5}};
    const sulfur_asset_resolver resolver = {0};
    sulfur_asset_resource resource;
    sulfur_asset_location location;
    assert_int_equal(sulfur_asset_transfer_resolve(budget,&first,&resolver,NULL,"data:,abc",5,false,&resource,&location), SUCCESS);
    assert_int_equal(resource.size,3);
    assert_memory_equal(resource.data,"abc",3);
    sulfur_asset_resource_release(&resource);
    assert_int_equal(sulfur_asset_transfer_resolve(budget,&first,&resolver,NULL,"data:,x",5,false,&resource,&location),
        SULFUR_STATUS_INVALID_RANGE);
    assert_true(sulfur_asset_transfer_charge_bytes(budget,1));
    assert_false(sulfur_asset_transfer_charge_bytes(budget,2));
    assert_int_equal(sulfur_asset_transfer_resolve(budget,&second,&resolver,NULL,"data:,xy",5,false,&resource,&location),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(resource.data);
    assert_int_equal(sulfur_asset_transfer_resolve(budget,&second,&resolver,NULL,"data:,x",5,false,&resource,&location), SUCCESS);
    sulfur_asset_resource_release(&resource);
    const sulfur_asset_transfer_usage remaining = sulfur_asset_transfer_remaining(budget);
    assert_int_equal(remaining.requests,0);
    assert_int_equal(remaining.bytes,0);
    sulfur_asset_transfer_budget_destroy(budget);
}

static void test_asset(void **state)
{
    (void)state;
    sulfur_asset_resource resource;
    char media[64];
    assert_int_equal(sulfur_asset_data_uri_decode("data:application/octet-stream,%00A%ff", 3, media, &resource), SUCCESS);
    assert_string_equal(media, "application/octet-stream");
    assert_memory_equal(resource.data, "\0A\xff", 3);
    sulfur_asset_resource_release(&resource);
    assert_null(resource.data);
    assert_int_equal(sulfur_asset_data_uri_decode(" data:;base64,A A E=\r\n", 2, media, &resource), SUCCESS);
    assert_memory_equal(resource.data, "\0\1", 2);
    sulfur_asset_resource_release(&resource);
    assert_int_equal(sulfur_asset_data_uri_decode("data:;base64,AAE", 2, media, &resource), SUCCESS);
    sulfur_asset_resource_release(&resource);
    assert_int_equal(sulfur_asset_data_uri_decode("data:;base64,%2Fw%3D%3D", 1, media, &resource), SUCCESS);
    assert_int_equal(*(const uint8_t *)resource.data, 255);
    sulfur_asset_resource_release(&resource);
    assert_int_equal(sulfur_asset_data_uri_decode("data:,", 0, media, &resource), SUCCESS);
    assert_int_equal(resource.size, 0);
    sulfur_asset_resource_release(&resource);
    assert_int_equal(sulfur_asset_data_uri_decode("data:;base64,AA==AA==", 8, media, &resource),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_asset_data_uri_decode("data:;base64,AB==", 8, media, &resource),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_asset_data_uri_decode("data:,%GG", 8, media, &resource), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_asset_data_uri_decode("data:,ab", 1, media, &resource), SULFUR_STATUS_INVALID_RANGE);
    assert_null(resource.data);
}

static const char buffer_json[] = "{\"asset\":{\"version\":\"2.0\"},"
    "\"buffers\":[{\"byteLength\":4,\"uri\":\"values.bin\"},{\"byteLength\":2,\"uri\":\"values.bin\"}]}";

static void test_resolver(void **state)
{
    (void)state;
    const uint8_t values[] = {0, 1, 2, 3};
    fixture f = {.data = values, .size = sizeof(values), .expected_source = "source.gltf",
        .expected_reference = "values.bin"};
    sulfur_gltf_configuration cfg;
    sulfur_gltf_configuration_default(&cfg);
    cfg.resolve_relative = resolve;
    cfg.resolve_user = &f;
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diag;
    assert_int_equal(load(buffer_json, &cfg, &diag, &document), SUCCESS);
    sulfur_gltf_buffer_information buffer;
    assert_int_equal(sulfur_gltf_get_buffer(document, 1, &buffer), SUCCESS);
    assert_int_equal(buffer.size, 2);
    assert_string_equal(buffer.effective, "https://example.invalid/effective");
    sulfur_gltf_document_destroy(document);
    assert_int_equal(f.requests, 1);
    assert_int_equal(f.releases, 1);

    f.fail = true;
    assert_int_equal(load(buffer_json, &cfg, &diag, &document), SULFUR_STATUS_TRANSFER_FAILED);
    assert_string_equal(diag.asset.reason, "fixture transfer failed");
    assert_int_equal(f.releases, 2);
    f.fail = false;
    f.bad_pointer = true;
    assert_int_equal(load(buffer_json, &cfg, &diag, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diag.asset.kind, SULFUR_ASSET_INVALID_RESPONSE);
    assert_int_equal(f.releases, 3);
    f.bad_pointer = false;
    f.size = 3;
    assert_int_equal(load(buffer_json, &cfg, &diag, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(f.releases, 4);
    f.size = sizeof(values);
    cfg.limits.max_external_bytes = 3;
    assert_int_equal(load(buffer_json, &cfg, &diag, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diag.asset.kind, SULFUR_ASSET_AGGREGATE_LIMIT);
    assert_int_equal(f.releases, 4);
    cfg.limits.max_external_bytes = 0;
    cfg.cancelled = cancelled;
    cfg.cancel_user = &f;
    f.requests = 0;
    f.cancel = true;
    assert_int_equal(load(buffer_json, &cfg, &diag, &document), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(diag.asset.kind, SULFUR_ASSET_CANCELLED);
    assert_int_equal(f.releases, 5);
    f.cancel = false;
    f.delayed = true;
    cfg.limits.max_duration_ms = 15;
    assert_int_equal(load(buffer_json, &cfg, &diag, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diag.asset.kind, SULFUR_ASSET_TIMEOUT);
    assert_int_equal(f.releases, 6);
    assert_null(document);
}

static void write_file(const char *path, const void *bytes, size_t size)
{
    FILE *file = fopen(path, "wb");
    assert_non_null(file);
    assert_int_equal(fwrite(bytes, 1, size, file), size);
    assert_int_equal(fclose(file), 0);
}

static void test_filesystem(void **state)
{
    (void)state;
    char directory[] = "/tmp/sulfur-gltf-XXXXXX";
    assert_non_null(mkdtemp(directory));
    char path[128], buffer_path[128], link_path[128];
    snprintf(path, sizeof(path), "%s/model.gltf", directory);
    snprintf(buffer_path, sizeof(buffer_path), "%s/values.bin", directory);
    snprintf(link_path, sizeof(link_path), "%s/link.bin", directory);
    write_file(path, buffer_json, strlen(buffer_json));
    write_file(buffer_path, "abcd", 4);
    assert_int_equal(symlink(buffer_path, link_path), 0);
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diag;
    assert_int_equal(sulfur_gltf_document_load_file(path, NULL, &diag, &document), SUCCESS);
    sulfur_gltf_document_destroy(document);
    const char *refs[] = {"./x/../%76alues.bin", "%2e%2e/values.bin", "link.bin", "missing.bin", "file:///tmp/etc",
        "https://example.invalid/values.bin", "/tmp/values.bin"};
    const sulfur_asset_failure kinds[] = {SULFUR_ASSET_FAILURE_NONE, SULFUR_ASSET_UNAUTHORIZED,
        SULFUR_ASSET_UNAUTHORIZED, SULFUR_ASSET_NOT_FOUND, SULFUR_ASSET_UNSUPPORTED_SCHEME,
        SULFUR_ASSET_UNAUTHORIZED, SULFUR_ASSET_UNAUTHORIZED};
    for (size_t i = 0; i < sizeof(refs) / sizeof(refs[0]); ++i) {
        char json[512];
        const int size = snprintf(json, sizeof(json), "{\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":4,\"uri\":\"%s\"}]}", refs[i]);
        write_file(path, json, (size_t)size);
        const sulfur_status status = sulfur_gltf_document_load_file(path, NULL, &diag, &document);
        assert_int_equal(diag.asset.kind, kinds[i]);
        assert_true((status == SUCCESS) == (i == 0));
        sulfur_gltf_document_destroy(document);
    }
    sulfur_gltf_configuration cfg;
    sulfur_gltf_configuration_default(&cfg);
    cfg.asset_root = "/dev";
    write_file(path, buffer_json, strlen(buffer_json));
    assert_int_equal(sulfur_gltf_document_load_file(path, &cfg, &diag, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diag.asset.kind, SULFUR_ASSET_UNAUTHORIZED);
    cfg.asset_root = directory;
    cfg.limits.max_resource_bytes = 3;
    assert_int_equal(sulfur_gltf_document_load_file(path, &cfg, &diag, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(unlink(link_path), 0);
    assert_int_equal(unlink(buffer_path), 0);
    assert_int_equal(unlink(path), 0);
    assert_int_equal(rmdir(directory), 0);
}

static void test_json(void **state)
{
    (void)state;
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diag;
    const char *valid = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"unit\"},"
        "\"nodes\":[{\"name\":\"n\",\"extras\":{\"value\":7}}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0,"
        "\"extensionsUsed\":[\"EXT_unknown\"],\"extensionsRequired\":[\"EXT_unknown\"]}";
    assert_int_equal(load(valid, NULL, &diag, &document), SUCCESS);
    const sulfur_gltf_information *info = sulfur_gltf_get_information(document);
    assert_int_equal(info->counts[SULFUR_GLTF_NODE], 1);
    assert_int_equal(info->default_scene, 0);
    assert_string_equal(info->generator, "unit");
    assert_string_equal(sulfur_gltf_get_extension(document, true, 0), "EXT_unknown");
    assert_int_equal(sulfur_gltf_document_validate(document, &diag), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(diag.kind, SULFUR_GLTF_DIAGNOSTIC_EXTENSION);
    sulfur_gltf_object_information object;
    assert_int_equal(sulfur_gltf_get_object(document, SULFUR_GLTF_NODE, 0, &object), SUCCESS);
    assert_string_equal(object.extras, "{\"value\":7}");
    sulfur_gltf_document_destroy(document);
    const char *invalid[] = {"{\"asset\" {\"version\":\"2.0\"}}", "{\"asset\":{\"version\":\"2.0\"},}",
        "{\"asset\":{\"version\":\"2.0\"},\"x\":01}", "{\"asset\":{\"version\":\"2.0\"},\"scene\":9}",
        "{\"asset\":{\"version\":\"2.0\"},\"scene\":-1}", "{\"asset\":{\"version\":\"2.0\"},\"scene\":\"0\"}",
        "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{\"children\":[1]},{\"children\":[0]}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"extensionsRequired\":[\"EXT_undeclared\"]}"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert_int_equal(load(invalid[i], NULL, &diag, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(document);
    }
    assert_int_equal(load("{\"asset\":{\"version\":\"3.0\"}}", NULL, &diag, &document), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(load("{\"asset\":{\"version\":\"2.0\",\"minVersion\":\"2.1\"}}", NULL, &diag,
        &document), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(load("{\"ass\\u0065t\":{\"version\":\"2.0\",\"generator\":\"\\ud83d\\ude80\"}}",
        NULL, &diag, &document), SUCCESS);
    assert_string_equal(sulfur_gltf_get_information(document)->generator, "\xf0\x9f\x9a\x80");
    sulfur_gltf_document_destroy(document);
    sulfur_gltf_configuration cfg;
    sulfur_gltf_configuration_default(&cfg);
    cfg.limits.max_temporary_bytes = 1;
    assert_int_equal(load(valid, &cfg, &diag, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diag.asset.kind, SULFUR_ASSET_AGGREGATE_LIMIT);
    sulfur_model *model;
    sulfur_model_diagnostic model_diag;
    const char *core = "{\"asset\":{\"version\":\"2.0\"}}";
    assert_int_equal(sulfur_model_load_memory(core, strlen(core), NULL, NULL, &model_diag, &model),
        SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(model_diag.format, SULFUR_MODEL_GLTF);
    assert_int_equal(model_diag.gltf.kind, SULFUR_GLTF_DIAGNOSTIC_CONVERSION);
    assert_null(model);
    assert_int_equal(sulfur_model_load_memory("{\"test\":1}", 10, NULL, NULL, &model_diag, &model),
        SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(model_diag.format, SULFUR_MODEL_AUTO);
}

static void test_accessors(void **state)
{
    (void)state;
    uint8_t bytes[36] = {0x80, 0x7f, 0x01, 0,  0x01, 0x02, 0x03, 0,
        0x01, 0, 0x02, 0,  0xff, 0xff, 0x03, 0,  0x04, 0, 0x05, 0,
        0, 2, 0, 0,  0xfe, 0xff, 0xff, 0xff,  0x01, 0x00, 0x00, 0x80,
        0, 0, 0x80, 0x3f};
    const char *json = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":36,\"uri\":\"x\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":8,\"byteStride\":4},"
        "{\"buffer\":0,\"byteOffset\":8,\"byteLength\":12},"
        "{\"buffer\":0,\"byteOffset\":20,\"byteLength\":2},"
        "{\"buffer\":0,\"byteOffset\":24,\"byteLength\":8},"
        "{\"buffer\":0,\"byteOffset\":32,\"byteLength\":4}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5120,\"normalized\":true,\"count\":2,\"type\":\"VEC3\"},"
        "{\"bufferView\":1,\"componentType\":5123,\"count\":1,\"type\":\"MAT2\"},"
        "{\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\",\"sparse\":{\"count\":2,"
        "\"indices\":{\"bufferView\":2,\"componentType\":5121},\"values\":{\"bufferView\":3}}},"
        "{\"bufferView\":4,\"componentType\":5126,\"count\":1,\"type\":\"SCALAR\"},"
        "{\"bufferView\":0,\"byteOffset\":2,\"componentType\":5121,\"count\":2,\"type\":\"SCALAR\"},"
        "{\"componentType\":5122,\"count\":1,\"type\":\"MAT3\"},"
        "{\"componentType\":5126,\"count\":1,\"type\":\"MAT4\"},"
        "{\"componentType\":5126,\"count\":1,\"type\":\"VEC2\"},"
        "{\"componentType\":5126,\"count\":1,\"type\":\"VEC4\"}]}";
    fixture f = {.data = bytes, .size = sizeof(bytes)};
    sulfur_gltf_configuration cfg;
    sulfur_gltf_configuration_default(&cfg);
    cfg.resolve_relative = resolve;
    cfg.resolve_user = &f;
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diag;
    assert_int_equal(load(json, &cfg, &diag, &document), SUCCESS);
    float real[16];
    assert_int_equal(sulfur_gltf_accessor_read_f32(document, 0, 0, 2, real, 6), SUCCESS);
    assert_true(real[0] == -1.0f && real[1] == 1.0f && real[5] > 0.023f);
    assert_int_equal(sulfur_gltf_accessor_read_f32(document, 0, 0, 2, real, 5), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_gltf_accessor_read_f32(document, 3, 0, 1, real, 1), SUCCESS);
    assert_true(real[0] == 1.0f);
    uint32_t uints[4];
    assert_int_equal(sulfur_gltf_accessor_read_u32(document, 1, 0, 1, uints, 4), SUCCESS);
    assert_int_equal(uints[0], 1);
    assert_int_equal(uints[1], 2);
    assert_int_equal(uints[2], 65535);
    assert_int_equal(uints[3], 3);
    assert_int_equal(sulfur_gltf_accessor_read_u32(document, 2, 1, 2, uints, 4), SUCCESS);
    assert_int_equal(uints[0], 0);
    assert_int_equal(uints[1], UINT32_C(0x80000001));
    assert_int_equal(sulfur_gltf_accessor_read_u32(document, 4, 0, 2, uints, 4), SUCCESS);
    assert_int_equal(uints[0], 1);
    assert_int_equal(uints[1], 3);
    double raw[16];
    assert_int_equal(sulfur_gltf_accessor_read_raw(document, 2, 0, 1, raw, 16), SUCCESS);
    assert_true(raw[0] == 4294967294.0);
    for (size_t i = 5; i <= 8; ++i) {
        assert_int_equal(sulfur_gltf_accessor_read_raw(document, i, 0, 1, raw, 16), SUCCESS);
        assert_true(raw[0] == 0.0);
    }
    sulfur_gltf_document_destroy(document);
    bytes[21] = 0;
    assert_int_equal(load(json, &cfg, &diag, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diag.index, 2);
    bytes[21] = 2;
    bytes[35] = 0x7f;
    assert_int_equal(load(json, &cfg, &diag, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diag.index, 3);

    const char *layout = "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":8,\"uri\":\"data:application/octet-stream;base64,AQIDAAAAAAA=\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":8}],"
        "\"accessors\":[{\"bufferView\":0,\"byteOffset\":%s,\"componentType\":5123,\"count\":%s,\"type\":\"SCALAR\"}]}";
    char formatted[512];
    snprintf(formatted, sizeof(formatted), layout, "1", "1");
    assert_int_equal(load(formatted, NULL, &diag, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    snprintf(formatted, sizeof(formatted), layout, "0", "9223372036854775807");
    assert_int_equal(load(formatted, NULL, &diag, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    snprintf(formatted, sizeof(formatted), layout, "0", "4");
    assert_int_equal(load(formatted, NULL, &diag, &document), SUCCESS);
    sulfur_gltf_document_destroy(document);
}

static void put_u32(uint8_t *out, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) {
        out[i] = (uint8_t)(value >> (8U * i));
    }
}

static void test_tight_sparse_matrix(void **state)
{
    (void)state;
    const uint8_t bytes[] = {
        1, 2, 0, 0, 3, 4, 0, 0,  10, 11, 0, 0, 12, 13, 0, 0,
        1, 0, 0, 0,  5, 6, 0, 0, 7, 8,
    };
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":26,\"uri\":\"relative\\/mat.bin\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":14},"
        "{\"buffer\":0,\"byteOffset\":16,\"byteLength\":1},"
        "{\"buffer\":0,\"byteOffset\":20,\"byteLength\":6}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5121,\"count\":2,\"type\":\"MAT2\","
        "\"sparse\":{\"count\":1,\"indices\":{\"bufferView\":1,\"componentType\":5121},"
        "\"values\":{\"bufferView\":2}}}]}";
    fixture f = {.data = bytes, .size = sizeof(bytes), .expected_reference = "relative/mat.bin"};
    sulfur_gltf_configuration cfg = {.resolve_relative = resolve, .resolve_user = &f};
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diag;
    assert_int_equal(load(json, &cfg, &diag, &document), SUCCESS);
    uint32_t components[8];
    const uint32_t expected[] = {1, 2, 3, 4, 5, 6, 7, 8};
    assert_int_equal(sulfur_gltf_accessor_read_u32(document, 0, 0, 2, components, 8), SUCCESS);
    assert_memory_equal(components, expected, sizeof(expected));
    sulfur_gltf_document_destroy(document);
    assert_int_equal(f.releases, 1);
}

static void test_glb(void **state)
{
    (void)state;
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":1}]}";
    const size_t padded = (strlen(json) + 3) & ~(size_t)3;
    uint8_t glb[160] = {0};
    memcpy(glb, "glTF", 4);
    put_u32(glb + 4, 2);
    put_u32(glb + 12, (uint32_t)padded);
    memcpy(glb + 16, "JSON", 4);
    memset(glb + 20, ' ', padded);
    memcpy(glb + 20, json, strlen(json));
    uint8_t *bin = glb + 20 + padded;
    put_u32(bin, 4);
    memcpy(bin + 4, "BIN", 3);
    bin[8] = 42;
    memcpy(bin + 16, "TEST", 4);
    const size_t length = padded + 40;
    put_u32(glb + 8, (uint32_t)length);
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diag;
    assert_int_equal(sulfur_gltf_document_load_memory(glb, length, NULL, NULL, &diag, &document), SUCCESS);
    sulfur_gltf_buffer_information buffer;
    assert_int_equal(sulfur_gltf_get_buffer(document, 0, &buffer), SUCCESS);
    bin[8] = 41;
    assert_int_equal(*(const uint8_t *)buffer.data, 42);
    sulfur_gltf_document_destroy(document);
    assert_int_equal(sulfur_gltf_document_load_memory(glb, length - 1, NULL, NULL, &diag, &document),
        SULFUR_STATUS_INVALID_ARGUMENT);
    put_u32(bin, 5);
    assert_int_equal(sulfur_gltf_document_load_memory(glb, length, NULL, NULL, &diag, &document),
        SULFUR_STATUS_INVALID_ARGUMENT);
    put_u32(bin, 4);
    bin[9] = 1;
    assert_int_equal(sulfur_gltf_document_load_memory(glb, length, NULL, NULL, &diag, &document),
        SULFUR_STATUS_INVALID_ARGUMENT);
    bin[9] = 0;
    sulfur_model *model;
    sulfur_model_diagnostic model_diag;
    assert_int_equal(sulfur_model_load_memory(glb, length, NULL, NULL, &model_diag, &model), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(model_diag.format, SULFUR_MODEL_GLB);
    assert_null(model);
}

static void test_mesh_conversion(void **state)
{
    (void)state;
    static const char json_body[] =
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":48},{\"buffer\":0,\"byteOffset\":48,\"byteLength\":16,\"byteStride\":4},"
        "{\"buffer\":0,\"byteOffset\":64,\"byteLength\":48},{\"buffer\":0,\"byteOffset\":112,\"byteLength\":64},"
        "{\"buffer\":0,\"byteOffset\":176,\"byteLength\":16,\"byteStride\":4},"
        "{\"buffer\":0,\"byteOffset\":192,\"byteLength\":5}],"
        "\"accessors\":[{\"bufferView\":0,\"count\":4,\"componentType\":5126,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]},"
        "{\"bufferView\":1,\"count\":4,\"componentType\":5121,\"normalized\":true,\"type\":\"VEC3\"},"
        "{\"bufferView\":2,\"count\":4,\"componentType\":5126,\"type\":\"VEC3\"},"
        "{\"bufferView\":3,\"count\":4,\"componentType\":5126,\"type\":\"VEC4\"},"
        "{\"bufferView\":4,\"count\":4,\"componentType\":5123,\"normalized\":true,\"type\":\"VEC2\"},"
        "{\"bufferView\":5,\"count\":2,\"componentType\":5121,\"type\":\"SCALAR\"},"
        "{\"bufferView\":5,\"count\":5,\"componentType\":5121,\"type\":\"SCALAR\"}],"
        "\"materials\":[{}],\"nodes\":[{\"mesh\":0},{\"mesh\":0}],\"scenes\":[{\"nodes\":[0,1]}],"
        "\"meshes\":[{\"name\":\"mixed\",\"primitives\":["
        "{\"attributes\":{\"POSITION\":0,\"COLOR_0\":1,\"NORMAL\":2,\"TANGENT\":3,\"TEXCOORD_0\":4,\"TEXCOORD_1\":4,\"COLOR_1\":1},\"mode\":6,\"material\":0},"
        "{\"attributes\":{\"POSITION\":0},\"indices\":5,\"mode\":2},"
        "{\"attributes\":{\"POSITION\":0},\"indices\":6,\"mode\":5}]}]}";
    uint8_t bytes[200] = {0};
    put_u32(bytes + 12, 0x3f800000);
    put_u32(bytes + 28, 0x3f800000);
    put_u32(bytes + 36, 0x3f800000);
    put_u32(bytes + 40, 0x3f800000);
    for (unsigned i = 0; i < 4; ++i) {
        bytes[48 + 4U * i] = 255;
        bytes[49 + 4U * i] = 128;
        put_u32(bytes + 72 + 12U * i, 0x3f800000);
        put_u32(bytes + 112 + 16U * i, 0x3f800000);
        put_u32(bytes + 124 + 16U * i, 0xbf800000);
        bytes[176 + 4U * i] = bytes[177 + 4U * i] = 255;
    }
    const uint8_t indices[] = {0, 1, 2, 2, 3};
    memcpy(bytes + 192, indices, sizeof(indices));
    for (unsigned binary = 0; binary < 2; ++binary) {
        char json[2048];
        const int size = snprintf(json, sizeof(json), "{\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":197%s}],%s",
            binary != 0 ? "" : ",\"uri\":\"values.bin\"", json_body);
        assert_true(size > 0 && (size_t)size < sizeof(json));
        fixture f = {.data = bytes, .size = 197};
        sulfur_gltf_document *document = NULL;
        sulfur_gltf_diagnostic diag;
        if (binary != 0) {
            uint8_t glb[2304] = {0};
            const size_t padded = ((size_t)size + 3) & ~(size_t)3;
            memcpy(glb, "glTF", 4);
            put_u32(glb + 4, 2);
            put_u32(glb + 8, (uint32_t)(padded + 28U + sizeof(bytes)));
            put_u32(glb + 12, (uint32_t)padded);
            memcpy(glb + 16, "JSON", 4);
            memset(glb + 20, ' ', padded);
            memcpy(glb + 20, json, (size_t)size);
            put_u32(glb + 20 + padded, sizeof(bytes));
            memcpy(glb + 24 + padded, "BIN\0", 4);
            memcpy(glb + 28 + padded, bytes, sizeof(bytes));
            assert_int_equal(sulfur_gltf_document_load_memory(glb, padded + 28U + sizeof(bytes), NULL, NULL, &diag,
                &document), SUCCESS);
            const sulfur_model_configuration model_config = {.format = SULFUR_MODEL_GLB};
            sulfur_model *model;
            assert_int_equal(sulfur_model_load_memory(glb, padded + 28U + sizeof(bytes), NULL, &model_config,
                NULL, &model), SUCCESS);
            const sulfur_scene_asset *scene = sulfur_model_get_scene(model);
            assert_int_equal(scene->node_count, 2);
            assert_int_equal(scene->mesh_count, 1);
            sulfur_model_destroy(model);
        } else {
            sulfur_gltf_configuration config;
            sulfur_gltf_configuration_default(&config);
            config.resolve_relative = resolve;
            config.resolve_user = &f;
            assert_int_equal(load(json, &config, &diag, &document), SUCCESS);
            sulfur_mesh *limited;
            assert_int_equal(sulfur_gltf_build_mesh(document, 0, &(sulfur_mesh_limits){.max_indices = 3}, &diag,
                &limited), SULFUR_STATUS_INVALID_RANGE);
            assert_null(limited);
            assert_int_equal(diag.kind, SULFUR_GLTF_DIAGNOSTIC_CONVERSION);
            const sulfur_model_configuration model_config = {.gltf = &config};
            sulfur_model *model;
            assert_int_equal(sulfur_model_load_memory(json, (size_t)size, NULL, &model_config, NULL, &model), SUCCESS);
            assert_int_equal(sulfur_model_get_scene(model)->mesh_count, 1);
            sulfur_model_destroy(model);
            char path[] = "/tmp/sulfur-model-XXXXXX";
            const int fd = mkstemp(path);
            assert_true(fd >= 0);
            assert_int_equal(close(fd), 0);
            write_file(path, json, (size_t)size);
            assert_int_equal(sulfur_model_load_file(path, &model_config, NULL, &model), SUCCESS);
            assert_int_equal(sulfur_model_get_scene(model)->mesh_count, 1);
            sulfur_model_destroy(model);
            assert_int_equal(unlink(path), 0);
        }
        sulfur_mesh *mesh;
        assert_int_equal(sulfur_gltf_build_mesh(document, 0, NULL, &diag, &mesh), SUCCESS);
        sulfur_scene *scene;
        assert_int_equal(sulfur_gltf_build_scene(document, SULFUR_GLTF_NO_INDEX, &diag, &scene), SUCCESS);
        sulfur_gltf_document_destroy(document);
        assert_int_equal(f.releases, binary == 0 ? 3 : 0);
        const sulfur_scene_asset *published = sulfur_scene_get_asset(scene);
        assert_int_equal(published->mesh_count, 1);
        assert_int_equal(published->nodes[0].mesh, published->nodes[1].mesh);
        assert_non_null(published->meshes[0].source_mappings);
        sulfur_scene_instance *pose;
        assert_int_equal(sulfur_scene_instance_create(published, &pose), SUCCESS);
        sulfur_scene_destroy(scene);
        assert_string_equal(sulfur_scene_node_mesh(pose, 0)->name, "mixed");
        assert_ptr_equal(sulfur_scene_node_mesh(pose, 0), sulfur_scene_node_mesh(pose, 1));
        assert_int_equal(sulfur_scene_instance_update(pose), SUCCESS);
        sulfur_scene_instance_destroy(pose);
        const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
        assert_int_equal(asset->section_count, 3);
        assert_int_equal(asset->index_count, 19);
        assert_int_equal(asset->sections[1].topology, SULFUR_MESH_LINES);
        assert_int_equal(asset->sections[1].index_count, 4);
        assert_int_equal(asset->sections[2].index_count, 9);
        assert_string_equal(asset->sections[0].object, "mixed");
        const uint32_t first = asset->indices[0];
        assert_float_equal(asset->colors[first].y, 128.f / 255.f, .00001f);
        assert_float_equal(asset->colors[first].w, 1.f, .00001f);
        assert_float_equal(asset->texcoords[first].x, 1.f, .00001f);
        assert_float_equal(asset->tangents[first].w, -1.f, .00001f);
        assert_float_equal(asset->normals[first].z, 1.f, .00001f);
        assert_int_equal(asset->attribute_set_count, 2);
        sulfur_mesh_attribute_set uv, color;
        assert_int_equal(sulfur_mesh_asset_get_attribute_set(asset, SULFUR_MESH_TEXCOORD, 1, &uv), SUCCESS);
        assert_int_equal(sulfur_mesh_asset_get_attribute_set(asset, SULFUR_MESH_COLOR, 1, &color), SUCCESS);
        assert_int_equal(uv.source_indices[first], 0);
        assert_int_equal(color.source_indices[asset->indices[6]], UINT32_MAX);
        assert_float_equal(((const sulfur_vec4f *)color.data)[first].y, 128.f / 255.f, .00001f);
        assert_true(asset->sections[0].source.present);
        assert_int_equal(asset->sections[0].source.material, 0);
        assert_int_equal(asset->sections[0].material, 0);
        sulfur_mesh_mappings map;
        assert_int_equal(sulfur_mesh_get_mappings(mesh, &map), SUCCESS);
        assert_int_equal(map.section_identities[2], 2);
        assert_int_equal(map.corners[10].batch, 2);
        assert_int_equal(map.corners[11].corner, 1);
        assert_int_equal(map.corners[13].corner, 2);
        assert_int_equal(map.corners[13].face, 1);
        sulfur_mesh_quality quality;
        assert_int_equal(sulfur_mesh_asset_validate(asset,
            &(sulfur_mesh_validation){.checks = SULFUR_MESH_CHECK_GEOMETRY}, &quality), SUCCESS);
        assert_true(quality.unreferenced_vertices > 0);
        assert_int_equal(quality.degenerate_triangles, 2);
        sulfur_mesh_destroy(mesh);
    }
}

static void test_scene_selection_and_transforms(void **state)
{
    (void)state;
    static const char json[] = "{\"asset\":{\"version\":\"2.0\"},\"scene\":1,"
        "\"scenes\":[{\"nodes\":[3]},{\"nodes\":[0,2]},{}],"
        "\"cameras\":[{\"type\":\"perspective\",\"perspective\":{\"yfov\":1,\"znear\":0.1}}],"
        "\"accessors\":[{\"componentType\":5126,\"count\":1,\"type\":\"SCALAR\",\"min\":[0],\"max\":[0]},"
        "{\"componentType\":5126,\"count\":1,\"type\":\"VEC3\"}],"
        "\"animations\":[{\"samplers\":[{\"input\":0,\"output\":1}],\"channels\":["
        "{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}},"
        "{\"sampler\":0,\"target\":{\"node\":3,\"path\":\"translation\"}}]}],"
        "\"nodes\":[{\"name\":\"parent\",\"children\":[1],\"translation\":[2,0,0],"
        "\"rotation\":[0,0,0.70710678,0.70710678],\"scale\":[2,3,1]},"
        "{\"name\":\"child\",\"matrix\":[-1,0,0,0,0,2,0,0,0,0,1,0,1,0,0,1]},"
        "{\"name\":\"root\",\"camera\":0,\"translation\":[0,4,0]},{\"name\":\"other\"}]}";
    sulfur_gltf_document *document;
    assert_int_equal(load(json, NULL, NULL, &document), SUCCESS);
    sulfur_scene *explicit_scene;
    assert_int_equal(sulfur_gltf_build_scene(document, 0, NULL, &explicit_scene), SUCCESS);
    assert_string_equal(sulfur_scene_get_asset(explicit_scene)->nodes[0].name, "other");
    sulfur_scene_destroy(explicit_scene);
    assert_int_equal(sulfur_gltf_build_scene(document, 2, NULL, &explicit_scene), SUCCESS);
    assert_int_equal(sulfur_scene_get_asset(explicit_scene)->node_count, 0);
    sulfur_scene_destroy(explicit_scene);
    assert_int_equal(sulfur_gltf_build_scene(document, 3, NULL, &explicit_scene), SULFUR_STATUS_INVALID_RANGE);
    sulfur_gltf_document_destroy(document);

    sulfur_model *model;
    assert_int_equal(sulfur_model_load_memory(json, strlen(json), NULL, NULL, NULL, &model), SUCCESS);
    sulfur_model *selected;
    const sulfur_model_configuration opts = {.format = SULFUR_MODEL_GLTF, .gltf_scene_selection = 1};
    assert_int_equal(sulfur_model_load_memory(json, strlen(json), NULL, &opts, NULL, &selected), SUCCESS);
    assert_string_equal(sulfur_model_get_scene(selected)->nodes[0].name, "other");
    sulfur_model_destroy(selected);
    const sulfur_scene_asset *asset = sulfur_model_get_scene(model);
    assert_int_equal(asset->node_count, 3);
    assert_int_equal(asset->nodes[1].parent, 0);
    assert_int_equal(asset->nodes[2].parent, UINT32_MAX);
    assert_int_equal(asset->axes.up, SULFUR_SCENE_AXIS_POSITIVE_Y);
    assert_float_equal(asset->nodes[1].rest.scale.x, -1.f, .0001f);
    sulfur_scene_instance *a, *b;
    assert_int_equal(sulfur_scene_instance_create(asset, &a), SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &b), SUCCESS);
    const sulfur_gltf_scene_sources *sources = sulfur_model_get_gltf_sources(model);
    assert_non_null(sources);
    assert_int_equal(sources->scene, 1);
    uint32_t root_definition;
    assert_int_equal(sulfur_scene_get_occurrence_definition(asset, 2, &root_definition), SUCCESS);
    sulfur_model_destroy(model);
    assert_int_equal(sources->nodes[root_definition].node, 2);
    assert_int_equal(sources->nodes[root_definition].links.camera, 0);
    assert_int_equal(sources->channel_count, 1);
    assert_int_equal(sources->channels[0].target.node, 0);
    assert_int_equal(sources->channels[0].target.output_accessor, 1);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_update(a), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(a, 1, &world, NULL), SUCCESS);
    assert_float_equal(world.m[3], 2., .0001);
    assert_float_equal(world.m[7], 2., .0001);
    assert_float_equal(world.m[4], -2., .0001);
    assert_int_equal(sulfur_scene_instance_set_local(a, 0, sulfur_mat4f_identity()), SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(a), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(a, 1, &world, NULL), SUCCESS);
    assert_float_equal(world.m[3], 1., .0001);
    assert_int_equal(sulfur_scene_instance_update(b), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(b, 1, &world, NULL), SUCCESS);
    assert_float_equal(world.m[3], 2., .0001);
    sulfur_scene_instance_destroy(a);
    sulfur_scene_instance_destroy(b);
}

static void test_scene_cameras_and_lights(void **state)
{
    (void)state;
    static const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_lights_punctual\"],\"extensionsRequired\":[\"KHR_lights_punctual\"],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[{\"type\":\"directional\",\"name\":\"Sun\"},"
        "{\"type\":\"point\",\"range\":4,\"intensity\":3},{\"type\":\"spot\",\"spot\":{\"innerConeAngle\":0.2}}]}},"
        "\"cameras\":[{\"name\":\"Infinite\",\"type\":\"perspective\","
        "\"perspective\":{\"yfov\":1,\"aspectRatio\":2,\"znear\":1}},"
        "{\"name\":\"Plan\",\"type\":\"orthographic\",\"orthographic\":{\"xmag\":-2,\"ymag\":1,\"znear\":0,\"zfar\":8}},"
        "{\"type\":\"perspective\",\"perspective\":{\"yfov\":1,\"znear\":1,\"zfar\":5}}],"
        "\"scenes\":[{\"nodes\":[0,2,3,4,5,6,7]}],"
        "\"nodes\":[{\"children\":[1],\"translation\":[2,0,0],\"scale\":[3,2,1]},"
        "{\"camera\":0,\"translation\":[1,0,0],\"rotation\":[0,0.38268343,0,0.92387953],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"light\":0}}},"
        "{\"camera\":0},{\"camera\":1,\"scale\":[2,7,1]},"
        "{\"camera\":2},{\"extensions\":{\"KHR_lights_punctual\":{\"light\":1}}},"
        "{\"extensions\":{\"KHR_lights_punctual\":{\"light\":2}}},"
        "{\"extensions\":{\"KHR_lights_punctual\":{\"light\":1}}}]}";
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    assert_int_equal(load(json,NULL,&diagnostic,&document),SUCCESS);
    assert_int_equal(sulfur_gltf_document_validate(document,&diagnostic),SUCCESS);
    sulfur_scene *scene;
    assert_int_equal(sulfur_gltf_build_scene(document,SULFUR_GLTF_NO_INDEX,&diagnostic,&scene),SUCCESS);
    assert_int_equal(diagnostic.kind,SULFUR_GLTF_DIAGNOSTIC_NONE);
    sulfur_gltf_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->camera_count,3);
    assert_int_equal(asset->light_count,3);
    assert_int_equal(asset->nodes[1].camera,asset->nodes[2].camera);
    assert_int_equal(asset->nodes[5].light,asset->nodes[7].light);
    assert_string_equal(asset->cameras[asset->nodes[1].camera].name,"Infinite");
    assert_string_equal(asset->lights[asset->nodes[1].light].name,"Sun");
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SUCCESS);
    sulfur_scene_destroy(scene);
    assert_int_equal(sulfur_scene_instance_update(instance),SUCCESS);
    sulfur_scene_camera_pose pose;
    sulfur_mat4f projection;
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,1,1,&pose),SUCCESS);
    assert_float_equal(pose.origin.x,5,1e-6);
    assert_true(isinf(pose.far_plane));
    sulfur_vec3d direction;
    assert_int_equal(sulfur_quatd_rotate_vec3(pose.orientation,(sulfur_vec3d){0,0,-1},&direction),SUCCESS);
    assert_float_equal(direction.x,-0.70710678,1e-6);
    assert_float_equal(direction.z,-0.70710678,1e-6);
    assert_int_equal(sulfur_scene_camera_projection(&pose,1,&projection),SUCCESS);
    assert_float_equal(projection.m[0],0.5f/tanf(0.5f),1e-5);
    assert_float_equal(projection.m[10],-1,1e-6);
    assert_float_equal(projection.m[11],-1,1e-6);
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,3,2,&pose),SUCCESS);
    assert_true(pose.orthographic);
    assert_float_equal(pose.orthographic_size.x,4,1e-6);
    assert_float_equal(pose.orthographic_size.y,2,1e-6);
    assert_int_equal(sulfur_scene_camera_projection(&pose,2,&projection),SUCCESS);
    assert_float_equal(projection.m[0],-0.5,1e-6);
    assert_float_equal(projection.m[5],-1,1e-6);
    assert_float_equal(projection.m[11],0,1e-6);
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,4,1,&pose),SUCCESS);
    assert_int_equal(sulfur_scene_camera_projection(&pose,1,&projection),SUCCESS);
    assert_float_equal(projection.m[10],-1.25,1e-6);
    const sulfur_scene_light *point = &asset->lights[asset->nodes[5].light];
    assert_int_equal(point->type,SULFUR_LIGHT_POINT);
    assert_int_equal(point->profile.intensity_unit,SULFUR_LIGHT_INTENSITY_CANDELA);
    assert_int_equal(point->profile.attenuation,SULFUR_LIGHT_SMOOTH_INVERSE_SQUARE);
    assert_float_equal(point->range,4,1e-6);
    const sulfur_scene_light *spot = &asset->lights[asset->nodes[6].light];
    assert_int_equal(spot->type,SULFUR_LIGHT_SPOT);
    assert_int_equal(spot->profile.falloff,SULFUR_SPOT_SQUARED_COSINE);
    assert_false(spot->range_limited);
    sulfur_scene_instance_destroy(instance);

    const char invalid[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_lights_punctual\"],\"extensions\":{\"KHR_lights_punctual\":"
        "{\"lights\":[{\"type\":\"spot\",\"spot\":{\"innerConeAngle\":0.9,\"outerConeAngle\":0.1}}]}}}";
    assert_int_equal(load(invalid,NULL,&diagnostic,&document),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_string_equal(diagnostic.property,"KHR_lights_punctual.lights");
}

static void test_hierarchy_errors(void **state)
{
    (void)state;
    const char *invalid[] = {
        "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{\"children\":[1]}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{\"children\":[1,1]},{}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{\"children\":[1]},{\"children\":[0]}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{},{\"children\":[0]},{\"children\":[0]}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"scenes\":[{\"nodes\":[0,0]}],\"nodes\":[{}]}",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        sulfur_gltf_document *document;
        assert_int_equal(load(invalid[i], NULL, NULL, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(document);
    }
    char deep[8192];
    size_t length = (size_t)snprintf(deep,sizeof(deep),"{\"asset\":{\"version\":\"2.0\"},\"nodes\":[");
    for (unsigned i = 1; i <= 256; ++i) {
        length += (size_t)snprintf(deep+length,sizeof(deep)-length,"{\"children\":[%u]},",i);
    }
    snprintf(deep+length,sizeof(deep)-length,"{}]}");
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    assert_int_equal(load(deep, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_string_equal(diagnostic.property, "nodes");
    assert_null(document);
}

static void test_image_resources(void **state)
{
    (void)state;
    const char png[] = "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAMAAAAFCAYAAACAcVaiAAAABGdBTUEAAYagMeiWXwAAABlJREFUeJxjaGBgcGD4D8UoHAaG/3CAmwMAd7kkX0IcR5AAAAAASUVORK5CYII=";
    const char jpeg[] = "data:image/jpeg;base64,"
        "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/"
        "wAALCAABAAEBAREA/8QAFAABAAAAAAAAAAAAAAAAAAAAAP/EABQQAQAAAAAAAAAAAAAAAAAAAAD/2gAIAQEAAD8AP//Z";
    char json[2048];
    snprintf(json, sizeof(json), "{\"asset\":{\"version\":\"2.0\"},\"images\":[{\"uri\":\"%s\"},{\"uri\":\"%s\"}]}",
        png, jpeg);
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    sulfur_gltf_image_information source;
    sulfur_image_information info;
    const uint8_t *pixels, *numeric;
    assert_int_equal(sulfur_gltf_get_image(document, 0, &source), SUCCESS);
    assert_string_equal(source.uri, png);
    assert_int_equal(source.buffer_view, SULFUR_GLTF_NO_INDEX);
    assert_int_equal(sulfur_image_get_information(source.image, &info), SUCCESS);
    assert_int_equal(info.width, 3);
    assert_int_equal(info.height, 5);
    assert_int_equal(sulfur_image_get_pixels(source.image, &pixels), SUCCESS);
    assert_int_equal(sulfur_image_get_data_pixels(source.image, &numeric), SUCCESS);
    assert_ptr_equal(pixels, numeric);
    assert_int_equal(pixels[0], 128);
    assert_int_equal(pixels[3], 64);
    assert_int_equal(sulfur_gltf_get_image(document, 1, &source), SUCCESS);
    assert_string_equal(source.uri, jpeg);
    assert_int_equal(sulfur_image_get_information(source.image, &info), SUCCESS);
    assert_int_equal(info.width, 1);
    assert_int_equal(sulfur_image_get_pixels(source.image, &pixels), SUCCESS);
    assert_int_equal(pixels[0], 128);
    assert_int_equal(pixels[3], 255);
    assert_int_equal(sulfur_gltf_get_image(document, 2, &source), SULFUR_STATUS_INVALID_RANGE);
    sulfur_gltf_document_destroy(document);

    const sulfur_gltf_configuration limits[] = {
        {.max_images = 1}, {.max_image_source_bytes = 97}, {.max_image_decoded_bytes = 59},
        {.max_decoded_image_bytes = 63}, {.max_image_dimension = 4},
    };
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); ++i) {
        assert_int_equal(load(json, &limits[i], &diagnostic, &document), SULFUR_STATUS_INVALID_RANGE);
        assert_null(document);
    }
    snprintf(json, sizeof(json), "{\"asset\":{\"version\":\"2.0\"},\"images\":[{\"uri\":\"%s\",\"mimeType\":\"image/jpeg\"}]}",
        png);
    assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(document);

    sulfur_asset_resource encoded;
    char media[64];
    assert_int_equal(sulfur_asset_data_uri_decode(png, 1024, media, &encoded), SUCCESS);
    fixture external = {.data = encoded.data, .size = encoded.size, .expected_reference = "pixels.bin"};
    sulfur_gltf_configuration config = {.resolve_relative = resolve, .resolve_user = &external,
        .cancelled = cancelled, .cancel_user = &external};
    snprintf(json, sizeof(json), "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"uri\":\"pixels.bin\","
        "\"byteLength\":%zu}],\"bufferViews\":[{\"buffer\":0,\"byteLength\":%zu}],"
        "\"images\":[{\"bufferView\":0,\"mimeType\":\"image/png\"}]}",
        encoded.size, encoded.size);
    assert_int_equal(load(json, &config, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_get_image(document, 0, &source), SUCCESS);
    assert_int_equal(source.buffer_view, 0);
    assert_int_equal(sulfur_image_get_pixels(source.image, &pixels), SUCCESS);
    assert_int_equal(pixels[3], 64);
    sulfur_gltf_document_destroy(document);
    assert_int_equal(external.releases, 1);

    external = (fixture){.data = encoded.data, .size = encoded.size, .expected_reference = "pixels.png"};
    snprintf(json, sizeof(json), "{\"asset\":{\"version\":\"2.0\"},\"images\":["
        "{\"uri\":\"pixels.png\"},{\"name\":\"Embedded map\",\"uri\":\"%s\"}]}", png);
    config.max_decoded_image_bytes = 60;
    assert_int_equal(load(json, &config, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_get_image(document, 0, &source), SUCCESS);
    assert_string_equal(source.resolved, "https://example.invalid/buffer");
    assert_string_equal(source.effective, "https://example.invalid/effective");
    sulfur_gltf_image_information embedded;
    assert_int_equal(sulfur_gltf_get_image(document, 1, &embedded), SUCCESS);
    assert_string_equal(embedded.name, "Embedded map");
    assert_string_equal(embedded.uri, png);
    assert_ptr_equal(embedded.image, source.image);
    assert_null(embedded.effective);
    assert_int_equal(external.releases, 1);
    sulfur_gltf_document_destroy(document);
    external.cancel = true;
    external.requests = 0;
    assert_int_equal(load(json, &config, &diagnostic, &document), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(diagnostic.asset.kind, SULFUR_ASSET_CANCELLED);
    assert_int_equal(external.releases, 2);
    sulfur_asset_resource_release(&encoded);

    static const char *invalid[] = {
        "\"images\":[{\"uri\":\"data:image/png;base64,iVBORw0KGgo=\"}]",
        "\"images\":[{\"bufferView\":0}]",
        "\"images\":[{\"uri\":\"data:image/png;base64,iVBORw0KGgo=\",\"bufferView\":0,\"mimeType\":\"image/png\"}]",
        "\"samplers\":[{\"minFilter\":0}]",
        "\"samplers\":[{\"magFilter\":9987}]",
        "\"materials\":[{\"alphaMode\":\"UNKNOWN\"}]",
        "\"textures\":[{\"source\":1}]",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        snprintf(json, sizeof(json), "{\"asset\":{\"version\":\"2.0\"},"
            "\"buffers\":[{\"byteLength\":4,\"uri\":\"data:application/octet-stream;base64,AAAAAA==\"}],"
            "\"bufferViews\":[{\"buffer\":0,\"byteLength\":4}],%s}", invalid[i]);
        assert_int_not_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
        assert_null(document);
    }
}

static void test_webp_texture_sources(void **state)
{
    (void)state;
    const char webp[] = "data:image/webp;base64,"
        "UklGRkQAAABXRUJQVlA4TDgAAAAvAUAAEB9AIEAR/j9xwxWbhAKIQhr5Y2XQEhIQ1SArLRaFBMRZ3ReHReZhNd9ASYAAKMpIRP9jAA==";
    const char png[] = "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAMAAAAFCAYAAACAcVaiAAAABGdBTUEAAYagMeiWXwAAABlJREFUeJxjaGBgcGD4D8UoHAaG/3CAmwMAd7kkX0IcR5AAAAAASUVORK5CYII=";
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"EXT_texture_webp\"],%s"
        "\"images\":[{\"uri\":\"%s\"},{\"uri\":\"%s\"}],"
        "\"textures\":[{\"source\":0,\"extensions\":{\"EXT_texture_webp\":{\"source\":1}}}]}";
    char json[1024];
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_image_information core, alternate;

    snprintf(json, sizeof(json), format, "", "unused.png", webp);
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
    assert_int_equal(sulfur_gltf_get_image(document, 0, &core), SUCCESS);
    assert_null(core.image);
    assert_int_equal(sulfur_gltf_get_image(document, 1, &alternate), SUCCESS);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(alternate.image, &pixels), SUCCESS);
    assert_int_equal(pixels[7], 100);
    sulfur_gltf_document_destroy(document);

    const char invalid[] = "data:image/webp;base64,UklGRgAAAABXRUJQ";
    snprintf(json, sizeof(json), format, "", png, invalid);
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_get_image(document, 0, &core), SUCCESS);
    assert_int_equal(sulfur_gltf_get_image(document, 1, &alternate), SUCCESS);
    assert_non_null(core.image);
    assert_null(alternate.image);
    sulfur_gltf_document_destroy(document);

    snprintf(json, sizeof(json), format, "\"extensionsRequired\":[\"EXT_texture_webp\"],", png, invalid);
    assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(document);
}

static void test_basis_texture_sources(void **state)
{
    (void)state;
    const char valid[] = "data:image/ktx2;base64,"
        "q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAAAAAAAAAAAAQAAAAIAAAAAAAAAgAAAACwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAADAAAAAAAAAABAAAAAAAAAAEAAAAAAAAACwAAAAAAAAABAAAAAAAAAAEAAAAAAAAAAsAAAAAAAAAAIAKACmAQIAAwMAABAAAAAAAAAAAAB/AwAAAAAAAAAA/////wAAAAAPAAAA/gEA/gH+ARABAAAAV8TUXBUAAAAAAAAAAAAAAA==";
    const char png[] = "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAMAAAAFCAYAAACAcVaiAAAABGdBTUEAAYagMeiWXwAAABlJREFUeJxjaGBgcGD4D8UoHAaG/3CAmwMAd7kkX0IcR5AAAAAASUVORK5CYII=";
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"KHR_texture_basisu\"],%s"
        "\"images\":[{\"uri\":\"%s\"},{\"uri\":\"%s\"}],"
        "\"textures\":[{%s\"extensions\":{\"KHR_texture_basisu\":{\"source\":1}}}]}";
    const char required[] = "\"extensionsRequired\":[\"KHR_texture_basisu\"],";
    const char invalid[] = "data:image/ktx2;base64,q0tUWCAyMLsNChoK";
    char json[1024];
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_image_information core, basis;
    snprintf(json, sizeof(json), format, required, "unused.png", valid, "\"source\":0,");
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
    assert_int_equal(sulfur_gltf_get_image(document, 0, &core), SUCCESS);
    assert_null(core.image);
    assert_int_equal(sulfur_gltf_get_image(document, 1, &basis), SUCCESS);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(basis.image, &pixels), SUCCESS);
    assert_memory_equal(pixels, ((const uint8_t[]){34,166,230,170}), 4);
    sulfur_gltf_document_destroy(document);

    snprintf(json, sizeof(json), format, "", png, invalid, "\"source\":0,");
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_get_image(document, 0, &core), SUCCESS);
    assert_non_null(core.image);
    assert_int_equal(sulfur_gltf_get_image(document, 1, &basis), SUCCESS);
    assert_null(basis.image);
    sulfur_gltf_document_destroy(document);

    snprintf(json, sizeof(json), format, required, png, invalid, "\"source\":0,");
    assert_int_not_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_null(document);
}

static void test_draco_geometry(void **state)
{
    (void)state;
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_draco_mesh_compression\"],"
        "\"extensionsRequired\":[\"KHR_draco_mesh_compression\"],"
        "\"buffers\":[{\"byteLength\":61,\"uri\":\"data:application/octet-stream;base64,"
        "%cFJBQ08CAgEAAAABAwEAAQIBAQAJAwAAAAAAgL6amZm+AAAAAAAAgD6amZm+AAAAAAAAAACamZk+AAAAAA==\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":61}],"
        "\"accessors\":[{\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
        "\"min\":[-0.25,-0.3,0],\"max\":[0.25,0.3,0]},"
        "{\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],"
        "\"meshes\":[{\"primitives\":[{\"mode\":%u,\"indices\":1,\"attributes\":{\"POSITION\":0},"
        "\"extensions\":{\"KHR_draco_mesh_compression\":{\"bufferView\":0,\"attributes\":{\"POSITION\":0}}}}]}]}";
    char json[sizeof(format)];
    snprintf(json, sizeof(json), format, 'R', 4U);
    sulfur_gltf_document *document = NULL;
    sulfur_gltf_diagnostic diagnostic;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    const float expected[] = {-.25f,-.3f,0, .25f,-.3f,0, 0,.3f,0};
    float points[9];
    assert_int_equal(sulfur_gltf_accessor_read_f32(document, 0, 0, 3, points, 9), SUCCESS);
    assert_memory_equal(points, expected, sizeof(points));
    uint32_t indices[3];
    assert_int_equal(sulfur_gltf_accessor_read_u32(document, 1, 0, 3, indices, 3), SUCCESS);
    assert_memory_equal(indices, ((uint32_t[]){0,1,2}), sizeof(indices));
    sulfur_mesh *mesh;
    assert_int_equal(sulfur_gltf_build_mesh(document, 0, NULL, &diagnostic, &mesh), SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count, 3);
    sulfur_mesh_destroy(mesh);
    sulfur_gltf_document_destroy(document);

    snprintf(json, sizeof(json), format, 'R', 5U);
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_accessor_read_u32(document, 1, 0, 3, indices, 3), SUCCESS);
    assert_memory_equal(indices, ((uint32_t[]){0,1,2}), sizeof(indices));
    assert_int_equal(sulfur_gltf_build_mesh(document, 0, NULL, &diagnostic, &mesh), SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->section_count, 1);
    assert_int_equal(sulfur_mesh_view(mesh)->sections[0].topology, SULFUR_MESH_TRIANGLES);
    assert_int_equal(sulfur_mesh_view(mesh)->index_count, 3);
    sulfur_mesh_destroy(mesh);
    sulfur_gltf_document_destroy(document);

    snprintf(json, sizeof(json), format, 'A', 4U);
    assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(document);
    assert_string_equal(diagnostic.property, "KHR_draco_mesh_compression");
}

static void test_material_variants(void **state)
{
    (void)state;
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_variants\"],\"extensionsRequired\":[\"KHR_materials_variants\"],"
        "\"extensions\":{\"KHR_materials_variants\":{\"variants\":[{\"name\":\"Green\"},{\"name\":\"Blue\"}]}},"
        "\"buffers\":[{\"byteLength\":36,\"uri\":\"data:application/octet-stream;base64,"
        "AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
        "\"min\":[0,0,0],\"max\":[1,1,0]}],"
        "\"materials\":[{\"name\":\"default\"},{\"name\":\"green\"},{\"name\":\"blue\"}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"material\":0,"
        "\"extensions\":{\"KHR_materials_variants\":{\"mappings\":[{\"material\":1,\"variants\":[0]},"
        "{\"material\":2,\"variants\":[%u]}]}}},{\"attributes\":{\"POSITION\":0},\"material\":0}]}],"
        "\"nodes\":[{\"mesh\":0},{\"mesh\":0}],\"scenes\":[{\"nodes\":[0,1]}]}";
    char json[sizeof(format)];
    snprintf(json, sizeof(json), format, 0U);
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diagnostic.kind, SULFUR_GLTF_DIAGNOSTIC_EXTENSION);
    assert_null(document);
    snprintf(json, sizeof(json), format, 1U);
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    sulfur_gltf_object_information variant;
    assert_int_equal(sulfur_gltf_get_object(document, SULFUR_GLTF_MATERIAL_VARIANT, 1, &variant), SUCCESS);
    assert_string_equal(variant.name, "Blue");
    sulfur_scene *scene;
    assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
    sulfur_gltf_document_destroy(document);

    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->material_variant_count, 2);
    assert_string_equal(asset->material_variants[0].name, "Green");
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(asset->meshes[0].geometry.section_count, 2);
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SUCCESS);
    sulfur_scene_destroy(scene);
    assert_int_equal(sulfur_scene_instance_get_material_variant(first), UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_set_material_variant(first, 0), SUCCESS);
    const uint64_t revision = sulfur_scene_instance_material_revision(first);
    assert_int_equal(sulfur_scene_instance_set_material_variant(first, 0), SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_material_variant(first, 2), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_scene_instance_material_revision(first), revision);
    const sulfur_mesh_material *material;
    uint32_t shared;
    assert_int_equal(sulfur_scene_instance_resolve_material(first, 1, 0, &shared, &material), SUCCESS);
    assert_int_equal(shared, 1);
    assert_string_equal(material->name, "green");
    assert_int_equal(sulfur_scene_instance_resolve_material(first, 1, 1, &shared, &material), SUCCESS);
    assert_int_equal(shared, 0);
    assert_int_equal(sulfur_scene_instance_resolve_material(second, 1, 0, &shared, &material), SUCCESS);
    assert_int_equal(shared, 0);

    sulfur_mesh_material edited = asset->materials[2];
    edited.pbr.roughness = .25f;
    assert_int_equal(sulfur_scene_instance_set_shared_material(first, 2, &edited), SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_material_variant(first, 1), SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_material(first, 0, 0, 0), SUCCESS);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, 0, 0, &shared, &material), SUCCESS);
    assert_int_equal(shared, 0);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, 1, 0, &shared, &material), SUCCESS);
    assert_int_equal(shared, 2);
    assert_float_equal(material->pbr.roughness, .25f, 0.f);
    assert_int_equal(sulfur_scene_instance_set_material_variant(first, UINT32_MAX), SUCCESS);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, 1, 0, &shared, &material), SUCCESS);
    assert_int_equal(shared, 0);
    assert_int_equal(sulfur_scene_instance_set_material_variant(first, 0), SUCCESS);
    sulfur_scene_instance_reset(first);
    assert_int_equal(sulfur_scene_instance_get_material_variant(first), UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, 1, 0, &shared, &material), SUCCESS);
    assert_int_equal(shared, 0);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_instance_destroy(second);
}

static void test_emissive_strength(void **state)
{
    (void)state;
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_emissive_strength\",\"KHR_materials_unlit\"],"
        "\"extensionsRequired\":[\"KHR_materials_emissive_strength\"],"
        "\"materials\":[{\"emissiveFactor\":[0.25,0.5,1]%s}],"
        "\"nodes\":[{}],\"scenes\":[{\"nodes\":[0]}]}";
    const struct {
        const char *extensions;
        float expected;
    } valid[] = {
        {"", 1.f},
        {",\"extensions\":{\"KHR_materials_emissive_strength\":{}}", 1.f},
        {",\"extensions\":{\"KHR_materials_emissive_strength\":{\"emissiveStrength\":0}}", 0.f},
        {",\"extensions\":{\"KHR_materials_emissive_strength\":{\"emissiveStrength\":8.5}}", 8.5f},
    };
    char json[512];
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); ++i) {
        snprintf(json, sizeof(json), format, valid[i].extensions);
        assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
        assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
        assert_null(sulfur_gltf_get_diagnostic(document));
        sulfur_scene *scene;
        assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
        sulfur_gltf_document_destroy(document);
        const sulfur_mesh_material *material = sulfur_scene_get_asset(scene)->materials;
        assert_float_equal(material->pbr.emissive_intensity, valid[i].expected, 0.f);
        assert_float_equal(material->emissive.x, .25f, 0.f);
        assert_float_equal(material->emissive.y, .5f, 0.f);
        assert_float_equal(material->emissive.z, 1.f, 0.f);
        sulfur_scene_destroy(scene);
    }
    const char *invalid[] = {"-1", "1e50", "true", "null", "\"2\"", "[]"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char extension[128];
        snprintf(extension, sizeof(extension),
            ",\"extensions\":{\"KHR_materials_emissive_strength\":{\"emissiveStrength\":%s}}", invalid[i]);
        snprintf(json, sizeof(json), format, extension);
        assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(document);
    }
    snprintf(json, sizeof(json), format,
        ",\"extensions\":{\"KHR_materials_unlit\":{},\"KHR_materials_emissive_strength\":{}}");
    assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diagnostic.kind, SULFUR_GLTF_DIAGNOSTIC_EXTENSION);
    assert_null(document);
}

static void test_index_of_refraction(void **state)
{
    (void)state;
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_ior\"],\"extensionsRequired\":[\"KHR_materials_ior\"],"
        "\"materials\":[{%s}],\"scenes\":[{}]}";
    const struct {
        const char *material;
        float reflectance;
    } valid[] = {
        {"", .04f},
        {"\"extensions\":{\"KHR_materials_ior\":{}}", .04f},
        {"\"extensions\":{\"KHR_materials_ior\":{\"ior\":1.5}}", .04f},
        {"\"extensions\":{\"KHR_materials_ior\":{\"ior\":1}}", 0.f},
        {"\"extensions\":{\"KHR_materials_ior\":{\"ior\":2.42}}", .17239492f},
        {"\"extensions\":{\"KHR_materials_ior\":{\"ior\":0}}", 1.f},
        {"\"extensions\":{\"KHR_materials_ior\":{\"ior\":1e100}}", 1.f},
    };
    char json[512];
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    for (size_t i = 0; i < sizeof(valid) / sizeof(*valid); ++i) {
        snprintf(json, sizeof(json), format, valid[i].material);
        assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
        assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
        assert_null(sulfur_gltf_get_diagnostic(document));
        sulfur_scene *scene;
        assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
        sulfur_gltf_document_destroy(document);
        const sulfur_mesh_material *material = sulfur_scene_get_asset(scene)->materials;
        assert_float_equal(material->pbr.specular_reflectance, valid[i].reflectance, .000001f);
        sulfur_scene_destroy(scene);
    }
    const char *invalid[] = {"-1", "0.5", "0.999999999", "1e-324", "1e400", "true", "null", "\"2\"", "[]"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char extension[128];
        snprintf(extension, sizeof(extension), "\"extensions\":{\"KHR_materials_ior\":{\"ior\":%s}}", invalid[i]);
        snprintf(json, sizeof(json), format, extension);
        assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(document);
    }
    const char *excluded[] = {"KHR_materials_unlit", "KHR_materials_pbrSpecularGlossiness"};
    for (size_t i = 0; i < sizeof(excluded) / sizeof(*excluded); ++i) {
        char extension[128];
        snprintf(extension, sizeof(extension), "\"extensions\":{\"KHR_materials_ior\":{},\"%s\":{}}", excluded[i]);
        snprintf(json, sizeof(json), format, extension);
        assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_int_equal(diagnostic.kind, SULFUR_GLTF_DIAGNOSTIC_EXTENSION);
        assert_string_equal(diagnostic.property, "KHR_materials_ior");
        assert_null(document);
    }
}

static void test_pbr_layers(void **state)
{
    (void)state;
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_specular\",\"KHR_materials_clearcoat\","
        "\"KHR_materials_sheen\",\"KHR_materials_anisotropy\",\"KHR_texture_transform\"],"
        "\"extensionsRequired\":[\"KHR_materials_specular\",\"KHR_materials_clearcoat\","
        "\"KHR_materials_sheen\",\"KHR_materials_anisotropy\"],"
        "\"images\":[{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNocPjvAAAFAwIA7risDgAAAABJRU5ErkJggg==\"}],"
        "\"samplers\":[{\"magFilter\":9728,\"wrapS\":33071}],\"textures\":[{\"source\":0,\"sampler\":0}],"
        "\"materials\":[{\"extensions\":{%s}}],\"nodes\":[{}],\"scenes\":[{\"nodes\":[0]}]}";
    const char authored[] =
        "\"KHR_materials_specular\":{\"specularFactor\":0.5,\"specularColorFactor\":[3,1,0],"
            "\"specularTexture\":{\"index\":0},\"specularColorTexture\":{\"index\":0}},"
        "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":0.75,\"clearcoatRoughnessFactor\":0.25,"
            "\"clearcoatTexture\":{\"index\":0},\"clearcoatRoughnessTexture\":{\"index\":0},"
            "\"clearcoatNormalTexture\":{\"index\":0,\"scale\":-0.5}},"
        "\"KHR_materials_sheen\":{\"sheenColorFactor\":[0.75,0.5,0.25],\"sheenRoughnessFactor\":0.5,"
            "\"sheenColorTexture\":{\"index\":0},\"sheenRoughnessTexture\":{\"index\":0}},"
        "\"KHR_materials_anisotropy\":{\"anisotropyStrength\":0.5,\"anisotropyRotation\":-2,"
            "\"anisotropyTexture\":{\"index\":0,\"extensions\":{\"KHR_texture_transform\":"
            "{\"texCoord\":2,\"offset\":[0.25,0],\"rotation\":0.5}}}}";
    const char defaults[] = "\"KHR_materials_specular\":{},\"KHR_materials_clearcoat\":{},"
        "\"KHR_materials_sheen\":{},\"KHR_materials_anisotropy\":{}";
    char json[2048];
    sulfur_gltf_document *document;
    sulfur_gltf_diagnostic diagnostic;
    for (size_t i = 0; i < 2; ++i) {
        snprintf(json, sizeof(json), format, i ? authored : defaults);
        assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
        assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
        sulfur_scene *scene;
        assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
        sulfur_gltf_document_destroy(document);
        const sulfur_mesh_pbr_material *pbr = &sulfur_scene_get_asset(scene)->materials[0].pbr;
        const sulfur_pbr_layers *layers = &pbr->layers;
        assert_true(layers->specular_enabled);
        assert_float_equal(layers->specular_strength, i ? .5f : 1.f, 0.f);
        assert_float_equal(layers->specular_color.x, i ? 3.f : 1.f, 0.f);
        assert_float_equal(layers->clearcoat, i ? .75f : 0.f, 0.f);
        assert_float_equal(layers->clearcoat_roughness, i ? .25f : 0.f, 0.f);
        assert_float_equal(layers->clearcoat_normal_strength, i ? -.5f : 1.f, 0.f);
        assert_float_equal(layers->sheen_color.x, i ? .75f : 0.f, 0.f);
        assert_float_equal(layers->sheen_roughness, i ? .5f : 0.f, 0.f);
        assert_float_equal(layers->anisotropy, i ? .5f : 0.f, 0.f);
        assert_float_equal(layers->anisotropy_rotation, i ? -2.f : 0.f, 0.f);
        if (i) {
            const sulfur_mesh_map *maps = pbr->layer_maps;
            for (size_t j = 0; j < SULFUR_PBR_TRANSMISSION; ++j) {
                assert_true(maps[j].enabled);
                assert_ptr_equal(maps[j].texture, maps[0].texture);
                assert_int_equal(maps[j].sampler.magnification, SULFUR_TEXTURE_FILTER_NEAREST);
                assert_int_equal(maps[j].sampler.wrap_u, SULFUR_TEXTURE_WRAP_CLAMP);
            }
            assert_int_equal(maps[SULFUR_PBR_SPECULAR_STRENGTH].channel, SULFUR_TEXTURE_ALPHA);
            assert_int_equal(maps[SULFUR_PBR_CLEARCOAT].channel, SULFUR_TEXTURE_RED);
            assert_int_equal(maps[SULFUR_PBR_CLEARCOAT_ROUGHNESS].channel, SULFUR_TEXTURE_GREEN);
            assert_int_equal(maps[SULFUR_PBR_SHEEN_ROUGHNESS].channel, SULFUR_TEXTURE_ALPHA);
            assert_int_equal(maps[SULFUR_PBR_ANISOTROPY].texcoord_set, 2);
            assert_float_equal(maps[SULFUR_PBR_ANISOTROPY].offset.x, .25f, 0.f);
            assert_float_equal(maps[SULFUR_PBR_ANISOTROPY].rotation, .5f, 0.f);
        }
        sulfur_scene_destroy(scene);
    }
    const char *invalid[] = {
        "\"KHR_materials_specular\":{\"specularFactor\":true}",
        "\"KHR_materials_specular\":{\"specularColorFactor\":[1,0,-1]}",
        "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":1.1}",
        "\"KHR_materials_clearcoat\":{\"clearcoatRoughnessFactor\":null}",
        "\"KHR_materials_clearcoat\":{\"clearcoatNormalTexture\":{\"index\":0,\"scale\":[]}}",
        "\"KHR_materials_sheen\":{\"sheenColorFactor\":[0,false,0]}",
        "\"KHR_materials_sheen\":{\"sheenRoughnessFactor\":-1}",
        "\"KHR_materials_anisotropy\":{\"anisotropyStrength\":2}",
        "\"KHR_materials_anisotropy\":{\"anisotropyRotation\":1e100}",
        "\"KHR_materials_unlit\":{},\"KHR_materials_sheen\":{}",
        "\"KHR_materials_pbrSpecularGlossiness\":{},\"KHR_materials_clearcoat\":{}",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        snprintf(json, sizeof(json), format, invalid[i]);
        assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(document);
    }
}

static void test_optical_materials(void **state)
{
    (void)state;
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_transmission\",\"KHR_materials_volume\","
        "\"KHR_materials_iridescence\",\"KHR_materials_dispersion\"],"
        "\"extensionsRequired\":[\"KHR_materials_transmission\",\"KHR_materials_volume\","
        "\"KHR_materials_iridescence\",\"KHR_materials_dispersion\"],"
        "\"images\":[{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNocPjvAAAFAwIA7risDgAAAABJRU5ErkJggg==\"}],"
        "\"textures\":[{\"source\":0}],\"materials\":[{\"doubleSided\":true,\"extensions\":{%s}}],"
        "\"nodes\":[{}],\"scenes\":[{\"nodes\":[0]}]}";
    const char authored[] =
        "\"KHR_materials_transmission\":{\"transmissionFactor\":0.75,\"transmissionTexture\":{\"index\":0}},"
        "\"KHR_materials_volume\":{\"thicknessFactor\":2,\"thicknessTexture\":{\"index\":0},"
        "\"attenuationColor\":[1,0.5,0],\"attenuationDistance\":4},"
        "\"KHR_materials_iridescence\":{\"iridescenceFactor\":0.5,\"iridescenceIor\":1.5,"
        "\"iridescenceThicknessMinimum\":300,\"iridescenceThicknessMaximum\":200,"
        "\"iridescenceTexture\":{\"index\":0},\"iridescenceThicknessTexture\":{\"index\":0}},"
        "\"KHR_materials_dispersion\":{\"dispersion\":2}";
    const char defaults[] =
        "\"KHR_materials_transmission\":{},\"KHR_materials_volume\":{},"
        "\"KHR_materials_iridescence\":{},\"KHR_materials_dispersion\":{}";
    char json[2048];
    for (size_t i = 0; i < 2; ++i) {
        snprintf(json, sizeof(json), format, i ? authored : defaults);
        sulfur_gltf_document *document;
        sulfur_gltf_diagnostic diagnostic;
        assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
        assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
        sulfur_scene *scene;
        assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
        sulfur_gltf_document_destroy(document);
        const sulfur_mesh_material *material = sulfur_scene_get_asset(scene)->materials;
        const sulfur_pbr_optics *optics = &material->pbr.layers.optics;
        assert_int_equal(material->double_sided, i == 0);
        assert_float_equal(optics->transmission, i ? .75f : 0.f, 0.f);
        assert_float_equal(optics->thickness, i ? 2.f : 0.f, 0.f);
        if (i) {
            assert_float_equal(optics->attenuation_distance, 4.f, 0.f);
        } else {
            assert_true(isinf(optics->attenuation_distance));
        }
        assert_float_equal(optics->attenuation_color.y, i ? .5f : 1.f, 0.f);
        assert_float_equal(optics->iridescence, i ? .5f : 0.f, 0.f);
        assert_float_equal(optics->iridescence_ior, i ? 1.5f : 1.3f, 0.f);
        assert_float_equal(optics->iridescence_thickness_min_nm, i ? 300.f : 100.f, 0.f);
        assert_float_equal(optics->iridescence_thickness_max_nm, i ? 200.f : 400.f, 0.f);
        assert_float_equal(optics->dispersion, i ? 2.f : 0.f, 0.f);
        const sulfur_mesh_map *maps = material->pbr.layer_maps;
        for (size_t j = SULFUR_PBR_TRANSMISSION; j < SULFUR_PBR_DIFFUSE_TRANSMISSION; ++j) {
            assert_int_equal(maps[j].enabled, i != 0);
            assert_true(sulfur_pbr_layer_map_uses_data(j));
        }
        assert_int_equal(maps[SULFUR_PBR_TRANSMISSION].channel, SULFUR_TEXTURE_RED);
        assert_int_equal(maps[SULFUR_PBR_THICKNESS].channel, SULFUR_TEXTURE_GREEN);
        assert_int_equal(maps[SULFUR_PBR_IRIDESCENCE].channel, SULFUR_TEXTURE_RED);
        assert_int_equal(maps[SULFUR_PBR_IRIDESCENCE_THICKNESS].channel, SULFUR_TEXTURE_GREEN);
        sulfur_scene_destroy(scene);
    }
    const char *invalid[] = {
        "\"KHR_materials_transmission\":{\"transmissionFactor\":true}",
        "\"KHR_materials_transmission\":{\"transmissionFactor\":1.1}",
        "\"KHR_materials_transmission\":{},\"KHR_materials_volume\":{\"attenuationDistance\":0}",
        "\"KHR_materials_transmission\":{},\"KHR_materials_volume\":{\"attenuationDistance\":1e100}",
        "\"KHR_materials_volume\":{\"thicknessFactor\":1}",
        "\"KHR_materials_iridescence\":{\"iridescenceIor\":0.9}",
        "\"KHR_materials_iridescence\":{\"iridescenceThicknessMaximum\":-1}",
        "\"KHR_materials_dispersion\":{\"dispersion\":0.5}",
        "\"KHR_materials_unlit\":{},\"KHR_materials_transmission\":{}",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        snprintf(json, sizeof(json), format, invalid[i]);
        sulfur_gltf_document *document;
        sulfur_gltf_diagnostic diagnostic;
        assert_int_equal(load(json, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(document);
    }
}

static void test_asset_url_alternatives(void **state)
{
    (void)state;
    const char *const references[] = {"first","","last"};
    size_t attempt = 0, index;
    assert_true(sulfur_asset_next_alternative(references,3,2,&attempt,&index));
    assert_int_equal(index,2);
    assert_true(sulfur_asset_next_alternative(references,3,2,&attempt,&index));
    assert_int_equal(index,0);
    assert_false(sulfur_asset_next_alternative(references,3,2,&attempt,&index));
    sulfur_asset_location location = {.resolved = "redirect", .effective = "destination"};
    const char ancestry[] = "other\0redirect";
    assert_true(sulfur_asset_location_in_ancestry(&location,"original",ancestry,sizeof(ancestry)));
    assert_false(sulfur_asset_location_in_ancestry(&location,"original",ancestry,sizeof(ancestry)-1));
    assert_false(sulfur_asset_location_matches(&location,"original","original"));
    assert_true(sulfur_asset_location_matches(&(sulfur_asset_location){0},"original","original"));

    sulfur_asset_transfer_scope scope = {.limit = {2,5}};
    size_t allowed = 0;
    assert_int_equal(sulfur_asset_transfer_scope_begin(&scope,7,&allowed),SUCCESS);
    assert_int_equal(allowed,5);
    assert_true(sulfur_asset_transfer_scope_charge(&scope,2));
    assert_false(sulfur_asset_transfer_scope_charge(&scope,4));
    assert_int_equal(sulfur_asset_transfer_scope_begin(&scope,7,&allowed),SUCCESS);
    assert_int_equal(allowed,3);
    assert_int_equal(sulfur_asset_transfer_scope_begin(&scope,1,&allowed),SULFUR_STATUS_INVALID_RANGE);
}

static void append_f32(uint8_t *buffer, size_t *offset, const float *values, size_t count)
{
    memcpy(buffer + *offset, values, count * sizeof(float));
    *offset += count * sizeof(float);
}

static void test_animation_pointers(void **state)
{
    (void)state;
    const struct {
        const char *pointer;
        const char *type;
        unsigned components;
        float a[4], b[4];
    } channels[] = {
        {"/nodes/0/translation", "VEC3", 3, {0, 0, 0, 0}, {2, 4, 6, 0}},
        {"/nodes/0/rotation", "VEC4", 4, {0, 0, 0, 1}, {0, 1, 0, 0}},
        {"/nodes/0/scale", "VEC3", 3, {1, 1, 1, 0}, {3, 3, 3, 0}},
        {"/nodes/0/weights", "SCALAR", 1, {0, 0, 0, 0}, {.8f, 0, 0, 0}},
        {"/cameras/0/perspective/yfov", "SCALAR", 1, {.6f, 0, 0, 0}, {1.4f, 0, 0, 0}},
        {"/cameras/0/perspective/znear", "SCALAR", 1, {.1f, 0, 0, 0}, {2.f, 0, 0, 0}},
        {"/cameras/0/perspective/zfar", "SCALAR", 1, {1.f, 0, 0, 0}, {10.f, 0, 0, 0}},
        {"/cameras/0/perspective/aspectRatio", "SCALAR", 1, {1.f, 0, 0, 0}, {2.f, 0, 0, 0}},
        {"/cameras/1/orthographic/xmag", "SCALAR", 1, {1.f, 0, 0, 0}, {-3.f, 0, 0, 0}},
        {"/cameras/1/orthographic/ymag", "SCALAR", 1, {2.f, 0, 0, 0}, {4.f, 0, 0, 0}},
        {"/cameras/1/orthographic/znear", "SCALAR", 1, {0.f, 0, 0, 0}, {1.f, 0, 0, 0}},
        {"/cameras/1/orthographic/zfar", "SCALAR", 1, {5.f, 0, 0, 0}, {25.f, 0, 0, 0}},
        {"/extensions/KHR_lights_punctual/lights/0/color", "VEC3", 3, {.2f, .4f, .6f, 0}, {.8f, .6f, .4f, 0}},
        {"/extensions/KHR_lights_punctual/lights/0/intensity", "SCALAR", 1, {2.f, 0, 0, 0}, {10.f, 0, 0, 0}},
        {"/extensions/KHR_lights_punctual/lights/0/range", "SCALAR", 1, {5.f, 0, 0, 0}, {15.f, 0, 0, 0}},
        {"/extensions/KHR_lights_punctual/lights/0/spot/innerConeAngle", "SCALAR", 1, {.1f, 0, 0, 0}, {.5f, 0, 0, 0}},
        {"/extensions/KHR_lights_punctual/lights/0/spot/outerConeAngle", "SCALAR", 1, {.2f, 0, 0, 0}, {.7f, 0, 0, 0}},
        {"/materials/0/pbrMetallicRoughness/baseColorFactor", "VEC4", 4, {.2f, .4f, .6f, .8f}, {.6f, .8f, 1.f, .4f}},
        {"/materials/0/pbrMetallicRoughness/metallicFactor", "SCALAR", 1, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {"/materials/0/pbrMetallicRoughness/roughnessFactor", "SCALAR", 1, {.3f, 0, 0, 0}, {.9f, 0, 0, 0}},
        {"/materials/0/emissiveFactor", "VEC3", 3, {.1f, .2f, .3f, 0}, {.5f, .6f, .7f, 0}},
        {"/materials/0/alphaCutoff", "SCALAR", 1, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {"/materials/0/normalTexture/scale", "SCALAR", 1, {.4f, 0, 0, 0}, {1.2f, 0, 0, 0}},
        {"/materials/0/occlusionTexture/strength", "SCALAR", 1, {.2f, 0, 0, 0}, {.6f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_emissive_strength/emissiveStrength", "SCALAR", 1, {1.f, 0, 0, 0}, {5.f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_ior/ior", "SCALAR", 1, {1.5f, 0, 0, 0}, {2.5f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_specular/specularFactor", "SCALAR", 1, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_specular/specularColorFactor", "VEC3", 3, {.2f, .4f, .6f, 0}, {.6f, .8f, 1.f, 0}},
        {"/materials/0/extensions/KHR_materials_clearcoat/clearcoatFactor", "SCALAR", 1, {.2f, 0, 0, 0}, {.6f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_clearcoat/clearcoatRoughnessFactor", "SCALAR", 1, {.1f, 0, 0, 0}, {.5f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/scale", "SCALAR", 1, {.5f, 0, 0, 0}, {1.5f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_sheen/sheenColorFactor", "VEC3", 3, {.2f, .1f, .4f, 0}, {.6f, .5f, .8f, 0}},
        {"/materials/0/extensions/KHR_materials_sheen/sheenRoughnessFactor", "SCALAR", 1, {.3f, 0, 0, 0}, {.7f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_anisotropy/anisotropyStrength", "SCALAR", 1, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_anisotropy/anisotropyRotation", "SCALAR", 1, {.5f, 0, 0, 0}, {1.5f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_transmission/transmissionFactor", "SCALAR", 1, {.1f, 0, 0, 0}, {.9f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_volume/thicknessFactor", "SCALAR", 1, {.5f, 0, 0, 0}, {2.5f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_volume/attenuationDistance", "SCALAR", 1, {2.f, 0, 0, 0}, {6.f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_volume/attenuationColor", "VEC3", 3, {.2f, .4f, .6f, 0}, {.8f, .6f, .4f, 0}},
        {"/materials/0/extensions/KHR_materials_iridescence/iridescenceFactor", "SCALAR", 1, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_iridescence/iridescenceIor", "SCALAR", 1, {1.2f, 0, 0, 0}, {1.8f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_iridescence/iridescenceThicknessMinimum", "SCALAR", 1, {100.f, 0, 0, 0}, {200.f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_iridescence/iridescenceThicknessMaximum", "SCALAR", 1, {400.f, 0, 0, 0}, {600.f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_dispersion/dispersion", "SCALAR", 1, {.1f, 0, 0, 0}, {.5f, 0, 0, 0}},
        {"/materials/0/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/offset", "VEC2", 2, {.1f, .2f, 0, 0}, {.5f, .6f, 0, 0}},
        {"/materials/0/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/scale", "VEC2", 2, {1.f, 2.f, 0, 0}, {3.f, 4.f, 0, 0}},
        {"/materials/0/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/rotation", "SCALAR", 1, {.2f, 0, 0, 0}, {.8f, 0, 0, 0}},
        {"/materials/0/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform/rotation", "SCALAR", 1, {.1f, 0, 0, 0}, {.9f, 0, 0, 0}},
        {"/materials/0/normalTexture/extensions/KHR_texture_transform/offset", "VEC2", 2, {.2f, .3f, 0, 0}, {.6f, .7f, 0, 0}},
        {"/materials/0/occlusionTexture/extensions/KHR_texture_transform/scale", "VEC2", 2, {2.f, 2.f, 0, 0}, {4.f, 4.f, 0, 0}},
        {"/materials/0/emissiveTexture/extensions/KHR_texture_transform/rotation", "SCALAR", 1, {.4f, 0, 0, 0}, {1.2f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_clearcoat/clearcoatTexture/extensions/KHR_texture_transform/rotation", "SCALAR", 1, {.3f, 0, 0, 0}, {.7f, 0, 0, 0}},
        {"/materials/0/extensions/KHR_materials_iridescence/iridescenceThicknessTexture/extensions/KHR_texture_transform/offset", "VEC2", 2, {.5f, .25f, 0, 0}, {.9f, .75f, 0, 0}},
        {"/materials/0/extensions/KHR_materials_diffuse_transmission/diffuseTransmissionTexture/extensions/KHR_texture_transform/offset", "VEC2", 2, {.1f, .2f, 0, 0}, {.4f, .6f, 0, 0}},
        {"/materials/0/extensions/KHR_materials_diffuse_transmission/diffuseTransmissionColorTexture/extensions/KHR_texture_transform/scale", "VEC2", 2, {1.f, 1.f, 0, 0}, {2.f, 3.f, 0, 0}},
    };
    const size_t channel_count = sizeof(channels) / sizeof(channels[0]);
    uint8_t binary[4096] = {0};
    size_t bin_size = 0;
    const float positions[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float uvs[] = {0, 0, 1, 0, 0, 1};
    const float tangents[] = {1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1};
    const float morph_delta[] = {0, 1, 0, 0, 1, 0, 0, 1, 0};
    const float times[] = {0.f, 1.f};
    const size_t pos_off = bin_size; append_f32(binary, &bin_size, positions, 9);
    const size_t norm_off = bin_size; append_f32(binary, &bin_size, normals, 9);
    const size_t uv_off = bin_size; append_f32(binary, &bin_size, uvs, 6);
    const size_t tan_off = bin_size; append_f32(binary, &bin_size, tangents, 12);
    const size_t morph_off = bin_size; append_f32(binary, &bin_size, morph_delta, 9);
    const size_t time_off = bin_size; append_f32(binary, &bin_size, times, 2);
    size_t out_offsets[64];
    for (size_t i = 0; i < channel_count; ++i) {
        out_offsets[i] = bin_size;
        append_f32(binary, &bin_size, channels[i].a, channels[i].components);
        append_f32(binary, &bin_size, channels[i].b, channels[i].components);
    }

    char *json = malloc(32768);
    assert_non_null(json);
    size_t used = (size_t)snprintf(json, 32768,
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_animation_pointer\",\"KHR_lights_punctual\",\"KHR_texture_transform\","
        "\"KHR_materials_emissive_strength\",\"KHR_materials_ior\",\"KHR_materials_specular\","
        "\"KHR_materials_clearcoat\",\"KHR_materials_sheen\",\"KHR_materials_anisotropy\","
        "\"KHR_materials_transmission\",\"KHR_materials_volume\",\"KHR_materials_iridescence\","
        "\"KHR_materials_dispersion\",\"KHR_materials_diffuse_transmission\"],"
        "\"extensionsRequired\":[\"KHR_animation_pointer\",\"KHR_lights_punctual\",\"KHR_texture_transform\"],"
        "\"buffers\":[{\"uri\":\"data.bin\",\"byteLength\":%zu}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":%zu}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]},"
        "{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
        "{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
        "{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"},"
        "{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0,1,0],\"max\":[0,1,0]},"
        "{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[1]}",
        bin_size, bin_size, pos_off, norm_off, uv_off, tan_off, morph_off, time_off);
    for (size_t i = 0; i < channel_count; ++i) {
        used += (size_t)snprintf(json + used, 32768 - used,
            ",{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":2,\"type\":\"%s\"}",
            out_offsets[i], channels[i].type);
    }
    used += (size_t)snprintf(json + used, 32768 - used,
        "],"
        "\"images\":[{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNocPjvAAAFAwIA7risDgAAAABJRU5ErkJggg==\"}],"
        "\"textures\":[{\"source\":0}],"
        "\"materials\":[{\"alphaMode\":\"MASK\","
        "\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},\"metallicRoughnessTexture\":{\"index\":0}},"
        "\"normalTexture\":{\"index\":0},\"occlusionTexture\":{\"index\":0},\"emissiveTexture\":{\"index\":0},"
        "\"extensions\":{"
        "\"KHR_materials_emissive_strength\":{\"emissiveStrength\":1},"
        "\"KHR_materials_ior\":{\"ior\":1.5},"
        "\"KHR_materials_specular\":{\"specularTexture\":{\"index\":0},\"specularColorTexture\":{\"index\":0}},"
        "\"KHR_materials_clearcoat\":{\"clearcoatTexture\":{\"index\":0},\"clearcoatRoughnessTexture\":{\"index\":0},\"clearcoatNormalTexture\":{\"index\":0}},"
        "\"KHR_materials_sheen\":{\"sheenColorTexture\":{\"index\":0},\"sheenRoughnessTexture\":{\"index\":0}},"
        "\"KHR_materials_anisotropy\":{\"anisotropyTexture\":{\"index\":0}},"
        "\"KHR_materials_transmission\":{\"transmissionFactor\":0.1,\"transmissionTexture\":{\"index\":0}},"
        "\"KHR_materials_volume\":{\"thicknessFactor\":0.5,\"attenuationDistance\":2,\"thicknessTexture\":{\"index\":0}},"
        "\"KHR_materials_iridescence\":{\"iridescenceTexture\":{\"index\":0},\"iridescenceThicknessTexture\":{\"index\":0}},"
        "\"KHR_materials_dispersion\":{\"dispersion\":0.1},"
        "\"KHR_materials_diffuse_transmission\":{\"diffuseTransmissionFactor\":0.2,"
        "\"diffuseTransmissionTexture\":{\"index\":0},\"diffuseTransmissionColorTexture\":{\"index\":0}}}}],"
        "\"cameras\":["
        "{\"type\":\"perspective\",\"perspective\":{\"yfov\":0.6,\"znear\":0.1,\"zfar\":1,\"aspectRatio\":1}},"
        "{\"type\":\"orthographic\",\"orthographic\":{\"xmag\":1,\"ymag\":2,\"znear\":0,\"zfar\":5}}],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[{\"type\":\"spot\",\"intensity\":2,\"range\":5,"
        "\"spot\":{\"innerConeAngle\":0.1,\"outerConeAngle\":0.2}}]}},"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"TANGENT\":3},"
        "\"targets\":[{\"POSITION\":4}],\"material\":0}]}],"
        "\"nodes\":[{\"mesh\":0,\"camera\":0,\"extensions\":{\"KHR_lights_punctual\":{\"light\":0}}},{\"camera\":1}],"
        "\"scenes\":[{\"nodes\":[0,1]}],"
        "\"animations\":[{\"name\":\"AllPointers\",\"samplers\":[");
    for (size_t i = 0; i < channel_count; ++i) {
        used += (size_t)snprintf(json + used, 32768 - used,
            "%s{\"input\":5,\"output\":%zu,\"interpolation\":\"LINEAR\"}", i == 0 ? "" : ",", 6 + i);
    }
    used += (size_t)snprintf(json + used, 32768 - used, "],\"channels\":[");
    for (size_t i = 0; i < channel_count; ++i) {
        used += (size_t)snprintf(json + used, 32768 - used,
            "%s{\"sampler\":%zu,\"target\":{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"%s\"}}}}",
            i == 0 ? "" : ",", i, channels[i].pointer);
    }
    used += (size_t)snprintf(json + used, 32768 - used, "]}]}");
    assert_true(used < 32768);

    fixture buffer = {.data = binary, .size = bin_size};
    sulfur_gltf_configuration config = {.resolve_relative = resolve, .resolve_user = &buffer};
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_document *document = NULL;
    assert_int_equal(load(json, &config, &diagnostic, &document), SUCCESS);
    free(json);
    assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);

    sulfur_gltf_animation_channel info;
    assert_int_equal(sulfur_gltf_get_animation_channel(document, 0, 4, &info), SUCCESS);
    assert_int_equal(info.path, SULFUR_GLTF_POINTER);
    assert_int_equal(info.node, SULFUR_GLTF_NO_INDEX);

    sulfur_scene *scene = NULL;
    const sulfur_gltf_scene_sources *sources = NULL;
    assert_int_equal(sulfur_gltf_build_scene_with_sources(document, 0, &diagnostic, &scene, &sources), SUCCESS);
    assert_non_null(sources);
    assert_int_equal(sources->channel_count, channel_count);
    sulfur_gltf_document_destroy(document);

    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->clip_count, 1U);
    assert_int_equal(asset->clips[0].track_count, channel_count + 1U);

    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SUCCESS);
    const sulfur_animation_sample s_full = {.clip = &asset->clips[0], .time = 1.0};
    const sulfur_animation_sample s_mid = {.clip = &asset->clips[0], .time = .5};
    assert_int_equal(sulfur_animation_apply(first, &s_full, NULL, 0.f), SUCCESS);
    assert_int_equal(sulfur_animation_apply(second, &s_mid, NULL, 0.f), SUCCESS);

    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(first, 0U, &world, NULL), SUCCESS);
    assert_float_equal((float)world.m[3], 2.f, 1e-5f);
    assert_float_equal((float)world.m[7], 4.f, 1e-5f);
    assert_float_equal((float)world.m[11], 6.f, 1e-5f);
    float morph = 0.f;
    assert_int_equal(sulfur_scene_instance_get_morph(first, 0U, 0U, &morph), SUCCESS);
    assert_float_equal(morph, .8f, 1e-6f);

    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(first, 0U, 1.f, &pose), SUCCESS);
    assert_float_equal(pose.vertical_fov, 1.4f, 1e-6f);
    assert_float_equal(pose.near_plane, 2.f, 1e-6f);
    assert_float_equal(pose.far_plane, 10.f, 1e-6f);
    assert_float_equal(pose.aspect, 2.f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_camera_pose(first, 1U, 1.f, &pose), SUCCESS);
    assert_true(pose.orthographic && pose.orthographic_flip_x && !pose.orthographic_flip_y);
    assert_float_equal(pose.orthographic_size.x, 6.f, 1e-6f);
    assert_float_equal(pose.orthographic_size.y, 8.f, 1e-6f);
    assert_float_equal(pose.near_plane, 1.f, 1e-6f);
    assert_float_equal(pose.far_plane, 25.f, 1e-6f);

    const sulfur_scene_light *light = NULL;
    assert_int_equal(sulfur_scene_instance_get_light(first, 0U, &light), SUCCESS);
    assert_float_equal(light->color.x, .8f, 1e-6f);
    assert_float_equal(light->intensity, 10.f, 1e-6f);
    assert_float_equal(light->range, 15.f, 1e-6f);
    assert_float_equal(light->inner_cone, .5f, 1e-6f);
    assert_float_equal(light->outer_cone, .7f, 1e-6f);

    const sulfur_mesh_material *m = NULL;
    assert_int_equal(sulfur_scene_instance_get_shared_material(first, 0U, &m), SUCCESS);
    assert_float_equal(m->diffuse.x, .6f, 1e-6f);
    assert_float_equal(m->opacity, .4f, 1e-6f);
    assert_float_equal(m->pbr.metallic, .8f, 1e-6f);
    assert_float_equal(m->pbr.roughness, .9f, 1e-6f);
    assert_float_equal(m->emissive.z, .7f, 1e-6f);
    assert_float_equal(m->alpha_cutoff, .8f, 1e-6f);
    assert_float_equal(m->pbr.normal_strength, 1.2f, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.value_gain, .6f, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.value_base, .4f, 1e-6f);
    assert_float_equal(m->pbr.emissive_intensity, 5.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.ior, 2.5f, 1e-6f);
    assert_float_equal(m->pbr.layers.specular_strength, .8f, 1e-6f);
    assert_float_equal(m->pbr.layers.specular_color.z, 1.f, 1e-6f);
    assert_float_equal(m->pbr.layers.clearcoat, .6f, 1e-6f);
    assert_float_equal(m->pbr.layers.clearcoat_roughness, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.clearcoat_normal_strength, 1.5f, 1e-6f);
    assert_float_equal(m->pbr.layers.sheen_color.z, .8f, 1e-6f);
    assert_float_equal(m->pbr.layers.sheen_roughness, .7f, 1e-6f);
    assert_float_equal(m->pbr.layers.anisotropy, .8f, 1e-6f);
    assert_float_equal(m->pbr.layers.anisotropy_rotation, 1.5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.transmission, .9f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.thickness, 2.5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.attenuation_distance, 6.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.attenuation_color.x, .8f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence, .8f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence_ior, 1.8f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence_thickness_min_nm, 200.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.iridescence_thickness_max_nm, 600.f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.dispersion, .5f, 1e-6f);
    assert_float_equal(m->diffuse_map.offset.x, .5f, 1e-6f);
    assert_float_equal(m->diffuse_map.scale.y, 4.f, 1e-6f);
    assert_float_equal(m->diffuse_map.rotation, .8f, 1e-6f);
    assert_float_equal(m->pbr.metallic_map.rotation, .9f, 1e-6f);
    assert_float_equal(m->pbr.roughness_map.rotation, .9f, 1e-6f);
    assert_float_equal(m->pbr.normal_map.offset.y, .7f, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.scale.x, 4.f, 1e-6f);
    assert_float_equal(m->pbr.emissive_map.rotation, 1.2f, 1e-6f);
    assert_float_equal(m->pbr.layer_maps[SULFUR_PBR_CLEARCOAT].rotation, .7f, 1e-6f);
    assert_float_equal(m->pbr.layer_maps[SULFUR_PBR_IRIDESCENCE_THICKNESS].offset.x, .9f, 1e-6f);
    assert_float_equal(m->pbr.layer_maps[SULFUR_PBR_DIFFUSE_TRANSMISSION].offset.x, .4f, 1e-6f);
    assert_float_equal(m->pbr.layer_maps[SULFUR_PBR_DIFFUSE_TRANSMISSION].offset.y, .6f, 1e-6f);
    assert_float_equal(m->pbr.layer_maps[SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR].scale.x, 2.f, 1e-6f);
    assert_float_equal(m->pbr.layer_maps[SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR].scale.y, 3.f, 1e-6f);

    assert_int_equal(sulfur_scene_instance_get_shared_material(second, 0U, &m), SUCCESS);
    assert_float_equal(m->pbr.metallic, .5f, 1e-6f);
    assert_float_equal(m->pbr.layers.optics.ior, 2.f, 1e-6f);
    assert_float_equal(m->diffuse_map.rotation, .5f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_get_light(second, 0U, &light), SUCCESS);
    assert_float_equal(light->intensity, 6.f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_camera_pose(second, 0U, 1.f, &pose), SUCCESS);
    assert_float_equal(pose.vertical_fov, 1.f, 1e-6f);

    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_destroy(scene);
}

static void test_animation_pointer_validation(void **state)
{
    (void)state;
    const float data[] = {0.f, 1.f, .5f, .5f, 0.f, 1.f, 2.f, 0.f, 1.f, 2.f};
    fixture buffer = {.data = (const uint8_t *)data, .size = sizeof(data)};
    sulfur_gltf_configuration config = {.resolve_relative = resolve, .resolve_user = &buffer};
    const char template[] =
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_animation_pointer\",\"KHR_lights_punctual\",\"KHR_materials_unlit\",\"KHR_texture_transform\"],"
        "\"buffers\":[{\"uri\":\"a.bin\",\"byteLength\":40}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":40}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"byteOffset\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[1]},"
        "{\"bufferView\":0,\"byteOffset\":8,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
        "{\"bufferView\":0,\"byteOffset\":16,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}],"
        "\"materials\":[{},{\"extensions\":{\"KHR_materials_unlit\":{}}}],"
        "\"cameras\":[{\"type\":\"perspective\",\"perspective\":{\"yfov\":0.7,\"znear\":0.1,\"zfar\":10}},"
        "{\"type\":\"orthographic\",\"orthographic\":{\"xmag\":1,\"ymag\":1,\"znear\":0,\"zfar\":10}}],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[{\"type\":\"directional\"},{\"type\":\"point\"}]}},"
        "\"nodes\":[{\"matrix\":[1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]}],"
        "\"scenes\":[{\"nodes\":[0]}],"
        "\"animations\":[{\"samplers\":[{\"input\":0,\"output\":%u}],\"channels\":[{\"sampler\":0,\"target\":%s}]}]}";
    const struct {
        unsigned output;
        const char *target;
        sulfur_status expected;
    } cases[] = {
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"materials/0/alphaCutoff\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/01/alphaCutoff\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/0/alpha~2Cutoff\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":123}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"node\":0,\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/0/alphaCutoff\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\"}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"translation\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/0/alphaCutoff\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/9/alphaCutoff\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/1/pbrMetallicRoughness/metallicFactor\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/0/normalTexture/scale\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/0/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/rotation\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/cameras/0/orthographic/xmag\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/cameras/1/perspective/yfov\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/extensions/KHR_lights_punctual/lights/0/range\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/extensions/KHR_lights_punctual/lights/1/spot/innerConeAngle\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {2, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/nodes/0/translation\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {2, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/0/alphaCutoff\"}}}", SULFUR_STATUS_INVALID_ARGUMENT},
        {1, "{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":{\"pointer\":\"/materials/0/name\"}}}", SULFUR_STATUS_UNSUPPORTED},
    };
    char json[2048];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        snprintf(json, sizeof(json), template, cases[i].output, cases[i].target);
        sulfur_gltf_diagnostic diagnostic;
        sulfur_gltf_document *document = NULL;
        assert_int_equal(load(json, &config, &diagnostic, &document), cases[i].expected);
        assert_null(document);
    }

    const float bad_keys[] = {0.f, 1.f, .5f, 1.5f};
    fixture bad_buf = {.data = (const uint8_t *)bad_keys, .size = sizeof(bad_keys)};
    sulfur_gltf_configuration bad_cfg = {.resolve_relative = resolve, .resolve_user = &bad_buf};
    const char bad_json[] =
        "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"KHR_animation_pointer\"],"
        "\"buffers\":[{\"uri\":\"b.bin\",\"byteLength\":16}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":16}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"byteOffset\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[1]},"
        "{\"bufferView\":0,\"byteOffset\":8,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"}],"
        "\"materials\":[{}],\"nodes\":[{}],\"scenes\":[{\"nodes\":[0]}],"
        "\"animations\":[{\"samplers\":[{\"input\":0,\"output\":1}],\"channels\":[{\"sampler\":0,"
        "\"target\":{\"path\":\"pointer\",\"extensions\":{\"KHR_animation_pointer\":"
        "{\"pointer\":\"/materials/0/pbrMetallicRoughness/metallicFactor\"}}}}]}]}";
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_document *document = NULL;
    assert_int_equal(load(bad_json, &bad_cfg, &diagnostic, &document), SUCCESS);
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(scene);
    sulfur_gltf_document_destroy(document);
}

static void test_khr_meshopt_buffer(void **state)
{
    (void)state;
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_meshopt_compression\"],\"extensionsRequired\":[\"KHR_meshopt_compression\"],"
        "\"buffers\":[{\"uri\":\"data:application/octet-stream;base64,oaoAAAAAAAAAAAAAAAAAAAAAAAAAAACgPwA=\","
        "\"byteLength\":26},{\"byteLength\":4}],"
        "\"bufferViews\":[{\"buffer\":1,\"byteLength\":4,\"extensions\":{\"KHR_meshopt_compression\":{"
        "\"buffer\":0,\"byteLength\":26,\"byteStride\":4,\"count\":1,\"mode\":\"ATTRIBUTES\"}}}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":1,\"type\":\"SCALAR\"}]}";
    sulfur_gltf_document *document = NULL;
    sulfur_gltf_diagnostic diagnostic;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
    float value;
    assert_int_equal(sulfur_gltf_accessor_read_f32(document, 0, 0, 1, &value, 1), SUCCESS);
    assert_float_equal(value, 1.25f, 0.f);
    sulfur_gltf_document_destroy(document);
}

static void test_node_visibility(void **state)
{
    (void)state;
    const char json[] =
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_node_visibility\",\"KHR_animation_pointer\",\"KHR_lights_punctual\"],"
        "\"extensionsRequired\":[\"KHR_node_visibility\"],"
        "\"buffers\":[{\"uri\":\"data:application/octet-stream;base64,AAAAAAAAgD8AAIA/AAAAAA==\",\"byteLength\":16}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":16}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[1]},"
        "{\"bufferView\":0,\"byteOffset\":8,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"}],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[{\"type\":\"point\"}]}},"
        "\"nodes\":[{\"children\":[1],\"extensions\":{\"KHR_node_visibility\":{\"visible\":false}}},"
        "{\"children\":[2],\"extensions\":{\"KHR_node_visibility\":{\"visible\":true},"
        "\"KHR_lights_punctual\":{\"light\":0}}},{}],"
        "\"scenes\":[{\"nodes\":[0]}],"
        "\"animations\":[{\"samplers\":[{\"input\":0,\"output\":1,\"interpolation\":\"STEP\"}],"
        "\"channels\":[{\"sampler\":0,\"target\":{\"path\":\"pointer\",\"extensions\":{"
        "\"KHR_animation_pointer\":{\"pointer\":\"/nodes/1/extensions/KHR_node_visibility/visible\"}}}}]}]}";
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_document *document = NULL;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
    assert_int_equal(diagnostic.kind, SULFUR_GLTF_DIAGNOSTIC_NONE);
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
    sulfur_gltf_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->node_count, 3U);
    assert_int_equal(asset->clip_count, 1U);
    assert_int_equal(asset->clips[0].track_count, 1U);
    assert_int_equal(asset->clips[0].tracks[0].target, SULFUR_ANIMATION_VISIBILITY);
    assert_int_equal(asset->clips[0].tracks[0].scope, SULFUR_ANIMATION_DEFINITION);
    uint32_t root = UINT32_MAX, lamp = UINT32_MAX, child = UINT32_MAX;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        if (asset->nodes[i].parent == UINT32_MAX) root = i;
        if (asset->nodes[i].light != UINT32_MAX) lamp = i;
    }
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        if (asset->nodes[i].parent == lamp) child = i;
    }
    assert_int_not_equal(root, UINT32_MAX);
    assert_int_not_equal(lamp, UINT32_MAX);
    assert_int_not_equal(child, UINT32_MAX);
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SUCCESS);
    sulfur_scene_occurrence_state root_state, lamp_state, child_state;
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance, root, &root_state), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance, lamp, &lamp_state), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance, child, &child_state), SUCCESS);
    assert_int_equal(asset->clips[0].tracks[0].index, lamp_state.definition);
    sulfur_scene_definition_state definition;
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance, root_state.definition, &definition), SUCCESS);
    assert_false(definition.visible);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance, lamp_state.definition, &definition), SUCCESS);
    assert_true(definition.visible);
    assert_false(lamp_state.effective_visible);
    assert_false(child_state.effective_visible);
    const sulfur_scene_light *light = NULL;
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, lamp, UINT32_MAX, &light), SUCCESS);
    assert_null(light);
    assert_int_equal(sulfur_scene_instance_set_definition_visible(instance, root_state.definition, true), SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, lamp, UINT32_MAX, &light), SUCCESS);
    assert_non_null(light);
    const sulfur_animation_sample hidden = {.clip = &asset->clips[0], .time = 1.0};
    const sulfur_animation_sample shown = {.clip = &asset->clips[0], .time = 0.0};
    assert_int_equal(sulfur_animation_apply(instance, &hidden, NULL, 0.f), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance, lamp_state.definition, &definition), SUCCESS);
    assert_false(definition.visible);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance, child, &child_state), SUCCESS);
    assert_false(child_state.effective_visible);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, lamp, UINT32_MAX, &light), SUCCESS);
    assert_null(light);
    assert_int_equal(sulfur_animation_apply(instance, &shown, NULL, 0.f), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance, lamp_state.definition, &definition), SUCCESS);
    assert_true(definition.visible);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance, child, &child_state), SUCCESS);
    assert_true(child_state.effective_visible);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, lamp, UINT32_MAX, &light), SUCCESS);
    assert_non_null(light);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);

    const char invalid[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"nodes\":[{\"extensions\":{\"KHR_node_visibility\":{\"visible\":1}}}],\"scenes\":[{\"nodes\":[0]}]}";
    assert_int_equal(load(invalid, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_string_equal(diagnostic.property, "KHR_node_visibility");
    assert_null(scene);
    sulfur_gltf_document_destroy(document);
}

static void test_specular_glossiness(void **state)
{
    (void)state;
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_pbrSpecularGlossiness\"],"
        "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorFactor\":[0,0,0,1]},"
        "\"extensions\":{\"KHR_materials_pbrSpecularGlossiness\":{"
        "\"diffuseFactor\":[0.2,0.4,0.6,0.8],\"specularFactor\":[0.1,0.3,0.5],\"glossinessFactor\":0.25}}}],"
        "\"nodes\":[{}],\"scenes\":[{\"nodes\":[0]}]}";
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_document *document = NULL;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
    assert_int_equal(diagnostic.kind, SULFUR_GLTF_DIAGNOSTIC_NONE);
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
    sulfur_gltf_document_destroy(document);
    const sulfur_mesh_material *material = &sulfur_scene_get_asset(scene)->materials[0];
    assert_int_equal(material->shading, SULFUR_SHADING_TRADITIONAL);
    assert_float_equal(material->diffuse.x, 0.2f, 0.f);
    assert_float_equal(material->diffuse.y, 0.4f, 0.f);
    assert_float_equal(material->diffuse.z, 0.6f, 0.f);
    assert_float_equal(material->opacity, 0.8f, 0.f);
    assert_float_equal(material->specular.x, 0.1f, 0.f);
    assert_float_equal(material->specular.y, 0.3f, 0.f);
    assert_float_equal(material->specular.z, 0.5f, 0.f);
    assert_true(material->normalized_shininess_explicit);
    assert_float_equal(material->normalized_shininess, 0.25f, 0.f);
    sulfur_scene_destroy(scene);

    const char unlit[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_unlit\",\"KHR_materials_pbrSpecularGlossiness\"],"
        "\"materials\":[{\"extensions\":{\"KHR_materials_unlit\":{},\"KHR_materials_pbrSpecularGlossiness\":{}}}]}";
    assert_int_equal(load(unlit, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(document);
    assert_string_equal(diagnostic.property, "KHR_materials_pbrSpecularGlossiness");
    const char range[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"materials\":[{\"extensions\":{\"KHR_materials_pbrSpecularGlossiness\":{\"glossinessFactor\":1.5}}}]}";
    assert_int_equal(load(range, NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(document);
}

static void test_visibility_integer_output(void **state)
{
    (void)state;
    const char json[] =
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_node_visibility\",\"KHR_animation_pointer\"],"
        "\"extensionsRequired\":[\"KHR_node_visibility\"],"
        "\"buffers\":[{\"uri\":\"data:application/octet-stream;base64,AAAAAAAAgD8BAA==\",\"byteLength\":10}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":10}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
        "{\"bufferView\":0,\"byteOffset\":8,\"componentType\":5121,\"count\":2,\"type\":\"SCALAR\"}],"
        "\"nodes\":[{\"extensions\":{\"KHR_node_visibility\":{\"visible\":true}}}],"
        "\"scenes\":[{\"nodes\":[0]}],"
        "\"animations\":[{\"samplers\":[{\"input\":0,\"output\":1,\"interpolation\":\"STEP\"}],"
        "\"channels\":[{\"sampler\":0,\"target\":{\"path\":\"pointer\",\"extensions\":{"
        "\"KHR_animation_pointer\":{\"pointer\":\"/nodes/0/extensions/KHR_node_visibility/visible\"}}}}]}]}";
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_document *document = NULL;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
    sulfur_gltf_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->clip_count, 1U);
    assert_int_equal(asset->clips[0].track_count, 1U);
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SUCCESS);
    const sulfur_animation_sample shown = {.clip = &asset->clips[0], .time = 0.0};
    const sulfur_animation_sample hidden = {.clip = &asset->clips[0], .time = 1.0};
    sulfur_scene_definition_state definition;
    const uint32_t definition_index = asset->clips[0].tracks[0].index;
    assert_int_equal(sulfur_animation_apply(instance, &shown, NULL, 0.f), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance, definition_index, &definition), SUCCESS);
    assert_true(definition.visible);
    assert_int_equal(sulfur_animation_apply(instance, &hidden, NULL, 0.f), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance, definition_index, &definition), SUCCESS);
    assert_false(definition.visible);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_diffuse_scatter_and_xmp(void **state)
{
    (void)state;
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_diffuse_transmission\",\"KHR_materials_scatter\","
        "\"KHR_materials_transmission\",\"KHR_xmp_json_ld\"],"
        "\"extensions\":{\"KHR_xmp_json_ld\":{\"packets\":[{\"dc:title\":\"Round\"}]}},"
        "\"images\":[{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNocPjvAAAFAwIA7risDgAAAABJRU5ErkJggg==\"}],"
        "\"textures\":[{\"source\":0}],"
        "\"materials\":[{\"extensions\":{"
        "\"KHR_xmp_json_ld\":{\"packet\":0},"
        "\"KHR_materials_transmission\":{\"transmissionFactor\":1},"
        "\"KHR_materials_diffuse_transmission\":{\"diffuseTransmissionFactor\":0.25,"
        "\"diffuseTransmissionColorFactor\":[1,0.5,0.25],"
        "\"diffuseTransmissionTexture\":{\"index\":0},"
        "\"diffuseTransmissionColorTexture\":{\"index\":0}},"
        "\"KHR_materials_scatter\":{\"scatterStrengthFactor\":0.5,"
        "\"multiscatterColorFactor\":[0.2,0.4,0.6],\"scatterAnisotropy\":-0.25}}}],"
        "\"nodes\":[{}],\"scenes\":[{\"nodes\":[0]}]}";
    sulfur_gltf_diagnostic diagnostic;
    sulfur_gltf_document *document = NULL;
    assert_int_equal(load(json, NULL, &diagnostic, &document), SUCCESS);
    assert_int_equal(sulfur_gltf_document_validate(document, &diagnostic), SUCCESS);
    assert_int_equal(diagnostic.kind, SULFUR_GLTF_DIAGNOSTIC_NONE);
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_gltf_build_scene(document, 0, &diagnostic, &scene), SUCCESS);
    sulfur_gltf_document_destroy(document);
    const sulfur_pbr_optics *optics = &sulfur_scene_get_asset(scene)->materials[0].pbr.layers.optics;
    const sulfur_mesh_map *maps = sulfur_scene_get_asset(scene)->materials[0].pbr.layer_maps;
    assert_float_equal(optics->diffuse_transmission, 0.25f, 0.f);
    assert_float_equal(optics->diffuse_transmission_color.y, 0.5f, 0.f);
    assert_float_equal(optics->scatter_strength, 0.5f, 0.f);
    assert_float_equal(optics->scatter_color.z, 0.6f, 0.f);
    assert_float_equal(optics->scatter_anisotropy, -0.25f, 0.f);
    assert_true(maps[SULFUR_PBR_DIFFUSE_TRANSMISSION].enabled);
    assert_int_equal(maps[SULFUR_PBR_DIFFUSE_TRANSMISSION].channel, SULFUR_TEXTURE_ALPHA);
    assert_true(maps[SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR].enabled);
    assert_true(sulfur_pbr_layer_map_uses_data(SULFUR_PBR_DIFFUSE_TRANSMISSION));
    assert_false(sulfur_pbr_layer_map_uses_data(SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR));
    sulfur_scene_destroy(scene);

    const char *invalid[] = {
        "{\"asset\":{\"version\":\"2.0\"},\"materials\":[{\"extensions\":{"
        "\"KHR_materials_diffuse_transmission\":{\"diffuseTransmissionFactor\":1.5}}}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"materials\":[{\"extensions\":{"
        "\"KHR_materials_scatter\":{\"scatterAnisotropy\":2}}}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"KHR_xmp_json_ld\"],"
        "\"extensions\":{\"KHR_xmp_json_ld\":{\"packets\":[{}]}},"
        "\"materials\":[{\"extensions\":{\"KHR_xmp_json_ld\":{\"packet\":1}}}]}",
        "{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"KHR_materials_unlit\","
        "\"KHR_materials_diffuse_transmission\"],\"materials\":[{\"extensions\":{"
        "\"KHR_materials_unlit\":{},\"KHR_materials_diffuse_transmission\":{}}}]}",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        assert_int_equal(load(invalid[i], NULL, &diagnostic, &document), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(document);
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_asset), cmocka_unit_test(test_asset_transfer_budget), cmocka_unit_test(test_asset_url_alternatives), cmocka_unit_test(test_resolver),
        cmocka_unit_test(test_filesystem), cmocka_unit_test(test_json), cmocka_unit_test(test_accessors),
        cmocka_unit_test(test_tight_sparse_matrix), cmocka_unit_test(test_glb), cmocka_unit_test(test_mesh_conversion),
        cmocka_unit_test(test_scene_selection_and_transforms), cmocka_unit_test(test_hierarchy_errors),
        cmocka_unit_test(test_image_resources), cmocka_unit_test(test_scene_cameras_and_lights),
        cmocka_unit_test(test_material_variants), cmocka_unit_test(test_emissive_strength),
        cmocka_unit_test(test_index_of_refraction), cmocka_unit_test(test_pbr_layers),
        cmocka_unit_test(test_optical_materials),
        cmocka_unit_test(test_webp_texture_sources),
        cmocka_unit_test(test_basis_texture_sources),
        cmocka_unit_test(test_khr_meshopt_buffer),
        cmocka_unit_test(test_draco_geometry),
        cmocka_unit_test(test_animation_pointers),
        cmocka_unit_test(test_animation_pointer_validation),
        cmocka_unit_test(test_node_visibility),
        cmocka_unit_test(test_visibility_integer_output),
        cmocka_unit_test(test_diffuse_scatter_and_xmp),
        cmocka_unit_test(test_specular_glossiness)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
