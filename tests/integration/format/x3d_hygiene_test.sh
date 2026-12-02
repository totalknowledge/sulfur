#!/usr/bin/env bash
set -euo pipefail

source=$(realpath "${BASH_SOURCE[0]}")
if ! repository=$(git -C "$(dirname "$source")" rev-parse --show-toplevel 2>/dev/null); then
    echo 'X3D gallery hygiene check requires a Git checkout.'
    exit 0
fi

cd "$repository"
for directory in examples/graphics/{cameras,elevation_grid,extrusion,geometry2d,nurbs,x3d_fixtures}; do
    [[ -d "$directory" ]] || continue
    while IFS= read -r -d '' path; do
        case "$path" in
            examples/graphics/cameras/SulfurCameraAtmosphere.x3d|examples/graphics/cameras/SulfurTimeSensors.x3d|\
            examples/graphics/elevation_grid/SulfurElevationGrid.x3d|examples/graphics/extrusion/SulfurExtrusion.x3d|\
            examples/graphics/nurbs/SulfurNurbs.x3d) ;;
            *) printf 'Unexpected X3D gallery resource on disk at %s\n' "$path" >&2; exit 1 ;;
        esac
    done < <(find "$directory" \( -type f -o -type l \) -print0)
done

git ls-files -z | (
    while IFS= read -r -d '' path; do
        case "${path,,}" in
            tests/unit/*|tests/integration/*|examples/graphics/cameras/sulfurcameraatmosphere.x3d|\
            examples/graphics/cameras/sulfurtimesensors.x3d|examples/graphics/elevation_grid/sulfurelevationgrid.x3d|\
            examples/graphics/extrusion/sulfurextrusion.x3d|examples/graphics/nurbs/sulfurnurbs.x3d) ;;
            *.x3d|*.x3d[vbjz]|*.x3d[vb]z|*.x3d.json|*.x3d.gz|*.x3d[vbj].gz|*.wrl|*.wrz|*.wrl.gz)
                printf 'Unexpected tracked X3D gallery scene at %s\n' "$path" >&2
                exit 1
                ;;
        esac
    done
)
echo 'X3D gallery hygiene check passed.'
