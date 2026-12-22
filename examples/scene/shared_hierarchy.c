#include <sulfur/scene.h>

#include <stdio.h>

int main(void)
{
    sulfur_scene *scene = NULL;
    sulfur_scene_instance *working = NULL, *reference = NULL;
    sulfur_primitive_mesh *housing = NULL, *shaft = NULL;
    const sulfur_primitive_box_description box = {2, 1, 1, 1U, 1U, 1U, SULFUR_BOX_ALL_FACES};
    sulfur_status status = sulfur_primitive_box(&box, NULL, &housing);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_primitive_cylinder(.3f, 1.5f, 24U, 1U, SULFUR_REVOLVED_ALL_SURFACES, NULL, &shaft);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_create(NULL, &scene);
    }
    const sulfur_primitive_mesh *parts[] = {housing, shaft};
    const char *const names[] = {"Housing", "Drive shaft"};
    uint32_t assembly = 0U, shaft_definition = 0U, placement[2] = {0};
    sulfur_scene_node group = sulfur_scene_node_default();
    group.name = "Machinery assembly";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(scene, &group, &assembly);
    }
    sulfur_mesh_section sections[2] = {0};
    for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sections[i] = (sulfur_mesh_section){.topology = SULFUR_MESH_TRIANGLES,
            .index_count = parts[i]->geometry.index_count, .material = UINT32_MAX};
        const sulfur_scene_mesh mesh = {.name = names[i], .geometry = {.geometry = parts[i]->geometry,
            .sections = &sections[i], .section_count = 1U}};
        uint32_t mesh_id, component, edge;
        status = sulfur_scene_add_mesh(scene, &mesh, &mesh_id);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_scene_node node = sulfur_scene_node_default();
            node.name = names[i];
            node.mesh = mesh_id;
            status = sulfur_scene_add_definition(scene, &node, &component);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            shaft_definition = component;
            status = sulfur_scene_add_definition_child(scene, assembly, component, &edge);
        }
    }
    for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instantiate(scene, assembly, UINT32_MAX, &placement[i]);
    }
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_create(asset, &working);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_create(asset, &reference);
    }
    sulfur_scene_destroy(scene);

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mat4f offset = sulfur_transform_translation_f32((sulfur_vec3f){6, 0, 0});
        status = sulfur_scene_instance_set_local(working, placement[1], offset);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_set_local(reference, placement[1], offset);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_update(reference);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_update(working);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_set_definition_local(working, shaft_definition,
            sulfur_transform_translation_f32((sulfur_vec3f){0, .75f, 0}));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_update(working);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t second_shaft = sulfur_scene_next_occurrence(asset, shaft_definition, UINT32_MAX);
        const uint32_t first_shaft = sulfur_scene_next_occurrence(asset, shaft_definition, second_shaft);
        sulfur_mat4d a, b, original;
        sulfur_scene_stats stats;
        status = sulfur_scene_instance_get_world_f64(working, first_shaft, &a, NULL);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_get_world_f64(working, second_shaft, &b, NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_get_world_f64(reference, second_shaft, &original, NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_get_stats(working, &stats);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (a.m[3] != 0.0 || b.m[3] != 6.0 || a.m[7] != .75 || b.m[7] != .75 || original.m[7] != 0.0 ||
                stats.definitions != 3U || stats.occurrences != 6U || stats.mesh_resources != 2U ||
                sulfur_scene_instance_updated_nodes(working) != 2U)) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("Machinery assembly\n%u definitions, %u occurrences, %u unique meshes\n",
                stats.definitions, stats.occurrences, stats.mesh_resources);
            printf("%zu Scene asset bytes, %zu working instance bytes, %u updated occurrences\n",
                stats.owned_asset_bytes, stats.owned_instance_bytes, sulfur_scene_instance_updated_nodes(working));
            printf("Working shaft positions (%.2f, %.2f) and (%.2f, %.2f). Reference height %.2f.\n",
                a.m[3], a.m[7], b.m[3], b.m[7], original.m[7]);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Shared hierarchy failed: %s\n", sulfur_status_string(status));
    }
    sulfur_scene_instance_destroy(reference);
    sulfur_scene_instance_destroy(working);
    sulfur_primitive_mesh_destroy(shaft);
    sulfur_primitive_mesh_destroy(housing);
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
