#include "updater.h"

#include "childproc.h"
#include "job.h"
#include "nlohmann/json.hpp"
#include "settings.h"
#include "host.h"
#include "version.h"
#include "builder.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace pmp3 {

using json = nlohmann::json;

static const char* kOldSuffix = ".pmp3old";  // files moved out of the way; removed next time

#ifdef _WIN32
static const char* kPlatform = "win64";
static const char* kExe = ".exe";
#else
static const char* kPlatform = "linux-x64";
static const char* kExe = "";
#endif

std::string appUpdateManifestUrl() {
    const char* env = std::getenv("PMP3_UPDATE_URL");
    if (env && *env) return env;
    return "https://raw.githubusercontent.com/Bio-Printer/Podcast-MP3-downloader/update/latest.json";
}

// ---- small pure helpers (unit tested) --------------------------------------

int compareVersions(const std::string& a, const std::string& b) {
    auto parts = [](const std::string& s) {
        std::vector<long long> v;
        size_t i = 0;
        while (i < s.size() && !isdigit((unsigned char)s[i])) ++i;  // "v2.5.6"
        while (i < s.size()) {
            if (!isdigit((unsigned char)s[i])) break;
            long long n = 0;
            while (i < s.size() && isdigit((unsigned char)s[i])) n = n * 10 + (s[i++] - '0');
            v.push_back(n);
            if (i < s.size() && s[i] == '.') ++i;
            else break;
        }
        return v;
    };
    std::vector<long long> x = parts(a), y = parts(b);
    for (size_t i = 0; i < std::max(x.size(), y.size()); ++i) {
        long long p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

int ffmpegBuildDate(const std::string& v) {
    std::string t = trim(v);
    if (t.size() < 8) return 0;
    std::string d = t.substr(t.size() - 8);
    for (char c : d)
        if (!isdigit((unsigned char)c)) return 0;
    if (t.size() > 8 && t[t.size() - 9] != '-') return 0;
    int n = std::atoi(d.c_str());
    return n > 20000101 ? n : 0;
}

int httpDateToYmd(const std::string& s) {
    static const char* months[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                   "jul", "aug", "sep", "oct", "nov", "dec"};
    int day = 0, year = 0;
    char mon[4] = {0};
    std::string t = trim(s);
    size_t comma = t.find(',');
    if (comma != std::string::npos) t = t.substr(comma + 1);
    if (std::sscanf(t.c_str(), " %d %3s %d", &day, mon, &year) != 3) return 0;
    std::string m = toLower(mon);
    for (int i = 0; i < 12; ++i)
        if (m == months[i]) return year * 10000 + (i + 1) * 100 + day;
    return 0;
}

static long long daysFromCivil(int ymd) {
    // Howard Hinnant's days_from_civil.
    long long y = ymd / 10000, m = (ymd / 100) % 100, d = ymd % 100;
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int daysBetween(int a, int b) { return (int)(daysFromCivil(b) - daysFromCivil(a)); }

std::string lastModifiedHeader(const std::string& headers) {
    std::string found;
    size_t pos = 0;
    while (pos < headers.size()) {
        size_t nl = headers.find('\n', pos);
        std::string line = headers.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? headers.size() : nl + 1;
        if (startsWith(line, "HTTP/")) found.clear();  // a new response (after a redirect)
        if (startsWith(toLower(line), "last-modified:")) found = trim(line.substr(14));
    }
    return found;
}

bool parseAppRelease(const std::string& text, const std::string& platform, AppRelease& r, std::string& why) {
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) {
        why = "the release information is not readable";
        return false;
    }
    r.version = j.value("version", "");
    r.build = j.value("build", "");
    r.versionFull = j.value("versionFull", r.version);
    if (!j.contains(platform) || !j[platform].is_object()) {
        why = "no release for this computer type (" + platform + ")";
        return false;
    }
    r.file = j[platform].value("file", "");
    r.size = j[platform].value("size", 0LL);
    if (r.version.empty() || r.file.empty() || r.file.find_first_of("/\\") != std::string::npos ||
        r.file.find("..") != std::string::npos) {
        why = "the release information is incomplete";
        return false;
    }
    return true;
}

bool appReleaseIsNewer(const AppRelease& r, const std::string& myVersion, const std::string& myBuild) {
    int c = compareVersions(r.version, myVersion);
    if (c != 0) return c > 0;
    return !r.build.empty() && r.build > myBuild;  // builds are yyyymmdd-hhmm
}

// ---- status file ------------------------------------------------------------

fs::path updateStatusFile() { return dataDir() / "update-status.json"; }

namespace {

struct Status {
    std::string state = "running", step;
    std::vector<std::string> lines;
    bool appUpdated = false, anyError = false;
    std::string newVersion, oldVersion = PMP3_VERSION_FULL;
    long long started = nowEpochSeconds();
    std::function<void(const std::string&)> onLine;

    void save() {
        json j = {{"state", state},       {"step", step},           {"lines", lines},
                  {"appUpdated", appUpdated}, {"newVersion", newVersion}, {"oldVersion", oldVersion},
                  {"started", started},   {"updated", nowEpochSeconds()}};
        writeTextFileAtomic(updateStatusFile(), j.dump());
    }
    void setStep(const std::string& s) {
        step = s;
        save();
    }
    void line(const std::string& s, bool error = false) {
        if (error) anyError = true;
        lines.push_back(s);
        if (onLine) onLine(s);
        save();
    }
};

std::string systemTool(const char* name) {
#ifdef _WIN32
    // Windows 10/11 ship curl.exe and tar.exe (bsdtar, reads ZIP files) in
    // System32; use those, not some other curl/tar that is on the PATH.
    wchar_t buf[MAX_PATH];
    UINT n = GetSystemDirectoryW(buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        fs::path p = fs::path(std::wstring(buf, n)) / (widen(name) + L".exe");
        std::error_code ec;
        if (fs::exists(p, ec)) return pathToUtf8(p);
    }
    return std::string(name) + ".exe";
#else
    if (std::strcmp(name, "tar") == 0) return "bsdtar";  // GNU tar cannot read ZIP files
    return name;
#endif
}

std::string userAgent() { return std::string("PodcastMP3/") + PMP3_VERSION; }

std::string firstErrorLine(const std::string& out, const std::string& err, int code) {
    std::string t = trim(err.empty() ? out : err);
    t = t.substr(0, t.find('\n'));
    if (t.empty()) t = "error " + std::to_string(code);
    return t;
}

bool httpText(const std::string& url, std::string& text, std::string& why) {
    std::string err;
    int code = runCapture({systemTool("curl"), "-fsSL", "--connect-timeout", "20", "--max-time", "60", "-A",
                           userAgent(), url},
                          text, err);
    if (code != 0) why = firstErrorLine("", err, code);
    return code == 0;
}

[[maybe_unused]] bool httpHeaders(const std::string& url, std::string& text, std::string& why) {
    std::string err;
    int code = runCapture({systemTool("curl"), "-fsSIL", "--connect-timeout", "20", "--max-time", "60", "-A",
                           userAgent(), url},
                          text, err);
    if (code != 0) why = firstErrorLine("", err, code);
    return code == 0;
}

bool download(const std::string& url, const fs::path& file, std::string& why) {
    std::string out, err;
    std::error_code ec;
    fs::remove(file, ec);
    int code = runCapture({systemTool("curl"), "-fsSL", "--connect-timeout", "20", "--retry", "2", "-A",
                           userAgent(), "-o", pathToUtf8(file), url},
                          out, err);
    if (code != 0) why = "download failed: " + firstErrorLine(out, err, code);
    return code == 0;
}

bool unzipTo(const fs::path& zip, const fs::path& dir, std::string& why) {
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    std::string out, err;
    int code = runCapture({systemTool("tar"), "-xf", pathToUtf8(zip), "-C", pathToUtf8(dir)}, out, err);
    if (code != 0) why = "could not unpack " + pathToUtf8(zip.filename()) + ": " + firstErrorLine(out, err, code);
    return code == 0;
}

std::string githubLatestTag(const std::string& repo, std::string& why) {
    std::string text;
    if (!httpText("https://api.github.com/repos/" + repo + "/releases/latest", text, why)) return std::string();
    json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("tag_name")) {
        why = "unexpected answer from GitHub";
        return std::string();
    }
    return j.value("tag_name", "");
}

fs::path oldName(const fs::path& p) {
    fs::path o = p;
    o += "." + randomHex(6) + kOldSuffix;
    return o;
}

// Puts src at dst. A dst that is in use (a running .exe) is renamed first.
bool replaceFile(const fs::path& src, const fs::path& dst, std::string& why) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    if (fs::exists(dst, ec)) {
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (!ec) return true;
        fs::path old = oldName(dst);
        fs::rename(dst, old, ec);
        if (ec) {
            why = pathToUtf8(dst.filename()) + " is in use and cannot be replaced (" + ec.message() + ")";
            return false;
        }
    }
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        why = "could not write " + pathToUtf8(dst) + " (" + ec.message() + ")";
        return false;
    }
    return true;
}

// Swaps a whole folder (the yt-dlp folder build) for a new one.
bool replaceDir(const fs::path& newDir, const fs::path& dir, std::string& why) {
    std::error_code ec;
    fs::path old;
    if (fs::exists(dir, ec)) {
        old = oldName(dir);
        fs::rename(dir, old, ec);
        if (ec) {
            why = pathToUtf8(dir.filename()) + " is in use (a download may be running): " + ec.message();
            return false;
        }
    }
    fs::rename(newDir, dir, ec);
    if (ec) {
        why = "could not move the new " + pathToUtf8(dir.filename()) + " into place: " + ec.message();
        if (!old.empty()) fs::rename(old, dir, ec);
        return false;
    }
    if (!old.empty()) fs::remove_all(old, ec);  // may fail if still in use; removed next time
    return true;
}

void removeLeftovers(const fs::path& root) {
    std::error_code ec;
    std::vector<fs::path> victims;
    for (const fs::path& dir : {root, root / "extension", root / "tools"}) {
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (endsWith(pathToUtf8(it->path().filename()), kOldSuffix)) victims.push_back(it->path());
        ec.clear();
    }
    for (fs::recursive_directory_iterator it(root / "extension", ec), end; !ec && it != end; it.increment(ec))
        if (endsWith(pathToUtf8(it->path().filename()), kOldSuffix)) victims.push_back(it->path());
    for (const auto& v : victims) fs::remove_all(v, ec);
}

std::string urlDir(const std::string& url) {
    size_t q = url.find('?');
    std::string u = url.substr(0, q);
    size_t slash = u.rfind('/');
    return slash == std::string::npos ? u : u.substr(0, slash + 1);
}

// ---- the steps -----------------------------------------------------------------

bool updateApp(Status& st, const fs::path& temp) {
    if (std::strcmp(PMP3_BUILDER_NAME, "Claude build") != 0) {
        // A home-built copy (Visual Studio): never overwrite it with a release.
        st.line("Podcast MP3 Downloader: this is your own build (" PMP3_BUILDER_NAME
                "), so it is left as it is. Pull the new source and rebuild to update it.");
        return true;
    }
    st.setStep("Checking for a new Podcast MP3 Downloader...");
    std::string url = appUpdateManifestUrl(), text, why;
    std::string sep = url.find('?') == std::string::npos ? "?" : "&";
    if (!httpText(url + sep + "t=" + std::to_string(nowEpochSeconds()), text, why)) {
        st.line("Podcast MP3 Downloader: could not check for a new version (" + why + ")", true);
        return false;
    }
    AppRelease r;
    if (!parseAppRelease(text, kPlatform, r, why)) {
        st.line("Podcast MP3 Downloader: " + why, true);
        return false;
    }
    if (!appReleaseIsNewer(r, PMP3_VERSION, PMP3_BUILD)) {
        st.line("Podcast MP3 Downloader is up to date (v" + std::string(PMP3_VERSION_FULL) + ")");
        return true;
    }
    st.setStep("Downloading Podcast MP3 Downloader v" + r.versionFull + "...");
    fs::path zip = temp / "app.zip", dir = temp / "app";
    std::error_code ec;
    if (!download(urlDir(url) + r.file, zip, why)) {
        st.line("Podcast MP3 Downloader: " + why, true);
        return false;
    }
    if (r.size > 0 && (long long)fs::file_size(zip, ec) != r.size) {
        st.line("Podcast MP3 Downloader: the download is incomplete, try again", true);
        return false;
    }
    if (!unzipTo(zip, dir, why)) {
        st.line("Podcast MP3 Downloader: " + why, true);
        return false;
    }
    std::string hostName = std::string("podcastmp3-host") + kExe;
    if (!fs::exists(dir / hostName, ec) || !fs::exists(dir / "extension" / "manifest.json", ec)) {
        st.line("Podcast MP3 Downloader: the downloaded package is not complete", true);
        return false;
    }
    st.setStep("Installing Podcast MP3 Downloader v" + r.versionFull + "...");
    fs::path install = executableDir();
    std::vector<std::string> failed;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        fs::path rel = fs::relative(it->path(), dir, ec);
        if (rel.empty() || *rel.begin() == "tools") continue;  // the tools update separately
        if (!replaceFile(it->path(), install / rel, why)) failed.push_back(why);
    }
    if (!failed.empty()) {
        st.line("Podcast MP3 Downloader: " + failed.front() +
                    (failed.size() > 1 ? " (and " + std::to_string(failed.size() - 1) + " more)" : ""),
                true);
        return false;
    }
    st.appUpdated = true;
    st.newVersion = r.versionFull;
    // Let the new helper re-register itself with Edge (same place, but cheap and safe).
    std::string out, err;
    runCapture({pathToUtf8(install / hostName), "register"}, out, err);
    st.line("Podcast MP3 Downloader updated: v" + std::string(PMP3_VERSION_FULL) + " -> v" + r.versionFull);
    return true;
}

bool updateYtDlpTool(Status& st, const fs::path& temp) {
    fs::path dir = executableDir() / "tools" / "yt-dlp";
    std::error_code ec;
    if (!fs::exists(dir / (std::string("yt-dlp") + kExe), ec)) return true;  // not bundled
    st.setStep("Checking yt-dlp...");
    std::string local = ytDlpVersion(), why;
    std::string latest = githubLatestTag("yt-dlp/yt-dlp", why);
    if (latest.empty()) {
        // yt-dlp versions are dates; without GitHub's answer, refresh weekly.
        int ymd = std::atoi(replaceAll(local, ".", "").substr(0, 8).c_str());
        std::string today = nowCompactString().substr(0, 8);
        if (ymd > 20000101 && daysBetween(ymd, std::atoi(today.c_str())) < 7) {
            st.line("yt-dlp " + local + " is recent (could not ask GitHub for a newer one: " + why + ")");
            return true;
        }
    } else if (!local.empty() && compareVersions(local, latest) >= 0) {
        st.line("yt-dlp is up to date (" + local + ")");
        return true;
    }
    st.setStep("Downloading yt-dlp " + latest + "...");
#ifdef _WIN32
    const std::string asset = "yt-dlp_win.zip";
#else
    const std::string asset = "yt-dlp_linux.zip";
#endif
    fs::path zip = temp / "yt-dlp.zip", fresh = dir.parent_path() / ("yt-dlp.new" + std::string(kOldSuffix));
    if (!download("https://github.com/yt-dlp/yt-dlp/releases/latest/download/" + asset, zip, why) ||
        !unzipTo(zip, fresh, why)) {
        fs::remove_all(fresh, ec);
        st.line("yt-dlp: " + why, true);
        return false;
    }
    if (!fs::exists(fresh / (std::string("yt-dlp") + kExe), ec)) {
        fs::remove_all(fresh, ec);
        st.line("yt-dlp: the downloaded package is not complete", true);
        return false;
    }
    if (!replaceDir(fresh, dir, why)) {
        fs::remove_all(fresh, ec);
        st.line("yt-dlp: " + why, true);
        return false;
    }
    fs::remove(dataDir() / "yt-dlp-version.json", ec);
    st.line("yt-dlp updated: " + (local.empty() ? std::string("?") : local) + " -> " + ytDlpVersion());
    return true;
}

std::string denoLocalVersion(const fs::path& exe) {
    std::string out, err;
    if (runCapture({pathToUtf8(exe), "--version"}, out, err) != 0) return std::string();
    // "deno 2.5.6 (stable, release, x86_64-pc-windows-msvc)"
    std::string first = trim(out.substr(0, out.find('\n')));
    if (!startsWith(first, "deno ")) return std::string();
    first = first.substr(5);
    return first.substr(0, first.find(' '));
}

bool updateDenoTool(Status& st, const fs::path& temp) {
    fs::path exe = executableDir() / "tools" / (std::string("deno") + kExe);
    std::error_code ec;
    if (!fs::exists(exe, ec)) return true;
    st.setStep("Checking deno...");
    std::string local = denoLocalVersion(exe), latest, why;
    if (httpText("https://dl.deno.land/release-latest.txt", latest, why)) latest = trim(latest);
    if (!startsWith(latest, "v")) latest = githubLatestTag("denoland/deno", why);
    if (!startsWith(latest, "v") || latest.find_first_of("/\\ ") != std::string::npos) {
        st.line("deno: could not check for a newer version (" + why + ")", true);
        return false;
    }
    if (!local.empty() && compareVersions(local, latest) >= 0) {
        st.line("deno is up to date (" + local + ")");
        return true;
    }
    st.setStep("Downloading deno " + latest + "...");
#ifdef _WIN32
    const std::string asset = "deno-x86_64-pc-windows-msvc.zip";
#else
    const std::string asset = "deno-x86_64-unknown-linux-gnu.zip";
#endif
    fs::path zip = temp / "deno.zip", dir = temp / "deno";
    if (!download("https://github.com/denoland/deno/releases/download/" + latest + "/" + asset, zip, why) ||
        !unzipTo(zip, dir, why) || !replaceFile(dir / (std::string("deno") + kExe), exe, why)) {
        st.line("deno: " + why, true);
        return false;
    }
    st.line("deno updated: " + (local.empty() ? std::string("?") : local) + " -> " + denoLocalVersion(exe));
    return true;
}

bool updateFfmpegTool(Status& st, const fs::path& temp) {
    fs::path exe = executableDir() / "tools" / (std::string("ffmpeg") + kExe);
    std::error_code ec;
    if (!fs::exists(exe, ec)) return true;
#ifndef _WIN32
    (void)st;
    (void)temp;
    return true;  // only the Windows build is bundled
#else
    st.setStep("Checking ffmpeg...");
    const std::string url =
        "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip";
    std::string headers, why, local = ffmpegVersion();
    if (!httpHeaders(url, headers, why)) {
        st.line("ffmpeg: could not check for a newer version (" + why + ")", true);
        return false;
    }
    int have = ffmpegBuildDate(local), newest = httpDateToYmd(lastModifiedHeader(headers));
    if (newest == 0) {
        st.line("ffmpeg: could not check for a newer version (no date)", true);
        return false;
    }
    // ffmpeg changes little that matters here and the download is about
    // 200 MB, so only refresh a build that is a month or more behind.
    if (have != 0 && daysBetween(have, newest) < 30) {
        st.line("ffmpeg is up to date (build of " + std::to_string(have) + ")");
        return true;
    }
    st.setStep("Downloading ffmpeg (about 200 MB)...");
    fs::path zip = temp / "ffmpeg.zip", dir = temp / "ffmpeg";
    if (!download(url, zip, why) || !unzipTo(zip, dir, why)) {
        st.line("ffmpeg: " + why, true);
        return false;
    }
    fs::path found;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() == "ffmpeg.exe" && it->path().parent_path().filename() == "bin") found = it->path();
    if (found.empty() || !replaceFile(found, exe, why)) {
        st.line("ffmpeg: " + (found.empty() ? std::string("the downloaded package is not complete") : why), true);
        return false;
    }
    st.line("ffmpeg updated: " + local + " -> " + ffmpegVersion());
    return true;
#endif
}

}  // namespace

// ---- public ---------------------------------------------------------------

std::string updateStatusJson() {
    std::string text;
    json j = json::object();
    if (readTextFile(updateStatusFile(), text)) j = json::parse(text, nullptr, false);
    if (!j.is_object()) j = json::object();
    if (!j.contains("state")) j["state"] = "idle";
    // A process that died mid-way stops touching the file.
    if (j.value("state", "") == "running" && nowEpochSeconds() - j.value("updated", 0LL) > 15 * 60) {
        j["state"] = "failed";
        j["step"] = "The update stopped unexpectedly. Press Update to try again.";
    }
    return j.dump();
}

bool startUpdateProcess(std::string& err) {
    json cur = json::parse(updateStatusJson(), nullptr, false);
    if (cur.value("state", "") == "running") return true;  // already on its way
    Status st;
    st.step = "Starting...";
    st.save();
    fs::path host = executableDir() / (std::string("podcastmp3-host") + kExe);
    if (!spawnDetached({pathToUtf8(host), "update-tools"}, err, true)) {
        st.state = "failed";
        st.step = "Could not start the update: " + err;
        st.save();
        return false;
    }
    return true;
}

int runUpdate(const std::function<void(const std::string&)>& onLine) {
    static std::mutex m;  // one update at a time inside the desktop app
    std::unique_lock<std::mutex> lock(m, std::try_to_lock);
    if (!lock.owns_lock()) return 1;
    Status st;
    st.onLine = onLine;
    st.setStep("Starting...");
    fs::path install = executableDir();
    removeLeftovers(install);
    for (const auto& j : listRecentJobs(20)) {
        if (!jobStateFinal(j.state) && nowEpochSeconds() - j.updatedEpoch < 10 * 60) {
            st.line("A download is running. Wait until it has finished, then press Update again.", true);
            st.state = "failed";
            st.setStep("Not updated: a download is running.");
            return 1;
        }
    }
    fs::path temp = dataDir() / "update-temp";
    std::error_code ec;
    fs::remove_all(temp, ec);
    fs::create_directories(temp, ec);
    updateApp(st, temp);
    updateYtDlpTool(st, temp);
    updateDenoTool(st, temp);
    updateFfmpegTool(st, temp);
    fs::remove_all(temp, ec);
    st.state = st.anyError ? "failed" : "done";
    st.setStep(st.anyError ? "Finished with problems (see below)."
                           : st.appUpdated ? "Updated to v" + st.newVersion + "." : "Everything is up to date.");
    return st.anyError ? 1 : 0;
}

}  // namespace pmp3
