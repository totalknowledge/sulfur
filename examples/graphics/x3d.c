#define _XOPEN_SOURCE 700
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#include <io.h>
#ifndef R_OK
#define R_OK 4
#endif
#endif
#include "tests/integration/visual_example.h"
#include "examples/graphics/x3d_remote.h"
#include "examples/graphics/gallery_arrows.h"

#include <sulfur/animation.h>
#include <sulfur/audio.h>
#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/network.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <inttypes.h>
#include <math.h>
#include <limits.h>
#include "input/input_codes.h"
#include <stdarg.h>
#include <stdatomic.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#define PATH_MAX MAX_PATH
#else
#include <spawn.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ARCHIVE X3D_EXAMPLES_HTTP2 "X3dForWebAuthors/"
#define ARCHIVE_LICENSE X3D_EXAMPLES_HTTP2 "license.txt"
#define HEADER "Chapter01TechnicalOverview/"
#define PRIMITIVES "Chapter02GeometryPrimitives/"
#define GROUPING "Chapter03Grouping/"
#define PROTOTYPES "Chapter14Prototypes/"
#define MATERIALS "Chapter05AppearanceMaterialTextures/"
#define INDEXED "Chapter06GeometryPointsLinesPolygons/"
#define ANIMATION "Chapter07EventAnimationInterpolation/"
#define INTERACTIVITY "Chapter08UserInteractivity/"
#define ENVIRONMENT_SENSORS "Chapter12EnvironmentSensorSound/"
#define SCRIPTING "Chapter09EventUtilitiesScripting/"
#define ELEVATION_FIXTURE "examples/graphics/elevation_grid/"
#define GEOMETRY2D "Chapter10Geometry2D/"
#define EXTRUSION_FIXTURE "examples/graphics/extrusion/"
#define BASIC X3D_EXAMPLES_HTTP2 "Basic/course/"
#define NURBS X3D_EXAMPLES_HTTP2 "Basic/NURBS/"
#define NURBS_FIXTURE "examples/graphics/nurbs/"
#define CAMERA_FIXTURE "examples/graphics/cameras/"
#define VIEWING "Chapter04ViewingNavigation/"
#define LIGHTING "Chapter11LightingEnvironmentalEffects/"
#define TRIANGLES "Chapter13GeometryTrianglesQuadrilaterals/"
#define HANIM X3D_EXAMPLES_HTTP2 "HumanoidAnimation/"
#define ENTRY(title, chapter, file, category, milestone) {title, ARCHIVE chapter file ".x3d", category, \
    milestone, "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL}

#define PLANAR_ENTRY(title, file) {title, ARCHIVE GEOMETRY2D file ".x3d", "Geometry2D", title, \
    "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL}

#define NURBS_ENTRY(title, file) {title, NURBS file ".x3d", "NURBS", title, \
    "Web3D · Basic NURBS", ARCHIVE_LICENSE, NULL}

#define HANIM_ENTRY(title, file, category) {title, HANIM file ".x3d", category, title, \
    "Web3D · Humanoid Animation", ARCHIVE_LICENSE, NULL}

enum { SWITCH_RUNTIME_EXAMPLE = 128, KOREAN_MOTION_EXAMPLE = 154 };

static const char mixed_inline_xml[] =
    "<X3D profile='Immersive' version='4.0'><Scene><Viewpoint position='0 0 6'/>"
    "<Transform translation='-1.5 0 0'><Inline url='&quot;data:model/gltf+json;base64,"
    "eyJhc3NldCI6eyJ2ZXJzaW9uIjoiMi4wIn0sImJ1ZmZlcnMiOlt7ImJ5dGVMZW5ndGgiOjM2LCJ1cmkiOiJkYXRhOmFwcGxp"
    "Y2F0aW9uL29jdGV0LXN0cmVhbTtiYXNlNjQsN0ZFNHYxSzRIcjhBQUFBQTdGRTRQMUs0SHI4QUFBQUFBQUFBQUFBQVFEOEFB"
    "QUFBIn1dLCJidWZmZXJWaWV3cyI6W3siYnVmZmVyIjowLCJieXRlTGVuZ3RoIjozNn1dLCJhY2Nlc3NvcnMiOlt7ImJ1ZmZl"
    "clZpZXciOjAsImNvbXBvbmVudFR5cGUiOjUxMjYsImNvdW50IjozLCJ0eXBlIjoiVkVDMyIsIm1pbiI6Wy0wLjcyLC0wLjYy"
    "LDBdLCJtYXgiOlswLjcyLDAuNzUsMF19XSwibWF0ZXJpYWxzIjpbeyJkb3VibGVTaWRlZCI6dHJ1ZSwiZW1pc3NpdmVGYWN0"
    "b3IiOlswLjAyNSwwLjI3LDAuMzJdfV0sIm1lc2hlcyI6W3sicHJpbWl0aXZlcyI6W3siYXR0cmlidXRlcyI6eyJQT1NJVElP"
    "TiI6MH0sIm1hdGVyaWFsIjowfV19XSwibm9kZXMiOlt7Im1lc2giOjB9XSwic2NlbmVzIjpbeyJub2RlcyI6WzBdfV19"
    "&quot;'/></Transform><Shape><Appearance><Material diffuseColor='0.58 0.76 0.28'/></Appearance>"
    "<Box size='1 1 1'/></Shape>"
    "<Transform translation='1.5 0 0'><Inline url='&quot;data:model/gltf-binary;base64,"
    "Z2xURgIAAADYAQAAmAEAAEpTT057ImFzc2V0Ijp7InZlcnNpb24iOiIyLjAifSwiYnVmZmVycyI6W3siYnl0ZUxlbmd0aCI6"
    "MzZ9XSwiYnVmZmVyVmlld3MiOlt7ImJ1ZmZlciI6MCwiYnl0ZUxlbmd0aCI6MzZ9XSwiYWNjZXNzb3JzIjpbeyJidWZmZXJW"
    "aWV3IjowLCJjb21wb25lbnRUeXBlIjo1MTI2LCJjb3VudCI6MywidHlwZSI6IlZFQzMiLCJtaW4iOlstMC43MiwtMC42Miww"
    "XSwibWF4IjpbMC43MiwwLjc1LDBdfV0sIm1hdGVyaWFscyI6W3siZG91YmxlU2lkZWQiOnRydWUsImVtaXNzaXZlRmFjdG9y"
    "IjpbMC4yOCwwLjEyLDAuMDE1XX1dLCJtZXNoZXMiOlt7InByaW1pdGl2ZXMiOlt7ImF0dHJpYnV0ZXMiOnsiUE9TSVRJT04i"
    "OjB9LCJtYXRlcmlhbCI6MH1dfV0sIm5vZGVzIjpbeyJtZXNoIjowfV0sInNjZW5lcyI6W3sibm9kZXMiOlswXX1dfSAkAAAA"
    "QklOAOxROL9SuB6/AAAAAOxROD9SuB6/AAAAAAAAAAAAAEA/AAAAAA=="
    "&quot;'/></Transform></Scene></X3D>";

static const struct gallery_entry {
    const char *title, *url, *category, *milestone, *source, *license, *authored_path;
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
    ENTRY("Image Textures on Primitives", MATERIALS, "GeometryPrimitiveNodesImageTexture", "Textures", "ImageTexture"),
    ENTRY("Grayscale Checkerboard", MATERIALS, "PixelTextureBW", "Textures", "PixelTexture"),
    ENTRY("Pixel Texture Components", MATERIALS, "PixelTextureComponentExamples", "Textures", "PixelTexture"),
    ENTRY("Pixel Textures on Primitives", MATERIALS, "PixelTextureExample", "Textures", "PixelTexture"),
    ENTRY("Textured Snowman", MATERIALS, "PixelTextureSnowman", "Textures", "PixelTexture"),
    ENTRY("Packed Pixel Values", MATERIALS, "Table5_18PixelTexture", "Textures", "PixelTexture"),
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
    ENTRY("Directional Light", LIGHTING, "DirectionalLightExample", "Lighting", "Authored lights"),
    ENTRY("Point Light", LIGHTING, "PointLightExample", "Lighting", "Authored lights"),
    ENTRY("Point Light Color", LIGHTING, "PointLightColor", "Lighting", "Authored lights"),
    ENTRY("Spotlight Cone", LIGHTING, "SpotLightExample", "Lighting", "Authored lights"),
    ENTRY("Spotlight Color", LIGHTING, "SpotLightColor", "Lighting", "Authored lights"),
    ENTRY("Spotlight Visualization", LIGHTING, "SpotLightVisualization", "Lighting", "Authored lights"),
    {"Bounding Box Illustration", ARCHIVE GROUPING "BoundingBoxIllustration.x3d",
        "Inline", "External bounds", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Coordinate Axes Inline", ARCHIVE GROUPING "CoordinateAxesInlineExample.x3d",
        "Inline", "Coordinate systems", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Kelp Forest Inline", ARCHIVE GROUPING "InlineKelpForest.x3d",
        "Inline", "Nested external resources", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Nonplanar Quadrilaterals", ARCHIVE INDEXED "ElevationGridNonPlanarQuadrilaterals.x3d", "ElevationGrid",
        "Surface triangulation", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Simple Wave Animation", ARCHIVE SCRIPTING "ElevationGridSimpleWaveAnimation.x3d", "ElevationGrid",
        "Script-driven wave surface", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Elevation Grid", NULL, "ElevationGrid", "Grid attributes", "Sulfur-authored regression scene",
        NULL, ELEVATION_FIXTURE "SulfurElevationGrid.x3d"},
    {"Pentagon Extrusion", ARCHIVE INDEXED "ExtrusionPentagon.x3d", "Extrusion", "Tapered polygon",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Room Walls", ARCHIVE INDEXED "ExtrusionRoomWalls.x3d", "Extrusion", "Concave wall profile",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Pentagon Cross-Section Comparison", ARCHIVE INDEXED "ExtrusionPentagonCrossSectionItss.x3d",
        "Extrusion", "Surface comparison", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Textured Pentagon Comparison", ARCHIVE INDEXED "ExtrusionPentagonCrossSectionItssTexture.x3d",
        "Extrusion", "Texture mapping", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"X3D Book Website Logo", ARCHIVE INDEXED "X3dBookWebsiteLogo.x3d", "Extrusion", "Extruded logo",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Extrusion Heart", BASIC "ExtrusionHeart.x3d", "Extrusion", "Concave cross-section",
        "Web3D · Basic course", ARCHIVE_LICENSE, NULL},
    {"Extrusion Ship", BASIC "ExtrusionExampleShip.x3d", "Extrusion", "Multiple extrusions",
        "Web3D · Basic course", ARCHIVE_LICENSE, NULL},
    {"Extrusion Geometry", NULL, "Extrusion", "Frames, caps and texture seams",
        "Sulfur-authored regression scene", NULL, EXTRUSION_FIXTURE "SulfurExtrusion.x3d"},
    PLANAR_ENTRY("Circular Arcs", "Arc2dExample"),
    PLANAR_ENTRY("Filled Arcs", "ArcClose2dExample"),
    PLANAR_ENTRY("Circle Outlines", "Circle2dExample"),
    PLANAR_ENTRY("Disks and Annuli", "Disk2dExample"),
    PLANAR_ENTRY("Planar Polylines", "Polyline2dExample"),
    PLANAR_ENTRY("Planar Points", "Polypoint2dExample"),
    PLANAR_ENTRY("Rectangles", "Rectangle2dExample"),
    PLANAR_ENTRY("Planar Triangles", "TriangleSet2dExample"),
    PLANAR_ENTRY("Geometry2D Summary", "Summary2D"),
    NURBS_ENTRY("NURBS Curves", "NurbsCurveExample"),
    NURBS_ENTRY("Rational NURBS Patch", "NurbsPatch"),
    NURBS_ENTRY("NURBS Patch Solidity", "NurbsPatchSolid"),
    NURBS_ENTRY("Textured NURBS Patch", "NurbsPatchImageTexture"),
    NURBS_ENTRY("NURBS Patch Surface", "NurbsPatchSurfaceExample"),
    NURBS_ENTRY("Large NURBS Patch", "NurbsPatchSurfaceExampleLarge"),
    NURBS_ENTRY("Möbius NURBS Patches", "MobiusNurbs"),
    NURBS_ENTRY("Trimmed NURBS Surface", "NurbsTrimmedSurfaceExample"),
    NURBS_ENTRY("Centered Trim Hole", "HoleCentered"),
    NURBS_ENTRY("Offset Trim Hole", "HoleSmallOffset"),
    NURBS_ENTRY("Large Offset Trim Hole", "HoleLargeOffset"),
    NURBS_ENTRY("Composite Trim Hole", "TrimmedNurbsWithHole"),
    NURBS_ENTRY("Trimming Contours", "TrimmingContourExample"),
    {"NURBS Surface Geometry", NULL, "NURBS", "Curves, trimming, sweeps and shared boundaries",
        "Sulfur-authored regression scene", NULL, NURBS_FIXTURE "SulfurNurbs.x3d"},
    {"Authored Viewpoints", ARCHIVE VIEWING "ViewpointExample.x3d", "Cameras", "Perspective viewpoints",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Navigation Modes", ARCHIVE VIEWING "NavigationInfoExample.x3d", "Navigation", "Navigation preferences",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Camera-facing Billboards", ARCHIVE VIEWING "BillboardExample.x3d", "Navigation", "Camera-dependent transforms",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Navigation Collision", ARCHIVE VIEWING "CollisionExample.x3d", "Navigation", "Collision bounds",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Viewpoint Binding", ARCHIVE VIEWING "BindingOperations.x3d", "Cameras", "Bindable nodes",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Distance Levels", ARCHIVE GROUPING "LODExample.x3d", "Navigation", "Level of detail",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Distance Levels with Different Shapes", ARCHIVE GROUPING "LodWithDifferentShapes.x3d", "Navigation", "Level of detail",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Sky and Ground Gradients", ARCHIVE LIGHTING "BackgroundColorsOnly.x3d", "Background", "Angular gradients",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Panorama Images", ARCHIVE LIGHTING "BackgroundImagesOnly.x3d", "Background", "Six panorama faces",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Kelp Forest Background", ARCHIVE LIGHTING "BackgroundKelpForestMain.x3d", "Background", "Panorama and Inline",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Texture Background", ARCHIVE LIGHTING "TextureBackgroundExample.x3d", "Background", "Six textures",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Kelp Forest Texture Background", ARCHIVE LIGHTING "TextureBackgroundKelpForestMain.x3d", "Background", "Texture panorama and Inline",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Kelp Forest Fog", ARCHIVE LIGHTING "FogKelpForestMain.x3d", "Fog", "Global fog",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Background Selection", ARCHIVE LIGHTING "BackgroundSelector.x3d", "Background", "Bindable backgrounds",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Background Sequencer", ARCHIVE LIGHTING "BackgroundSequencer.x3d", "Background", "Initial background",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Background Time of Day", ARCHIVE LIGHTING "BackgroundTimeOfDay.x3d", "Background", "Authored gradient",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Camera and Atmosphere", NULL, "Cameras and backgrounds", "Camera, navigation, fog and panorama",
        "Sulfur-authored regression scene", NULL, CAMERA_FIXTURE "SulfurCameraAtmosphere.x3d"},
    {"TimeSensor Chaining", ARCHIVE ANIMATION "TimeSensorChaining.x3d", "TimeSensor", "TimeSensor inspection",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"TimeSensor Animation Chain", ARCHIVE ANIMATION "HelloX3dAuthorsAnimationChain.x3d", "TimeSensor", "TimeSensor inspection",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"TimeSensor and Color Interpolation", ARCHIVE ANIMATION "ColorInterpolatorExample.x3d", "TimeSensor", "TimeSensor inspection",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"TimeSensor Playback", NULL, "TimeSensor", "Looping, inactive and disabled sensors",
        "Sulfur-authored regression scene", NULL, CAMERA_FIXTURE "SulfurTimeSensors.x3d"},
    {"Scalar Interpolation", ARCHIVE ANIMATION "ScalarInterpolatorExample.x3d", "Interpolation", "ScalarInterpolator",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Position and Orientation Interpolation", ARCHIVE ANIMATION "PositionOrientationInterpolatorsExample.x3d", "Interpolation", "Position and orientation",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"2D Position Interpolation", ARCHIVE ANIMATION "PositionInterpolator2dExample.x3d", "Interpolation", "PositionInterpolator2D",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"Normal and Coordinate Interpolation", ARCHIVE ANIMATION "NormalInterpolatorExample.x3d", "Interpolation", "Normals and coordinates",
        "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    {"2D Coordinate Interpolation", ARCHIVE ANIMATION "CoordinateInterpolator2dExample.x3d", "Interpolation",
        "2D coordinate arrays", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE, NULL},
    ENTRY("User Interactivity Sensor Nodes", INTERACTIVITY, "UserInteractivitySensorNodes", "Sensors", "Pointer and keyboard sensors"),
    ENTRY("Touch Sensor Pump House", INTERACTIVITY, "TouchSensorPumpHouse", "Sensors", "Hold the pump housing to animate"),
    ENTRY("Plane Sensor Pump House", INTERACTIVITY, "PlaneSensorPumpHouse", "Sensors", "Drag the amplitude marker"),
    ENTRY("Cylinder Sensor Pump House", INTERACTIVITY, "CylinderSensorPumpHouse", "Sensors", "Drag the handle to rotate"),
    ENTRY("Sphere Sensor Lefty", INTERACTIVITY, "SphereSensorLefty", "Sensors", "Drag the sphere to turn Lefty"),
    ENTRY("Key Sensor Lefty", INTERACTIVITY, "KeySensorLefty", "Sensors", "Click the viewport to focus keyboard input"),
    ENTRY("String Sensor Example", INTERACTIVITY, "StringSensorExample", "Sensors", "Click the viewport, type, then press Enter"),
    ENTRY("Doors", INTERACTIVITY, "Doors", "Sensors", "Press the left door or click and release the right door"),
    ENTRY("Proximity Sensor Single", ENVIRONMENT_SENSORS, "ProximitySensorSingle", "Sensors", "Navigate into the sensor region"),
    ENTRY("Visibility Sensor Kelp Forest", ENVIRONMENT_SENSORS, "VisibilitySensorKelpForestMain", "Sensors", "View the sensor region"),
    ENTRY("Collision Kelp Forest", ENVIRONMENT_SENSORS, "CollisionKelpForestMain", "Sensors", "Authored navigation collision settings"),
    [SWITCH_RUNTIME_EXAMPLE] = ENTRY("Switch Example", GROUPING, "SwitchExample", "Hierarchy", "G · Reorder Switch children"),
    ENTRY("Inline Load Sensor Example", ENVIRONMENT_SENSORS, "LoadSensorExample", "Hierarchy", "L · Toggle Inline"),
    {"LOD Inline Example", X3D_EXAMPLES_HTTP2 "Basic/development/LODlevelChangedExample.x3d", "Hierarchy",
        "L · Toggle Inline · Shift+L · Select Inline", "Web3D · Basic examples", ARCHIVE_LICENSE, NULL},
    {"Inline Import", X3D_EXAMPLES_HTTP2 "Basic/X3dSpecifications/InlineImport.x3d", "Networking",
        "ROUTEs to an exported Inline node", "Web3D · X3D Specifications", ARCHIVE_LICENSE, NULL},
    {"Inline Export", X3D_EXAMPLES_HTTP2 "Basic/X3dSpecifications/InlineExport.x3d", "Networking",
        "Exported node namespace", "Web3D · X3D Specifications", ARCHIVE_LICENSE, NULL},
    ENTRY("Text String Prototype", PROTOTYPES, "TextStringPrototype", "Prototypes", "Typed text and font parameters"),
    ENTRY("Art Deco Prototypes Excerpt", PROTOTYPES, "ArtDecoPrototypesExcerpt", "Prototypes", "Material prototype declarations"),
    ENTRY("Prototype Body Validation", PROTOTYPES, "X3dArchitectureConceptsPrototypeBodyValidationExample", "Prototypes",
        "Only the first prototype body node renders"),
    ENTRY("Art Deco Examples Excerpt", PROTOTYPES, "ArtDecoExamplesExcerpt", "External Prototypes", "Imported material prototypes"),
    ENTRY("Heads Up Display Example", PROTOTYPES, "HeadsUpDisplayExample", "External Prototypes", "Imported heads-up display"),
    ENTRY("Material Modulator Examples", PROTOTYPES, "MaterialModulatorExamples", "External Prototypes",
        "Imported material interfaces"),
    ENTRY("View Frustum Example", PROTOTYPES, "ViewFrustumExample", "External Prototypes", "Imported view frustum"),
    HANIM_ENTRY("Diamond Man LOA 0", "Templates/DiamondManLOA0", "HAnim skeleton"),
    HANIM_ENTRY("Diamond Man LOA 1", "Templates/DiamondManLOA1", "HAnim skeleton"),
    HANIM_ENTRY("Diamond Man LOA 2", "Templates/DiamondManLOA2", "HAnim skeleton"),
    HANIM_ENTRY("HAnim 2 Illustrated LOA 3", "Specifications/HAnim2SpecificationLOA3Illustrated", "HAnim skeleton"),
    HANIM_ENTRY("Animated Assembled Human Skeleton", "Medical/AnimatedAssembledHumanSkeleton", "HAnim skeleton"),
    HANIM_ENTRY("Box Man 1", "Skin/BoxMan1", "HAnim skinning"),
    HANIM_ENTRY("Box Man 2", "Skin/BoxMan2", "HAnim skinning"),
    HANIM_ENTRY("Joe Kick", "Skin/JoeKick", "HAnim skinning"),
    HANIM_ENTRY("Joe Kick Animation", "Skin/JoeKickAnimation", "HAnim skinning"),
    HANIM_ENTRY("Jin LOA 4 Skin Single Mesh", "Skin/JinLOA4SkinSingleMesh", "HAnim skinning"),
    HANIM_ENTRY("HAnim Displacer Examples", "MotionAnimation/HAnimDisplacerExamples", "HAnim displacements"),
    HANIM_ENTRY("BVH Conversion", "MotionAnimation/BvhConversion1", "HAnim joint animation"),
    HANIM_ENTRY("BVH Conversion Illustrated", "MotionAnimation/BvhConversion1Illustrated", "HAnim joint animation"),
    HANIM_ENTRY("Pirouette", "MotionAnimation/Pirouette", "HAnim joint animation"),
    [KOREAN_MOTION_EXAMPLE] = HANIM_ENTRY("Korean Character Motion", "Specifications/KoreanCharacterMotionAnnexD01Jin", "HAnimMotion"),
    ENTRY("Background Color Array Animation", SCRIPTING, "BackgroundColorArrayAnimation", "ECMAScript", "Script-driven sky color"),
    ENTRY("Script Event Outputs", SCRIPTING, "ScriptNodeEventOutControlEcmaScript", "ECMAScript", "Typed output ROUTEs"),
    ENTRY("Kelp Forest Fish", "KelpForestExhibit/", "Fish", "Kelp Forest", "Animated polygon mesh"),
    ENTRY("Kelp Tank", "KelpForestExhibit/", "KelpTank", "Kelp Forest", "Tank polygon mesh"),
    ENTRY("Kelp Forest Main", "KelpForestExhibit/", "KelpForestMain", "Kelp Forest", "Composed reference scene"),
    ENTRY("Kelp Flexible Stipe", "KelpForestExhibit/", "KelpFlexibleStipe", "Kelp Forest", "Tapered extrusion, open end"),
    {"X3D, glTF and GLB Inline", NULL, "Scene composition", "Shared Scene rendering", "Sulfur", NULL, NULL},
};

enum { SCENE_COUNT = sizeof(manifest) / sizeof(manifest[0]) };
enum { PREVIOUS, NEXT, REFRESH, BUTTON_COUNT };
enum { NAVIGATION, NAV_TITLE, INFORMATION, FEATURE, FILENAME, VIEWPOINT, VIEWPORT, FOOTER, LAYOUT_PANES };

struct gallery_load {
    pthread_t thread;
    atomic_bool cancelled, done;
    size_t selection;
    x3d_remote_scene remote;
    sulfur_status status;
};

struct gallery_inline_load {
    pthread_t thread;
    atomic_bool done;
    sulfur_scene_document_load *job;
};

enum { GALLERY_AUDIO_RATE = 48000, GALLERY_AUDIO_BLOCK = 480, GALLERY_AUDIO_QUEUE = 9600 };

struct gallery_diagnostics {
    size_t warnings, unsupported, retrieval_failures, unclassified;
    bool retrieval_incomplete;
};

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_input_context *input;
    sulfur_event_loop *loop;
    sulfur_event_timer sensor_timer;
    uint32_t sensor_count;
    sulfur_input_text_session_id scene_text_session;
    sulfur_input_device_id capture_device, keyboard_device;
    bool scene_focus, keyboard_focused;
    double sensor_epoch;
    sulfur_status sensor_status;
    char script_worker[PATH_MAX];
    char script_console[512];
    double script_console_time;
    bool script_initializing, disable_scripts, render_blocked;
    uint64_t diagnostic_revision;
    size_t logged_diagnostics;
    struct gallery_diagnostics composition_diagnostics, runtime_diagnostics;
    bool report_summary;
    sulfur_x3d_document_diagnostic render_issue;
    sulfur_ui_button *buttons[BUTTON_COUNT];
    sulfur_x3d_runtime *runtime;
    sulfur_visual *arrows[2];
    struct gallery_load *load, *shown_load;
    struct gallery_inline_load *inline_load;
    uint32_t inline_selection;
    uint32_t switch_rotation;
    sulfur_scene_document *scene_document;
    sulfur_scene_document_runtime *document_runtime;
    const sulfur_x3d_document *document;
    const sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_graphics_context *graphics;
    sulfur_pane *scene_pane, *layout[LAYOUT_PANES];
    sulfur_layout_rect bounds[LAYOUT_PANES];
    sulfur_graphics_font *font;
    sulfur_graphics_target *scene_target;
    sulfur_window_rect scene_bounds;
    uint32_t viewpoint, movement, drag;
    double pointer_x, pointer_y, navigation_time;
    bool scene_dirty, inspect, animated, pointer_in_scene;
    sulfur_scene_navigation_mode navigation_mode;
    size_t selected, shown, scroll, last_scroll;
    bool redraw, load_pending, scene_current, error;
    uint64_t window_id;
    char status[384];
    sulfur_audio_context *audio;
    sulfur_audio_stream *audio_stream;
    sulfur_audio_renderer *audio_renderer;
    sulfur_audio_buffer *audio_block;
    sulfur_event_timer audio_timer;
    uint64_t audio_frame;
    bool disable_audio;
    bool exercise;
    double exercise_elapsed;
    uint32_t exercise_pointer_captures, exercise_key_events, exercise_viewpoints;
    uint64_t exercise_pixels;
#ifndef _WIN32
    pid_t browser;
#endif
} gallery;

static const char *diagnostic_category(sulfur_x3d_diagnostic_kind kind)
{
    switch (kind) {
    case SULFUR_X3D_DIAGNOSTIC_IO: return "Resource retrieval";
    case SULFUR_X3D_DIAGNOSTIC_XML: return "XML parsing";
    case SULFUR_X3D_DIAGNOSTIC_STRUCTURE:
    case SULFUR_X3D_DIAGNOSTIC_FIELD:
    case SULFUR_X3D_DIAGNOSTIC_REFERENCE: return "Invalid authored content";
    case SULFUR_X3D_DIAGNOSTIC_LIMIT: return "Resource or composition limit";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED: return "Unsupported functionality";
    case SULFUR_X3D_DIAGNOSTIC_VERSION: return "Unsupported specification version";
    case SULFUR_X3D_DIAGNOSTIC_CONVERSION: return "Scene conversion";
    case SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION: return "Deferred executable content";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NODE: return "Scene · Unsupported node";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_FIELD: return "Scene · Unsupported field";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_VALUE: return "Scene · Unsupported field value";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RENDERING: return "Graphics · Unsupported rendering";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RUNTIME: return "Runtime · Unsupported behavior";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NAVIGATION: return "Navigation · Unsupported behavior";
    case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_COLLISION: return "Collision · Unsupported behavior";
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE: return "Script · Unsupported language";
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING: return "ECMAScript · Unimplemented binding";
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_COMPILATION: return "ECMAScript · Compilation failure";
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION: return "ECMAScript · Execution failure";
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION: return "Sandbox · Permission restriction";
    case SULFUR_X3D_DIAGNOSTIC_ROUTE: return "Event · Failed ROUTE";
    case SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE: return "Runtime · Field update rejected";
    case SULFUR_X3D_DIAGNOSTIC_PROTOTYPE: return "Scene · Prototype expansion failure";
    case SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING: return "Format · Resource decoding failure";
    case SULFUR_X3D_DIAGNOSTIC_RENDERING: return "Vulkan · Rendering failure";
    case SULFUR_X3D_DIAGNOSTIC_DEPENDENCY: return "Subsystem dependency unavailable";
    default: return "X3D";
    }
}

static bool same_diagnostic_group(const sulfur_x3d_document_diagnostic *a, const sulfur_x3d_document_diagnostic *b)
{
    return a->kind == b->kind && a->recovered == b->recovered &&
        strcmp(a->node, b->node) == 0 && strcmp(a->field, b->field) == 0 &&
        strcmp(a->reason, b->reason) == 0 && (a->kind != SULFUR_X3D_DIAGNOSTIC_IO ||
            strcmp(a->effective_url,b->effective_url) == 0);
}

static bool reported_diagnostic(const sulfur_x3d_document_diagnostic *entry)
{
    return entry != NULL && !entry->recovered;
}

static void log_diagnostics(const sulfur_x3d_scene_information *scene)
{
    for (size_t i = 0; i < scene->diagnostic_count; ++i) {
        const sulfur_x3d_document_diagnostic *entry = &scene->diagnostics[i];
        if (!reported_diagnostic(entry)) continue;
        size_t first = 0;
        while (first < i && !same_diagnostic_group(entry, &scene->diagnostics[first])) ++first;
        if (first != i) continue;
        size_t occurrences = entry->occurrences;
        for (size_t j = i + 1; j < scene->diagnostic_count; ++j) {
            if (same_diagnostic_group(entry, &scene->diagnostics[j])) occurrences += scene->diagnostics[j].occurrences;
        }
        fprintf(stderr, "X3D diagnostic [%s%s] ×%zu %s%s%s%s%s · %s (%s:%zu:%zu)%s%s\n",
            entry->recovered ? "Fallback · " : "", diagnostic_category(entry->kind), occurrences,
            entry->node, entry->def[0] ? " DEF " : "", entry->def,
            entry->field[0] ? "." : "", entry->field, entry->reason,
            entry->source[0] ? entry->source : "unknown source", entry->line, entry->column,
            strcmp(entry->effective_url,entry->source) != 0 && entry->effective_url[0] ? " · " : "",
            strcmp(entry->effective_url,entry->source) != 0 ? entry->effective_url : "");
    }
    if (scene->dropped_diagnostic_count != 0)
        fprintf(stderr, "X3D diagnostic collection omitted %zu occurrences\n", scene->dropped_diagnostic_count);
}

static void note(gallery *state, bool error, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(state->status, sizeof(state->status), format, args);
    va_end(args);
    state->error = error;
    state->redraw = true;
}

static void count_diagnostic(struct gallery_diagnostics *totals, const sulfur_x3d_document_diagnostic *entry,
    const sulfur_scene_document_diagnostic *diagnostic)
{
    if (!reported_diagnostic(entry)) return;
    if (entry->kind == SULFUR_X3D_DIAGNOSTIC_IO) {
        if (!entry->recovered) {
            totals->retrieval_failures += entry->occurrences;
            totals->retrieval_incomplete = true;
        }
    } else if (diagnostic->kind == SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED && !entry->recovered) {
        totals->unsupported += entry->occurrences;
    } else {
        totals->warnings += entry->occurrences;
    }
}

static void diagnostic_summary(const gallery *state, char *message, size_t capacity)
{
    const struct gallery_diagnostics *composition = &state->composition_diagnostics;
    const struct gallery_diagnostics *runtime = &state->runtime_diagnostics;
    const size_t warnings = composition->warnings + runtime->warnings;
    const size_t unsupported = composition->unsupported + runtime->unsupported;
    const size_t retrieval_failures = composition->retrieval_failures + runtime->retrieval_failures;
    const size_t unclassified = composition->unclassified + runtime->unclassified;
    const char *milestone = "Supported";
    if (state->render_blocked) {
        milestone = "Rendering failed";
    } else if (unsupported != 0) {
        milestone = "Partially supported";
    } else if (composition->retrieval_incomplete || runtime->retrieval_incomplete) {
        milestone = "Retrieval incomplete";
    } else if (unclassified != 0) {
        milestone = "Diagnostics incomplete";
    } else if (state->renderer == NULL) {
        milestone = "Parsed only";
    }
    const int written = snprintf(message, capacity, "%s · %zu %s · %zu unsupported · %zu retrieval %s",
        milestone, warnings, warnings == 1 ? "warning" : "warnings", unsupported,
        retrieval_failures, retrieval_failures == 1 ? "failure" : "failures");
    if (unclassified != 0 && written >= 0 && (size_t)written < capacity) {
        snprintf(message + written, capacity - (size_t)written, " · %zu unclassified", unclassified);
    }
}

static void poll_runtime_diagnostics(gallery *state)
{
    if (!state->scene_current) return;
    uint64_t revision;
    size_t count, omitted;
    const sulfur_x3d_document_diagnostic *diagnostics =
        sulfur_x3d_runtime_diagnostics(state->runtime, &count, &omitted, &revision);
    if (revision == state->diagnostic_revision) return;
    state->diagnostic_revision = revision;
    state->runtime_diagnostics = (struct gallery_diagnostics){.unclassified = omitted};
    for (size_t i = 0; i < count; ++i) {
        sulfur_scene_document_diagnostic diagnostic;
        if (sulfur_scene_document_runtime_get_diagnostic(state->document_runtime, i, &diagnostic) == SULFUR_STATUS_SUCCESS) {
            count_diagnostic(&state->runtime_diagnostics, &diagnostics[i], &diagnostic);
        } else {
            state->runtime_diagnostics.unclassified += diagnostics[i].occurrences;
        }
    }
    for (size_t i = state->logged_diagnostics; i < count; ++i) {
        const sulfur_x3d_document_diagnostic *entry = &diagnostics[i];
        if (!reported_diagnostic(entry)) continue;
        fprintf(stderr,"X3D runtime [%s%s] ×%zu %s%s%s%s%s · %s (%s:%zu:%zu, %s)\n",
            entry->recovered ? "Fallback · " : "",diagnostic_category(entry->kind),entry->occurrences,
            entry->node,entry->def[0] ? " DEF " : "",entry->def,
            entry->field[0] ? "." : "",entry->field,
            entry->reason,entry->source,entry->line,entry->column,entry->effective_url);
        if (entry->has_timestamp)
            fprintf(stderr,"X3D callback %s at %.6f\n",entry->callback,entry->timestamp);
        if (entry->stack[0] != '\0') fprintf(stderr,"%s\n",entry->stack);
    }
    state->redraw = true;
    state->report_summary = true;
    state->logged_diagnostics = count;
}

static void close_audio(gallery *state)
{
    if (state->audio_timer != 0) (void)sulfur_event_loop_cancel_timer(state->loop,state->audio_timer);
    state->audio_timer = 0;
    sulfur_audio_stream_destroy(state->audio_stream);
    sulfur_audio_renderer_destroy(state->audio_renderer);
    sulfur_audio_buffer_destroy(state->audio_block);
    sulfur_audio_context_destroy(state->audio);
    state->audio_stream = NULL;
    state->audio_renderer = NULL;
    state->audio_block = NULL;
    state->audio = NULL;
}

static void pump_audio(void *user)
{
    gallery *state = user;
    state->audio_timer = 0;
    sulfur_audio_buffer_view block;
    sulfur_status status = sulfur_audio_buffer_get_view(state->audio_block,&block);
    size_t writable = 0;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_stream_writable(state->audio_stream,&writable);
    while (status == SULFUR_STATUS_SUCCESS && writable >= GALLERY_AUDIO_BLOCK) {
        size_t written = 0;
        status = sulfur_audio_renderer_render(state->audio_renderer,state->audio_frame,&block);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_stream_write(state->audio_stream,&block,&written);
        state->audio_frame += written;
        writable -= written;
        if (written < GALLERY_AUDIO_BLOCK) break;
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_event_loop_after(state->loop,UINT64_C(5000000),pump_audio,state,&state->audio_timer);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr,"X3D gallery audio stopped · %s\n",sulfur_status_string(status));
        close_audio(state);
    }
}

static void open_audio(gallery *state)
{
    sulfur_audio_layout stereo;
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = GALLERY_AUDIO_RATE};
    sulfur_status status = sulfur_audio_context_create(&state->audio);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO,&stereo);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_layout_fill_format(&stereo,&format);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_playback_create(state->audio,
        &(const sulfur_audio_playback_description){.device = SULFUR_AUDIO_DEFAULT_DEVICE,.format = format,
            .queue_frames = GALLERY_AUDIO_QUEUE},&state->audio_stream);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_renderer_create(&stereo,GALLERY_AUDIO_RATE,64,&state->audio_renderer);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_create(&format,GALLERY_AUDIO_BLOCK,&state->audio_block);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_stream_start(state->audio_stream);
    if (status == SULFUR_STATUS_SUCCESS) {
        pump_audio(state);
        return;
    }
    fprintf(stderr,"X3D gallery audio output unavailable · %s\n",sulfur_status_string(status));
    close_audio(state);
}

#ifndef _WIN32
extern char **environ;

static void reap_browser(gallery *state)
{
    if (state->browser > 0 && waitpid(state->browser,NULL,WNOHANG) != 0) state->browser = 0;
}

#endif
static void follow_anchor(gallery *state)
{
    sulfur_x3d_anchor_activation activation;
    if (state->runtime == NULL || !sulfur_x3d_runtime_take_anchor(state->runtime,&activation)) return;
#ifndef _WIN32
    reap_browser(state);
#endif
    sulfur_http_configuration web;
    sulfur_http_configuration_default(&web);
    web.require_https = true;
    for (size_t i = 0; i < activation.url_count; ++i) {
        char *target = NULL;
        if (sulfur_http_resolve_url(activation.source,activation.urls[i],&web,&target) != SULFUR_STATUS_SUCCESS) continue;
        note(state,false,"Anchor · %s · %s",activation.description[0] != '\0' ? activation.description : "link",target);
        fprintf(stderr,"X3D Anchor %s\n",target);
#ifdef _WIN32
        if (!state->exercise) {
            int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target, -1, NULL, 0);
            wchar_t *url = count > 0 ? calloc((size_t)count, sizeof(*url)) : NULL;
            if (url && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target, -1, url, count))
                ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
            free(url);
        }
#else
        if (!state->exercise && state->browser == 0) {
            char *const arguments[] = {"xdg-open",target,NULL};
            pid_t child;
            if (posix_spawnp(&child,"xdg-open",NULL,NULL,arguments,environ) == 0) state->browser = child;
        }
#endif
        free(target);
        return;
    }
    note(state,true,"Anchor · no HTTPS URL to open");
}

static double navigation_now(void);
static float viewport_aspect(const gallery *state);
static sulfur_scene_navigation_mode preferred_mode(sulfur_scene_navigation navigation);

static double sensor_now(const gallery *state)
{
    return state->sensor_epoch + navigation_now() + state->exercise_elapsed;
}

struct gallery_scene_revision {
    uint64_t spatial, material, light;
};

static struct gallery_scene_revision scene_revision(const gallery *state)
{
    return (struct gallery_scene_revision){sulfur_scene_instance_revision(state->instance),
        sulfur_scene_instance_material_revision(state->instance),sulfur_scene_instance_lighting_revision(state->instance)};
}

static void sync_sensor_view(gallery *state,struct gallery_scene_revision before)
{
    const uint32_t bound = sulfur_scene_instance_binding(state->instance,SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    const sulfur_x3d_scene_information *scene = sulfur_x3d_get_scene_information(state->model);
    uint32_t current;
    if (sulfur_x3d_get_viewpoint(state->model,state->viewpoint,&current) == SULFUR_STATUS_SUCCESS && current != bound) {
        for (uint32_t i = 0; i < scene->viewpoint_count; ++i) {
            if (sulfur_x3d_get_viewpoint(state->model,i,&current) == SULFUR_STATUS_SUCCESS && current == bound) {
                state->viewpoint = i;
                state->navigation_mode = preferred_mode(sulfur_scene_instance_navigation(state->instance,bound));
                state->scene_dirty = true;
                break;
            }
        }
    }
    const struct gallery_scene_revision after = scene_revision(state);
    state->scene_dirty |= before.spatial != after.spatial || before.material != after.material || before.light != after.light;
    state->redraw |= state->scene_dirty || state->inspect || state->renderer == NULL;
}

static void tick_sensors(void *user);

static sulfur_status schedule_sensors(gallery *state,double now)
{
    if (state->runtime == NULL) return SULFUR_STATUS_SUCCESS;
    if (state->sensor_timer != 0) {
        const sulfur_status status = sulfur_event_loop_cancel_timer(state->loop,state->sensor_timer);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        state->sensor_timer = 0;
    }
    if (!state->scene_current) return SULFUR_STATUS_SUCCESS;
    const double inline_deadline = state->inline_load == NULL ?
        sulfur_x3d_runtime_inline_deadline(state->runtime) : INFINITY;
    const double next = sulfur_x3d_runtime_scripts_pending(state->runtime) ? now :
        fmin(fmin(fmin(sulfur_time_sensors_deadline(state->instance,.05),inline_deadline),
                sulfur_x3d_runtime_scripts_prepares_events(state->runtime) ? now+.05 : INFINITY),
            sulfur_x3d_runtime_motion_deadline(state->runtime));
    if (!isfinite(next)) return SULFUR_STATUS_SUCCESS;
    const uint64_t delay = (uint64_t)fmin(86400e9,fmax(10000000,(next-now)*1e9));
    return sulfur_event_loop_after(state->loop,delay,tick_sensors,state,&state->sensor_timer);
}

static sulfur_status update_text_session(gallery *state)
{
    const bool wanted = state->scene_focus && state->keyboard_focused && sulfur_x3d_runtime_has_text_sensor(state->runtime);
    sulfur_input_text_session_id active = 0;
    (void)sulfur_input_text_session_get_active(state->input,state->window_id,&active);
    if (state->scene_text_session != 0 && (!wanted || active != state->scene_text_session)) {
        if (active == state->scene_text_session) {
            sulfur_status status = sulfur_input_text_session_cancel(state->input,state->scene_text_session);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_text_session_stop(state->input,state->scene_text_session);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            active = 0;
        }
        state->scene_text_session = 0;
    }
    if (wanted && active == 0) {
        return sulfur_input_text_session_start(state->input,state->window_id,
            &(const sulfur_input_text_configuration){.purpose = SULFUR_INPUT_TEXT_PURPOSE_GENERAL},&state->scene_text_session);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status finish_sensor_update(gallery *state,double now,struct gallery_scene_revision before,sulfur_status status)
{
    if (status == SULFUR_STATUS_SUCCESS) {
        sync_sensor_view(state,before);
        status = update_text_session(state);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = schedule_sensors(state,now);
    return status;
}

static void step_sensors(gallery *state)
{
    if (!state->scene_current || state->runtime == NULL) return;
    const double now = sensor_now(state);
    const struct gallery_scene_revision before = scene_revision(state);
    const sulfur_status status = sulfur_scene_document_runtime_step(state->document_runtime,now,viewport_aspect(state));
    if (state->script_initializing && !sulfur_x3d_runtime_scripts_initializing(state->runtime)) {
        state->script_initializing = false;
        state->scene_dirty = state->redraw = true;
    }
    state->sensor_status = finish_sensor_update(state,now,before,status);
}

static void tick_sensors(void *user)
{
    gallery *state = user;
    state->sensor_timer = 0;
    step_sensors(state);
}

static bool motion_playing(const gallery *state)
{
    if (!state->scene_current || state->inspect || state->render_blocked) return false;
    const uint32_t count = sulfur_x3d_runtime_motion_count(state->runtime);
    for (uint32_t i = 0; i < count; ++i) {
        sulfur_x3d_motion_information motion;
        if (sulfur_x3d_runtime_get_motion(state->runtime,i,&motion) == SULFUR_STATUS_SUCCESS && motion.running) return true;
    }
    return false;
}

static sulfur_status set_unauthored_frame_duration(const gallery *state,double duration)
{
    const sulfur_x3d_information *info = sulfur_x3d_get_information(state->document);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(state->document,i);
        if (node->use != NULL || strcmp(node->type,"HAnimMotion") != 0 ||
            sulfur_x3d_find_field(state->document,i,"frameDuration") != NULL) continue;
        status = sulfur_x3d_runtime_send(state->runtime,0,i,"set_frameDuration",SULFUR_X3D_SFTIME,&duration,1);
    }
    return status;
}

static sulfur_status cancel_scene_input(gallery *state)
{
    state->scene_focus = false;
    state->capture_device = 0;
    if (state->runtime == NULL) return update_text_session(state);
    const double now = sensor_now(state);
    const struct gallery_scene_revision before = scene_revision(state);
    const sulfur_status status = sulfur_scene_document_runtime_cancel_input(state->document_runtime,now);
    return finish_sensor_update(state,now,before,status);
}

static void stop_inline_load(gallery *state)
{
    if (state->inline_load == NULL) return;
    struct gallery_inline_load *load = state->inline_load;
    sulfur_scene_document_load_cancel(load->job);
    (void)pthread_join(load->thread,NULL);
    sulfur_scene_document_load_destroy(load->job);
    free(load);
    state->inline_load = NULL;
}

static sulfur_status release_scene(gallery *state)
{
    stop_inline_load(state);
    state->scene_focus = false;
    state->capture_device = 0;
    if (state->scene_text_session != 0) {
        const sulfur_status status = update_text_session(state);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (state->sensor_timer != 0) {
        const sulfur_status cancelled = sulfur_event_loop_cancel_timer(state->loop,state->sensor_timer);
        if (cancelled != SULFUR_STATUS_SUCCESS) return cancelled;
        state->sensor_timer = 0;
    }
    state->sensor_count = 0;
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
    sulfur_scene_document_runtime_destroy(state->document_runtime);
    state->document_runtime = NULL;
    state->runtime = NULL;
    sulfur_scene_instance_destroy(state->instance);
    sulfur_scene_document_destroy(state->scene_document);
    state->scene_document = NULL;
    state->document = NULL;
    state->instance = NULL;
    state->model = NULL;
    return SULFUR_STATUS_SUCCESS;
}

static float viewport_aspect(const gallery *state)
{
    return state->scene_bounds.width > 0 && state->scene_bounds.height > 0 ?
        (float)state->scene_bounds.width / (float)state->scene_bounds.height : 1;
}

static double navigation_now(void)
{
    struct timespec time;
    return sulfur_monotonic_time(&time) == 0 ? (double)time.tv_sec + (double)time.tv_nsec * 1e-9 : 0;
}

static sulfur_scene_navigation_mode preferred_mode(sulfur_scene_navigation navigation)
{
    for (uint32_t i = 0; i < navigation.mode_count; ++i) {
        if (navigation.modes[i] == SULFUR_SCENE_NAV_ANY) return SULFUR_SCENE_NAV_EXAMINE;
        if (sulfur_scene_navigation_allows(&navigation,navigation.modes[i])) return navigation.modes[i];
    }
    return SULFUR_SCENE_NAV_NONE;
}

static void print_script_console(double time,const char *text,void *user)
{
    gallery *state = user;
    char message[1024];
    size_t i = 0;
    for (; text[i] != '\0' && i+1 < sizeof(message); ++i) {
        const unsigned char c = (unsigned char)text[i];
        message[i] = c < 32 || c == 127 ? ' ' : (char)c;
    }
    message[i] = '\0';
    snprintf(state->script_console,sizeof(state->script_console),"%.*s",(int)sizeof(state->script_console)-1,message);
    state->script_console_time = time;
    if (state->inspect) state->redraw = true;
    fprintf(stderr,"X3D Script console [%.6f] %s\n",time,message);
}

static bool show_document(gallery *state, sulfur_scene_document *loaded)
{
    sulfur_scene_instance *instance = NULL;
    sulfur_scene_document_runtime *document_runtime = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    bool graphics_preparation_failed = false;
    const sulfur_x3d *model = sulfur_scene_document_get_x3d(loaded);
    const sulfur_x3d_document *document = sulfur_x3d_get_source_document(model);
    const sulfur_scene_asset *asset = sulfur_scene_document_get_scene(loaded);
    sulfur_scene_document_information info;
    sulfur_status status = sulfur_scene_document_get_information(loaded, &info);
    uint32_t sensor_count = 0;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_document_instance_create(loaded, &instance);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensors_prepare(instance, &sensor_count);
    sulfur_scene_document_runtime_configuration behavior;
    sulfur_scene_document_runtime_configuration_default(&behavior);
    const double now = sensor_now(state);
    behavior.start_time = now - (double)state->audio_frame / GALLERY_AUDIO_RATE;
    behavior.audio_renderer = state->audio_renderer;
    behavior.audio_sample_rate = GALLERY_AUDIO_RATE;
    /* X3D Scripts take every budget from this policy. The X3D default allows 4,096 value nodes, 32 levels and
     * 64 live node handles. The gallery runs worlds the user chose, so it requests Sulfur's common value budgets,
     * replies up to the encoded-byte budget, and handles for up to 4,096 referenced or created nodes and ROUTEs.
     * A scene-wide grant authorizes the nodes each Script's own fields reference. */
    sulfur_execution_policy policy;
    sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy);
    policy.limits.values = (sulfur_embed_value_limits){0};
    policy.limits.resources = 4096;
    policy.limits.memory_bytes = (size_t)256 << 20;
    policy.session.request_wall_ns = UINT64_C(5000000000);
    policy.session.startup_wall_ns = UINT64_C(5000000000);
    policy.session.output_bytes_per_request = SULFUR_EMBED_PORTABLE_MAX_BYTES;
    policy.session.output_bytes.burst = SULFUR_EMBED_PORTABLE_MAX_BYTES;
    const sulfur_execution_grant grants[] = {
        {.access = SULFUR_EXECUTION_BINDING, .name = "__sulfur_sai"},
        {.access = SULFUR_EXECUTION_SCENE, .identity = 0},
    };
    policy.grants = grants;
    policy.grant_count = sizeof(grants) / sizeof(*grants);
    if (!state->disable_scripts && state->script_worker[0] != '\0') {
        behavior.script_worker_path = state->script_worker;
        behavior.script_policy = &policy;
        behavior.event_loop = state->loop;
        behavior.print = print_script_console;
        behavior.print_user = state;
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_scene_document_runtime_create(loaded, instance, &behavior, &document_runtime);
    sulfur_x3d_runtime *runtime = sulfur_scene_document_runtime_get_x3d(document_runtime);
    if (status == SULFUR_STATUS_SUCCESS && (asset->mesh_count != 0 ||
        asset->initial_bindings[SULFUR_SCENE_BIND_BACKGROUND] != 0)) {
        if (info.initial_viewpoint != SULFUR_SCENE_DOCUMENT_NONE)
            status = sulfur_scene_document_runtime_select_viewpoint(document_runtime, info.initial_viewpoint,
                viewport_aspect(state), now);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_create(state->graphics, instance, &renderer);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO);
            graphics_preparation_failed = status != SULFUR_STATUS_SUCCESS;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = release_scene(state);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        const sulfur_x3d_diagnostic_kind kind = graphics_preparation_failed ?
            SULFUR_X3D_DIAGNOSTIC_RENDERING : SULFUR_X3D_DIAGNOSTIC_CONVERSION;
        const sulfur_x3d_information *info = sulfur_x3d_get_information(document);
        state->render_issue = (sulfur_x3d_document_diagnostic){.kind = kind,.occurrences = 1};
        if (info != NULL && info->source != NULL)
            snprintf(state->render_issue.source,sizeof(state->render_issue.source),"%s",info->source);
        snprintf(state->render_issue.reason,sizeof(state->render_issue.reason),"%s",sulfur_status_string(status));
        fprintf(stderr,"X3D diagnostic [%s] %s · %s\n",diagnostic_category(kind),
            state->render_issue.source,state->render_issue.reason);
        if (renderer != NULL) {
            (void)sulfur_graphics_scene_renderer_destroy(renderer);
        }
        sulfur_scene_document_runtime_destroy(document_runtime);
        sulfur_scene_instance_destroy(instance);
        sulfur_scene_document_destroy(loaded);
        note(state,true,"Failed · %s · %s",diagnostic_category(kind),sulfur_status_string(status));
        return false;
    }

    state->scene_document = loaded;
    state->document_runtime = document_runtime;
    state->document = document;
    state->model = model;
    state->instance = instance;
    state->runtime = runtime;
    state->render_issue = (sulfur_x3d_document_diagnostic){0};
    state->render_blocked = false;
    state->script_console[0] = '\0';
    state->diagnostic_revision = 0;
    state->logged_diagnostics = 0;
    state->runtime_diagnostics = (struct gallery_diagnostics){0};
    state->script_initializing = sulfur_x3d_runtime_scripts_initializing(runtime);
    sulfur_x3d_runtime_trace(runtime,renderer == NULL);
    sulfur_x3d_runtime_set_motion_blending(runtime,true);
    state->renderer = renderer;
    state->sensor_count = sensor_count;
    state->viewpoint = info.initial_viewpoint;
    uint32_t occurrence;
    if (instance != NULL && sulfur_x3d_get_viewpoint(model,state->viewpoint,&occurrence) == SULFUR_STATUS_SUCCESS) {
        state->navigation_mode = preferred_mode(sulfur_scene_instance_navigation(instance,occurrence));
    }
    state->movement = state->drag = 0;
    state->animated = false;
    state->scene_dirty = true;
    state->inspect = false;
    state->shown = state->selected;
    state->scene_current = true;
    state->scroll = 0;
    state->last_scroll = 0;
    state->inline_selection = 0;
    state->switch_rotation = 0;
    if (state->script_initializing || sensor_count != 0 || sulfur_x3d_runtime_sensor_count(runtime) != 0 ||
        sulfur_x3d_runtime_inline_count(runtime) != 0 || sulfur_x3d_runtime_motion_count(runtime) != 0) tick_sensors(state);
    if (state->shown == KOREAN_MOTION_EXAMPLE && state->sensor_status == SULFUR_STATUS_SUCCESS) {
        state->sensor_status = set_unauthored_frame_duration(state,1.0/30);
    }
    const sulfur_x3d_scene_information *scene = sulfur_x3d_get_scene_information(model);
    struct gallery_diagnostics totals = {.unclassified = scene->dropped_diagnostic_count};
    for (size_t i = 0; i < scene->diagnostic_count; ++i) {
        sulfur_scene_document_diagnostic diagnostic;
        if (sulfur_scene_document_get_diagnostic(loaded, i, &diagnostic) == SULFUR_STATUS_SUCCESS) {
            count_diagnostic(&totals, &scene->diagnostics[i], &diagnostic);
        } else {
            totals.unclassified += scene->diagnostics[i].occurrences;
        }
    }
    if (scene->unsupported_count > totals.unsupported) {
        const size_t omitted_unsupported = scene->unsupported_count - totals.unsupported;
        totals.unclassified -= omitted_unsupported < totals.unclassified ? omitted_unsupported : totals.unclassified;
        totals.unsupported = scene->unsupported_count;
    }
    const bool worker_unavailable = !state->disable_scripts && state->script_worker[0] == '\0' &&
        sulfur_x3d_runtime_script_stats(runtime).unavailable != 0;
    totals.warnings += worker_unavailable;
    state->composition_diagnostics = totals;
    const sulfur_x3d_document_diagnostic *issue = scene->unsupported_count != 0 ? &scene->first_unsupported : NULL;
    if (issue == NULL) {
        for (size_t i = 0; i < scene->diagnostic_count; ++i) {
            if (reported_diagnostic(&scene->diagnostics[i])) {
                issue = &scene->diagnostics[i];
                break;
            }
        }
    }
    if (issue != NULL) {
        note(state, false, "%s%s · %s · I for details", issue->recovered ? "Fallback · " : "",
            diagnostic_category(issue->kind), issue->reason);
    } else {
        note(state, false, "%s", worker_unavailable ? "Script worker unavailable" : "Scene loaded");
    }
    log_diagnostics(scene);
    state->report_summary = true;
    return true;
}

static bool gallery_cancelled(void *user)
{
    const struct gallery_load *job = user;
    return atomic_load_explicit(&job->cancelled, memory_order_relaxed);
}

static bool authored_candidate(const char *prefix, const char *middle, const char *relative,
    char *out, size_t capacity)
{
    if (prefix == NULL || prefix[0] == '\0') {
        return false;
    }
    const int n = middle != NULL ?
        snprintf(out, capacity, "%s/%s/%s", prefix, middle, relative) :
        snprintf(out, capacity, "%s/%s", prefix, relative);
    return n > 0 && (size_t)n < capacity && access(out, R_OK) == 0;
}

static void resolve_authored_path(const char *relative, char *out, size_t capacity)
{
    if (access(relative, R_OK) == 0) {
        snprintf(out, capacity, "%s", relative);
        return;
    }
    const char *workspace = getenv("BUILD_WORKSPACE_DIRECTORY");
    if (authored_candidate(workspace, NULL, relative, out, capacity)) {
        return;
    }
    const char *working = getenv("BUILD_WORKING_DIRECTORY");
    if (authored_candidate(working, NULL, relative, out, capacity)) {
        return;
    }
    const char *runfiles = getenv("RUNFILES_DIR");
    if (authored_candidate(runfiles, "_main", relative, out, capacity) ||
        authored_candidate(runfiles, NULL, relative, out, capacity)) {
        return;
    }
    char exe_path[4096];
#ifdef _WIN32
    const DWORD exe_len = GetModuleFileNameA(NULL, exe_path, (DWORD)sizeof(exe_path) - 1U);
#else
    const ssize_t exe_len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1U);
#endif
    if (exe_len > 0) {
        exe_path[exe_len] = '\0';
        char exe_runfiles[4200];
        const int rn = snprintf(exe_runfiles, sizeof(exe_runfiles), "%s.runfiles", exe_path);
        if (rn > 0 && (size_t)rn < sizeof(exe_runfiles) &&
            authored_candidate(exe_runfiles, "_main", relative, out, capacity)) {
            return;
        }
    }
    snprintf(out, capacity, "%s", relative);
}

static void *load_scene_worker(void *user)
{
    struct gallery_load *job = user;
    const struct gallery_entry *entry = &manifest[job->selection];
    if (entry->url != NULL) {
        job->status = x3d_remote_open(&job->remote, entry->url);
    } else {
        const sulfur_scene_document_configuration config = {
            .retain_scripts = !job->remote.disable_scripts, .cancelled = gallery_cancelled, .cancel_user = job,
        };
        char authored[4096];
        if (entry->authored_path != NULL) {
            resolve_authored_path(entry->authored_path, authored, sizeof(authored));
        }
        job->status = entry->authored_path != NULL ?
            sulfur_scene_document_load_location(authored, &config,
                &job->remote.diagnostic, &job->remote.document) :
            sulfur_scene_document_load_memory(mixed_inline_xml, sizeof(mixed_inline_xml) - 1, "Inline glTF and GLB",
                &config, &job->remote.diagnostic, &job->remote.document);
        job->remote.label = job->status == SULFUR_STATUS_SUCCESS ? "Sulfur-authored XML" : "Failed";
    }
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
    x3d_remote_http_config(&job->remote.http);
    job->remote.cancelled = gallery_cancelled;
    job->remote.cancel_user = job;
    job->remote.disable_scripts = state->disable_scripts;
    atomic_init(&job->done, false);
    atomic_init(&job->cancelled, false);
    if (pthread_create(&job->thread, NULL, load_scene_worker, job) != 0) {
        free(job);
        note(state, true, "Could not start scene load");
        return;
    }
    state->load = job;
}

static void select_scene(gallery *state, size_t selection)
{
    state->scene_current = false;
    state->script_initializing = false;
    if (state->runtime != NULL) state->sensor_status = cancel_scene_input(state);
    if (state->inline_load != NULL) sulfur_scene_document_load_cancel(state->inline_load->job);
    state->movement = state->drag = 0;
    state->selected = selection;
    state->inspect = false;
    state->pointer_in_scene = false;
    note(state, false, "Loading X3D and external resources…");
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
    if (state->runtime != NULL &&
        !atomic_load_explicit(&job->cancelled,memory_order_relaxed)) {
        sulfur_x3d_runtime_shutdown_scripts(state->runtime);
        if (sulfur_x3d_runtime_scripts_pending(state->runtime)) {
            state->sensor_status = sulfur_scene_document_runtime_step(state->document_runtime,sensor_now(state),viewport_aspect(state));
            if (state->sensor_status == SULFUR_STATUS_SUCCESS && sulfur_x3d_runtime_scripts_pending(state->runtime)) return;
        }
    }
    pthread_join(job->thread, NULL);
    state->load = NULL;
    if (!atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
        if (job->status == SULFUR_STATUS_SUCCESS) {
            const bool shown = show_document(state, job->remote.document);
            job->remote.document = NULL;
            if (shown) {
                free(state->shown_load);
                state->shown_load = job;
                job = NULL;
            }
        } else {
            const sulfur_scene_document_diagnostic *failure = &job->remote.diagnostic;
            const char *reason = failure->reason[0] == '\0' ? sulfur_status_string(job->status) : failure->reason;
            const char *category = failure->kind == SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE ?
                "Resource load failed" : failure->kind == SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED ?
                "Unsupported document" : "Document load failed";
            fprintf(stderr, "X3D %zu/%d %s: %s · %s:%zu:%zu · %s · %s\n",
                job->selection + 1, SCENE_COUNT, manifest[job->selection].title,
                category, failure->source, failure->line, failure->column, failure->subject, reason);
            note(state, true, "%s · %s", category, reason);
        }
    }
    if (job != NULL) {
        x3d_remote_close(&job->remote);
        free(job);
    }
    if (state->load_pending) {
        start_scene_load(state);
    }
}

static void *load_inline_worker(void *user)
{
    struct gallery_inline_load *load = user;
    (void)sulfur_scene_document_load_run(load->job);
    atomic_store_explicit(&load->done, true, memory_order_release);
    return NULL;
}

static sulfur_status poll_inline_load(gallery *state)
{
    if (state->document_runtime == NULL) return SULFUR_STATUS_SUCCESS;
    const double now = sensor_now(state);
    struct gallery_inline_load *load = state->inline_load;
    if (load != NULL && atomic_load_explicit(&load->done, memory_order_acquire)) {
        (void)pthread_join(load->thread, NULL);
        const struct gallery_scene_revision before = scene_revision(state);
        const sulfur_status status = sulfur_scene_document_runtime_complete_load(state->document_runtime, load->job, now);
        sulfur_scene_document_load_destroy(load->job);
        free(load);
        state->inline_load = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            if (state->renderer == NULL && sulfur_scene_instance_get_asset(state->instance)->mesh_count != 0) {
                const sulfur_status created = sulfur_graphics_scene_renderer_create(state->graphics, state->instance,
                    &state->renderer);
                if (created != SULFUR_STATUS_SUCCESS) return created;
            }
            sync_sensor_view(state, before);
            note(state, false, "Scene resources updated");
        } else if (status != SULFUR_STATUS_RESOURCE_BUSY) {
            note(state, false, "Scene resource load failed · %s", sulfur_status_string(status));
        }
        const sulfur_status scheduled = schedule_sensors(state, now);
        if (scheduled != SULFUR_STATUS_SUCCESS) return scheduled;
    }
    if (!state->scene_current || state->inline_load != NULL ||
        sulfur_x3d_runtime_inline_deadline(state->runtime) > now) return SULFUR_STATUS_SUCCESS;
    load = calloc(1, sizeof(*load));
    if (load == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = sulfur_scene_document_runtime_take_load(state->document_runtime, now, &load->job);
    if (status == SULFUR_STATUS_SUCCESS && load->job != NULL) {
        atomic_init(&load->done, false);
        if (pthread_create(&load->thread, NULL, load_inline_worker, load) == 0) {
            state->inline_load = load;
            note(state, false, "Loading scene resources…");
            return SULFUR_STATUS_SUCCESS;
        }
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        sulfur_scene_document_load_cancel(load->job);
        (void)sulfur_scene_document_runtime_complete_load(state->document_runtime, load->job, now);
        sulfur_scene_document_load_destroy(load->job);
    }
    free(load);
    return status;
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
            select_scene(state, next);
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
        if (event->kind == SULFUR_WINDOW_CLOSE_REQUESTED && state->runtime != NULL) {
            state->sensor_status = cancel_scene_input(state);
        }
        state->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_scene_viewport scene_viewport(const gallery *state)
{
    const sulfur_window_rect bounds = state->scene_bounds;
    return (sulfur_scene_viewport){bounds.x,bounds.y,bounds.width,bounds.height};
}

static sulfur_status navigate(gallery *state, sulfur_scene_navigation_motion motion, bool focus, bool restore, bool all)
{
    const float aspect = viewport_aspect(state);
    uint32_t occurrence;
    sulfur_status status = sulfur_x3d_get_viewpoint(state->model,state->viewpoint,&occurrence);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (restore) status = sulfur_scene_instance_set_camera_pose(state->instance,occurrence,aspect,NULL);
    sulfur_scene_camera_pose pose;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_camera_pose(state->instance,occurrence,aspect,&pose);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    uint32_t collision = UINT32_MAX;
    if (all) {
        sulfur_aabbd bounds;
        bool found;
        status = sulfur_scene_instance_visible_bounds(state->instance,&bounds,&found);
        if (status == SULFUR_STATUS_SUCCESS && found) status = sulfur_scene_camera_frame(&pose,bounds,aspect);
    } else if (focus) {
        sulfur_rayd ray;
        double distance;
        bool found = false;
        status = sulfur_scene_camera_pointer_ray(&pose,scene_viewport(state),
            (sulfur_vec2d){state->pointer_x,state->pointer_y},&ray,&distance);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_camera_focus(state->instance,&pose,ray,aspect,&found);
        if (status == SULFUR_STATUS_SUCCESS && !found) return status;
    } else if (!restore) {
        const sulfur_scene_navigation configuration = sulfur_scene_instance_navigation(state->instance,occurrence);
        status = sulfur_scene_camera_navigate_hit(state->instance,&pose,&configuration,state->navigation_mode,motion,&collision);
    }
    if (status == SULFUR_STATUS_SUCCESS && (!restore || all)) {
        status = sulfur_scene_instance_set_camera_pose(state->instance,occurrence,aspect,&pose);
    }
    if (status == SULFUR_STATUS_SUCCESS && sulfur_x3d_runtime_sensor_count(state->runtime) != 0) {
        const double now = sensor_now(state);
        const struct gallery_scene_revision before = scene_revision(state);
        status = sulfur_x3d_runtime_collision(state->runtime,now,collision);
        status = finish_sensor_update(state,now,before,status);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        state->animated = false;
        state->scene_dirty = true;
        state->redraw = true;
    }
    return status;
}

static bool viewport_contains(const gallery *state, double x, double y)
{
    const sulfur_window_rect bounds = state->scene_bounds;
    return x >= bounds.x && y >= bounds.y && x - bounds.x < bounds.width && y - bounds.y < bounds.height;
}

static sulfur_status navigation_tick(gallery *state)
{
    if (state->renderer == NULL || (!state->animated && state->movement == 0)) return SULFUR_STATUS_SUCCESS;
    const double now = navigation_now();
    const double elapsed = fmin(.1,fmax(0,now-state->navigation_time));
    state->navigation_time = now;
    if (state->animated) {
        const sulfur_status status = sulfur_scene_instance_advance_camera(state->instance,viewport_aspect(state),now,
            &state->animated);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        state->scene_dirty = true;
        state->redraw = true;
        if (sulfur_x3d_runtime_sensor_count(state->runtime) != 0) {
            const double timestamp = sensor_now(state);
            const struct gallery_scene_revision before = scene_revision(state);
            const sulfur_status stepped = sulfur_scene_document_runtime_step(state->document_runtime,timestamp,viewport_aspect(state));
            const sulfur_status status = finish_sensor_update(state,timestamp,before,stepped);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    if (state->movement != 0 && elapsed > 0) {
        const uint32_t keys = state->movement;
        const sulfur_scene_navigation_motion motion = {.seconds = elapsed,.movement = {
            (double)((keys >> 3) & 1)-(double)((keys >> 1) & 1),
            (double)((keys >> 5) & 1)-(double)((keys >> 4) & 1),
            (double)(keys & 1)-(double)((keys >> 2) & 1)}};
        return navigate(state,motion,false,false,false);
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool gallery_key_reserved(const sulfur_input_event *event,bool string_focus,bool moving)
{
    switch (event->control_index) {
    case KEY_F11: case KEY_HOME: return true;
    case KEY_I: case KEY_V: case KEY_B: case KEY_N:
        return !string_focus || (event->modifiers & SULFUR_INPUT_MOD_CONTROL) != 0;
    case KEY_W: case KEY_A: case KEY_S: case KEY_D: case KEY_Q: case KEY_E:
        return moving && !string_focus;
    default: return false;
    }
}

static sulfur_status scene_pointer_input(gallery *state,const sulfur_input_event *event,sulfur_scene_document_pointer_phase phase,
    bool *captured)
{
    const sulfur_scene_viewport viewport = scene_viewport(state);
    if (!(viewport.width > 0 && viewport.height > 0)) return SULFUR_STATUS_SUCCESS;
    const double now = sensor_now(state);
    const struct gallery_scene_revision before = scene_revision(state);
    const sulfur_status status = sulfur_scene_document_runtime_pointer(state->document_runtime, now, viewport,
        (sulfur_vec2d){event->x,event->y},phase,captured);
    if (status == SULFUR_STATUS_SUCCESS) follow_anchor(state);
    return finish_sensor_update(state,now,before,status);
}

static sulfur_status toggle_gallery_inline(gallery *state,bool next)
{
    const uint32_t count = sulfur_x3d_runtime_inline_count(state->runtime);
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    if (state->inline_selection >= count) state->inline_selection = 0;
    if (next) {
        state->inline_selection = (state->inline_selection+1)%count;
        note(state,false,"Inline %u of %u",state->inline_selection+1,count);
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_x3d_inline_information info;
    sulfur_status status = sulfur_x3d_runtime_get_inline(state->runtime,state->inline_selection,&info);
    const double now = sensor_now(state);
    const struct gallery_scene_revision before = scene_revision(state);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_document_runtime_step(state->document_runtime,now,viewport_aspect(state));
    if (status == SULFUR_STATUS_SUCCESS) {
        const double load = !info.load;
        status = sulfur_x3d_runtime_send(state->runtime,info.node.scope,info.node.source_node,"set_load",SULFUR_X3D_SFBOOL,&load,1);
        if (status == SULFUR_STATUS_SUCCESS) note(state,false,load ? "Inline load requested" : "Inline unloaded");
    }
    return finish_sensor_update(state,now,before,status);
}

static sulfur_status rotate_gallery_switch(gallery *state)
{
    const sulfur_x3d_information *info = sulfur_x3d_get_information(state->document);
    if (info == NULL || state->runtime == NULL) return SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(state->document,i);
        if (node->use != NULL || strcmp(node->type,"Switch") != 0) continue;
        sulfur_x3d_node_ref children[128], ordered[128];
        uint32_t count = 0;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(state->document,node->first_child); child != NULL;
            child = sulfur_x3d_get_node(state->document,child->next_sibling)) {
            if (child->container_field != NULL && strcmp(child->container_field,"children") != 0) continue;
            const uint32_t id = child->use != NULL ? child->use_target : child->id;
            sulfur_x3d_binding binding;
            if (sulfur_x3d_get_binding(state->model,id,&binding) != SULFUR_STATUS_SUCCESS ||
                binding.definition == UINT32_MAX) continue;
            if (count == sizeof(children)/sizeof(*children)) return SULFUR_STATUS_INVALID_RANGE;
            children[count++] = (sulfur_x3d_node_ref){0,id};
        }
        if (count < 2) continue;
        const uint32_t rotation = (state->switch_rotation+1)%count;
        for (uint32_t j = 0; j < count; ++j) ordered[j] = children[(j+rotation)%count];
        const double now = sensor_now(state);
        const struct gallery_scene_revision before = scene_revision(state);
        sulfur_status status = sulfur_scene_document_runtime_step(state->document_runtime,now,viewport_aspect(state));
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_x3d_runtime_send_nodes(state->runtime,(sulfur_x3d_node_ref){0,i},
                "set_children",SULFUR_X3D_MFNODE,ordered,count);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            state->switch_rotation = rotation;
            note(state,false,"Switch children reordered");
        }
        return finish_sensor_update(state,now,before,status);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_event_flow input_event(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    gallery *state = user;
    const bool lost = event->kind == SULFUR_INPUT_EVENTS_LOST ||
        (event->kind == SULFUR_INPUT_DEVICE_DISCONNECTED &&
            (event->device_id == state->capture_device || event->device_id == state->keyboard_device));
    if (event->window_id != state->window_id && !lost) {
        return SULFUR_EVENT_CONTINUE;
    }
    if ((event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED) &&
        event->control_index == KEY_F11) {
        if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
            sulfur_window_information effective, requested;
            sulfur_status status = sulfur_window_get_information(state->window, &effective);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_requested_information(state->window, &requested);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                const bool pending = requested.fullscreen != effective.fullscreen;
                status = sulfur_window_set_fullscreen(state->window,
                    !(pending ? requested.fullscreen : effective.fullscreen));
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                note(state, true, "Fullscreen change failed · %s", sulfur_status_string(status));
            }
        }
        return SULFUR_EVENT_STOP;
    }
    if (event->kind == SULFUR_INPUT_FOCUS_CHANGED) {
        state->keyboard_focused = event->focused;
        state->keyboard_device = event->device_id;
    }
    if (!state->scene_current || state->script_initializing) return SULFUR_EVENT_CONTINUE;
    if ((event->kind == SULFUR_INPUT_FOCUS_CHANGED && !event->focused) || lost) {
        state->movement = state->drag = 0;
        state->pointer_in_scene = false;
        state->sensor_status = cancel_scene_input(state);
    } else if (event->kind == SULFUR_INPUT_POINTER_LEFT) {
        state->drag = 0;
        state->pointer_in_scene = false;
        if (!state->inspect && state->renderer != NULL && sulfur_x3d_runtime_has_pointer_sensors(state->runtime)) {
            bool captured = false;
            state->sensor_status = scene_pointer_input(state,event,SULFUR_SCENE_DOCUMENT_POINTER_LEAVE,&captured);
        }
    }
    const bool inspect = state->renderer == NULL || state->inspect;
    if (inspect && state->document != NULL && event->kind == SULFUR_INPUT_SCROLLED &&
        event->control_index == 0 && event->value != 0) {
        if (event->value > 0) {
            state->scroll = state->scroll < 3 ? 0 : state->scroll - 3;
        } else {
            state->scroll = state->last_scroll - state->scroll < 3 ? state->last_scroll : state->scroll + 3;
        }
        state->redraw = true;
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED && event->control_index == KEY_L &&
        sulfur_x3d_runtime_inline_count(state->runtime) != 0 && state->load == NULL &&
        !(state->scene_focus && sulfur_x3d_runtime_has_text_sensor(state->runtime))) {
        state->sensor_status = toggle_gallery_inline(state,(event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0);
        return SULFUR_EVENT_STOP;
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED && event->control_index == KEY_G && state->load == NULL &&
        state->shown == SWITCH_RUNTIME_EXAMPLE &&
        !(state->scene_focus && sulfur_x3d_runtime_has_text_sensor(state->runtime))) {
        state->sensor_status = rotate_gallery_switch(state);
        return SULFUR_EVENT_STOP;
    }
    if (state->renderer == NULL) {
        return SULFUR_EVENT_CONTINUE;
    }
    const sulfur_scene_navigation_mode mode = state->navigation_mode;
    const bool moving = mode == SULFUR_SCENE_NAV_WALK || mode == SULFUR_SCENE_NAV_FLY;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const bool string_focus = state->scene_focus && sulfur_x3d_runtime_has_text_sensor(state->runtime);
    const bool reserved = gallery_key_reserved(event,string_focus,moving);
    const bool keyboard = event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_RELEASED ||
        event->kind == SULFUR_INPUT_KEY_REPEATED || event->kind == SULFUR_INPUT_TEXT_COMMITTED ||
        event->kind == SULFUR_INPUT_MODIFIERS_CHANGED;
    if (keyboard && (!reserved || event->kind == SULFUR_INPUT_MODIFIERS_CHANGED) && !inspect &&
        state->scene_focus && state->keyboard_focused && state->load == NULL) {
        sulfur_input_text_session_id active = 0;
        (void)sulfur_input_text_session_get_active(state->input,state->window_id,&active);
        if ((active == 0 || active == state->scene_text_session) &&
            (event->text_session_id == 0 || event->text_session_id == state->scene_text_session)) {
            const double now = sensor_now(state);
            const struct gallery_scene_revision before = scene_revision(state);
            bool consumed = false;
            status = sulfur_scene_document_runtime_key(state->document_runtime, now, event, &consumed);
            if (consumed || status != SULFUR_STATUS_SUCCESS) {
                state->sensor_status = finish_sensor_update(state,now,before,status);
                return SULFUR_EVENT_STOP;
            }
        }
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED && reserved) {
        if (event->control_index == KEY_I) {
            if (!inspect) state->sensor_status = cancel_scene_input(state);
            state->inspect = !inspect;
            sulfur_x3d_runtime_trace(state->runtime,state->inspect);
            state->movement = state->drag = 0;
            state->redraw = true;
        } else if (event->control_index == KEY_V) {
            const sulfur_x3d_scene_information *scene = sulfur_x3d_get_scene_information(state->model);
            uint32_t occurrence;
            sulfur_scene_camera_pose pose;
            status = sulfur_x3d_get_viewpoint(state->model,state->viewpoint,&occurrence);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scene_instance_camera_pose(state->instance,occurrence,viewport_aspect(state),&pose);
            }
            for (uint32_t i = 1; status == SULFUR_STATUS_SUCCESS && i < scene->viewpoint_count; ++i) {
                const uint32_t next = (state->viewpoint + i) % scene->viewpoint_count;
                status = sulfur_x3d_get_viewpoint(state->model,next,&occurrence);
                if (status != SULFUR_STATUS_SUCCESS ||
                    !sulfur_scene_instance_viewpoint_available(state->instance,occurrence,pose.origin)) continue;
                status = sulfur_scene_document_runtime_select_viewpoint(state->document_runtime, next, viewport_aspect(state), sensor_now(state));
                if (status == SULFUR_STATUS_SUCCESS) {
                    state->viewpoint = next;
                    state->navigation_mode = preferred_mode(sulfur_scene_instance_navigation(state->instance,occurrence));
                    state->movement = state->drag = 0;
                    state->animated = state->scene_dirty = state->redraw = true;
                }
                break;
            }
        } else if (event->control_index == KEY_HOME && !inspect) {
            const bool fit = (event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0;
            status = navigate(state,(sulfur_scene_navigation_motion){0},false,!fit,fit);
        } else if (event->control_index == KEY_B && !inspect) {
            const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
            const sulfur_scene_binding bound = sulfur_scene_instance_binding(state->instance,SULFUR_SCENE_BIND_BACKGROUND);
            const uint32_t first = bound.occurrence == UINT32_MAX ? 0 : (bound.occurrence + 1) % asset->node_count;
            for (uint32_t i = 0; i < asset->node_count; ++i) {
                const uint32_t next = (first + i) % asset->node_count;
                if (asset->nodes[next].background == NULL || next == bound.occurrence) continue;
                status = sulfur_scene_instance_bind(state->instance,SULFUR_SCENE_BIND_BACKGROUND,next,true,navigation_now());
                if (status == SULFUR_STATUS_SUCCESS) state->scene_dirty = state->redraw = true;
                break;
            }
        } else if (event->control_index == KEY_N && !inspect) {
            uint32_t occurrence;
            status = sulfur_x3d_get_viewpoint(state->model,state->viewpoint,&occurrence);
            if (status == SULFUR_STATUS_SUCCESS) {
                const sulfur_scene_navigation config = sulfur_scene_instance_navigation(state->instance,occurrence);
                for (unsigned i = 1; i < SULFUR_SCENE_NAV_ANY; ++i) {
                    const sulfur_scene_navigation_mode candidate = (mode + i) % SULFUR_SCENE_NAV_ANY;
                    if (sulfur_scene_navigation_allows(&config,candidate)) {
                        state->navigation_mode = candidate;
                        state->movement = state->drag = 0;
                        break;
                    }
                }
            }
        }
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_RELEASED) {
        static const uint32_t keys[] = {KEY_W,KEY_A,KEY_S,KEY_D,KEY_Q,KEY_E};
        for (unsigned i = 0; i < sizeof(keys)/sizeof(keys[0]); ++i) {
            if (event->control_index == keys[i]) {
                if (event->kind == SULFUR_INPUT_KEY_RELEASED) state->movement &= ~(1U << i);
                else if (!inspect && !string_focus && moving && (i < 4 || mode == SULFUR_SCENE_NAV_FLY)) {
                    if (state->movement == 0) state->navigation_time = navigation_now();
                    state->movement |= 1U << i;
                }
            }
        }
    }
    if (event->kind == SULFUR_INPUT_BUTTON_PRESSED || event->kind == SULFUR_INPUT_BUTTON_RELEASED) {
        sulfur_input_control control;
        if (sulfur_input_control_get(state->input,event->device_id,event->control_index,&control) == SULFUR_STATUS_SUCCESS &&
            (control.native_code == BTN_LEFT || control.native_code == BTN_MIDDLE)) {
            const bool pressing = event->kind == SULFUR_INPUT_BUTTON_PRESSED;
            const bool in_scene = !inspect && state->load == NULL && viewport_contains(state,event->x,event->y);
            if (pressing) {
                if (in_scene) {
                    state->scene_focus = true;
                    status = update_text_session(state);
                } else if (state->scene_focus) {
                    status = cancel_scene_input(state);
                }
            }
            if (control.native_code == BTN_LEFT && status == SULFUR_STATUS_SUCCESS &&
                sulfur_x3d_runtime_has_pointer_sensors(state->runtime) && (pressing ? in_scene && state->capture_device == 0 : event->device_id == state->capture_device)) {
                bool captured = false;
                status = scene_pointer_input(state,event,pressing ? SULFUR_SCENE_DOCUMENT_POINTER_PRESS : SULFUR_SCENE_DOCUMENT_POINTER_RELEASE,
                    &captured);
                if (!pressing || captured || status != SULFUR_STATUS_SUCCESS) {
                    state->capture_device = pressing && captured ? event->device_id : 0;
                    state->movement = state->drag = 0;
                    state->sensor_status = status;
                    return SULFUR_EVENT_STOP;
                }
            }
            if (event->kind == SULFUR_INPUT_BUTTON_RELEASED && control.native_code == state->drag) state->drag = 0;
            if (event->kind == SULFUR_INPUT_BUTTON_PRESSED && !inspect && mode != SULFUR_SCENE_NAV_NONE &&
                viewport_contains(state,event->x,event->y)) {
                state->pointer_x = event->x;
                state->pointer_y = event->y;
                if (mode == SULFUR_SCENE_NAV_LOOKAT) {
                    if (control.native_code == BTN_LEFT) status = navigate(state,(sulfur_scene_navigation_motion){0},true,false,false);
                } else {
                    state->drag = control.native_code;
                }
            }
        }
    } else if (event->kind == SULFUR_INPUT_POINTER_MOVED || event->kind == SULFUR_INPUT_POINTER_ENTERED) {
        state->pointer_in_scene = viewport_contains(state,event->x,event->y);
        const double dx = event->x - state->pointer_x, dy = event->y - state->pointer_y;
        state->pointer_x = event->x;
        state->pointer_y = event->y;
        if (!inspect && state->load == NULL && sulfur_x3d_runtime_has_pointer_sensors(state->runtime) &&
            ((state->capture_device == 0 && state->drag == 0) || state->capture_device == event->device_id)) {
            bool captured = false;
            status = scene_pointer_input(state,event,SULFUR_SCENE_DOCUMENT_POINTER_MOVE,&captured);
            if (status != SULFUR_STATUS_SUCCESS || state->capture_device == event->device_id) {
                state->sensor_status = status;
                return SULFUR_EVENT_STOP;
            }
        }
        if (!inspect && state->drag != 0 && (dx != 0 || dy != 0)) {
            sulfur_scene_navigation_motion motion = {0};
            if (state->drag == BTN_LEFT) {
                motion.yaw = -.007 * dx;
                motion.pitch = -.007 * dy;
            } else if (mode == SULFUR_SCENE_NAV_EXAMINE && state->scene_bounds.height > 0) {
                motion.pan_x = -dx / state->scene_bounds.height;
                motion.pan_y = dy / state->scene_bounds.height;
            }
            status = navigate(state,motion,false,false,false);
        }
    } else if (event->kind == SULFUR_INPUT_SCROLLED && event->control_index == 0 && event->value != 0) {
        if (!inspect && state->capture_device == 0 && state->pointer_in_scene && mode == SULFUR_SCENE_NAV_EXAMINE) {
            status = navigate(state,(sulfur_scene_navigation_motion){.zoom = event->value * .12},false,false,false);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) note(state,true,"Navigation failed · %s",sulfur_status_string(status));
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow viewport_input_priority(const void *payload,void *user)
{
    const sulfur_input_event *event = payload;
    gallery *state = user;
    if (event->window_id != state->window_id) return SULFUR_EVENT_CONTINUE;
    const bool motion = event->kind == SULFUR_INPUT_POINTER_MOVED || event->kind == SULFUR_INPUT_POINTER_ENTERED;
    if (state->capture_device != 0 && event->device_id == state->capture_device) {
        if (motion || event->kind == SULFUR_INPUT_POINTER_LEFT || event->kind == SULFUR_INPUT_BUTTON_RELEASED) {
            (void)input_event(payload,user);
            return SULFUR_EVENT_STOP;
        }
        if (event->kind == SULFUR_INPUT_BUTTON_PRESSED || event->kind == SULFUR_INPUT_SCROLLED) return SULFUR_EVENT_STOP;
    }
    if (state->scene_focus && ((event->kind == SULFUR_INPUT_KEY_PRESSED && event->control_index == KEY_TAB) ||
        (event->kind == SULFUR_INPUT_BUTTON_PRESSED && !viewport_contains(state,event->x,event->y)))) {
        state->sensor_status = cancel_scene_input(state);
    }
    if (motion && state->pointer_in_scene && !viewport_contains(state,event->x,event->y) &&
        !state->inspect && state->renderer != NULL && sulfur_x3d_runtime_has_pointer_sensors(state->runtime)) {
        state->pointer_in_scene = false;
        bool captured = false;
        state->sensor_status = scene_pointer_input(state,event,SULFUR_SCENE_DOCUMENT_POINTER_LEAVE,&captured);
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

static void details(gallery *state, inspector *tree, inspector *fields, const sulfur_x3d_information *info)
{
    const sulfur_x3d_scene_information *scene = sulfur_x3d_get_scene_information(state->model);
    const sulfur_x3d_script_stats scripts = sulfur_x3d_runtime_script_stats(state->runtime);
    if (state->disable_scripts) row(fields,warning,0,"Document Scripts disabled");
    if (scripts.declared != 0) {
        row(fields,accent,0,"%zu ECMAScript declarations",scripts.declared);
        row(fields,bright,1,"%zu initialized · %zu running · %zu initializing · %zu loading",
            scripts.initialized,scripts.running,scripts.initializing,scripts.loading);
        if (scripts.failed != 0 || scripts.unavailable != 0)
            row(fields,warning,1,"%zu failed · %zu unavailable",scripts.failed,scripts.unavailable);
        if (state->script_console[0] != '\0')
            row(fields,muted,1,"Console at %.3f · %s",state->script_console_time,state->script_console);
    }
    size_t runtime_count, omitted;
    const sulfur_x3d_document_diagnostic *runtime =
        sulfur_x3d_runtime_diagnostics(state->runtime,&runtime_count,&omitted,NULL);
    if (runtime_count != 0 || omitted != 0 || state->render_issue.kind != SULFUR_X3D_DIAGNOSTIC_NONE) {
        row(fields,accent,0,"Live diagnostics");
        for (size_t i = 0; i < runtime_count; ++i) {
            const sulfur_x3d_document_diagnostic *entry = &runtime[i];
            if (!reported_diagnostic(entry)) continue;
            row(fields,entry->recovered ? muted : warning,0,"%s%s ×%zu · %s%s%s%s%s",
                entry->recovered ? "Fallback · " : "",diagnostic_category(entry->kind),entry->occurrences,
                entry->node,entry->def[0] ? " DEF " : "",entry->def,entry->field[0] ? "." : "",entry->field);
            row(fields,bright,1,"%s",entry->reason);
            row(fields,muted,1,"%s:%zu:%zu",entry->source,entry->line,entry->column);
            if (entry->effective_url[0] && strcmp(entry->effective_url,entry->source) != 0)
                row(fields,muted,1,"%s",entry->effective_url);
            if (entry->has_timestamp)
                row(fields,muted,1,"%s at %.6f",entry->callback,entry->timestamp);
            if (entry->stack[0] != '\0') row(fields,muted,1,"%s",entry->stack);
        }
        if (state->render_issue.kind != SULFUR_X3D_DIAGNOSTIC_NONE) {
            row(fields,warning,0,"%s",diagnostic_category(state->render_issue.kind));
            row(fields,bright,1,"%s",state->render_issue.reason);
            row(fields,muted,1,"%s",state->render_issue.source);
        }
        if (omitted != 0) row(fields,warning,0,"%zu additional runtime occurrences",omitted);
    }
    size_t visible_diagnostics = 0;
    if (scene != NULL) {
        for (size_t i = 0; i < scene->diagnostic_count; ++i)
            visible_diagnostics += reported_diagnostic(&scene->diagnostics[i]);
    }
    if (scene != NULL && (visible_diagnostics != 0 || scene->dropped_diagnostic_count != 0)) {
        row(fields, accent, 0, "Diagnostics · %zu locations", visible_diagnostics);
        for (size_t i = 0; i < scene->diagnostic_count; ++i) {
            const sulfur_x3d_document_diagnostic *entry = &scene->diagnostics[i];
            if (!reported_diagnostic(entry)) continue;
            row(fields,entry->recovered ? muted : warning,0,"%s%s ×%zu · %s%s%s%s%s",
                entry->recovered ? "Fallback · " : "",diagnostic_category(entry->kind),entry->occurrences,
                entry->node, entry->def[0] ? " DEF " : "", entry->def, entry->field[0] ? "." : "", entry->field);
            row(fields, bright, 1, "%s", entry->reason);
            row(fields, muted, 1, "%s:%zu:%zu", entry->source, entry->line, entry->column);
            if (entry->effective_url[0] && strcmp(entry->effective_url, entry->source) != 0)
                row(fields, muted, 1, "%s", entry->effective_url);
        }
        if (scene->dropped_diagnostic_count != 0)
            row(fields, warning, 0, "%zu additional occurrences exceeded the collection limit", scene->dropped_diagnostic_count);
    }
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
    const uint32_t routes = sulfur_x3d_route_count(state->model);
    static const char *const statuses[] = {"Connected","Duplicate","Invalid","Unsupported","Pending"};
    static const char *const types[] = {
        [SULFUR_X3D_SFBOOL] = "SFBool", [SULFUR_X3D_SFINT32] = "SFInt32", [SULFUR_X3D_SFTIME] = "SFTime",
        [SULFUR_X3D_SFFLOAT] = "SFFloat", [SULFUR_X3D_SFSTRING] = "SFString", [SULFUR_X3D_SFVEC2F] = "SFVec2f", [SULFUR_X3D_SFVEC3F] = "SFVec3f",
        [SULFUR_X3D_SFROTATION] = "SFRotation", [SULFUR_X3D_SFCOLOR] = "SFColor", [SULFUR_X3D_MFFLOAT] = "MFFloat",
        [SULFUR_X3D_MFVEC2F] = "MFVec2f", [SULFUR_X3D_MFVEC3F] = "MFVec3f",
        [SULFUR_X3D_SFNODE] = "SFNode", [SULFUR_X3D_MFNODE] = "MFNode", [SULFUR_X3D_MFSTRING] = "MFString",
        [SULFUR_X3D_MFBOOL] = "MFBool",
    };
    for (uint32_t i = 0; i < sulfur_x3d_runtime_inline_count(state->runtime); ++i) {
        sulfur_x3d_inline_information entry;
        if (sulfur_x3d_runtime_get_inline(state->runtime,i,&entry) != SULFUR_STATUS_SUCCESS) continue;
        row(fields,muted,0,"Inline %u · %u:#%u · %s%s",i+1,entry.node.scope,entry.node.source_node,
            entry.loading ? "Loading" : entry.pending ? "Queued" : entry.loaded ? "Loaded" : entry.load ? "Waiting" : "Unloaded",
            state->inline_selection == i ? " · Selected" : "");
        if (entry.status != SULFUR_STATUS_SUCCESS) row(fields,warning,1,"%s",sulfur_status_string(entry.status));
        if (entry.diagnostic != NULL)
            row(fields,warning,1,"%s · %s",entry.diagnostic->node,entry.diagnostic->reason);
    }
    static const char *const name_status[] = {"Resolved","Pending","Invalid"};
    for (uint32_t i = 0; i < sulfur_x3d_runtime_name_count(state->runtime); ++i) {
        sulfur_x3d_name_information name;
        if (sulfur_x3d_runtime_get_name(state->runtime,i,&name) != SULFUR_STATUS_SUCCESS) continue;
        row(fields,name.status == SULFUR_X3D_NAME_INVALID ? warning : bright,0,"%s %s · %s",
            name.inline_name != NULL ? "IMPORT" : "EXPORT",name.name,name_status[name.status]);
        if (name.status == SULFUR_X3D_NAME_RESOLVED) {
            row(fields,muted,1,"%s · %u:#%u",name.node_name,name.target.scope,name.target.source_node);
        } else if (name.diagnostic.reason[0] != '\0') {
            row(fields,warning,1,"%s",name.diagnostic.reason);
        }
    }
    for (uint32_t i = 0; i < 6; ++i) {
        const sulfur_x3d_sensor_output *output = sulfur_x3d_runtime_sensor_output(state->runtime,i);
        if (output == NULL) break;
        const sulfur_x3d_sensor_information *sensor = sulfur_x3d_runtime_sensor(state->runtime,output->sensor);
        if (output->type == SULFUR_X3D_SFSTRING) {
            row(fields,accent,0,"%s #%u.%s · %s",sensor->node_type,sensor->source_node,output->field,output->text);
        } else {
            row(fields,accent,0,"%s #%u.%s · %.6f",sensor->node_type,sensor->source_node,output->field,output->timestamp);
        }
    }
    for (uint32_t i = 0; i < sulfur_x3d_runtime_sensor_count(state->runtime); ++i) {
        const sulfur_x3d_sensor_information *sensor = sulfur_x3d_runtime_sensor(state->runtime,i);
        row(fields,bright,0,"%s #%u · %s · %s%s",sensor->node_type,sensor->source_node,
            sensor->enabled ? "Enabled" : "Disabled",sensor->active ? "Active" : "Idle",sensor->over ? " · Over" : "");
        if (sensor->description[0] != '\0') row(fields,muted,1,"%s",sensor->description);
        if (sensor->field == NULL) continue;
        if (sensor->type == SULFUR_X3D_SFSTRING) row(fields,muted,1,"%s · %.6f · %s",sensor->field,sensor->timestamp,sensor->text);
        else row(fields,muted,1,"%s · %.6f · %.4g %.4g %.4g %.4g",sensor->field,sensor->timestamp,
            sensor->value[0],sensor->value[1],sensor->value[2],sensor->value[3]);
    }
    for (uint32_t i = 0; i < routes; ++i) {
        const sulfur_x3d_route_information *route = sulfur_x3d_runtime_route(state->runtime,i);
        if (route == NULL) route = sulfur_x3d_get_route(state->model,i);
        row(fields,route->status == SULFUR_X3D_ROUTE_ACTIVE ? bright : warning,0,"%s.%s -> %s.%s",
            route->from_node,route->from_field,route->to_node,route->to_field);
        const char *type = (unsigned)route->type < sizeof(types)/sizeof(*types) ? types[route->type] : NULL;
        row(fields,muted,1,"%s%s%s · document %u · line %zu",statuses[route->status],type != NULL ? " · " : "",
            type != NULL ? type : "",route->document,route->diagnostic.line);
        const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(state->runtime,i);
        if (trace != NULL && trace->deliveries != 0) {
            char value[100] = "";
            size_t used = 0;
            for (size_t j = 0; j < trace->component_count && j < 4 && used < sizeof(value); ++j) {
                const int written = snprintf(value+used,sizeof(value)-used,"%s%.4g",j == 0 ? "" : ", ",trace->value[j]);
                if (written > 0) used += (size_t)written;
            }
            if (route->type == SULFUR_X3D_SFSTRING) {
                row(fields,muted,1,"%llu deliveries · %.9f · %s",
                    (unsigned long long)trace->deliveries,trace->timestamp,trace->text);
            } else {
                row(fields,muted,1,"%llu deliveries · %.9f · (%s%s)",
                    (unsigned long long)trace->deliveries,trace->timestamp,value,trace->component_count > 4 ? ", ..." : "");
            }
            if (trace->result != SULFUR_STATUS_SUCCESS) {
                row(fields,warning,1,"Update rejected · %s",sulfur_status_string(trace->result));
            }
        } else if (route->diagnostic.reason[0] != '\0') {
            row(fields,muted,1,"%s",route->diagnostic.reason);
        }
    }
    const uint32_t motion_count = sulfur_x3d_runtime_motion_count(state->runtime);
    if (motion_count != 0) row(fields,accent,0,"HAnimMotion");
    for (uint32_t i = 0; i < motion_count; ++i) {
        sulfur_x3d_motion_information motion;
        if (sulfur_x3d_runtime_get_motion(state->runtime,i,&motion) != SULFUR_STATUS_SUCCESS) continue;
        row(fields,bright,0,"%s · %s · frame %u/%u",motion.name[0] != '\0' ? motion.name : "Motion",
            motion.running ? "Playing" : motion.enabled ? "Ready" : "Disabled",motion.frame,motion.frame_count);
        row(fields,muted,0,"Frames %u–%u · step %d · %.3fs · elapsed %.3fs%s",
            motion.start_frame,motion.end_frame,motion.frame_increment,motion.frame_duration,motion.elapsed_time,
            motion.loop ? " · loop" : "");
        if (motion.description[0] != '\0') row(fields,muted,0,"%s",motion.description);
    }
    if (state->sensor_count != 0) row(fields,accent,0,"TimeSensor");
    for (uint32_t i = 0; i < state->sensor_count; ++i) {
        sulfur_time_sensor_state sensor;
        if (sulfur_time_sensor_get(state->instance,i,&sensor) != SULFUR_STATUS_SUCCESS) continue;
        row(fields,bright,0,"%s · %s · %s · %s",sensor.name != NULL ? sensor.name : "TimeSensor",
            sensor.inputs.enabled ? "Enabled" : "Disabled",sensor.active ? "Active" : "Inactive",
            sensor.paused ? "Paused" : "Resumed");
        row(fields,muted,1,"%.3gs cycle · %.3f fraction · %.3fs elapsed",
            sensor.inputs.cycle_interval,sensor.fraction,sensor.elapsed);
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

static void layout_label(inspector *view, const gallery *state, sulfur_layout_rect bounds,
    sulfur_graphics_color color, float size, sulfur_graphics_text_alignment alignment, const char *format, ...)
{
    if (view->status != SULFUR_STATUS_SUCCESS || bounds.width < 1) {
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
    const float baseline = sulfur_graphics_text_baseline(state->graphics, (float)bounds.y, (float)bounds.height, size);
    view->status = sulfur_graphics_draw_font_text(view->target, state->font, buffer, (float)bounds.x, baseline,
        size, (float)bounds.width, alignment, color);
}

static bool scene_loading(const gallery *state)
{
    return state->load != NULL || (state->scene_current && state->script_initializing);
}

static sulfur_status draw_loading(sulfur_graphics_target *target, sulfur_layout_rect viewport)
{
    const float turn = 6.28318530718f;
    const float angle = (float)fmod(navigation_now(), 1.4) * (turn / 1.4f);
    const float orbit = fminf(34, (float)fmin(viewport.width, viewport.height) * .28f);
    const float radius = orbit * .19f;
    const float cx = (float)(viewport.x + viewport.width * .5);
    const float cy = (float)(viewport.y + viewport.height * .5);
    if (orbit <= 0) return SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 6; ++i) {
        const float phase = angle + (float)i * (turn / 6);
        const float x = cx + orbit * cosf(phase);
        const float y = cy + orbit * sinf(phase);
        float points[12];
        for (unsigned j = 0; j < 6; ++j) {
            const float corner = phase + (float)j * (turn / 6);
            points[j * 2] = x + radius * cosf(corner);
            points[j * 2 + 1] = y + radius * sinf(corner);
        }
        const sulfur_graphics_path_contour hexagon = {.points = points, .point_count = 6};
        sulfur_graphics_color color = accent;
        color.alpha = .35f + .13f * (float)i;
        const sulfur_status status = sulfur_graphics_fill_path(target, &hexagon, 1,
            SULFUR_GRAPHICS_FILL_NONZERO, color);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw(gallery *state, sulfur_graphics_target *target, const sulfur_window_information *info)
{
    const float width = (float)info->logical_width, height = (float)info->logical_height;
    const sulfur_layout_rect viewport = state->bounds[VIEWPORT];
    const sulfur_layout_rect footer = state->bounds[FOOTER];
    const float left = (float)viewport.x, available = (float)viewport.width;
    const float right = left + available, middle = left + available * .46f;
    const float panel_top = (float)viewport.y, panel_bottom = panel_top + (float)viewport.height;
    const float footer_left = (float)footer.x + 12;
    const float footer_top = (float)footer.y + 7;
    const float footer_width = (float)footer.width - 24;
    inspector view = {.target = target, .status = sulfur_graphics_clear(target, background)};
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_set_orthographic(target, 0, width, 0, height);
    }
    const bool loading = scene_loading(state);
    const bool ready = state->scene_current && !loading;
    const bool has_renderer = ready && state->renderer != NULL && !state->render_blocked;
    const bool inspecting = ready && (!has_renderer || state->inspect);
    if ((inspecting || !ready) && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, left, panel_top, available, panel_bottom - panel_top, panel);
    }
    if (inspecting && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, middle, panel_top + 10, 1, panel_bottom - panel_top - 20, divider);
    }
    if (loading && view.status == SULFUR_STATUS_SUCCESS) view.status = draw_loading(target, viewport);
    const struct gallery_entry *entry = &manifest[state->selected];
    layout_label(&view, state, state->bounds[NAV_TITLE], bright, 18, SULFUR_GRAPHICS_TEXT_LEFT, "%zu / %d   %s",
        state->selected + 1, SCENE_COUNT, entry->title);
    layout_label(&view, state, state->bounds[FEATURE], accent, 15, SULFUR_GRAPHICS_TEXT_LEFT, "%s%s",
        entry->category, has_renderer ? " · I Inspect" : "");
    const char *resource = entry->url != NULL ? entry->url :
        entry->authored_path != NULL ? entry->authored_path : "Embedded scene";
    const char *filename = strrchr(resource, '/');
    layout_label(&view, state, state->bounds[FILENAME], muted, 15, SULFUR_GRAPHICS_TEXT_CENTER, "%s",
        filename != NULL ? filename + 1 : resource);
    const sulfur_x3d_information *document = ready ? sulfur_x3d_get_information(state->document) : NULL;
    if (has_renderer) {
        const sulfur_x3d_scene_information *scene = sulfur_x3d_get_scene_information(state->model);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(state->model);
        uint32_t occurrence;
        if (view.status == SULFUR_STATUS_SUCCESS) {
            view.status = sulfur_x3d_get_viewpoint(state->model, state->viewpoint, &occurrence);
        }
        if (view.status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scene_camera *camera = &asset->cameras[asset->nodes[occurrence].camera];
            layout_label(&view, state, state->bounds[VIEWPOINT], bright, 15, SULFUR_GRAPHICS_TEXT_RIGHT, "%sView %u/%u · %s",
                scene->viewpoint_count > 1 ? "V · " : "", state->viewpoint + 1, scene->viewpoint_count, camera->name);
        }
    } else if (document != NULL) {
        layout_label(&view, state, state->bounds[VIEWPOINT], muted, 15, SULFUR_GRAPHICS_TEXT_RIGHT, "X3D %s · %s · %u nodes",
            document->version, document->profile, document->node_count);
    }
    if (inspecting && document != NULL) {
        label(&view, accent, left + 14, panel_top + 29, 16, middle - left - 22, "Scene hierarchy");
        label(&view, accent, middle + 14, panel_top + 29, 16, right - middle - 24,
            "Fields, metadata and resource URLs");
        const size_t rows = (size_t)fmaxf(0,(panel_bottom-panel_top-62)/21);
        inspector tree = {.target = target, .status = view.status, .x = left + 14, .baseline = panel_top + 54,
            .width = middle - left - 24, .offset = state->scroll, .capacity = rows};
        inspector fields = tree;
        fields.x = middle + 14;
        fields.width = right - middle - 24;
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
    }
    if (ready) {
        char summary[256];
        diagnostic_summary(state, summary, sizeof(summary));
        label(&view, muted, footer_left, footer_top + 45, 13, footer_width, "%s%s", summary,
            inspecting && state->last_scroll != 0 ? " · Scroll for more" : "");
    }
    float hint_width = 0;
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_text_measure(state->graphics, "F11 Fullscreen", 13, &hint_width);
    }
    const float hint_space = footer_width > hint_width * 2 ? hint_width + 16 : 0;
    size_t runtime_count;
    const sulfur_x3d_document_diagnostic *runtime =
        sulfur_x3d_runtime_diagnostics(ready ? state->runtime : NULL,&runtime_count,NULL,NULL);
    const bool rendering_failed = ready && state->render_issue.kind != SULFUR_X3D_DIAGNOSTIC_NONE;
    while (runtime_count != 0 && runtime[runtime_count-1].recovered) --runtime_count;
    const sulfur_x3d_document_diagnostic *issue = rendering_failed ? &state->render_issue :
        runtime_count != 0 ? &runtime[runtime_count-1] : NULL;
    if (loading) {
        label(&view, accent, footer_left, footer_top + 19, 15, footer_width - hint_space,
            state->scene_current ? "Initializing scripts…" : "Loading X3D and external resources…");
    } else if (issue != NULL && !state->error) {
        label(&view,warning,footer_left,footer_top + 19,15,footer_width-hint_space,"%s · %s · I for details",
            diagnostic_category(issue->kind),issue->reason);
    } else {
        label(&view,state->error ? warning : accent,footer_left,footer_top + 19,15,footer_width-hint_space,"%s",state->status);
    }
    if (hint_space > 0) {
        label(&view, muted, footer_left + footer_width - hint_width, footer_top + 19, 13, hint_width + 1, "F11 Fullscreen");
    }
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_ui_render(state->ui, target, info->display_scale);
    }
    return view.status;
}

static sulfur_status gallery_layout(gallery *state, sulfur_pane *root)
{
    const sulfur_layout_size fill = {SULFUR_LAYOUT_SIZE_FILL, 1};
    const sulfur_pane_layout root_layout = {.mode = SULFUR_PANE_LAYOUT_COLUMN,
        .horizontal = SULFUR_LAYOUT_STRETCH_X};
    const sulfur_pane_layout row = {.mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_MIDDLE, .gap = 12,
        .padding = {.left = 12,.right = 12,.top = 7,.bottom = 7}};
    sulfur_pane_layout info_row = row;
    info_row.padding.top = info_row.padding.bottom = 5;
    const sulfur_pane_layout leaf = {0};
    const struct {
        const sulfur_pane_layout *layout;
        sulfur_layout_item item;
        uint32_t parent;
        size_t position;
    } panes[LAYOUT_PANES] = {
        [NAVIGATION] = {&row, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 56}}, LAYOUT_PANES, 0},
        [NAV_TITLE] = {&leaf, {.width = fill, .height = fill}, NAVIGATION, 0},
        [INFORMATION] = {&info_row, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 35}}, LAYOUT_PANES, 1},
        [FEATURE] = {&leaf, {.width = fill, .height = fill}, INFORMATION, 0},
        [FILENAME] = {&leaf, {.width = fill, .height = fill}, INFORMATION, 1},
        [VIEWPOINT] = {&leaf, {.width = fill, .height = fill}, INFORMATION, 2},
        [VIEWPORT] = {&leaf, {.height = fill, .reserve_hidden = true}, LAYOUT_PANES, 2},
        [FOOTER] = {&leaf, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 64}}, LAYOUT_PANES, 3},
    };
    sulfur_status status = sulfur_pane_set_layout(root, &root_layout);
    for (uint32_t i = 0; i < LAYOUT_PANES && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_pane *parent = panes[i].parent == LAYOUT_PANES ? root : state->layout[panes[i].parent];
        const sulfur_pane_configuration config = {.visible = true, .buffered = i == VIEWPORT, .stacking_order = 1};
        status = sulfur_pane_create(state->window, &config, &state->layout[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_layout(state->layout[i], panes[i].layout);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_pane(parent, state->layout[i], panes[i].position, &panes[i].item);
        }
    }
    for (size_t i = 0; i < BUTTON_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_layout_item item = {.width = {SULFUR_LAYOUT_SIZE_FIXED, i == REFRESH ? 98 : 42},
            .height = {SULFUR_LAYOUT_SIZE_FIXED, 42}};
        status = sulfur_pane_insert_control(state->layout[NAVIGATION], sulfur_ui_button_control(state->buttons[i]),
            i == REFRESH ? 3 : i, &item);
    }
    state->scene_pane = state->layout[VIEWPORT];
    return status;
}

static sulfur_status controls(gallery *state, const sulfur_window_information *info)
{
    sulfur_status status = sulfur_ui_set_region(state->ui, info->id, 0, 0, info->logical_width, info->logical_height);
    for (size_t i = 0; i < LAYOUT_PANES && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_get_layout_bounds(state->layout[i], &state->bounds[i], NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_layout_rect viewport = state->bounds[VIEWPORT];
        const double x = round(viewport.x), y = round(viewport.y);
        state->scene_bounds = (sulfur_window_rect){(int32_t)x, (int32_t)y,
            (uint32_t)(round(viewport.x + viewport.width) - x),
            (uint32_t)(round(viewport.y + viewport.height) - y)};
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
    sulfur_graphics_scene_draw draw = {.draw_background = true,.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    for (uint32_t i = 0; i < asset->light_count; ++i) {
        const sulfur_scene_light *light = &asset->lights[i];
        if (light->enabled && light->shadow.requested && light->shadow.intensity > 0.f &&
            (!light->range_limited || light->range > 0.f)) {
            draw.shadow_atlas_size = 2048;
            break;
        }
    }
    sulfur_status status = sulfur_x3d_update_view(state->model,state->instance,state->viewpoint,viewport_aspect(state));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_prepare(state->renderer,SULFUR_DEFORMATION_AUTO);
        if (status == SULFUR_STATUS_RESOURCE_BUSY && state->scene_target != NULL) {
            status = sulfur_graphics_target_wait(state->scene_target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_scene_renderer_prepare(state->renderer,SULFUR_DEFORMATION_AUTO);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_x3d_get_viewpoint(state->model,state->viewpoint,&occurrence);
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
    const sulfur_vec3f rgb = {0};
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

static sulfur_status frame(gallery *state, sulfur_pane *pane, const sulfur_window_information *info, bool *presented)
{
    sulfur_graphics_target *target;
    const bool show_scene = state->scene_current && !scene_loading(state) &&
        state->renderer != NULL && !state->inspect && !state->render_blocked;
    sulfur_status status = sulfur_pane_set_visible(state->scene_pane, show_scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_frame_begin(state->window, &target);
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
    if (status == SULFUR_STATUS_SUCCESS && show_scene) {
        status = render_scene(state);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) {
            state->render_blocked = true;
            state->report_summary = true;
            state->render_issue = (sulfur_x3d_document_diagnostic){.kind = SULFUR_X3D_DIAGNOSTIC_RENDERING,.occurrences = 1};
            snprintf(state->render_issue.reason,sizeof(state->render_issue.reason),"%s",sulfur_status_string(status));
            const sulfur_x3d_information *document = sulfur_x3d_get_information(state->document);
            if (document != NULL && document->source != NULL)
                snprintf(state->render_issue.source,sizeof(state->render_issue.source),"%s",document->source);
            fprintf(stderr,"X3D rendering failure · %s (%s)\n",state->render_issue.reason,state->render_issue.source);
            state->redraw = true;
            status = sulfur_pane_set_visible(state->scene_pane,false);
        }
    }
    const sulfur_status end = sulfur_window_frame_present(state->window, presented);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status exercise_scene(gallery *state, uint32_t frame_index)
{
    state->exercise_elapsed += .125;
    const double now = sensor_now(state);
    const struct gallery_scene_revision before = scene_revision(state);
    sulfur_status status = sulfur_scene_document_runtime_step(state->document_runtime, now, viewport_aspect(state));
    if (status == SULFUR_STATUS_SUCCESS && frame_index < 9 &&
        sulfur_x3d_runtime_has_pointer_sensors(state->runtime)) {
        const sulfur_scene_viewport viewport = scene_viewport(state);
        const double x = viewport.x + viewport.width * (.2 + .3 * (frame_index % 3U));
        const double y = viewport.y + viewport.height * (.2 + .3 * (frame_index / 3U));
        bool captured = false;
        const sulfur_scene_document_pointer_phase phases[] = {
            SULFUR_SCENE_DOCUMENT_POINTER_MOVE, SULFUR_SCENE_DOCUMENT_POINTER_PRESS,
            SULFUR_SCENE_DOCUMENT_POINTER_MOVE, SULFUR_SCENE_DOCUMENT_POINTER_RELEASE,
        };
        for (size_t i = 0; i < sizeof(phases) / sizeof(*phases) && status == SULFUR_STATUS_SUCCESS; ++i) {
            const double offset = i >= 2 ? viewport.width * .04 : 0;
            const sulfur_input_event pointer = {.x = x + offset, .y = y + offset};
            status = scene_pointer_input(state, &pointer, phases[i], &captured);
            if (i == 1 && captured) {
                ++state->exercise_pointer_captures;
            }
        }
    } else if (status == SULFUR_STATUS_SUCCESS && frame_index == 9) {
        const sulfur_input_event events[] = {
            {.kind = SULFUR_INPUT_KEY_PRESSED, .control_index = KEY_F1},
            {.kind = SULFUR_INPUT_KEY_RELEASED, .control_index = KEY_F1},
            {.kind = SULFUR_INPUT_TEXT_COMMITTED, .text = "Sulfur"},
            {.kind = SULFUR_INPUT_KEY_PRESSED, .control_index = KEY_ENTER},
            {.kind = SULFUR_INPUT_KEY_RELEASED, .control_index = KEY_ENTER},
        };
        for (size_t i = 0; i < sizeof(events) / sizeof(*events) && status == SULFUR_STATUS_SUCCESS; ++i) {
            bool consumed = false;
            status = sulfur_scene_document_runtime_key(state->document_runtime, now, &events[i], &consumed);
            state->exercise_key_events += consumed;
        }
    } else if (status == SULFUR_STATUS_SUCCESS && frame_index >= 10) {
        const uint32_t next = frame_index - 10;
        const sulfur_x3d_scene_information *scene = sulfur_x3d_get_scene_information(state->model);
        if (scene->viewpoint_count > 1 && next < scene->viewpoint_count && next != state->viewpoint) {
            uint32_t current, occurrence;
            sulfur_scene_camera_pose pose;
            status = sulfur_x3d_get_viewpoint(state->model, state->viewpoint, &current);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scene_instance_camera_pose(state->instance, current, viewport_aspect(state), &pose);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_x3d_get_viewpoint(state->model, next, &occurrence);
            }
            if (status == SULFUR_STATUS_SUCCESS && sulfur_scene_instance_viewpoint_available(state->instance, occurrence, pose.origin)) {
                status = sulfur_scene_document_runtime_select_viewpoint(state->document_runtime, next, viewport_aspect(state), now);
                if (status == SULFUR_STATUS_SUCCESS) {
                    ++state->exercise_viewpoints;
                }
            }
        }
    }
    return finish_sensor_update(state, sensor_now(state), before, status);
}

static sulfur_status exercise_readback(gallery *state, const sulfur_window_information *window)
{
    sulfur_pane_information pane;
    const sulfur_status info = sulfur_pane_get_information(state->scene_pane, &pane);
    if (info != SULFUR_STATUS_SUCCESS) {
        return info;
    }
    const uint32_t scale = (uint32_t)window->display_scale;
    const uint64_t width = (uint64_t)pane.bounds.width * scale, height = (uint64_t)pane.bounds.height * scale;
    if (width == 0 || height == 0 || width > SIZE_MAX / 4U / height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t bytes = (size_t)(width * height * 4U);
    uint8_t *pixels = malloc(bytes);
    if (pixels == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status readback = sulfur_graphics_target_read_rgba8(state->scene_target, pixels, bytes);
    if (readback == SULFUR_STATUS_SUCCESS) {
        state->exercise_pixels = sulfur_example_framebuffer_hash(state->exercise_pixels, pixels, bytes);
    }
    free(pixels);
    return readback;
}

int main(int argc, char **argv)
{
    gallery state = {.redraw = true};
#ifdef _WIN32
    char executable[MAX_PATH];
    DWORD length = GetModuleFileNameA(NULL, executable, MAX_PATH);
    if (!length || length >= MAX_PATH ||
        snprintf(state.script_worker, sizeof(state.script_worker), "%s.runfiles/_main/sandbox/sulfur_embed_javascript_worker.exe",
            executable) >= (int)sizeof(state.script_worker)) {
        state.script_worker[0] = '\0';
    }
#else
    char executable[PATH_MAX];
    if (argc > 0 && realpath(argv[0],executable) != NULL &&
        snprintf(state.script_worker,sizeof(state.script_worker),"%s.runfiles/_main/sulfur_embed_javascript_worker",
            executable) >= (int)sizeof(state.script_worker)) state.script_worker[0] = '\0';
#endif
    uint32_t limit = 0;
    uint32_t scene = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--window") == 0) {
            continue;
        } else if (strcmp(argv[i], "--once") == 0) {
            limit = 1;
        } else if (strcmp(argv[i], "--no-scripts") == 0) {
            state.disable_scripts = true;
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            state.disable_audio = true;
        } else if (strcmp(argv[i], "--exercise") == 0) {
            state.exercise = true;
            state.exercise_pixels = UINT64_C(14695981039346656037);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &limit)) {
            ++i;
        } else if (strcmp(argv[i], "--scene") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &scene) && scene <= SCENE_COUNT) {
            ++i;
        } else {
            fputs("Usage: x3d [--scene N] [--frames N] [--exercise] [--no-scripts] [--no-audio]\n", stderr);
            return 1;
        }
    }
    if (scene == 0) {
        scene = 1;
    }
    if (state.exercise && limit == 0) {
        limit = 60;
    }
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_input_context *input = NULL;
    sulfur_pane *pane = NULL;
    sulfur_window_information info;
    sulfur_window_configuration window;
    sulfur_window_configuration_default(&window);
    window.title = "Sulfur X3D Gallery";
    window.width = 1024;
    window.height = 680;
    window.min_width = 650;
    window.min_height = 380;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
#define STEP(expression) if (status == SULFUR_STATUS_SUCCESS) status = (expression)
    STEP(sulfur_event_loop_create(events, NULL, &loop));
    state.loop = loop;
    struct timespec realtime;
    if (timespec_get(&realtime,TIME_UTC) == TIME_UTC) {
        state.sensor_epoch = (double)realtime.tv_sec + (double)realtime.tv_nsec*1e-9 - navigation_now();
    }
    STEP(sulfur_window_context_create(&windows));
    STEP(sulfur_window_attach_event_loop(windows, loop));
    STEP(sulfur_input_context_create(&input));
    STEP(sulfur_window_attach_input(windows, input));
    state.input = input;
    STEP(sulfur_window_create(windows, &window, &state.window));
    STEP(sulfur_window_context_get_graphics(windows, &state.graphics));
    STEP(sulfur_window_get_default_pane(state.window, &pane));
    STEP(sulfur_graphics_get_default_font(state.graphics, &state.font));
    STEP(sulfur_window_get_information(state.window, &info));
    if (status == SULFUR_STATUS_SUCCESS) {
        state.window_id = info.id;
        const sulfur_ui_configuration ui = {.events = events, .loop = loop, .input = input, .graphics = state.graphics,
            .context_id = 1, .window_id = info.id, .width = info.logical_width, .height = info.logical_height};
        status = sulfur_ui_context_create(&ui, &state.ui);
    }
    STEP(sulfur_ui_set_theme(state.ui, SULFUR_UI_THEME_DARK));
    static const char *const accessibility[] = {"Previous scene", "Next scene", "Refresh selected scene"};
    for (size_t i = 0; i < BUTTON_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_create(state.ui, &state.buttons[i]);
        if (i == REFRESH) {
            STEP(sulfur_ui_button_set_text(state.buttons[i], "Refresh"));
        } else {
            STEP(gallery_arrow_button(state.buttons[i], i == PREVIOUS, &state.arrows[i]));
        }
        STEP(sulfur_ui_control_set_accessibility(sulfur_ui_button_control(state.buttons[i]), accessibility[i], NULL));
    }
    sulfur_event_subscription subscription;
    STEP(sulfur_event_on(events, &sulfur_ui_event_type, 0, activated, &state, &subscription));
    STEP(sulfur_event_on(events, &sulfur_window_event_type, 0, window_changed, &state, &subscription));
    STEP(sulfur_event_on(events, &sulfur_input_event_type, 1, viewport_input_priority, &state, &subscription));
    STEP(sulfur_event_on(events, &sulfur_input_event_type, 0, input_event, &state, &subscription));
    STEP(gallery_layout(&state, pane));
    STEP(controls(&state, &info));
    if (status == SULFUR_STATUS_SUCCESS && !state.disable_audio) open_audio(&state);
    if (status == SULFUR_STATUS_SUCCESS) {
        select_scene(&state, scene - 1U);
    }
    uint32_t frames = 0, exercised_frames = 0;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(state.window)) {
        sulfur_window_information previous = info;
        status = sulfur_window_get_information(state.window, &info);
        if (status == SULFUR_STATUS_SUCCESS && (info.logical_width != previous.logical_width ||
            info.logical_height != previous.logical_height || info.display_scale != previous.display_scale)) {
            status = controls(&state, &info);
            if (status == SULFUR_STATUS_SUCCESS && state.scene_current && sulfur_x3d_runtime_sensor_count(state.runtime) != 0) {
                const double now = sensor_now(&state);
                const struct gallery_scene_revision before = scene_revision(&state);
                status = sulfur_scene_document_runtime_step(state.document_runtime,now,viewport_aspect(&state));
                status = finish_sensor_update(&state,now,before,status);
            }
            state.redraw = true;
        }
        STEP(navigation_tick(&state));
        const bool playing = !info.minimized && motion_playing(&state);
        bool paced = false;
        if (status == SULFUR_STATUS_SUCCESS && playing) {
            step_sensors(&state);
            status = state.sensor_status;
        }
        const bool loading = scene_loading(&state);
        const bool finite_render = limit != 0 && !loading;
        if (state.exercise && finite_render && state.scene_current && !info.minimized && frames == exercised_frames) {
            STEP(exercise_scene(&state, frames));
            ++exercised_frames;
        }
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized &&
            (state.redraw || sulfur_ui_is_dirty(state.ui) || loading || finite_render)) {
            state.redraw = false;
            bool presented = false;
            status = frame(&state, pane, &info, &presented);
            state.redraw |= !presented;
            paced = playing && presented;
            if (status == SULFUR_STATUS_SUCCESS && presented && !loading && state.scene_current && state.report_summary) {
                const sulfur_x3d_information *document = sulfur_x3d_get_information(state.document);
                const sulfur_x3d_scene_information *scene_info = sulfur_x3d_get_scene_information(state.model);
                const sulfur_scene_asset *asset = sulfur_x3d_get_scene(state.model);
                char summary[256];
                diagnostic_summary(&state, summary, sizeof(summary));
                printf("X3D %zu/%d %s: %s, version %s, %u meshes, %u documents, %s\n",
                    state.shown + 1, SCENE_COUNT, manifest[state.shown].title, state.shown_load->remote.label,
                    document->version, asset->mesh_count, scene_info->document_count, summary);
                fflush(stdout);
                state.report_summary = false;
            }
            if (status == SULFUR_STATUS_SUCCESS && presented && finite_render && ++frames >= limit) {
                if (state.exercise && state.scene_current) {
                    if (state.scene_target != NULL && !state.render_blocked) {
                        status = exercise_readback(&state, &info);
                    }
                    printf("X3D exercise · %u pointer captures · %u key events consumed · %u viewpoint changes · "
                        "framebuffer checksum %016" PRIx64 "\n", state.exercise_pointer_captures,
                        state.exercise_key_events, state.exercise_viewpoints, state.exercise_pixels);
                }
                break;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = paced || (finite_render && !info.minimized && !state.redraw) ? sulfur_event_loop_poll(loop) :
                loading || playing || state.inline_load != NULL || state.redraw || state.animated || state.movement != 0 ?
                    sulfur_event_loop_wait_timeout(loop, 16666667) :
                sulfur_event_loop_wait(loop);
        }
        const double service_until = navigation_now()+.012;
        size_t pending = 0;
        do {
            do {
                STEP(sulfur_event_loop_dispatch(loop, 0, NULL));
                STEP(sulfur_event_pending(events, &pending, NULL));
            } while (status == SULFUR_STATUS_SUCCESS && pending != 0);
            if (status != SULFUR_STATUS_SUCCESS || !state.script_initializing ||
                navigation_now() >= service_until) break;
            status = sulfur_event_loop_wait_timeout(loop,1000000);
        } while (status == SULFUR_STATUS_SUCCESS);
        STEP(sulfur_ui_last_error(state.ui));
        STEP(state.sensor_status);
        poll_scene_load(&state);
        if (state.load == NULL && !state.scene_current && state.runtime != NULL) {
            STEP(release_scene(&state));
            if (status == SULFUR_STATUS_SUCCESS) {
                free(state.shown_load);
                state.shown_load = NULL;
            }
        }
        STEP(poll_inline_load(&state));
        poll_runtime_diagnostics(&state);
    }
#undef STEP
    if (state.load != NULL) {
        atomic_store_explicit(&state.load->cancelled, true, memory_order_relaxed);
        pthread_join(state.load->thread, NULL);
        x3d_remote_close(&state.load->remote);
        free(state.load);
    }
    if (state.runtime != NULL) {
        sulfur_x3d_runtime_shutdown_scripts(state.runtime);
        const double deadline = navigation_now()+.6;
        while (sulfur_x3d_runtime_scripts_pending(state.runtime) && navigation_now() < deadline) {
            const sulfur_status stepped = sulfur_scene_document_runtime_step(state.document_runtime,sensor_now(&state),viewport_aspect(&state));
            if (stepped != SULFUR_STATUS_SUCCESS) break;
            (void)nanosleep(&(const struct timespec){.tv_nsec = 1000000},NULL);
        }
    }
    const sulfur_status release = release_scene(&state);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = release;
    }
    close_audio(&state);
#ifndef _WIN32
    if (state.browser > 0) (void)waitpid(state.browser,NULL,0);
#endif
    sulfur_ui_context_destroy(state.ui);
    sulfur_visual_destroy(state.arrows[0]);
    sulfur_visual_destroy(state.arrows[1]);
    sulfur_window_destroy(state.window);
    sulfur_window_context_destroy(windows);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    free(state.shown_load);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "X3D gallery: %s\n", sulfur_status_string(status));
    }
    if (status == SULFUR_STATUS_SUCCESS && limit != 0 && (state.error || state.render_blocked)) {
        fprintf(stderr, "X3D gallery: %s\n", state.status);
        return 1;
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
