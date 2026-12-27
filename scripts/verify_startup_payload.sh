#!/usr/bin/env bash
# make_pipeline_seed.py has checked the build fingerprint. Prove that the zip
# set delivers those exact bytes once, even if the part boundaries changed.
set -euo pipefail
engine=${1:?staged engine required}
parts=${2:?release directory required}
seed=shaders/vulkan/pipeline_recipes.seed
files=(mc2.exe shaders/vulkan/SPV-MANIFEST.txt "$seed" precooked.mc2pc)
declare -A found=()
for part in "$parts"/mc2-base-pt*.zip; do
    names=$(unzip -Z1 "$part")
    while IFS= read -r name; do
        case "${name,,}" in
            mc2.exe|shaders/vulkan/spv-manifest.txt|shaders/vulkan/pipeline_recipes.seed|precooked.mc2pc)
                if [[ -n ${found[${name,,}]:-} ]]; then
                    echo "[startup] duplicate $name in $part" >&2
                    exit 1
                fi
                found[${name,,}]=$part ;;
        esac
    done <<< "$names"
done
for name in "${files[@]}"; do
    part=${found[${name,,}]:-}
    if [[ ( $name == "$seed" && ${MC2_RELEASE_NO_SEED:-0} == 1 ) ||
          ( $name == precooked.mc2pc && ${MC2_RELEASE_NO_PRECOOK:-0} == 1 ) ]]; then
        if [[ -n $part ]]; then echo "[startup] unexpected $name in $part" >&2; exit 1; fi
        continue
    fi
    if [[ -z $part || ! -s $engine/$name ]] || ! unzip -p "$part" "$name" | cmp -s - "$engine/$name"; then
        echo "[startup] missing or changed $name in base parts" >&2
        exit 1
    fi
    echo "[startup] verified ${part##*/} $(sha256sum < "$engine/$name" | cut -d' ' -f1) $name"
done
