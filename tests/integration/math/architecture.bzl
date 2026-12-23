_MathGraph = provider(fields = ["owners", "dependencies"])

def _collect(target, ctx):
    graph = []
    owners = []
    for attribute in ["deps", "implementation_deps"]:
        for dependency in getattr(ctx.rule.attr, attribute, []) if ctx.rule else []:
            if _MathGraph in dependency:
                graph.append(dependency[_MathGraph])
    if ctx.rule and target.label.workspace_name == "":
        for source in getattr(ctx.rule.attr, "srcs", []):
            for file in source.files.to_list():
                if file.is_source and file.extension == "c" and file.short_path.startswith(("src/math/", "src/mesh/")):
                    owners.append((file.short_path, str(target.label)))
    return [_MathGraph(
        owners = depset(owners, transitive = [entry.owners for entry in graph]),
        dependencies = depset([target.label], transitive = [entry.dependencies for entry in graph]),
    )]

_graph = aspect(implementation = _collect, attr_aspects = ["deps", "implementation_deps"])

def _dependencies(target):
    return target[_MathGraph].dependencies.to_list()

def _assert_architecture(ctx):
    native = [ctx.attr.core, ctx.attr.geometry, ctx.attr.native]
    allowed = [ctx.attr.core.label, ctx.attr.geometry.label, ctx.attr.native.label, ctx.attr.status.label, ctx.attr.ed25519.label]
    for target in native:
        for dep in _dependencies(target):
            if dep not in allowed:
                fail("Native Math target %s depends on %s" % (target.label, dep))
    if ctx.attr.geometry.label in _dependencies(ctx.attr.core):
        fail("Math Core depends on Math Geometry")
    scene_dependencies = _dependencies(ctx.attr.scene)
    for dep in scene_dependencies:
        if dep not in allowed + [ctx.attr.scene.label, ctx.attr.mesh_types.label, ctx.attr.appearance.label, ctx.attr.scheduler_native.label, ctx.attr.platform.label]:
            fail("Scene depends on %s" % dep)
    for dep in _dependencies(ctx.attr.audio):
        if dep not in [ctx.attr.audio.label, ctx.attr.core.label, ctx.attr.status.label, ctx.attr.ed25519.label] and dep.name != "sulfur_audio_headers":
            fail("Audio depends on %s" % dep)
    for dep in _dependencies(ctx.attr.scheduler_native):
        if dep not in [ctx.attr.scheduler_native.label, ctx.attr.status.label, ctx.attr.platform.label]:
            fail("Native Scheduler depends on %s" % dep)
    for target in [ctx.attr.appearance, ctx.attr.mesh_types]:
        for dep in _dependencies(target):
            if dep not in allowed + [ctx.attr.appearance.label, ctx.attr.mesh_types.label]:
                fail("Shared description target %s depends on %s" % (target.label, dep))
    for dep in _dependencies(ctx.attr.graphics):
        if dep == ctx.attr.scene.label or dep.name.startswith(("sulfur_format_image", "sulfur_format_audio",
                            "sulfur_format_video", "sulfur_format_model", "sulfur_video", "sulfur_audio")):
            fail("Direct Graphics depends on %s" % dep)
    renderer_deps = _dependencies(ctx.attr.graphics_scene)
    for dependency in [ctx.attr.scene, ctx.attr.graphics, ctx.attr.animation]:
        if dependency.label not in renderer_deps:
            fail("Graphics Scene must reuse %s" % dependency.label)
    for dependency in renderer_deps:
        if dependency.name.startswith(("sulfur_window", "sulfur_ui", "sulfur_input", "sulfur_event",
                                       "sulfur_format_fbx", "sulfur_format_obj", "sulfur_format_x3d", "sulfur_format_gltf")):
            fail("Graphics Scene depends on %s" % dependency)
    if ctx.attr.graphics_scene.label in _dependencies(ctx.attr.graphics):
        fail("Direct Graphics depends on scene rendering")
    if ctx.attr.geometry.label not in scene_dependencies or ctx.attr.mesh_types.label not in scene_dependencies:
        fail("Scene must use native Math Geometry and shared Mesh")
    for target in [ctx.attr.fbx, ctx.attr.x3d_scene, ctx.attr.graphics]:
        if ctx.attr.mesh_types.label not in _dependencies(target):
            fail("%s must use shared Mesh" % target.label)
    if ctx.attr.scene.label not in _dependencies(ctx.attr.animation):
        fail("Animation must use Scene")
    if ctx.attr.scene.label not in _dependencies(ctx.attr.fbx):
        fail("FBX must use Scene")
    for dep in _dependencies(ctx.attr.x3d):
        if dep.name.startswith(("sulfur_graphics", "sulfur_window", "sulfur_ui", "sulfur_format_fbx", "sulfur_format_obj",
                                "sulfur_scene", "sulfur_network")):
            fail("X3D parser depends on %s" % dep)
    x3d_scene_dependencies = _dependencies(ctx.attr.x3d_scene)
    if ctx.attr.x3d.label not in x3d_scene_dependencies or ctx.attr.scene.label not in x3d_scene_dependencies:
        fail("X3D conversion must use the document parser and Scene")
    for dep in x3d_scene_dependencies:
        if dep == ctx.attr.full.label or dep.name.startswith(("sulfur_graphics", "sulfur_window", "sulfur_ui", "sulfur_network")):
            fail("X3D conversion depends on %s" % dep)
    for dep in _dependencies(ctx.attr.full):
        if dep.name.startswith(("sulfur_format", "sulfur_graphics", "sulfur_scene", "sulfur_animation", "sulfur_window", "sulfur_ui")):
            fail("Full Math depends on a higher-level subsystem %s" % dep)

    physics_deps = _dependencies(ctx.attr.physics)
    for dependency in physics_deps:
        if dependency.name.startswith(("sulfur_scene", "sulfur_animation", "sulfur_format", "sulfur_graphics", "sulfur_window", "sulfur_ui")):
            fail("Physics depends on %s" % dependency)
    for dependency in [ctx.attr.physics, ctx.attr.scene]:
        if dependency.label not in _dependencies(ctx.attr.scene_physics):
            fail("Scene Physics must reuse %s" % dependency.label)

    owners = {}
    for path, owner in ctx.attr.physics[_MathGraph].owners.to_list():
        if path.startswith("src/mesh/"):
            fail("Math builds Mesh source %s in %s" % (path, owner))
        if path in owners:
            fail("Math source %s has two owners: %s and %s" % (path, owners[path], owner))
        owners[path] = owner
    mesh_owner = str(ctx.attr.mesh_types.label)
    for path, owner in ctx.attr.mesh_types[_MathGraph].owners.to_list():
        if path.startswith("src/mesh/"):
            if owner != mesh_owner:
                fail("Mesh source %s belongs to %s instead of %s" % (path, owner, mesh_owner))
            owners[path] = owner
    for source in ctx.files.sources:
        if source.extension == "c" and source.short_path not in owners:
            fail("No Math or Mesh library owns %s" % source.short_path)
    for path, owner in ctx.attr.native[_MathGraph].owners.to_list():
        if owners.get(path) != owner:
            fail("Native and full Math do not share %s" % path)
    for path, owner in ctx.attr.combined[_MathGraph].owners.to_list():
        if owners.get(path) != owner:
            fail("Combined consumer compiles %s in %s" % (path, owner))

def _archive(target):
    normal = [file for file in target.files.to_list() if file.basename.endswith(".a") and not file.basename.endswith(".pic.a")]
    pic = [file for file in target.files.to_list() if file.basename.endswith(".pic.a")]
    choices = normal or pic
    if len(choices) != 1:
        fail("Expected one static archive for %s" % target.label)
    return choices[0]

def _arguments(files):
    return " ".join(['"%s"' % file.short_path for file in files])

def _test(ctx):
    _assert_architecture(ctx)
    archives = [_archive(target) for target in [ctx.attr.core, ctx.attr.geometry, ctx.attr.full, ctx.attr.physics, ctx.attr.runtime, ctx.attr.scheduler_native, ctx.attr.status]]
    native = ctx.executable.native_example
    scene = ctx.executable.scene_example
    full = ctx.executable.full_example
    combined = ctx.executable.combined
    script = ctx.actions.declare_file(ctx.label.name + ".sh")
    ctx.actions.write(script, """#!/bin/bash
set -euo pipefail
cd "$TEST_SRCDIR/$TEST_WORKSPACE"
if grep -n 'SULFUR_CURVES_ONLY' {sources}; then
    echo 'obsolete Math selection macro'
    exit 1
fi
readelf -d "{native}" > "$TEST_TMPDIR/native-dynamic"
if grep -Eiq 'NEEDED.*vulkan' "$TEST_TMPDIR/native-dynamic"; then
    echo 'native example links Vulkan'
    exit 1
fi
VK_DRIVER_FILES=/nonexistent "{native}"
readelf -d "{scene}" > "$TEST_TMPDIR/scene-dynamic"
if grep -Eiq 'NEEDED.*(vulkan|sulfur_U(graphics|format|animation|window|ui))' "$TEST_TMPDIR/scene-dynamic"; then
    echo 'headless Scene example links an execution or consumer library'
    exit 1
fi
VK_DRIVER_FILES=/nonexistent "{scene}"
nm -g --defined-only {archives} > "$TEST_TMPDIR/math-symbols"
awk '$2 ~ /^[TWBVDR]$/ && $3 ~ /^sulfur_/ {{ print $3 }}' "$TEST_TMPDIR/math-symbols" | sort > "$TEST_TMPDIR/archive-definitions"
uniq -d "$TEST_TMPDIR/archive-definitions" > "$TEST_TMPDIR/duplicates"
if [[ -s "$TEST_TMPDIR/duplicates" ]]; then
    cat "$TEST_TMPDIR/duplicates"
    exit 1
fi
nm -g --defined-only "{full}" > "$TEST_TMPDIR/full-symbols"
grep -qw sulfur_transform_points_f32 "$TEST_TMPDIR/full-symbols"
grep -qw sulfur_mat4d_multiply "$TEST_TMPDIR/full-symbols"
nm -g "{combined}" > "$TEST_TMPDIR/combined-symbols"
for symbol in sulfur_fbx_load_file sulfur_scene_instance_create sulfur_animation_apply \
              sulfur_graphics_context_create sulfur_math_context_create sulfur_mat4f_multiply; do
    if ! grep -qw "$symbol" "$TEST_TMPDIR/combined-symbols"; then
        echo "combined executable omits $symbol"
        exit 1
    fi
done
ldd "{combined}" > "$TEST_TMPDIR/combined-libraries"
if grep -q '=> not found' "$TEST_TMPDIR/combined-libraries"; then
    cat "$TEST_TMPDIR/combined-libraries"
    exit 1
fi
nm -g --defined-only "{combined}" > "$TEST_TMPDIR/combined-definitions"
while IFS= read -r library; do
    nm -D -g --defined-only "$library" >> "$TEST_TMPDIR/combined-definitions"
done < <(awk '$2 == "=>" && index($3, "/") == 1 {{ print $3 }}' "$TEST_TMPDIR/combined-libraries")
awk '$2 ~ /^[TWBVDR]$/ && $3 ~ /^sulfur_/ {{ print $3 }}' "$TEST_TMPDIR/combined-definitions" | sort | uniq -d > "$TEST_TMPDIR/duplicates"
comm -12 "$TEST_TMPDIR/archive-definitions" "$TEST_TMPDIR/duplicates" > "$TEST_TMPDIR/combined-duplicates"
if [[ -s "$TEST_TMPDIR/combined-duplicates" ]]; then
    cat "$TEST_TMPDIR/combined-duplicates"
    exit 1
fi
""".format(sources = _arguments(ctx.files.sources), native = native.short_path, scene = scene.short_path, archives = _arguments(archives),
           full = full.short_path, combined = combined.short_path).replace("\r\n", "\n"), is_executable = True)
    runfiles = ctx.runfiles(files = ctx.files.sources + archives + [native, scene, full, combined])
    return [DefaultInfo(executable = script, runfiles = runfiles.merge(ctx.attr.combined[DefaultInfo].default_runfiles))]

math_architecture_test = rule(
    implementation = _test,
    test = True,
    attrs = {
        "core": attr.label(aspects = [_graph]),
        "ed25519": attr.label(),
        "geometry": attr.label(aspects = [_graph]),
        "native": attr.label(aspects = [_graph]),
        "full": attr.label(aspects = [_graph]),
        "physics": attr.label(aspects = [_graph]),
        "scene_physics": attr.label(aspects = [_graph]),
        "scene": attr.label(aspects = [_graph]),
        "audio": attr.label(aspects = [_graph]),
        "scheduler_native": attr.label(aspects = [_graph]),
        "platform": attr.label(),
        "mesh_types": attr.label(aspects = [_graph]),
        "appearance": attr.label(aspects = [_graph]),
        "graphics": attr.label(aspects = [_graph]),
        "graphics_scene": attr.label(aspects = [_graph]),
        "animation": attr.label(aspects = [_graph]),
        "fbx": attr.label(aspects = [_graph]),
        "x3d": attr.label(aspects = [_graph]),
        "x3d_scene": attr.label(aspects = [_graph]),
        "status": attr.label(),
        "runtime": attr.label(),
        "sources": attr.label(),
        "native_example": attr.label(executable = True, cfg = "target"),
        "scene_example": attr.label(executable = True, cfg = "target"),
        "full_example": attr.label(executable = True, cfg = "target"),
        "combined": attr.label(aspects = [_graph], executable = True, cfg = "target"),
    },
)
