#define _GNU_SOURCE

#define _POSIX_C_SOURCE 200809L
#include <sulfur/animation.h>
#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "tests/support/posix.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
#include <time.h>

#define OPEN_X3D "<X3D profile='Immersive' version='4.0'>"
#define START OPEN_X3D "<Scene>"
#define END "</Scene></X3D>"

static sulfur_status load(const char *xml, const sulfur_x3d_configuration *config,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_document **document)
{
    return sulfur_x3d_document_load_memory(xml, strlen(xml), "https://example.test/models/original.x3d",
        config, diagnostic, document);
}

static void test_document(void **state)
{
    (void)state;
    const char xml[] = "<?xml version='1.0' encoding='UTF-8'?>\n"
        "<!DOCTYPE X3D SYSTEM 'https://127.0.0.1:1/unavailable.dtd'>"
        OPEN_X3D "<head id='header'><component name='Lighting' level='3'/><unit name='feet' category='length' "
        "conversionFactor='0.3048'/><meta name='title' content='Title &amp; more'/></head>"
        "<Scene id='body'><Group DEF='Reusable'><Transform translation='1.25 -2 3' extra='retained'>"
        "<Shape><Box size='1 1 2'/><Appearance><ImageTexture url='&quot;a.png&quot; &quot;b.png&quot;'/></Appearance></Shape>"
        "</Transform><Unknown DEF='Foreign' arg='raw' containerField='children'><![CDATA[Sample <text>]]></Unknown>"
        "</Group><Group USE='Reusable'/><Unknown USE='Foreign'/></Scene></X3D>";
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml, NULL, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_NONE);
    const sulfur_x3d_information *info = sulfur_x3d_get_information(document);
    assert_string_equal(info->xml_version, "1.0");
    assert_string_equal(info->xml_encoding, "UTF-8");
    assert_string_equal(info->profile, "Immersive");
    assert_string_equal(info->version, "4.0");
    assert_string_equal(info->title, "Title & more");
    assert_string_equal(info->source, "https://example.test/models/original.x3d");
    assert_int_equal(info->metadata_count, 3);
    assert_int_equal(info->root_field_count, 2);
    assert_int_equal(info->head_field_count, 1);
    assert_int_equal(info->scene_field_count, 1);
    assert_string_equal(sulfur_x3d_get_field(document, info->head_first_field)->raw, "header");
    assert_string_equal(sulfur_x3d_get_field(document, info->scene_first_field)->raw, "body");
    assert_int_equal(info->node_count, 9);
    assert_int_equal(info->unsupported_nodes, 2);
    assert_int_equal(info->unsupported_fields, 2);
    assert_int_equal(info->resource_count, 2);
    assert_int_equal(info->first_node, 0);
    assert_int_equal(sulfur_x3d_get_metadata(document, 0)->level, 3);
    assert_float_equal(sulfur_x3d_get_metadata(document, 1)->conversion_factor, 0.3048, .000001);
    assert_string_equal(sulfur_x3d_get_metadata(document, 1)->category, "length");
    assert_string_equal(sulfur_x3d_get_metadata(document, 2)->content, "Title & more");
    assert_string_equal(sulfur_x3d_get_field(document, 0)->raw, "Immersive");
    const sulfur_x3d_node *root = sulfur_x3d_find_def(document, "Reusable");
    assert_int_equal(root->parent, SULFUR_X3D_NO_NODE);
    assert_int_equal(root->first_child, 1);
    assert_int_equal(root->next_sibling, 7);
    const sulfur_x3d_node *transform = sulfur_x3d_get_node(document, 1);
    assert_int_equal(transform->parent, root->id);
    assert_int_equal(transform->first_child, 2);
    assert_int_equal(transform->next_sibling, 6);
    assert_int_equal(transform->line, 2);
    assert_true(transform->column > 0);
    const sulfur_x3d_node *unknown = sulfur_x3d_get_node(document, 6);
    assert_false(unknown->recognized);
    assert_string_equal(unknown->container_field, "children");
    assert_string_equal(unknown->text, "Sample <text>");
    assert_int_equal(sulfur_x3d_get_node(document, 7)->use_target, root->id);
    assert_int_equal(sulfur_x3d_get_node(document, 7)->first_child, SULFUR_X3D_NO_NODE);
    assert_int_equal(sulfur_x3d_get_node(document, 8)->use_target, unknown->id);
    const sulfur_x3d_field *field = sulfur_x3d_find_field(document, 1, "translation");
    assert_int_equal(field->type, SULFUR_X3D_SFVEC3F);
    assert_int_equal(field->count, 1);
    assert_int_equal(field->tuple_size, 3);
    assert_float_equal(field->value.numbers[0], 1.25, .000001);
    assert_string_equal(sulfur_x3d_find_field(document, 1, "extra")->raw, "retained");
    field = sulfur_x3d_find_field(document, 5, "url");
    assert_int_equal(field->count, 2);
    assert_string_equal(field->value.strings[0], "a.png");
    assert_string_equal(field->value.strings[1], "b.png");
    assert_null(sulfur_x3d_get_node(document, 9));
    assert_null(sulfur_x3d_find_def(document, "Absent"));
    sulfur_x3d_document_destroy(document);
    sulfur_x3d_document_destroy(NULL);
}

static void test_field_types(void **state)
{
    (void)state;
    static const struct {
        sulfur_x3d_field_type type;
        const char *value;
        unsigned count, tuple;
    } values[] = {
        {SULFUR_X3D_SFBOOL, "true", 1, 1},
        {SULFUR_X3D_SFINT32, "0xFFFFFFFF", 1, 1},
        {SULFUR_X3D_SFFLOAT, "-1.25e-1", 1, 1},
        {SULFUR_X3D_SFDOUBLE, "1.234567890123456", 1, 1},
        {SULFUR_X3D_SFSTRING, "A \\\"quoted\\\" word", 1, 1},
        {SULFUR_X3D_SFVEC2F, "1 -.2", 1, 2},
        {SULFUR_X3D_SFVEC3F, ".2 1 3", 1, 3},
        {SULFUR_X3D_SFVEC3D, "1e250 2 3", 1, 3},
        {SULFUR_X3D_SFVEC4F, "0 1 2 3", 1, 4},
        {SULFUR_X3D_SFROTATION, "0 0 1 1.57", 1, 4},
        {SULFUR_X3D_SFCOLOR, "0 .5 1", 1, 3},
        {SULFUR_X3D_SFCOLORRGBA, "1 .5 0 1", 1, 4},
        {SULFUR_X3D_SFIMAGE, "2 1 4 0xff00ff80 4294967295", 2, 1},
        {SULFUR_X3D_MFINT32, "-2147483648 0 2147483647", 3, 1},
        {SULFUR_X3D_MFFLOAT, "0 -1 +1.", 3, 1},
        {SULFUR_X3D_MFDOUBLE, "1e100,-1.5e-200", 2, 1},
        {SULFUR_X3D_MFSTRING, "\"a\\\\b\" \"\\\"q\\\"\" \"\"", 3, 1},
        {SULFUR_X3D_MFSTRING, "A single unquoted value", 1, 1},
        {SULFUR_X3D_MFSTRING, "", 0, 1},
        {SULFUR_X3D_MFVEC2F, "0 1, 2 3", 2, 2},
        {SULFUR_X3D_MFVEC3F, "0 1 2", 1, 3},
        {SULFUR_X3D_MFVEC3D, "0 1 1e53, 4 5 6", 2, 3},
        {SULFUR_X3D_MFCOLOR, "0 0 0 1 1 1", 2, 3},
        {SULFUR_X3D_MFCOLORRGBA, "0 0 0 0, 1 1 1 1", 2, 4},
        {SULFUR_X3D_MFIMAGE, "1 1 4 -1, 1 1 2 0xff80, 0 0 0", 3, 1},
        {SULFUR_X3D_SFMATRIX4D, "1 0 0 1.0000000000000002 0 1 0 0 0 0 1 0 0 0 0 1", 1, 16},
        {SULFUR_X3D_MFVEC4D, "1e100 2 3 4", 1, 4},
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        sulfur_x3d_field *field;
        assert_int_equal(sulfur_x3d_field_parse(values[i].type, values[i].value, 16, &field), SULFUR_STATUS_SUCCESS);
        assert_int_equal(field->count, values[i].count);
        assert_int_equal(field->tuple_size, values[i].tuple);
        assert_string_equal(field->raw, values[i].value);
        if (field->type == SULFUR_X3D_SFBOOL) {
            assert_true(field->value.boolean);
        }
        if (field->type == SULFUR_X3D_SFINT32) {
            assert_int_equal(field->value.integers[0], -1);
        }
        if (field->type == SULFUR_X3D_SFIMAGE) {
            assert_int_equal(field->value.image.width, 2);
            assert_int_equal(field->value.image.height, 1);
            assert_int_equal(field->value.image.components, 4);
            assert_int_equal(field->value.image.pixels[0], 0xff00ff80U);
            assert_int_equal(field->value.image.pixels[1], UINT32_MAX);
        }
        if (field->type == SULFUR_X3D_MFIMAGE) {
            assert_int_equal(field->value.images[0].pixels[0],UINT32_MAX);
            assert_int_equal(field->value.images[1].pixels[0],0xff80);
            assert_null(field->value.images[2].pixels);
        }
        if (field->type == SULFUR_X3D_MFSTRING && field->count == 3) {
            assert_string_equal(field->value.strings[0], "a\\b");
            assert_string_equal(field->value.strings[1], "\"q\"");
            assert_string_equal(field->value.strings[2], "");
        }
        sulfur_x3d_field_destroy(field);
    }
    const struct {
        sulfur_x3d_field_type type;
        const char *value;
    } invalid[] = {
        {SULFUR_X3D_SFBOOL, "TRUE"}, {SULFUR_X3D_SFINT32, "2147483648"},
        {SULFUR_X3D_SFINT32, "0x100000000"}, {SULFUR_X3D_SFFLOAT, "1e100"},
        {SULFUR_X3D_SFDOUBLE, "1e400"}, {SULFUR_X3D_SFDOUBLE, "NaN"},
        {SULFUR_X3D_SFVEC2F, "0,1"}, {SULFUR_X3D_SFVEC3F, "0 1 2 3"},
        {SULFUR_X3D_MFVEC3F, "0 1, 2 3 4 5"}, {SULFUR_X3D_MFFLOAT, "1,"},
        {SULFUR_X3D_MFSTRING, "\"unclosed"}, {SULFUR_X3D_MFSTRING, "\"closed\"invalid"},
        {SULFUR_X3D_SFCOLOR, "0 0 1.1"}, {SULFUR_X3D_SFIMAGE, "1 1 1 256"},
        {SULFUR_X3D_SFIMAGE, "2 1 4 0xffffffff"}, {SULFUR_X3D_SFIMAGE, "0,0,0"},
        {SULFUR_X3D_MFIMAGE, "1 1 4 -1,"}, {SULFUR_X3D_MFIMAGE, "1 1 1 -1"},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        sulfur_x3d_field *field;
        assert_int_equal(sulfur_x3d_field_parse(invalid[i].type, invalid[i].value, 16, &field), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(field);
    }
}

static void test_invalid_documents(void **state)
{
    (void)state;
    const struct {
        const char *xml;
        sulfur_x3d_diagnostic_kind diagnostic;
    } invalid[] = {
        {START "<Shape></Scene></X3D>", SULFUR_X3D_DIAGNOSTIC_XML},
        {"<html/>", SULFUR_X3D_DIAGNOSTIC_STRUCTURE},
        {OPEN_X3D "</X3D>", SULFUR_X3D_DIAGNOSTIC_STRUCTURE},
        {OPEN_X3D "<Scene/><Scene/></X3D>", SULFUR_X3D_DIAGNOSTIC_STRUCTURE},
        {OPEN_X3D "<head><component name='Time'/></head><Scene/></X3D>", SULFUR_X3D_DIAGNOSTIC_FIELD},
        {START "<Box size='2 3'/>" END, SULFUR_X3D_DIAGNOSTIC_FIELD},
        {START "<Group USE='Missing'/>" END, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Group DEF='Named'/><Transform USE='Named'/>" END, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Group DEF='Named'/><Group DEF='Named'/>" END, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Transform DEF='Named'/><Transform USE='Named' translation='1 0 0'/>" END, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Group DEF='Named'/><Group USE='Named'><Shape/></Group>" END, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Group DEF='Named'><Group USE='Named'/></Group>" END, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Group DEF='Named'><Group DEF='Nested'><Group USE='Named'/></Group></Group>" END,
            SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Group DEF='1Invalid'/>" END, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Shape><Box DEF='Geometry'/></Shape><Shape><Cone USE='Geometry'/></Shape>" END,
            SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {"<!DOCTYPE X3D [<!ENTITY e 'unsafe'>]>" START "&e;" END, SULFUR_X3D_DIAGNOSTIC_XML},
        {"<!DOCTYPE X3D [<!ENTITY e SYSTEM 'file:///etc/hostname'>]>" START "&e;" END, SULFUR_X3D_DIAGNOSTIC_XML},
        {"<!DOCTYPE X3D SYSTEM 'http://127.0.0.1:1/no.dtd'>" START "&external;" END, SULFUR_X3D_DIAGNOSTIC_XML},
        {"<X3D profile='Full' version='5.0'><Scene/></X3D>", SULFUR_X3D_DIAGNOSTIC_VERSION},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        sulfur_x3d_document *document;
        sulfur_x3d_document_diagnostic diagnostic;
        assert_int_not_equal(load(invalid[i].xml, NULL, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
        assert_null(document);
        assert_int_equal(diagnostic.kind, invalid[i].diagnostic);
        assert_true(diagnostic.line > 0);
        assert_true(diagnostic.column > 0);
        assert_true(diagnostic.reason[0] != '\0');
    }
}

static void test_limits(void **state)
{
    (void)state;
    static const sulfur_x3d_document_limits limits[] = {
        {.max_bytes = 24}, {.max_depth = 3}, {.max_nodes = 1},
        {.max_attributes = 1}, {.max_attribute_bytes = 2}, {.max_field_values = 2},
        {.max_parser_bytes = 100}, {.max_parser_allocations = 2}, {.max_retained_bytes = 1024},
    };
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); ++i) {
        sulfur_x3d_document_diagnostic diagnostic;
        sulfur_x3d_document *document;
        sulfur_x3d_configuration config = {.limits = limits[i]};
        assert_int_equal(load(START "<Group><Transform translation='0 0 0'/></Group>" END,
            &config, &diagnostic, &document), SULFUR_STATUS_INVALID_RANGE);
        assert_null(document);
        assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_LIMIT);
    }
}

static void release_resource(const void *data, void *user)
{
    assert_string_equal(data, "image");
    ++*(unsigned *)user;
}

static sulfur_status resolve(const char *path, size_t max_bytes, void *user, sulfur_asset_resource *resource)
{
    assert_string_equal(path, "b.png");
    assert_true(max_bytes > 0);
    *resource = (sulfur_asset_resource){"image", 5, release_resource, user};
    return SULFUR_STATUS_SUCCESS;
}

static void test_resource_resolution(void **state)
{
    (void)state;
    unsigned releases = 0;
    sulfur_x3d_configuration config = {.resolve = resolve, .resolve_user = &releases};
    sulfur_x3d_document *document;
    assert_int_equal(load(START "<ImageTexture DEF='Image' url='\"a.png\" \"b.png\"'/>"
        "<ImageTexture USE='Image'/>" END, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    sulfur_asset_resource resource;
    assert_int_equal(releases, 0);
    assert_int_equal(sulfur_x3d_resolve_resource(document, 1, 1, 2, &resource), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(releases, 1);
    assert_null(resource.data);
    assert_int_equal(sulfur_x3d_resolve_resource(document, 1, 1, 20, &resource), SULFUR_STATUS_SUCCESS);
    assert_int_equal(resource.size, 5);
    sulfur_x3d_document_destroy(document);
    resource.release(resource.data, resource.user);
    assert_int_equal(releases, 2);
}

#define INLINE_TEST_ROOT "https://example.test/models/original.x3d"
#define INLINE_TEST_CHILD "https://example.test/redirected/house.x3d"
#define INLINE_TEST_NESTED "https://example.test/redirected/room/part.x3d"
#define INLINE_TEST_PNG "https://example.test/redirected/textures/atlas.png"

struct inline_resolver {
    unsigned calls, releases, cancel_at;
    unsigned requested[9];
};

static void release_inline_resource(const void *data, void *user)
{
    assert_non_null(data);
    ++((struct inline_resolver *)user)->releases;
}

static bool cancel_inline_resource(void *user)
{
    const struct inline_resolver *resolver = user;
    return resolver->cancel_at != 0 && resolver->calls >= resolver->cancel_at;
}

static sulfur_status resolve_inline(const char *source, const char *reference, size_t max_bytes, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    struct inline_resolver *resolver = user;
    ++resolver->calls;
    assert_non_null(source);
    static const char child[] =
        OPEN_X3D "<head><unit category='length' name='halfMeter' conversionFactor='.5'/></head><Scene>"
        "<Background skyColor='1 0 0'/><NavigationInfo headlight='false'/>"
        "<Viewpoint description='Child camera' position='2 0 8'/>"
        "<Shape DEF='ChildShape'><Appearance><Material DEF='Color' diffuseColor='0 1 0'/>"
        "<ImageTexture url='&quot;textures/atlas.png&quot;'/></Appearance><Sphere/></Shape>"
        "<Transform translation='2 0 0'><Inline global='true' url='&quot;room/part.x3d&quot;'/></Transform>"
        END;
    static const char nested[] = START "<DirectionalLight global='true'/>"
        "<Shape DEF='NestedShape'><Appearance><UnlitMaterial DEF='Color' emissiveColor='0 0 1'/>"
        "<ImageTexture url='&quot;../textures/atlas.png&quot;'/></Appearance><Box size='1 1 1'/></Shape>" END;
    static const char recursive[] = START "<Inline url='&quot;alias-root.x3d&quot;'/>" END;
    static const char semantic_error[] = START "<Shape><Sphere radius='-1'/></Shape>" END;
    static const char extrusion[] = START "<Shape><Extrusion DEF='Sweep'/></Shape><EXPORT localDEF='Sweep'/>" END;
    static const unsigned char png[] = {
        0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0,0,0,0x0d,0x49,0x48,0x44,0x52,
        0,0,0,4,0,0,0,4,8,2,0,0,0,0x26,0x93,0x09,0x29,0,0,0,0x18,0x49,0x44,0x41,0x54,
        0x78,0x9c,0x63,0x98,0xea,0x6d,0xf8,0xe9,0x78,0x23,0x84,0x64,0x80,0xb3,0x80,0x24,0x03,0x4e,0x19,0,
        0xb3,0xea,0x1a,0x59,0x9f,0xba,0x7f,0xdf,0,0,0,0,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82,
    };
    const void *bytes = NULL;
    size_t size = 0;
    if (strcmp(reference, "missing.x3d") == 0) {
        ++resolver->requested[0];
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (strcmp(reference, "blocked.x3d") == 0) {
        ++resolver->requested[1];
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strcmp(reference, "damaged.dat") == 0) {
        resource->data = "Unrecognized content";
        resource->size = strlen(resource->data);
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(reference, "classic.x3dv") == 0) {
        ++resolver->requested[2];
        bytes = "#X3D V4.0 utf8";
        size = strlen(bytes);
    } else if (strcmp(reference, "bad.x3d") == 0) {
        ++resolver->requested[3];
        bytes = "<X3D";
        size = strlen(bytes);
    } else if (strcmp(reference, "invalid.x3d") == 0) {
        ++resolver->requested[4];
        bytes = semantic_error;
        size = sizeof(semantic_error) - 1;
    } else if (strcmp(reference, "house.x3d") == 0) {
        assert_string_equal(source, INLINE_TEST_ROOT);
        ++resolver->requested[5];
        *location = (sulfur_asset_location){.resolved = "https://example.test/models/house.x3d",.effective = INLINE_TEST_CHILD};
        bytes = child;
        size = sizeof(child) - 1;
    } else if (strcmp(reference, "room/part.x3d") == 0) {
        assert_string_equal(source, INLINE_TEST_CHILD);
        ++resolver->requested[6];
        *location = (sulfur_asset_location){.resolved = INLINE_TEST_NESTED,.effective = INLINE_TEST_NESTED};
        bytes = nested;
        size = sizeof(nested) - 1;
    } else if (strcmp(reference, "textures/atlas.png") == 0 || strcmp(reference, "../textures/atlas.png") == 0) {
        assert_string_equal(source, reference[0] == '.' ? INLINE_TEST_NESTED : INLINE_TEST_CHILD);
        ++resolver->requested[7];
        *location = (sulfur_asset_location){.resolved = INLINE_TEST_PNG,.effective = INLINE_TEST_PNG};
        bytes = png;
        size = sizeof(png);
    } else if (strcmp(reference, "extrusion.x3d") == 0) {
        *location = (sulfur_asset_location){.resolved = "https://example.test/models/extrusion.x3d"};
        bytes = extrusion;
        size = sizeof(extrusion) - 1;
    } else if (strcmp(reference, "loop.x3d") == 0) {
        *location = (sulfur_asset_location){.resolved = "https://example.test/models/loop.x3d",.effective = NULL};
        bytes = recursive;
        size = sizeof(recursive) - 1;
    } else if (strcmp(reference, "alias-root.x3d") == 0) {
        ++resolver->requested[8];
        *location = (sulfur_asset_location){.resolved = "https://example.test/models/alias-root.x3d",.effective = INLINE_TEST_ROOT};
        bytes = recursive;
        size = sizeof(recursive) - 1;
    } else {
        print_error("Unexpected resource %s from %s\n", reference, source);
        assert_non_null(bytes);
    }
    if (size > max_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *resource = (sulfur_asset_resource){bytes, size, release_inline_resource, user};
    return SULFUR_STATUS_SUCCESS;
}

static void test_inline_composition(void **state)
{
    (void)state;
    struct inline_resolver resolver = {0};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_inline, .resolve_user = &resolver};
    const char xml[] = START "<Background skyColor='.1 .2 .3'/>"
        "<Shape DEF='RootShape'><Appearance><Material DEF='Color' diffuseColor='1 0 0'/></Appearance><Cone/></Shape>"
        "<Transform translation='-3 0 0'><Inline DEF='Shared' bboxCenter='1 0 0' bboxSize='2 2 2'"
        " url='&quot;missing.x3d&quot; &quot;blocked.x3d&quot; &quot;classic.x3dv&quot; &quot;bad.x3d&quot;"
        " &quot;invalid.x3d&quot; &quot;house.x3d&quot;'/></Transform>"
        "<Transform translation='3 0 0'><Inline USE='Shared'/></Transform>"
        "<Transform translation='6 0 0' scale='2 2 2'><Inline visible='false' url='&quot;house.x3d&quot;'/></Transform>"
        "<Inline load='false' url='&quot;never.x3d&quot;'/><Inline/>"
        "<Viewpoint description='Main camera'/>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    const uint32_t shared = sulfur_x3d_find_def(document, "Shared")->id;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(info->document_count, 3);
    assert_string_equal(sulfur_x3d_get_document_source(model, 0), INLINE_TEST_ROOT);
    assert_string_equal(sulfur_x3d_get_document_source(model, 1), INLINE_TEST_CHILD);
    assert_string_equal(sulfur_x3d_get_document_source(model, 2), INLINE_TEST_NESTED);
    assert_null(sulfur_x3d_get_document_source(model, 3));
    assert_int_equal(info->unsupported_count, 0);
    assert_float_equal(info->background.x, .1, 1e-6);
    assert_int_equal(info->authored_viewpoint_count, 2);
    assert_int_equal(info->initial_viewpoint, 1);
    assert_int_equal(asset->mesh_count, 3);
    assert_int_equal(asset->material_image_count, 1);
    assert_string_equal(asset->material_images[0].path, INLINE_TEST_PNG);
    assert_int_equal(asset->light_count, 2);
    assert_int_equal(resolver.calls, 11);
    assert_int_equal(resolver.releases, 9);
    for (unsigned i = 0; i < 5; ++i) {
        assert_int_equal(resolver.requested[i], 1);
    }
    assert_int_equal(resolver.requested[5], 2);
    assert_int_equal(resolver.requested[6], 2);
    assert_int_equal(resolver.requested[7], 2);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(model, shared, &binding), SULFUR_STATUS_SUCCESS);
    assert_true(binding.has_bounds);
    assert_float_equal(binding.bounds_center.x, 1, 1e-6);
    assert_float_equal(binding.bounds_size.y, 2, 1e-6);
    uint32_t shared_occurrence = sulfur_scene_next_occurrence(asset, binding.definition, UINT32_MAX);
    assert_int_not_equal(shared_occurrence, UINT32_MAX);
    assert_int_not_equal(sulfur_scene_next_occurrence(asset, binding.definition, shared_occurrence), UINT32_MAX);

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    unsigned house_count = 0, nested_count = 0, lights = 0;
    uint32_t houses[3], imported_lights[3], definitions[3], root_shape = UINT32_MAX;
    const double expected_x[] = {-2, 4, 8};
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        const sulfur_scene_node *node = &asset->nodes[i];
        if (strcmp(node->name, "ChildShape") == 0) {
            assert_true(house_count < 3);
            houses[house_count] = i;
            assert_int_equal(sulfur_scene_get_occurrence_definition(asset, i, &definitions[house_count]), SULFUR_STATUS_SUCCESS);
            ++house_count;
        } else if (strcmp(node->name, "NestedShape") == 0) {
            assert_true(nested_count < 3);
            sulfur_mat4d world;
            assert_int_equal(sulfur_scene_instance_get_world_f64(instance, i, &world, NULL), SULFUR_STATUS_SUCCESS);
            assert_float_equal(world.m[3], expected_x[nested_count], 1e-6);
            sulfur_aabbd bounds;
            assert_int_equal(sulfur_scene_instance_get_bounds(instance, i, &bounds), SULFUR_STATUS_SUCCESS);
            assert_float_equal(bounds.max.x - bounds.min.x, nested_count == 2 ? 2 : 1, 1e-6);
            bool visible;
            assert_int_equal(sulfur_scene_instance_get_visible(instance, i, &visible), SULFUR_STATUS_SUCCESS);
            assert_int_equal(visible, nested_count != 2);
            ++nested_count;
        } else if (strcmp(node->name, "RootShape") == 0) {
            root_shape = i;
        } else if (strcmp(node->name, "DirectionalLight") == 0) {
            assert_true(lights < 3);
            imported_lights[lights++] = i;
        }
    }
    assert_int_equal(house_count, 3);
    assert_int_equal(nested_count, 3);
    assert_int_equal(lights, 3);
    assert_int_not_equal(root_shape, UINT32_MAX);
    const uint64_t child_source = asset->nodes[houses[0]].id;
    assert_int_equal(child_source >> 32, 1);
    assert_int_equal(sulfur_x3d_get_document_binding(model, 1, (uint32_t)child_source, &binding), SULFUR_STATUS_SUCCESS);
    assert_int_equal(binding.definition, definitions[0]);
    assert_int_equal(binding.mesh, asset->nodes[houses[0]].mesh);
    assert_int_equal(definitions[0], definitions[1]);
    assert_int_not_equal(definitions[0], definitions[2]);
    assert_int_equal(asset->nodes[houses[0]].mesh, asset->nodes[houses[2]].mesh);
    const sulfur_mesh_material *material;
    assert_int_equal(sulfur_scene_instance_resolve_material(instance, root_shape, 0, NULL, &material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(material->diffuse.x, 1, 1e-6);
    assert_int_equal(sulfur_scene_instance_resolve_material(instance, houses[0], 0, NULL, &material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(material->diffuse.y, 1, 1e-6);
    const sulfur_scene_light *light;
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, imported_lights[0], houses[0], &light), SULFUR_STATUS_SUCCESS);
    assert_non_null(light);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, imported_lights[0], houses[1], &light), SULFUR_STATUS_SUCCESS);
    assert_null(light);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, imported_lights[0], root_shape, &light), SULFUR_STATUS_SUCCESS);
    assert_null(light);
    uint32_t camera;
    assert_int_equal(sulfur_x3d_get_viewpoint(model, 0, &camera), SULFUR_STATUS_SUCCESS);
    assert_string_equal(asset->cameras[asset->nodes[camera].camera].name, "Child camera");
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, camera, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3], -2, 1e-6);
    assert_float_equal(world.m[11], 4, 1e-6);
    assert_int_equal(sulfur_x3d_get_viewpoint(model, info->initial_viewpoint, &camera), SULFUR_STATUS_SUCCESS);
    assert_string_equal(asset->cameras[asset->nodes[camera].camera].name, "Main camera");
    const sulfur_mat4f changed = sulfur_transform_translation_f32((sulfur_vec3f){0, 2, 0});
    assert_int_equal(sulfur_scene_instance_set_definition_local(instance, definitions[2], changed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < house_count; ++i) {
        assert_int_equal(sulfur_scene_instance_get_world_f64(instance, houses[i], &world, NULL), SULFUR_STATUS_SUCCESS);
        assert_float_equal(world.m[7], i == 2 ? 2 : 0, 1e-6);
    }
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_inline_failures(void **state)
{
    (void)state;
    const struct {
        const char *xml, *reason, *source;
        sulfur_x3d_composition_limits limits;
        unsigned calls;
        sulfur_x3d_diagnostic_kind kind;
    } cases[] = {
        {START "<Shape><Box/></Shape><Inline url='&quot;alias-root.x3d&quot;'/>" END,
            "Recursive", INLINE_TEST_ROOT, {0}, 1, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Shape><Box/></Shape><Inline url='&quot;loop.x3d&quot;'/>" END,
            "Recursive", "https://example.test/models/loop.x3d", {0}, 2, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Shape><Box/></Shape><Inline url='&quot;classic.x3dv&quot;'/>" END,
            "encoding", INLINE_TEST_ROOT, {0}, 1, SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED},
        {START "<Shape><Box/></Shape><Inline url='&quot;damaged.dat&quot;'/>" END,
            "Unrecognized", INLINE_TEST_ROOT, {0}, 1, SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING},
        {START "<Shape><Box/></Shape><Inline url='&quot;bad.x3d&quot;'/>" END,
            "bad.x3d", INLINE_TEST_ROOT, {0}, 1, SULFUR_X3D_DIAGNOSTIC_XML},
        {START "<Shape><Box/></Shape><Inline url='&quot;blocked.x3d&quot;'/>" END,
            "blocked.x3d", INLINE_TEST_ROOT, {0}, 1, SULFUR_X3D_DIAGNOSTIC_REFERENCE},
        {START "<Shape><Box/></Shape><Inline url='&quot;house.x3d&quot;'/>" END,
            "limit", INLINE_TEST_ROOT, {.max_transfer_bytes = 16}, 1, SULFUR_X3D_DIAGNOSTIC_LIMIT},
        {START "<Shape><Box/></Shape><Inline url='&quot;house.x3d&quot;'/>" END,
            "limit", INLINE_TEST_ROOT, {.max_documents = 1}, 1, SULFUR_X3D_DIAGNOSTIC_LIMIT},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        struct inline_resolver resolver = {0};
        const sulfur_x3d_configuration config = {.resolve_relative = resolve_inline, .resolve_user = &resolver,
            .composition = cases[i].limits};
        sulfur_x3d_document *document;
        assert_int_equal(load(cases[i].xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
        sulfur_x3d *model;
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        sulfur_x3d_document_destroy(document);
        const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
        assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 1);
        const bool unsupported = cases[i].kind == SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED;
        assert_int_equal(info->unsupported_count, unsupported);
        assert_int_equal(info->first_unsupported.kind, unsupported ? cases[i].kind : SULFUR_X3D_DIAGNOSTIC_NONE);
        assert_int_equal(resolver.calls, cases[i].calls);
        sulfur_x3d_destroy(model);
    }
    struct inline_resolver resolver = {.cancel_at = 1};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_inline, .resolve_user = &resolver,
        .cancelled = cancel_inline_resource, .cancel_user = &resolver};
    sulfur_x3d_document *document;
    assert_int_equal(load(START "<Inline url='&quot;house.x3d&quot;'/>" END, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_RESOURCE_BUSY);
    assert_null(model);
    assert_int_equal(resolver.calls, 1);
    assert_int_equal(resolver.releases, 1);
    sulfur_x3d_document_destroy(document);
}

static sulfur_status resolve_missing_texture(const char *path, size_t max_bytes, void *user,
    sulfur_asset_resource *resource)
{
    (void)max_bytes;
    (void)user;
    (void)resource;
    assert_true(strcmp(path, "image.png") == 0 || strcmp(path, "missing.png") == 0);
    return SULFUR_STATUS_TRANSFER_FAILED;
}

static sulfur_x3d *convert_xml(const char *xml)
{
    const sulfur_x3d_configuration config = {.resolve = resolve_missing_texture};
    sulfur_x3d_document *document;
    assert_int_equal(load(xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    return model;
}

static void test_primitive_conversion(void **state)
{
    (void)state;
    sulfur_x3d *model = convert_xml(START "<WorldInfo title='Owned title'/>"
        "<Shape DEF='Original'><Box/><Appearance><Material/></Appearance></Shape>"
        "<Shape><Sphere/></Shape><Shape><Cone/></Shape><Shape><Cylinder/></Shape>"
        "<Shape><Box size='1 2 3' solid='false'/><Appearance><Material diffuseColor='0 .5 1' "
        "ambientIntensity='.4' specularColor='.1 .2 .3' emissiveColor='.1 0 0' shininess='.65' transparency='.25'/>"
        "</Appearance></Shape><Shape><Sphere radius='2'/></Shape>"
        "<Shape><Cone bottomRadius='3' height='1' side='false'/></Shape>"
        "<Shape><Cylinder radius='2' height='4' top='false'/></Shape>"
        "<Shape><Cone side='false' bottom='false'/></Shape>"
        "<Shape><Cylinder side='false' top='false' bottom='false'/></Shape>" END);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count, 8);
    assert_int_equal(asset->nodes[0].id, 1);
    assert_string_equal(asset->nodes[0].name, "Original");
    assert_string_equal(sulfur_x3d_get_scene_information(model)->title, "Owned title");
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    const sulfur_vec3d dimensions[] = {{2,2,2}, {2,2,2}, {2,2,2}, {2,2,2}, {1,2,3}, {4,4,4}, {6,0,6}, {4,4,4}};
    const uint32_t sections[] = {6,1,2,3,6,1,1,2};
    for (uint32_t i = 0; i < asset->mesh_count; ++i) {
        const sulfur_mesh_asset *mesh = &asset->meshes[i].geometry;
        assert_non_null(mesh->positions);
        assert_non_null(mesh->normals);
        assert_non_null(mesh->texcoords);
        assert_non_null(mesh->indices);
        assert_int_equal(mesh->section_count, sections[i]);
        assert_float_equal(mesh->bounds.dimensions.x, dimensions[i].x, 1e-5);
        assert_float_equal(mesh->bounds.dimensions.y, dimensions[i].y, 1e-5);
        assert_float_equal(mesh->bounds.dimensions.z, dimensions[i].z, 1e-5);
        assert_float_equal(mesh->bounds.center.x, 0, 1e-5);
        assert_float_equal(mesh->bounds.center.y, i == 6 ? -.5 : 0, 1e-5);
        assert_true(mesh->sections[0].double_sided == (i == 4));
    }
    const sulfur_mesh_asset *cone = &asset->meshes[6].geometry;
    for (uint32_t i = 0; i < cone->vertex_count; ++i) {
        assert_float_equal(cone->normals[i].y, -1, 1e-6f);
    }
    const sulfur_mesh_asset *cylinder = &asset->meshes[7].geometry;
    for (uint32_t i = 0; i < cylinder->vertex_count; ++i) {
        assert_true(cylinder->normals[i].y <= 0);
    }
    const sulfur_mesh_material *default_material = asset->meshes[0].geometry.materials;
    assert_int_equal(default_material->shading, SULFUR_SHADING_TRADITIONAL);
    assert_float_equal(default_material->diffuse.x, .8f, 1e-6f);
    assert_float_equal(default_material->ambient_intensity, .2f, 1e-6f);
    assert_float_equal(default_material->normalized_shininess, .2f, 1e-6f);
    assert_float_equal(default_material->specular.x, 0, 1e-6f);
    assert_float_equal(default_material->emissive.x, 0, 1e-6f);
    assert_float_equal(default_material->opacity, 1, 1e-6f);
    assert_true(default_material->ambient_uses_diffuse);
    assert_true(default_material->normalized_shininess_explicit);
    const sulfur_mesh_material *absent_material = asset->meshes[1].geometry.materials;
    assert_int_equal(absent_material->shading, SULFUR_SHADING_UNLIT);
    assert_float_equal(absent_material->diffuse.x, 1.f, 1e-6f);
    const sulfur_mesh_material *explicit_material = asset->meshes[4].geometry.materials;
    assert_int_equal(explicit_material->color_encoding, SULFUR_COLOR_LINEAR);
    assert_int_equal(explicit_material->coverage, SULFUR_COVERAGE_BLENDED);
    assert_float_equal(explicit_material->opacity, .75f, 1e-6f);
    assert_float_equal(explicit_material->diffuse.y, .5f, 1e-6f);
    assert_float_equal(explicit_material->diffuse.z, 1, 1e-6f);
    assert_float_equal(explicit_material->ambient_intensity, .4f, 1e-6f);
    assert_float_equal(explicit_material->specular.z, .3f, 1e-6f);
    assert_float_equal(explicit_material->emissive.x, .1f, 1e-6f);
    assert_float_equal(explicit_material->normalized_shininess, .65f, 1e-6f);
    sulfur_x3d_destroy(model);
}

static void test_viewpoint_conversion(void **state)
{
    (void)state;
    sulfur_x3d *model = convert_xml(START "<Viewpoint description='First'/>"
        "<Viewpoint description='Second' position='1 2 3' orientation='0 1 0 1.5707963268' fieldOfView='1'/>"
        "<Background skyColor='.1 .25 .5'/>" END);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(info->authored_viewpoint_count, 2);
    assert_float_equal(info->background.x, .1f, 1e-6f);
    assert_float_equal(info->background.y, .25f, 1e-6f);
    assert_float_equal(info->background.z, .5f, 1e-6f);
    assert_int_equal(asset->camera_count, 2);
    assert_string_equal(asset->cameras[0].name, "First");
    assert_string_equal(asset->cameras[1].name, "Second");
    assert_true(asset->cameras[0].minimum_fov);
    assert_float_equal(asset->cameras[0].vertical_fov, SULFUR_MATH_PI_F32 / 4, 1e-6f);
    assert_float_equal(asset->cameras[1].vertical_fov, 1, 1e-6f);
    assert_int_equal(asset->light_count, 1);
    const sulfur_scene_light *headlight = &asset->lights[0];
    assert_int_equal(headlight->type, SULFUR_LIGHT_DIRECTIONAL);
    assert_float_equal(headlight->intensity, 1, 1e-6f);
    assert_float_equal(headlight->color.x, 1, 1e-6f);
    assert_float_equal(headlight->profile.ambient, 0, 1e-6f);

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    const uint32_t light = asset->node_count - 1;
    for (uint32_t i = 0; i < info->viewpoint_count; ++i) {
        uint32_t camera;
        assert_int_equal(sulfur_x3d_get_viewpoint(model, i, &camera), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_select_viewpoint(model, instance, i), SULFUR_STATUS_SUCCESS);
        sulfur_mat4d world, light_world;
        assert_int_equal(sulfur_scene_instance_get_world_f64(instance, camera, &world, NULL), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_instance_get_world_f64(instance, light, &light_world, NULL), SULFUR_STATUS_SUCCESS);
        const sulfur_vec3d direction = sulfur_transform_direction_f64(light_world, (sulfur_vec3d){0, 0, -1});
        assert_float_equal(world.m[3], i == 0 ? 0 : 1, 1e-6);
        assert_float_equal(world.m[7], i == 0 ? 0 : 2, 1e-6);
        assert_float_equal(world.m[11], i == 0 ? 10 : 3, 1e-6);
        assert_float_equal(direction.x, i == 0 ? 0 : -1, 1e-6);
        assert_float_equal(direction.z, i == 0 ? -1 : 0, 1e-6);
    }
    assert_int_equal(sulfur_x3d_select_viewpoint(model, instance, 2), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);

    model = convert_xml(START "<NavigationInfo headlight='false'/><Shape><Box/></Shape>" END);
    asset = sulfur_x3d_get_scene(model);
    info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->authored_viewpoint_count, 0);
    assert_int_equal(info->viewpoint_count, 1);
    assert_int_equal(asset->light_count, 0);
    assert_float_equal(info->background.x, 0, 1e-6f);
    uint32_t default_camera;
    assert_int_equal(sulfur_x3d_get_viewpoint(model,0,&default_camera),SULFUR_STATUS_SUCCESS);
    assert_float_equal(asset->nodes[default_camera].local.m[11], 10, 1e-6f);
    sulfur_x3d_destroy(model);
}

static void test_conversion_diagnostics(void **state)
{
    (void)state;
    const char *const invalid[] = {
        START "<Shape><Box size='0 2 2'/></Shape>" END,
        START "<Shape><Sphere radius='-1'/></Shape>" END,
        START "<Shape><Cone height='0'/></Shape>" END,
        START "<Shape><Cylinder radius='0'/></Shape>" END,
        START "<Shape><Box/><Appearance><Material transparency='2'/></Appearance></Shape>" END,
        START "<Viewpoint orientation='0 0 0 1'/>" END,
        START "<Viewpoint fieldOfView='3.5'/>" END,
        START "<Shape><Box/><Sphere/></Shape>" END,
    };
    const char *const fields[] = {"size", "radius", "height", "radius", "transparency",
        "orientation", "fieldOfView", "containerField"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        sulfur_x3d_document *document;
        assert_int_equal(load(invalid[i], NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        sulfur_x3d *model;
        sulfur_x3d_document_diagnostic diagnostic;
        assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(model);
        assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_FIELD);
        assert_string_equal(diagnostic.field, fields[i]);
        assert_true(diagnostic.line > 0);
        sulfur_x3d_document_destroy(document);
    }

    sulfur_x3d *model = convert_xml(START "<Transform><Shape><Box/></Shape></Transform>"
        "<Shape DEF='Simple'><Box/></Shape><Shape USE='Simple'/>"
        "<Shape><Sphere/><Appearance><ImageTexture url='image.png'/></Appearance></Shape>" END);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 3);
    assert_int_equal(info->unsupported_count, 0);
    assert_int_equal(info->first_unsupported.kind, SULFUR_X3D_DIAGNOSTIC_NONE);
    assert_string_equal(info->diagnostics[0].node, "ImageTexture");
    sulfur_x3d_destroy(model);
}

static sulfur_x3d_binding named_binding(const sulfur_x3d_document *document, const sulfur_x3d *model, const char *name)
{
    const sulfur_x3d_node *node = sulfur_x3d_find_def(document, name);
    assert_non_null(node);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(model, node->id, &binding), SULFUR_STATUS_SUCCESS);
    assert_int_equal(binding.source_node, node->id);
    return binding;
}

static uint32_t first_occurrence(const sulfur_scene_asset *asset, sulfur_x3d_binding binding)
{
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset, binding.definition, UINT32_MAX);
    assert_int_not_equal(occurrence, UINT32_MAX);
    uint32_t actual;
    assert_int_equal(sulfur_scene_get_occurrence_definition(asset, occurrence, &actual), SULFUR_STATUS_SUCCESS);
    assert_int_equal(actual, binding.definition);
    return occurrence;
}

static void verify_point(sulfur_scene_instance *instance, uint32_t occurrence, sulfur_vec3d point, sulfur_vec3d expected)
{
    sulfur_mat4d matrix;
    sulfur_vec3d actual;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, occurrence, &matrix, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_transform_point_f64(matrix, point, &actual), SULFUR_STATUS_SUCCESS);
    assert_float_equal(actual.x, expected.x, 1e-5);
    assert_float_equal(actual.y, expected.y, 1e-5);
    assert_float_equal(actual.z, expected.z, 1e-5);
}

static void test_group_transforms(void **state)
{
    (void)state;
    const char xml[] = START
        "<Group DEF='Root'><Group DEF='Empty'/>"
        "<Transform DEF='Outer' translation='10 20 30' rotation='0 0 4 1.57079632679' center='1 2 3'"
        " scale='-2 3 4' scaleOrientation='0 0 2 1.57079632679'>"
        "<Group DEF='Identity'><Transform DEF='Inner' translation='1 -2 3' scale='2 2 2'>"
        "<Shape DEF='Body'><Box/></Shape></Transform></Group>"
        "<Transform DEF='Zero' scale='1 0 1'><Shape DEF='Hidden'><Sphere/></Shape></Transform>"
        "</Transform></Group>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t root = first_occurrence(asset, named_binding(document, model, "Root"));
    const uint32_t empty = first_occurrence(asset, named_binding(document, model, "Empty"));
    const uint32_t outer = first_occurrence(asset, named_binding(document, model, "Outer"));
    const uint32_t identity = first_occurrence(asset, named_binding(document, model, "Identity"));
    const uint32_t body = first_occurrence(asset, named_binding(document, model, "Body"));
    const uint32_t hidden = first_occurrence(asset, named_binding(document, model, "Hidden"));
    assert_int_equal(sulfur_scene_next_child(asset, root, UINT32_MAX), empty);
    assert_int_equal(sulfur_scene_next_child(asset, root, empty), outer);
    assert_int_equal(sulfur_scene_next_child(asset, empty, UINT32_MAX), UINT32_MAX);
    assert_int_equal(asset->nodes[root].mesh, UINT32_MAX);
    assert_int_equal(asset->nodes[outer].mesh, UINT32_MAX);
    sulfur_x3d_document_destroy(document);

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    verify_point(instance, root, (sulfur_vec3d){2, 3, 4}, (sulfur_vec3d){2, 3, 4});
    verify_point(instance, outer, (sulfur_vec3d){2, 3, 4}, (sulfur_vec3d){13, 25, 37});
    verify_point(instance, identity, (sulfur_vec3d){1, 2, 3}, (sulfur_vec3d){11, 22, 33});
    verify_point(instance, body, (sulfur_vec3d){1, 1, 1}, (sulfur_vec3d){7, 28, 41});
    bool visible;
    assert_int_equal(sulfur_scene_instance_get_visible(instance, hidden, &visible), SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    sulfur_mat4d collapsed;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, hidden, &collapsed, NULL), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3d vertical = sulfur_transform_direction_f64(collapsed, (sulfur_vec3d){0,1,0});
    assert_float_equal(vertical.x, 0, 1e-9);
    assert_float_equal(vertical.y, 0, 1e-9);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_shared_grouping(void **state)
{
    (void)state;
    sulfur_x3d_document *document;
    const char *xml = START
        "<Transform DEF='Left' translation='-2 0 0'><Group DEF='Assembly' bboxCenter='0 1 0' bboxSize='2 4 2'>"
        "<Group DEF='Nested'><Shape DEF='Body'><Appearance DEF='SharedAppearance'>"
        "<Material DEF='Pigment' diffuseColor='1 0 0'/></Appearance><Box DEF='UnitBox'/></Shape>"
        "<Transform DEF='Upper' translation='0 2 0'><Shape DEF='Cap'>"
        "<Appearance><Material USE='Pigment'/></Appearance><Sphere radius='.3'/></Shape></Transform>"
        "</Group></Group></Transform>"
        "<Transform DEF='Right' translation='2 0 0'><Group USE='Assembly'/></Transform>"
        "<Transform DEF='Lower' translation='0 -2 0'><Shape USE='Body'/><Transform USE='Upper'/></Transform>"
        "<Shape DEF='BlueBox'><Appearance><Material diffuseColor='0 0 1'/></Appearance><Box USE='UnitBox'/></Shape>"
        "<Shape DEF='SharedCone'><Appearance USE='SharedAppearance'/><Cone height='.8'/></Shape>" END;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    assert_int_equal(asset->mesh_count, 3);
    assert_int_equal(asset->material_count, 2);
    const sulfur_x3d_binding assembly = named_binding(document, model, "Assembly");
    const sulfur_x3d_binding nested = named_binding(document, model, "Nested");
    const sulfur_x3d_binding upper = named_binding(document, model, "Upper");
    const sulfur_x3d_binding body = named_binding(document, model, "Body");
    const sulfur_x3d_binding cap = named_binding(document, model, "Cap");
    const sulfur_x3d_binding paint = named_binding(document, model, "Pigment");
    const sulfur_x3d_binding blue = named_binding(document, model, "BlueBox");
    const sulfur_x3d_binding cone = named_binding(document, model, "SharedCone");
    const sulfur_x3d_binding box = named_binding(document, model, "UnitBox");
    const sulfur_x3d_binding appearance = named_binding(document, model, "SharedAppearance");
    assert_true(assembly.has_bounds);
    assert_float_equal(assembly.bounds_center.y, 1, 1e-6);
    assert_float_equal(assembly.bounds_size.y, 4, 1e-6);
    assert_int_equal(body.mesh, blue.mesh);
    assert_int_equal(body.mesh, box.mesh);
    assert_int_equal(body.material, paint.material);
    assert_int_equal(cap.material, paint.material);
    assert_int_equal(cone.material, paint.material);
    assert_int_equal(cone.appearance, body.appearance);
    assert_int_equal(cone.appearance, appearance.source_node);
    assert_int_not_equal(blue.material, paint.material);

    const sulfur_x3d_information *parsed = sulfur_x3d_get_information(document);
    for (uint32_t i = 0; i < parsed->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document, i);
        if (node->use != NULL) {
            sulfur_x3d_binding alias, original;
            assert_int_equal(sulfur_x3d_get_binding(model, i, &alias), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_x3d_get_binding(model, node->use_target, &original), SULFUR_STATUS_SUCCESS);
            assert_int_equal(alias.source_node, node->use_target);
            assert_int_equal(alias.definition, original.definition);
            assert_int_equal(alias.mesh, original.mesh);
            assert_int_equal(alias.material, original.material);
            assert_int_equal(alias.appearance, original.appearance);
        }
    }
    sulfur_x3d_document_destroy(document);

    sulfur_scene_instance *instance, *independent;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &independent), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_binding defs[] = {assembly, nested, upper, body, cap};
    const uint32_t counts[] = {2, 2, 3, 3, 3};
    for (size_t i = 0; i < sizeof(defs) / sizeof(*defs); ++i) {
        uint32_t count = 0;
        for (uint32_t current = first_occurrence(asset, defs[i]); current != UINT32_MAX;
             current = sulfur_scene_next_occurrence(asset, defs[i].definition, current)) {
            ++count;
        }
        assert_int_equal(count, counts[i]);
    }
    const sulfur_x3d_binding shapes[] = {body, cap};
    for (size_t i = 0; i < sizeof(shapes) / sizeof(*shapes); ++i) {
        bool placement[3] = {0};
        for (uint32_t occurrence = first_occurrence(asset, shapes[i]); occurrence != UINT32_MAX;
             occurrence = sulfur_scene_next_occurrence(asset, shapes[i].definition, occurrence)) {
            uint32_t root = occurrence;
            while (asset->nodes[root].parent != UINT32_MAX) {
                root = asset->nodes[root].parent;
            }
            const char *name = asset->nodes[root].name;
            const unsigned position = strcmp(name, "Left") == 0 ? 0 : strcmp(name, "Right") == 0 ? 1 : 2;
            const sulfur_vec3d offsets[] = {{-2, 0, 0}, {2, 0, 0}, {0, -2, 0}};
            sulfur_vec3d expected = offsets[position];
            expected.y += i == 1 ? 2 : 0;
            assert_false(placement[position]);
            placement[position] = true;
            verify_point(instance, occurrence, (sulfur_vec3d){0}, expected);
        }
        assert_true(placement[0] && placement[1] && placement[2]);
    }
    assert_ptr_equal(sulfur_scene_node_mesh(instance, first_occurrence(asset, body)),
        sulfur_scene_node_mesh(instance, first_occurrence(asset, blue)));

    sulfur_mesh_material altered = asset->materials[paint.material];
    altered.diffuse = (sulfur_vec3f){0, 1, 0};
    assert_int_equal(sulfur_scene_instance_set_shared_material(instance, paint.material, &altered), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_binding affected[] = {body, cap, cone, blue};
    for (size_t i = 0; i < sizeof(affected) / sizeof(*affected); ++i) {
        for (uint32_t occurrence = first_occurrence(asset, affected[i]); occurrence != UINT32_MAX;
             occurrence = sulfur_scene_next_occurrence(asset, affected[i].definition, occurrence)) {
            const sulfur_mesh_material *mutated, *unchanged;
            uint32_t material;
            assert_int_equal(sulfur_scene_instance_resolve_material(instance, occurrence, 0, &material, &mutated),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_scene_instance_resolve_material(independent, occurrence, 0, NULL, &unchanged),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(material, affected[i].material);
            assert_float_equal(mutated->diffuse.y, i == 3 ? 0 : 1, 1e-6);
            assert_float_equal(unchanged->diffuse.y, 0, 1e-6);
        }
    }
    sulfur_scene_instance_destroy(independent);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_scene_expansion_limits(void **state)
{
    (void)state;
    char input[6000];
    size_t length = (size_t)snprintf(input, sizeof(input), START "<Group DEF='G0'/>");
    for (unsigned i = 1; i < 23; ++i) {
        length += (size_t)snprintf(input + length, sizeof(input) - length,
            "<Group DEF='G%u'><Group USE='G%u'/><Group USE='G%u'/></Group>", i, i - 1, i - 1);
    }
    snprintf(input + length, sizeof(input) - length, END);
    sulfur_x3d_document *document;
    assert_int_equal(load(input, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_LIMIT);
    assert_null(model);
    sulfur_x3d_document_destroy(document);

    length = (size_t)snprintf(input, sizeof(input), START);
    for (unsigned i = 0; i < 257; ++i) {
        length += (size_t)snprintf(input + length, sizeof(input) - length, "<Group>");
    }
    for (unsigned i = 0; i < 257; ++i) {
        length += (size_t)snprintf(input + length, sizeof(input) - length, "</Group>");
    }
    snprintf(input + length, sizeof(input) - length, END);
    const sulfur_x3d_configuration config = {.limits.max_depth = 300};
    assert_int_equal(load(input, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_LIMIT);
    assert_null(model);
    sulfur_x3d_document_destroy(document);
}

static void test_indexed_attributes(void **state)
{
    (void)state;
    const char *xml = START
        "<Shape><IndexedFaceSet DEF='Mesh' ccw='false' solid='false' convex='false' "
          "coordIndex='4 3 2 1 0 4 -1 0 1 5' normalPerVertex='false' normalIndex='1 0' "
          "colorPerVertex='false' colorIndex='1 0' texCoordIndex='0 1 2 3 4 0 -1 5 3 6'>"
          "<Coordinate DEF='Coord' point='0 0 0  2 0 0  2 2 0  1 1 0  0 2 0  0 0 2'/>"
          "<Normal DEF='Normals' vector='0 -4 0  0 0 2'/>"
          "<ColorRGBA DEF='Colors' color='1 0 0 .75  0 1 0 .25'/>"
          "<TextureCoordinate DEF='UV' point='0 0  .25 .25  .5 .5  1 0  0 1  .3 .4  .7 .8'/>"
        "</IndexedFaceSet></Shape>"
        "<Transform translation='3 0 0'><Shape><IndexedFaceSet USE='Mesh'/></Shape></Transform>"
        "<Shape><IndexedTriangleSet DEF='Other' index='0 1 2'><Coordinate USE='Coord'/></IndexedTriangleSet></Shape>"
        END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_binding mesh_binding = named_binding(document, model, "Mesh");
    const sulfur_x3d_binding other = named_binding(document, model, "Other");
    assert_int_equal(mesh_binding.coord, named_binding(document, model, "Coord").source_node);
    assert_int_equal(mesh_binding.normal, named_binding(document, model, "Normals").source_node);
    assert_int_equal(mesh_binding.color, named_binding(document, model, "Colors").source_node);
    assert_int_equal(mesh_binding.texcoord, named_binding(document, model, "UV").source_node);
    assert_int_equal(other.coord, mesh_binding.coord);
    assert_int_not_equal(other.mesh, mesh_binding.mesh);
    assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 2);
    const sulfur_mesh *mesh = sulfur_x3d_get_explicit_mesh(model, mesh_binding.source_node);
    assert_non_null(mesh);
    const sulfur_x3d_information *document_info = sulfur_x3d_get_information(document);
    unsigned uses = 0;
    for (uint32_t i = 0; i < document_info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document, i);
        if (node->use != NULL && strcmp(node->use, "Mesh") == 0) {
            assert_ptr_equal(sulfur_x3d_get_explicit_mesh(model, i), mesh);
            ++uses;
        }
    }
    assert_int_equal(uses, 1);
    sulfur_x3d_document_destroy(document);

    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(sulfur_mesh_asset_validate(asset, NULL, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(asset->vertex_count, 8);
    assert_int_equal(asset->index_count, 12);
    assert_true(asset->sections[0].double_sided);
    assert_true(asset->sections[0].vertex_color_replaces_diffuse);
    assert_true(asset->sections[0].vertex_alpha_replaces_opacity);
    sulfur_mesh_mappings mappings;
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
    const uint32_t first_uv[] = {4, 3, 2, 1, 0};
    for (uint32_t i = 0; i < asset->index_count; ++i) {
        const uint32_t vertex = asset->indices[i], face = mappings.corners[i].face;
        const sulfur_mesh_vertex_origin origin = mappings.attribute_origins[vertex];
        assert_int_equal(face, i / 9);
        assert_int_equal(origin.position, mappings.vertices[vertex].position);
        assert_int_equal(origin.normal, 1 - face);
        assert_int_equal(origin.color, 1 - face);
        assert_float_equal(asset->colors[vertex].w, face == 0 ? .25f : .75f, 1e-6f);
        if (face == 0) {
            assert_int_equal(origin.texcoord, first_uv[origin.position]);
            assert_float_equal(asset->normals[vertex].z, 1, 1e-6f);
        } else {
            assert_int_equal(origin.texcoord, origin.position == 0 ? 5 : origin.position == 1 ? 3 : 6);
            assert_float_equal(asset->normals[vertex].y, -1, 1e-6f);
        }
    }
    float area = 0;
    for (uint32_t i = 0; i < 9; i += 3) {
        const sulfur_vec3f a = asset->positions[asset->indices[i]], b = asset->positions[asset->indices[i+1]],
            c = asset->positions[asset->indices[i+2]];
        const float cross = sulfur_vec3f_cross(sulfur_vec3f_sub(b, a), sulfur_vec3f_sub(c, a)).z;
        assert_true(cross > 0);
        area += .5f * cross;
    }
    assert_float_equal(area, 3, 1e-6f);
    sulfur_x3d_destroy(model);
}

static void test_indexed_smoothing(void **state)
{
    (void)state;
    for (unsigned smooth = 0; smooth < 2; ++smooth) {
        char xml[800];
        snprintf(xml, sizeof(xml), START
            "<Shape><IndexedFaceSet DEF='Seam' coordIndex='0 1 2 -1 1 0 3' creaseAngle='%s' "
                "texCoordIndex='0 1 2 -1 4 5 3'>"
              "<Coordinate point='0 0 0  2 0 0  0 2 0  0 0 2'/>"
              "<TextureCoordinate point='0 0  1 0  0 1  1 1  .5 0  0 .5'/>"
            "</IndexedFaceSet></Shape>"
            "<Shape><IndexedFaceSet DEF='DefaultUV' coordIndex='0 1 2 3'>"
              "<Coordinate point='0 0 0  4 0 0  4 2 0  0 2 0  1 50 12'/>"
            "</IndexedFaceSet></Shape>" END, smooth ? "2" : "0");
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        const sulfur_mesh *mesh = sulfur_x3d_get_explicit_mesh(model, named_binding(document, model, "Seam").source_node);
        const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
        assert_int_equal(asset->vertex_count, 6);
        assert_false(asset->sections[0].double_sided);
        sulfur_mesh_mappings mappings;
        assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
        unsigned seam_vertices = 0;
        for (uint32_t i = 0; i < asset->index_count; ++i) {
            const uint32_t vertex = asset->indices[i];
            if (mappings.vertices[vertex].position == 0) {
                const uint32_t face = mappings.corners[i].face;
                assert_float_equal(asset->normals[vertex].y, smooth ? .7071068f : (float)face, 1e-5f);
                assert_float_equal(asset->normals[vertex].z, smooth ? .7071068f : 1.f-face, 1e-5f);
                assert_float_equal(asset->texcoords[vertex].y, .5f * face, 1e-6f);
                ++seam_vertices;
            }
        }
        assert_int_equal(seam_vertices, 2);
        mesh = sulfur_x3d_get_explicit_mesh(model, named_binding(document, model, "DefaultUV").source_node);
        asset = sulfur_mesh_view(mesh);
        assert_int_equal(asset->index_count, 6);
        assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
        for (uint32_t i = 0; i < asset->vertex_count; ++i) {
            assert_float_equal(asset->texcoords[i].x, asset->positions[i].x / 4, 1e-6f);
            assert_float_equal(asset->texcoords[i].y, asset->positions[i].y / 4, 1e-6f);
            assert_int_equal(mappings.attribute_origins[i].position, mappings.vertices[i].position);
            assert_float_equal(asset->normals[i].z, 1, 1e-6f);
        }
        sulfur_x3d_destroy(model);
        sulfur_x3d_document_destroy(document);
    }
}

static void test_explicit_topologies(void **state)
{
    (void)state;
    const struct {
        const char *node, *fields, *extra;
        sulfur_mesh_topology topology;
        uint32_t indices, break_index;
    } cases[] = {
        {"TriangleSet", "", "", SULFUR_MESH_TRIANGLES, 6, 3},
        {"IndexedTriangleSet", "index='0 1 2  4 5 6  1'", "", SULFUR_MESH_TRIANGLES, 6, 3},
        {"TriangleStripSet", "stripCount='4 4'", "", SULFUR_MESH_TRIANGLES, 12, 6},
        {"IndexedTriangleStripSet", "index='0 1 2 3 -1 4 5 6 7'", "", SULFUR_MESH_TRIANGLES, 12, 6},
        {"TriangleFanSet", "fanCount='4 4'", "", SULFUR_MESH_TRIANGLES, 12, 6},
        {"IndexedTriangleFanSet", "index='0 1 3 2 -1 4 5 7 6 -1'", "", SULFUR_MESH_TRIANGLES, 12, 6},
        {"QuadSet", "colorPerVertex='false' normalPerVertex='false'",
            "<Color color='1 0 0  0 1 0'/><Normal vector='0 0 1  0 0 2'/>", SULFUR_MESH_TRIANGLES, 12, 6},
        {"IndexedQuadSet", "index='0 1 3 2  4 5 7 6' colorPerVertex='false' normalPerVertex='false'",
            "<Color color='1 0 0  0 1 0'/><Normal vector='0 0 1  0 0 2'/>", SULFUR_MESH_TRIANGLES, 12, 6},
        {"IndexedLineSet", "coordIndex='0 1 2 0 -1 4 5 6' colorPerVertex='false' colorIndex='1 0'",
            "<Color color='0 1 0  1 0 0'/>", SULFUR_MESH_LINES, 10, 6},
        {"LineSet", "vertexCount='4 4'", "", SULFUR_MESH_LINES, 12, 6},
        {"PointSet", "", "<Color color='1 0 0  1 0 0  1 0 0  1 0 0  0 1 0  0 1 0  0 1 0  0 1 0'/>",
            SULFUR_MESH_POINTS, 8, 4},
        {"IndexedLineSet", "coordIndex='0 1 2 -1 4 5 6' colorIndex='1 1 1 -1 0 0 0'",
            "<Color color='0 1 0  1 0 0'/>", SULFUR_MESH_LINES, 8, 4},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        const bool strip_order = strstr(cases[i].node, "Strip") != NULL ||
            strcmp(cases[i].node, "IndexedQuadSet") == 0 || strcmp(cases[i].node, "IndexedTriangleFanSet") == 0;
        const char *points = i == 0 ? "0 0 0 1 0 0 0 1 0  3 0 0 4 0 0 3 1 0" :
            strip_order ? "0 0 0 1 0 0 0 1 0 1 1 0  3 0 0 4 0 0 3 1 0 4 1 0" :
            "0 0 0 1 0 0 1 1 0 0 1 0  3 0 0 4 0 0 4 1 0 3 1 0";
        char xml[800];
        snprintf(xml, sizeof(xml), START "<Shape><%s DEF='Geometry' %s><Coordinate point='%s'/>%s</%s></Shape>" END,
            cases[i].node, cases[i].fields, points, cases[i].extra, cases[i].node);
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        const sulfur_mesh *mesh = sulfur_x3d_get_explicit_mesh(model, named_binding(document, model, "Geometry").source_node);
        const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
        assert_int_equal(asset->section_count, 1);
        assert_int_equal(asset->sections[0].topology, cases[i].topology);
        assert_int_equal(asset->index_count, cases[i].indices);
        assert_int_equal(asset->normals != NULL, cases[i].topology == SULFUR_MESH_TRIANGLES);
        sulfur_mesh_mappings mappings;
        assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
        for (uint32_t j = 0; j < asset->index_count; ++j) {
            const uint32_t vertex = asset->indices[j];
            const bool second = j >= cases[i].break_index;
            assert_int_equal(mappings.vertices[vertex].position >= (i == 0 ? 3 : 4), second);
            if (asset->colors != NULL) {
                assert_float_equal(asset->colors[vertex].y, second ? 1 : 0, 1e-6f);
            }
            if (asset->normals != NULL) {
                assert_float_equal(asset->normals[vertex].z, 1, 1e-6f);
            }
            if (i == 8 || i == 11) {
                assert_int_equal(mappings.corners[j].face, second ? 1 : 0);
                assert_int_equal(mappings.attribute_origins[vertex].color, second ? 0 : 1);
            }
        }
        if (i == 8) {
            assert_int_equal(mappings.vertices[asset->indices[5]].position, 0);
            assert_int_equal(mappings.vertices[asset->indices[9]].position, 6);
        }
        sulfur_x3d_destroy(model);
        sulfur_x3d_document_destroy(document);
    }
}

static void test_coordinate_double(void **state)
{
    (void)state;
    const char *xml = START
        "<Transform translation='2 0 0'><Shape DEF='Shape'><IndexedTriangleSet DEF='Triangle' index='0 1 2'>"
        "<CoordinateDouble point='1000000000000.25 0 0  1000000000001.25 0 0  1000000000000.25 1 0'/>"
        "</IndexedTriangleSet></Shape></Transform>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *scene = sulfur_x3d_get_scene(model);
    const uint32_t shape = first_occurrence(scene, named_binding(document, model, "Shape"));
    const sulfur_mesh_asset *asset = &scene->meshes[scene->nodes[shape].mesh].geometry;
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(scene, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_float_equal(asset->bounds.box.max.x - asset->bounds.box.min.x, 1, 1e-6f);
    const sulfur_vec3f local = asset->positions[asset->indices[0]];
    verify_point(instance, shape, (sulfur_vec3d){local.x, local.y, local.z}, (sulfur_vec3d){1000000000002.25, 0, 0});
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_recover_invalid_polygon_face(void **state)
{
    (void)state;
    const char xml[] = START
        "<Shape><IndexedFaceSet colorPerVertex='false' coordIndex='0 1 2 -1 3 4 5 6 -1 0 2 7 -1'>"
        "<Coordinate point='0 0 0 1 0 0 0 1 0 2 0 0 3 0 0 3 1 0 2 1 1 -1 0 0'/>"
        "<Color color='1 0 0 0 1 0 0 0 1'/></IndexedFaceSet></Shape>" END;
    sulfur_x3d_document *document = NULL;
    sulfur_x3d *model = NULL;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_null(model);
    sulfur_x3d_document_destroy(document);
    const sulfur_x3d_configuration config = {.skip_invalid_polygon_faces = true};
    assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    assert_int_equal(asset->mesh_count,1);
    const sulfur_mesh_asset *mesh = &asset->meshes[0].geometry;
    assert_int_equal(mesh->index_count,6);
    assert_true(mesh->colors[mesh->indices[0]].x == 1);
    assert_true(mesh->colors[mesh->indices[3]].z == 1);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
    const sulfur_x3d_configuration compatible = {.allow_nonplanar_polygons = true};
    assert_int_equal(load(xml,&compatible,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    mesh = &sulfur_x3d_get_scene(model)->meshes[0].geometry;
    assert_int_equal(mesh->index_count,12);
    for (uint32_t i = 3; i < 9; ++i) {
        assert_float_equal(mesh->colors[mesh->indices[i]].y,1,1e-6);
    }
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_nonplanar_coordinate_updates(void **state)
{
    (void)state;
    const char source[] = START
        "<Shape><IndexedFaceSet coordIndex='0 1 2 3' creaseAngle='0.4'>"
        "<Coordinate DEF='Points' point='0 0 0 2 0 0 2 2 0 0 2 0'/>"
        "</IndexedFaceSet></Shape>"
        "<CoordinateInterpolator DEF='Warp' key='0 1' "
        "keyValue='0 0 0 2 0 0 2 2 0 0 2 0  0 0 0 2 0 0 .75 .75 .1 0 2 0'/>"
        "<ROUTE fromNode='Warp' fromField='value_changed' toNode='Points' toField='set_point'/>" END;
    const sulfur_x3d_configuration config = {.allow_nonplanar_polygons = true};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(source,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    const uint32_t points = sulfur_x3d_find_def(document,"Points")->id;
    const uint32_t *indices = sulfur_scene_instance_mesh_resource(instance,0,NULL)->geometry.indices;
    const double bent[] = {0,0,0, 2,0,0, 2,2,.1, 0,2,0};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,points,"set_point",SULFUR_X3D_MFVEC3F,bent,12),
        SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *geometry = &sulfur_scene_instance_mesh_resource(instance,0,NULL)->geometry;
    assert_ptr_equal(geometry->indices,indices);
    assert_true(geometry->bounds.box.max.z > .09f);
    assert_int_equal(sulfur_scene_instance_mesh_geometry_revision(instance,0),0);
    const double concave[] = {0,0,0, 2,0,0, .75,.75,.1, 0,2,0};
    assert_int_equal(sulfur_x3d_runtime_step(runtime,2,1),SULFUR_STATUS_SUCCESS);
    const sulfur_status changed = sulfur_x3d_runtime_send(runtime,0,points,"set_point",SULFUR_X3D_MFVEC3F,concave,12);
    if (changed != SULFUR_STATUS_SUCCESS) {
        size_t count;
        const sulfur_x3d_document_diagnostic *diagnostics = sulfur_x3d_runtime_diagnostics(runtime,&count,NULL,NULL);
        for (size_t i = 0; i < count; ++i) {
            print_error("%s.%s: %s\n",diagnostics[i].node,diagnostics[i].field,diagnostics[i].reason);
        }
    }
    assert_int_equal(changed,SULFUR_STATUS_SUCCESS);
    geometry = &sulfur_scene_instance_mesh_resource(instance,0,NULL)->geometry;
    assert_ptr_not_equal(geometry->indices,indices);
    assert_int_equal(geometry->index_count,6);
    const uint64_t revision = sulfur_scene_instance_mesh_geometry_revision(instance,0);
    assert_true(revision != 0);
    indices = geometry->indices;
    const double moved[] = {0,0,0, 2,0,0, .8,.8,.2, 0,2,0};
    assert_int_equal(sulfur_x3d_runtime_step(runtime,3,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,points,"set_point",SULFUR_X3D_MFVEC3F,moved,12),
        SULFUR_STATUS_SUCCESS);
    geometry = &sulfur_scene_instance_mesh_resource(instance,0,NULL)->geometry;
    assert_ptr_equal(geometry->indices,indices);
    assert_int_equal(sulfur_scene_instance_mesh_geometry_revision(instance,0),revision);
    for (uint32_t v = 0; v < geometry->vertex_count; ++v) {
        assert_float_equal(geometry->normals[v].z,geometry->normals[0].z,1e-6);
    }
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_invalid_explicit_geometry(void **state)
{
    (void)state;
    const char *cases[] = {
        "<IndexedFaceSet coordIndex='0 1 90'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 -4 1'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2 -1 -1'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 -1'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2 -1' colorIndex='0 -1 1 -1'><Coordinate point='0 0 0 1 0 0 0 1 0'/>"
          "<Color color='1 0 0 0 1 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2' normalPerVertex='false' normalIndex='-1'>"
          "<Coordinate point='0 0 0 1 0 0 0 1 0'/><Normal vector='0 0 1'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2' texCoordIndex='0 1'><Coordinate point='0 0 0 1 0 0 0 1 0'/>"
          "<TextureCoordinate point='0 0 1 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2 3 0' texCoordIndex='0 1 2 3 1'>"
          "<Coordinate point='0 0 0 1 0 0 1 1 0 0 1 0'/><TextureCoordinate point='0 0 1 0 1 1 0 1'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2 3'><Coordinate point='0 0 0  1 0 0  1 1 1  0 1 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2 3'><Coordinate point='0 0 0  1 1 0  0 1 0  1 0 0'/></IndexedFaceSet>",
        "<IndexedFaceSet coordIndex='0 1 2' creaseAngle='-1'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedFaceSet>",
        "<IndexedTriangleSet index='0 1 2147483647'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedTriangleSet>",
        "<TriangleStripSet stripCount='2'><Coordinate point='0 0 0 1 0 0 0 1 0'/></TriangleStripSet>",
        "<TriangleFanSet fanCount='3 2147483647'><Coordinate point='0 0 0 1 0 0 0 1 0'/></TriangleFanSet>",
        "<IndexedTriangleFanSet index='0 1 -1'><Coordinate point='0 0 0 1 0 0 0 1 0'/></IndexedTriangleFanSet>",
        "<LineSet vertexCount='-2'><Coordinate point='0 0 0 1 0 0'/></LineSet>",
        "<LineSet vertexCount='2 2'><Coordinate point='0 0 0 1 0 0'/></LineSet>",
        "<LineSet vertexCount='2'/>",
        "<PointSet><Coordinate point='0 0 0 1 0 0'/><Color color='1 0 0'/></PointSet>",
        "<PointSet><CoordinateDouble point='0 0 0 1 0 0 1e20 0 0'/></PointSet>",
        "<PointSet><CoordinateDouble point='-1e100 0 0 1e100 0 0'/></PointSet>",
        "<TriangleSet><Coordinate point='0 0 0 1 0 0 0 1 0'/><Normal vector='0 0 0 0 0 1 0 0 1'/></TriangleSet>",
    };
    sulfur_x3d *previous = convert_xml(START "<Shape><Box/></Shape>" END);
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char xml[1200];
        snprintf(xml, sizeof(xml), START "<Shape><Box/></Shape><Shape>%s</Shape>" END, cases[i]);
        sulfur_x3d_document *document;
        sulfur_x3d_document_diagnostic diagnostic;
        sulfur_x3d *model = NULL;
        assert_int_equal(load(xml, NULL, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
        const sulfur_status status = sulfur_x3d_document_convert(document, &diagnostic, &model);
        if (status == SULFUR_STATUS_SUCCESS) {
            print_error("Invalid geometry case accepted: %s\n", cases[i]);
        }
        assert_true(status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE);
        assert_null(model);
        assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_FIELD);
        assert_int_equal(sulfur_x3d_get_scene(previous)->mesh_count, 1);
        sulfur_x3d_document_destroy(document);
    }
    sulfur_x3d_destroy(previous);

    sulfur_x3d_document *document = NULL;
    assert_int_not_equal(load(START "<Shape><PointSet><CoordinateDouble point='1e309 0 0'/></PointSet></Shape>" END,
        NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_null(document);
    const char *start = START "<Shape><IndexedFaceSet coordIndex='";
    const char *end = "'><Coordinate point='0 0 0'/></IndexedFaceSet></Shape>" END;
    const size_t count = 65538, length = strlen(start) + (2 * count) + strlen(end) + 1;
    char *xml = malloc(length);
    assert_non_null(xml);
    memcpy(xml, start, strlen(start));
    for (size_t i = 0; i < count; ++i) {
        memcpy(xml + strlen(start) + 2 * i, "0 ", 2);
    }
    memcpy(xml + strlen(start) + 2 * count, end, strlen(end) + 1);
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    free(xml);
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_LIMIT);
    assert_string_equal(diagnostic.field, "coordIndex");
    assert_null(model);
    sulfur_x3d_document_destroy(document);
}

static bool inject_allocation_failure;
static size_t remaining_allocations;

WRAP_MALLOC
WRAP_CALLOC
WRAP_REALLOC
void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *allocation, size_t size);

void *__wrap_malloc(size_t size)
{
    return inject_allocation_failure && remaining_allocations-- == 0 ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
    return inject_allocation_failure && remaining_allocations-- == 0 ? NULL : __real_calloc(count, size);
}

void *__wrap_realloc(void *allocation, size_t size)
{
    return inject_allocation_failure && remaining_allocations-- == 0 ? NULL : __real_realloc(allocation, size);
}

static void test_explicit_allocation_cleanup(void **state)
{
    (void)state;
    const char *xml = START
        "<Shape><IndexedFaceSet coordIndex='0 1 2 3' colorIndex='0 1 2 3'>"
        "<CoordinateDouble point='10000000001 0 0  10000000002 0 0  10000000002 1 0  10000000001 1 0'/>"
        "<Color color='1 0 0  0 1 0  0 0 1  1 1 1'/></IndexedFaceSet></Shape>"
        "<Shape><IndexedLineSet coordIndex='0 1 -1 2 3'><Coordinate point='0 0 0  1 0 0  0 1 0  1 1 0'/>"
        "</IndexedLineSet></Shape>"
        "<Shape><ElevationGrid xDimension='2' zDimension='2' height='0 -.5 1 0' colorPerVertex='false'>"
        "<ColorRGBA color='.5 .5 .5 .5'/></ElevationGrid></Shape>"
        "<Shape><Extrusion scale='2 1' spine='0 0 0 0 1 0 2 2 0'/></Shape>"
        "<Shape><NurbsTrimmedSurface uDimension='2' vDimension='2' uOrder='2' vOrder='2'>"
        "<Coordinate point='0 0 0 0 2 0 2 0 0 2 2 0'/><Contour2D>"
        "<ContourPolyline2D controlPoint='0 0 1 0 1 1 0 1 0 0'/></Contour2D>"
        "</NurbsTrimmedSurface></Shape>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    size_t failures = 0;
    for (size_t i = 0; i < 512; ++i) {
        sulfur_x3d *model = NULL;
        remaining_allocations = i;
        inject_allocation_failure = true;
        sulfur_x3d_document_diagnostic diagnostic;
        const sulfur_status status = sulfur_x3d_document_convert(document, &diagnostic, &model);
        inject_allocation_failure = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 5);
            sulfur_x3d_destroy(model);
            break;
        }
        assert_null(model);
        if (status != SULFUR_STATUS_ALLOCATION_FAILED)
            print_error("Allocation %zu failed with %s at %s.%s: %s\n", i, sulfur_status_string(status),
                diagnostic.node, diagnostic.field, diagnostic.reason);
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        ++failures;
    }
    assert_true(failures > 20 && failures < 512);
    sulfur_x3d_document_destroy(document);
}

static const char shared_material_xml[] = START
    "<Shape DEF='A'><Appearance DEF='Masked' alphaMode='MASK' alphaCutoff='.3'>"
    "<PhysicalMaterial DEF='Front' baseColor='.8 .3 .1' metallic='.35' roughness='.65' "
        "emissiveColor='.1 0 0' transparency='.6' normalScale='2.5' occlusionStrength='.25'/>"
    "<PhysicalMaterial DEF='Back' containerField='backMaterial'/></Appearance>"
    "<Sphere DEF='Surface' solid='false'/></Shape>"
    "<Shape DEF='B'><Appearance alphaMode='OPAQUE'><PhysicalMaterial USE='Front'/>"
      "<PhysicalMaterial USE='Front' containerField='backMaterial'/></Appearance><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='C'><Appearance USE='Masked'/><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='D'><Appearance alphaMode='BLEND'><UnlitMaterial DEF='White'/></Appearance><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='E'><Appearance alphaMode='AUTO'><UnlitMaterial DEF='Emitting' emissiveColor='.1 .2 .3' transparency='.4'/>"
        "</Appearance><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='F'><Appearance/><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='G'><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='H'><Appearance><TwoSidedMaterial DEF='Both' diffuseColor='1 0 0' transparency='.1' "
        "backAmbientIntensity='.4' backDiffuseColor='0 1 0' backEmissiveColor='0 .2 0' backSpecularColor='0 0 .5' "
        "backShininess='.7' backTransparency='.65' separateBackColor='true'/></Appearance><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='I'><Appearance><TwoSidedMaterial USE='Both'/></Appearance><Sphere USE='Surface'/></Shape>"
    "<Shape DEF='J'><Appearance><TwoSidedMaterial DEF='Same' backDiffuseColor='0 1 0'/></Appearance>"
        "<Sphere USE='Surface'/></Shape>"
    END;

static void test_advanced_material_conversion(void **state)
{
    (void)state;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(shared_material_xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count, 1);
    const sulfur_x3d_binding front = named_binding(document, model, "Front"),
        back = named_binding(document, model, "Back"), white = named_binding(document, model, "White"),
        emitting = named_binding(document, model, "Emitting"), both = named_binding(document, model, "Both"),
        same = named_binding(document, model, "Same");
    const sulfur_mesh_material *m = &asset->materials[front.material];
    assert_int_equal(m->shading, SULFUR_SHADING_PBR);
    assert_int_equal(m->color_encoding, SULFUR_COLOR_LINEAR);
    assert_float_equal(m->diffuse.y, .3f, 1e-6f);
    assert_float_equal(m->emissive.x, .1f, 1e-6f);
    assert_float_equal(m->pbr.metallic, .35f, 1e-6f);
    assert_float_equal(m->pbr.roughness, .65f, 1e-6f);
    assert_float_equal(m->opacity, .4f, 1e-6f);
    assert_float_equal(m->pbr.normal_strength, 2.5f, 1e-6f);
    assert_float_equal(m->pbr.occlusion, 1.f, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.strength, .25f, 1e-6f);
    assert_int_equal(m->pbr.normal_map.image, UINT32_MAX);
    assert_int_equal(m->pbr.occlusion_map.image, UINT32_MAX);
    assert_false(m->coverage_explicit);
    m = &asset->materials[back.material];
    assert_float_equal(m->diffuse.z, 1, 1e-6f);
    assert_float_equal(m->emissive.x, 0, 1e-6f);
    assert_float_equal(m->pbr.metallic, 1, 1e-6f);
    assert_float_equal(m->pbr.roughness, 1, 1e-6f);
    assert_float_equal(m->pbr.specular_reflectance, .04f, 1e-6f);
    assert_float_equal(m->pbr.normal_strength, 1, 1e-6f);
    assert_float_equal(m->pbr.occlusion_map.strength, 1, 1e-6f);
    m = &asset->materials[white.material];
    assert_int_equal(m->shading, SULFUR_SHADING_UNLIT);
    assert_float_equal(m->emissive.x, 1, 1e-6f);
    assert_float_equal(m->diffuse.x, 0, 1e-6f);
    assert_float_equal(m->opacity, 1, 1e-6f);
    assert_true(m->ignore_shadows);
    m = &asset->materials[emitting.material];
    assert_float_equal(m->emissive.z, .3f, 1e-6f);
    assert_float_equal(m->opacity, .6f, 1e-6f);
    m = &asset->materials[both.back_material];
    assert_float_equal(m->ambient_intensity, .4f, 1e-6f);
    assert_float_equal(m->ambient.y, .4f, 1e-6f);
    assert_float_equal(m->diffuse.y, 1, 1e-6f);
    assert_float_equal(m->emissive.y, .2f, 1e-6f);
    assert_float_equal(m->specular.z, .5f, 1e-6f);
    assert_float_equal(m->normalized_shininess, .7f, 1e-6f);
    assert_float_equal(m->opacity, .35f, 1e-6f);
    assert_float_equal(asset->materials[both.material].opacity, .9f, 1e-6f);
    assert_int_equal(same.back_material, UINT32_MAX);
    const uint32_t absent = named_binding(document, model, "F").material;
    assert_int_equal(named_binding(document, model, "G").material, absent);
    assert_int_equal(asset->materials[absent].shading, SULFUR_SHADING_UNLIT);

    sulfur_scene_instance *instance, *other;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &other), SULFUR_STATUS_SUCCESS);
    const uint32_t front_ids[] = {front.material, front.material, front.material, white.material, emitting.material,
        absent, absent, both.material, both.material, same.material};
    const uint32_t back_ids[] = {back.material, front.material, back.material, UINT32_MAX, UINT32_MAX,
        UINT32_MAX, UINT32_MAX, both.back_material, both.back_material, UINT32_MAX};
    uint32_t shapes[10];
    for (unsigned i = 0; i < 10; ++i) {
        const char name[] = {(char)('A' + i), 0};
        const sulfur_x3d_binding shape = named_binding(document, model, name);
        shapes[i] = first_occurrence(asset, shape);
        const sulfur_scene_node *published = &asset->nodes[shapes[i]];
        assert_int_equal(published->material_count, 2);
        const uint32_t local = published->materials[1];
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, shapes[i]);
        assert_ptr_equal(mesh, &asset->meshes[0]);
        assert_int_equal(local == UINT32_MAX ? local : mesh->shared_materials[local], back_ids[i]);
        uint32_t shared;
        assert_int_equal(sulfur_scene_instance_resolve_material(instance, shapes[i], 0, &shared, &m),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(shared, front_ids[i]);
        assert_ptr_equal(m, &asset->materials[front_ids[i]]);
        assert_int_equal(sulfur_scene_instance_resolve_back_material_at_revision(instance, shapes[i], 0, &shared,
            &m, NULL), SULFUR_STATUS_SUCCESS);
        assert_int_equal(shared, back_ids[i]);
        assert_ptr_equal(m, shared == UINT32_MAX ? NULL : &asset->materials[shared]);
        sulfur_scene_material_coverage coverage;
        assert_int_equal(sulfur_scene_instance_get_material_coverage(instance, shapes[i], &coverage), SULFUR_STATUS_SUCCESS);
        assert_int_equal(coverage.enabled, i < 4);
        if (i < 4) {
            assert_int_equal(coverage.mode, i == 1 ? SULFUR_COVERAGE_OPAQUE :
                i == 3 ? SULFUR_COVERAGE_BLENDED : SULFUR_COVERAGE_MASKED);
        }
        assert_float_equal(coverage.alpha_cutoff, i == 0 || i == 2 ? .3f : .5f, 1e-6f);
    }
    sulfur_mesh_material edit = asset->materials[both.back_material];
    edit.diffuse.y = .42f;
    assert_int_equal(sulfur_scene_instance_set_shared_material(instance, both.back_material, &edit), SULFUR_STATUS_SUCCESS);
    uint64_t revision;
    for (unsigned i = 7; i <= 8; ++i) {
        assert_int_equal(sulfur_scene_instance_resolve_back_material_at_revision(instance, shapes[i], 0, NULL, &m, &revision),
            SULFUR_STATUS_SUCCESS);
        assert_true(revision > 0);
        assert_float_equal(m->diffuse.y, .42f, 1e-6f);
    }
    assert_int_equal(sulfur_scene_instance_resolve_back_material_at_revision(other, shapes[7], 0, NULL, &m, &revision),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(revision, 0);
    assert_float_equal(m->diffuse.y, 1, 1e-6f);
    edit.diffuse.y = .91f;
    assert_int_equal(sulfur_scene_instance_set_occurrence_back_material(instance, shapes[7], 0, &edit), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_resolve_back_material_at_revision(instance, shapes[7], 0, NULL, &m, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->diffuse.y, .91f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_set_occurrence_back_material(instance, shapes[7], 0, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_resolve_back_material_at_revision(instance, shapes[7], 0, NULL, &m, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(m->diffuse.y, .42f, 1e-6f);
    sulfur_scene_instance_reset(instance);
    assert_int_equal(sulfur_scene_instance_resolve_back_material_at_revision(instance, shapes[7], 0, NULL, &m, &revision),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(revision, 0);
    assert_float_equal(m->diffuse.y, 1, 1e-6f);
    sulfur_scene_instance_destroy(other);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static const char material_texture_xml[] = START
    "<Shape><Appearance><PhysicalMaterial DEF='P' baseTextureMapping='uv' occlusionTextureMapping='secondary'>"
      "<ImageTexture DEF='T' containerField='baseTexture' url='\"ignored.png\"'/>"
      "<ImageTexture USE='T' containerField='metallicRoughnessTexture'/>"
      "<ImageTexture USE='T' containerField='emissiveTexture'/>"
      "<ImageTexture USE='T' containerField='occlusionTexture'/>"
      "<ImageTexture USE='T' containerField='normalTexture'/>"
    "</PhysicalMaterial></Appearance><Sphere DEF='Surface'/></Shape>"
    "<Shape><Appearance><PhysicalMaterial USE='P'/><PhysicalMaterial USE='P' containerField='backMaterial'/>"
    "</Appearance><Sphere USE='Surface'/></Shape>"
    "<Shape><Appearance><Material DEF='M' diffuseTextureMapping='primary'>"
      "<ImageTexture USE='T' containerField='diffuseTexture'/>"
      "<ImageTexture USE='T' containerField='ambientTexture'/>"
      "<ImageTexture USE='T' containerField='specularTexture'/>"
      "<ImageTexture USE='T' containerField='shininessTexture'/>"
    "</Material></Appearance><Sphere USE='Surface'/></Shape>"
    "<Shape><Appearance><UnlitMaterial DEF='U' emissiveTextureMapping='default-uv'/></Appearance>"
       "<Sphere USE='Surface'/></Shape>" END;

struct material_texture_fixture {
    sulfur_status status;
    bool cancelled;
};

static bool cancel_material_texture(void *user)
{
    return ((const struct material_texture_fixture *)user)->cancelled;
}

static sulfur_status resolve_material_texture(const char *source, const char *reference, size_t maximum,
    void *user, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)location;
    assert_string_equal(reference, "ignored.png");
    struct material_texture_fixture *texture = user;
    if (texture->status != SULFUR_STATUS_SUCCESS) {
        texture->cancelled = texture->status == SULFUR_STATUS_ALLOCATION_FAILED;
        return texture->status;
    }
    static const unsigned char image[] = "P6\n1 1\n255\n" "\xff\xff\xff";
    if (maximum < sizeof(image) - 1U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *resource = (sulfur_asset_resource){.data = image, .size = sizeof(image) - 1U};
    return SULFUR_STATUS_SUCCESS;
}

static void test_material_textures(void **state)
{
    (void)state;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    struct material_texture_fixture fixture = {.status = SULFUR_STATUS_TRANSFER_FAILED};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_material_texture, .resolve_user = &fixture};
    assert_int_equal(load(material_texture_xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const uint32_t physical = sulfur_x3d_find_def(document, "P")->id, texture = sulfur_x3d_find_def(document, "T")->id,
        traditional = sulfur_x3d_find_def(document, "M")->id, unlit = sulfur_x3d_find_def(document, "U")->id;
    uint32_t alias = UINT32_MAX;
    const sulfur_x3d_information *info = sulfur_x3d_get_information(document);
    for (uint32_t id = 0; id < info->node_count; ++id) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document, id);
        if (node->use_target == physical) {
            alias = id;
            break;
        }
    }
    assert_int_not_equal(alias, UINT32_MAX);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->mapping_fallback_count, 5);
    const char *physical_fields[] = {"baseTexture", "metallicRoughnessTexture", "emissiveTexture", "occlusionTexture",
        "normalTexture"};
    const char *mappings[] = {"uv", "", "", "secondary", ""};
    for (size_t i = 0; i < sizeof(physical_fields) / sizeof(*physical_fields); ++i) {
        const sulfur_x3d_material_texture *association = sulfur_x3d_get_material_texture(model, physical, physical_fields[i]);
        assert_non_null(association);
        assert_ptr_equal(association, sulfur_x3d_get_material_texture(model, alias, physical_fields[i]));
        assert_int_equal(association->texture_node, texture);
        assert_string_equal(association->mapping, mappings[i]);
    }
    const char *traditional_fields[] = {"diffuseTexture", "ambientTexture", "specularTexture", "shininessTexture"};
    for (size_t i = 0; i < sizeof(traditional_fields) / sizeof(*traditional_fields); ++i) {
        const sulfur_x3d_material_texture *association =
            sulfur_x3d_get_material_texture(model, traditional, traditional_fields[i]);
        assert_non_null(association);
        assert_int_equal(association->texture_node, texture);
        assert_string_equal(association->mapping, i == 0 ? "primary" : "");
    }
    const sulfur_x3d_material_texture *association = sulfur_x3d_get_material_texture(model, unlit, "emissiveTexture");
    assert_non_null(association);
    assert_int_equal(association->texture_node, UINT32_MAX);
    assert_string_equal(association->mapping, "default-uv");
    assert_null(sulfur_x3d_get_material_texture(model, UINT32_MAX, "baseTexture"));
    assert_null(sulfur_x3d_get_material_texture(model, physical, "specularTexture"));
    assert_null(sulfur_x3d_get_material_texture(model, texture, "baseTexture"));
    assert_null(sulfur_x3d_get_material_texture(model, physical, NULL));
    assert_null(sulfur_x3d_get_material_texture(NULL, physical, "baseTexture"));
    sulfur_x3d_destroy(model);
}

static void test_invalid_materials(void **state)
{
    (void)state;
    const struct { const char *xml, *field; bool old; } cases[] = {
        {"<Appearance><Material ambientIntensity='2'/></Appearance>", "ambientIntensity", false},
        {"<Appearance><Material shininess='-1'/></Appearance>", "shininess", false},
        {"<Appearance><Material diffuseColor='1 0 2'/></Appearance>", "diffuseColor", false},
        {"<Appearance><Material transparency='-1'/></Appearance>", "transparency", false},
        {"<Appearance><PhysicalMaterial metallic='1.1'/></Appearance>", "metallic", false},
        {"<Appearance><PhysicalMaterial roughness='-1'/></Appearance>", "roughness", false},
        {"<Appearance><PhysicalMaterial normalScale='-1'/></Appearance>", "normalScale", false},
        {"<Appearance><PhysicalMaterial occlusionStrength='2'/></Appearance>", "occlusionStrength", false},
        {"<Appearance><UnlitMaterial transparency='1.3'/></Appearance>", "transparency", false},
        {"<Appearance alphaMode='EXTRA'/>", "alphaMode", false},
        {"<Appearance alphaMode='MASK' alphaCutoff='-1'/>", "alphaCutoff", false},
        {"<Appearance><TwoSidedMaterial backTransparency='2'/></Appearance>", "backTransparency", false},
        {"<Appearance><Material containerField='backMaterial'/></Appearance>", "backMaterial", false},
        {"<Appearance><Material/><UnlitMaterial containerField='backMaterial'/></Appearance>", "backMaterial", false},
        {"<Appearance><TwoSidedMaterial/><TwoSidedMaterial containerField='backMaterial'/></Appearance>", "backMaterial", false},
        {"<Appearance><PhysicalMaterial><Material containerField='baseTexture'/></PhysicalMaterial></Appearance>",
            "containerField", false},
        {"<Appearance><PhysicalMaterial><ImageTexture containerField='baseTexture'/></PhysicalMaterial>"
          "<PhysicalMaterial containerField='backMaterial'/></Appearance>", "backMaterial", false},
        {"<Appearance><Material diffuseTextureMapping='first'/><Material containerField='backMaterial' "
            "diffuseTextureMapping='second'/></Appearance>", "backMaterial", false},
        {"<Appearance><PhysicalMaterial/></Appearance>", "", true},
        {"<Appearance><UnlitMaterial/></Appearance>", "", true},
        {"<Appearance alphaMode='MASK'/>", "alphaMode", true},
        {"<Appearance><Material/><Material containerField='backMaterial'/></Appearance>", "containerField", true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char xml[1500];
        snprintf(xml, sizeof(xml), "<X3D profile='Immersive' version='%s'><Scene><Shape>%s<Box/></Shape>" END,
            cases[i].old ? "3.3" : "4.0", cases[i].xml);
        sulfur_x3d_document *document;
        sulfur_x3d *model = NULL;
        sulfur_x3d_document_diagnostic diagnostic;
        sulfur_status status = load(xml, NULL, &diagnostic, &document);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_x3d_document_convert(document, &diagnostic, &model);
        assert_int_not_equal(status, SULFUR_STATUS_SUCCESS);
        assert_null(model);
        assert_string_equal(diagnostic.field, cases[i].field);
        sulfur_x3d_document_destroy(document);
    }
}

static void test_material_allocation_cleanup(void **state)
{
    (void)state;
    sulfur_x3d_document *document;
    struct material_texture_fixture texture = {0};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_material_texture, .resolve_user = &texture,
        .cancelled = cancel_material_texture, .cancel_user = &texture};
    assert_int_equal(load(material_texture_xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    texture.status = SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_x3d *unavailable = NULL;
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &unavailable), SULFUR_STATUS_ALLOCATION_FAILED);
    assert_null(unavailable);
    texture = (struct material_texture_fixture){0};
    size_t failures = 0;
    for (size_t i = 0; i < 400; ++i) {
        sulfur_x3d *model = NULL;
        remaining_allocations = i;
        inject_allocation_failure = true;
        const sulfur_status status = sulfur_x3d_document_convert(document, NULL, &model);
        inject_allocation_failure = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 1);
            sulfur_x3d_destroy(model);
            break;
        }
        assert_null(model);
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        ++failures;
    }
    assert_in_range(failures, 21, 399);
    sulfur_x3d_document_destroy(document);
}

#define X3D_RGBA_PNG "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DSAAAEiQGEsrRKOAAAAABJRU5ErkJggg=="

static void test_pixel_textures(void **state)
{
    (void)state;
    const char *images[] = {"0 0 0", "1 1 1 0x80", "1 1 2 0x80ac", "1 1 3 0xff0000",
        "2 2 4 0xff000080 0x00ff00ff 0x0000ffff 0xffff0040"};
    const uint8_t expected[][16] = {{0}, {128,128,128,255}, {128,128,128,172}, {255,0,0,255},
        {0,0,255,255, 255,255,0,64, 255,0,0,128, 0,255,0,255}};
    for (size_t i = 0; i < sizeof(images) / sizeof(*images); ++i) {
        char xml[600];
        snprintf(xml, sizeof(xml), "<X3D profile='Immersive' version='3.3'><Scene>"
            "<Shape DEF='Shape'><Appearance DEF='Surface'><PixelTexture DEF='Pixels' repeatS='false' description='Example' "
            "image='%s'/></Appearance><Box DEF='Cube'/></Shape>"
            "<Shape><Appearance USE='Surface'/><Box USE='Cube'/></Shape>" END, images[i]);
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
        const sulfur_x3d_binding shape = named_binding(document, model, "Shape");
        const sulfur_x3d_binding image = named_binding(document, model, "Pixels");
        assert_int_equal(shape.texture, image.source_node);
        assert_int_equal(shape.image, i == 0 ? UINT32_MAX : 0);
        const uint32_t occurrence = first_occurrence(asset, shape);
        assert_int_equal(asset->mesh_count, 1);
        assert_int_equal(asset->material_image_count, i != 0);
        assert_int_equal(asset->meshes[0].geometry.image_count, asset->material_image_count);
        sulfur_x3d_document_destroy(document);
        const sulfur_mesh_map *map = &asset->nodes[occurrence].appearance_texture;
        assert_int_equal(map->enabled, i != 0);
        if (i != 0) {
            assert_int_equal(map->wrap_u, SULFUR_TEXTURE_WRAP_CLAMP);
            assert_int_equal(map->wrap_v, SULFUR_TEXTURE_WRAP_REPEAT);
            assert_true(map->flip_v);
            assert_int_equal(map->replaces_color, i >= 3);
            assert_int_equal(map->replaces_alpha, i == 2 || i == 4);
            assert_ptr_equal(asset->material_images, asset->meshes[0].geometry.images);
            assert_int_equal(asset->material_images[0].has_transparency, i == 2 || i == 4);
            const uint8_t *pixels;
            assert_int_equal(sulfur_image_get_pixels(asset->material_images[0].image, &pixels), SULFUR_STATUS_SUCCESS);
            assert_memory_equal(pixels, expected[i], i == 4 ? 16 : 4);
        }
        sulfur_x3d_destroy(model);
    }
}

struct image_resolver {
    const uint8_t *png, *jpg;
    size_t png_size, jpg_size;
    unsigned attempts, releases;
};

static uint8_t *read_test_jpeg(size_t *size)
{
    FILE *file = fopen("tests/unit/format/jpeg_fixtures/rgb_scans.jpg", "rb");
    assert_non_null(file);
    assert_int_equal(fseek(file, 0, SEEK_END), 0);
    const long length = ftell(file);
    assert_true(length > 0 && length < 150000);
    rewind(file);
    uint8_t *bytes = malloc((size_t)length);
    assert_non_null(bytes);
    assert_int_equal(fread(bytes, 1, (size_t)length, file), length);
    assert_int_equal(fclose(file), 0);
    *size = (size_t)length;
    return bytes;
}

static void release_texture_fixture(const void *data, void *user)
{
    assert_non_null(data);
    ++((struct image_resolver *)user)->releases;
}

static sulfur_status resolve_texture_fixture(const char *url, size_t limit, void *user, sulfur_asset_resource *resource)
{
    static const unsigned char jpeg_error[] = {0xff,0xd8,0xff,0x00};
    static const char gif[] = "GIF89a";
    static const char *attempts[] = {"missing.png", "damaged.jpg", "unsupported.gif", "../textures/checker.png",
        "https://example.test/photo.jpg"};
    struct image_resolver *resolver = user;
    assert_true(resolver->attempts < sizeof(attempts) / sizeof(*attempts));
    assert_string_equal(url, attempts[resolver->attempts]);
    switch (resolver->attempts++) {
    case 0: return SULFUR_STATUS_TRANSFER_FAILED;
    case 1: *resource = (sulfur_asset_resource){jpeg_error, sizeof(jpeg_error), release_texture_fixture, resolver}; break;
    case 2: *resource = (sulfur_asset_resource){gif, sizeof(gif), release_texture_fixture, resolver}; break;
    case 3: *resource = (sulfur_asset_resource){resolver->png, resolver->png_size, release_texture_fixture, resolver}; break;
    case 4: *resource = (sulfur_asset_resource){resolver->jpg, resolver->jpg_size, release_texture_fixture, resolver}; break;
    }
    assert_true(resource->size < limit);
    return SULFUR_STATUS_SUCCESS;
}

static void test_image_texture_conversion(void **state)
{
    (void)state;
    const char *xml = START
        "<Shape><Appearance><ImageTexture DEF='Png' repeatT='false' "
            "url='\"missing.png\" \"damaged.jpg\" \"unsupported.gif\" \"../textures/checker.png\"'/></Appearance><Box DEF='Cube'/></Shape>"
        "<Shape><Appearance><ImageTexture USE='Png'/></Appearance><Box USE='Cube'/></Shape>"
        "<Shape><Appearance><ImageTexture DEF='Same' repeatS='false' url='\"../textures/checker.png\"'/></Appearance><Sphere/></Shape>"
        "<Shape><Appearance><ImageTexture DEF='Jpeg' url='\"https://example.test/photo.jpg\"'/></Appearance><Cone/></Shape>"
        "<Shape><Appearance><ImageTexture DEF='Inline' url='\"" X3D_RGBA_PNG "\"'/></Appearance><Box USE='Cube'/></Shape>"
        END;
    static const uint8_t png_bytes[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
        0x0c, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x10, 0xd7, 0xd9, 0x02,
        0x00, 0x01, 0x55, 0x00, 0xf8, 0x33, 0x01, 0xe6, 0x1c, 0x00, 0x00, 0x00,
        0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
    };
    struct image_resolver resolver = {.png = png_bytes, .png_size = sizeof(png_bytes)};
    uint8_t *jpeg_bytes = read_test_jpeg(&resolver.jpg_size);
    resolver.jpg = jpeg_bytes;
    const sulfur_x3d_configuration config = {.resolve = resolve_texture_fixture, .resolve_user = &resolver};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    assert_int_equal(resolver.attempts, 5);
    assert_int_equal(resolver.releases, 4);
    const uint32_t first = named_binding(document, model, "Png").image;
    assert_int_equal(named_binding(document, model, "Same").image, first);
    const uint32_t jpeg_id = named_binding(document, model, "Jpeg").image;
    const uint32_t inline_id = named_binding(document, model, "Inline").image;
    sulfur_x3d_document_destroy(document);
    free(jpeg_bytes);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->material_image_count, 3);
    assert_int_equal(asset->mesh_count, 3);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    sulfur_image_png_information png;
    sulfur_image_jpeg_information jpeg;
    assert_int_equal(sulfur_image_get_png_information(asset->material_images[first].image, &png), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_jpeg_information(asset->material_images[jpeg_id].image, &jpeg), SULFUR_STATUS_SUCCESS);
    assert_true(asset->material_images[inline_id].has_transparency);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(asset->material_images[inline_id].image, &pixels), SULFUR_STATUS_SUCCESS);
    const uint8_t expected[] = {255,0,4,128};
    assert_memory_equal(pixels, expected, 4);
    for (uint32_t i = 0; i < asset->mesh_count; ++i) {
        assert_ptr_equal(asset->meshes[i].geometry.images, asset->material_images);
    }
    sulfur_x3d_destroy(model);
}

static sulfur_status resolve_runtime_texture(const char *source,const char *reference,size_t limit,void *user,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    (void)limit;
    (void)resource;
    assert_string_equal(source,"https://example.test/models/original.x3d");
    assert_true(strcmp(reference,"missing.png") == 0 || strcmp(reference,"https://example.test/gone.png") == 0);
    ++*(unsigned *)user;
    snprintf(location->failure_reason,sizeof(location->failure_reason),"HTTP 404");
    return SULFUR_STATUS_TRANSFER_FAILED;
}

static void test_runtime_image_texture(void **state)
{
    (void)state;
    const char *xml = START
        "<Shape DEF='First'><Appearance><ImageTexture DEF='Live'/></Appearance><Box/></Shape>"
        "<Shape DEF='Copy'><Appearance><ImageTexture USE='Live'/></Appearance><Box/></Shape>"
        "<TextureBackground><ImageTexture USE='Live' containerField='frontTexture'/></TextureBackground>"
        "<Shape DEF='Other'><Appearance><ImageTexture url='&quot;" X3D_RGBA_PNG "&quot;'/></Appearance><Box/></Shape>" END;
    unsigned requests = 0;
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_runtime_texture,.resolve_user = &requests};
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node_ref node = {0,sulfur_x3d_find_def(document,"Live")->id};
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t first = first_occurrence(asset,named_binding(document,model,"First"));
    const uint32_t copy = first_occurrence(asset,named_binding(document,model,"Copy"));
    const uint32_t other = first_occurrence(asset,named_binding(document,model,"Other"));
    const sulfur_texture_resource *texture = asset->nodes[first].appearance_texture.texture;
    assert_non_null(texture);
    assert_ptr_equal(asset->nodes[copy].appearance_texture.texture,texture);
    assert_ptr_not_equal(asset->nodes[other].appearance_texture.texture,texture);
    sulfur_x3d_document_destroy(document);

    sulfur_scene_instance *instance, *independent;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&independent),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    const char *alternatives[] = {"missing.png",X3D_RGBA_PNG};
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,node,"set_url",SULFUR_X3D_MFSTRING,alternatives,2),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(requests,0);
    sulfur_x3d_inline_job *job;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,0,&job),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_inline_job_is_image(job));
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(requests,1);
    assert_null(sulfur_scene_instance_texture_image(instance,first,texture,NULL));
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,0),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);

    const sulfur_scene_texture_image *replacement = sulfur_scene_instance_texture_image(instance,first,texture,NULL);
    assert_non_null(replacement);
    assert_true(replacement->has_transparency);
    assert_ptr_equal(replacement,sulfur_scene_instance_texture_image(instance,copy,texture,NULL));
    assert_null(sulfur_scene_instance_texture_image(independent,first,texture,NULL));
    assert_null(sulfur_scene_instance_texture_image(instance,other,asset->nodes[other].appearance_texture.texture,NULL));
    sulfur_scene_environment backdrop;
    assert_int_equal(sulfur_scene_instance_background(instance,&backdrop),SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(backdrop.source->backdrop->faces[SULFUR_ENVIRONMENT_FRONT],replacement->image);

    const char *missing[] = {"https://example.test/gone.png"};
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,node,"set_url",SULFUR_X3D_MFSTRING,missing,1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,0,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,0),SULFUR_STATUS_TRANSFER_FAILED);
    sulfur_x3d_inline_job_destroy(job);
    assert_ptr_equal(replacement,sulfur_scene_instance_texture_image(instance,first,texture,NULL));

    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,node,"set_url",SULFUR_X3D_MFSTRING,alternatives+1,1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,0,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,node,"set_url",SULFUR_X3D_MFSTRING,NULL,0),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_inline_job_cancelled(job));
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,0),SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_x3d_inline_job_destroy(job);
    assert_null(sulfur_scene_instance_texture_image(instance,first,texture,NULL)->image);
    assert_int_equal(sulfur_scene_instance_background(instance,&backdrop),SULFUR_STATUS_SUCCESS);
    assert_null(backdrop.source->backdrop->faces[SULFUR_ENVIRONMENT_FRONT]);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(independent);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_texture_material_maps(void **state)
{
    (void)state;
    const char *xml = START "<Shape DEF='Physical'><Appearance>"
        "<PhysicalMaterial DEF='Pbr' normalScale='.5' occlusionStrength='.25'>"
          "<PixelTexture DEF='Shared' containerField='baseTexture' image='1 1 4 0xff604080'/>"
          "<PixelTexture USE='Shared' containerField='metallicRoughnessTexture'/>"
          "<PixelTexture USE='Shared' containerField='normalTexture'/>"
          "<PixelTexture USE='Shared' containerField='occlusionTexture'/>"
          "<PixelTexture USE='Shared' containerField='emissiveTexture'/>"
        "</PhysicalMaterial><PixelTexture DEF='Fallback' image='1 1 3 0x00ff00'/></Appearance><Sphere DEF='Model'/></Shape>"
        "<Shape DEF='Unlit'><Appearance><UnlitMaterial DEF='Light'>"
           "<PixelTexture USE='Shared' containerField='emissiveTexture'/></UnlitMaterial>"
           "<PixelTexture USE='Fallback'/></Appearance><Sphere USE='Model'/></Shape>"
        "<Shape DEF='Trad'><Appearance><Material DEF='Traditional'>"
          "<PixelTexture USE='Shared' containerField='diffuseTexture'/>"
          "<PixelTexture USE='Shared' containerField='ambientTexture'/>"
          "<PixelTexture USE='Shared' containerField='specularTexture'/>"
          "<PixelTexture USE='Shared' containerField='shininessTexture'/>"
          "<PixelTexture USE='Shared' containerField='occlusionTexture'/>"
        "</Material></Appearance><Sphere USE='Model'/></Shape>"
        "<Shape DEF='UsesFallback'><Appearance><PixelTexture USE='Fallback'/></Appearance><Sphere USE='Model'/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t shared = named_binding(document, model, "Shared").image;
    const sulfur_mesh_material *p = &asset->materials[named_binding(document, model, "Pbr").material];
    assert_int_equal(asset->material_image_count, 2);
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(p->diffuse_map.image, shared);
    assert_int_equal(p->emissive_map.image, shared);
    assert_int_equal(p->pbr.normal_map.image, shared);
    assert_int_equal(p->pbr.roughness_map.image, shared);
    assert_int_equal(p->pbr.metallic_map.image, shared);
    assert_int_equal(p->pbr.occlusion_map.image, shared);
    assert_int_equal(p->pbr.roughness_map.channel, SULFUR_TEXTURE_GREEN);
    assert_int_equal(p->pbr.metallic_map.channel, SULFUR_TEXTURE_BLUE);
    assert_int_equal(p->pbr.occlusion_map.channel, SULFUR_TEXTURE_RED);
    assert_float_equal(p->pbr.occlusion_map.value_base, .75f, 1e-6f);
    assert_float_equal(p->pbr.occlusion_map.value_gain, .25f, 1e-6f);
    assert_float_equal(p->pbr.normal_strength, .5f, 1e-6f);
    const sulfur_mesh_material *m = &asset->materials[named_binding(document, model, "Traditional").material];
    assert_int_equal(m->diffuse_map.image, shared);
    assert_int_equal(m->ambient_map.image, shared);
    assert_int_equal(m->specular_map.image, shared);
    assert_int_equal(m->shininess_map.channel, SULFUR_TEXTURE_ALPHA);
    assert_int_equal(m->shininess_map.image, shared);
    const sulfur_mesh_material *u = &asset->materials[named_binding(document, model, "Light").material];
    assert_int_equal(u->emissive_map.image, shared);
    const uint32_t physical = first_occurrence(asset, named_binding(document, model, "Physical"));
    const uint32_t unlit = first_occurrence(asset, named_binding(document, model, "Unlit"));
    const uint32_t fallback = first_occurrence(asset, named_binding(document, model, "UsesFallback"));
    assert_false(asset->nodes[physical].appearance_texture.enabled);
    assert_false(asset->nodes[unlit].appearance_texture.enabled);
    assert_true(asset->nodes[fallback].appearance_texture.enabled);
    assert_int_equal(asset->nodes[fallback].appearance_texture.image, named_binding(document, model, "Fallback").image);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_texture_diagnostics(void **state)
{
    (void)state;
    sulfur_x3d *model = convert_xml(START
        "<Shape><Appearance><ImageTexture url='\"missing.png\" \"data:image/png;base64,aW52YWxpZA==\"'/></Appearance>"
        "<Sphere/></Shape>" END);
    assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 1);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count, 0);
    assert_int_equal(info->first_unsupported.kind, SULFUR_X3D_DIAGNOSTIC_NONE);
    assert_int_equal(info->diagnostic_count, 2);
    assert_int_equal(info->diagnostics[0].kind, SULFUR_X3D_DIAGNOSTIC_IO);
    assert_int_equal(info->diagnostics[1].kind, SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING);
    assert_string_equal(info->diagnostics[0].node, "ImageTexture");
    assert_false(info->diagnostics[0].recovered);
    assert_false(info->diagnostics[1].recovered);
    sulfur_x3d_destroy(model);

    const char *prefix = START "<Shape><Appearance><PixelTexture image='4097 1 1 ";
    const char *suffix = "'/></Appearance><Box/></Shape>" END;
    char oversized[9000];
    size_t end = strlen(prefix);
    memcpy(oversized, prefix, end);
    for (size_t i = 0; i < 4097; ++i, end += 2) memcpy(oversized + end, "0 ", 2);
    memcpy(oversized + end, suffix, strlen(suffix) + 1);
    sulfur_x3d_document *document;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(oversized, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_RANGE);
    assert_null(model);
    assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_LIMIT);
    assert_string_equal(diagnostic.node, "PixelTexture");
    sulfur_x3d_document_destroy(document);
    assert_int_not_equal(load(START "<Shape><Appearance><PixelTexture image='1 1 1 0xffff'/></Appearance><Box/>"
        "</Shape>" END, NULL, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
    assert_null(document);

    assert_int_equal(load(START "<Shape DEF='Textured'><Appearance><PixelTexture repeatS='false' image='1 1 1 255'>"
        "<TextureProperties boundaryModeT='CLAMP_TO_EDGE' anisotropicDegree='4'/></PixelTexture>"
        "</Appearance><Box/></Shape>" END, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t shape = first_occurrence(asset, named_binding(document, model, "Textured"));
    const sulfur_mesh_map map = asset->nodes[shape].appearance_texture;
    assert_int_equal(map.wrap_u, SULFUR_TEXTURE_WRAP_REPEAT);
    assert_int_equal(map.wrap_v, SULFUR_TEXTURE_WRAP_CLAMP);
    info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count, 1);
    assert_string_equal(info->first_unsupported.field, "anisotropicDegree");
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);

    const char *embedded = START "<Shape><Appearance><ImageTexture url='\"" X3D_RGBA_PNG
        "\"'/></Appearance><Sphere/></Shape>" END;
    const sulfur_x3d_configuration config = {.composition.max_transfer_bytes = 16};
    assert_int_equal(load(embedded, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_scene(model)->material_image_count, 0);
    info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count, 0);
    assert_int_equal(info->first_unsupported.kind, SULFUR_X3D_DIAGNOSTIC_NONE);
    assert_int_equal(info->diagnostics[0].kind, SULFUR_X3D_DIAGNOSTIC_LIMIT);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_texture_transform_conversion(void **state)
{
    (void)state;
    const char *xml = OPEN_X3D "<head><unit category='angle' name='degree' conversionFactor='.0174532925199433'/>"
        "</head><Scene><Shape DEF='A'><Appearance DEF='Paired'>"
        "<UnlitMaterial DEF='Shared' emissiveTextureMapping='uv'><PixelTexture containerField='emissiveTexture' "
        "image='2 1 3 0xff0000 0x00ff00'/></UnlitMaterial>"
        "<TextureTransform DEF='Primary' mapping='uv' center='.5 .5' scale='2 3' rotation='90' translation='.1 -.2'/>"
        "</Appearance><QuadSet DEF='Quad'><Coordinate point='-1 -1 0 1 -1 0 1 1 0 -1 1 0'/>"
        "<TextureCoordinate mapping='uv' point='0 0 1 0 1 1 0 1'/></QuadSet></Shape>"
        "<Shape DEF='B'><Appearance><UnlitMaterial USE='Shared'/>"
        "<TextureTransform mapping='different' scale='-2 -2' translation='.25 -.5'/></Appearance><QuadSet USE='Quad'/></Shape>"
        "<Shape DEF='C'><Appearance><UnlitMaterial USE='Shared'/><TextureTransform USE='Primary'/></Appearance>"
        "<QuadSet USE='Quad'/></Shape>"
        "<Shape DEF='D'><Appearance><TextureTransform/></Appearance><QuadSet USE='Quad'/></Shape>"
        "<Shape DEF='E'><Appearance><TextureTransform scale='0 0' center='.25 .5' translation='.1 -.2'/></Appearance>"
        "<QuadSet USE='Quad'/></Shape><Shape DEF='F'><QuadSet USE='Quad'/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(asset->material_image_count, 1);
    const sulfur_x3d_binding a = named_binding(document, model, "A");
    const sulfur_x3d_binding b = named_binding(document, model, "B");
    const sulfur_x3d_binding c = named_binding(document, model, "C");
    assert_int_equal(a.material, b.material);
    assert_int_equal(a.material, c.material);
    assert_int_equal(a.texture_transform, named_binding(document, model, "Primary").source_node);
    assert_int_equal(a.texture_transform, named_binding(document, model, "Paired").texture_transform);
    assert_int_equal(a.texture_transform, c.texture_transform);
    assert_int_not_equal(a.texture_transform, b.texture_transform);
    const sulfur_texture_transform *first = asset->nodes[first_occurrence(asset, a)].appearance_texture_transform;
    const sulfur_texture_transform *second = asset->nodes[first_occurrence(asset, b)].appearance_texture_transform;
    assert_ptr_equal(first, asset->nodes[first_occurrence(asset, c)].appearance_texture_transform);
    const sulfur_texture_transform *identity = asset->nodes[first_occurrence(asset,
        named_binding(document, model, "D"))].appearance_texture_transform;
    const sulfur_texture_transform *constant = asset->nodes[first_occurrence(asset,
        named_binding(document, model, "E"))].appearance_texture_transform;
    assert_null(asset->nodes[first_occurrence(asset, named_binding(document, model, "F"))].appearance_texture_transform);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count, 0);
    assert_int_equal(info->mapping_fallback_count, 1);
    assert_string_equal(info->first_mapping_fallback.field, "emissiveTexture");
    assert_non_null(strstr(info->first_mapping_fallback.reason, "no matching transform"));
    sulfur_x3d_document_destroy(document);

    const sulfur_texture_transform *transforms[] = {first, second, identity, constant};
    const sulfur_vec2f expected[] = {{.6f,.8f}, {-1.25f,-1.5f}, {.75f,.5f}, {.35f,.3f}};
    for (size_t i = 0; i < sizeof(transforms) / sizeof(*transforms); ++i) {
        assert_non_null(transforms[i]);
        const sulfur_vec3f uv = sulfur_mat3f_mul_vec(sulfur_texture_transform_matrix(*transforms[i]),
            (sulfur_vec3f){.75f,.5f,1});
        assert_float_equal(uv.x, expected[i].x, 1e-6f);
        assert_float_equal(uv.y, expected[i].y, 1e-6f);
    }
    assert_float_equal(asset->materials[a.material].emissive_map.rotation, 0.f, 1e-6f);
    assert_float_equal(asset->materials[a.material].emissive_map.scale.x, 1.f, 1e-6f);
    const sulfur_mesh_asset *mesh = &asset->meshes[0].geometry;
    for (uint32_t i = 0; i < mesh->vertex_count; ++i) {
        assert_float_equal(mesh->texcoords[i].x, .5f * (mesh->positions[i].x + 1), 1e-6f);
        assert_float_equal(mesh->texcoords[i].y, .5f * (mesh->positions[i].y + 1), 1e-6f);
    }
    sulfur_x3d_destroy(model);
}

static void test_invalid_texture_transform(void **state)
{
    (void)state;
    const struct {
        const char *xml, *field;
        bool parse_error;
    } cases[] = {
        {START "<Shape><Appearance><TextureTransform scale='1'/></Appearance><Box/></Shape>" END, "scale", true},
        {START "<Shape><Appearance><TextureTransform rotation='NaN'/></Appearance><Box/></Shape>" END, "rotation", true},
        {START "<Shape><Appearance><TextureTransform/><TextureTransform/></Appearance><Box/></Shape>" END, "containerField", false},
        {"<X3D profile='Interchange' version='3.3'><Scene><Shape><Appearance><TextureTransform mapping='uv'/>"
            "</Appearance><Box/></Shape>" END, "mapping", false},
        {OPEN_X3D "<head><unit category='angle' name='large' conversionFactor='1e90'/></head><Scene>"
            "<Shape><Appearance><TextureTransform rotation='1'/></Appearance><Box/></Shape>" END, "rotation", false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        sulfur_x3d_document *document;
        sulfur_x3d_document_diagnostic diagnostic;
        const sulfur_status status = load(cases[i].xml, NULL, &diagnostic, &document);
        if (cases[i].parse_error) {
            assert_int_equal(status, SULFUR_STATUS_INVALID_ARGUMENT);
            assert_null(document);
        } else {
            assert_int_equal(status, SULFUR_STATUS_SUCCESS);
            sulfur_x3d *model;
            assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
            assert_null(model);
            sulfur_x3d_document_destroy(document);
        }
        assert_string_equal(diagnostic.node, "TextureTransform");
        assert_string_equal(diagnostic.field, cases[i].field);
    }
}

static void test_spatial_text_layout(void **state)
{
    (void)state;
#ifdef _WIN32
    char font_path[MAX_PATH];
    const UINT length = GetWindowsDirectoryA(font_path, sizeof(font_path));
    assert_true(length > 0 && length < sizeof(font_path));
    assert_int_equal(strcat_s(font_path, sizeof(font_path), "/Fonts/georgia.ttf"), 0);
#else
    const char *font_path = getenv("SULFUR_TEST_DEJAVU_SERIF");
    assert_non_null(font_path);
#endif
    FILE *file = fopen(font_path, "rb");
    assert_non_null(file);
    assert_int_equal(fseek(file, 0, SEEK_END), 0);
    const long size = ftell(file);
    assert_true(size > 0 && size < 1024 * 1024);
    rewind(file);
    uint8_t *bytes = malloc((size_t)size);
    assert_non_null(bytes);
    assert_int_equal(fread(bytes, 1, (size_t)size, file), size);
    assert_int_equal(fclose(file), 0);
    sulfur_font *font;
    assert_int_equal(sulfur_font_create(bytes, (size_t)size, &font), SULFUR_STATUS_SUCCESS);
    free(bytes);
    sulfur_contour_f64 *contours;
    size_t count;
    assert_int_equal(sulfur_font_text_contours(font, "O", 0, 0, 1, &contours, &count, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 2);
    sulfur_contours_free_f64(contours, count);
    const char *lines[] = {"O", "", "O"};
    const double lengths[] = {4,0,2};
    sulfur_spatial_text_options options = sulfur_spatial_text_options_default();
    options.size = 2;
    options.spacing = 1.5f;
    options.major = SULFUR_TEXT_MIDDLE;
    options.max_extent = 2;
    sulfur_spatial_text text;
    assert_int_equal(sulfur_spatial_text_build(font, lines, 3, lengths, 3, &options, NULL, &text), SULFUR_STATUS_SUCCESS);
    assert_non_null(text.mesh);
    assert_int_equal(text.line_count, 3);
    assert_float_equal(text.lines[0].min.x, -1, 1e-6f);
    assert_float_equal(text.lines[0].max.x, 1, 1e-6f);
    assert_float_equal(text.lines[1].min.y, -3, 1e-6f);
    assert_float_equal(text.lines[2].max.x, .5f, 1e-6f);
    assert_float_equal(text.lines[0].max.y - text.lines[2].max.y, 6, 1e-6f);
    const sulfur_mesh_asset *mesh = sulfur_mesh_view(text.mesh);
    assert_true(mesh->bounds.radius > 0 && mesh->sections[0].double_sided);
    for (uint32_t i = 0; i < mesh->vertex_count; ++i) {
        assert_float_equal(mesh->positions[i].z, 0, 1e-6f);
        assert_float_equal(mesh->normals[i].z, 1, 1e-6f);
        assert_float_equal(mesh->texcoords[i].x, mesh->positions[i].x / 2, 1e-6f);
        assert_float_equal(mesh->texcoords[i].y, mesh->positions[i].y / 2, 1e-6f);
    }
    sulfur_spatial_text_destroy(&text);
    options.horizontal = false;
    options.left_to_right = false;
    options.top_to_bottom = false;
    options.major = SULFUR_TEXT_END;
    options.minor = SULFUR_TEXT_FIRST;
    options.solid = true;
    assert_int_equal(sulfur_spatial_text_build(font, lines, 3, lengths, 3, &options, NULL, &text), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_mesh_view(text.mesh)->sections[0].single_sided);
    assert_float_equal(text.lines[0].max.x, 0, 1e-6f);
    assert_float_equal(text.lines[2].max.x, -6, 1e-6f);
    assert_float_equal(text.lines[0].min.y, -2, 1e-6f);
    assert_float_equal(text.lines[0].max.y, 0, 1e-6f);
    sulfur_spatial_text_destroy(&text);
    options = sulfur_spatial_text_options_default();
    options.minor = SULFUR_TEXT_END;
    options.spacing = 0;
    const char *last_line[] = {"g", "I"};
    assert_int_equal(sulfur_spatial_text_build(font, last_line, 2, NULL, 0, &options, NULL, &text), SULFUR_STATUS_SUCCESS);
    assert_float_equal(text.lines[1].min.y, 0, 1e-6f);
    assert_true(text.lines[0].min.y < 0);
    sulfur_spatial_text_destroy(&text);
    const sulfur_mesh_limits limits = {.max_indices = 3};
    assert_int_equal(sulfur_spatial_text_build(font, lines, 1, NULL, 0, NULL, &limits, &text), SULFUR_STATUS_INVALID_RANGE);
    assert_null(text.mesh);
    const char *paragraph[] = {
        "Round letters, accents and punctuation:",
        "A cup of coffee with a slice of cherry pie.",
        "",
        "Caf\xc3\xa9, coop, book, brook, bowl, and spoon.",
        "A curious goose crossed the grassy road.",
        "The \"quoted passage\" carries three words.",
        "A second page has more than one paragraph.",
        "This line closes the geometry test.",
    };
    const sulfur_mesh_limits paragraph_limits = {
        .max_indices = 262144, .max_retained_bytes = 16U << 20, .max_temporary_bytes = 64U << 20,
    };
    assert_int_equal(sulfur_spatial_text_build(font, paragraph, sizeof(paragraph) / sizeof(paragraph[0]),
        NULL, 0, NULL, &paragraph_limits, &text), SULFUR_STATUS_SUCCESS);
    assert_int_equal(text.missing_glyphs, 0);
    assert_non_null(text.mesh);
    assert_true(sulfur_mesh_view(text.mesh)->index_count > 300);
    sulfur_spatial_text_destroy(&text);
    sulfur_font_destroy(font);

    sulfur_font_cache *cache;
    assert_int_equal(sulfur_font_cache_create(&cache), SULFUR_STATUS_SUCCESS);
    const char *fallback[] = {"NoSuchSulfurFont", "SERIF"};
    sulfur_font *first, *second, *bold, *sans, *mono;
    assert_int_equal(sulfur_font_cache_resolve(cache, fallback, 2, SULFUR_FONT_PLAIN, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_font_cache_resolve(cache, NULL, 0, SULFUR_FONT_PLAIN, &second), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(first, second);
    assert_int_equal(sulfur_font_cache_resolve(cache, NULL, 0, SULFUR_FONT_BOLD, &bold), SULFUR_STATUS_SUCCESS);
    assert_ptr_not_equal(first, bold);
    const char *sans_family[] = {"SANS"}, *mono_family[] = {"TYPEWRITER"};
    assert_int_equal(sulfur_font_cache_resolve(cache, sans_family, 1, SULFUR_FONT_ITALIC, &sans), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_font_cache_resolve(cache, mono_family, 1, SULFUR_FONT_BOLD_ITALIC, &mono), SULFUR_STATUS_SUCCESS);
    assert_ptr_not_equal(sans, mono);
    sulfur_font_cache_destroy(cache);
}

static void test_x3d_text_conversion(void **state)
{
    (void)state;
    const char xml[] = START "<Shape DEF='First'><Appearance><Material/></Appearance><Text DEF='Label' solid='true' "
        "string='\"A B\" \"\" \"&amp; &apos; Π \\\"\"' length='3 0 2' maxExtent='2'>"
        "<FontStyle DEF='Style' language='en' size='2' spacing='.8' justify='\"END\" \"FIRST\"'/>"
        "</Text></Shape><Shape DEF='Alias'><Text USE='Label'/></Shape>"
        "<Shape><Text DEF='Other' string='\"Other\"'><FontStyle USE='Style'/></Text></Shape>"
        "<Shape><Text DEF='Empty'/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_binding label = named_binding(document, model, "Label");
    assert_int_equal(label.mesh, named_binding(document, model, "Alias").mesh);
    const uint32_t style = named_binding(document, model, "Style").source_node;
    assert_int_equal(label.font_style, style);
    assert_int_equal(named_binding(document, model, "Other").font_style, style);
    const sulfur_spatial_text *text = sulfur_x3d_get_text(model, label.source_node);
    assert_non_null(text);
    assert_int_equal(text->line_count, 3);
    assert_float_equal(text->lines[0].min.x, -2, 1e-6f);
    assert_float_equal(text->lines[0].max.x, 0, 1e-6f);
    const sulfur_spatial_text *empty = sulfur_x3d_get_text(model, named_binding(document, model,"Empty").source_node);
    assert_non_null(empty);
    assert_null(empty->mesh);
    sulfur_x3d_document_destroy(document);
    assert_string_equal(sulfur_x3d_get_font_language(model, style), "en");
    assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 2);
    assert_true(sulfur_mesh_view(text->mesh)->sections[0].single_sided);
    sulfur_x3d_destroy(model);

    const char *const invalid[] = {
        START "<Shape><Text length='-1'/></Shape>" END,
        START "<Shape><Text maxExtent='-1'/></Shape>" END,
        START "<Shape><Text><FontStyle size='0'/></Text></Shape>" END,
        START "<Shape><Text><FontStyle spacing='-1'/></Text></Shape>" END,
        START "<Shape><Text><FontStyle justify='\"WRONG\"'/></Text></Shape>" END,
        START "<Shape><Text><FontStyle/><FontStyle/></Text></Shape>" END,
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        sulfur_x3d_document_diagnostic diagnostic;
        assert_int_equal(load(invalid[i], NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_FIELD);
        assert_null(model);
        sulfur_x3d_document_destroy(document);
    }
}

static void test_authored_lights(void **state)
{
    (void)state;
    const char xml[] = OPEN_X3D
        "<head><unit category='length' name='centimeter' conversionFactor='.01'/>"
        "<unit category='angle' name='degree' conversionFactor='.017453292519943295'/></head><Scene>"
        "<NavigationInfo headlight='false'/><DirectionalLight DEF='Sun'/>"
        "<Transform DEF='Left' translation='1000000000000 0 0' scale='2 2 2'><Group DEF='Room'>"
        "<Shape DEF='Before' castShadow='false'><Box DEF='SharedBox'/></Shape>"
        "<PointLight DEF='Lamp' color='.8 .5 .2' intensity='3' ambientIntensity='.4' location='1 2 3' "
        "radius='4' attenuation='1 .5 .25' global='false' shadows='true' shadowIntensity='.25'/>"
        "<Group><Shape DEF='After'><Box USE='SharedBox'/></Shape></Group></Group></Transform>"
        "<Transform DEF='Right' translation='4 0 0'><Group USE='Room'/></Transform>"
        "<PointLight DEF='DefaultPoint'/><SpotLight DEF='DefaultSpot'/><PointLight DEF='Zero' radius='0'/>"
        "<SpotLight DEF='Spot' on='false' beamWidth='70' cutOffAngle='60' direction='0 0 -4'/>"
        "<PointLight USE='Lamp'/><Shape DEF='Outside'><Box USE='SharedBox'/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_float_equal(asset->unit_meters, .01, 1e-12);
    assert_int_equal(asset->light_count, 6);
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    const sulfur_x3d_binding lamp = named_binding(document, model, "Lamp");
    const sulfur_x3d_binding before = named_binding(document, model, "Before");
    const sulfur_x3d_binding after = named_binding(document, model, "After");
    const sulfur_x3d_binding outside = named_binding(document, model, "Outside");
    const sulfur_x3d_binding sun = named_binding(document, model, "Sun");
    const sulfur_scene_light *directional = &asset->lights[sun.light];
    const sulfur_scene_light *point = &asset->lights[named_binding(document, model, "DefaultPoint").light];
    const sulfur_scene_light *spot = &asset->lights[named_binding(document, model, "DefaultSpot").light];
    const sulfur_scene_light *zero = &asset->lights[named_binding(document, model, "Zero").light];
    const sulfur_scene_light *hard_spot = &asset->lights[named_binding(document, model, "Spot").light];
    const sulfur_scene_light *authored = &asset->lights[lamp.light];
    assert_int_equal(directional->scope, SULFUR_SCENE_LIGHT_PARENT_SUBTREE);
    assert_int_equal(directional->profile.physical_material_unit, SULFUR_LIGHT_INTENSITY_LUX);
    assert_float_equal(directional->direction.z, -1, 1e-6f);
    assert_true(directional->enabled);
    assert_false(directional->shadow.requested);
    assert_float_equal(directional->shadow.intensity, 1, 1e-6f);
    assert_int_equal(point->scope, SULFUR_SCENE_LIGHT_GLOBAL);
    assert_int_equal(spot->scope, SULFUR_SCENE_LIGHT_GLOBAL);
    assert_float_equal(point->position.x, 0, 1e-6f);
    assert_float_equal(point->range, 100, 1e-6f);
    assert_float_equal(point->profile.coefficients.x, 1, 1e-6f);
    assert_float_equal(point->profile.coefficients.y, 0, 1e-6f);
    assert_float_equal(spot->inner_cone, SULFUR_MATH_PI_F32 * 3.f / 16.f, 1e-6f);
    assert_float_equal(spot->outer_cone, SULFUR_MATH_PI_F32 * .5f, 1e-6f);
    assert_int_equal(spot->profile.falloff, SULFUR_SPOT_LINEAR_ANGLE);
    assert_true(zero->range_limited);
    assert_float_equal(zero->range, 0, 1e-6f);
    assert_false(hard_spot->enabled);
    assert_float_equal(hard_spot->direction.z, -1, 1e-6f);
    assert_float_equal(hard_spot->inner_cone, SULFUR_MATH_PI_F32 / 3.f, 1e-6f);
    assert_float_equal(hard_spot->inner_cone, hard_spot->outer_cone, 1e-6f);
    assert_int_equal(authored->profile.ambient_mode, SULFUR_LIGHT_AMBIENT_INDEPENDENT);
    assert_int_equal(authored->profile.color_encoding, SULFUR_COLOR_LINEAR);
    assert_int_equal(authored->profile.attenuation, SULFUR_LIGHT_POLYNOMIAL);
    assert_int_equal(authored->profile.physical_material_unit, SULFUR_LIGHT_INTENSITY_CANDELA);
    assert_float_equal(authored->profile.ambient, .4, 1e-6f);
    assert_float_equal(authored->profile.coefficients.z, .25, 1e-6f);
    assert_float_equal(authored->color.x, .8, 1e-6f);
    assert_float_equal(authored->intensity, 3, 1e-6f);
    assert_float_equal(authored->range, 4, 1e-6f);
    assert_true(authored->shadow.requested);
    assert_float_equal(authored->shadow.intensity, .25, 1e-6f);
    assert_float_equal(authored->attenuation_unit_meters, .01, 1e-12);
    for (uint32_t i = 0; i < sulfur_x3d_get_information(document)->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document, i);
        if (node->use != NULL && strcmp(node->use, "Lamp") == 0) {
            sulfur_x3d_binding alias;
            assert_int_equal(sulfur_x3d_get_binding(model, i, &alias), SULFUR_STATUS_SUCCESS);
            assert_int_equal(alias.source_node, lamp.source_node);
            assert_int_equal(alias.light, lamp.light);
        }
    }
    sulfur_x3d_document_destroy(document);
    assert_string_equal(authored->name, "Lamp");
    sulfur_scene_instance *instance, *other;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &other), SULFUR_STATUS_SUCCESS);
    const uint32_t outer_shape = first_occurrence(asset, outside);
    const sulfur_scene_light *resolved;
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, first_occurrence(asset, sun), outer_shape, &resolved),
        SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(resolved, directional);
    size_t occurrences = 0;
    for (uint32_t id = first_occurrence(asset, lamp); id != UINT32_MAX;
         id = sulfur_scene_next_occurrence(asset, lamp.definition, id)) {
        ++occurrences;
        const uint32_t parent = asset->nodes[id].parent;
        assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, id, outer_shape, &resolved), SULFUR_STATUS_SUCCESS);
        if (parent == UINT32_MAX) assert_ptr_equal(resolved, authored);
        else assert_null(resolved);
        if (parent == UINT32_MAX) continue;
        for (uint32_t child = first_occurrence(asset, after); child != UINT32_MAX;
             child = sulfur_scene_next_occurrence(asset, after.definition, child)) {
            assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, id, child, &resolved), SULFUR_STATUS_SUCCESS);
            if (asset->nodes[asset->nodes[child].parent].parent == parent) assert_ptr_equal(resolved, authored);
            else assert_null(resolved);
        }
        for (uint32_t child = first_occurrence(asset, before); child != UINT32_MAX;
             child = sulfur_scene_next_occurrence(asset, before.definition, child)) {
            assert_int_equal(sulfur_scene_instance_get_occurrence_light(instance, id, child, &resolved), SULFUR_STATUS_SUCCESS);
            if (asset->nodes[child].parent == parent) assert_ptr_equal(resolved, authored);
            else assert_null(resolved);
        }
    }
    assert_int_equal(occurrences, 3);
    const uint64_t revision = sulfur_scene_instance_lighting_revision(instance);
    sulfur_scene_light edit = *authored;
    edit.intensity = 5;
    assert_int_equal(sulfur_scene_instance_set_light(instance, lamp.light, &edit), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_instance_lighting_revision(instance) > revision);
    const uint32_t first = first_occurrence(asset, lamp);
    const uint32_t second = sulfur_scene_next_occurrence(asset, lamp.definition, first);
    edit.intensity = 7;
    assert_int_equal(sulfur_scene_instance_set_occurrence_light(instance, first, &edit), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light_description(instance, first, &resolved), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved->intensity, 7, 1e-6f);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light_description(instance, second, &resolved), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved->intensity, 5, 1e-6f);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light_description(other, second, &resolved), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved->intensity, 3, 1e-6f);
    bool casts;
    const uint32_t before_id = first_occurrence(asset, before);
    assert_int_equal(sulfur_scene_instance_get_cast_shadow(instance, before_id, &casts), SULFUR_STATUS_SUCCESS);
    assert_false(casts);
    assert_int_equal(sulfur_scene_instance_get_cast_shadow(instance, first_occurrence(asset, after), &casts), SULFUR_STATUS_SUCCESS);
    assert_true(casts);
    assert_int_equal(sulfur_scene_instance_set_cast_shadow(instance, before_id, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_cast_shadow(instance, before_id, &casts), SULFUR_STATUS_SUCCESS);
    assert_true(casts);
    assert_int_equal(sulfur_scene_instance_get_cast_shadow(other, before_id, &casts), SULFUR_STATUS_SUCCESS);
    assert_false(casts);
    sulfur_scene_instance_destroy(other);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_archive_content_recovery(void **state)
{
    (void)state;
    const sulfur_x3d_configuration config = {.recover_malformed_assets = true};
    const char lights[] = START "<SpotLight DEF='Placeholder' direction='0 0 0'/>"
        "<Shape><LineSet vertexCount='2'><Coordinate point='0 0 0 1 0 0'/></LineSet></Shape>"
        "<Shape><LineSet vertexCount='2'><Coordinate point='0 0 0 0 0 0'/></LineSet></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d_document_diagnostic diagnostic = {0};
    sulfur_x3d *model;
    assert_int_equal(load(lights, &config, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    for (size_t i = 0; i < info->diagnostic_count; ++i) {
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "zero-length light direction"), NULL);
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "nonzero segments"), NULL);
    }
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_float_equal(asset->lights[0].direction.x, 0, 1e-6f);
    assert_float_equal(asset->lights[0].direction.y, 0, 1e-6f);
    assert_float_equal(asset->lights[0].direction.z, -1, 1e-6f);
    assert_int_equal(asset->mesh_count, 1);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);

    const char hanim[] =
        "<X3D profile='Immersive' version='4.1'><Scene>"
        "<HAnimHumanoid DEF='Human' name='figure' version='4.1'>"
        "<HAnimJoint DEF='Root' containerField='skeleton' name='humanoid_root'>"
        "<HAnimSite DEF='Tip' name='tip'>"
        "<Coordinate DEF='Pts' point='0 0 0 1 0 0 0 1 0'/>"
        "<HAnimDisplacer DEF='Move' coordIndex='0' displacements='0 1 0' name='move'/>"
        "</HAnimSite></HAnimJoint>"
        "<HAnimDisplacer DEF='Skull' coordIndex='0' displacements='0 0.1 0' name='skull'/>"
        "</HAnimHumanoid>"
        "<HAnimJoint DEF='Figure_l_talocrural' name='l_talocrural'/>"
        "<OrientationInterpolator DEF='Spin' key='0 1' keyValue='0 1 0 0 0 1 0 1'/>"
        "<ROUTE fromNode='Spin' fromField='value_changed' toNode='Figure_l_ankle' toField='set_rotation'/>"
        "</Scene></X3D>";
    assert_int_equal(load(hanim, &config, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
    const sulfur_status converted = sulfur_x3d_document_convert(document, &diagnostic, &model);
    if (converted != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "HAnim recovery %s: %s\n", diagnostic.field, diagnostic.reason);
    }
    assert_int_equal(converted, SULFUR_STATUS_SUCCESS);
    info = sulfur_x3d_get_scene_information(model);
    for (size_t i = 0; i < info->diagnostic_count; ++i) {
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "Unsupported grouping child"), NULL);
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "Unsupported HAnimHumanoid child"), NULL);
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "ROUTE DEF is missing"), NULL);
    }
    assert_int_equal(sulfur_x3d_route_count(model), 1);
    const sulfur_x3d_route_information *route = sulfur_x3d_get_route(model, 0);
    assert_int_equal(route->status, SULFUR_X3D_ROUTE_ACTIVE);
    assert_string_equal(route->to_node, "Figure_l_ankle");
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_authored_light_versions(void **state)
{
    (void)state;
    for (unsigned minor = 0; minor < 4; ++minor) {
        char xml[160];
        snprintf(xml, sizeof(xml), "<X3D profile='Immersive' version='3.%u'><Scene>"
            "<SpotLight/><PointLight/><DirectionalLight/><NavigationInfo headlight='false'/>" END, minor);
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
        assert_int_equal(asset->light_count, 3);
        assert_float_equal(asset->lights[0].inner_cone, SULFUR_MATH_PI_F32 / 4.f, 1e-6f);
        assert_float_equal(asset->lights[0].outer_cone, SULFUR_MATH_PI_F32 / 2.f, 1e-6f);
        assert_int_equal(asset->lights[0].scope, SULFUR_SCENE_LIGHT_GLOBAL);
        assert_int_equal(asset->lights[1].scope, SULFUR_SCENE_LIGHT_GLOBAL);
        assert_int_equal(asset->lights[2].scope, SULFUR_SCENE_LIGHT_PARENT_SUBTREE);
        sulfur_x3d_destroy(model);
        sulfur_x3d_document_destroy(document);
    }
    const struct { const char *version, *body, *field; } invalid[] = {
        {"3.3", "<PointLight intensity='1.01'/>", "intensity"},
        {"3.0", "<SpotLight global='true'/>", "global"},
        {"3.3", "<DirectionalLight shadows='false'/>", "shadows"},
        {"3.3", "<PointLight shadowIntensity='.5'/>", "shadowIntensity"},
        {"3.2", "<Shape castShadow='false'><Box/></Shape>", "castShadow"},
        {"4.0", "<PointLight intensity='-1'/>", "intensity"},
        {"4.0", "<DirectionalLight ambientIntensity='1.5'/>", "ambientIntensity"},
        {"4.0", "<DirectionalLight direction='0 0 0'/>", "direction"},
        {"4.0", "<SpotLight direction='0 0 0'/>", "direction"},
        {"4.0", "<SpotLight cutOffAngle='-1'/>", "cutOffAngle"},
        {"4.0", "<SpotLight beamWidth='2'/>", "beamWidth"},
        {"4.0", "<PointLight radius='-.5'/>", "radius"},
        {"4.0", "<SpotLight attenuation='0 -1 0'/>", "attenuation"},
        {"4.0", "<PointLight shadowIntensity='2'/>", "shadowIntensity"},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char xml[200];
        snprintf(xml, sizeof(xml), "<X3D profile='Immersive' version='%s'><Scene>%s" END,
            invalid[i].version, invalid[i].body);
        sulfur_x3d_document *document;
        sulfur_x3d_document_diagnostic diagnostic;
        sulfur_x3d *model;
        assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_int_equal(diagnostic.kind, SULFUR_X3D_DIAGNOSTIC_FIELD);
        assert_string_equal(diagnostic.field, invalid[i].field);
        assert_null(model);
        sulfur_x3d_document_destroy(document);
    }
}

#undef X3D_RGBA_PNG

static sulfur_status resolve_elevation_inline(const char *source, const char *reference, size_t max_bytes,
    void *user, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)user;
    static const char xml[] = START "<Shape><ElevationGrid xDimension='2' zDimension='2' "
        "xSpacing='2' zSpacing='3' height='0 -1 0 1'/></Shape>" END;
    if (strcmp(reference, "terrain.x3d") != 0 || sizeof(xml) - 1 > max_bytes) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    *resource = (sulfur_asset_resource){.data = xml, .size = sizeof(xml) - 1};
    *location = (sulfur_asset_location){.resolved = "https://example.test/models/terrain.x3d"};
    return SULFUR_STATUS_SUCCESS;
}

static void test_elevation_inline(void **state)
{
    (void)state;
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_elevation_inline};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(START "<Transform translation='4 5 6' scale='2 2 2'>"
        "<Inline url='&quot;terrain.x3d&quot;'/></Transform>" END, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->document_count, 2);
    sulfur_scene_instance *instance;
    sulfur_aabbd bounds;
    bool found;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance, &bounds, &found), SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(bounds.min.y, 3, 1e-6);
    assert_float_equal(bounds.max.x, 8, 1e-6);
    assert_float_equal(bounds.max.z, 12, 1e-6);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_elevation_grid(void **state)
{
    (void)state;
    const char xml[] = START "<Shape DEF='Plain'><ElevationGrid DEF='Grid' xDimension='3' zDimension='2' "
        "xSpacing='2' zSpacing='3' height='0 1 2 -1 0 1' creaseAngle='3.14'/></Shape>"
        "<Transform translation='10 3 5' scale='-2 1 3'><Shape DEF='Reuse'><Appearance>"
        "<PhysicalMaterial baseColor='0 1 0'/></Appearance><ElevationGrid USE='Grid'/></Shape></Transform>"
        "<Shape><ElevationGrid DEF='CellGrid' xDimension='3' zDimension='2' height='0 1 2 -1 0 2' "
        "ccw='false' solid='false' colorPerVertex='false' normalPerVertex='false'>"
        "<ColorRGBA DEF='Cells' color='1 0 0 .5 0 1 0 1 0 0 1 1'/>"
        "<Normal DEF='Planes' vector='0 2 0 0 0 3'/>"
        "<TextureCoordinate DEF='UV' point='0 1 .5 1 1 1 0 0 .5 0 1 0'/></ElevationGrid></Shape>"
        "<Shape><ElevationGrid DEF='VertexGrid' xDimension='3' zDimension='2' height='0 1 2 -1 0 2'>"
        "<Color color='1 0 0  0 1 0  0 0 1  1 1 0  0 1 1  1 0 1'/>"
        "<Normal vector='0 1 0  0 1 0  0 0 1  0 1 0  0 1 0  0 1 0'/></ElevationGrid></Shape>"
        "<Shape><ElevationGrid DEF='Empty'/></Shape><Shape><ElevationGrid xDimension='1' zDimension='3'/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    const uint32_t grid = sulfur_x3d_find_def(document, "Grid")->id;
    const uint32_t cell_grid = sulfur_x3d_find_def(document, "CellGrid")->id;
    const uint32_t vertex_grid = sulfur_x3d_find_def(document, "VertexGrid")->id;
    const uint32_t empty = sulfur_x3d_find_def(document, "Empty")->id;
    const uint32_t color = sulfur_x3d_find_def(document, "Cells")->id;
    const uint32_t normal = sulfur_x3d_find_def(document, "Planes")->id;
    const uint32_t uv = sulfur_x3d_find_def(document, "UV")->id;
    const uint32_t reuse = sulfur_x3d_find_def(document, "Reuse")->id;
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);

    const sulfur_scene_asset *scene = sulfur_x3d_get_scene(model);
    assert_int_equal(scene->mesh_count, 3);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(model, reuse, &binding), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_binding grid_binding;
    assert_int_equal(sulfur_x3d_get_binding(model, grid, &grid_binding), SULFUR_STATUS_SUCCESS);
    assert_int_equal(binding.mesh, grid_binding.mesh);
    assert_null(sulfur_x3d_get_explicit_mesh(model, empty));
    const sulfur_mesh *mesh = sulfur_x3d_get_explicit_mesh(model, grid);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    sulfur_mesh_mappings map;
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &map), SULFUR_STATUS_SUCCESS);
    assert_int_equal(asset->vertex_count, 6);
    assert_int_equal(asset->index_count, 12);
    assert_true(asset->sections[0].single_sided);
    const sulfur_vec3f positions[] = {{0,0,0},{2,1,0},{4,2,0},{0,-1,3},{2,0,3},{4,1,3}};
    for (uint32_t i = 0; i < asset->vertex_count; ++i) {
        const uint32_t source = map.attribute_origins[i].position;
        assert_true(source < 6);
        assert_memory_equal(&asset->positions[i], &positions[source], sizeof(positions[source]));
        assert_float_equal(asset->texcoords[i].x, (source % 3) * .5, 1e-6);
        assert_float_equal(asset->texcoords[i].y, source < 3 ? 0 : 1, 1e-6);
        assert_true(asset->normals[i].y > 0);
    }
    assert_float_equal(asset->bounds.box.min.y, -1, 1e-6);
    assert_float_equal(asset->bounds.box.max.x, 4, 1e-6);
    assert_float_equal(asset->bounds.box.max.y, 2, 1e-6);
    assert_float_equal(asset->bounds.box.max.z, 3, 1e-6);

    mesh = sulfur_x3d_get_explicit_mesh(model, cell_grid);
    asset = sulfur_mesh_view(mesh);
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &map), SULFUR_STATUS_SUCCESS);
    assert_true(asset->sections[0].double_sided);
    assert_true(asset->sections[0].vertex_alpha_replaces_opacity);
    assert_int_equal(sulfur_x3d_get_binding(model, cell_grid, &binding), SULFUR_STATUS_SUCCESS);
    assert_int_equal(binding.color, color);
    assert_int_equal(binding.normal, normal);
    assert_int_equal(binding.texcoord, uv);
    for (uint32_t i = 0; i < asset->index_count; ++i) {
        const uint32_t cell = i / 6, vertex = asset->indices[i];
        const uint32_t source = map.attribute_origins[vertex].position;
        assert_int_equal(map.corners[i].face, cell);
        assert_int_equal(map.attribute_origins[vertex].color, cell);
        assert_int_equal(map.attribute_origins[vertex].normal, cell);
        assert_float_equal(asset->colors[vertex].x, cell == 0 ? 1 : 0, 1e-6);
        assert_float_equal(asset->colors[vertex].w, cell == 0 ? .5 : 1, 1e-6);
        assert_float_equal(asset->normals[vertex].y, cell == 0 ? 1 : 0, 1e-6);
        assert_float_equal(asset->normals[vertex].z, cell == 0 ? 0 : 1, 1e-6);
        assert_float_equal(asset->texcoords[vertex].y, source < 3 ? 1 : 0, 1e-6);
    }
    sulfur_vec3f winding;
    const sulfur_vec3f triangle[] = {asset->positions[asset->indices[0]], asset->positions[asset->indices[1]],
        asset->positions[asset->indices[2]]};
    assert_int_equal(sulfur_face_normal_f32(triangle, 3, &winding), SULFUR_STATUS_SUCCESS);
    assert_true(winding.y < 0);

    mesh = sulfur_x3d_get_explicit_mesh(model, vertex_grid);
    asset = sulfur_mesh_view(mesh);
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &map), SULFUR_STATUS_SUCCESS);
    assert_false(asset->sections[0].vertex_alpha_replaces_opacity);
    for (uint32_t i = 0; i < asset->vertex_count; ++i) {
        assert_int_equal(map.attribute_origins[i].color, map.attribute_origins[i].position);
        assert_int_equal(map.attribute_origins[i].normal, map.attribute_origins[i].position);
        assert_float_equal(asset->normals[i].z, map.attribute_origins[i].position == 2 ? 1 : 0, 1e-6);
    }

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(scene, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, reuse, &binding), SULFUR_STATUS_SUCCESS);
    sulfur_aabbd bounds;
    assert_int_equal(sulfur_scene_instance_get_bounds(instance,
        sulfur_scene_next_occurrence(scene, binding.definition, UINT32_MAX), &bounds), SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds.min.x, 2, 1e-6);
    assert_float_equal(bounds.min.y, 2, 1e-6);
    assert_float_equal(bounds.max.z, 14, 1e-6);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_invalid_elevation_grids(void **state)
{
    (void)state;
    const struct { const char *fields, *children, *invalid; } cases[] = {
        {"xDimension='-1'", "", "xDimension"},
        {"xDimension='2' zDimension='2' xSpacing='0'", "", "xSpacing"},
        {"xDimension='2' zDimension='2' zSpacing='-1'", "", "zSpacing"},
        {"xDimension='2' zDimension='2' height='0 0 0 0' creaseAngle='-1'", "", "creaseAngle"},
        {"xDimension='2' zDimension='2'", "", "height"},
        {"xDimension='2' zDimension='2' height='0 0 0 0 0'", "", "height"},
        {"xDimension='2' zDimension='2' height='0 0 0 0'", "<Normal vector='0 1 0'/>", "normal"},
        {"xDimension='2' zDimension='2' height='0 0 0 0'", "<Color/>", "color"},
        {"xDimension='2' zDimension='2' height='0 0 0 0'", "<TextureCoordinate point='0 0'/>", "texCoord"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char xml[512];
        snprintf(xml, sizeof(xml), START "<Shape><ElevationGrid %s>%s</ElevationGrid></Shape>" END,
            cases[i].fields, cases[i].children);
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        sulfur_x3d_document_diagnostic diagnostic;
        assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(model);
        assert_string_equal(diagnostic.field, cases[i].invalid);
        sulfur_x3d_document_destroy(document);
    }
    const sulfur_x3d_configuration options = {.composition.max_geometry_bytes = 64};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(START "<Shape><ElevationGrid xDimension='2' zDimension='2' height='0 0 0 0'/></Shape>" END,
        &options, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_INVALID_RANGE);
    assert_null(model);
    sulfur_x3d_document_destroy(document);
}

static void test_extrusion_conversion(void **state)
{
    (void)state;
    const char xml[] = OPEN_X3D "<head><unit category='angle' name='degree' conversionFactor='.017453292519943295'/></head><Scene>"
        "<Shape DEF='Default'><Appearance><Material DEF='Front' diffuseColor='1 0 0'/>"
        "<Material containerField='backMaterial' diffuseColor='0 1 0'/></Appearance><Extrusion DEF='Shared' solid='false'/></Shape>"
        "<Transform translation='5 0 0'><Shape DEF='Reuse'><Appearance><UnlitMaterial emissiveColor='0 1 1'/></Appearance>"
        "<Extrusion USE='Shared'/></Shape></Transform>"
        "<Shape DEF='Wide'><Extrusion scale='2 1' orientation='0 1 0 90' beginCap='false' endCap='false'/></Shape>"
        "<Shape DEF='Full'><Extrusion spine='0 0 0 0 2 0' scale='2 1, 1 3, -1 -2' "
        "orientation='0 1 0 0, 0 1 0 90, 0 0 0 90' ccw='false'/></Shape>"
        "<Shape DEF='Far'><Extrusion spine='1000000000 0 0 1000000000 1 0'/></Shape>"
        "<Shape><Extrusion crossSection=''/></Shape><Shape><Extrusion spine='0 0 0 0 0 0'/></Shape>" END;
    sulfur_x3d_document *document = NULL;
    sulfur_x3d *model = NULL;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node *full = sulfur_x3d_find_def(document, "Full");
    const sulfur_x3d_node *wide = sulfur_x3d_find_def(document, "Wide");
    const sulfur_x3d_node *shared = sulfur_x3d_find_def(document, "Shared");
    const sulfur_x3d_field *rotation = sulfur_x3d_find_field(document, full->first_child, "orientation");
    assert_int_equal(rotation->type, SULFUR_X3D_MFROTATION);
    assert_int_equal(rotation->count, 3);
    assert_int_equal(rotation->tuple_size, 4);
    sulfur_x3d_document_diagnostic diagnostic;
    const sulfur_status status = sulfur_x3d_document_convert(document, &diagnostic, &model);
    if (status != SULFUR_STATUS_SUCCESS) print_message("Extrusion conversion failed at %s\n", diagnostic.field);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count, 4);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);

    sulfur_x3d_binding extrusion, front, reuse, wide_binding, full_binding, far;
    assert_int_equal(sulfur_x3d_get_binding(model, shared->id, &extrusion), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, wide->id, &wide_binding), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, full->id, &full_binding), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Default")->id, &front), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Reuse")->id, &reuse), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Far")->id, &far), SULFUR_STATUS_SUCCESS);
    assert_int_equal(extrusion.mesh, front.mesh);
    assert_int_equal(extrusion.mesh, reuse.mesh);
    assert_int_not_equal(front.material, reuse.material);
    assert_int_not_equal(front.back_material, UINT32_MAX);
    sulfur_x3d_document_destroy(document);

    const sulfur_mesh_asset *geometry = &asset->meshes[extrusion.mesh].geometry;
    assert_int_equal(geometry->section_count, 3);
    assert_int_equal(geometry->index_count, 36);
    assert_true(geometry->sections[0].double_sided);
    assert_float_equal(geometry->bounds.box.min.x, -1, 1e-6);
    assert_float_equal(geometry->bounds.box.max.y, 1, 1e-6);
    assert_float_equal(geometry->normals[geometry->indices[24]].y, -1, 1e-6);
    geometry = &asset->meshes[wide_binding.mesh].geometry;
    assert_int_equal(geometry->index_count, 24);
    assert_true(geometry->sections[0].single_sided);
    assert_float_equal(geometry->bounds.box.min.x, -1, 1e-6);
    assert_float_equal(geometry->bounds.box.max.z, 2, 1e-6);
    geometry = &asset->meshes[full_binding.mesh].geometry;
    assert_float_equal(geometry->bounds.box.min.x, -3, 1e-6);
    assert_float_equal(geometry->bounds.box.max.y, 2, 1e-6);
    assert_float_equal(geometry->normals[geometry->indices[24]].y, 1, 1e-6);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset, far.definition, UINT32_MAX);
    sulfur_aabbd bounds;
    assert_int_equal(sulfur_scene_instance_get_bounds(instance, occurrence, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.min.x == 999999999.0);
    assert_true(bounds.max.x == 1000000001.0);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_extrusion_inline(void **state)
{
    (void)state;
    struct inline_resolver resolver = {0};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_inline, .resolve_user = &resolver};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(START "<Transform translation='3 5 7' scale='2 3 4'>"
        "<Inline url='&quot;extrusion.x3d&quot;'/></Transform>" END, &config, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->document_count, 2);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count, 1);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    sulfur_aabbd bounds;
    bool found;
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance, &bounds, &found), SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(bounds.min.x, 1, 1e-6);
    assert_float_equal(bounds.max.y, 8, 1e-6);
    assert_float_equal(bounds.max.z, 11, 1e-6);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);

    assert_int_equal(load(START "<Inline DEF='FirstInline' url='&quot;extrusion.x3d&quot;'/>"
        "<Transform translation='4 0 0'><Inline url='&quot;extrusion.x3d&quot;'/></Transform>"
        "<IMPORT inlineDEF='FirstInline' importedDEF='Sweep' AS='FirstSweep'/>" END,
        &config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count,2);
    assert_ptr_equal(asset->meshes[0].geometry.positions,asset->meshes[1].geometry.positions);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    const double taller[] = {0,0,0,0,3,0};
    sulfur_x3d_name_information imported;
    assert_int_equal(sulfur_x3d_runtime_get_name(runtime,0,&imported),SULFUR_STATUS_SUCCESS);
    assert_string_equal(imported.name,"FirstSweep");
    assert_int_equal(imported.status,SULFUR_X3D_NAME_RESOLVED);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,imported.target.scope,imported.target.source_node,
        "set_spine",SULFUR_X3D_MFVEC3F,taller,6),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(sulfur_scene_instance_mesh_resource(instance,0,NULL)->geometry.bounds.box.max.y,3,1e-6);
    assert_float_equal(sulfur_scene_instance_mesh_resource(instance,1,NULL)->geometry.bounds.box.max.y,1,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_invalid_extrusion_fields(void **state)
{
    (void)state;
    const struct { const char *fields, *name; } invalid[] = {
        {"spine='0 0 0 0 1 0 0 2 0' scale='1 1 1 1'", "scale"},
        {"spine='0 0 0 0 1 0 0 2 0' orientation='0 1 0 0 0 1 0 1'", "orientation"},
        {"scale='-1 1'", "scale"}, {"scale='-.5 1'", "scale"},
        {"orientation='0 0 0 .5'", "orientation"}, {"creaseAngle='-.5'", "creaseAngle"},
        {"crossSection='0 0 2 2 0 2 2 0 0 0'", "crossSection"},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char xml[512];
        snprintf(xml, sizeof(xml), START "<Shape><Extrusion %s/></Shape>" END, invalid[i].fields);
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        sulfur_x3d_document_diagnostic diagnostic;
        assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(model);
        assert_string_equal(diagnostic.field, invalid[i].name);
        sulfur_x3d_document_destroy(document);
    }
    /* X3D 4 allows zero scale: the begin cross-section collapses to a point and its cap is omitted. */
    {
        sulfur_x3d_document *document;
        sulfur_x3d *model;
        assert_int_equal(load(START "<Shape><Extrusion scale='0 0 1 1'/></Shape>" END, NULL, NULL, &document),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
        assert_int_equal(asset->mesh_count, 1);
        sulfur_x3d_destroy(model);
        sulfur_x3d_document_destroy(document);
    }
    sulfur_x3d_field *field;
    const char incomplete[] = "0 1 0 0, 1 0 0";
    assert_int_equal(sulfur_x3d_field_parse(SULFUR_X3D_MFROTATION, incomplete, sizeof(incomplete) - 1, &field),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(field);

    const sulfur_x3d_configuration config = {.composition.max_geometry_bytes = 64};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(START "<Shape><Extrusion/></Shape>" END, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_INVALID_RANGE);
    assert_null(model);
    sulfur_x3d_document_destroy(document);
}

static void test_extrusion_runtime(void **state)
{
    (void)state;
    const char source[] = START
        "<Shape DEF='A'><Extrusion DEF='Tube'/></Shape>"
        "<Transform translation='4 0 0'><Shape DEF='B'><Extrusion USE='Tube'/></Shape></Transform>"
        "<Shape><Extrusion DEF='InitiallyEmpty' spine='0 0 0 0 0 0'/></Shape>" END;
    const sulfur_x3d_configuration config = {.recover_malformed_assets = true};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(source,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance, *independent;
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&independent),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    const uint32_t shape = sulfur_x3d_find_def(document,"Tube")->id;
    const uint32_t empty = sulfur_x3d_find_def(document,"InitiallyEmpty")->id;
    sulfur_x3d_binding first, second, pending;
    assert_int_equal(sulfur_x3d_get_binding(model,shape,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"B")->id,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model,empty,&pending),SULFUR_STATUS_SUCCESS);
    assert_int_equal(first.mesh,second.mesh);
    assert_true(pending.mesh < asset->mesh_count);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,pending.mesh,NULL)->geometry.index_count,0);
    const double straight[] = {0,0,0,0,2,0};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,empty,"set_spine",SULFUR_X3D_MFVEC3F,straight,6),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,pending.mesh,NULL)->geometry.index_count,36);
    const double scale[] = {2,1};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_scale",SULFUR_X3D_MFVEC2F,scale,2),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_mesh *mesh = sulfur_scene_instance_mesh_resource(instance,first.mesh,NULL);
    assert_float_equal(mesh->geometry.bounds.box.max.x,2,1e-6);
    assert_non_null(mesh->source_mappings->vertices);
    assert_non_null(mesh->source_mappings->corners);
    assert_int_equal(mesh->source_mappings->corners[24].face,UINT32_MAX);
    const uint64_t revision = sulfur_scene_instance_mesh_geometry_revision(instance,first.mesh);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,2,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_scale",SULFUR_X3D_MFVEC2F,scale,2),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_mesh_geometry_revision(instance,first.mesh),revision);
    const double bad_scale[] = {-1,1};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_scale",SULFUR_X3D_MFVEC2F,bad_scale,2),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_mesh_geometry_revision(instance,first.mesh),revision);
    const double orientation[] = {0,1,0,0,0,1,0,.2};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_orientation",SULFUR_X3D_MFROTATION,orientation,8),
        SULFUR_STATUS_SUCCESS);
    const double open[] = {0,0,0,2,1,2,1,1,2,1,2,0};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_crossSection",SULFUR_X3D_MFVEC2F,open,12),
        SULFUR_STATUS_SUCCESS);
    mesh = sulfur_scene_instance_mesh_resource(instance,first.mesh,NULL);
    assert_int_equal(mesh->geometry.index_count,54);
    const double collapsed[] = {0,0,0,0,0,0};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_spine",SULFUR_X3D_MFVEC3F,collapsed,6),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,first.mesh,NULL)->geometry.index_count,0);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_spine",SULFUR_X3D_MFVEC3F,straight,6),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,first.mesh,NULL)->geometry.index_count,54);
    assert_int_equal(sulfur_scene_instance_mesh_resource(independent,first.mesh,NULL)->geometry.index_count,36);
    const double closed[] = {0,0,0,2,1,2,1,1,2,1,2,0,0,0};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,shape,"set_crossSection",SULFUR_X3D_MFVEC2F,closed,14),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,first.mesh,NULL)->geometry.index_count,60);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_reset(instance);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,first.mesh,NULL)->geometry.index_count,36);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,pending.mesh,NULL)->geometry.index_count,0);
    sulfur_scene_instance_destroy(independent);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_extrusion_prototype_instances(void **state)
{
    (void)state;
    const char source[] = START
        "<ProtoDeclare name='Tube'><ProtoInterface>"
        "<field accessType='inputOnly' type='MFVec3f' name='path'/>"
        "</ProtoInterface><ProtoBody><Shape><Extrusion DEF='Sweep'>"
        "<IS><connect nodeField='set_spine' protoField='path'/></IS>"
        "</Extrusion></Shape></ProtoBody></ProtoDeclare>"
        "<ProtoInstance DEF='First' name='Tube'/><ProtoInstance DEF='Second' name='Tube'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(source,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count,2);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    const uint32_t first = sulfur_x3d_find_def(document,"First")->id;
    const double tall[] = {0,0,0,0,3,0};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,first,"path",SULFUR_X3D_MFVEC3F,tall,6),SULFUR_STATUS_SUCCESS);
    unsigned changed = 0;
    for (uint32_t i = 0; i < asset->mesh_count; ++i) {
        const sulfur_scene_mesh *mesh = sulfur_scene_instance_mesh_resource(instance,i,NULL);
        const float top = mesh->geometry.bounds.box.max.y;
        assert_true(top == 1 || top == 3);
        changed += top == 3;
    }
    assert_int_equal(changed,1);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_extrusion_touching_caps(void **state)
{
    (void)state;
    const char source[] = START
        "<Shape><Extrusion DEF='Touching' convex='false' "
        "crossSection='0 0 -2 -1 -2 0 -2 1 0 0 2 1 2 -1 0 0 0 0'/>"
        "</Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model;
    assert_int_equal(load(source,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_string_equal(diagnostic.field,"crossSection");
    assert_non_null(strstr(diagnostic.reason,"Beginning cap"));
    sulfur_x3d_document_destroy(document);

    const sulfur_x3d_configuration config = {.recover_malformed_assets = true};
    assert_int_equal(load(source,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count,0);
    assert_int_equal(info->diagnostic_count,1);
    assert_true(info->diagnostics[0].recovered);
    sulfur_x3d_binding binding;
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"Touching")->id,&binding),
        SULFUR_STATUS_SUCCESS);
    const sulfur_scene_mesh *mesh = &sulfur_x3d_get_scene(model)->meshes[binding.mesh];
    assert_int_equal(mesh->geometry.section_count,3);
    assert_int_equal(mesh->geometry.sections[0].index_count,42);
    for (uint32_t cap = 1; cap <= 2; ++cap) {
        const sulfur_mesh_section *section = &mesh->geometry.sections[cap];
        assert_int_equal(section->index_count,9);
        bool kept_collinear = false;
        for (uint32_t i = section->first_index; i < section->first_index + section->index_count; ++i) {
            const sulfur_mesh_corner_source corner = mesh->source_mappings->corners[i];
            assert_int_equal(corner.face,UINT32_MAX - (cap - 1U));
            kept_collinear |= corner.corner % 9U == 2;
        }
        assert_true(kept_collinear);
    }
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_planar_geometry(void **state)
{
    (void)state;
    const char xml[] = START "<OrthoViewpoint DEF='Ortho' position='0 0 10' fieldOfView='-2 -3 4 5'/>"
        "<Shape DEF='Arc'><Arc2D startAngle='-.785398163' endAngle='.785398163' radius='2'/></Shape>"
        "<Shape DEF='Chord'><ArcClose2D endAngle='1.57079632679' closureType='CHORD'/></Shape>"
        "<Shape DEF='Major'><ArcClose2D endAngle='4.71238898038' closureType='CHORD'/></Shape>"
        "<Shape DEF='Pie'><ArcClose2D solid='true'/></Shape>"
        "<Shape DEF='Circle'><Circle2D radius='2'/></Shape><Shape DEF='Turn'><Arc2D endAngle='0'/></Shape>"
        "<Shape DEF='Disk'><Disk2D/></Shape><Shape DEF='Ring'><Disk2D innerRadius='.5'/></Shape>"
        "<Shape DEF='Equal'><Disk2D innerRadius='1' outerRadius='1'/></Shape>"
        "<Shape DEF='Path'><Polyline2D lineSegments='0 0, 2 0, 2 3'/></Shape>"
        "<Shape DEF='Points'><Polypoint2D point='0 0 2 0 2 3'/></Shape>"
        "<Shape DEF='Rectangle'><Rectangle2D DEF='Shared' size='4 3'/></Shape>"
        "<Transform translation='3 0 2'><Shape DEF='Reuse'><Rectangle2D USE='Shared'/></Shape></Transform>"
        "<Shape DEF='Triangles'><TriangleSet2D vertices='0 0, 0 1, 1 0, 3 1, 5 1, 3 3, 90 90'/></Shape>"
        "<Shape><Polyline2D lineSegments='0 0'/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    const sulfur_status status = sulfur_x3d_document_convert(document, &diagnostic, &model);
    if (status != SULFUR_STATUS_SUCCESS) print_message("Geometry2D conversion failed: %s, %s\n", diagnostic.node, diagnostic.reason);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    const sulfur_scene_asset *scene = sulfur_x3d_get_scene(model);
    assert_int_equal(scene->mesh_count, 13);
    const struct { const char *name; sulfur_mesh_topology topology; unsigned indices; bool solid; } cases[] = {
        {"Arc", SULFUR_MESH_LINES, 64, false}, {"Chord", SULFUR_MESH_TRIANGLES, 93, false},
        {"Major", SULFUR_MESH_TRIANGLES, 285, false}, {"Pie", SULFUR_MESH_TRIANGLES, 96, true},
        {"Circle", SULFUR_MESH_LINES, 256, false}, {"Turn", SULFUR_MESH_LINES, 256, false},
        {"Disk", SULFUR_MESH_TRIANGLES, 384, false}, {"Ring", SULFUR_MESH_TRIANGLES, 768, false},
        {"Equal", SULFUR_MESH_LINES, 256, false}, {"Path", SULFUR_MESH_LINES, 4, false},
        {"Points", SULFUR_MESH_POINTS, 3, false}, {"Rectangle", SULFUR_MESH_TRIANGLES, 6, false},
        {"Triangles", SULFUR_MESH_TRIANGLES, 6, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        sulfur_x3d_binding binding;
        assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, cases[i].name)->id, &binding),
            SULFUR_STATUS_SUCCESS);
        const sulfur_mesh_asset *mesh = &scene->meshes[binding.mesh].geometry;
        assert_int_equal(mesh->section_count, 1);
        assert_int_equal(mesh->sections[0].topology, cases[i].topology);
        assert_int_equal(mesh->index_count, cases[i].indices);
        assert_true(mesh->bounds.box.min.z == 0 && mesh->bounds.box.max.z == 0);
        if (cases[i].topology == SULFUR_MESH_TRIANGLES) {
            assert_float_equal(mesh->normals[mesh->indices[0]].z, 1, 1e-6);
            assert_int_equal(mesh->sections[0].single_sided, cases[i].solid);
            assert_int_equal(mesh->sections[0].double_sided, !cases[i].solid);
        } else {
            assert_true(mesh->sections[0].unlit_uses_emissive);
        }
        if (strcmp(cases[i].name, "Chord") == 0) {
            for (uint32_t v = 0; v < mesh->vertex_count; ++v) assert_true(mesh->positions[v].x + mesh->positions[v].y >= .999f);
        } else if (strcmp(cases[i].name, "Triangles") == 0) {
            assert_float_equal(mesh->bounds.box.max.x, 5, 1e-6);
            const sulfur_vec2f first_uv = mesh->texcoords[mesh->indices[0]];
            const sulfur_vec2f second_uv = mesh->texcoords[mesh->indices[3]];
            assert_true(first_uv.x == second_uv.x && first_uv.y == second_uv.y);
        } else if (strcmp(cases[i].name, "Rectangle") == 0) {
            sulfur_x3d_binding shared;
            assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Reuse")->id, &shared),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(shared.mesh, binding.mesh);
            assert_float_equal(mesh->bounds.box.min.y, -1.5, 1e-6);
        }
    }
    uint32_t occurrence;
    assert_int_equal(sulfur_x3d_get_viewpoint(model, 0, &occurrence), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_node *camera_node = &scene->nodes[occurrence];
    assert_true(scene->cameras[camera_node->camera].orthographic);
    assert_float_equal(scene->cameras[camera_node->camera].orthographic_size.x, 6, 1e-6);
    assert_float_equal(camera_node->rest.translation.x, 0, 1e-6);
    assert_float_equal(scene->cameras[camera_node->camera].orthographic_center.x, 1, 1e-6);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);

    assert_int_equal(load(START "<Shape><ArcClose2D closureType='RING'/></Shape>" END, NULL, NULL, &document),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_string_equal(diagnostic.field, "closureType");
    sulfur_x3d_document_destroy(document);
}

static void test_nurbs_conversion(void **state)
{
    (void)state;
    const char xml[] = START
        "<Shape DEF='Curve'><NurbsCurve order='3' tessellation='8' knot='0 0 0 1 1 1' weight='1 .7071067811865475 1'>"
        "<CoordinateDouble DEF='CurvePoints' containerField='controlPoint' point='1 0 0 .7071067811865475 .7071067811865475 0 0 1 0'/>"
        "</NurbsCurve></Shape>"
        "<Shape DEF='Patch'><NurbsPatchSurface DEF='SharedPatch' solid='false' uDimension='3' vDimension='2' uOrder='3' vOrder='2' "
        "uTessellation='4' vTessellation='3'>"
        "<Coordinate point='0 0 0, 2 0 2, 4 0 0, 0 2 0, 2 2 2, 4 2 0'/>"
        "<NurbsTextureCoordinate DEF='UV' uDimension='2' vDimension='2' uOrder='2' vOrder='2' "
        "uKnot='2 2 4 4' vKnot='7 7 9 9' controlPoint='.2 .3 .6 .3 .2 .9 .6 .9'/>"
        "</NurbsPatchSurface></Shape>"
        "<Transform translation='3 0 0'><Shape DEF='UsePatch'><Appearance><Material diffuseColor='1 0 0'/></Appearance>"
        "<NurbsPatchSurface USE='SharedPatch'/></Shape></Transform>"
        "<Shape DEF='Closed'><NurbsCurve order='3' closed='true'><Coordinate point='1 0 0 0 1 0 -1 0 0 0 -1 0 1 0 0'/></NurbsCurve></Shape>"
        "<Shape DEF='ClosedPatch'><NurbsPatchSurface uClosed='true' uDimension='5' vDimension='2' vOrder='2' vTessellation='2'>"
        "<Coordinate point='1 0 0 0 1 0 -1 0 0 0 -1 0 1 0 0  1 0 2 0 1 2 -1 0 2 0 -1 2 1 0 2'/>"
        "</NurbsPatchSurface></Shape>"
        "<Shape><NurbsPatchSurface/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    const sulfur_status status = sulfur_x3d_document_convert(document, &diagnostic, &model);
    if (status != SULFUR_STATUS_SUCCESS) print_message("NURBS conversion failed: %s, %s\n", diagnostic.node, diagnostic.reason);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *scene = sulfur_x3d_get_scene(model);
    if (scene->mesh_count != 4) {
        const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
        print_message("NURBS reported %zu unsupported entries: %s, %s\n", info->unsupported_count,
            info->first_unsupported.node, info->first_unsupported.reason);
        for (uint32_t i = 0; i < scene->mesh_count; ++i) print_message("Mesh %s\n", scene->meshes[i].name);
    }
    assert_int_equal(scene->mesh_count, 4);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    sulfur_x3d_binding curve, patch, shared, closed, closed_patch, reused;
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Curve")->id, &curve), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Patch")->id, &patch), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "SharedPatch")->id, &shared), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "Closed")->id, &closed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "ClosedPatch")->id, &closed_patch), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model, sulfur_x3d_find_def(document, "UsePatch")->id, &reused), SULFUR_STATUS_SUCCESS);
    assert_int_equal(shared.texcoord, sulfur_x3d_find_def(document, "UV")->id);
    assert_int_equal(patch.mesh, reused.mesh);
    assert_int_not_equal(patch.material, reused.material);
    sulfur_x3d_document_destroy(document);

    const sulfur_mesh_asset *geometry = &scene->meshes[curve.mesh].geometry;
    assert_int_equal(geometry->sections[0].topology, SULFUR_MESH_LINES);
    assert_int_equal(geometry->index_count, 16);
    assert_float_equal(geometry->positions[4].x, .70710678f, 1e-6);
    geometry = &scene->meshes[patch.mesh].geometry;
    assert_true(geometry->sections[0].double_sided);
    assert_int_equal(geometry->index_count, 72);
    assert_float_equal(geometry->bounds.box.max.x, 4, 1e-6);
    assert_float_equal(geometry->bounds.box.max.y, 2, 1e-6);
    assert_float_equal(geometry->bounds.box.max.z, 1, 1e-6);
    assert_float_equal(geometry->texcoords[0].x, .2f, 1e-6);
    assert_float_equal(geometry->texcoords[19].y, .9f, 1e-6);
    geometry = &scene->meshes[closed.mesh].geometry;
    assert_float_equal(geometry->positions[0].x, geometry->positions[geometry->vertex_count - 1].x, 1e-6);
    assert_float_equal(geometry->positions[0].y, geometry->positions[geometry->vertex_count - 1].y, 1e-6);
    geometry = &scene->meshes[closed_patch.mesh].geometry;
    assert_int_equal(geometry->vertex_count, 39);
    for (uint32_t first = 0; first < 39; first += 13) {
        const uint32_t last = first + 12;
        assert_float_equal(geometry->positions[first].x, geometry->positions[last].x, 1e-6);
        assert_float_equal(geometry->positions[first].y, geometry->positions[last].y, 1e-6);
        assert_float_equal(geometry->normals[first].x, geometry->normals[last].x, 1e-6);
        assert_true(geometry->texcoords[first].x == 0 && geometry->texcoords[last].x == 1);
    }
    sulfur_x3d_destroy(model);

    assert_int_equal(load(START "<Shape><NurbsCurve order='2' tessellation='2147483647'>"
        "<Coordinate point='0 0 0 1 2 3'/></NurbsCurve></Shape>" END, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_RANGE);
    assert_string_equal(diagnostic.field, "tessellation");
    sulfur_x3d_document_destroy(document);
}

static void test_nurbs_advanced_conversion(void **state)
{
    (void)state;
    const char xml[] = START
        "<Shape DEF='Trim'><NurbsTrimmedSurface uDimension='2' vDimension='2' uOrder='2' vOrder='2'>"
        "<Coordinate point='0 0 0 2 0 0 0 2 0 2 2 0'/>"
        "<Contour2D><ContourPolyline2D controlPoint='0 0 1 0 1 1 0 1 0 0'/></Contour2D>"
        "<Contour2D><ContourPolyline2D controlPoint='.25 .25 .25 .75'/>"
        "<NurbsCurve2D order='2' controlPoint='.25 .75 .75 .75'/>"
        "<ContourPolyline2D controlPoint='.75 .75 .75 .25 .25 .25'/></Contour2D>"
        "</NurbsTrimmedSurface></Shape>"
        "<Shape DEF='Swept'><NurbsSweptSurface>"
        "<ContourPolyline2D containerField='crossSectionCurve' controlPoint='0 0 1 1'/>"
        "<NurbsCurve containerField='trajectoryCurve' order='2' tessellation='2'><Coordinate point='0 0 0 3 0 0'/></NurbsCurve>"
        "</NurbsSweptSurface></Shape>"
        "<Shape DEF='Swung'><NurbsSwungSurface ccw='false' solid='false'>"
        "<NurbsCurve2D containerField='profileCurve' order='2' controlPoint='0 .2 1 .3'/>"
        "<ContourPolyline2D containerField='trajectoryCurve' controlPoint='2 0 0 -1 -2 0 0 1 2 0'/>"
        "</NurbsSwungSurface></Shape>"
        "<Shape DEF='Left'><NurbsPatchSurface DEF='A' uDimension='2' vDimension='2' uOrder='2' vOrder='2' uTessellation='2' vTessellation='2'>"
        "<Coordinate point='0 0 0 1 0 0 0 1 0 1 1 0'/></NurbsPatchSurface></Shape>"
        "<Shape DEF='Right'><NurbsPatchSurface DEF='B' uDimension='2' vDimension='2' uOrder='2' vOrder='2' uTessellation='2' vTessellation='5'>"
        "<Coordinate point='1 0 0 2 0 1 1 1 0 2 1 1'/></NurbsPatchSurface></Shape>"
        "<NurbsSet><NurbsPatchSurface USE='A'/><NurbsPatchSurface USE='B'/></NurbsSet>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_status status = sulfur_x3d_document_convert(document,&diagnostic,&model);
    if (status != SULFUR_STATUS_SUCCESS) print_message("NURBS conversion failed: %s, %s\n",diagnostic.node,diagnostic.reason);
    assert_int_equal(status,SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count,5);
    unsigned visible_shapes = 0;
    for (uint32_t i = 0; i < asset->node_count; ++i) visible_shapes += asset->nodes[i].mesh < asset->mesh_count;
    assert_int_equal(visible_shapes,5);
    const char *names[] = {"Trim","Swept","Swung","Left","Right"};
    for (unsigned i = 0; i < 5; ++i) {
        sulfur_x3d_binding binding;
        assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,names[i])->id,&binding),SULFUR_STATUS_SUCCESS);
        assert_true(binding.mesh < asset->mesh_count);
        const sulfur_mesh_asset *mesh = &asset->meshes[binding.mesh].geometry;
        if (i == 1) {
            assert_float_equal(mesh->bounds.box.max.x,3,1e-6);
            assert_float_equal(mesh->bounds.box.max.y,1,1e-6);
            assert_float_equal(mesh->bounds.box.max.z,1,1e-6);
        } else if (i == 2) {
            assert_true(mesh->bounds.box.max.x > 2);
            assert_true(mesh->sections[0].double_sided);
        } else if (i >= 3) {
            assert_int_equal(mesh->vertex_count,18);
            assert_int_equal(mesh->index_count,60);
        }
    }
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_navigation_scene_nodes(void **state)
{
    (void)state;
    const char xml[] = START "<NavigationInfo DEF='Global' type='&quot;WALK&quot; &quot;FLY&quot;' headlight='false'/>"
        "<Viewpoint position='0 1.6 4'><NavigationInfo DEF='Dedicated' containerField='navigationInfo' type='&quot;FLY&quot;'/></Viewpoint>"
        "<Viewpoint position='0 1.6 4'/><Shape><Box size='20 1 20'/></Shape>"
        "<Collision DEF='Wall'><Shape><Box size='4 3 2'/></Shape>"
        "<Transform containerField='proxy' translation='0 0 -2'><Shape><Box size='1 3 .2'/></Shape></Transform></Collision>"
        "<Transform translation='-4 0 0'><Collision enabled='false'><Shape><Box/></Shape></Collision></Transform>"
        "<Transform translation='4 0 0'><Billboard DEF='Facing' axisOfRotation='0 1 0'><Shape><Box/></Shape></Billboard></Transform>"
        "<LOD DEF='Distance' range='5'><Shape DEF='Near'><Box/></Shape><Shape DEF='Far'><Sphere/></Shape></LOD>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_select_viewpoint(model,instance,0),SULFUR_STATUS_SUCCESS);
    uint32_t camera;
    assert_int_equal(sulfur_x3d_get_viewpoint(model,0,&camera),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_navigation nav = sulfur_scene_instance_navigation(instance,camera);
    assert_true(nav.headlight);
    assert_true(sulfur_scene_navigation_allows(&nav,SULFUR_SCENE_NAV_FLY));
    assert_false(sulfur_scene_navigation_allows(&nav,SULFUR_SCENE_NAV_WALK));
    const sulfur_scene_binding active = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_NAVIGATION);
    assert_string_equal(asset->nodes[active.occurrence].name,"Dedicated");
    assert_int_equal(sulfur_x3d_select_viewpoint(model,instance,1),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_binding restored = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_NAVIGATION);
    assert_string_equal(asset->nodes[restored.occurrence].name,"Global");
    const sulfur_scene_navigation global = sulfur_scene_instance_navigation(instance,UINT32_MAX);
    assert_false(global.headlight);
    assert_int_equal(global.modes[0],SULFUR_SCENE_NAV_WALK);

    const sulfur_x3d_binding near = named_binding(document,model,"Near"), far = named_binding(document,model,"Far");
    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,camera,1,&pose),SULFUR_STATUS_SUCCESS);
    const uint32_t near_node = sulfur_scene_next_occurrence(asset,near.definition,UINT32_MAX);
    const uint32_t far_node = sulfur_scene_next_occurrence(asset,far.definition,UINT32_MAX);
    bool visible;
    assert_int_equal(sulfur_scene_instance_get_visible(instance,near_node,&visible),SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    pose.origin = (sulfur_vec3d){12,1.6,0};
    assert_int_equal(sulfur_scene_instance_evaluate_camera(instance,&pose),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_visible(instance,near_node,&visible),SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_instance_get_visible(instance,far_node,&visible),SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    const sulfur_x3d_binding facing = named_binding(document,model,"Facing");
    sulfur_mat4d matrix;
    const uint32_t billboard = sulfur_scene_next_occurrence(asset,facing.definition,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,billboard,&matrix,NULL),SULFUR_STATUS_SUCCESS);
    assert_true(fabs(matrix.m[2]-1) < 1e-6);

    const sulfur_rayd ray = {{0,1.2,3},{0,0,-1}};
    sulfur_scene_ray_hit hit;
    assert_int_equal(sulfur_scene_instance_ray_cast(instance,ray,20,true,&hit),SULFUR_STATUS_SUCCESS);
    assert_true(fabs(hit.distance-4.9) < 1e-5);
    assert_int_equal(sulfur_scene_instance_ray_cast(instance,(sulfur_rayd){{-4,0,3},{0,0,-1}},8,true,&hit),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(hit.occurrence,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_ray_cast(instance,ray,20,false,&hit),SULFUR_STATUS_SUCCESS);
    assert_true(fabs(hit.distance-2) < 1e-5);
    bool found;
    assert_int_equal(sulfur_scene_camera_focus(instance,&pose,ray,1,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_true(sulfur_vec3d_length(pose.pivot) < 1e-6);

    pose.origin = sulfur_vec3d_add(ray.origin,(sulfur_vec3d){0,.15,0});
    pose.orientation = (sulfur_quatd){0,0,0,1};
    assert_int_equal(sulfur_scene_camera_navigate(instance,&pose,&nav,SULFUR_SCENE_NAV_FLY,
        (sulfur_scene_navigation_motion){.seconds = 7,.movement = {0,0,1}}),SULFUR_STATUS_SUCCESS);
    assert_true(pose.origin.z > -1.9 && pose.origin.z < -1.5);
    pose.origin = (sulfur_vec3d){-5,1.6,4};
    assert_int_equal(sulfur_scene_camera_navigate(instance,&pose,&global,SULFUR_SCENE_NAV_WALK,
        (sulfur_scene_navigation_motion){.seconds = 1,.movement = {0,0,1}}),SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.origin.y-2.1) < 1e-6 && fabs(pose.origin.z-3) < 1e-6);

    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    const uint32_t billboard_id = sulfur_x3d_find_def(document,"Facing")->id;
    const double zero[] = {0,0,0};
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,billboard_id,"set_axisOfRotation",SULFUR_X3D_SFVEC3F,zero,3),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    pose.origin = (sulfur_vec3d){12,5,0};
    assert_int_equal(sulfur_scene_instance_evaluate_camera(instance,&pose),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,billboard,&matrix,NULL),SULFUR_STATUS_SUCCESS);
    assert_true(matrix.m[6] > .4);
    assert_float_equal(sulfur_scene_get_definition(asset->native_scene,facing.definition)->billboard_axis.y,1,0);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_background_hierarchy(void **state)
{
    (void)state;
    const char xml[] = START "<Transform translation='1000000000000 2 -4' scale='-2 3 7' scaleOrientation='1 0 0 .8'>"
        "<Transform rotation='0 1 0 1.5707963267948966' scale='1 5 3'>"
        "<Background DEF='Sky' skyColor='1 0 0'/><Fog visibilityRange='20'/>"
        "<LocalFog DEF='Outer' visibilityRange='10'/><Shape DEF='First'><Box/></Shape>"
        "<Transform><LocalFog DEF='Inner' fogType='EXPONENTIAL' visibilityRange='4'/>"
        "<Shape DEF='Second'><Box/></Shape></Transform></Transform></Transform>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    sulfur_scene_environment environment;
    assert_int_equal(sulfur_scene_instance_background(instance,&environment),SULFUR_STATUS_SUCCESS);
    assert_non_null(environment.source);
    const sulfur_vec3f rotated = sulfur_mat3f_mul_vec(environment.settings.orientation,(sulfur_vec3f){-1,0,0});
    assert_float_equal(rotated.x,0,1e-6);
    assert_float_equal(rotated.y,0,1e-6);
    assert_float_equal(rotated.z,-1,1e-6);
    const sulfur_fog *fog;
    sulfur_mat4d inverse;
    const sulfur_x3d_binding first = named_binding(document,model,"First");
    const sulfur_x3d_binding second = named_binding(document,model,"Second");
    const uint32_t first_node = sulfur_scene_next_occurrence(asset,first.definition,UINT32_MAX);
    const uint32_t second_node = sulfur_scene_next_occurrence(asset,second.definition,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_fog(instance,first_node,&fog,&inverse),SULFUR_STATUS_SUCCESS);
    assert_non_null(fog);
    assert_float_equal(fog->visibility_range,10,1e-6);
    assert_int_equal(sulfur_scene_instance_fog(instance,second_node,&fog,&inverse),SULFUR_STATUS_SUCCESS);
    assert_non_null(fog);
    assert_float_equal(fog->visibility_range,4,1e-6);
    assert_int_equal(fog->mode,SULFUR_FOG_EXPONENTIAL);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

struct time_sensor_test_events {
    sulfur_time_sensor_event values[128];
    unsigned count;
};

static void collect_time_sensor_event(const sulfur_time_sensor_event *event, void *user)
{
    struct time_sensor_test_events *events = user;
    assert_true(events->count < sizeof(events->values)/sizeof(events->values[0]));
    if (events->count != 0) assert_true(events->values[events->count-1].timestamp <= event->timestamp);
    events->values[events->count++] = *event;
}

static void test_time_sensor_playback(void **state)
{
    (void)state;
    const char xml[] = START "<TimeSensor DEF='Idle'/><TimeSensor DEF='Loop' cycleInterval='2' loop='true' startTime='100' description='Repeating'/>"
        "<Group><TimeSensor USE='Loop'/></Group><TimeSensor DEF='Once' cycleInterval='2' startTime='100'/>"
        "<TimeSensor DEF='Disabled' enabled='false' loop='true'/>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node *node = sulfur_x3d_find_def(document,"Loop");
    assert_int_equal(sulfur_x3d_find_field(document,node->id,"cycleInterval")->type,SULFUR_X3D_SFTIME);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_x3d_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count,0);
    sulfur_scene_instance *instance, *other;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&other),SULFUR_STATUS_SUCCESS);
    uint32_t count;
    assert_int_equal(sulfur_time_sensors_prepare(instance,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,4);
    unsigned references = 0;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        const sulfur_scene_node *sensor = &asset->nodes[i];
        if (sensor->time_sensor == NULL || strcmp(sensor->name,"Loop") != 0) continue;
        uint32_t found;
        assert_int_equal(sulfur_time_sensor_find(instance,i,&found),SULFUR_STATUS_SUCCESS);
        assert_int_equal(found,1);
        ++references;
    }
    assert_int_equal(references,2);
    struct time_sensor_test_events events = {0};
    assert_int_equal(sulfur_time_sensors_step(instance,99,collect_time_sensor_event,&events),SULFUR_STATUS_SUCCESS);
    assert_int_equal(events.count,0);
    assert_true(sulfur_time_sensors_deadline(instance,.05) == 100);
    sulfur_time_sensor_state loop, once;
    for (unsigned i = 0; i <= 4; ++i) {
        events.count = 0;
        const double time = 100 + .5*i;
        assert_int_equal(sulfur_time_sensors_step(instance,time,collect_time_sensor_event,&events),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_time_sensor_get(instance,1,&loop),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_time_sensor_get(instance,2,&once),SULFUR_STATUS_SUCCESS);
        assert_true(loop.active && !loop.paused);
        assert_string_equal(loop.description,"Repeating");
        assert_float_equal(loop.fraction,.25f*i,1e-6);
        assert_float_equal(once.fraction,.25f*i,1e-6);
        assert_true(once.active == (i < 4));
    }
    assert_int_equal(events.values[events.count-1].output,SULFUR_TIME_IS_ACTIVE);
    assert_false(events.values[events.count-1].value.boolean);
    assert_int_equal(events.values[events.count-2].output,SULFUR_TIME_ELAPSED);
    assert_int_equal(events.values[events.count-3].output,SULFUR_TIME_FRACTION);
    assert_float_equal(events.values[events.count-3].value.fraction,1,1e-6);
    assert_int_equal(events.values[events.count-4].output,SULFUR_TIME_ABSOLUTE);

    assert_int_equal(sulfur_time_sensors_step(other,100.3,NULL,NULL),SULFUR_STATUS_SUCCESS);
    sulfur_time_sensor_state independent;
    assert_int_equal(sulfur_time_sensor_get(other,1,&independent),SULFUR_STATUS_SUCCESS);
    assert_float_equal(independent.fraction,.15f,1e-6);
    assert_int_equal(sulfur_time_sensors_step(instance,102.5,NULL,NULL),SULFUR_STATUS_SUCCESS);
    bool accepted;
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_START,(sulfur_time_sensor_value){.seconds=200},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_false(accepted);
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_STOP,(sulfur_time_sensor_value){.seconds=99},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_false(accepted);
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_PAUSE,(sulfur_time_sensor_value){.seconds=102.5},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_true(accepted);
    assert_int_equal(sulfur_time_sensors_step(instance,103.75,NULL,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_get(instance,1,&loop),SULFUR_STATUS_SUCCESS);
    assert_true(loop.active && loop.paused && loop.elapsed == 2.5);
    assert_float_equal(loop.fraction,.25f,1e-6);
    assert_false(isfinite(sulfur_time_sensors_deadline(instance,.05)));
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_RESUME,(sulfur_time_sensor_value){.seconds=104},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensors_step(instance,104.5,NULL,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_get(instance,1,&loop),SULFUR_STATUS_SUCCESS);
    assert_false(loop.paused);
    assert_true(loop.elapsed == 3);
    assert_float_equal(loop.fraction,.5f,1e-6);
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_CYCLE_INTERVAL,(sulfur_time_sensor_value){.seconds=4},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_LOOP,(sulfur_time_sensor_value){.boolean=false},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensors_step(instance,105.5,NULL,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_get(instance,1,&loop),SULFUR_STATUS_SUCCESS);
    assert_true(loop.active);
    assert_float_equal(loop.fraction,.75f,1e-6);
    assert_int_equal(sulfur_time_sensors_step(instance,107.1,NULL,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_get(instance,1,&loop),SULFUR_STATUS_SUCCESS);
    assert_false(loop.active);
    assert_true(loop.time == 106.5);
    assert_float_equal(loop.fraction,1,1e-6);
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_CYCLE_INTERVAL,(sulfur_time_sensor_value){.seconds=0},
        NULL,NULL,&accepted),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_START,(sulfur_time_sensor_value){.seconds=108},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensors_step(instance,108.5,NULL,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_set(instance,1,SULFUR_TIME_STOP,(sulfur_time_sensor_value){.seconds=108.25},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_get(instance,1,&loop),SULFUR_STATUS_SUCCESS);
    assert_false(loop.active);
    assert_true(loop.time == 108.5);
    assert_int_equal(sulfur_time_sensor_set(instance,3,SULFUR_TIME_ENABLED,(sulfur_time_sensor_value){.boolean=true},
        NULL,NULL,&accepted),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_get(instance,3,&loop),SULFUR_STATUS_SUCCESS);
    assert_true(loop.active);
    events.count = 0;
    assert_int_equal(sulfur_time_sensor_set(instance,3,SULFUR_TIME_ENABLED,(sulfur_time_sensor_value){.boolean=false},
        collect_time_sensor_event,&events,&accepted),SULFUR_STATUS_SUCCESS);
    assert_int_equal(events.count,4);
    assert_int_equal(events.values[3].output,SULFUR_TIME_IS_ACTIVE);
    assert_false(events.values[3].value.boolean);
    sulfur_scene_instance_reset(instance);
    assert_int_equal(sulfur_time_sensor_get(instance,3,&loop),SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_instance_destroy(other);
    sulfur_x3d_destroy(model);
}

static sulfur_status time_sensor_inline(const char *source, const char *reference, size_t max_bytes, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)user;
    static const char xml[] = "<X3D version='3.3' profile='Immersive'><Scene>"
        "<TimeSensor DEF='Imported' cycleInterval='2' loop='true' startTime='100'/></Scene></X3D>";
    if (strcmp(reference,"timing.x3d") != 0 || sizeof(xml) > max_bytes) return SULFUR_STATUS_INVALID_ARGUMENT;
    *resource = (sulfur_asset_resource){.data = xml,.size = sizeof(xml)-1};
    *location = (sulfur_asset_location){.resolved = "https://example.test/timing.x3d",.effective = "https://example.test/timing.x3d"};
    return SULFUR_STATUS_SUCCESS;
}

static void test_time_sensor_inline(void **state)
{
    (void)state;
    const sulfur_x3d_configuration config = {.resolve_relative = time_sensor_inline};
    const char xml[] = START "<TimeSensor DEF='Root' cycleInterval='2' loop='true' startTime='100'/>"
        "<Inline DEF='Child' url='&quot;timing.x3d&quot;'/><Group><Inline USE='Child'/></Group>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    uint32_t count;
    assert_int_equal(sulfur_time_sensors_prepare(instance,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,2);
    assert_int_equal(sulfur_time_sensors_step(instance,100,NULL,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensors_step(instance,100.17,NULL,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensors_step(instance,109.25,NULL,NULL),SULFUR_STATUS_SUCCESS);
    sulfur_time_sensor_state a,b;
    assert_int_equal(sulfur_time_sensor_get(instance,0,&a),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensor_get(instance,1,&b),SULFUR_STATUS_SUCCESS);
    assert_string_equal(b.name,"Imported");
    assert_true(a.active && b.active && a.time == b.time && a.elapsed == b.elapsed && a.source_id != b.source_id);
    assert_float_equal(a.fraction,.625f,1e-6);
    assert_float_equal(b.fraction,.625f,1e-6);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);

    assert_int_equal(load(START "<TimeSensor cycleInterval='0'/>" END,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_x3d_document_destroy(document);
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
    const sulfur_time_sensor_inputs inputs = sulfur_time_sensor_default_inputs();
    sulfur_scene_node node = sulfur_scene_node_default();
    node.time_sensor = &inputs;
    for (uint32_t i = 0; i <= SULFUR_TIME_SENSOR_MAX_COUNT; ++i) {
        uint32_t occurrence;
        assert_int_equal(sulfur_scene_add_node(scene,&node,&occurrence),SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_time_sensors_prepare(instance,&count),SULFUR_STATUS_INVALID_RANGE);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static unsigned char tone_wav[44 + 4800 * 2];
static unsigned char long_wav[44 + 8000 * 31];

static void put_le(unsigned char *bytes, uint32_t value, unsigned size)
{
    for (unsigned i = 0; i < size; ++i) bytes[i] = (unsigned char)(value >> (8 * i));
}

static sulfur_status resolve_tone(const char *source, const char *reference, size_t max_bytes, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)user;
    if (strcmp(reference,"long.wav") == 0 && sizeof(long_wav) <= max_bytes) {
        memcpy(long_wav,"RIFF",4);
        put_le(long_wav + 4,sizeof(long_wav) - 8,4);
        memcpy(long_wav + 8,"WAVEfmt ",8);
        put_le(long_wav + 16,16,4);
        put_le(long_wav + 20,1,2);
        put_le(long_wav + 22,1,2);
        put_le(long_wav + 24,8000,4);
        put_le(long_wav + 28,8000,4);
        put_le(long_wav + 32,1,2);
        put_le(long_wav + 34,8,2);
        memcpy(long_wav + 36,"data",4);
        put_le(long_wav + 40,8000 * 31,4);
        memset(long_wav + 44,192,8000 * 31);
        *resource = (sulfur_asset_resource){.data = long_wav,.size = sizeof(long_wav)};
        *location = (sulfur_asset_location){.resolved = "https://example.test/models/long.wav",
            .effective = "https://example.test/models/long.wav"};
        return SULFUR_STATUS_SUCCESS;
    }
    const bool quiet = strcmp(reference,"quiet.wav") == 0;
    if ((!quiet && strcmp(reference,"tone.wav") != 0) || sizeof(tone_wav) > max_bytes) {
        snprintf(location->failure_reason,sizeof(location->failure_reason),"Not found");
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    memcpy(tone_wav,"RIFF",4);
    put_le(tone_wav + 4,sizeof(tone_wav) - 8,4);
    memcpy(tone_wav + 8,"WAVEfmt ",8);
    put_le(tone_wav + 16,16,4);
    put_le(tone_wav + 20,1,2);
    put_le(tone_wav + 22,1,2);
    put_le(tone_wav + 24,48000,4);
    put_le(tone_wav + 28,96000,4);
    put_le(tone_wav + 32,2,2);
    put_le(tone_wav + 34,16,2);
    memcpy(tone_wav + 36,"data",4);
    put_le(tone_wav + 40,4800 * 2,4);
    for (size_t i = 0; i < 4800; ++i) put_le(tone_wav + 44 + 2 * i,quiet ? 4096 : 16384,2);
    *resource = (sulfur_asset_resource){.data = tone_wav,.size = sizeof(tone_wav)};
    *location = (sulfur_asset_location){.resolved = "https://example.test/models/tone.wav",
        .effective = "https://example.test/models/tone.wav"};
    return SULFUR_STATUS_SUCCESS;
}

static void stereo_energy(sulfur_audio_renderer *renderer, uint64_t frame, double *left, double *right)
{
    static float samples[2][1024];
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = 48000,.channel_count = 2,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .planes = {samples[0],samples[1]},.frames = 1024};
    assert_int_equal(sulfur_audio_renderer_render(renderer,frame,&view),SULFUR_STATUS_SUCCESS);
    *left = *right = 0;
    for (size_t i = 0; i < 1024; ++i) {
        *left += (double)samples[0][i] * samples[0][i];
        *right += (double)samples[1][i] * samples[1][i];
    }
}

static sulfur_status supply_test_capture(void *user,const char *device,sulfur_audio_stream **stream)
{
    assert_string_equal(device,"fixture");
    *stream = user;
    return SULFUR_STATUS_SUCCESS;
}

static void test_x3d_sound_graph(void **state)
{
    (void)state;
    const char *const scenes[] = {
        ("<AudioDestination DEF='Output' mediaDeviceID='fixture' channelCountMode='EXPLICIT' maxChannelCount='2'>"
        "<SpatialSound location='3 0 0' distanceModel='LINEAR' referenceDistance='1' maxDistance='5'>"
        "<BufferAudioSource DEF='Buffer' numberOfChannels='2' sampleRate='8000' buffer='0 1 1 0 0 1 1 0' loop='true' "
        "loopStart='0.000125' loopEnd='0.000375'/></SpatialSound></AudioDestination>"
        "<Transform translation='0 0 1'><ListenerPointSource position='0 0 1' gain='1' trackCurrentView='false'/></Transform>"
        "<TimeSensor DEF='Timer'/><BooleanFilter DEF='Filter'/>"
        "<ROUTE fromNode='Buffer' fromField='bufferDuration' toNode='Timer' toField='cycleInterval'/>"
        "<ROUTE fromNode='Output' fromField='isActive' toNode='Filter' toField='set_boolean'/>"),
        ("<AudioDestination DEF='Output'><OscillatorSource frequency='440'>"
        "<PeriodicWave type='CUSTOM' optionsReal='0 0' optionsImag='0 1'/></OscillatorSource></AudioDestination>"),
        ("<AudioDestination DEF='Output'><MicrophoneSource mediaDeviceID='fixture'/></AudioDestination>"),
        ("<AudioDestination DEF='Output'><BufferAudioSource url='&quot;tone.wav&quot;' loop='true'/></AudioDestination>"),
        "<AudioDestination DEF='Output'><MicrophoneSource mediaDeviceID='fixture'/></AudioDestination>",
    };
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_tone};
    sulfur_audio_layout stereo;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO,&stereo),SULFUR_STATUS_SUCCESS);
    sulfur_audio_context *context;
    assert_int_equal(sulfur_audio_context_create(&context),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context,sulfur_audio_offline_backend()),SULFUR_STATUS_SUCCESS);
    const sulfur_audio_capture_description capture_desc = {.format = {.layout = SULFUR_AUDIO_PLANAR,
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,.sample_rate = 48000,.channel_count = 2,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},.queue_frames = 1024};
    sulfur_audio_stream *capture;
    assert_int_equal(sulfur_audio_capture_create(context,&capture_desc,&capture),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(capture),SULFUR_STATUS_SUCCESS);
    float input[2][1024] = {0};
    for (size_t i = 0; i < 1024; ++i) input[0][i] = 0.5f;
    const sulfur_audio_buffer_view captured = {.format = capture_desc.format,
        .planes = {input[0],input[1]},.frames = 1024};

    for (size_t i = 0; i < sizeof(scenes)/sizeof(scenes[0]); ++i) {
        char xml[1024];
        snprintf(xml,sizeof(xml),"<X3D profile='Full' version='4.0'><Scene>%s</Scene></X3D>",scenes[i]);
        sulfur_x3d_document *document;
        assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
        const uint32_t output = sulfur_x3d_find_def(document,"Output")->id;
        sulfur_x3d *model;
        assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
        sulfur_x3d_document_destroy(document);
        assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
        sulfur_scene_instance *instance;
        assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
        sulfur_x3d_runtime *runtime;
        assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
        sulfur_audio_renderer *renderer;
        assert_int_equal(sulfur_audio_renderer_create(&stereo,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
        const sulfur_x3d_audio_configuration audio = {.renderer = renderer,.sample_rate = 48000,.time_origin = 10,
            .destination_device_id = "fixture",.capture = i == 4 ? NULL : supply_test_capture,.capture_user = capture};
        sulfur_x3d_runtime_trace(runtime,true);
        assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&audio),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
        double left, right;

        if (i == 2) {
            stereo_energy(renderer,0,&left,&right);
            assert_true(left == 0 && right == 0);
            assert_int_equal(sulfur_audio_offline_capture(capture,&captured),SULFUR_STATUS_SUCCESS);
            stereo_energy(renderer,1024,&left,&right);
            assert_true(left > 100 && right == 0);
            stereo_energy(renderer,2048,&left,&right);
            assert_true(left == 0 && right == 0);
        } else if (i == 4) {
            size_t count = 0;
            const sulfur_x3d_document_diagnostic *diagnostics = sulfur_x3d_runtime_diagnostics(runtime,&count,NULL,NULL);
            assert_int_equal(count,1);
            assert_string_equal(diagnostics[0].node,"MicrophoneSource");
            assert_string_equal(diagnostics[0].field,"mediaDeviceID");
            stereo_energy(renderer,0,&left,&right);
            assert_true(left == 0 && right == 0);
        } else {
            stereo_energy(renderer,0,&left,&right);
            assert_true(right > 1);
            if (i == 0) {
                const sulfur_x3d_route_trace *duration = sulfur_x3d_runtime_get_trace(runtime,0);
                assert_int_equal(duration->deliveries,1);
                assert_float_equal(duration->value[0],0.0005,1e-9);
                const sulfur_x3d_route_trace *active = sulfur_x3d_runtime_get_trace(runtime,1);
                assert_int_equal(active->deliveries,1);
                assert_float_equal(active->value[0],1,0);
                sulfur_audio_listener listener;
                assert_int_equal(sulfur_audio_renderer_get_listener(renderer,&listener),SULFUR_STATUS_SUCCESS);
                assert_float_equal(listener.position.z,2,1e-6);
                assert_true(right > 4 * left);
            } else {
                assert_float_equal(left,right,1e-6);
            }
        }
        assert_int_equal(sulfur_x3d_runtime_step(runtime,10.05,1),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_send(runtime,0,output,"enabled",SULFUR_X3D_SFBOOL,(const double[]){0},1),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_step(runtime,10.064,1),SULFUR_STATUS_SUCCESS);
        if (i == 0) {
            const sulfur_x3d_route_trace *active = sulfur_x3d_runtime_get_trace(runtime,1);
            assert_int_equal(active->deliveries,2);
            assert_float_equal(active->value[0],0,0);
        }
        stereo_energy(renderer,3072,&left,&right);
        stereo_energy(renderer,4096,&left,&right);
        assert_true(left == 0 && right == 0);
        sulfur_x3d_runtime_destroy(runtime);
        sulfur_audio_renderer_destroy(renderer);
        sulfur_scene_instance_destroy(instance);
        sulfur_x3d_destroy(model);
    }
    sulfur_audio_stream_destroy(capture);
    sulfur_audio_context_destroy(context);
}

static void test_x3d_audio_processing(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<ChannelSplitter DEF='Split'>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='2' buffer='0.5 0 0 0 0.125 0 0 0' startTime='10'/>"
        "<ChannelSelector DEF='Left' containerField='outputs'/>"
        "<Gain DEF='Right' containerField='outputs' gain='-2'/>"
        "</ChannelSplitter><AudioDestination>"
        "<Delay DEF='Delay' delayTime='0.0078125' maxDelayTime='0.01'>"
        "<ChannelMerger DEF='Merge'><Gain USE='Right'/><ChannelSelector USE='Left'/></ChannelMerger>"
        "</Delay></AudioDestination></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_audio_configuration audio = {.renderer = renderer,.sample_rate = 48000,.time_origin = 10};
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&audio),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    size_t count;
    assert_int_equal(sulfur_audio_renderer_element_count(renderer,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,1);
    sulfur_x3d_runtime_diagnostics(runtime,&count,NULL,NULL);
    assert_int_equal(count,0);

    float samples[2][512];
    const sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,.sample_rate = 48000,.channel_count = 2,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .planes = {samples[0],samples[1]},.frames = 512};
    assert_int_equal(sulfur_audio_renderer_render(renderer,0,&view),SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < 512; ++i) {
        assert_float_equal(samples[0][i],i == 375 ? -0.25f : 0.f,1e-6);
        assert_float_equal(samples[1][i],i == 375 ? 0.5f : 0.f,1e-6);
    }
    sulfur_x3d_runtime_destroy(runtime);
    assert_int_equal(sulfur_audio_renderer_element_count(renderer,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,0);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);

    const char filter[] = "<X3D profile='Full' version='4.0'><Scene><AudioDestination>"
        "<BiquadFilter DEF='Filter' type='HIGHPASS' frequency='2000' qualityFactor='1' pauseTime='10.011'>"
        "<Gain DEF='Gain' gain='0.5'>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='1' buffer='0.5 0.5 0.5 0.5' loop='true'/>"
        "</Gain></BiquadFilter></AudioDestination><BooleanFilter DEF='Paused'/>"
        "<ROUTE fromNode='Filter' fromField='isPaused' toNode='Paused' toField='set_boolean'/></Scene></X3D>";
    assert_int_equal(load(filter,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t gain = sulfur_x3d_find_def(document,"Gain")->id;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){
        .renderer = renderer,.sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_route(model,0)->status,SULFUR_X3D_ROUTE_ACTIVE);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_render(renderer,0,&view),SULFUR_STATUS_SUCCESS);
    assert_true(fabsf(samples[0][0]) > 0.01f);
    assert_float_equal(samples[0][511],0.f,1e-6);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.011,1),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_route_trace *pause = sulfur_x3d_runtime_get_trace(runtime,0);
    assert_int_equal(pause->deliveries,1);
    assert_float_equal(pause->value[0],1,0);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,gain,"gain",SULFUR_X3D_SFFLOAT,
        (const double[]){-0.5},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.012,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_render(renderer,576,&view),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0][511],-0.25f,1e-6);
    assert_float_equal(samples[1][511],-0.25f,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

struct test_audio_streams {
    sulfur_audio_stream *input, *output, *alternate_input, *alternate_output;
};

static sulfur_status supply_test_stream(void *user,bool output,const char *device,const char *const *ids,
    size_t count,sulfur_audio_stream **stream)
{
    const struct test_audio_streams *streams = user;
    assert_int_equal(count,1);
    const bool alternate = strcmp(ids[0],output ? "alternate-output" : "alternate-input") == 0;
    if (!alternate) assert_string_equal(ids[0],output ? "processed" : "raw");
    if (output) assert_string_equal(device,"fixture");
    else assert_null(device);
    *stream = output ? (alternate ? streams->alternate_output : streams->output) :
        (alternate ? streams->alternate_input : streams->input);
    return SULFUR_STATUS_SUCCESS;
}

static void test_x3d_audio_stream_processing(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<StreamAudioDestination DEF='RemoteOutput' mediaDeviceID='fixture' streamIdentifier='&quot;processed&quot;'>"
        "<Analyser DEF='Spectrum' fftSize='32' minDecibels='-100' maxDecibels='0'>"
        "<DynamicsCompressor threshold='0' ratio='1' knee='0'>"
        "<Convolver buffer='1 0.5'><WaveShaper curve='-0.5 0 0.5'>"
        "<StreamAudioSource DEF='RemoteInput' streamIdentifier='&quot;raw&quot;'/>"
        "</WaveShaper></Convolver></DynamicsCompressor></Analyser></StreamAudioDestination></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node_ref remote_input = {0,sulfur_x3d_find_def(document,"RemoteInput")->id};
    const sulfur_x3d_node_ref remote_output = {0,sulfur_x3d_find_def(document,"RemoteOutput")->id};
    const sulfur_x3d_node_ref spectrum = {0,sulfur_x3d_find_def(document,"Spectrum")->id};
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,4,&renderer),SULFUR_STATUS_SUCCESS);

    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context,sulfur_audio_offline_backend()),SULFUR_STATUS_SUCCESS);
    const sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = 48000,.channel_count = 1,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}};
    struct test_audio_streams streams;
    assert_int_equal(sulfur_audio_capture_create(context,&(const sulfur_audio_capture_description){
        .format = format,.queue_frames = 1024},&streams.input),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_playback_create(context,&(const sulfur_audio_playback_description){
        .format = format,.queue_frames = 1024},&streams.output),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(streams.input),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(streams.output),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_capture_create(context,&(const sulfur_audio_capture_description){
        .format = format,.queue_frames = 1024},&streams.alternate_input),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_playback_create(context,&(const sulfur_audio_playback_description){
        .format = format,.queue_frames = 1024},&streams.alternate_output),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(streams.alternate_input),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(streams.alternate_output),SULFUR_STATUS_SUCCESS);
    float samples[1024];
    for (size_t i = 0; i < 1024; ++i) samples[i] = .5f;
    const sulfur_audio_buffer_view view = {.format = format,.planes = {samples},.frames = 1024};
    assert_int_equal(sulfur_audio_offline_capture(streams.input,&view),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_audio_configuration audio = {.renderer = renderer,.sample_rate = 48000,.time_origin = 10,
        .resolve_stream = supply_test_stream,.stream_user = &streams};
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&audio),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    size_t count;
    sulfur_x3d_runtime_diagnostics(runtime,&count,NULL,NULL);
    assert_int_equal(count,0);
    assert_int_equal(sulfur_audio_renderer_element_count(renderer,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,0);
    assert_int_equal(sulfur_x3d_runtime_render_streams(runtime,1024),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_offline_render(streams.output,&view),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[1023],.375f,1e-5);
    float history[32], bins[16];
    assert_int_equal(sulfur_x3d_runtime_analyser_data(runtime,spectrum,false,history,32),SULFUR_STATUS_SUCCESS);
    assert_float_equal(history[31],.375f,1e-5);
    assert_int_equal(sulfur_x3d_runtime_analyser_data(runtime,spectrum,true,bins,16),SULFUR_STATUS_SUCCESS);
    assert_true(isfinite(bins[0]) && bins[0] > bins[4]);
    for (size_t i = 0; i < 1024; ++i) samples[i] = .25f;
    assert_int_equal(sulfur_audio_offline_capture(streams.alternate_input,&view),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,remote_input,"streamIdentifier",SULFUR_X3D_MFSTRING,
        (const char *const[]){"alternate-input"},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,remote_output,"streamIdentifier",SULFUR_X3D_MFSTRING,
        (const char *const[]){"alternate-output"},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+1024./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_streams(runtime,1024),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_offline_render(streams.alternate_output,&view),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[1023],.1875f,1e-5);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_stream_destroy(streams.alternate_output);
    sulfur_audio_stream_destroy(streams.alternate_input);
    sulfur_audio_stream_destroy(streams.output);
    sulfur_audio_stream_destroy(streams.input);
    sulfur_audio_context_destroy(context);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_acoustic_properties(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<ListenerPointSource position='0 0 2'/>"
        "<Shape><Appearance><AcousticProperties DEF='Panel' absorption='1'/></Appearance><Box size='20 20 0.2'/></Shape>"
        "<SpatialSound location='0 0 -2' rolloffFactor='0'>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='1' buffer='0.5 0.5' loop='true'/>"
        "</SpatialSound></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t panel = sulfur_x3d_find_def(document,"Panel")->id;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_audio_configuration audio = {.renderer = renderer,.sample_rate = 48000,.time_origin = 10};
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&audio),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    double left, right;
    stereo_energy(renderer,0,&left,&right);
    assert_true(left + right < 1e-8);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.03,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,panel,"enabled",SULFUR_X3D_SFBOOL,
        (const double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.04,1),SULFUR_STATUS_SUCCESS);
    stereo_energy(renderer,2048,&left,&right);
    stereo_energy(renderer,3072,&left,&right);
    assert_true(left + right > 1);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_acoustic_reflections_and_reverb(void **state)
{
    (void)state;
    const char xml[] = START
        "<ListenerPointSource position='0 0 1'/>"
        "<Shape><Appearance><AcousticProperties absorption='0.4' diffuse='0.6'/></Appearance>"
        "<Box size='8 8 8'/></Shape>"
        "<SpatialSound location='0 0 -1' rolloffFactor='0'>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='1' startTime='10' buffer='1 0'/>"
        "</SpatialSound>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,1,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){
        .renderer = renderer,.sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    float samples[8192];
    const sulfur_audio_buffer_view view = {.format = {.layout = SULFUR_AUDIO_PLANAR,
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,.sample_rate = 48000,.channel_count = 1,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},.planes = {samples},.frames = 8192};
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,0,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0],1.f,1e-6);
    float early = 0.f, late = 0.f;
    for (size_t i = 384; i < 1300; ++i) early = fmaxf(early,fabsf(samples[i]));
    for (size_t i = 2000; i < 8192; ++i) late = fmaxf(late,fabsf(samples[i]));
    assert_true(early > 0.001f);
    assert_true(late > 0.0001f);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_live_audio_sources(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<AudioDestination><Gain DEF='Mix'>"
        "<BufferAudioSource DEF='Buffer' sampleRate='48000' numberOfChannels='1' "
        "buffer='0.125 0.25 0.5 0.75' playbackRate='-1' loop='true'/>"
        "</Gain></AudioDestination><Switch><BufferAudioSource DEF='Other' sampleRate='48000' "
        "numberOfChannels='1' buffer='-0.5 -0.5 -0.5 -0.5' loop='true'/></Switch>"
        "</Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t buffer = sulfur_x3d_find_def(document,"Buffer")->id;
    const sulfur_x3d_node_ref mix = {0,sulfur_x3d_find_def(document,"Mix")->id};
    const sulfur_x3d_node_ref other = {0,sulfur_x3d_find_def(document,"Other")->id};
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){
        .renderer = renderer,.sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    float samples[128];
    const sulfur_audio_buffer_view view = {.format = {.layout = SULFUR_AUDIO_PLANAR,
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,.sample_rate = 48000,.channel_count = 1,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},.planes = {samples},.frames = 128};
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,0,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0],0.75f,1e-6);
    assert_float_equal(samples[3],0.125f,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,buffer,"playbackRate",SULFUR_X3D_SFFLOAT,
        (const double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+128./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,128,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0],0,1e-6);
    assert_float_equal(samples[3],0,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,buffer,"buffer",SULFUR_X3D_MFFLOAT,
        (const double[]){0.25,0.25,0.25,0.25},4),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,buffer,"playbackRate",SULFUR_X3D_SFFLOAT,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+256./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,256,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[3],0.25f,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,mix,"children",SULFUR_X3D_MFNODE,&other,1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+384./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,384,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[3],-0.5f,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_movie_audio_and_waveform(void **state)
{
    (void)state;
    const char xml[] = START
        "<SpatialSound DEF='Speaker' rolloffFactor='0'><MovieTexture DEF='Movie' containerField='source' "
        "loop='true' url='&quot;tone.wav&quot;'/></SpatialSound>"
        "<AudioDestination DEF='Output' enabled='false'>"
        "<OscillatorSource DEF='Oscillator' frequency='0'><PeriodicWave type='SINE'/></OscillatorSource>"
        "<OscillatorSource enabled='false'><PeriodicWave DEF='Cosine' type='CUSTOM' optionsReal='0 1' optionsImag='0 0'/></OscillatorSource>"
        "</AudioDestination>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,&(sulfur_x3d_configuration){.resolve_relative = resolve_tone},NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node_ref movie = {0,sulfur_x3d_find_def(document,"Movie")->id};
    const sulfur_x3d_node_ref oscillator = {0,sulfur_x3d_find_def(document,"Oscillator")->id};
    const sulfur_x3d_node_ref cosine = {0,sulfur_x3d_find_def(document,"Cosine")->id};
    const uint32_t speaker = sulfur_x3d_find_def(document,"Speaker")->id;
    const uint32_t output = sulfur_x3d_find_def(document,"Output")->id;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){
        .renderer = renderer,.sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    float samples[128];
    const sulfur_audio_buffer_view view = {.format = {.layout = SULFUR_AUDIO_PLANAR,
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,.sample_rate = 48000,.channel_count = 1,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},.planes = {samples},.frames = 128};
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,0,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[127],0.5f,1e-5);
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,movie,"url",SULFUR_X3D_MFSTRING,
        (const char *const[]){"missing.wav","quiet.wav"},2),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+128./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,128,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[127],0.125f,1e-5);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,speaker,"enabled",SULFUR_X3D_SFBOOL,(const double[]){0},1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,output,"enabled",SULFUR_X3D_SFBOOL,(const double[]){1},1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,oscillator,"periodicWave",SULFUR_X3D_SFNODE,&cosine,1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+256./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,256,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[127],1.f,1e-5);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_feedback_and_stereo_convolution(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene><AudioDestination>"
        "<Convolver DEF='Impulse' normalize='false'><Gain DEF='Loop' gain='0.5'>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='2' buffer='1 0 1 0' startTime='10'/>"
        "<Delay DEF='Echo' delayTime='0.004' maxDelayTime='0.01'><Gain USE='Loop'/></Delay>"
        "</Gain></Convolver></AudioDestination></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node_ref delay = {0,sulfur_x3d_find_def(document,"Echo")->id};
    const sulfur_x3d_node_ref feedback = {0,sulfur_x3d_find_def(document,"Loop")->id};
    const sulfur_x3d_node_ref convolver = {0,sulfur_x3d_find_def(document,"Impulse")->id};
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&layout,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){
        .renderer = renderer,.sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    const sulfur_audio_format format = {.layout = SULFUR_AUDIO_PLANAR,.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .sample_rate = 48000,.channel_count = 2,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}};
    float left = 1.f, right = 0.25f;
    sulfur_audio_resource *impulse;
    assert_int_equal(sulfur_audio_resource_create(&(sulfur_audio_buffer_view){
        .format = format,.planes = {&left,&right},.frames = 1},&impulse),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_set_convolver_impulse(runtime,convolver,impulse,false),SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(impulse);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    size_t count;
    sulfur_x3d_runtime_diagnostics(runtime,&count,NULL,NULL);
    assert_int_equal(count,0);
    float samples[2][768];
    sulfur_audio_buffer_view view = {.format = format,.planes = {samples[0],samples[1]},.frames = 768};
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,0,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0][0],0.5f,1e-5);
    assert_float_equal(samples[1][0],0.125f,1e-5);
    float peak = 0.f;
    for (size_t i = 128; i < 768; ++i) peak = fmaxf(peak,fabsf(samples[0][i]));
    assert_true(peak > 0.1f);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,delay,"children",SULFUR_X3D_MFNODE,NULL,0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+768./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,768,&view,1),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0][767],0.f,1e-5);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,delay,"children",SULFUR_X3D_MFNODE,&feedback,1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+1536./48000,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_diagnostics(runtime,&count,NULL,NULL);
    assert_int_equal(count,0);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_listener_outputs_and_priority(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<ListenerPointSource position='0 0 0'/>"
        "<ListenerPointSource DEF='Second' position='0 0 3.43' gain='2' dopplerEnabled='true'/>"
        "<SpatialSound DEF='FirstSound' priority='0.1' rolloffFactor='0'>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='1' buffer='-0.25 -0.25' loop='true'/>"
        "</SpatialSound><SpatialSound priority='0.8' rolloffFactor='0'>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='1' buffer='0.25 0.25' loop='true'/>"
        "</SpatialSound></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node_ref second = {0,sulfur_x3d_find_def(document,"Second")->id};
    const uint32_t first = sulfur_x3d_find_def(document,"FirstSound")->id;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO,&layout),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderers[2];
    for (size_t i = 0; i < 2; ++i)
        assert_int_equal(sulfur_audio_renderer_create(&layout,48000,1,&renderers[i]),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){
        .renderer = renderers[0],.sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_add_audio_listener(runtime,second,renderers[1]),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    sulfur_audio_listener listener;
    assert_int_equal(sulfur_audio_renderer_get_listener(renderers[1],&listener),SULFUR_STATUS_SUCCESS);
    assert_float_equal(listener.position.z,3.43,1e-6);
    float samples[2][1024];
    const sulfur_audio_format format = {.layout = SULFUR_AUDIO_PLANAR,.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .sample_rate = 48000,.channel_count = 1,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}};
    const sulfur_audio_buffer_view views[] = {{.format = format,.planes = {samples[0]},.frames = 1024},
        {.format = format,.planes = {samples[1]},.frames = 1024}};
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,0,views,2),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0][0],0.25f,1e-6);
    assert_float_equal(samples[1][0],0.f,1e-6);
    assert_float_equal(samples[1][1023],0.5f,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,first,"priority",SULFUR_X3D_SFFLOAT,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10+1024./48000,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_render_audio(runtime,1024,views,2),SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0][1023],-0.25f,1e-6);
    assert_float_equal(samples[1][1023],-0.5f,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    for (size_t i = 0; i < 2; ++i) sulfur_audio_renderer_destroy(renderers[i]);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_sound_audio_clip(void **state)
{
    (void)state;
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_tone};
    const char xml[] = "<X3D profile='Immersive' version='3.3'><Scene><Viewpoint position='0 0 10'/>"
        "<Transform translation='3 0 0'><Sound DEF='Speaker' minFront='5' minBack='5' maxFront='50' maxBack='50' "
        "priority='1'><AudioClip DEF='Tone' description='Tone' loop='true' "
        "url='&quot;missing.wav&quot; &quot;tone.wav&quot;'/></Sound></Transform></Scene></X3D>";
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count,0);
    assert_int_equal(info->diagnostic_count,1);
    assert_true(info->diagnostics[0].recovered);
    assert_int_equal(info->diagnostics[0].kind,SULFUR_X3D_DIAGNOSTIC_IO);
    assert_string_equal(info->diagnostics[0].node,"AudioClip");

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout stereo;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO,&stereo),SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_renderer_create(&stereo,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_audio_configuration audio = {.renderer = renderer,.sample_rate = 48000,.time_origin = 10};
    assert_int_equal(sulfur_x3d_runtime_enable_audio(NULL,&audio),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){.sample_rate = 48000}),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&audio),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&audio),SULFUR_STATUS_INVALID_ARGUMENT);
    size_t elements = 0;
    assert_int_equal(sulfur_audio_renderer_element_count(renderer,&elements),SULFUR_STATUS_SUCCESS);
    assert_int_equal(elements,0);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_element_count(renderer,&elements),SULFUR_STATUS_SUCCESS);
    assert_int_equal(elements,1);
    double left, right;
    stereo_energy(renderer,0,&left,&right);
    assert_true(right > 0 && right > 4 * left);
    stereo_energy(renderer,48000,&left,&right);
    assert_true(right > 0);

    sulfur_x3d_runtime_destroy(runtime);
    assert_int_equal(sulfur_audio_renderer_element_count(renderer,&elements),SULFUR_STATUS_SUCCESS);
    assert_int_equal(elements,0);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);

    assert_int_equal(load("<X3D profile='Immersive' version='3.3'><Scene><Sound intensity='2' minFront='4' maxFront='2'>"
        "<AudioClip pitch='0' url='&quot;missing.wav&quot;'/><MovieTexture/></Sound></Scene></X3D>",&config,NULL,&document),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count,1);
    assert_string_equal(info->first_unsupported.node, "MovieTexture");
    bool movie = false;
    for (size_t i = 0; i < info->diagnostic_count; ++i) {
        movie |= strcmp(info->diagnostics[i].node,"MovieTexture") == 0;
    }
    assert_true(movie);
    sulfur_x3d_destroy(model);

    const char events[] = "<X3D profile='Immersive' version='4.0'><Scene><Viewpoint position='0 0 10'/>"
        "<Sound DEF='Speaker' location='3 0 0' minFront='5' minBack='5' maxFront='50' maxBack='50'>"
        "<AudioClip DEF='Clip' url='&quot;tone.wav&quot;'/></Sound><TimeSensor DEF='Timer'/><BooleanFilter DEF='Filter'/>"
        "<ROUTE fromNode='Clip' fromField='duration_changed' toNode='Timer' toField='cycleInterval'/>"
        "<ROUTE fromNode='Clip' fromField='isActive' toNode='Filter' toField='set_boolean'/></Scene></X3D>";
    assert_int_equal(load(events,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t clip = sulfur_x3d_find_def(document,"Clip")->id;
    const uint32_t speaker = sulfur_x3d_find_def(document,"Speaker")->id;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    for (uint32_t i = 0; i < sulfur_x3d_route_count(model); ++i)
        assert_int_equal(sulfur_x3d_get_route(model,i)->status,SULFUR_X3D_ROUTE_ACTIVE);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_audio_renderer_create(&stereo,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){.renderer = renderer,
        .sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_route_trace *duration = sulfur_x3d_runtime_get_trace(runtime,0);
    assert_int_equal(duration->deliveries,1);
    assert_float_equal(duration->value[0],0.1,1e-9);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,1)->deliveries,0);
    stereo_energy(renderer,0,&left,&right);
    assert_true(left == 0 && right == 0);

    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,clip,"startTime",SULFUR_X3D_SFTIME,(const double[]){10.5},1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,clip,"pitch",SULFUR_X3D_SFFLOAT,(const double[]){2},1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.5,1),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_route_trace *active = sulfur_x3d_runtime_get_trace(runtime,1);
    assert_int_equal(active->deliveries,1);
    assert_float_equal(active->value[0],1,0);
    double started_left, started_right;
    stereo_energy(renderer,24000,&started_left,&started_right);
    assert_true(started_right > 4 * started_left);

    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,speaker,"location",SULFUR_X3D_SFVEC3F,(const double[]){-3,0,0},3),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,speaker,"intensity",SULFUR_X3D_SFFLOAT,(const double[]){2},1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.51,1),SULFUR_STATUS_SUCCESS);
    stereo_energy(renderer,24000+1024,&left,&right);
    assert_true(left > 4 * right);

    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.56,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(active->deliveries,2);
    assert_float_equal(active->value[0],0,0);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);

    const char streamed[] = "<X3D profile='Immersive' version='4.0'><Scene><Viewpoint position='0 0 10'/>"
        "<Sound location='3 0 0' minFront='5' minBack='5' maxFront='50' maxBack='50'>"
        "<AudioClip DEF='Long' startTime='10' url='&quot;long.wav&quot;'/></Sound><TimeSensor DEF='Timer'/>"
        "<ROUTE fromNode='Long' fromField='duration_changed' toNode='Timer' toField='cycleInterval'/></Scene></X3D>";
    assert_int_equal(load(streamed,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->diagnostic_count,0);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_audio_renderer_create(&stereo,48000,4,&renderer),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_enable_audio(runtime,&(sulfur_x3d_audio_configuration){.renderer = renderer,
        .sample_rate = 48000,.time_origin = 10}),SULFUR_STATUS_SUCCESS);
    for (unsigned step = 0; step <= 12; ++step) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime,10 + step * 0.5,1),SULFUR_STATUS_SUCCESS);
        stereo_energy(renderer,step * 24000,&left,&right);
        assert_true(right > 100 && right > 4 * left);
    }
    duration = sulfur_x3d_runtime_get_trace(runtime,0);
    assert_int_equal(duration->deliveries,1);
    assert_float_equal(duration->value[0],31,1e-9);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_interpolator_nodes(void **state)
{
    (void)state;
    const char xml[] = OPEN_X3D "<head><unit category='angle' name='degrees' conversionFactor='0.0174532925199433'/></head><Scene>"
        "<ScalarInterpolator DEF='Scalar' key='-1 0 0 2' keyValue='2 4 8 12'/>"
        "<Group><ScalarInterpolator USE='Scalar'/></Group>"
        "<PositionInterpolator key='0 2' keyValue='0 2 4 8 6 0'/>"
        "<PositionInterpolator2D key='0 2' keyValue='0 2 8 6'/>"
        "<OrientationInterpolator key='0 2' keyValue='0 0 0 0 0 1 0 90'/>"
        "<ColorInterpolator key='0 2' keyValue='1 0 0 0 1 0'/>"
        "<CoordinateInterpolator key='0 2' keyValue='0 2 4 1 3 5 8 6 0 9 7 1'/>"
        "<CoordinateInterpolator2D key='0 2' keyValue='0 2 1 3 8 6 9 7'/>"
        "<NormalInterpolator key='0 2' keyValue='1 0 0 0 0 1 0 1 0 0 0 -1'/>"
        "<SplineScalarInterpolator key='0 2' keyValue='0 8' keyVelocity='4 0'/>"
        "<SplinePositionInterpolator key='0 2' keyValue='0 2 4 8 6 0' keyVelocity='4 2 -2 0 0 0'/>"
        "<SplinePositionInterpolator2D key='0 2' keyValue='0 2 8 6' keyVelocity='4 2 0 0'/>"
        "<SquadOrientationInterpolator key='0 2' keyValue='0 1 0 0 0 1 0 90'/>"
        "<EaseInEaseOut key='0 2' easeInEaseOut='0 1 0 0'/>"
        "<NurbsPositionInterpolator order='2' knot='0 0 2 2'>"
        "<Coordinate DEF='Curve' point='0 0 0 4 0 0'/></NurbsPositionInterpolator>"
        "<NurbsOrientationInterpolator order='2' knot='0 0 2 2'>"
        "<Coordinate USE='Curve'/></NurbsOrientationInterpolator>"
        "<NurbsSurfaceInterpolator uOrder='2' vOrder='2' uDimension='2' vDimension='2' uKnot='0 0 2 2'>"
        "<CoordinateDouble point='0 0 0 4 0 0 0 4 0 4 4 0'/></NurbsSurfaceInterpolator>"
        "<ScalarInterpolator DEF='Empty'/>"
        "<ROUTE fromNode='Scalar' fromField='value_changed' toNode='Empty' toField='set_fraction'/>"
        END;
    const struct {
        sulfur_x3d_field_type type;
        unsigned size;
        float values[6];
    } expected[] = {
        {SULFUR_X3D_SFFLOAT, 1, {10}},
        {SULFUR_X3D_SFVEC3F, 3, {4,4,2}},
        {SULFUR_X3D_SFVEC2F, 2, {4,4}},
        {SULFUR_X3D_SFROTATION, 4, {0,1,0,45}},
        {SULFUR_X3D_SFCOLOR, 3, {1,1,0}},
        {SULFUR_X3D_MFVEC3F, 6, {4,4,2,5,5,3}},
        {SULFUR_X3D_MFVEC2F, 4, {4,4,5,5}},
        {SULFUR_X3D_MFVEC3F, 6, {.7071068f,.7071068f,0,0,1,0}},
        {SULFUR_X3D_SFFLOAT, 1, {4.5f}},
        {SULFUR_X3D_SFVEC3F, 3, {4.5f,4.25f,1.75f}},
        {SULFUR_X3D_SFVEC2F, 2, {4.5f,4.25f}},
        {SULFUR_X3D_SFROTATION, 4, {0,1,0,45}},
        {SULFUR_X3D_SFFLOAT, 1, {.25f}},
        {SULFUR_X3D_SFVEC3F, 3, {2,0,0}},
        {SULFUR_X3D_SFROTATION, 4, {0,1,0,90}},
        {SULFUR_X3D_SFVEC3F, 3, {2,1,0}},
    };
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d_document *document = NULL;
    assert_int_equal(load(xml, NULL, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_find_field(document, 0, "key")->type, SULFUR_X3D_MFFLOAT);
    assert_int_equal(sulfur_x3d_find_field(document, 0, "keyValue")->type, SULFUR_X3D_MFFLOAT);
    sulfur_x3d *model = NULL;
    assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_interpolator_count(model), 17);
    const sulfur_x3d_scene_information *scene = sulfur_x3d_get_scene_information(model);
    assert_int_equal(scene->unsupported_count, 0);
    assert_int_equal(sulfur_x3d_route_count(model),1);
    assert_int_equal(sulfur_x3d_get_route(model,0)->status,SULFUR_X3D_ROUTE_ACTIVE);
    uint32_t use_index;
    assert_int_equal(sulfur_x3d_find_interpolator(model, 0, 2, &use_index), SULFUR_STATUS_SUCCESS);
    assert_int_equal(use_index, 0);
    assert_string_equal(sulfur_x3d_get_interpolator(model, 0)->def, "Scalar");
    sulfur_x3d_document_destroy(document);
    sulfur_scene_instance *first = NULL, *second = NULL;
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_interpolator_result result;
    const sulfur_vec2f fraction = {1,.25f};
    for (uint32_t i = 0; i < sizeof(expected)/sizeof(expected[0]); ++i) {
        assert_int_equal(sulfur_x3d_interpolator_sample(model, first, i, fraction, 123.5), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_interpolator_get_result(model, first, i, &result), SULFUR_STATUS_SUCCESS);
        assert_true(result.has_event);
        assert_float_equal(result.timestamp, 123.5, 0);
        assert_int_equal(result.type, expected[i].type);
        assert_int_equal(result.count*result.components, expected[i].size);
        for (unsigned j = 0; j < expected[i].size; ++j) {
            assert_float_equal(result.values[j], expected[i].values[j], .0001f);
        }
    }
    assert_true(result.has_normal);
    assert_float_equal(result.normal.z, 1, .0001f);
    const sulfur_x3d_interpolator_information *surface = sulfur_x3d_get_interpolator(model, 15);
    assert_int_equal(surface->input_type, SULFUR_X3D_SFVEC2F);
    assert_int_equal(surface->normal_type, SULFUR_X3D_SFVEC3F);
    assert_string_equal(surface->normal_field, "normal_changed");
    assert_string_equal(surface->output_field, "position_changed");
    assert_string_equal(sulfur_x3d_get_interpolator(model, 12)->output_field, "modifiedFraction_changed");

    assert_int_equal(sulfur_x3d_interpolator_get_result(model, second, 0, &result), SULFUR_STATUS_SUCCESS);
    assert_false(result.has_event);
    assert_float_equal(result.values[0], 2, 0);
    assert_int_equal(sulfur_x3d_interpolator_sample(model, second, use_index, (sulfur_vec2f){0,0}, 21), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, second, 0, &result), SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.values[0], 8, 0);
    assert_float_equal(result.timestamp, 21, 0);
    const float *output = result.values;
    assert_int_equal(sulfur_x3d_interpolator_sample(model, second, 0, (sulfur_vec2f){NAN,0}, 22), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, second, 0, &result), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(result.values, output);
    assert_float_equal(result.timestamp, 21, 0);
    assert_int_equal(sulfur_x3d_interpolator_sample(model, second, 0, (sulfur_vec2f){-999,0}, 22), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, second, 0, &result), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(result.values, output);
    assert_float_equal(result.values[0], 2, 0);

    sulfur_x3d_interpolator_values edit = {.key_count = 2, .value_count = 2, .keys = (double[]){1,0}, .values = (double[]){1,2}};
    assert_int_equal(sulfur_x3d_interpolator_replace(model, first, 0, &edit), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, first, 0, &result), SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.values[0], 10, 0);
    edit.key_count = edit.value_count = 65537;
    assert_int_equal(sulfur_x3d_interpolator_replace(model, first, 0, &edit), SULFUR_STATUS_INVALID_RANGE);
    edit = (sulfur_x3d_interpolator_values){.key_count = 1,.value_count = 1,.keys = (double[]){7},.values = (double[]){99}};
    assert_int_equal(sulfur_x3d_interpolator_replace(model, first, 0, &edit), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_interpolator_sample(model, first, 0, fraction, 33), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, first, 0, &result), SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.values[0], 99, 0);
    assert_int_equal(result.key_count, 1);
    assert_int_equal(sulfur_x3d_interpolator_sample(model, second, 16, fraction, 44), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, second, 16, &result), SULFUR_STATUS_SUCCESS);
    assert_false(result.has_event);
    assert_float_equal(result.values[0], 0, 0);

    sulfur_vec3d controls[] = {{0,0,0},{0,4,0}};
    sulfur_nurbs_surface curve = {.u = {(double[]){0,0,2,2},2,2,4}, .control_points = controls};
    assert_int_equal(sulfur_x3d_interpolator_replace_nurbs(model, first, 13, &curve), SULFUR_STATUS_SUCCESS);
    controls[1].y = NAN;
    assert_int_equal(sulfur_x3d_interpolator_replace_nurbs(model, first, 13, &curve), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_interpolator_sample(model, first, 13, fraction, 45), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, first, 13, &result), SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.values[1], 2, 0);
    sulfur_scene_instance_reset(first);
    assert_int_equal(sulfur_x3d_interpolator_get_result(model, first, 0, &result), SULFUR_STATUS_SUCCESS);
    assert_false(result.has_event);
    assert_float_equal(result.values[0], 2, 0);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_instance_destroy(second);
    sulfur_x3d_destroy(model);
}

static void test_invalid_interpolator_nodes(void **state)
{
    (void)state;
    const char *const scenes[] = {
        START "<ScalarInterpolator key='0 -1' keyValue='1 2'/>" END,
        START "<CoordinateInterpolator2D key='0 1' keyValue='0 0 1 0 0 1'/>" END,
        START "<OrientationInterpolator key='0' keyValue='0 0 0 1'/>" END,
        START "<NormalInterpolator key='0' keyValue='0 0 0'/>" END,
        START "<EaseInEaseOut key='0 1' easeInEaseOut='0 2 1 0'/>" END,
    };
    for (size_t i = 0; i < sizeof(scenes)/sizeof(scenes[0]); ++i) {
        sulfur_x3d_document *document = NULL;
        sulfur_x3d_document_diagnostic diagnostic;
        assert_int_equal(load(scenes[i], NULL, &diagnostic, &document), SULFUR_STATUS_SUCCESS);
        sulfur_x3d *model = NULL;
        assert_int_equal(sulfur_x3d_document_convert(document, &diagnostic, &model), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(model);
        assert_string_equal(diagnostic.field, "keyValue");
        sulfur_x3d_document_destroy(document);
    }
}

static void test_routes(void **state)
{
    (void)state;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    const char xml[] = START
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<TimeSensor DEF='Delayed' enabled='true'/>"
        "<PositionInterpolator DEF='Move' key='0 1' keyValue='0 0 0 10 0 0'/>"
        "<OrientationInterpolator DEF='Turn' key='0 1' keyValue='0 0 1 0 0 0 1 1.5707963'/>"
        "<ScalarInterpolator DEF='Fade' key='0 1' keyValue='0 1'/>"
        "<Transform DEF='Pose'><Shape><Appearance><Material DEF='Paint'/></Appearance><Box/></Shape></Transform>"
        "<Transform USE='Pose'/>"
        "<PointLight DEF='Light'/>"
        "<Viewpoint DEF='First'/><Viewpoint DEF='Second'/>"
        "<Background DEF='Sky'/><Fog DEF='Fog' visibilityRange='8'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Pose' toField='set_translation'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Pose' toField='translation'/>"
        "<ROUTE fromNode='Pose' fromField='translation_changed' toNode='Light' toField='set_location'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Turn' toField='set_fraction'/>"
        "<ROUTE fromNode='Turn' fromField='value_changed' toNode='Pose' toField='rotation'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Fade' toField='set_fraction'/>"
        "<ROUTE fromNode='Fade' fromField='value_changed' toNode='Paint' toField='transparency'/>"
        "<ROUTE fromNode='Fade' fromField='value_changed' toNode='Light' toField='intensity'/>"
        "<ROUTE fromNode='Clock' fromField='cycleTime' toNode='Delayed' toField='startTime'/>"
        "<ROUTE fromNode='Delayed' fromField='isActive' toNode='Second' toField='set_bind'/>"
        "<ROUTE fromNode='Second' fromField='isBound' toNode='Sky' toField='set_bind'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Paint' toField='diffuseColor'/>"
        "<ROUTE fromNode='Move' fromField='set_fraction' toNode='Light' toField='intensity'/>"
        "<ROUTE fromNode='Unknown' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Pose'/>"
        "<TouchSensor DEF='Touch'/>"
        "<ROUTE fromNode='Touch' fromField='touchTime' toNode='Delayed' toField='startTime'/>"
        END;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_route_count(model),17);
    assert_int_equal(sulfur_x3d_get_route(model,2)->status,SULFUR_X3D_ROUTE_DUPLICATE);
    for (uint32_t i = 12; i < 16; ++i) {
        assert_int_equal(sulfur_x3d_get_route(model,i)->status,SULFUR_X3D_ROUTE_INVALID);
        assert_true(sulfur_x3d_get_route(model,i)->diagnostic.line > 0);
    }
    assert_int_equal(sulfur_x3d_get_route(model,16)->status,SULFUR_X3D_ROUTE_ACTIVE);
    assert_int_equal(sulfur_x3d_resolve_event_field("Transform","scaleOrientation_changed",3,true)->type,SULFUR_X3D_SFROTATION);
    assert_null(sulfur_x3d_resolve_event_field("Transform","set_bboxSize",4,false));
    assert_null(sulfur_x3d_resolve_event_field("Viewpoint","set_nearDistance",3,false));
    const sulfur_x3d_binding shape = named_binding(document,model,"Pose");
    const sulfur_x3d_binding paint = named_binding(document,model,"Paint");
    const sulfur_x3d_binding light = named_binding(document,model,"Light");
    const sulfur_x3d_binding view = named_binding(document,model,"Second");
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t pose = sulfur_scene_next_occurrence(asset,shape.definition,UINT32_MAX);
    const uint32_t use = sulfur_scene_next_occurrence(asset,shape.definition,pose);
    sulfur_scene_instance *first,*second;
    assert_int_equal(sulfur_scene_instance_create(asset,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&second),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,first,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    for (unsigned i = 0; i <= 4; ++i) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime,.5*i,1),SULFUR_STATUS_SUCCESS);
        sulfur_mat4d world;
        assert_int_equal(sulfur_scene_instance_get_world_f64(first,pose,&world,NULL),SULFUR_STATUS_SUCCESS);
        assert_float_equal(world.m[3],2.5*i,.00001);
        assert_float_equal(world.m[0],cos(i*SULFUR_MATH_PI_F64/8),.00001);
        assert_int_equal(sulfur_scene_instance_get_world_f64(first,use,&world,NULL),SULFUR_STATUS_SUCCESS);
        assert_float_equal(world.m[3],2.5*i,.00001);
        assert_int_equal(sulfur_scene_instance_get_world_f64(second,pose,&world,NULL),SULFUR_STATUS_SUCCESS);
        assert_float_equal(world.m[3],0,.00001);
        const sulfur_mesh_material *material;
        assert_int_equal(sulfur_scene_instance_get_shared_material(first,paint.material,&material),SULFUR_STATUS_SUCCESS);
        assert_float_equal(material->opacity,1-.25*i,.00001);
        const sulfur_scene_light *lamp;
        assert_int_equal(sulfur_scene_instance_get_light(first,light.light,&lamp),SULFUR_STATUS_SUCCESS);
        assert_float_equal(lamp->position.x,2.5*i,.00001);
        assert_float_equal(lamp->intensity,.25*i,.00001);
    }
    assert_int_equal(sulfur_scene_instance_binding(first,SULFUR_SCENE_BIND_VIEWPOINT).occurrence,
        sulfur_scene_next_occurrence(asset,view.definition,UINT32_MAX));
    const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(runtime,1);
    assert_int_equal(trace->deliveries,5);
    assert_float_equal(trace->timestamp,2,0);
    assert_float_equal(trace->value[0],10,0);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,2)->deliveries,0);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_geometry_routes(void **state)
{
    (void)state;
    const char xml[] = START
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<CoordinateInterpolator DEF='Positions' key='0 1' keyValue='0 0 0 1 0 0 0 1 0  1 0 0 2 0 0 1 1 0'/>"
        "<NormalInterpolator DEF='Normals' key='0 1' keyValue='0 0 1  0 1 0'/>"
        "<Shape DEF='Triangle'><IndexedFaceSet coordIndex='0 1 2 -1' normalPerVertex='false'>"
        "<Coordinate DEF='Points' point='0 0 0 1 0 0 0 1 0'/><Normal DEF='Directions' vector='0 0 1'/>"
        "</IndexedFaceSet></Shape>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Positions' toField='set_fraction'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Normals' toField='set_fraction'/>"
        "<ROUTE fromNode='Positions' fromField='value_changed' toNode='Points' toField='point'/>"
        "<ROUTE fromNode='Normals' fromField='value_changed' toNode='Directions' toField='vector'/>"
        END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t id = named_binding(document,model,"Triangle").mesh;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    sulfur_scene_pick_hit hit;
    size_t picked;
    sulfur_rayd ray = {{.1,.1,2},{0,0,-1}};
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,3,NULL,NULL,&hit,1,&picked),SULFUR_STATUS_SUCCESS);
    assert_int_equal(picked,1);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,3,NULL,NULL,&hit,1,&picked),SULFUR_STATUS_SUCCESS);
    assert_int_equal(picked,0);
    ray.origin.x = .6;
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,3,NULL,NULL,&hit,1,&picked),SULFUR_STATUS_SUCCESS);
    assert_int_equal(picked,1);
    assert_float_equal(hit.normal.y,.7071068,1e-6);
    assert_float_equal(hit.normal.z,.7071068,1e-6);
    uint64_t revision;
    const sulfur_scene_mesh *edited = sulfur_scene_instance_mesh_resource(instance,id,&revision);
    assert_true(revision != 0);
    assert_ptr_equal(edited->geometry.indices,asset->meshes[id].geometry.indices);
    assert_float_equal(edited->geometry.bounds.box.min.x,.5,1e-6);
    assert_float_equal(edited->geometry.normals[0].y,.7071068,1e-6);
    assert_float_equal(edited->geometry.normals[0].z,.7071068,1e-6);
    assert_float_equal(asset->meshes[id].geometry.bounds.box.min.x,0,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_conformance_diagnostics(void **state)
{
    (void)state;
    static const char xml[] = START
        "<WorldInfo DEF='Document' title='A &quot;quoted&quot; title'><MetadataString name='kind' value='&quot;fixture&quot;'/></WorldInfo>"
        "<Group><WorldInfo USE='Document'/><Script DEF='Deferred'/></Group>"
        "<Shape DEF='Styled'><Appearance><LineProperties linewidthScaleFactor='2'/></Appearance>"
        "<LineSet vertexCount='2'><MetadataInteger name='layer' value='2'/>"
        "<Coordinate point='0 0 0 1 0 0'/></LineSet></Shape>"
        "<NavigationInfo DEF='Modes' type='&quot;UNKNOWN&quot; &quot;UNKNOWN&quot;'/>"
        END;
    const char *const source = "https://example.test/fixtures/diagnostics.x3d";
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,source,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count,2);
    assert_int_equal(info->diagnostic_count,2);
    assert_int_equal(info->dropped_diagnostic_count,0);
    assert_int_equal(info->diagnostics[0].kind,SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION);
    assert_string_equal(info->diagnostics[0].def,"Deferred");
    assert_int_equal(info->diagnostics[1].occurrences,2);
    assert_string_equal(info->diagnostics[1].field,"type");
    assert_string_equal(info->diagnostics[1].source,source);
    assert_string_equal(info->diagnostics[1].effective_url,source);
    assert_true(info->diagnostics[1].column > 0);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_float_equal(asset->nodes[first_occurrence(asset,named_binding(document,model,"Styled"))].line_width,2,1e-6);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_conformance_runtime_updates(void **state)
{
    (void)state;
    static const char xml[] = START
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<BooleanTrigger DEF='Activate'/><IntegerTrigger DEF='Choose' integerKey='1'/>"
        "<IntegerSequencer DEF='Sequence' key='0 .5' keyValue='0 1'/>"
        "<Switch DEF='Choice' whichChoice='0'><Group/><Group/></Switch>"
        "<Shape DEF='Sweep'><Extrusion DEF='Extrude'/></Shape>"
        "<Shape DEF='Patch'><NurbsPatchSurface uDimension='2' vDimension='2' uOrder='2' vOrder='2' uTessellation='2' vTessellation='2'"
        " uKnot='0 0 1 1' vKnot='0 0 1 1'><Coordinate DEF='Controls' point='0 0 0 1 0 0 0 1 0 1 1 0'/></NurbsPatchSurface></Shape>"
        "<Shape DEF='Curve'><NurbsCurve order='2' knot='0 0 1 1' tessellation='2'>"
        "<Coordinate DEF='CurveControls' containerField='controlPoint' point='0 0 0 0 1 0'/></NurbsCurve></Shape>"
        "<CoordinateInterpolator DEF='Path' key='0 1' keyValue='0 0 0 0 1 0 0 0 0 0 3 0'/>"
        "<CoordinateInterpolator DEF='Surface' key='0 1' keyValue='0 0 0 1 0 0 0 1 0 1 1 0 0 0 3 1 0 3 0 1 3 1 1 3'/>"
        "<Background DEF='Sky' skyColor='0 0 1'/><Background DEF='Other'/>"
        "<ProtoDeclare name='TerrainControl'><ProtoInterface><field name='samples' type='MFFloat' accessType='inputOnly'/></ProtoInterface>"
        "<ProtoBody><Shape><ElevationGrid xDimension='2' zDimension='2' height='0 0 0 0'>"
        "<IS><connect nodeField='set_height' protoField='samples'/></IS></ElevationGrid></Shape></ProtoBody></ProtoDeclare>"
        "<ProtoInstance name='TerrainControl' DEF='Terrain'/>"
        "<ROUTE fromNode='Activate' fromField='triggerTrue' toNode='Choose' toField='set_boolean'/>"
        "<ROUTE fromNode='Choose' fromField='triggerValue' toNode='Choice' toField='whichChoice'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Sequence' toField='set_fraction'/>"
        "<ROUTE fromNode='Sequence' fromField='value_changed' toNode='Choice' toField='whichChoice'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Path' toField='set_fraction'/>"
        "<ROUTE fromNode='Path' fromField='value_changed' toNode='Extrude' toField='set_spine'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Surface' toField='set_fraction'/>"
        "<ROUTE fromNode='Surface' fromField='value_changed' toNode='Controls' toField='set_point'/>"
        "<ROUTE fromNode='Sky' fromField='skyColor_changed' toNode='Other' toField='set_skyColor'/>"
        "<ROUTE fromNode='Path' fromField='value_changed' toNode='CurveControls' toField='set_point'/>"
        END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t sweep = named_binding(document,model,"Sweep").mesh;
    const uint32_t patch = named_binding(document,model,"Patch").mesh;
    const uint32_t curve = named_binding(document,model,"Curve").mesh;
    const uint32_t activate = sulfur_x3d_find_def(document,"Activate")->id;
    const uint32_t sky = sulfur_x3d_find_def(document,"Sky")->id;
    const uint32_t terrain = sulfur_x3d_find_def(document,"Terrain")->id;
    const uint32_t grid = asset->nodes[first_occurrence(asset,named_binding(document,model,"Terrain"))].mesh;
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,3)->deliveries,2);
    assert_float_equal(sulfur_scene_instance_mesh_resource(instance,sweep,NULL)->geometry.bounds.box.max.y,2,1e-6);
    assert_float_equal(sulfur_scene_instance_mesh_resource(instance,patch,NULL)->geometry.bounds.box.max.z,1.5,1e-6);
    const sulfur_mesh_asset *curve_geometry = &sulfur_scene_instance_mesh_resource(instance,curve,NULL)->geometry;
    assert_int_equal(curve_geometry->sections[0].topology, SULFUR_MESH_LINES);
    assert_float_equal(curve_geometry->bounds.box.max.y,2,1e-6);
    assert_float_equal(asset->meshes[curve].geometry.bounds.box.max.y,1,1e-6);
    assert_float_equal(asset->meshes[sweep].geometry.bounds.box.max.y,1,1e-6);
    assert_float_equal(asset->meshes[patch].geometry.bounds.box.max.z,0,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,activate,"set_triggerTime",SULFUR_X3D_SFTIME,
        (double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,sky,"set_skyColor",SULFUR_X3D_MFCOLOR,
        (double[]){.25,.5,.75},3),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,terrain,"samples",SULFUR_X3D_MFFLOAT,
        (double[]){0,0,0,4},4),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1.25,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,1)->deliveries,1);
    assert_float_equal(sulfur_x3d_runtime_get_trace(runtime,1)->timestamp,1,1e-6);
    assert_float_equal(sulfur_scene_instance_mesh_resource(instance,grid,NULL)->geometry.bounds.box.max.y,4,1e-6);
    sulfur_scene_environment atmosphere;
    assert_int_equal(sulfur_scene_instance_background(instance,&atmosphere),SULFUR_STATUS_SUCCESS);
    assert_true(atmosphere.source_revision != 0);
    assert_float_equal(atmosphere.source->backdrop->sky[0].color.y,.5,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_toggle_and_traditional_material_routes(void **state)
{
    (void)state;
    static const char xml[] = START
        "<Group><BooleanToggle DEF='Toggle' toggle='true'/></Group>"
        "<TimeSensor DEF='Clock' enabled='true'/><TimeSensor DEF='Driver' enabled='false'/><Shape><Appearance>"
        "<Material DEF='Paint' diffuseColor='.8 .4 .2'/></Appearance><Box/></Shape>"
        "<ScalarInterpolator DEF='Intensity' key='0 1' keyValue='.2 .8'/>"
        "<ColorInterpolator DEF='Tint' key='0 1' keyValue='0 0 0 .1 .6 .4'/>"
        "<ROUTE fromNode='Toggle' fromField='toggle_changed' toNode='Clock' toField='set_enabled'/>"
        "<ROUTE fromNode='Intensity' fromField='value_changed' toNode='Paint' toField='set_ambientIntensity'/>"
        "<ROUTE fromNode='Tint' fromField='value_changed' toNode='Paint' toField='set_specularColor'/>"
        "<ROUTE fromNode='Driver' fromField='fraction_changed' toNode='Intensity' toField='set_fraction'/>"
        "<ROUTE fromNode='Driver' fromField='fraction_changed' toNode='Tint' toField='set_fraction'/>"
        END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    const uint32_t toggle = sulfur_x3d_find_def(document, "Toggle")->id;
    const uint32_t intensity = sulfur_x3d_find_def(document, "Intensity")->id;
    const uint32_t tint = sulfur_x3d_find_def(document, "Tint")->id;
    const uint32_t paint = named_binding(document, model, "Paint").material;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model, instance, &runtime), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime, true);
    assert_int_equal(sulfur_x3d_runtime_step(runtime, 0, 1), SULFUR_STATUS_SUCCESS);
    const uint64_t initial_deliveries = sulfur_x3d_runtime_get_trace(runtime, 0)->deliveries;
    assert_int_equal(sulfur_x3d_runtime_send(runtime, 0, toggle, "set_boolean", SULFUR_X3D_SFBOOL,
        (double[]){0}, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime, 1, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime, 0)->deliveries, initial_deliveries);
    for (unsigned pulse = 0; pulse < 2; ++pulse) {
        assert_int_equal(sulfur_x3d_runtime_send(runtime, 0, toggle, "set_boolean", SULFUR_X3D_SFBOOL,
            (double[]){1}, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_step(runtime, 2 + pulse, 1), SULFUR_STATUS_SUCCESS);
        const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(runtime, 0);
        assert_int_equal(trace->deliveries, initial_deliveries + pulse + 1);
        assert_float_equal(trace->value[0], pulse, 1e-6);
    }
    assert_int_equal(sulfur_x3d_runtime_send(runtime, 0, intensity, "set_fraction", SULFUR_X3D_SFFLOAT,
        (double[]){1}, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime, 0, tint, "set_fraction", SULFUR_X3D_SFFLOAT,
        (double[]){1}, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime, 4, 1), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_material *material;
    assert_int_equal(sulfur_scene_instance_get_shared_material(instance, paint, &material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(material->ambient_intensity, .8, 1e-6);
    assert_float_equal(material->ambient.x, .64, 1e-6);
    assert_float_equal(material->specular.y, .6, 1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static sulfur_status route_inline_resolve(const char *source,const char *reference,size_t maximum,void *owner,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    (void)source;
    (void)owner;
    const char *const url = "https://example.test/animated-child.x3d";
    static const char xml[] = START
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<TimeSensor DEF='Control' enabled='false'/>"
        "<PositionInterpolator DEF='Move' key='0 1' keyValue='0 0 0 10 0 0'/>"
        "<Transform DEF='Moving'><Shape><Box/></Shape></Transform>"
        "<ROUTE fromNode='Control' fromField='isActive' toNode='Clock' toField='set_enabled'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Moving' toField='set_translation'/>"
        END;
    if (strcmp(reference,"child.x3d") != 0 || maximum < sizeof(xml)-1) return SULFUR_STATUS_TRANSFER_FAILED;
    *resource = (sulfur_asset_resource){.data=xml,.size=sizeof(xml)-1};
    *location = (sulfur_asset_location){.resolved = url,.effective = url};
    return SULFUR_STATUS_SUCCESS;
}

static void test_inline_routes(void **state)
{
    (void)state;
    const sulfur_x3d_configuration config = {.resolve_relative=route_inline_resolve};
    const char xml[] = START "<Inline DEF='One' url='&quot;child.x3d&quot;'/>"
        "<Inline DEF='Two' url='&quot;child.x3d&quot;'/><Inline USE='One'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_route_count(model),7);
    assert_int_equal(sulfur_x3d_get_route(model,0)->status,SULFUR_X3D_ROUTE_INVALID);
    const sulfur_x3d_route_information *left = sulfur_x3d_get_route(model,1), *right = sulfur_x3d_get_route(model,4);
    assert_int_equal(left->document,right->document);
    assert_int_not_equal(left->scope,right->scope);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,left->scope,0,"set_enabled",SULFUR_X3D_SFBOOL,(double[]){0},1),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    unsigned fixed = 0, moved = 0;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        if (asset->nodes[i].name == NULL || strcmp(asset->nodes[i].name,"Moving") != 0) continue;
        sulfur_mat4d world;
        assert_int_equal(sulfur_scene_instance_get_world_f64(instance,i,&world,NULL),SULFUR_STATUS_SUCCESS);
        if (world.m[3] == 0) ++fixed;
        if (world.m[3] == 5) ++moved;
    }
    assert_int_equal(fixed,2);
    assert_int_equal(moved,1);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static const sulfur_x3d_sensor_information *find_sensor(const sulfur_x3d_runtime *runtime,const char *type)
{
    for (uint32_t i = 0; i < sulfur_x3d_runtime_sensor_count(runtime); ++i) {
        const sulfur_x3d_sensor_information *info = sulfur_x3d_runtime_sensor(runtime,i);
        if (strcmp(info->node_type,type) == 0) return info;
    }
    assert_non_null(NULL);
    return NULL;
}

static void test_conformance_time_sensor_chain(void **state)
{
    (void)state;
    static const char xml[] = START
        "<OrthoViewpoint fieldOfView='-2 -2 2 2' position='0 0 6'/>"
        "<Group><TouchSensor DEF='Touch'/><Shape><Box/></Shape></Group>"
        "<TimeSensor DEF='First' cycleInterval='2'/>"
        "<BooleanFilter DEF='Edge'/><TimeTrigger DEF='StartNext'/>"
        "<TimeSensor DEF='Next' cycleInterval='1'/>"
        "<PositionInterpolator DEF='Move' key='0 1' keyValue='0 0 0 2 0 0'/>"
        "<Transform DEF='Moved'/>"
        "<ROUTE fromNode='Touch' fromField='touchTime' toNode='First' toField='startTime'/>"
        "<ROUTE fromNode='First' fromField='isActive' toNode='First' toField='enabled'/>"
        "<ROUTE fromNode='First' fromField='isActive' toNode='Edge' toField='set_boolean'/>"
        "<ROUTE fromNode='Edge' fromField='inputFalse' toNode='StartNext' toField='set_boolean'/>"
        "<ROUTE fromNode='StartNext' fromField='triggerTime' toNode='Next' toField='startTime'/>"
        "<ROUTE fromNode='Next' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='Moved' toField='translation'/>"
        END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t moved = first_occurrence(asset,named_binding(document,model,"Moved"));
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    const sulfur_scene_viewport viewport = {0,0,200,200};
    const sulfur_vec2d center = {100,100};
    const double press = 1000000000.0, release = press + .25;
    bool captured;
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,press,viewport,center,SULFUR_X3D_POINTER_PRESS,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_true(captured);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,release,viewport,center,SULFUR_X3D_POINTER_RELEASE,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_false(captured);
    assert_true(sulfur_x3d_runtime_get_trace(runtime,0)->timestamp == release);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,release+2,1),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_runtime_get_trace(runtime,4)->timestamp == release+2);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,release+2.5,1),SULFUR_STATUS_SUCCESS);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,moved,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],1,1e-6);
    sulfur_x3d_anchor_activation activation;
    assert_false(sulfur_x3d_runtime_take_anchor(runtime,&activation));
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);

    static const char linked[] = START "<OrthoViewpoint fieldOfView='-2 -2 2 2' position='0 0 6'/>"
        "<Anchor DEF='Link' description='Snowman article' parameter='&quot;target=_blank&quot;' "
        "url='&quot;snowman.html&quot; &quot;https://example.test/snowman&quot;'><Shape><Box/></Shape></Anchor>" END;
    assert_int_equal(load(linked,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t link = sulfur_x3d_find_def(document,"Link")->id;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_runtime_has_pointer_sensors(runtime));
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,press,viewport,(sulfur_vec2d){5,5},SULFUR_X3D_POINTER_PRESS,
        &captured),SULFUR_STATUS_SUCCESS);
    assert_false(captured);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,press,viewport,(sulfur_vec2d){5,5},SULFUR_X3D_POINTER_RELEASE,
        &captured),SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_x3d_runtime_take_anchor(runtime,&activation));
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,press+1,viewport,center,SULFUR_X3D_POINTER_PRESS,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_true(captured);
    assert_false(sulfur_x3d_runtime_take_anchor(runtime,&activation));
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,release+1,viewport,center,SULFUR_X3D_POINTER_RELEASE,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_runtime_take_anchor(runtime,&activation));
    assert_int_equal(activation.anchor.scope,0);
    assert_int_equal(activation.anchor.source_node,link);
    assert_string_equal(activation.description,"Snowman article");
    assert_string_equal(activation.source,"https://example.test/models/original.x3d");
    assert_int_equal(activation.url_count,2);
    assert_string_equal(activation.urls[0],"snowman.html");
    assert_string_equal(activation.urls[1],"https://example.test/snowman");
    assert_int_equal(activation.parameter_count,1);
    assert_string_equal(activation.parameters[0],"target=_blank");
    assert_true(activation.timestamp == release+1);
    assert_false(sulfur_x3d_runtime_take_anchor(runtime,&activation));
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_pointing_sensors(void **state)
{
    (void)state;
    const char xml[] = START
        "<OrthoViewpoint fieldOfView='-5 -5 5 5' position='0 0 10'/>"
        "<Group><TouchSensor DEF='Outer'/><Transform translation='-2 0 0'>"
        "<Group DEF='Shared'><TouchSensor DEF='Inner'/><PlaneSensor DEF='Plane' minPosition='0 0' maxPosition='1 -1'/>"
        "<Shape><Appearance><Material transparency='1'/></Appearance><Box/></Shape></Group>"
        "</Transform><Transform translation='2 0 0'><Group USE='Shared'/></Transform></Group>"
        "<TimeSensor DEF='Clock' cycleInterval='2'/><PositionInterpolator DEF='Path' key='0 1' keyValue='0 0 0 2 0 0'/>"
        "<Transform DEF='Track'/><Transform DEF='Moved'/>"
        "<ROUTE fromNode='Plane' fromField='translation_changed' toNode='Track' toField='set_translation'/>"
        "<ROUTE fromNode='Inner' fromField='touchTime' toNode='Clock' toField='set_startTime'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Path' toField='set_fraction'/>"
        "<ROUTE fromNode='Path' fromField='value_changed' toNode='Moved' toField='set_translation'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_scene_instance *instance, *other;
    sulfur_x3d_runtime *runtime, *independent;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&other),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,other,&independent),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    const sulfur_x3d_sensor_information *outer = sulfur_x3d_runtime_sensor(runtime,0);
    const sulfur_x3d_sensor_information *inner = sulfur_x3d_runtime_sensor(runtime,1);
    const sulfur_x3d_sensor_information *plane = find_sensor(runtime,"PlaneSensor");
    assert_int_equal(outer->source_node,named_binding(document,model,"Outer").source_node);
    assert_int_equal(inner->source_node,named_binding(document,model,"Inner").source_node);
    const sulfur_scene_viewport viewport = {50,30,200,200};
    bool capture;
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,1,viewport,(sulfur_vec2d){190,130},SULFUR_X3D_POINTER_MOVE,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_true(inner->over);
    assert_true(plane->over);
    assert_false(outer->over);
    assert_string_equal(inner->field,"hitTexCoord_changed");
    assert_int_equal(inner->type,SULFUR_X3D_SFVEC2F);
    assert_float_equal(inner->value[0],.5,1e-6);
    const uint32_t right = inner->occurrence;
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,2,viewport,(sulfur_vec2d){190,130},SULFUR_X3D_POINTER_PRESS,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_true(capture);
    assert_true(inner->active);
    assert_true(plane->active);
    assert_false(outer->active);
    assert_false(sulfur_x3d_runtime_sensor(independent,1)->active);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,3,viewport,(sulfur_vec2d){270,100},SULFUR_X3D_POINTER_MOVE,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_true(capture);
    assert_false(inner->over);
    const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(runtime,0);
    assert_true(trace->timestamp == 3 && trace->value[0] == 1);
    assert_float_equal(trace->value[1],1.5,1e-6);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,4,viewport,(sulfur_vec2d){270,100},SULFUR_X3D_POINTER_RELEASE,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_false(inner->active);
    assert_false(plane->active);
    assert_string_equal(plane->field,"offset");
    assert_true(plane->value[0] == 1);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,1)->deliveries,0);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,5,viewport,(sulfur_vec2d){110,130},SULFUR_X3D_POINTER_PRESS,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_true(inner->active);
    assert_int_not_equal(inner->occurrence,right);
    assert_int_equal(sulfur_x3d_runtime_cancel_input(runtime,6),SULFUR_STATUS_SUCCESS);
    assert_false(inner->active);
    assert_false(plane->active);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,1)->deliveries,0);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,7,viewport,(sulfur_vec2d){110,130},SULFUR_X3D_POINTER_PRESS,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,8,viewport,(sulfur_vec2d){110,130},SULFUR_X3D_POINTER_RELEASE,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_runtime_get_trace(runtime,1)->value[0] == 8);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,9,1),SULFUR_STATUS_SUCCESS);
    const uint32_t moved = sulfur_scene_next_occurrence(asset,named_binding(document,model,"Moved").definition,UINT32_MAX);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,moved,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],1,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,inner->source_node,"set_enabled",
        SULFUR_X3D_SFBOOL,(double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_false(inner->enabled);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,plane->source_node,"set_enabled",
        SULFUR_X3D_SFBOOL,(double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,10,viewport,(sulfur_vec2d){110,130},SULFUR_X3D_POINTER_PRESS,&capture),
        SULFUR_STATUS_SUCCESS);
    assert_true(outer->active);
    sulfur_x3d_runtime_destroy(independent);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(other);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_spatial_drag_routes(void **state)
{
    (void)state;
    const char xml[] = START
        "<OrthoViewpoint fieldOfView='-4 -4 4 4'/>"
        "<Group><CylinderSensor DEF='Cylinder' minAngle='-.2' maxAngle='.2'/>"
        "<SphereSensor DEF='Sphere' autoOffset='false'/>"
        "<Transform DEF='CylinderPose'/><Transform DEF='SpherePose'/><Shape><Sphere/></Shape></Group>"
        "<ROUTE fromNode='Cylinder' fromField='rotation_changed' toNode='CylinderPose' toField='set_rotation'/>"
        "<ROUTE fromNode='Sphere' fromField='rotation_changed' toNode='SpherePose' toField='set_rotation'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    const sulfur_scene_viewport viewport = {0,0,200,200};
    bool captured;
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,1,viewport,(sulfur_vec2d){100,100},SULFUR_X3D_POINTER_PRESS,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_true(captured);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,2,viewport,(sulfur_vec2d){118,90},SULFUR_X3D_POINTER_MOVE,&captured),
        SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_route_trace *cylinder = sulfur_x3d_runtime_get_trace(runtime,0);
    const sulfur_x3d_route_trace *sphere = sulfur_x3d_runtime_get_trace(runtime,1);
    assert_true(cylinder->timestamp == 2 && sphere->timestamp == 2);
    assert_int_equal(sphere->component_count,4);
    assert_float_equal(cylinder->value[1],1,1e-6);
    assert_float_equal(cylinder->value[3],.2,1e-6);
    assert_true(sphere->value[3] > .5);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,3,viewport,(sulfur_vec2d){118,90},SULFUR_X3D_POINTER_RELEASE,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_string_equal(find_sensor(runtime,"CylinderSensor")->field,"offset");
    assert_string_equal(find_sensor(runtime,"SphereSensor")->field,"isActive");
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_key_and_string_sensors(void **state)
{
    (void)state;
    const char xml[] = START
        "<KeySensor DEF='Key'/><StringSensor DEF='String' enabled='false'/><TouchSensor DEF='Result'/><Switch DEF='Choice'/>"
        "<ROUTE fromNode='Key' fromField='keyPress' toNode='Result' toField='set_description'/>"
        "<ROUTE fromNode='Key' fromField='actionKeyPress' toNode='Choice' toField='set_whichChoice'/>"
        "<ROUTE fromNode='String' fromField='enteredText' toNode='Result' toField='set_description'/>"
        "<ROUTE fromNode='String' fromField='finalText' toNode='Result' toField='set_description'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    const sulfur_x3d_sensor_information *key = find_sensor(runtime,"KeySensor");
    const sulfur_x3d_sensor_information *string = find_sensor(runtime,"StringSensor");
    const sulfur_x3d_sensor_information *result = find_sensor(runtime,"TouchSensor");
    bool consumed;
    sulfur_input_event event = {.kind = SULFUR_INPUT_KEY_PRESSED,.device_id = 1,.control_index = 5,
        .modifiers = SULFUR_INPUT_MOD_SHIFT};
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,1,&event,SULFUR_X3D_KEY_HOME,&consumed),SULFUR_STATUS_SUCCESS);
    assert_true(consumed && key->active);
    assert_int_equal(sulfur_x3d_get_route(model,1)->type,SULFUR_X3D_SFINT32);
    assert_true(sulfur_x3d_runtime_get_trace(runtime,1)->value[0] == 13);
    event.kind = SULFUR_INPUT_KEY_RELEASED;
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,2,&event,SULFUR_X3D_KEY_HOME,&consumed),SULFUR_STATUS_SUCCESS);
    assert_false(key->active);
    event.kind = SULFUR_INPUT_KEY_PRESSED;
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,3,&event,SULFUR_X3D_KEY_CHARACTER,&consumed),SULFUR_STATUS_SUCCESS);
    event.kind = SULFUR_INPUT_TEXT_COMMITTED;
    event.text = "é";
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,4,&event,SULFUR_X3D_KEY_CHARACTER,&consumed),SULFUR_STATUS_SUCCESS);
    assert_string_equal(result->description,"é");
    assert_int_equal(sulfur_x3d_get_route(model,0)->type,SULFUR_X3D_SFSTRING);
    assert_string_equal(sulfur_x3d_runtime_get_trace(runtime,0)->text,"é");
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,string->source_node,"set_enabled",
        SULFUR_X3D_SFBOOL,(double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_false(key->enabled);
    assert_true(sulfur_x3d_runtime_has_text_sensor(runtime));
    event.text = "é🌋";
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,5,&event,SULFUR_X3D_KEY_CHARACTER,&consumed),SULFUR_STATUS_SUCCESS);
    assert_true(string->active);
    assert_string_equal(result->description,"é🌋");
    event.kind = SULFUR_INPUT_KEY_PRESSED;
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,6,&event,SULFUR_X3D_KEY_BACKSPACE,&consumed),SULFUR_STATUS_SUCCESS);
    assert_string_equal(result->description,"é");
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,7,&event,SULFUR_X3D_KEY_ENTER,&consumed),SULFUR_STATUS_SUCCESS);
    assert_false(string->active);
    assert_string_equal(sulfur_x3d_runtime_get_trace(runtime,3)->text,"é");
    assert_true(sulfur_x3d_runtime_get_trace(runtime,3)->timestamp == 7);
    event.kind = SULFUR_INPUT_TEXT_COMMITTED;
    assert_int_equal(sulfur_x3d_runtime_key_input(runtime,8,&event,SULFUR_X3D_KEY_CHARACTER,&consumed),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_cancel_input(runtime,9),SULFUR_STATUS_SUCCESS);
    assert_false(string->active);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,3)->deliveries,1);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_environmental_sensors(void **state)
{
    (void)state;
    const char xml[] = START
        "<Viewpoint position='-4 0 10' farDistance='100'/>"
        "<Transform DEF='Target' translation='-4 0 0'><Shape><Box/></Shape></Transform>"
        "<Transform translation='0 0 10' rotation='0 0 1 1.57079632679'><ProximitySensor DEF='Region' size='4 2 4'/></Transform>"
        "<TransformSensor DEF='Track' size='2 4 4'><Transform USE='Target' containerField='targetObject'/></TransformSensor>"
        "<VisibilitySensor DEF='Visible' size='2 2 2'/><VisibilitySensor size='0 2 2'/>"
        "<Transform translation='6 0 0'><Collision DEF='Barrier'><Shape><Box size='3 3 3' containerField='geometry'/></Shape>"
        "<Shape containerField='proxy'><Box size='2 2 2'/></Shape></Collision></Transform>"
        "<TimeSensor DEF='Log' cycleInterval='10' enabled='false'/>"
        "<ROUTE fromNode='Region' fromField='enterTime' toNode='Log' toField='startTime'/>"
        "<ROUTE fromNode='Region' fromField='exitTime' toNode='Log' toField='stopTime'/>"
        "<ROUTE fromNode='Track' fromField='enterTime' toNode='Log' toField='pauseTime'/>"
        "<ROUTE fromNode='Track' fromField='exitTime' toNode='Log' toField='resumeTime'/>"
        "<ROUTE fromNode='Barrier' fromField='collideTime' toNode='Log' toField='startTime'/>"
        "<TimeSensor DEF='OnEntry' startTime='100' cycleInterval='3'/>"
        "<ROUTE fromNode='Region' fromField='enterTime' toNode='OnEntry' toField='startTime'/>"
        "<ROUTE fromNode='OnEntry' fromField='cycleTime' toNode='Log' toField='startTime'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_sensor_information *proximity = find_sensor(runtime,"ProximitySensor");
    const sulfur_x3d_sensor_information *transform = find_sensor(runtime,"TransformSensor");
    const sulfur_x3d_sensor_information *visibility = find_sensor(runtime,"VisibilitySensor");
    const sulfur_x3d_sensor_information *collision = find_sensor(runtime,"Collision");
    assert_false(proximity->active);
    assert_false(transform->active);
    uint32_t view;
    assert_int_equal(sulfur_x3d_get_viewpoint(model,0,&view),SULFUR_STATUS_SUCCESS);
    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,view,1,&pose),SULFUR_STATUS_SUCCESS);
    const uint32_t target = sulfur_scene_next_occurrence(asset,named_binding(document,model,"Target").definition,UINT32_MAX);
    pose.origin.x = 4;
    assert_int_equal(sulfur_scene_instance_set_camera_pose(instance,view,1,&pose),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_placement(instance,target,
        &(const sulfur_scene_placement){.enabled = true,.position = {4,0,0}}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,8,1),SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0; i < 4; ++i) {
        const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(runtime,i);
        assert_int_equal(trace->deliveries,1);
        assert_float_equal(trace->timestamp,(i%2 == 0 ? 3 : 5),1e-6);
        assert_true(trace->timestamp == trace->value[0]);
    }
    assert_true(sulfur_x3d_runtime_get_trace(runtime,6)->timestamp == sulfur_x3d_runtime_get_trace(runtime,0)->timestamp);
    assert_false(proximity->active);
    assert_false(transform->active);
    pose.origin.x = 0;
    assert_int_equal(sulfur_scene_instance_set_camera_pose(instance,view,1,&pose),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,9,1),SULFUR_STATUS_SUCCESS);
    assert_true(proximity->active);
    assert_true(visibility->active);
    pose.origin = (sulfur_vec3d){6,0,4};
    sulfur_scene_navigation nav = sulfur_scene_navigation_default();
    uint32_t hit;
    assert_int_equal(sulfur_scene_camera_navigate_hit(instance,&pose,&nav,SULFUR_SCENE_NAV_FLY,
        (sulfur_scene_navigation_motion){.seconds = 4,.movement = {0,0,1}},&hit),SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(hit,UINT32_MAX);
    assert_true(pose.origin.z < 2);
    assert_int_equal(sulfur_x3d_runtime_collision(runtime,10,hit),SULFUR_STATUS_SUCCESS);
    assert_true(collision->active);
    assert_true(sulfur_x3d_runtime_get_trace(runtime,4)->timestamp == 10);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,collision->source_node,"set_enabled",
        SULFUR_X3D_SFBOOL,(double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_false(collision->active);
    assert_int_equal(sulfur_scene_camera_navigate_hit(instance,&pose,&nav,SULFUR_SCENE_NAV_FLY,
        (sulfur_scene_navigation_motion){.seconds = 4,.movement = {0,0,1}},&hit),SULFUR_STATUS_SUCCESS);
    assert_int_equal(hit,UINT32_MAX);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static sulfur_status sensor_inline_resolve(const char *source,const char *reference,size_t maximum,void *owner,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    (void)source;
    (void)owner;
    static const char xml[] = START "<Group><TouchSensor DEF='Touch'/><Shape><Box/></Shape></Group>" END;
    const char *const url = "https://example.test/sensor-child.x3d";
    if (strcmp(reference,"child.x3d") != 0 || maximum < sizeof(xml)-1) return SULFUR_STATUS_TRANSFER_FAILED;
    *resource = (sulfur_asset_resource){.data = xml,.size = sizeof(xml)-1};
    *location = (sulfur_asset_location){.resolved = url,.effective = url};
    return SULFUR_STATUS_SUCCESS;
}

static void test_inline_sensor_scopes(void **state)
{
    (void)state;
    const char xml[] = START "<OrthoViewpoint fieldOfView='-5 -5 5 5'/>"
        "<Transform translation='-2 0 0'><Inline url='&quot;child.x3d&quot;'/></Transform>"
        "<Transform translation='2 0 0'><Inline url='&quot;child.x3d&quot;'/></Transform>" END;
    const sulfur_x3d_configuration config = {.resolve_relative = sensor_inline_resolve};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_sensor_count(runtime),2);
    const sulfur_x3d_sensor_information *left = sulfur_x3d_runtime_sensor(runtime,0);
    const sulfur_x3d_sensor_information *right = sulfur_x3d_runtime_sensor(runtime,1);
    assert_int_not_equal(left->scope,right->scope);
    assert_int_equal(left->source_node,right->source_node);
    bool captured;
    const sulfur_scene_viewport viewport = {0,0,200,200};
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,1,viewport,(sulfur_vec2d){60,100},SULFUR_X3D_POINTER_PRESS,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_true(captured && left->active && !right->active);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,2,viewport,(sulfur_vec2d){60,100},SULFUR_X3D_POINTER_RELEASE,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_false(captured);
    assert_string_equal(left->field,"touchTime");
    assert_true(left->value[0] == 2);
    assert_int_equal(right->outputs,0);
    assert_int_equal(sulfur_x3d_runtime_pointer(runtime,3,viewport,(sulfur_vec2d){140,100},SULFUR_X3D_POINTER_PRESS,&captured),
        SULFUR_STATUS_SUCCESS);
    assert_true(captured && !left->active && right->active);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_runtime_grouping(void **state)
{
    (void)state;
    const char xml[] = START
        "<Group DEF='Group'><Transform DEF='First'/></Group><Group USE='Group'/>"
        "<Switch DEF='Mirror' whichChoice='0'/><Transform DEF='Second' translation='2 0 0'/>"
        "<TransformSensor DEF='Tracker' size='6 6 6'/><TransformSensor DEF='MirrorTracker' size='6 6 6'/>"
        "<ROUTE fromNode='Group' fromField='children_changed' toNode='Mirror' toField='set_children'/>"
        "<ROUTE fromNode='Tracker' fromField='targetObject_changed' toNode='MirrorTracker' toField='set_targetObject'/>"
        END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *original = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_scene_instance_create(original,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_binding group = named_binding(document,model,"Group"), first = named_binding(document,model,"First");
    const sulfur_x3d_binding second = named_binding(document,model,"Second"), mirror = named_binding(document,model,"Mirror");
    const sulfur_x3d_binding tracker = named_binding(document,model,"Tracker");
    const sulfur_x3d_node_ref target = {0,group.source_node}, a = {0,first.source_node}, b = {0,second.source_node};
    assert_int_equal(sulfur_x3d_get_route(model,0)->type,SULFUR_X3D_MFNODE);
    assert_int_equal(sulfur_x3d_get_route(model,1)->type,SULFUR_X3D_SFNODE);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"addChildren",SULFUR_X3D_MFNODE,
        (const sulfur_x3d_node_ref[]){a,b,b},3),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    uint32_t slots;
    const uint32_t *children = sulfur_scene_get_definition_children(asset->native_scene,group.definition,&slots);
    assert_int_equal(slots,2);
    assert_int_equal(children[0],first.definition);
    assert_int_equal(children[1],second.definition);
    const uint32_t group_occurrence = sulfur_scene_next_occurrence(asset,group.definition,UINT32_MAX);
    const uint32_t prior_first = sulfur_scene_next_child(asset,group_occurrence,UINT32_MAX);
    const uint32_t prior_second = sulfur_scene_next_child(asset,group_occurrence,prior_first);
    const uint32_t mirror_occurrence = sulfur_scene_next_occurrence(asset,mirror.definition,UINT32_MAX);
    assert_int_not_equal(sulfur_scene_next_child(asset,mirror_occurrence,UINT32_MAX),UINT32_MAX);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,0)->deliveries,1);
    assert_true(sulfur_x3d_runtime_get_trace(runtime,0)->timestamp == 1);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,2,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"set_children",SULFUR_X3D_MFNODE,
        (const sulfur_x3d_node_ref[]){b,a},2),SULFUR_STATUS_SUCCESS);
    asset = sulfur_scene_instance_get_asset(instance);
    assert_int_equal(sulfur_scene_next_child(asset,group_occurrence,UINT32_MAX),prior_second);
    assert_int_equal(sulfur_scene_next_child(asset,group_occurrence,prior_second),prior_first);
    const uint64_t revision = sulfur_scene_instance_structure_revision(instance);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"addChildren",SULFUR_X3D_MFNODE,&target,1),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"addChildren",SULFUR_X3D_MFNODE,
        &(const sulfur_x3d_node_ref){15,second.source_node},1),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_true(sulfur_scene_instance_structure_revision(instance) == revision);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,3,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"removeChildren",SULFUR_X3D_MFNODE,&a,1),
        SULFUR_STATUS_SUCCESS);
    asset = sulfur_scene_instance_get_asset(instance);
    assert_false(sulfur_scene_occurrence_exists(asset,prior_first));
    assert_true(sulfur_scene_occurrence_exists(original,prior_first) || original->node_count <= prior_first);
    const uint64_t removal = sulfur_scene_instance_structure_revision(instance);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"removeChildren",SULFUR_X3D_MFNODE,&a,1),
        SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_instance_structure_revision(instance) == removal);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,(sulfur_x3d_node_ref){0,tracker.source_node},"set_targetObject",
        SULFUR_X3D_SFNODE,&b,1),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_runtime_sensor(runtime,0)->active);
    assert_true(sulfur_x3d_runtime_sensor(runtime,1)->active);
    assert_int_equal(sulfur_x3d_runtime_get_trace(runtime,1)->deliveries,1);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

struct runtime_inline_fixture {
    unsigned requests;
};

static sulfur_status resolve_runtime_inline_fixture(const char *source,const char *reference,size_t limit,void *user,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    static const char first[] = START "<Shape DEF='Loaded'><Box size='2 2 2'/></Shape>"
        "<Inline DEF='Nested' load='false' url='&quot;third.x3d&quot;'/>" END;
    static const char second[] = START "<Transform translation='4 0 0'><Shape><Sphere radius='2'/></Shape></Transform>" END;
    static const char third[] = START "<Transform translation='-3 0 0'><Shape><Box/></Shape></Transform>" END;
    struct runtime_inline_fixture *fixture = user;
    ++fixture->requests;
    if (strcmp(reference,"third.x3d") == 0) {
        assert_string_equal(source,"https://example.test/root/first.x3d");
        if (sizeof(third)-1 > limit) return SULFUR_STATUS_INVALID_RANGE;
        *resource = (sulfur_asset_resource){.data = third,.size = sizeof(third)-1};
        *location = (sulfur_asset_location){.resolved = "https://example.test/root/third.x3d",.effective = "https://example.test/root/third.x3d"};
        return SULFUR_STATUS_SUCCESS;
    }
    assert_string_equal(source,"https://example.test/root/scene.x3d");
    const bool a = strcmp(reference,"first.x3d") == 0;
    if (!a && strcmp(reference,"second.x3d") != 0) return SULFUR_STATUS_TRANSFER_FAILED;
    const size_t bytes = a ? sizeof(first)-1 : sizeof(second)-1;
    if (bytes > limit) return SULFUR_STATUS_INVALID_RANGE;
    const char *url = a ? "https://example.test/root/first.x3d" : "https://example.test/root/second.x3d";
    *resource = (sulfur_asset_resource){.data = a ? first : second,.size = bytes};
    *location = (sulfur_asset_location){.resolved = url,.effective = url};
    return SULFUR_STATUS_SUCCESS;
}

static void test_x3d_runtime_inline_jobs(void **state)
{
    (void)state;
    const char xml[] = START
        "<Inline DEF='Portal' load='false' autoRefresh='2' autoRefreshTimeLimit='6' url='&quot;missing.x3d&quot; &quot;first.x3d&quot;'/>"
        "<Transform translation='9 0 0'><Inline USE='Portal'/></Transform>" END;
    struct runtime_inline_fixture fixture = {0};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_runtime_inline_fixture,.resolve_user = &fixture};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,"https://example.test/root/scene.x3d",
        &config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(fixture.requests,0);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_information info;
    assert_int_equal(sulfur_x3d_runtime_get_inline(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_false(info.load || info.loaded || info.pending);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,info.node.scope,info.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *stale, *first;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,1,&stale),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(stale,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(fixture.requests,2);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,info.node.scope,info.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_inline_job_cancelled(stale));
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,stale,1),SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_x3d_inline_job_destroy(stale);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,info.node.scope,info.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,2,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(first,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,first,2),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(first);
    sulfur_aabbd bounds;
    bool found;
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found && bounds.min.x == -1 && bounds.max.x == 10);
    assert_true(sulfur_x3d_runtime_inline_deadline(runtime) == 4);
    sulfur_x3d_inline_information nested;
    assert_int_equal(sulfur_x3d_runtime_inline_count(runtime),2);
    assert_int_equal(sulfur_x3d_runtime_get_inline(runtime,1,&nested),SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(info.node.scope,nested.node.scope);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,nested.node.scope,nested.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *nested_job;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,3,&nested_job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(nested_job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,nested_job,3),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(nested_job);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found && bounds.min.x == -4 && bounds.max.x == 10);
    sulfur_x3d_inline_job *refresh;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,4,&refresh),SULFUR_STATUS_SUCCESS);
    const unsigned before = fixture.requests;
    assert_int_equal(sulfur_x3d_inline_job_load(refresh,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(fixture.requests,before+1);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,refresh,4),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(refresh);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,nested.node.scope,nested.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found && bounds.min.x == -1 && bounds.max.x == 10);
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,info.node,"set_url",SULFUR_X3D_MFSTRING,
        (const char *const[]){"second.x3d"},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_false(found);
    sulfur_x3d_inline_job *second;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,5,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(second,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,second,5),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(second);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found && fabs(bounds.min.x-2)<.01 && fabs(bounds.max.x-15)<.01);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static const char inline_gltf[] = "{\"asset\":{\"version\":\"2.0\"},"
    "\"buffers\":[{\"byteLength\":36,\"uri\":\"points.bin\"}],\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],"
    "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]}],"
    "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
    "\"nodes\":[{\"name\":\"Triangle\",\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}]}";

struct model_inline_fixture {
    uint8_t glb[20 + ((sizeof(inline_gltf) + 2) & ~3U)];
    unsigned dependencies;
};

static sulfur_status resolve_model_inline_fixture(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    struct model_inline_fixture *fixture = user;
    static const uint8_t vertices[36] = {[14] = 0x80, [15] = 0x3f, [30] = 0x80, [31] = 0x3f};
    const char *effective;
    if (strcmp(reference, "points.bin") == 0) {
        assert_true(strcmp(source, "https://example.test/assets/shape.gltf") == 0 ||
            strcmp(source, "https://example.test/assets/shape.glb") == 0);
        ++fixture->dependencies;
        *resource = (sulfur_asset_resource){.data = vertices, .size = sizeof(vertices)};
        effective = "https://example.test/assets/points.bin";
    } else if (strcmp(reference, "shape.gltf") == 0 || strcmp(reference, "alias.gltf") == 0) {
        assert_string_equal(source, "https://example.test/root/main.x3d");
        *resource = (sulfur_asset_resource){.data = inline_gltf, .size = sizeof(inline_gltf) - 1};
        effective = "https://example.test/assets/shape.gltf";
    } else if (strcmp(reference, "shape.glb") == 0) {
        assert_string_equal(source, "https://example.test/root/main.x3d");
        *resource = (sulfur_asset_resource){.data = fixture->glb, .size = sizeof(fixture->glb)};
        effective = "https://example.test/assets/shape.glb";
    } else {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    assert_true(resource->size <= limit);
    *location = (sulfur_asset_location){.resolved = reference, .effective = effective};
    return SULFUR_STATUS_SUCCESS;
}

static void test_gltf_inline_lifecycle(void **state)
{
    (void)state;
    struct model_inline_fixture fixture = {.glb = {'g','l','T','F',2}};
    memcpy(fixture.glb + 16, "JSON", 4);
    const uint32_t size = sizeof(fixture.glb), json = size - 20;
    for (unsigned i = 0; i < 4; ++i) {
        fixture.glb[8 + i] = (uint8_t)(size >> (8 * i));
        fixture.glb[12 + i] = (uint8_t)(json >> (8 * i));
    }
    memset(fixture.glb + 20, ' ', json);
    memcpy(fixture.glb + 20, inline_gltf, sizeof(inline_gltf) - 1);
    const char xml[] = START
        "<Inline url='&quot;missing.x3d&quot; &quot;shape.gltf&quot;'/>"
        "<Transform translation='2 0 0'><Inline url='&quot;alias.gltf&quot;'/></Transform>"
        "<Inline DEF='Portal' load='false' url='&quot;shape.glb&quot;'/>" END;
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_model_inline_fixture, .resolve_user = &fixture,
        .composition.max_documents = 3};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1, "https://example.test/root/main.x3d",
        &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->document_count, 2);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count, 0);
    assert_int_equal(fixture.dependencies, 1);
    assert_int_equal(asset->mesh_count, 2);
    assert_ptr_equal(asset->meshes[0].geometry.positions, asset->meshes[1].geometry.positions);

    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model, instance, &runtime), SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_information info;
    assert_int_equal(sulfur_x3d_runtime_get_inline(runtime, 2, &info), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 4; ++i) {
        const double time = (double)(2 * i + 1);
        assert_int_equal(sulfur_x3d_runtime_step(runtime, time, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_send(runtime, info.node.scope, info.node.source_node,
            "set_load", SULFUR_X3D_SFBOOL, (const double[]){1}, 1), SULFUR_STATUS_SUCCESS);
        sulfur_x3d_inline_job *job;
        assert_int_equal(sulfur_x3d_runtime_take_inline(runtime, time, &job), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_get_inline(runtime, 2, &info), SULFUR_STATUS_SUCCESS);
        assert_true(info.loading);
        assert_int_equal(sulfur_x3d_inline_job_load(job, &config), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime, job, time), SULFUR_STATUS_SUCCESS);
        sulfur_x3d_inline_job_destroy(job);
        const sulfur_scene_asset *active = sulfur_scene_instance_get_asset(instance);
        const uint32_t mesh = active->mesh_count - 1;
        assert_non_null(active->meshes[mesh].geometry.positions);
        assert_int_equal(sulfur_x3d_runtime_step(runtime, time + 1, 1), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_send(runtime, info.node.scope, info.node.source_node,
            "set_load", SULFUR_X3D_SFBOOL, (const double[]){0}, 1), SULFUR_STATUS_SUCCESS);
        active = sulfur_scene_instance_get_asset(instance);
        assert_null(active->meshes[mesh].geometry.positions);
    }
    assert_int_equal(fixture.dependencies, 5);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static sulfur_status resolve_import_fixture(const char *source,const char *reference,size_t limit,void *user,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    (void)user;
    static const char exported[] = START "<Transform DEF='Internal'><Shape><Box/></Shape></Transform>"
        "<EXPORT localDEF='Internal' AS='Moving'/><EXPORT localDEF='Internal'/>" END;
    static const char missing[] = START "<Group DEF='Internal'/><EXPORT localDEF='Internal'/>" END;
    assert_string_equal(source,"https://example.test/root.x3d");
    const bool valid = strcmp(reference,"export.x3d") == 0;
    if (!valid && strcmp(reference,"missing.x3d") != 0) return SULFUR_STATUS_TRANSFER_FAILED;
    const char *url = valid ? "https://example.test/export.x3d" : "https://example.test/missing.x3d";
    const size_t bytes = valid ? sizeof(exported)-1 : sizeof(missing)-1;
    if (bytes > limit) return SULFUR_STATUS_INVALID_RANGE;
    *resource = (sulfur_asset_resource){.data = valid ? exported : missing,.size = bytes};
    *location = (sulfur_asset_location){.resolved = url,.effective = url};
    return SULFUR_STATUS_SUCCESS;
}

static void test_x3d_import_export_routes(void **state)
{
    (void)state;
    const char xml[] = START
        "<Inline DEF='One' url='&quot;export.x3d&quot;'/><Transform translation='0 10 0'><Inline USE='One'/></Transform>"
        "<Inline DEF='Two' load='false' url='&quot;export.x3d&quot;'/>"
        "<IMPORT inlineDEF='One' importedDEF='Moving' AS='First'/>"
        "<IMPORT inlineDEF='Two' exportedDEF='Internal'/>"
        "<IMPORT inlineDEF='Two' importedDEF='Moving' AS='Second'/>"
        "<IMPORT inlineDEF='One' importedDEF='Absent'/>"
        "<IMPORT inlineDEF='One' importedDEF='Moving' AS='First'/>"
        "<EXPORT localDEF='First' AS='Prohibited'/>"
        "<TimeSensor DEF='Clock' cycleInterval='8' loop='true'/>"
        "<PositionInterpolator DEF='Move' key='0 1' keyValue='0 0 0 8 0 0'/>"
        "<Transform DEF='Result'><Shape><Box/></Shape></Transform>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Move' toField='set_fraction'/>"
        "<ROUTE fromNode='Move' fromField='value_changed' toNode='First' toField='set_translation'/>"
        "<ROUTE fromNode='First' fromField='translation_changed' toNode='Second' toField='set_translation'/>"
        "<ROUTE fromNode='Second' fromField='translation_changed' toNode='Result' toField='set_translation'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='First' toField='set_translation'/>" END;
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_import_fixture};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,"https://example.test/root.x3d",
        &config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_binding result;
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"Result")->id,&result),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    sulfur_x3d_name_information first, second, declaration;
    assert_int_equal(sulfur_x3d_runtime_get_name(runtime,0,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(first.status,SULFUR_X3D_NAME_RESOLVED);
    assert_int_equal(sulfur_x3d_runtime_get_name(runtime,2,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(second.status,SULFUR_X3D_NAME_PENDING);
    for (uint32_t i = 3; i <= 5; ++i) {
        assert_int_equal(sulfur_x3d_runtime_get_name(runtime,i,&declaration),SULFUR_STATUS_SUCCESS);
        assert_int_equal(declaration.status,SULFUR_X3D_NAME_INVALID);
        assert_true(declaration.diagnostic.line != 0);
    }
    assert_int_equal(sulfur_x3d_runtime_route(runtime,1)->status,SULFUR_X3D_ROUTE_ACTIVE);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,2)->status,SULFUR_X3D_ROUTE_PENDING);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,4)->status,SULFUR_X3D_ROUTE_INVALID);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_information inlined;
    assert_int_equal(sulfur_x3d_runtime_get_inline(runtime,1,&inlined),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,inlined.node.scope,inlined.node.source_node,"set_load",
        SULFUR_X3D_SFBOOL,(const double[]){1},1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *job;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,1,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    assert_int_equal(sulfur_x3d_runtime_get_name(runtime,2,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(second.status,SULFUR_X3D_NAME_RESOLVED);
    assert_int_not_equal(first.target.scope,second.target.scope);
    assert_int_equal(first.target.source_node,second.target.source_node);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,2)->status,SULFUR_X3D_ROUTE_ACTIVE);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,2,1),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(runtime,3);
    assert_true(trace->deliveries != 0);
    assert_float_equal(trace->timestamp,2,1e-9);
    const uint32_t occurrence = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),result.definition,UINT32_MAX);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],2,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,inlined.node,"set_url",SULFUR_X3D_MFSTRING,
        (const char *const[]){"missing.x3d"},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,1)->status,SULFUR_X3D_ROUTE_ACTIVE);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,2)->status,SULFUR_X3D_ROUTE_PENDING);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,second.target.scope,second.target.source_node,"set_translation",
        SULFUR_X3D_SFVEC3F,(const double[]){4,0,0},3),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,2,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,2),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,2)->status,SULFUR_X3D_ROUTE_INVALID);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,3,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],2,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);

    const char illegal[] = START "<Inline DEF='I' load='false'/><IMPORT inlineDEF='I' importedDEF='Imported'/>"
        "<Transform USE='Imported'/>" END;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(sulfur_x3d_document_load_memory(illegal,sizeof(illegal)-1,NULL,NULL,&diagnostic,&document),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_non_null(strstr(diagnostic.reason,"imported node"));
}

static void test_x3d_local_prototypes(void **state)
{
    (void)state;
    const char xml[] = START
        "<ProtoDeclare name='Unit'><ProtoInterface>"
        "<field name='shift' type='SFVec3f' accessType='inputOutput' value='1 0 0'/>"
        "<field name='mesh' type='SFNode' accessType='initializeOnly'><Box size='2 2 2'/></field>"
        "</ProtoInterface><ProtoBody>"
        "<ProtoDeclare name='Paint'><ProtoInterface>"
        "<field name='diffuse' type='SFColor' accessType='initializeOnly' value='0 1 0'/>"
        "</ProtoInterface><ProtoBody><Material><IS><connect nodeField='diffuseColor' protoField='diffuse'/></IS>"
        "</Material></ProtoBody></ProtoDeclare>"
        "<Transform DEF='Internal'><IS><connect nodeField='translation' protoField='shift'/></IS><Shape>"
        "<IS><connect nodeField='geometry' protoField='mesh'/></IS>"
        "<Appearance><ProtoInstance name='Paint'/></Appearance></Shape></Transform>"
        "<Transform translation='100 0 0'><Shape><Box/></Shape></Transform>"
        "</ProtoBody></ProtoDeclare>"
        "<ProtoInstance DEF='A' name='Unit'/>"
        "<ProtoInstance DEF='B' name='Unit'><fieldValue name='shift' value='10 0 0'/>"
        "<fieldValue name='mesh'><Sphere radius='2'/></fieldValue></ProtoInstance>"
        "<Transform translation='0 5 0'><ProtoInstance USE='A'/></Transform>"
        "<Transform DEF='Result'/>"
        "<ROUTE fromNode='A' fromField='shift_changed' toNode='Result' toField='set_translation'/>"
        "<ROUTE fromNode='Internal' fromField='translation_changed' toNode='Result' toField='set_translation'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t a = sulfur_x3d_find_def(document,"A")->id;
    const uint32_t b = sulfur_x3d_find_def(document,"B")->id;
    const uint32_t result_id = sulfur_x3d_find_def(document,"Result")->id;
    assert_null(sulfur_x3d_find_def(document,"Internal"));
    const sulfur_status converted = sulfur_x3d_document_convert(document,&diagnostic,&model);
    if (converted != SULFUR_STATUS_SUCCESS) fprintf(stderr,"Conversion failed at %zu: %s\n",diagnostic.line,diagnostic.reason);
    assert_int_equal(converted,SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_x3d_binding first, second, result;
    assert_int_equal(sulfur_x3d_get_binding(model,a,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model,b,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model,result_id,&result),SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(first.definition,second.definition);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,0)->status,SULFUR_X3D_ROUTE_ACTIVE);
    assert_int_equal(sulfur_x3d_runtime_route(runtime,1)->status,SULFUR_X3D_ROUTE_INVALID);
    sulfur_aabbd bounds;
    bool found;
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(bounds.max.x,12,1e-6);
    assert_float_equal(bounds.max.y,6,1e-6);
    const uint32_t first_placement = sulfur_scene_next_occurrence(asset,first.definition,UINT32_MAX);
    const uint32_t use = sulfur_scene_next_occurrence(asset,first.definition,first_placement);
    const uint32_t second_placement = sulfur_scene_next_occurrence(asset,second.definition,UINT32_MAX);
    const uint32_t result_placement = sulfur_scene_next_occurrence(asset,result.definition,UINT32_MAX);
    assert_int_not_equal(use,UINT32_MAX);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,a,"set_shift",SULFUR_X3D_SFVEC3F,
        (const double[]){3,0,0},3),SULFUR_STATUS_SUCCESS);
    const uint32_t placements[] = {first_placement,use,second_placement,result_placement};
    const double positions[] = {3,3,10,3};
    sulfur_mat4d world;
    for (size_t i = 0; i < sizeof(placements)/sizeof(*placements); ++i) {
        assert_int_equal(sulfur_scene_instance_get_world_f64(instance,placements[i],&world,NULL),SULFUR_STATUS_SUCCESS);
        assert_float_equal(world.m[3],positions[i],1e-6);
    }
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,a,"set_translation",SULFUR_X3D_SFVEC3F,
        (const double[]){9,0,0},3),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_float_equal(asset->materials[0].diffuse.y,1,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_prototype_internal_routes(void **state)
{
    (void)state;
    const char xml[] = START
        "<ProtoDeclare name='Rig'><ProtoInterface>"
        "<field name='parts' type='MFNode' accessType='inputOutput'/>"
        "<field name='running' type='SFBool' accessType='inputOnly'/>"
        "<field name='stamp' type='SFTime' accessType='outputOnly'/>"
        "</ProtoInterface><ProtoBody>"
        "<Transform DEF='RigMotion'><Group><IS><connect nodeField='children' protoField='parts'/></IS></Group></Transform>"
        "<TimeSensor DEF='Clock' cycleInterval='4' loop='true'><IS>"
        "<connect nodeField='set_enabled' protoField='running'/>"
        "<connect nodeField='time' protoField='stamp'/></IS></TimeSensor>"
        "<PositionInterpolator DEF='Motion' key='0 1' keyValue='0 0 0 4 0 0'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Motion' toField='set_fraction'/>"
        "<ROUTE fromNode='Motion' fromField='value_changed' toNode='RigMotion' toField='set_translation'/>"
        "</ProtoBody></ProtoDeclare>"
        "<Switch whichChoice='-1'><Shape DEF='Part'><Box/></Shape></Switch>"
        "<ProtoInstance DEF='Demo' name='Rig'/>"
        "<TimeSensor DEF='Observer' enabled='false'/>"
        "<ROUTE fromNode='Demo' fromField='stamp' toNode='Observer' toField='set_startTime'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t demo = sulfur_x3d_find_def(document,"Demo")->id;
    const uint32_t part = sulfur_x3d_find_def(document,"Part")->id;
    const sulfur_status converted = sulfur_x3d_document_convert(document,&diagnostic,&model);
    if (converted != SULFUR_STATUS_SUCCESS) fprintf(stderr,"Conversion failed at %zu: %s\n",diagnostic.line,diagnostic.reason);
    assert_int_equal(converted,SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,(sulfur_x3d_node_ref){0,demo},"set_parts",SULFUR_X3D_MFNODE,
        (const sulfur_x3d_node_ref[]){{0,part}},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,2,1),SULFUR_STATUS_SUCCESS);
    sulfur_aabbd bounds;
    bool found;
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(bounds.min.x,1,1e-6);
    assert_float_equal(bounds.max.x,3,1e-6);
    const sulfur_x3d_route_trace *trace = NULL;
    for (uint32_t i = 0; i < sulfur_x3d_route_count(model); ++i) {
        if (strcmp(sulfur_x3d_get_route(model,i)->from_field,"stamp") == 0) trace = sulfur_x3d_runtime_get_trace(runtime,i);
    }
    assert_non_null(trace);
    assert_true(trace->deliveries > 0);
    assert_float_equal(trace->timestamp,2,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,demo,"running",SULFUR_X3D_SFBOOL,(const double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,3,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_float_equal(bounds.max.x,3,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,(sulfur_x3d_node_ref){0,demo},"set_parts",SULFUR_X3D_MFNODE,
        NULL,0),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
    assert_false(found);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

struct external_proto_fixture {
    unsigned requests, releases, libraries, nested, textures;
    bool cancel_nested, cancelled;
};

static void release_external_proto_fixture(const void *data,void *user)
{
    (void)data;
    ++((struct external_proto_fixture *)user)->releases;
}

static bool external_proto_fixture_cancelled(void *user)
{
    return ((const struct external_proto_fixture *)user)->cancelled;
}

static sulfur_status resolve_external_proto_fixture(const char *source,const char *reference,size_t limit,
    void *user,sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    static const char root_url[] = "https://example.test/world/main.x3d";
    static const char library_url[] = "https://cdn.example.test/objects/library.x3d";
    static const char nested_url[] = "https://cdn.example.test/objects/nested.x3d";
    static const char library_image_url[] = "https://cdn.example.test/objects/paint.png";
    static const char root_image_url[] = "https://example.test/world/paint.png";
    static const char library[] = START
        "<ProtoDeclare name='First'><ProtoBody><Transform translation='-8 0 0'><Shape><Box/>"
        "</Shape></Transform></ProtoBody></ProtoDeclare>"
        "<ExternProtoDeclare name='LocalAddon' url='&quot;nested.x3d#Addon&quot;'/>"
        "<ProtoDeclare name='Chosen'><ProtoInterface>"
        "<field name='position' type='SFVec3f' accessType='inputOutput' value='2 0 0'/>"
        "<field name='dimensions' type='SFVec3f' accessType='initializeOnly' value='4 2 2'/>"
        "<field name='paint' type='MFString' accessType='initializeOnly' value='&quot;paint.png&quot;'/>"
        "</ProtoInterface><ProtoBody><Transform><IS><connect nodeField='translation' protoField='position'/></IS>"
        "<Shape><Appearance><ImageTexture><IS><connect nodeField='url' protoField='paint'/>"
        "</IS></ImageTexture></Appearance>"
        "<Box><IS><connect nodeField='size' protoField='dimensions'/></IS></Box></Shape>"
        "<ProtoInstance name='LocalAddon'/></Transform></ProtoBody></ProtoDeclare>"
        "<ProtoDeclare name='Portal'><ProtoInterface><field name='scene' type='MFString' "
        "accessType='initializeOnly'/><field name='enabled' type='SFBool' accessType='inputOutput' value='false'/>"
        "</ProtoInterface><ProtoBody><Inline><IS><connect nodeField='url' protoField='scene'/>"
        "<connect nodeField='load' protoField='enabled'/></IS></Inline>"
        "</ProtoBody></ProtoDeclare>"
        "<Inline url='&quot;never-resolve.x3d&quot;'/><Transform translation='100 0 0'><Shape><Box/></Shape></Transform>" END;
    static const char nested[] = START
        "<ProtoDeclare name='Addon'><ProtoBody><Transform translation='0 3 0'><Shape><Box/></Shape>"
        "</Transform></ProtoBody></ProtoDeclare>" END;
    static const uint8_t image[] = {
        0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0,0,0,0x0d,0x49,0x48,0x44,0x52,
        0,0,0,1,0,0,0,1,8,2,0,0,0,0x90,0x77,0x53,0xde,0,0,0,0x0c,0x49,0x44,0x41,0x54,
        0x78,0x9c,0x63,0x10,0xd7,0xd9,0x02,0,0x01,0x55,0,0xf8,0x33,0x01,0xe6,0x1c,
        0,0,0,0,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82,
    };
    struct external_proto_fixture *fixture = user;
    ++fixture->requests;
    assert_null(strchr(reference,'#'));
    const char *url = NULL;
    const void *bytes = NULL;
    size_t size = 0;
    if (strcmp(reference,"bad.x3d") == 0) {
        assert_string_equal(source,root_url);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (strcmp(reference,"classic.wrl") == 0) {
        static const char classic[] = "#VRML V2.0 utf8";
        assert_string_equal(source,root_url);
        bytes = classic;
        size = sizeof(classic)-1;
    } else if (strcmp(reference,"https://example.test/world/library.x3d") == 0) {
        assert_string_equal(source,root_url);
        ++fixture->libraries;
        url = library_url;
        bytes = library;
        size = sizeof(library)-1;
    } else if (strcmp(reference,"nested.x3d") == 0) {
        assert_string_equal(source,library_url);
        ++fixture->nested;
        fixture->cancelled = fixture->cancel_nested;
        url = nested_url;
        bytes = nested;
        size = sizeof(nested)-1;
    } else if (strcmp(reference,"missing-scene.x3d") == 0) {
        assert_string_equal(source,root_url);
        snprintf(location->failure_url,sizeof(location->failure_url),"https://example.test/world/missing-scene.x3d");
        snprintf(location->failure_reason,sizeof(location->failure_reason),"HTTP 404");
        return SULFUR_STATUS_TRANSFER_FAILED;
    } else if (strcmp(reference,"https://example.test/world/fallback.x3d") == 0) {
        static const char scene[] = START "<Shape><Box/></Shape>" END;
        assert_string_equal(source,root_url);
        url = "https://example.test/world/fallback.x3d";
        bytes = scene;
        size = sizeof(scene)-1;
    } else if (strcmp(reference,"missing.png") == 0) {
        assert_string_equal(source,root_url);
        return SULFUR_STATUS_TRANSFER_FAILED;
    } else if (strcmp(reference,"paint.png") == 0) {
        assert_string_equal(source,fixture->textures == 0 ? library_url : root_url);
        url = fixture->textures++ == 0 ? library_image_url : root_image_url;
        bytes = image;
        size = sizeof(image);
    } else {
        assert_string_equal(reference,"unexpected resource");
    }
    if (size > limit) return SULFUR_STATUS_INVALID_RANGE;
    *resource = (sulfur_asset_resource){bytes,size,release_external_proto_fixture,fixture};
    *location = (sulfur_asset_location){.resolved = url,.effective = url};
    return SULFUR_STATUS_SUCCESS;
}

static void test_x3d_external_prototypes(void **state)
{
    (void)state;
    static const char xml[] = START
        "<ExternProtoDeclare name='FirstAlias' url='&quot;https://example.test/world/library.x3d&quot;'/>"
        "<ExternProtoDeclare name='Selected' url='&quot;bad.x3d#Missing&quot; &quot;classic.wrl#Chosen&quot; "
        "&quot;https://example.test/world/library.x3d#Missing&quot; "
        "&quot;https://example.test/world/library.x3d#First&quot; &quot;https://example.test/world/library.x3d#%43hosen&quot;'>"
        "<field name='position' type='SFVec3f' accessType='inputOutput'/>"
        "<field name='paint' type='MFString' accessType='initializeOnly'/></ExternProtoDeclare>"
        "<ProtoInstance DEF='A' name='Selected'/>"
        "<ProtoInstance DEF='B' name='Selected'><fieldValue name='position' value='8 0 0'/>"
        "\n<fieldValue name='paint' value='&quot;missing.png&quot; &quot;paint.png&quot;'/></ProtoInstance>"
        "<ProtoInstance name='FirstAlias'/>" END;
    for (unsigned mode = 0; mode < 3; ++mode) {
        const bool cancel = mode == 1, depth_limited = mode == 2;
        struct external_proto_fixture fixture = {.cancel_nested = cancel};
        const sulfur_x3d_configuration config = {.resolve_relative = resolve_external_proto_fixture,.resolve_user = &fixture,
            .cancelled = external_proto_fixture_cancelled,.cancel_user = &fixture,
            .composition = {.max_inline_depth = depth_limited ? 1 : 0, .max_image_bytes = 256}};
        sulfur_x3d_document *document;
        sulfur_x3d_document_diagnostic diagnostic;
        sulfur_x3d *model = NULL;
        assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,"https://example.test/world/main.x3d",
            &config,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
        assert_int_equal(fixture.requests,0);
        const uint32_t a = sulfur_x3d_find_def(document,"A")->id;
        const uint32_t b = sulfur_x3d_find_def(document,"B")->id;
        const sulfur_status status = sulfur_x3d_document_convert(document,&diagnostic,&model);
        sulfur_x3d_document_destroy(document);
        assert_int_equal(fixture.libraries,1);
        assert_int_equal(fixture.nested,depth_limited ? 0 : 1);
        if (cancel) {
            assert_int_equal(status,SULFUR_STATUS_RESOURCE_BUSY);
            assert_int_equal(fixture.releases,3);
            assert_null(model);
            continue;
        }
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"External prototype: %s\n",diagnostic.reason);
        assert_int_equal(status,SULFUR_STATUS_SUCCESS);
        assert_int_equal(fixture.textures,2);
        assert_int_equal(fixture.requests,depth_limited ? 6 : 7);
        assert_int_equal(fixture.releases,depth_limited ? 4 : 5);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
        assert_int_equal(asset->material_image_count,1);
        const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
        bool recovered_texture = false, recovered_encoding = false;
        for (size_t i = 0; i < info->diagnostic_count; ++i) {
            const sulfur_x3d_document_diagnostic *attempt = &info->diagnostics[i];
            if (attempt->kind == SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED && strstr(attempt->effective_url,"classic.wrl") != NULL) {
                assert_true(attempt->recovered);
                assert_string_equal(attempt->node,"ExternProtoDeclare");
                recovered_encoding = true;
            }
            if (strcmp(attempt->node,"ImageTexture") != 0) continue;
            assert_true(attempt->recovered);
            assert_string_equal(attempt->source,"https://example.test/world/main.x3d");
            assert_int_equal(attempt->line,2);
            recovered_texture = true;
        }
        assert_true(recovered_texture && recovered_encoding);
        sulfur_scene_instance *instance;
        sulfur_x3d_runtime *runtime;
        assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
        sulfur_aabbd bounds;
        bool found;
        assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
        assert_true(found);
        assert_float_equal(bounds.min.x,-9,1e-6);
        assert_float_equal(bounds.max.x,10,1e-6);
        assert_float_equal(bounds.max.y,depth_limited ? 1 : 4,1e-6);
        assert_int_equal(sulfur_x3d_runtime_send(runtime,0,a,"set_position",SULFUR_X3D_SFVEC3F,
            (const double[]){12,0,0},3),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_send(runtime,0,b,"set_dimensions",SULFUR_X3D_SFVEC3F,
            (const double[]){10,1,1},3),SULFUR_STATUS_INVALID_ARGUMENT);
        assert_int_equal(sulfur_scene_instance_visible_bounds(instance,&bounds,&found),SULFUR_STATUS_SUCCESS);
        assert_float_equal(bounds.max.x,14,1e-6);
        sulfur_x3d_runtime_destroy(runtime);
        sulfur_scene_instance_destroy(instance);
        sulfur_x3d_destroy(model);
    }
}

static void test_x3d_runtime_inline_proto_url(void **state)
{
    (void)state;
    const char xml[] = START
        "<ExternProtoDeclare name='Portal' url='&quot;https://example.test/world/library.x3d#Portal&quot;'>"
        "<field name='scene' type='MFString' accessType='initializeOnly'/>"
        "<field name='enabled' type='SFBool' accessType='inputOutput'/></ExternProtoDeclare>"
        "<ProtoInstance DEF='Instance' name='Portal'><fieldValue name='scene' value='&quot;missing-scene.x3d&quot; "
        "&quot;https://example.test/world/fallback.x3d&quot;'/></ProtoInstance>" END;
    struct external_proto_fixture fixture = {0};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_external_proto_fixture,.resolve_user = &fixture};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,"https://example.test/world/main.x3d",
        &config,NULL,&document),SULFUR_STATUS_SUCCESS);
    const uint32_t authored = sulfur_x3d_find_def(document,"Instance")->id;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(fixture.requests,1);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,authored,"set_enabled",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *job;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,1,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    assert_int_equal(fixture.requests,3);
    assert_int_equal(fixture.releases,2);
    size_t count;
    const sulfur_x3d_document_diagnostic *entries = sulfur_x3d_runtime_diagnostics(runtime,&count,NULL,NULL);
    assert_int_equal(count,1);
    assert_true(entries[0].recovered);
    assert_string_equal(entries[0].source,"https://example.test/world/main.x3d");
    assert_string_equal(entries[0].effective_url,"https://example.test/world/missing-scene.x3d");
    assert_string_equal(entries[0].reason,"HTTP 404");
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_external_prototype_diagnostics(void **state)
{
    (void)state;
    const char xml[] = START
        "<ProtoDeclare name='Loop'><ProtoBody>"
        "<ExternProtoDeclare name='Again' url='&quot;#Loop&quot;'/>"
        "<Group><ProtoInstance name='Again'/></Group></ProtoBody></ProtoDeclare>"
        "<ProtoInstance name='Loop'/><Shape><Box/></Shape>" END;
    sulfur_x3d_document *document;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count,1);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    assert_int_equal(info->unsupported_count, 0);
    assert_non_null(strstr(info->diagnostics[0].reason, "Recursive external prototype"));
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);

    const char invalid[] = START "<ExternProtoDeclare name='External' url='&quot;a.x3d&quot;'>"
        "<field name='v' type='SFInt32' accessType='initializeOnly' value='2'/></ExternProtoDeclare>" END;
    assert_int_equal(sulfur_x3d_document_load_memory(invalid,sizeof(invalid)-1,NULL,NULL,&diagnostic,&document),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(model);
    assert_non_null(strstr(diagnostic.reason,"defaults"));
    sulfur_x3d_document_destroy(document);
}

static void test_x3d_invalid_prototypes(void **state)
{
    (void)state;
    const char *const scenes[] = {
        START "<ProtoDeclare name='Loop'><ProtoBody><Group><ProtoInstance name='Loop'/></Group></ProtoBody>"
        "</ProtoDeclare><ProtoInstance name='Loop'/>" END,
        START "<ProtoDeclare name='Bad'><ProtoInterface><field name='f' type='SFColor' accessType='inputOutput'/>"
        "</ProtoInterface><ProtoBody><Transform><IS><connect nodeField='translation' protoField='f'/></IS></Transform>"
        "</ProtoBody></ProtoDeclare><ProtoInstance name='Bad'/>" END,
        START "<ProtoInstance name='Forward'/><ProtoDeclare name='Forward'><ProtoBody><Group/></ProtoBody></ProtoDeclare>" END,
        START "<ProtoDeclare name='Bad'><ProtoInterface><field name='f' type='SFInt32' accessType='inputOnly' value='1'/>"
        "</ProtoInterface><ProtoBody><Group/></ProtoBody></ProtoDeclare>" END,
    };
    for (size_t i = 0; i < sizeof(scenes)/sizeof(*scenes); ++i) {
        sulfur_x3d_document *document;
        sulfur_x3d_document_diagnostic diagnostic;
        sulfur_x3d *model = NULL;
        assert_int_equal(sulfur_x3d_document_load_memory(scenes[i],strlen(scenes[i]),NULL,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(model);
        assert_true(diagnostic.line > 0);
        sulfur_x3d_document_destroy(document);
    }
}

static void test_x3d_hanim_skeleton(void **state)
{
    (void)state;
    const char xml[] = START
        "<HAnimHumanoid DEF='Human' name='figure' version='2.0' skeletalConfiguration='BASIC' loa='2'"
        " translation='10 0 0' bboxSize='20 20 20'>"
        "<HAnimJoint DEF='Root' containerField='skeleton' name='humanoid_root' translation='2 0 0'>"
        "<HAnimJoint DEF='Bend' center='1 0 0' llimit='-0.1 0 0' ulimit='0.1 0 0' stiffness='1 0 0'"
        " limitOrientation='0 0 1 1'>"
        "<HAnimSegment DEF='Part' mass='2' centerOfMass='2 0 0' momentsOfInertia='3 0 0 0 2 0 0 0 1'>"
        "<Coordinate DEF='PartCoord' point='0 0 0 1 0 0 0 1 0'/>"
        "<HAnimSite DEF='Marker' translation='2 0 0' scale='2 1 1'>"
        "<Shape DEF='BoxShape'><Box/></Shape><Viewpoint DEF='Following' position='0 0 3'/></HAnimSite>"
        "</HAnimSegment></HAnimJoint></HAnimJoint>"
        "<HAnimJoint USE='Root' containerField='joints'/><HAnimJoint USE='Bend' containerField='joints'/>"
        "<HAnimSegment USE='Part' containerField='segments'/><HAnimSite USE='Marker' containerField='sites'/>"
        "<HAnimSite DEF='Fixed' containerField='viewpoints' translation='0 5 0'><Viewpoint position='0 0 3'/>"
        "</HAnimSite></HAnimHumanoid>"
        "<TimeSensor DEF='Clock' cycleInterval='2' loop='true'/>"
        "<PositionInterpolator DEF='Shift' key='0 1' keyValue='2 0 0 4 0 0'/>"
        "<OrientationInterpolator DEF='Turn' key='0 1' keyValue='0 0 1 0 0 0 1 3.1415926'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Shift' toField='set_fraction'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Turn' toField='set_fraction'/>"
        "<ROUTE fromNode='Shift' fromField='value_changed' toNode='Root' toField='set_translation'/>"
        "<ROUTE fromNode='Turn' fromField='value_changed' toNode='Bend' toField='set_rotation'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance, *independent;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    assert_int_equal(asset->mesh_count,1);
    assert_int_equal(asset->camera_count,2);
    assert_int_equal(sulfur_x3d_get_scene_information(model)->unsupported_count,0);
    const sulfur_x3d_binding human = named_binding(document,model,"Human"), bend = named_binding(document,model,"Bend");
    const sulfur_x3d_binding part = named_binding(document,model,"Part"), marker = named_binding(document,model,"Marker");
    const sulfur_x3d_binding box = named_binding(document,model,"BoxShape"), fixed = named_binding(document,model,"Fixed");
    assert_true(human.has_bounds);
    assert_float_equal(human.bounds_size.x,20,1e-6);
    assert_string_equal(sulfur_scene_get_definition(asset->native_scene,human.definition)->name,"figure");
    assert_true(sulfur_scene_get_definition(asset->native_scene,bend.definition)->joint);
    assert_float_equal(sulfur_x3d_find_field(document,bend.source_node,"llimit")->value.numbers[0],-.1,1e-6);
    assert_float_equal(sulfur_x3d_find_field(document,part.source_node,"momentsOfInertia")->value.numbers[4],2,1e-6);
    const uint32_t place = sulfur_scene_next_occurrence(asset,marker.definition,UINT32_MAX);
    const uint32_t fixed_place = sulfur_scene_next_occurrence(asset,fixed.definition,UINT32_MAX);
    assert_int_not_equal(place,UINT32_MAX);
    assert_int_not_equal(fixed_place,UINT32_MAX);
    assert_int_equal(sulfur_scene_next_occurrence(asset,marker.definition,place),UINT32_MAX);
    const uint32_t part_place = sulfur_scene_next_occurrence(asset,part.definition,UINT32_MAX);
    assert_int_equal(sulfur_scene_next_occurrence(asset,part.definition,part_place),UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&independent),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(independent),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,place,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],14,1e-5);
    assert_float_equal(world.m[7],1,1e-5);
    assert_float_equal(world.m[4],2,1e-5);
    assert_int_equal(sulfur_scene_instance_get_world_f64(independent,place,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[7],0,1e-5);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,fixed_place,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],10,1e-5);
    assert_float_equal(world.m[7],5,1e-5);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,bend.source_node,"set_visible",SULFUR_X3D_SFBOOL,
        (const double[]){0},1),SULFUR_STATUS_SUCCESS);
    bool visible;
    assert_int_equal(sulfur_scene_instance_get_visible(instance,place,&visible),SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    const sulfur_x3d_node_ref target = {0,bend.source_node};
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"addChildren",SULFUR_X3D_MFNODE,
        &(const sulfur_x3d_node_ref){0,box.source_node},1),SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_x3d_node_ref segment = {0,part.source_node};
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"removeChildren",SULFUR_X3D_MFNODE,
        &segment,1),SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_scene_occurrence_exists(sulfur_scene_instance_get_asset(instance),part_place));
    assert_true(sulfur_scene_occurrence_exists(sulfur_scene_instance_get_asset(independent),part_place));
    assert_int_equal(sulfur_x3d_runtime_send_nodes(runtime,target,"addChildren",SULFUR_X3D_MFNODE,
        &segment,1),SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),part.definition,UINT32_MAX),UINT32_MAX);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(independent);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static sulfur_status hanim_pick_deform(const sulfur_scene_instance *instance,uint32_t occurrence,
    sulfur_vec3f *positions,sulfur_vec3f *normals,uint32_t count,void *user)
{
    (void)user;
    return sulfur_scene_deform_cpu(instance,occurrence,positions,normals,NULL,count);
}

static void test_x3d_hanim_deformation(void **state)
{
    (void)state;
    const char xml[] = START
        "<HAnimHumanoid DEF='Human' name='figure' version='2.0' translation='1 0 0' jointBindingPositions='2 0 0 0 0 0'>"
        "<Coordinate DEF='LivePoints' containerField='skinCoord' point='13 0 0 12 1 0 12 0 1 12 -1 0'/>"
        "<Coordinate containerField='skinBindingCoords' point='3 0 0 2 1 0 2 0 1 2 -1 0'/>"
        "<Normal DEF='LiveNormals' containerField='skinNormal' vector='0 1 0'/>"
        "<Normal containerField='skinBindingNormals' vector='1 0 0'/>"
        "<HAnimJoint DEF='Root' containerField='skeleton' name='humanoid_root' translation='2 0 0'"
        " skinCoordIndex='0 0 1 2 3' skinCoordWeight='0.125 0.125 1 1 1'>"
        "<HAnimSegment DEF='Bone' name='bone'>"
        "<Coordinate DEF='BonePoints' point='0 0 0 1 0 0 0 1 0'/>"
        "<HAnimDisplacer DEF='BoneMove' coordIndex='0' displacements='1 0 0' weight='-0.25' name='bone-offset'/>"
        "<Shape DEF='Rigid'><IndexedFaceSet coordIndex='0 1 2 -1'><Coordinate USE='BonePoints'/></IndexedFaceSet></Shape>"
        "</HAnimSegment>"
        "<HAnimJoint DEF='Bend' name='bend' skinCoordIndex='0 0 0' skinCoordWeight='0.25 0.25 0.25'>"
        "<HAnimDisplacer DEF='One' coordIndex='0' displacements='1 0 0'/>"
        "<HAnimDisplacer DEF='Two' coordIndex='0' displacements='0 1 0' weight='0.25'/>"
        "</HAnimJoint></HAnimJoint>"
        "<HAnimJoint USE='Root' containerField='joints'/><HAnimJoint USE='Bend' containerField='joints'/>"
        "<Shape DEF='Surface' containerField='skin'><IndexedFaceSet coordIndex='0 1 2 -1 0 2 3 -1'"
        " texCoordIndex='0 1 2 -1 3 2 1 -1' normalIndex='0 0 0 -1 0 0 0 -1'>"
        "<Coordinate USE='LivePoints'/><Normal USE='LiveNormals'/>"
        "<TextureCoordinate point='0 0 1 0 0 1 1 1'/></IndexedFaceSet></Shape>"
        "</HAnimHumanoid><Transform translation='10 0 0'><HAnimHumanoid USE='Human'/></Transform>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_runtime *runtime;
    sulfur_scene_instance *instance, *independent;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(xml,NULL,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_status status = sulfur_x3d_document_convert(document,&diagnostic,&model);
    if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"HAnim conversion %s: %s\n",diagnostic.field,diagnostic.reason);
    assert_int_equal(status,SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_binding surface = named_binding(document,model,"Surface"), rigid = named_binding(document,model,"Rigid");
    const sulfur_x3d_binding bend = named_binding(document,model,"Bend");
    const uint32_t displacer = sulfur_x3d_find_def(document,"One")->id;
    sulfur_x3d_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset,surface.definition,UINT32_MAX);
    const uint32_t reused = sulfur_scene_next_occurrence(asset,surface.definition,occurrence);
    const uint32_t segment = sulfur_scene_next_occurrence(asset,rigid.definition,UINT32_MAX);
    assert_int_not_equal(occurrence,UINT32_MAX);
    assert_int_not_equal(reused,UINT32_MAX);
    assert_int_not_equal(segment,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&independent),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(independent),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,occurrence);
    assert_non_null(mesh->skin);
    assert_int_equal(mesh->skin->joint_count,2);
    assert_int_equal(mesh->morph_count,2);
    assert_int_equal(mesh->geometry.vertex_count,5);
    assert_int_equal(sulfur_scene_node_mesh(instance,segment)->morph_count,1);
    assert_string_equal(sulfur_scene_node_mesh(instance,segment)->morphs[0].name,"bone-offset");
    sulfur_mat4f palette[2];
    assert_int_equal(sulfur_scene_skin_palette(instance,occurrence,palette,NULL,2),SULFUR_STATUS_SUCCESS);
    for (size_t i = 0; i < 2; ++i) {
        assert_float_equal(palette[i].m[0],1,1e-5);
        assert_float_equal(palette[i].m[3],0,1e-5);
    }
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,bend.source_node,"set_rotation",SULFUR_X3D_SFROTATION,
        (const double[]){0,0,1,1.5707963267948966},4),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,displacer,"set_weight",SULFUR_X3D_SFFLOAT,
        (const double[]){-.5},1),SULFUR_STATUS_SUCCESS);
    sulfur_vec3f positions[6], normals[6], repeat[6], original[6];
    assert_int_equal(sulfur_scene_deform_cpu(instance,occurrence,positions,normals,NULL,6),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deform_cpu(instance,reused,repeat,NULL,NULL,6),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deform_cpu(independent,occurrence,original,NULL,NULL,6),SULFUR_STATUS_SUCCESS);
    uint32_t seam_vertices = 0;
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
        if (mesh->geometry.positions[i].x != 3) continue;
        ++seam_vertices;
        assert_int_equal(mesh->skin->first_influence[i+1]-mesh->skin->first_influence[i],5);
        assert_float_equal(positions[i].x,2,1e-5);
        assert_float_equal(positions[i].y,.25,1e-5);
        assert_float_equal(normals[i].x,.31622776,1e-5);
        assert_float_equal(normals[i].y,.9486833,1e-5);
        assert_float_equal(repeat[i].x,positions[i].x,1e-5);
        assert_float_equal(repeat[i].y,positions[i].y,1e-5);
        assert_float_equal(original[i].x,3,1e-5);
        assert_float_equal(original[i].y,.25,1e-5);
    }
    assert_int_equal(seam_vertices,2);
    assert_int_equal(sulfur_scene_deform_cpu(instance,segment,positions,NULL,NULL,6),SULFUR_STATUS_SUCCESS);
    assert_float_equal(positions[0].x,-.25,1e-5);
    sulfur_aabbd bounds, second_bounds;
    assert_int_equal(sulfur_scene_deformed_bounds(instance,occurrence,&bounds),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deformed_bounds(instance,reused,&second_bounds),SULFUR_STATUS_SUCCESS);
    assert_float_equal(fmin(bounds.max.x,second_bounds.max.x),3,1e-5);
    assert_float_equal(fmax(bounds.max.x,second_bounds.max.x),13,1e-5);
    const sulfur_rayd ray = {.origin = {10,.55,.2},.direction = {-1,0,0}};
    sulfur_scene_pick_hit hit;
    size_t hits;
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,20,hanim_pick_deform,NULL,&hit,1,&hits),SULFUR_STATUS_SUCCESS);
    assert_int_equal(hits,1);
    assert_int_equal(hit.occurrence,bounds.max.x < second_bounds.max.x ? occurrence : reused);
    assert_float_equal(hit.distance,7,1e-5);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,displacer,"set_displacements",SULFUR_X3D_MFVEC3F,
        (const double[]){2,0,0},3),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deform_cpu(instance,occurrence,positions,normals,NULL,6),SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
        if (mesh->geometry.positions[i].x == 3) assert_float_equal(positions[i].y,-.25,1e-5);
    }
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,displacer,"set_coordIndex",SULFUR_X3D_MFINT32,
        (const double[]){7},1),SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,displacer,"set_coordIndex",SULFUR_X3D_MFINT32,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deform_cpu(instance,occurrence,positions,normals,NULL,6),SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
        if (mesh->geometry.positions[i].y == 1) assert_float_equal(positions[i].y,0,1e-5);
    }
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(independent);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_hanim_motion(void **state)
{
    (void)state;
    const char xml[] = START
        "<HAnimHumanoid DEF='Human' name='actor' motionsEnabled='true false'>"
        "<Coordinate DEF='Points' containerField='skinCoord' point='0 0 0 1 0 0 0 1 0'/>"
        "<HAnimJoint DEF='Joint' name='humanoid_root' containerField='skeleton' translation='0 2 0' "
        "skinCoordIndex='0 1 2' skinCoordWeight='1 1 1'/>"
        "<Shape DEF='Skin' containerField='skin'><IndexedFaceSet coordIndex='0 1 2 -1'>"
        "<Coordinate USE='Points'/></IndexedFaceSet></Shape>"
        "<HAnimMotion DEF='Move' name='motion' joints='humanoid_root, IGNORED' "
        "channels='4 Xposition Zrotation Xrotation Yposition, 1 Zposition' channelsEnabled='true true true false' "
        "frameDuration='0.5' frameIncrement='2' loop='true' startFrame='1' endFrame='4' "
        "values='0 0 0 99 0 1 90 90 99 0 2 0 0 99 0 3 0 0 99 0 4 0 0 99 0'/>"
        "<HAnimMotion DEF='Scale' name='scale' joints='humanoid_root' channels='1 Zscale' "
        "frameDuration='0.5' frameIncrement='0' values='2 3'/>"
        "</HAnimHumanoid><TimeSensor DEF='Clock' cycleInterval='10' enabled='false'/>"
        "<ROUTE fromNode='Move' fromField='cycleTime' toNode='Clock' toField='set_startTime'/>" END;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance,*independent;
    sulfur_x3d_runtime *runtime,*other;
    assert_int_equal(load(xml,NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const uint32_t motion = sulfur_x3d_find_def(document,"Move")->id;
    const uint32_t scale = sulfur_x3d_find_def(document,"Scale")->id;
    const uint32_t humanoid = sulfur_x3d_find_def(document,"Human")->id;
    const sulfur_x3d_binding joint = named_binding(document,model,"Joint"), skin = named_binding(document,model,"Skin");
    sulfur_x3d_document_destroy(document);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset,joint.definition,UINT32_MAX);
    const uint32_t surface = sulfur_scene_next_occurrence(asset,skin.definition,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&independent),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,independent,&other),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_motion_count(runtime),2);
    sulfur_x3d_runtime_trace(runtime,true);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(other,20,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_motion_information info;
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame_count,5);
    assert_int_equal(info.frame,1);
    assert_float_equal(sulfur_x3d_runtime_motion_deadline(runtime),10.5,1e-6);
    assert_true(info.running);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],1,1e-5);
    assert_float_equal(world.m[7],2,1e-5);
    assert_float_equal(world.m[2],1,1e-5);
    assert_float_equal(world.m[4],1,1e-5);
    assert_float_equal(world.m[9],1,1e-5);
    sulfur_vec3f points[3];
    assert_int_equal(sulfur_scene_deform_cpu(instance,surface,points,NULL,NULL,3),SULFUR_STATUS_SUCCESS);
    assert_float_equal(points[0].x,1,1e-5);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,10.5,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,3);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,11.1,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,1);
    const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(runtime,0);
    assert_int_equal(trace->deliveries,2);
    assert_float_equal(trace->timestamp,11,1e-8);
    assert_int_equal(sulfur_x3d_runtime_get_motion(other,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,1);
    assert_int_equal(sulfur_x3d_runtime_step(other,20.25,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(independent,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],1,1e-5);
    sulfur_x3d_runtime_set_motion_blending(other,true);
    assert_int_equal(sulfur_x3d_runtime_step(other,20.375,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(independent,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],2.5,1e-5);
    assert_float_equal(world.m[7],2,1e-5);
    assert_int_equal(sulfur_x3d_runtime_get_motion(other,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,1);
    assert_int_equal(sulfur_x3d_runtime_step(other,20.75,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(independent,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],3,1e-5);
    assert_int_equal(sulfur_x3d_runtime_get_motion(other,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,3);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,motion,"set_frameIncrement",SULFUR_X3D_SFINT32,
        (const double[]){-1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,11.6,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,4);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,motion,"set_frameIncrement",SULFUR_X3D_SFINT32,
        (const double[]){0},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,motion,"next",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,15,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,1);
    assert_false(info.running);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,humanoid,"set_motionsEnabled",SULFUR_X3D_MFBOOL,
        (const double[]){0,1},2),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,15,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,scale,"set_frameIndex",SULFUR_X3D_SFINT32,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,1,&info),SULFUR_STATUS_SUCCESS);
    assert_true(info.enabled);
    assert_int_equal(info.frame,1);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,scale,"set_values",SULFUR_X3D_MFFLOAT,
        (const double[]){2,3,4},3),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,1,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame_count,3);
    assert_int_equal(info.end_frame,2);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,scale,"set_values",SULFUR_X3D_MFFLOAT,
        (const double[]){-1},1),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,scale,"set_frameDuration",SULFUR_X3D_SFTIME,
        (const double[]){.25},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,scale,"set_frameIncrement",SULFUR_X3D_SFINT32,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,16,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,1,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,2);
    assert_false(info.running);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,scale,"previous",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_motion(runtime,1,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame,1);
    sulfur_x3d_runtime_destroy(other);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(independent);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void test_x3d_invalid_hanim_motion(void **state)
{
    (void)state;
    const char *const scenes[] = {
        START "<HAnimMotion joints='IGNORED' channels='2 Xposition Xposition' values='1 2'/>" END,
        START "<HAnimMotion joints='IGNORED' channels='2 Xposition Yposition' values='1 2 3'/>" END,
        START "<HAnimHumanoid><HAnimJoint name='root' containerField='skeleton'/><HAnimMotion joints='Other' "
        "channels='1 Xposition' values='1'/></HAnimHumanoid>" END,
    };
    for (size_t i = 0; i < sizeof(scenes)/sizeof(*scenes); ++i) {
        sulfur_x3d_document *document;
        sulfur_x3d *model = NULL;
        assert_int_equal(load(scenes[i],NULL,NULL,&document),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_INVALID_ARGUMENT);
        assert_null(model);
        sulfur_x3d_document_destroy(document);
    }
}

static void test_x3d_runtime_inline_limits(void **state)
{
    (void)state;
    const char xml[] = START "<Inline load='false' url='&quot;missing.x3d&quot; &quot;first.x3d&quot;'/>" END;
    struct runtime_inline_fixture fixture = {0};
    const sulfur_x3d_configuration config = {.resolve_relative = resolve_runtime_inline_fixture,.resolve_user = &fixture,
        .composition.max_requests = 1};
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,"https://example.test/root/scene.x3d",
        &config,NULL,&document),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,0,1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_information info;
    assert_int_equal(sulfur_x3d_runtime_get_inline(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,info.node.scope,info.node.source_node,"set_load",SULFUR_X3D_SFBOOL,
        (const double[]){1},1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *job;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,0,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(fixture.requests,1);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,0),SULFUR_STATUS_INVALID_RANGE);
    sulfur_x3d_inline_job_destroy(job);
    assert_int_equal(sulfur_x3d_runtime_get_inline(runtime,0,&info),SULFUR_STATUS_SUCCESS);
    assert_true(info.load && !info.loaded && !info.pending);
    assert_int_equal(info.status,SULFUR_STATUS_INVALID_RANGE);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static void drain_scripts(sulfur_x3d_runtime *runtime,double time)
{
    for (unsigned i = 0; i < 1000 && sulfur_x3d_runtime_scripts_pending(runtime); ++i) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime,time,1),SULFUR_STATUS_SUCCESS);
        (void)thrd_sleep(&(struct timespec){.tv_nsec = 1000000},NULL);
    }
    const char *error = sulfur_x3d_runtime_script_error(runtime);
    if (error != NULL) print_error("%s\n",error);
    assert_null(error);
    assert_false(sulfur_x3d_runtime_scripts_pending(runtime));
}

struct script_resolver {
    unsigned requests;
    bool stop, cancelled;
};

static bool script_cancelled(void *user)
{
    return ((const struct script_resolver *)user)->cancelled;
}

static sulfur_status resolve_script(const char *source,const char *reference,size_t max_bytes,void *user,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    struct script_resolver *resolver = user;
    assert_string_equal(source,"https://example.test/models/original.x3d");
    if (resolver->requests++ == 0) {
        assert_string_equal(reference,"missing.js");
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    assert_string_equal(reference,"scripts/working.js");
    static const char program[] =
        "function initialize(time){position.x=gain;}"
        "let moved=0,prepared=0; if(typeof Browser!=='object')throw new Error('Browser unavailable');"
        "function prepareEvents(time){prepared=time;}"
        "function input(value,time){if(prepared!==time)throw new Error('prepare order');moved=value*gain;}"
        "function eventsProcessed(time){position=[moved,time,0];}"
        "function shutdown(time){}";
    assert_true(max_bytes >= sizeof(program)-1);
    *resource = (sulfur_asset_resource){.data = program,.size = sizeof(program)-1};
    location->effective = "https://example.test/resolved/working.js";
    resolver->cancelled = resolver->stop;
    return SULFUR_STATUS_SUCCESS;
}

static void test_script_routes(void **state)
{
    (void)state;
    const char source[] = START
        "<Transform DEF='Target'><Shape><Box/></Shape></Transform>"
        "<Script DEF='Program' mustEvaluate='true' url='&quot;missing.js&quot; "
        "&quot;ecmascript:function invalid(;&quot; &quot;scripts/working.js&quot;'>"
        "<field name='gain' type='SFFloat' accessType='initializeOnly' value='2'/>"
        "<field name='input' type='SFFloat' accessType='inputOnly'/>"
        "<field name='position' type='SFVec3f' accessType='outputOnly'/>"
        "</Script>"
        "<ROUTE fromNode='Program' fromField='position' toNode='Target' toField='set_translation'/>" END;
    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
    config.enable_scripts = true;
    struct script_resolver resolver = {.stop = true};
    config.resolve_relative = resolve_script;
    config.resolve_user = &resolver;
    config.cancelled = script_cancelled;
    config.cancel_user = &resolver;
    sulfur_x3d_document *document = NULL;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(source,&config,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_node *program = sulfur_x3d_find_def(document,"Program");
    assert_non_null(program);
    size_t count;
    const sulfur_x3d_field_definition *fields = sulfur_x3d_get_script_fields(document,program->id,&count);
    assert_int_equal(count,3);
    assert_int_equal(fields[2].type,SULFUR_X3D_SFVEC3F);
    sulfur_x3d *model = NULL;
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_RESOURCE_BUSY);
    assert_null(model);
    resolver = (struct script_resolver){0};
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_SUCCESS);
    assert_int_equal(resolver.requests,2);
    assert_int_equal(sulfur_x3d_get_route(model,0)->status,SULFUR_X3D_ROUTE_ACTIVE);
    sulfur_x3d_binding target;
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"Target")->id,&target),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset,target.definition,UINT32_MAX);
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime = NULL;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    char worker[4096];
    const char *root = getenv("TEST_SRCDIR"), *workspace = getenv("TEST_WORKSPACE");
    assert_non_null(root);
    assert_non_null(workspace);
    assert_true(snprintf(worker,sizeof(worker),"%s/%s/%s",root,workspace, getenv("SULFUR_TEST_WORKER")) < (int)sizeof(worker));
    const sulfur_x3d_script_configuration scripts = {.worker_path = worker};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime,&scripts),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime_trace(runtime,true);
    drain_scripts(runtime,2);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],2,1e-6);
    const double value = 4;
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,program->id,"input",SULFUR_X3D_SFFLOAT,&value,1),
        SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,2);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],8,1e-6);
    assert_float_equal(world.m[7],2,1e-6);
    assert_float_equal(sulfur_x3d_runtime_get_trace(runtime,0)->timestamp,2,0);
    sulfur_x3d_runtime_shutdown_scripts(runtime);
    drain_scripts(runtime,2);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_script_typed_geometry(void **state)
{
    (void)state;
    const char xml[] = START
        "<Shape DEF='Surface'><IndexedFaceSet DEF='Faces' solid='false'><Coordinate DEF='Points'/>"
        "</IndexedFaceSet></Shape><Transform DEF='Matrix.target'/><Transform DEF='Other'/><Group DEF='Link'/>"
        "<Shape DEF='Label'><Text DEF='TextNode'><FontStyle size='.5'/></Text></Shape>"
        "<Script DEF='Geometry' url='&quot;ecmascript:function initialize(){"
        "var value=new MFVec3f(); value[0].x=-1; value[1].x=1; value[2].y=1; value[3].x=-1; "
        "var v=new SFVec2d(3,4); var q=new SFRotation(0,1,0,Math.PI/2);"
        "if(Array.isArray(v)||v.length()!==5||v.multiply(2).divide(2).dot(v)!==25||"
        "Math.abs(q.multiply(q).multVec(new SFVec3f(1,0,0)).x+1)&gt;1e-9)"
        "throw new Error(&apos;field math&apos;);"
        "var color=new SFColorRGBA(0,0,0,.25); color.setHSV(0,1,1);"
        "if(color.r!==1||color.a!==.25||color.getHSV()[1]!==1)throw new Error(&apos;color&apos;);"
        "var utility=new VrmlMatrix(); utility.setTransform(new SFVec3f(2,0,0));"
        "if(utility[3][0]!==2||utility.multVecMatrix(new SFVec3f(3,0,0)).x!==5||"
        "utility.inverse()[3][0]!==-2)throw new Error(&apos;matrix utility&apos;);"
        "indices=new MFInt32(0,1,2,3,0,-1); points=value; "
        "matrix=new SFMatrix4d(); matrix[3]=1.0000000000000002; "
        "var pic=new SFImage(); pic.width=1; pic.height=1; pic.comp=4; "
        "pictures=new MFImage(pic); pictures[0].array[0]=0xff00ff80; "
        "links=new MFNode(reference,null); caption=new MFString(&apos;Ready&apos;);"
        "}&quot;'><field name='points' type='MFVec3f' accessType='outputOnly'/>"
        "<field name='indices' type='MFInt32' accessType='outputOnly'/>"
        "<field name='matrix' type='SFMatrix4d' accessType='outputOnly'/>"
        "<field name='pictures' type='MFImage' accessType='outputOnly'/>"
        "<field name='links' type='MFNode' accessType='outputOnly'/>"
        "<field name='caption' type='MFString' accessType='outputOnly'/>"
        "<field name='reference' type='SFNode' accessType='initializeOnly'><Group USE='Link'/></field></Script>"
        "<Script DEF='Consumer' url='&quot;ecmascript:function accept(value,time){"
        "if(!(value instanceof SFMatrix4d)||value[0]!==1||value[3]!==1.0000000000000002||"
        "value.transpose()[12]!==value[3]||value.multRight(value.inverse())[3]!==0)"
        "throw new Error(&apos;matrix transport&apos;); translation=new SFVec3f(time,1,0);}"
        "function pixels(value){"
        "if(!(value[0] instanceof SFImage)||value[0].width!==1||(value[0].array[0]&gt;&gt;&gt;0)!==0xff00ff80)"
        "throw new Error(&apos;image transport&apos;); other=[0,2,0];}"
        "function nodes(value){"
        "if(value[0]!==reference||value[1]!==null||!reference.equals(value[0])||"
        "reference.getNodeName()!==&apos;Group&apos;||Browser.currentScene.getNamedNode(&apos;Link&apos;)!==reference||"
        "Browser.currentScene.getNamedNode(&apos;Other&apos;)!==null||Browser.getName()!==&apos;Sulfur&apos;)"
        "throw new Error(&apos;node identity&apos;); scale=[2,2,2];}&quot;'>"
        "<field name='accept' type='SFMatrix4d' accessType='inputOnly'/>"
        "<field name='pixels' type='MFImage' accessType='inputOnly'/>"
        "<field name='nodes' type='MFNode' accessType='inputOnly'/>"
        "<field name='translation' type='SFVec3f' accessType='outputOnly'/>"
        "<field name='other' type='SFVec3f' accessType='outputOnly'/>"
        "<field name='scale' type='SFVec3f' accessType='outputOnly'/>"
        "<field name='reference' type='SFNode' accessType='initializeOnly'><Group USE='Link'/></field></Script>"
        "<ROUTE fromNode='Geometry' fromField='indices' toNode='Faces' toField='set_coordIndex'/>"
        "<ROUTE fromNode='Geometry' fromField='points' toNode='Points' toField='set_point'/>"
        "<ROUTE fromNode='Geometry' fromField='matrix' toNode='Consumer' toField='accept'/>"
        "<ROUTE fromNode='Geometry' fromField='pictures' toNode='Consumer' toField='pixels'/>"
        "<ROUTE fromNode='Geometry' fromField='links' toNode='Consumer' toField='nodes'/>"
        "<ROUTE fromNode='Geometry' fromField='caption' toNode='TextNode' toField='set_string'/>"
        "<ROUTE fromNode='Consumer' fromField='other' toNode='Other' toField='set_translation'/>"
        "<ROUTE fromNode='Consumer' fromField='scale' toNode='Other' toField='set_scale'/>"
        "<ROUTE fromNode='Consumer' fromField='translation' toNode='Matrix.target' toField='set_translation'/>" END;
    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
    config.enable_scripts = true;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml,&config,NULL,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert_int_equal(sulfur_x3d_document_convert(document,NULL,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    const uint32_t mesh = named_binding(document,model,"Surface").mesh;
    const uint32_t label = named_binding(document,model,"Label").mesh;
    const uint32_t transform = named_binding(document,model,"Matrix.target").definition;
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,mesh,NULL)->geometry.vertex_count,0);
    assert_int_equal(sulfur_scene_instance_mesh_resource(instance,label,NULL)->geometry.vertex_count,0);
    sulfur_x3d_runtime *runtime;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    char worker[4096];
    assert_true(snprintf(worker,sizeof(worker),"%s/%s/%s",getenv("TEST_SRCDIR"),
        getenv("TEST_WORKSPACE"), getenv("SULFUR_TEST_WORKER")) < (int)sizeof(worker));
    const sulfur_x3d_script_configuration scripts = {.worker_path = worker};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime,&scripts),SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,2);
    const sulfur_scene_mesh *rendered = sulfur_scene_instance_mesh_resource(instance,mesh,NULL);
    assert_int_equal(rendered->geometry.vertex_count,3);
    assert_int_equal(rendered->geometry.index_count,3);
    assert_float_equal(rendered->geometry.bounds.box.max.y,1,1e-6);
    assert_true(sulfur_scene_instance_mesh_resource(instance,label,NULL)->geometry.vertex_count > 3);
    sulfur_mat4d world;
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset,transform,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],2,1e-6);
    assert_float_equal(world.m[7],1,1e-6);
    const uint32_t other = named_binding(document,model,"Other").definition;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,
        sulfur_scene_next_occurrence(asset,other,UINT32_MAX),&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[7],2,1e-6);
    assert_float_equal(world.m[0],2,1e-6);
    const uint32_t faces = sulfur_x3d_find_def(document,"Faces")->id;
    const double invalid[] = {0,1,9,-1};
    for (unsigned i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_x3d_runtime_step(runtime,3+i,1),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_x3d_runtime_send(runtime,0,faces,"set_coordIndex",SULFUR_X3D_MFINT32,invalid,4),
            SULFUR_STATUS_INVALID_ARGUMENT);
    }
    size_t diagnostic_count;
    const sulfur_x3d_document_diagnostic *diagnostics = sulfur_x3d_runtime_diagnostics(runtime,&diagnostic_count,NULL,NULL);
    assert_int_equal(diagnostic_count,2);
    assert_int_equal(diagnostics[0].kind,SULFUR_X3D_DIAGNOSTIC_FIELD);
    assert_true(diagnostics[0].recovered);
    assert_string_equal(diagnostics[0].field,"coordIndex");
    assert_int_equal(diagnostics[1].kind,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE);
    assert_int_equal(diagnostics[1].occurrences,2);
    assert_string_equal(diagnostics[1].def,"Faces");
    assert_string_equal(diagnostics[1].field,"set_coordIndex");
    assert_ptr_equal(sulfur_scene_instance_mesh_resource(instance,mesh,NULL),rendered);
    sulfur_x3d_runtime_shutdown_scripts(runtime);
    drain_scripts(runtime,4);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_script_scene_access(void **state)
{
    (void)state;
    const char source[] = START
        "<Transform DEF='Target' translation='1 0 0'><Shape><Box/></Shape></Transform>"
        "<Transform DEF='Other'><Shape><Box/></Shape></Transform>"
        "<PositionInterpolator DEF='Path' key='0 1' keyValue='1 2 3 4 5 6'/>"
        "<Script DEF='Program' directOutput='true'>"
        "<field name='node' type='SFNode' accessType='initializeOnly'><Transform USE='Target'/></field>"
        "<field name='second' type='SFNode' accessType='initializeOnly'><Transform USE='Other'/></field>"
        "<field name='path' type='SFNode' accessType='initializeOnly'><PositionInterpolator USE='Path'/></field>"
        "<![CDATA["
        "function initialize(t){"
        " if(Browser.getCurrentTime()!==t)throw new Error('timestamp');"
        " if(path.value_changed.x!==1 || path.keyValue[1].y!==5 || "
        " !node.getNodeType().includes(X3DConstants.X3DNode)||"
        " !node.getFieldDefinitions().some(f=>f.name==='translation'&&f.dataType===X3DConstants.SFVec3f))"
        " throw new Error('field inspection');"
        " let r, c;"
        " try{r=Browser.addRoute(node,'translation_changed',second,'set_translation')}catch(e){throw Error('addRoute '+e)}"
        " try{Browser.deleteRoute(r)}catch(e){throw Error('deleteRoute '+e)}"
        " try{c=Browser.createNode('Group',node)}catch(e){throw Error('createNode '+e)}"
        " try{Browser.removeNode(c)}catch(e){throw Error('removeNode '+e)}"
        " let revoked=false; try{Browser.removeNode(c)}catch(e){revoked=true}"
        " if(!revoked)throw new Error('expired handle');"
        " let denied=false; try{__sulfur_sai('write',['00000000000000000000000000000000','translation',[5,0,0]])}catch(e){denied=true}"
        " if(!denied)throw new Error('forged handle');"
        " if(new Uint8Array(Browser.getResource(17))[0]!==42)throw new Error('resource contents');"
        " denied=false; try{Browser.getResource(18)}catch(e){denied=true}"
        " if(!denied)throw new Error('unrelated resource');"
        " try{node.translation=[node.translation.x+3,0,0]}catch(e){throw Error('translation '+e)}"
        "}"
        "]]></Script>" END;
    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
    config.enable_scripts = true;
    sulfur_x3d_document *document = NULL;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(source,&config,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model = NULL;
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_x3d_binding target, other;
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"Target")->id,&target),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"Other")->id,&other),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime = NULL;
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    char worker[4096];
    assert_true(snprintf(worker,sizeof(worker),"%s/%s/%s",getenv("TEST_SRCDIR"),
        getenv("TEST_WORKSPACE"), getenv("SULFUR_TEST_WORKER")) < (int)sizeof(worker));
    const unsigned char bytes[] = {42};
    const sulfur_x3d_node *program = sulfur_x3d_find_def(document,"Program");
    const sulfur_x3d_script_resource resources[] = {
        {{0,program->id},17,bytes,sizeof(bytes)},
        {{0,program->id+1},18,bytes,sizeof(bytes)},
    };
    const sulfur_x3d_script_configuration scripts = {.worker_path = worker,.allow_hierarchy = true,.allow_routes = true,
        .resources = resources,.resource_count = sizeof(resources)/sizeof(*resources)};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime,&scripts),SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,3);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,
        sulfur_scene_next_occurrence(asset,target.definition,UINT32_MAX),&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],4,1e-6);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,
        sulfur_scene_next_occurrence(asset,other.definition,UINT32_MAX),&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],0,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static sulfur_status resolve_script_replacement(const char *source,const char *reference,size_t max_bytes,
    void *user,sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    assert_string_equal(source,"https://example.test/models/original.x3d");
    unsigned *requests = user;
    ++*requests;
    if (strcmp(reference,"missing.js") == 0) return SULFUR_STATUS_TRANSFER_FAILED;
    assert_string_equal(reference,"new/working.js");
    static const char program[] = "function initialize(t){position=[20,0,t];}"
        "function trigger(){url=new MFString('ecmascript:function initialize(t){position=[30,0,t];}');}";
    assert_true(max_bytes >= sizeof(program)-1);
    *resource = (sulfur_asset_resource){.data = program,.size = sizeof(program)-1};
    location->effective = "https://example.test/redirected/working.js";
    return SULFUR_STATUS_SUCCESS;
}

static void record_script_shutdown(double timestamp,const char *message,void *user)
{
    assert_string_equal(message,"old script shut down");
    *(double *)user = timestamp;
}

static void test_script_cascade_and_replacement(void **state)
{
    (void)state;
    const char source[] = START
        "<Transform DEF='Target'><Shape><Box/></Shape></Transform>"
        "<Script DEF='First'>"
        "<field name='trigger' type='SFFloat' accessType='inputOnly'/>"
        "<field name='answer' type='SFFloat' accessType='inputOnly'/>"
        "<field name='request' type='SFFloat' accessType='outputOnly'/>"
        "<field name='position' type='SFVec3f' accessType='outputOnly'/>"
        "<![CDATA[let last=0, posts=0;"
        "function initialize(){"
        " let a=new SFVec3f(2,0,0).normalize(), b=new SFVec3f(0,3,0).normalize();"
        " let turned=new SFRotation(a,b).multVec(a);"
        " if(a.cross(b).z!==1 || Math.abs(turned.dot(b)-1)>1e-8)throw Error('vector bindings');"
        " request=2;"
        "}"
        "function trigger(v,t){if(Browser.getCurrentTime()!==t)throw Error('input clock');request=v;}"
        "function answer(v){last=v;}"
        "function eventsProcessed(t){position=[last,++posts,t];}"
        "function shutdown(){Browser.println('old script shut down');}]]></Script>"
        "<Script DEF='Second'>"
        "<field name='accept' type='SFFloat' accessType='inputOnly'/>"
        "<field name='reply' type='SFFloat' accessType='outputOnly'/>"
        "<![CDATA[let offset;"
        "function initialize(){offset=10;}"
        "function accept(v,t){if(Browser.getCurrentTime()!==t)throw Error('reply clock');reply=v+offset;}]]></Script>"
        "<ROUTE fromNode='First' fromField='request' toNode='Second' toField='accept'/>"
        "<ROUTE fromNode='Second' fromField='reply' toNode='First' toField='answer'/>"
        "<ROUTE fromNode='First' fromField='position' toNode='Target' toField='set_translation'/>" END;
    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
    unsigned requests = 0;
    config.enable_scripts = true;
    config.resolve_relative = resolve_script_replacement;
    config.resolve_user = &requests;
    sulfur_x3d_document *document = NULL;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(source,&config,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model = NULL;
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_x3d_binding target;
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"Target")->id,&target),SULFUR_STATUS_SUCCESS);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset,target.definition,UINT32_MAX);
    sulfur_scene_instance *instance = NULL;
    sulfur_x3d_runtime *runtime = NULL;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    char worker[4096];
    assert_true(snprintf(worker,sizeof(worker),"%s/%s/%s",getenv("TEST_SRCDIR"),
        getenv("TEST_WORKSPACE"), getenv("SULFUR_TEST_WORKER")) < (int)sizeof(worker));
    double shutdown_time = -1;
    const sulfur_x3d_script_configuration scripts = {.worker_path = worker,.print = record_script_shutdown,
        .print_user = &shutdown_time};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime,&scripts),SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,2);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],12,1e-6);
    assert_float_equal(world.m[7],1,1e-6);
    const sulfur_x3d_node_ref first = {0,sulfur_x3d_find_def(document,"First")->id};
    const double trigger = 4;
    assert_int_equal(sulfur_x3d_runtime_send(runtime,first.scope,first.source_node,"trigger",SULFUR_X3D_SFFLOAT,&trigger,1),
        SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,2);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],14,1e-6);
    assert_float_equal(world.m[7],2,1e-6);
    assert_float_equal(world.m[11],2,1e-6);

    const char *obsolete[] = {"ecmascript:function initialize(){position=[-100,0,0];}"};
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,first,"set_url",SULFUR_X3D_MFSTRING,obsolete,1),
        SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *old = NULL, *job = NULL;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,2,&old),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_inline_job_is_script(old));
    const char *urls[] = {"missing.js","ecmascript:function broken(;","new/working.js"};
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,first,"url",SULFUR_X3D_MFSTRING,urls,3),
        SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_x3d_inline_job_cancelled(old));
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,old,2),SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_x3d_inline_job_destroy(old);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,2,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(requests,0);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(requests,2);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,3),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    drain_scripts(runtime,3);
    assert_float_equal(shutdown_time,2,1e-6);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],20,1e-6);
    assert_float_equal(world.m[11],3,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,first.scope,first.source_node,"trigger",SULFUR_X3D_SFFLOAT,&trigger,1),
        SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,3);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,3,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(requests,2);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,4),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    drain_scripts(runtime,4);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],30,1e-6);
    assert_float_equal(world.m[11],4,1e-6);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,first.scope,first.source_node,"set_load",SULFUR_X3D_SFBOOL,
        &(const double){0},1),SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,4);
    const char *deferred[] = {"ecmascript:function initialize(t){position=[40,0,t];}"};
    assert_int_equal(sulfur_x3d_runtime_send_strings(runtime,first,"url",SULFUR_X3D_MFSTRING,deferred,1),SULFUR_STATUS_SUCCESS);
    assert_false(isfinite(sulfur_x3d_runtime_inline_deadline(runtime)));
    assert_int_equal(sulfur_x3d_runtime_step(runtime,5,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,first.scope,first.source_node,"load",SULFUR_X3D_SFBOOL,
        &(const double){1},1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,5,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,5),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    drain_scripts(runtime,5);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],40,1e-6);
    assert_float_equal(world.m[11],5,1e-6);
    sulfur_x3d_runtime_shutdown_scripts(runtime);
    drain_scripts(runtime,5);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static sulfur_status resolve_script_inline(const char *source,const char *reference,size_t limit,void *user,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    (void)user;
    assert_string_equal(source,"https://example.test/models/original.x3d");
    assert_string_equal(reference,"program.x3d");
    static const char child[] = START
        "<ProtoDeclare name='Program'><ProtoInterface>"
        "<field name='input' type='SFVec3f' accessType='inputOnly'/>"
        "<field name='answer' type='SFVec3f' accessType='outputOnly'/>"
        "</ProtoInterface><ProtoBody><Group/>"
        "<Script DEF='ProgramScript'>"
        "<field name='receive' type='SFVec3f' accessType='inputOnly'/>"
        "<field name='result' type='SFVec3f' accessType='outputOnly'/>"
        "<IS><connect nodeField='receive' protoField='input'/><connect nodeField='result' protoField='answer'/></IS>"
        "<![CDATA[function receive(v){result=[v.x*2,0,0];}"
        "function shutdown(){Browser.println('old script shut down');}]]></Script>"
        "</ProtoBody></ProtoDeclare><ProtoInstance DEF='Worker' name='Program'/>"
        "<EXPORT localDEF='Worker' AS='Processor'/>" END;
    assert_true(limit >= sizeof(child)-1);
    *resource = (sulfur_asset_resource){.data = child,.size = sizeof(child)-1};
    location->effective = "https://example.test/models/program.x3d";
    return SULFUR_STATUS_SUCCESS;
}

static void test_script_inline_lifecycle(void **state)
{
    (void)state;
    const char source[] = START
        "<Transform DEF='Source'/><Transform DEF='Target'><Shape><Box/></Shape></Transform>"
        "<Inline DEF='Child' load='false' url='&quot;program.x3d&quot;'/>"
        "<IMPORT inlineDEF='Child' importedDEF='Processor' AS='Program'/>"
        "<ROUTE fromNode='Source' fromField='translation_changed' toNode='Program' toField='input'/>"
        "<ROUTE fromNode='Program' fromField='answer' toNode='Target' toField='set_translation'/>" END;
    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
    config.enable_scripts = true;
    config.resolve_relative = resolve_script_inline;
    sulfur_x3d_document *document = NULL;
    sulfur_x3d_document_diagnostic diagnostic;
    assert_int_equal(load(source,&config,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model = NULL;
    assert_int_equal(sulfur_x3d_document_convert(document,&diagnostic,&model),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_x3d_binding target;
    assert_int_equal(sulfur_x3d_get_binding(model,sulfur_x3d_find_def(document,"Target")->id,&target),SULFUR_STATUS_SUCCESS);
    const uint32_t occurrence = sulfur_scene_next_occurrence(asset,target.definition,UINT32_MAX);
    sulfur_scene_instance *instance = NULL;
    sulfur_x3d_runtime *runtime = NULL;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_create(model,instance,&runtime),SULFUR_STATUS_SUCCESS);
    char worker[4096];
    assert_true(snprintf(worker,sizeof(worker),"%s/%s/%s",getenv("TEST_SRCDIR"),
        getenv("TEST_WORKSPACE"), getenv("SULFUR_TEST_WORKER")) < (int)sizeof(worker));
    double shutdown_time = -1;
    const sulfur_x3d_script_configuration scripts = {.worker_path = worker,.print = record_script_shutdown,
        .print_user = &shutdown_time};
    assert_int_equal(sulfur_x3d_runtime_enable_scripts(runtime,&scripts),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,1,1),SULFUR_STATUS_SUCCESS);
    const uint32_t child = sulfur_x3d_find_def(document,"Child")->id;
    const uint32_t sender = sulfur_x3d_find_def(document,"Source")->id;
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,child,"set_load",SULFUR_X3D_SFBOOL,
        (double[]){1},1),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job *job = NULL;
    assert_int_equal(sulfur_x3d_runtime_take_inline(runtime,2,&job),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_inline_job_load(job,&config),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_complete_inline(runtime,job,2),SULFUR_STATUS_SUCCESS);
    sulfur_x3d_inline_job_destroy(job);
    drain_scripts(runtime,2);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,sender,"set_translation",SULFUR_X3D_SFVEC3F,
        (double[]){3,0,0},3),SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,2);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],6,1e-6);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,3,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,sender,"set_translation",SULFUR_X3D_SFVEC3F,
        (double[]){9,0,0},3),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_step(runtime,3,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(runtime,0,child,"set_load",SULFUR_X3D_SFBOOL,
        (double[]){0},1),SULFUR_STATUS_SUCCESS);
    drain_scripts(runtime,3);
    assert_float_equal(shutdown_time,3,1e-6);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3],6,1e-6);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

static void test_recovered_animation_and_sensors(void **state)
{
    (void)state;
    const char xml[] = START
        "<OrientationInterpolator DEF='Neck' key='0 0.5 1' keyValue='0.7 0 0 0.4 0 0 0 0.4 0.7 0 0 0.4'/>"
        "<Transform DEF='Joint'/>"
        "<ROUTE fromNode='Neck' fromField='value_changed' toNode='Joint' toField='set_rotation'/>"
        "<LOD DEF='activeLOD' range='6 10'><Group/><Group/></LOD>"
        "<Script DEF='Preload'><field name='level_changed' type='SFInt32' accessType='inputOnly'/>"
        "<![CDATA[function level_changed(value){}]]></Script>"
        "<ROUTE fromNode='activeLOD' fromField='level_changed' toNode='Preload' toField='level_changed'/>"
        "<Inline DEF='Hello' load='false'/>"
        "<LoadSensor DEF='InlineLoadSensor' timeOut='5'><Inline USE='Hello' containerField='watchList'/></LoadSensor>"
        "<TimeSensor DEF='Clock'/>"
        "<ROUTE fromNode='InlineLoadSensor' fromField='loadTime' toNode='Clock' toField='set_startTime'/>"
        "<ROUTE fromNode='InlineLoadSensor' fromField='isLoaded' toNode='Clock' toField='set_enabled'/>"
        END;
    const sulfur_x3d_configuration config = {.skip_invalid_interpolators = true, .enable_scripts = true};
    sulfur_x3d_document *document = NULL;
    sulfur_x3d *model = NULL;
    assert_int_equal(load(xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const sulfur_x3d_scene_information *info = sulfur_x3d_get_scene_information(model);
    for (size_t i = 0; i < info->diagnostic_count; ++i) {
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "Skipped interpolator"), NULL);
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "unavailable"), NULL);
        assert_ptr_equal(strstr(info->diagnostics[i].reason, "unsupported node"), NULL);
    }
    assert_true(sulfur_x3d_route_count(model) >= 3);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        cmocka_set_test_filter(argv[1]);
    }
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_planar_geometry), cmocka_unit_test(test_nurbs_conversion), cmocka_unit_test(test_nurbs_advanced_conversion), cmocka_unit_test(test_elevation_grid), cmocka_unit_test(test_invalid_elevation_grids), cmocka_unit_test(test_elevation_inline),
        cmocka_unit_test(test_extrusion_conversion), cmocka_unit_test(test_extrusion_inline),
        cmocka_unit_test(test_invalid_extrusion_fields),
        cmocka_unit_test(test_extrusion_runtime),
        cmocka_unit_test(test_extrusion_prototype_instances),
        cmocka_unit_test(test_extrusion_touching_caps),
        cmocka_unit_test(test_document), cmocka_unit_test(test_field_types), cmocka_unit_test(test_invalid_documents),
        cmocka_unit_test(test_limits), cmocka_unit_test(test_resource_resolution),
        cmocka_unit_test(test_inline_composition), cmocka_unit_test(test_inline_failures),
        cmocka_unit_test(test_primitive_conversion), cmocka_unit_test(test_viewpoint_conversion),
        cmocka_unit_test(test_navigation_scene_nodes),
        cmocka_unit_test(test_background_hierarchy),
        cmocka_unit_test(test_time_sensor_playback),
        cmocka_unit_test(test_time_sensor_inline),
        cmocka_unit_test(test_sound_audio_clip), cmocka_unit_test(test_x3d_sound_graph),
        cmocka_unit_test(test_x3d_movie_audio_and_waveform), cmocka_unit_test(test_x3d_feedback_and_stereo_convolution),
        cmocka_unit_test(test_x3d_live_audio_sources), cmocka_unit_test(test_x3d_listener_outputs_and_priority),
        cmocka_unit_test(test_x3d_audio_processing), cmocka_unit_test(test_x3d_audio_stream_processing),
        cmocka_unit_test(test_x3d_acoustic_properties), cmocka_unit_test(test_x3d_acoustic_reflections_and_reverb),
        cmocka_unit_test(test_conformance_diagnostics), cmocka_unit_test(test_conformance_runtime_updates),
        cmocka_unit_test(test_conformance_time_sensor_chain),
        cmocka_unit_test(test_routes), cmocka_unit_test(test_script_routes), cmocka_unit_test(test_script_scene_access),
        cmocka_unit_test(test_script_cascade_and_replacement),
        cmocka_unit_test(test_script_inline_lifecycle), cmocka_unit_test(test_script_typed_geometry),
        cmocka_unit_test(test_pointing_sensors), cmocka_unit_test(test_spatial_drag_routes),
        cmocka_unit_test(test_key_and_string_sensors), cmocka_unit_test(test_environmental_sensors),
        cmocka_unit_test(test_geometry_routes), cmocka_unit_test(test_toggle_and_traditional_material_routes),
        cmocka_unit_test(test_inline_routes), cmocka_unit_test(test_inline_sensor_scopes),
        cmocka_unit_test(test_x3d_runtime_grouping), cmocka_unit_test(test_x3d_runtime_inline_jobs),
        cmocka_unit_test(test_x3d_runtime_inline_limits),
        cmocka_unit_test(test_gltf_inline_lifecycle),
        cmocka_unit_test(test_x3d_import_export_routes),
        cmocka_unit_test(test_x3d_local_prototypes), cmocka_unit_test(test_x3d_invalid_prototypes),
        cmocka_unit_test(test_x3d_prototype_internal_routes),
        cmocka_unit_test(test_x3d_external_prototypes),
        cmocka_unit_test(test_x3d_runtime_inline_proto_url),
        cmocka_unit_test(test_x3d_external_prototype_diagnostics),
        cmocka_unit_test(test_x3d_hanim_skeleton), cmocka_unit_test(test_x3d_hanim_deformation),
        cmocka_unit_test(test_archive_content_recovery),
        cmocka_unit_test(test_recovered_animation_and_sensors),
        cmocka_unit_test(test_x3d_hanim_motion), cmocka_unit_test(test_x3d_invalid_hanim_motion),
        cmocka_unit_test(test_interpolator_nodes), cmocka_unit_test(test_invalid_interpolator_nodes),
        cmocka_unit_test(test_conversion_diagnostics), cmocka_unit_test(test_group_transforms),
        cmocka_unit_test(test_shared_grouping), cmocka_unit_test(test_scene_expansion_limits),
        cmocka_unit_test(test_indexed_attributes), cmocka_unit_test(test_indexed_smoothing),
        cmocka_unit_test(test_explicit_topologies), cmocka_unit_test(test_coordinate_double),
        cmocka_unit_test(test_invalid_explicit_geometry), cmocka_unit_test(test_recover_invalid_polygon_face),
        cmocka_unit_test(test_nonplanar_coordinate_updates),
        cmocka_unit_test(test_advanced_material_conversion), cmocka_unit_test(test_material_textures),
        cmocka_unit_test(test_invalid_materials),
        cmocka_unit_test(test_pixel_textures), cmocka_unit_test(test_image_texture_conversion),
        cmocka_unit_test(test_runtime_image_texture),
        cmocka_unit_test(test_texture_material_maps), cmocka_unit_test(test_texture_diagnostics),
        cmocka_unit_test(test_texture_transform_conversion), cmocka_unit_test(test_invalid_texture_transform),
        cmocka_unit_test(test_spatial_text_layout), cmocka_unit_test(test_x3d_text_conversion),
        cmocka_unit_test(test_authored_lights), cmocka_unit_test(test_authored_light_versions),
        cmocka_unit_test(test_explicit_allocation_cleanup), cmocka_unit_test(test_material_allocation_cleanup),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
