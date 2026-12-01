#!/usr/bin/env bash
set -euo pipefail

source=$(realpath "${BASH_SOURCE[0]}")
if ! repository=$(git -C "$(dirname "$source")" rev-parse --show-toplevel 2>/dev/null); then
    echo 'X3D Git-index hygiene check requires a Git checkout.'
    exit 0
fi

if [[ -e "$repository/examples/graphics/x3d_fixtures" ]]; then
    echo 'Bundled X3D fixture directory exists.' >&2
    exit 1
fi

git -C "$repository" ls-files -z | (
    invalid=0
    while IFS= read -r -d '' path; do
        case "${path,,}" in
            x3d_fixtures/*|*/x3d_fixtures/*|*.x3d|*.x3d[vbjz]|*.x3d[vb]z|*.x3d.json|*.x3d.gz|*.x3d[vbj].gz|*.wrl|*.wrz|*.wrl.gz)
                printf 'Bundled scene or fixture is tracked at %s\n' "$path" >&2
                invalid=1
                ;;
        esac
    done
    exit "$invalid"
)
echo 'X3D Git-index hygiene check passed.'
