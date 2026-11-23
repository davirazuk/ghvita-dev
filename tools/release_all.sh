#!/bin/sh
# Publish GH Vita for every device. Needs the GitHub CLI logged in with write access to the repository.
# The Release job builds and publishes the Vita VPK, then starts the Android, Windows and Linux jobs itself (both from
# their workflows' "Run workflow" buttons and from a push carrying [release] [apk] [pc] [linux]); this waits for all
# four and checks the release carries every build.
#
#   tools/release_all.sh                 # release main
#   GHV_REF=my-branch tools/release_all.sh
set -eu

repo=${GHV_REPO:-davirazuk/ghvita}
ref=${GHV_REF:-main}

gh auth status >/dev/null 2>&1 || { echo "Log in first: gh auth login" >&2; exit 1; }

echo "Starting the Release workflow on $repo@$ref ..."
gh workflow run release.yml --repo "$repo" --ref "$ref"

# GitHub can take a few seconds to list a freshly queued run.
sleep 5
run=$(gh run list --repo "$repo" --workflow release.yml --limit 1 --json databaseId -q '.[0].databaseId')
[ -n "$run" ] || { echo "The Release run didn't appear; check Actions." >&2; exit 1; }
echo "Release run $run: https://github.com/$repo/actions/runs/$run"
gh run watch "$run" --repo "$repo" --exit-status

# Release.yml starts these itself at its end; wait for the runs it started.
for w in android windows linux; do
    id=$(gh run list --repo "$repo" --workflow "$w.yml" --limit 1 --json databaseId -q '.[0].databaseId' || true)
    if [ -n "$id" ]; then
        echo "Waiting for $w run $id ..."
        gh run watch "$id" --repo "$repo" --exit-status || echo "::warning::$w run $id failed; check its log" >&2
    else
        echo "::warning::no $w run found; start it with: gh workflow run $w.yml --repo $repo --ref $ref" >&2
    fi
done

tag=$(gh release view --repo "$repo" --json tagName -q .tagName)
echo "Assets on $tag:"
gh release view "$tag" --repo "$repo" --json assets -q '.assets[].name' | sort
for a in GHVita.vpk GHVita-android.apk GHVita-windows.zip GHVita-x86_64.AppImage; do
    gh release view "$tag" --repo "$repo" --json assets -q '.assets[].name' | grep -qx "$a" ||
        echo "::warning::MISSING $a on $tag" >&2
done
