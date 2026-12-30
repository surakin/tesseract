#!/usr/bin/env bash
# Adds a release to the published Flatpak repo and drops all but the newest ten.
#
#   flatpak-repo-add.sh <published-repo> <repo-holding-the-new-release> [gpg-key-id]
#
# <published-repo> is the flatpak-repo/ directory as checked out from gh-pages,
# and is updated in place; it is created if it doesn't exist. The new release
# is committed on top of the published one, which is what gives users an
# update history to roll back through.
set -euo pipefail

published=$1
new=$2
key=${3:-}
ref=app/io.github.surakin.Tesseract/x86_64/master
keep=10

sign=()
if [ -n "$key" ]; then
    sign=(--gpg-sign="$key")
fi

if [ ! -f "$published/config" ]; then
    ostree init --mode=archive-z2 --repo="$published"
fi
# git drops empty directories, and ostree needs these to open the repo.
mkdir -p "$published"/{objects,tmp,extensions,state,refs/heads,refs/remotes,refs/mirrors}

flatpak build-commit-from --src-repo="$new" "${sign[@]}" "$published" "$ref"
# The depth counts the parents kept besides the newest commit.
flatpak build-update-repo --generate-static-deltas --prune --prune-depth=$((keep - 1)) \
    "${sign[@]}" "$published"

ostree refs --repo="$published" | grep -qx "$ref"
test -f "$published/summary"
if [ -n "$key" ]; then
    test -f "$published/summary.sig"
fi
