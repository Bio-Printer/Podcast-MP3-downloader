#!/bin/bash
# Publishes dist/update/ (made by build_release.sh) on the repository's
# "update" branch, where the popup's "Update" button looks for new versions:
#   https://raw.githubusercontent.com/Bio-Printer/Podcast-MP3-downloader/update/latest.json
# The branch holds only the newest release (one commit, replaced each time),
# so old packages do not pile up in the repository.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
[ -f dist/update/latest.json ] || { echo "run packaging/build_release.sh first" >&2; exit 1; }
version="$(python3 -c 'import json;print(json.load(open("dist/update/latest.json"))["versionFull"])')"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
git init -q "$work"
cp dist/update/* "$work/"
cat > "$work/README.md" <<MD
# Podcast MP3 Downloader - update channel

Read by the **Update** button in the extension's popup. Holds only the newest
release ($version) without the bundled tools (those update from their own
sites). The source is on the main branch.
MD
git -C "$work" add -A
git -C "$work" -c user.name="$(git config user.name)" -c user.email="$(git config user.email)" \
  commit -q -m "Update channel: $version" \
  -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_013pySkjPZdGTbHAD79XsGFt"
git -C "$work" push -q -f "$(git remote get-url origin)" HEAD:refs/heads/update
echo "published $version on branch 'update'"
