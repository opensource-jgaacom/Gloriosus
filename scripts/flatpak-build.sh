#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

build_dir="$PWD/build/flatpak"
app_id=eu.lastviking.Gloriosus
bundle="${1:-$build_dir/$app_id.flatpak}"
repo="$build_dir/repo"
state_dir="$build_dir/state"
manifest="$PWD/$app_id.yml"
arch="$(flatpak --default-arch)"

mkdir -p "$build_dir" "$(dirname -- "$bundle")"
branch="$(cd -- "$build_dir" && flatpak-builder --show-manifest "$manifest" |
    jq -er '."default-branch" | select(type == "string" and length > 0)')"
ref="app/$app_id/$arch/$branch"

# A successful build exports the current checkout even when its modules are
# cached. Keep older refs in the repo and bundle only the manifest's branch.
flatpak-builder --user --arch="$arch" --default-branch="$branch" \
    --force-clean --disable-rofiles-fuse --state-dir="$state_dir" --repo="$repo" \
    "$build_dir/app" "$manifest"

# Validate the bundle's embedded ref in a clean repository before publishing it.
staging="$(mktemp -d -- "$(dirname -- "$bundle")/.gloriosus-bundle.XXXXXX")"
trap 'rm -r -- "$staging"' EXIT
flatpak build-bundle --arch="$arch" --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
    "$repo" "$staging/app.flatpak" "$app_id" "$branch"
ostree --repo="$staging/repo" init --mode=archive
flatpak build-import-bundle "$staging/repo" "$staging/app.flatpak"
actual_ref="$(ostree --repo="$staging/repo" refs)"
if [[ "$actual_ref" != "$ref" ]]; then
    printf 'Expected Flatpak ref %s, got %s\n' "$ref" "$actual_ref" >&2
    exit 1
fi

mv -T -- "$staging/app.flatpak" "$bundle"
printf 'Verified Flatpak ref %s\n' "$ref" >&2
printf '%s\n' "$bundle"
