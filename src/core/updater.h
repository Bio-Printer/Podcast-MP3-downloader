// One-click update of Podcast MP3 Downloader itself (helper + extension
// files) and of the bundled tools (yt-dlp, deno, ffmpeg).
//
// The update runs in its own background process ("podcastmp3-host
// update-tools") and writes its progress to update-status.json in the data
// folder, which the extension polls. Program files that are in use are
// renamed out of the way (Windows allows renaming a running .exe) and the new
// ones put in their place; the leftovers are removed on the next update.
#pragma once

#include "util.h"

#include <functional>
#include <string>

namespace pmp3 {

// Where the latest release of Podcast MP3 Downloader is described
// (latest.json on the repository's "update" branch). PMP3_UPDATE_URL overrides.
std::string appUpdateManifestUrl();

// Compares dotted version numbers ("0.1.20", "v2.5.6", "2026.10.22.1"):
// negative if a < b, 0 if equal, positive if a > b. Non-digits end a part.
int compareVersions(const std::string& a, const std::string& b);

// "N-121234-gabcdef0123-20261101" -> 20261101; 0 if there is no date.
int ffmpegBuildDate(const std::string& ffmpegVersion);
// "Fri, 27 Nov 2026 14:15:04 GMT" -> 20261127; 0 if unreadable.
int httpDateToYmd(const std::string& httpDate);
// Days from one yyyymmdd date to another (b - a).
int daysBetween(int ymdA, int ymdB);
// The "Last-Modified" of the final response in "curl -sIL" output.
std::string lastModifiedHeader(const std::string& headers);

// Decides, from latest.json, whether a newer app release exists.
// Fills version/build/file/size; returns false (with why) if the JSON is unusable.
struct AppRelease {
    std::string version, build, versionFull, file;
    long long size = 0;
};
bool parseAppRelease(const std::string& json, const std::string& platform, AppRelease& out, std::string& why);
bool appReleaseIsNewer(const AppRelease& r, const std::string& myVersion, const std::string& myBuild);

fs::path updateStatusFile();
// The current or last update, as JSON for the extension:
// {state: "idle"|"running"|"done"|"failed", step, lines[], appUpdated, newVersion, ...}
std::string updateStatusJson();
// Starts the update in a background process. false if one is already running.
bool startUpdateProcess(std::string& err);
// Runs the whole update in this process; onLine gets each progress line.
// Returns 0 if everything went fine.
int runUpdate(const std::function<void(const std::string&)>& onLine = nullptr);

}  // namespace pmp3
