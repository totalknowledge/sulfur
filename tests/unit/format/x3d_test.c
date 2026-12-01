#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPEN_X3D "<X3D profile='Immersive' version='4.0'>"
#define START OPEN_X3D "<Scene>"
#define END "</Scene></X3D>"

static sulfur_status load(const char *xml, const sulfur_x3d_config *config,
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
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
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
        {"<X3D profile='Full' version='5.0'><Scene/></X3D>", SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED},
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
        sulfur_x3d_config config = {.limits = limits[i]};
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
    sulfur_x3d_config config = {.resolve = resolve, .resolve_user = &releases};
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
        *location = (sulfur_asset_location){"https://example.test/models/house.x3d", INLINE_TEST_CHILD};
        bytes = child;
        size = sizeof(child) - 1;
    } else if (strcmp(reference, "room/part.x3d") == 0) {
        assert_string_equal(source, INLINE_TEST_CHILD);
        ++resolver->requested[6];
        *location = (sulfur_asset_location){INLINE_TEST_NESTED, INLINE_TEST_NESTED};
        bytes = nested;
        size = sizeof(nested) - 1;
    } else if (strcmp(reference, "textures/atlas.png") == 0 || strcmp(reference, "../textures/atlas.png") == 0) {
        assert_string_equal(source, reference[0] == '.' ? INLINE_TEST_NESTED : INLINE_TEST_CHILD);
        ++resolver->requested[7];
        *location = (sulfur_asset_location){INLINE_TEST_PNG, INLINE_TEST_PNG};
        bytes = png;
        size = sizeof(png);
    } else if (strcmp(reference, "loop.x3d") == 0) {
        *location = (sulfur_asset_location){"https://example.test/models/loop.x3d", NULL};
        bytes = recursive;
        size = sizeof(recursive) - 1;
    } else if (strcmp(reference, "alias-root.x3d") == 0) {
        ++resolver->requested[8];
        *location = (sulfur_asset_location){"https://example.test/models/alias-root.x3d", INLINE_TEST_ROOT};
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
    const sulfur_x3d_config config = {.resolve_relative = resolve_inline, .resolve_user = &resolver};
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
    const sulfur_x3d_scene_info *info = sulfur_x3d_get_scene_info(model);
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
        const sulfur_x3d_config config = {.resolve_relative = resolve_inline, .resolve_user = &resolver,
            .composition = cases[i].limits};
        sulfur_x3d_document *document;
        assert_int_equal(load(cases[i].xml, &config, NULL, &document), SULFUR_STATUS_SUCCESS);
        sulfur_x3d *model;
        assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
        sulfur_x3d_document_destroy(document);
        const sulfur_x3d_scene_info *info = sulfur_x3d_get_scene_info(model);
        assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 1);
        assert_int_equal(info->unsupported_count, 1);
        assert_int_equal(info->first_unsupported.kind, cases[i].kind);
        assert_string_equal(info->first_unsupported.source, cases[i].source);
        assert_non_null(strstr(info->first_unsupported.reason, cases[i].reason));
        assert_int_equal(resolver.calls, cases[i].calls);
        sulfur_x3d_destroy(model);
    }
    struct inline_resolver resolver = {.cancel_at = 1};
    const sulfur_x3d_config config = {.resolve_relative = resolve_inline, .resolve_user = &resolver,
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

static sulfur_x3d *convert_xml(const char *xml)
{
    sulfur_x3d_document *document;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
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
    assert_string_equal(sulfur_x3d_get_scene_info(model)->title, "Owned title");
    assert_int_equal(sulfur_x3d_get_scene_info(model)->unsupported_count, 0);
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
    const sulfur_x3d_scene_info *info = sulfur_x3d_get_scene_info(model);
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
    info = sulfur_x3d_get_scene_info(model);
    assert_int_equal(info->authored_viewpoint_count, 0);
    assert_int_equal(info->viewpoint_count, 1);
    assert_int_equal(asset->light_count, 0);
    assert_float_equal(info->background.x, 0, 1e-6f);
    assert_float_equal(asset->nodes[1].local.m[11], 10, 1e-6f);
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
    const sulfur_x3d_scene_info *info = sulfur_x3d_get_scene_info(model);
    assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 3);
    assert_int_equal(info->unsupported_count, 1);
    assert_string_equal(info->first_unsupported.node, "ImageTexture");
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
    assert_int_equal(sulfur_x3d_get_scene_info(model)->unsupported_count, 0);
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

    const sulfur_x3d_info *parsed = sulfur_x3d_get_info(document);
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
    const sulfur_x3d_config config = {.limits.max_depth = 300};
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
    const sulfur_x3d_info *document_info = sulfur_x3d_get_info(document);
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
        "<IndexedFaceSet coordIndex='0 1 2 3 4'><Coordinate point='0 0 0  1 0 0  2 0 0  2 1 0  0 1 0'/></IndexedFaceSet>",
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

#ifdef __linux__
static bool inject_allocation_failure;
static size_t remaining_allocations;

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
        "</IndexedLineSet></Shape>" END;
    sulfur_x3d_document *document;
    assert_int_equal(load(xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    size_t failures = 0;
    for (size_t i = 0; i < 250; ++i) {
        sulfur_x3d *model = NULL;
        remaining_allocations = i;
        inject_allocation_failure = true;
        const sulfur_status status = sulfur_x3d_document_convert(document, NULL, &model);
        inject_allocation_failure = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            assert_int_equal(sulfur_x3d_get_scene(model)->mesh_count, 2);
            sulfur_x3d_destroy(model);
            break;
        }
        assert_null(model);
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        ++failures;
    }
    assert_true(failures > 20 && failures < 250);
    sulfur_x3d_document_destroy(document);
}
#endif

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

static void test_material_textures(void **state)
{
    (void)state;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    assert_int_equal(load(material_texture_xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_x3d_document_convert(document, NULL, &model), SULFUR_STATUS_SUCCESS);
    const uint32_t physical = sulfur_x3d_find_def(document, "P")->id, texture = sulfur_x3d_find_def(document, "T")->id,
        traditional = sulfur_x3d_find_def(document, "M")->id, unlit = sulfur_x3d_find_def(document, "U")->id;
    uint32_t alias = UINT32_MAX;
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
    for (uint32_t id = 0; id < info->node_count; ++id) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document, id);
        if (node->use_target == physical) {
            alias = id;
            break;
        }
    }
    assert_int_not_equal(alias, UINT32_MAX);
    sulfur_x3d_document_destroy(document);
    assert_int_equal(sulfur_x3d_get_scene_info(model)->unsupported_count, 1);
    assert_int_equal(sulfur_x3d_get_scene_info(model)->mapping_fallback_count, 5);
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

#ifdef __linux__
static void test_material_allocation_cleanup(void **state)
{
    (void)state;
    sulfur_x3d_document *document;
    assert_int_equal(load(material_texture_xml, NULL, NULL, &document), SULFUR_STATUS_SUCCESS);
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
    assert_true(failures > 20 && failures < 400);
    sulfur_x3d_document_destroy(document);
}
#endif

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
    const sulfur_x3d_config config = {.resolve = resolve_texture_fixture, .resolve_user = &resolver};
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
    assert_int_equal(sulfur_x3d_get_scene_info(model)->unsupported_count, 0);
    sulfur_image_png_info png;
    sulfur_image_jpeg_info jpeg;
    assert_int_equal(sulfur_image_get_png_info(asset->material_images[first].image, &png), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_jpeg_info(asset->material_images[jpeg_id].image, &jpeg), SULFUR_STATUS_SUCCESS);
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
    const sulfur_x3d_scene_info *info = sulfur_x3d_get_scene_info(model);
    assert_int_equal(info->unsupported_count, 1);
    assert_string_equal(info->first_unsupported.node, "ImageTexture");
    assert_non_null(strstr(info->first_unsupported.reason, "missing.png retrieve"));
    assert_non_null(strstr(info->first_unsupported.reason, "data URI decode"));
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
    info = sulfur_x3d_get_scene_info(model);
    assert_int_equal(info->unsupported_count, 1);
    assert_string_equal(info->first_unsupported.field, "anisotropicDegree");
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
    const sulfur_x3d_scene_info *info = sulfur_x3d_get_scene_info(model);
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
    FILE *file = fopen("tests/unit/format/DejaVuSerif.ttf", "rb");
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
    assert_int_equal(sulfur_x3d_get_scene_info(model)->unsupported_count, 0);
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
    for (uint32_t i = 0; i < sulfur_x3d_get_info(document)->node_count; ++i) {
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

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_document), cmocka_unit_test(test_field_types), cmocka_unit_test(test_invalid_documents),
        cmocka_unit_test(test_limits), cmocka_unit_test(test_resource_resolution),
        cmocka_unit_test(test_inline_composition), cmocka_unit_test(test_inline_failures),
        cmocka_unit_test(test_primitive_conversion), cmocka_unit_test(test_viewpoint_conversion),
        cmocka_unit_test(test_conversion_diagnostics), cmocka_unit_test(test_group_transforms),
        cmocka_unit_test(test_shared_grouping), cmocka_unit_test(test_scene_expansion_limits),
        cmocka_unit_test(test_indexed_attributes), cmocka_unit_test(test_indexed_smoothing),
        cmocka_unit_test(test_explicit_topologies), cmocka_unit_test(test_coordinate_double),
        cmocka_unit_test(test_invalid_explicit_geometry),
        cmocka_unit_test(test_advanced_material_conversion), cmocka_unit_test(test_material_textures),
        cmocka_unit_test(test_invalid_materials),
        cmocka_unit_test(test_pixel_textures), cmocka_unit_test(test_image_texture_conversion),
        cmocka_unit_test(test_texture_material_maps), cmocka_unit_test(test_texture_diagnostics),
        cmocka_unit_test(test_texture_transform_conversion), cmocka_unit_test(test_invalid_texture_transform),
        cmocka_unit_test(test_spatial_text_layout), cmocka_unit_test(test_x3d_text_conversion),
        cmocka_unit_test(test_authored_lights), cmocka_unit_test(test_authored_light_versions),
#ifdef __linux__
        cmocka_unit_test(test_explicit_allocation_cleanup), cmocka_unit_test(test_material_allocation_cleanup),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
