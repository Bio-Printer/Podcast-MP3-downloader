// podcastmp3-host: command line tool and Edge native-messaging helper.
//
//   podcastmp3-host download <url> [--speed 1.5] [--speed2 1.25] [--speed3 1.75] [--bitrate 192] [--volume 1.25] [--balance 0.5] [--channel-debug] [--format mp3|mp4] [--out DIR] [--engine rubberband|atempo]
//   podcastmp3-host info <url>
//   podcastmp3-host register | unregister
//   podcastmp3-host --version
//
// When Edge starts it, the first argument is "chrome-extension://<id>/" and
// it speaks the native messaging protocol on stdin/stdout.

#include "../core/host.h"
#include "../core/job.h"
#include "../core/media.h"
#include "../core/childproc.h"
#include "../core/settings.h"
#include "../core/builder.h"
#include "../core/version.h"
#include "../core/updater.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace pmp3;

static void out(const std::string& s) {
#ifdef _WIN32
    // Print UTF-8 correctly in a Windows console.
    std::wstring w = widen(s);
    DWORD n;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetConsoleMode(h, &n)) {
        WriteConsoleW(h, w.c_str(), (DWORD)w.size(), &n, nullptr);
        return;
    }
#endif
    std::fwrite(s.data(), 1, s.size(), stdout);
    std::fflush(stdout);
}

static void usage() {
    out(std::string(PMP3_PRODUCT_NAME " helper v") + PMP3_VERSION_FULL + " - " PMP3_BUILDER_NAME +
        "\n\n"
        "Usage:\n"
        "  podcastmp3-host download <url> [--speed 1.5] [--speed2 1.25] [--speed3 1.75] [--bitrate 192] [--volume 1.25] [--balance 0.5] [--channel-debug] [--format mp3|mp4] [--out DIR] [--engine rubberband|atempo]\n"
        "      --balance: left/right, 0 = even, 0.5 = right side 1.5x as loud, -1 = left side 2x as loud\n"
        "      --channel-debug: also save [LEFT only] and [RIGHT only] copies and measure each channel\n"
        "  podcastmp3-host info <url>          show what would be downloaded\n"
        "  podcastmp3-host register            connect the helper to Edge/Chrome\n"
        "  podcastmp3-host unregister\n"
        "  podcastmp3-host update-tools        update this program and yt-dlp, deno, ffmpeg\n"
        "  podcastmp3-host --version\n");
}

struct Options {
    std::string url, out, engine, jobId, format;
    double speed = 0, speed2 = 0, speed3 = 0;
    int bitrate = 0;
    double volume = 0;
    double balance = 0;
    bool hasBalance = false;
    bool channelDebug = false;
};

static bool parseOptions(const std::vector<std::string>& a, size_t start, Options& o) {
    for (size_t i = start; i < a.size(); ++i) {
        auto next = [&](std::string& v) {
            if (i + 1 >= a.size()) return false;
            v = a[++i];
            return true;
        };
        std::string v;
        if (a[i] == "--speed" && next(v))
            o.speed = std::atof(v.c_str());
        else if (a[i] == "--speed2" && next(v))
            o.speed2 = std::atof(v.c_str());
        else if (a[i] == "--speed3" && next(v))
            o.speed3 = std::atof(v.c_str());
        else if (a[i] == "--bitrate" && next(v))
            o.bitrate = std::atoi(v.c_str());
        else if (a[i] == "--volume" && next(v))
            o.volume = std::atof(v.c_str());
        else if (a[i] == "--channel-debug")
            o.channelDebug = true;
        else if (a[i] == "--balance" && next(v)) {
            o.balance = std::atof(v.c_str());
            o.hasBalance = true;
        } else if (a[i] == "--out" && next(v))
            o.out = v;
        else if (a[i] == "--engine" && next(v))
            o.engine = v;
        else if (a[i] == "--format" && next(v))
            o.format = v;
        else if (a[i] == "--job" && next(v))
            o.jobId = v;
        else if (a[i] == "--url" && next(v))
            o.url = v;
        else if (!a[i].empty() && a[i][0] != '-' && o.url.empty())
            o.url = a[i];
        else {
            out("Unknown option: " + a[i] + "\n");
            return false;
        }
    }
    return true;
}

static JobRequest makeRequest(const Options& o) {
    Settings s = loadSettings();
    if (o.speed > 0) s.speed = o.speed;
    if (o.bitrate > 0) s.bitrateKbps = o.bitrate;
    if (o.volume > 0) s.volume = o.volume;
    if (o.hasBalance) s.balance = o.balance;
    s.channelDebug = o.channelDebug;  // only when asked for on the command line
    if (!o.out.empty()) s.outputDir = o.out;
    if (!o.engine.empty()) s.tempoEngine = o.engine;
    normalizeSettings(s);
    JobRequest r = requestFromSettings(s, o.url);
    if (!o.jobId.empty()) r.id = o.jobId;
    if (!o.format.empty()) r.format = normalizeFormat(o.format);
    for (double extra : {o.speed2, o.speed3}) {
        if (extra <= 0) continue;
        Settings more = s;
        more.speed = extra;
        normalizeSettings(more);
        if (more.speed == s.speed || more.speed == r.speed2) continue;
        (r.speed2 > 0 ? r.speed3 : r.speed2) = more.speed;
    }
    return r;
}

static int cmdDownload(const Options& o, bool quiet) {
    JobRequest r = makeRequest(o);
    r.source = quiet ? "extension" : "cli";
    std::string lastMsg;
    JobRunner runner(
        r,
        [&](const JobStatus& s) {
            if (quiet) return;
            std::string m = "[" + std::to_string((int)s.percent) + "%] " + s.message;
            if (m != lastMsg) out("\r" + m + std::string(m.size() < lastMsg.size() ? lastMsg.size() - m.size() : 0, ' '));
            lastMsg = m;
        },
        nullptr);
    JobStatus st = runner.run();
    removeJobHandover(r.id);  // (no Retry button here)
    if (!quiet) {
        out("\n");
        if (st.state == JobState::Done)
            out("Saved: " + st.output + (st.speed2 > 0 ? " (" + st.message + ")" : std::string()) + "\n");
        else
            out("Failed: " + st.error + "\n");
    }
    return st.state == JobState::Done ? 0 : 1;
}

static int cmdInfo(const Options& o) {
    std::string json, err;
    std::vector<std::string> args = {ytDlpPath(), "--ignore-config", "--no-playlist", "--playlist-items", "1", "-J",
                                     o.url};
    if (!denoPath().empty()) args.insert(args.begin() + 1, {"--js-runtimes", "deno:" + denoPath()});
    int code = runCapture(args, json, err);
    if (code != 0) {
        out("yt-dlp failed:\n" + err + "\n");
        return 1;
    }
    VideoInfo info;
    std::string perr;
    if (!parseVideoInfo(json, info, perr)) {
        out(perr + "\n");
        return 1;
    }
    out("Title:     " + info.title + "\nChannel:   " + info.channel + "\nDate:      " + prettyDate(info.uploadDate) +
        "\nDuration:  " + formatDuration(info.duration) + "\nPage:      " + info.webpageUrl +
        "\nThumbnail: " + info.thumbnail + "\nFormats:\n");
    int chosen = chooseFormat(info);
    for (int i = 0; i < (int)info.formats.size(); ++i) {
        const auto& f = info.formats[(size_t)i];
        char line[512];
        std::snprintf(line, sizeof(line), "  %s %-22s %-5s %-10s a=%-10s v=%-14s abr=%-6.0f h=%-5d\n",
                      i == chosen ? "=>" : "  ", f.id.c_str(), f.ext.c_str(), f.protocol.c_str(),
                      f.acodec.c_str(), f.vcodec.c_str(), f.abr, f.height);
        out(line);
    }
    Settings s = loadSettings();
    out("File name: " + buildFileName(s.fileNameTemplate, info, s.speed) + ".mp3\n");
    return 0;
}

static int realMain(const std::vector<std::string>& a) {
    if (a.size() >= 2 && startsWith(a[1], "chrome-extension://")) return runNativeHost();
    if (a.size() < 2 || a[1] == "--help" || a[1] == "-h" || a[1] == "help") {
        usage();
        return a.size() < 2 ? 1 : 0;
    }
    const std::string& cmd = a[1];
    if (cmd == "--version" || cmd == "version") {
        out(std::string(PMP3_PRODUCT_NAME " v") + PMP3_VERSION_FULL + " - " PMP3_BUILDER_NAME "\n");
        out("yt-dlp: " + ytDlpPath() + " " + ytDlpVersion() + "\n");
        out("ffmpeg: " + ffmpegPath() + " " + ffmpegVersion() + "\n");
        out("deno:   " + (denoPath().empty() ? std::string("(not found - YouTube may not work)") : denoPath()) + "\n");
        out("extension on disk: " + extensionVersionOnDisk() + "\n");
        return 0;
    }
    if (cmd == "register" || cmd == "unregister") {
        std::string report;
        bool ok = cmd == "register" ? registerNativeHost(report) : unregisterNativeHost(report);
        out(report + "\n");
        return ok ? 0 : 1;
    }
    if (cmd == "update-tools" || cmd == "update-ytdlp") {
        return runUpdate([](const std::string& line) { out(line + "\n"); });
    }
    if (cmd == "native-host") return runNativeHost();
    Options o;
    if (!parseOptions(a, 2, o)) return 2;
    if (cmd == "download" || cmd == "run-job") {
        if (o.url.empty()) {
            usage();
            return 2;
        }
        return cmdDownload(o, cmd == "run-job");
    }
    if (cmd == "info" && !o.url.empty()) return cmdInfo(o);
    usage();
    return 2;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    // Edge's clicks reach the jobs through this helper; it answers at
    // above-normal priority while the downloads (its tools) run at idle.
    pmp3::raiseOwnPriority();
    std::vector<std::string> a;
    for (int i = 0; i < argc; ++i) a.push_back(narrow(argv[i]));
    return realMain(a);
}
#else
int main(int argc, char** argv) {
    std::vector<std::string> a(argv, argv + argc);
    return realMain(a);
}
#endif
