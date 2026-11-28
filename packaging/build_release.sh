#!/bin/bash
# Builds a complete Windows release on Linux, as ONE zip:
#   dist/PodcastMP3-v<version>-win64.zip
# Its files sit at the top level (no wrapper folder), so extracting it into the
# install folder (e.g. C:\Tmp\PodcastMP3) updates everything in place. The
# full source tree of the build is inside it in source\.
#
# Needs: cmake, x86_64-w64-mingw32-g++-posix (apt: g++-mingw-w64-x86-64-posix),
#        python3, zip, git; wine is optional (runs the unit tests on Windows code;
#        PMP3_SKIP_WINE=1 skips it, e.g. where wine is broken).
#   BUILD_ID=20261018-1500 packaging/build_release.sh
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

full="$(python3 scripts/set_version.py ${BUILD_ID:+--build "$BUILD_ID"})"
version="$(cat VERSION)"
echo "== Building Podcast MP3 Downloader $full"

packaging/fetch_tools.sh >/dev/null

cmake -S . -B build/win -DCMAKE_TOOLCHAIN_FILE=packaging/mingw-toolchain.cmake -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build/win -j"$(nproc)"
x86_64-w64-mingw32-strip build/win/PodcastMP3.exe build/win/podcastmp3-host.exe

if [ "${PMP3_SKIP_WINE:-0}" != 1 ] && command -v wine >/dev/null; then
  echo "== Unit tests (Windows build, under wine)"
  LANG=C.UTF-8 WINEDEBUG=-all wine build/win/pmp3tests.exe
fi

stage="dist/stage"
rm -rf "$stage" && mkdir -p "$stage/tools" "$stage/licenses" "$stage/source"
cp build/win/PodcastMP3.exe build/win/podcastmp3-host.exe "$stage/"
cp packaging/thirdparty/ffmpeg.exe packaging/thirdparty/deno.exe "$stage/tools/"
cp -r packaging/thirdparty/yt-dlp "$stage/tools/yt-dlp"
cp -r extension "$stage/extension"
cp packaging/thirdparty/ffmpeg-LICENSE.txt "$stage/licenses/ffmpeg-LICENSE.txt"
cp packaging/thirdparty/yt-dlp-LICENSE.txt "$stage/licenses/yt-dlp-LICENSE.txt"
cp packaging/thirdparty/deno-LICENSE.txt "$stage/licenses/deno-LICENSE.txt"
cp third_party/nlohmann/LICENSE.MIT "$stage/licenses/nlohmann-json-LICENSE.txt"
cp LICENSE "$stage/licenses/PodcastMP3-LICENSE.txt"

ytv="$(LANG=C.UTF-8 WINEDEBUG=-all wine packaging/thirdparty/yt-dlp/yt-dlp.exe --version 2>/dev/null | tr -d '\r' || echo unknown)"
ffv="$(LANG=C.UTF-8 WINEDEBUG=-all wine packaging/thirdparty/ffmpeg.exe -hide_banner -version 2>/dev/null | head -1 | tr -d '\r' || echo unknown)"
{
  echo "Podcast MP3 Downloader $full"
  echo "Source: https://github.com/Bio-Printer/Podcast-MP3-downloader (tag v$version)"
  echo "Bundled yt-dlp: $ytv"
  echo "Bundled ffmpeg: $ffv"
  echo "Bundled deno:   $(LANG=C.UTF-8 WINEDEBUG=-all wine packaging/thirdparty/deno.exe --version 2>/dev/null | head -1 | tr -d '\r' || echo unknown)"
} | sed 's/$/\r/' > "$stage/VERSION.txt"
sed 's/$/\r/' packaging/README-install.txt > "$stage/README.txt"
sed 's/$/\r/' CHANGELOG.md > "$stage/CHANGELOG.txt"

# The full source tree of this build goes inside the same ZIP, in "source\"
# (a fixed name, so unzipping a newer release over the old one replaces it).
git ls-files -z --cached --others --exclude-standard | xargs -0 -I{} cp --parents {} "$stage/source/"

mkdir -p dist
zipname="dist/PodcastMP3-v$version-win64.zip"
rm -f "$zipname"
(cd "$stage" && zip -q -r -9 "../../$zipname" .)
ls -la "$zipname"

# The same files without the big tools: what the "Update" button downloads
# (from the repository's "update" branch, see packaging/publish_update.sh).
appzip="dist/update/PodcastMP3-app-v$version-win64.zip"
rm -rf dist/update && mkdir -p dist/update
(cd "$stage" && zip -q -r -9 "../../$appzip" . -x 'tools/*')
build="$(sed -n 's/.*#define PMP3_BUILD "\(.*\)".*/\1/p' src/core/version.h)"
python3 - "$version" "$build" "$appzip" > dist/update/latest.json <<'PY'
import json, os, sys
version, build, path = sys.argv[1:4]
print(json.dumps({"version": version, "build": build, "versionFull": f"{version} (build {build})",
                  "win64": {"file": os.path.basename(path), "size": os.path.getsize(path)}}, indent=2))
PY
ls -la "$appzip"
cat "$stage/VERSION.txt"
