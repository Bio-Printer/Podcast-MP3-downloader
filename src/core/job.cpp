#include "job.h"

#include "nlohmann/json.hpp"
#include "childproc.h"
#include "builder.h"
#include "version.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <thread>

namespace pmp3 {

using json = nlohmann::json;

const char* jobStateName(JobState s) {
    switch (s) {
        case JobState::Queued: return "queued";
        case JobState::Probing: return "probing";
        case JobState::Downloading: return "downloading";
        case JobState::Converting: return "converting";
        case JobState::Done: return "done";
        case JobState::Failed: return "failed";
        case JobState::Cancelled: return "cancelled";
    }
    return "unknown";
}

bool jobStateFinal(JobState s) {
    return s == JobState::Done || s == JobState::Failed || s == JobState::Cancelled;
}

static JobState stateFromName(const std::string& n) {
    for (int i = 0; i <= (int)JobState::Cancelled; ++i)
        if (n == jobStateName((JobState)i)) return (JobState)i;
    return JobState::Failed;
}

std::string jobStatusToJson(const JobStatus& s) {
    json j = {{"id", s.id},
              {"url", s.url},
              {"state", jobStateName(s.state)},
              {"percent", std::round(s.percent * 10) / 10},
              {"message", s.message},
              {"title", s.title},
              {"channel", s.channel},
              {"output", s.output},
              {"error", s.error},
              {"speed", s.speed},
              {"speed2", s.speed2},
              {"speed3", s.speed3},
              {"bitrateKbps", s.bitrateKbps},
              {"volume", s.volume},
              {"balance", s.balance},
              {"channelDebug", s.channelDebug},
              {"channelLevels", s.channelLevels},
              {"duration", s.duration},
              {"started", s.started},
              {"finished", s.finished},
              {"updated", s.updatedEpoch},
              {"version", s.version},
              {"route", s.route},
              {"format", s.format}};
    return j.dump(2);
}

bool jobStatusFromJson(const std::string& text, JobStatus& s) {
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return false;
    s.id = j.value("id", "");
    s.url = j.value("url", "");
    s.state = stateFromName(j.value("state", "failed"));
    s.percent = j.value("percent", 0.0);
    s.message = j.value("message", "");
    s.title = j.value("title", "");
    s.channel = j.value("channel", "");
    s.output = j.value("output", "");
    s.error = j.value("error", "");
    s.speed = j.value("speed", 1.5);
    s.speed2 = j.value("speed2", 0.0);
    s.speed3 = j.value("speed3", 0.0);
    s.bitrateKbps = j.value("bitrateKbps", 192);
    s.volume = j.value("volume", 1.0);
    s.balance = j.value("balance", 0.0);
    s.channelDebug = j.value("channelDebug", false);
    s.channelLevels = j.value("channelLevels", "");
    s.duration = j.value("duration", 0.0);
    s.started = j.value("started", "");
    s.finished = j.value("finished", "");
    s.updatedEpoch = j.value("updated", (int64_t)0);
    s.version = j.value("version", "");
    s.route = j.value("route", "");
    s.format = normalizeFormat(j.value("format", "mp3"));
    return !s.id.empty();
}

std::string normalizeFormat(const std::string& f) {
    std::string t = toLower(trim(f));
    return (t == "mp4" || t == "video") ? "mp4" : "mp3";
}

std::string newJobId() { return nowCompactString() + "-" + randomHex(6); }

JobRequest requestFromSettings(const Settings& s, const std::string& url) {
    JobRequest r;
    r.id = newJobId();
    r.url = trim(url);
    r.speed = s.speed;
    r.bitrateKbps = s.bitrateKbps;
    r.volume = s.volume;
    r.balance = s.balance;
    r.channelDebug = s.channelDebug;
    r.outputDir = s.outputDir;
    r.tempoEngine = s.tempoEngine;
    r.fileNameTemplate = s.fileNameTemplate;
    r.maxParallel = s.maxParallel;
    return r;
}

fs::path jobStatusFile(const std::string& id) { return jobsDir() / toPath(id + ".json"); }
fs::path jobCancelFile(const std::string& id) { return jobsDir() / toPath(id + ".cancel"); }
fs::path jobCookieFile(const std::string& id) { return jobsDir() / toPath(id + ".cookies.txt"); }
fs::path jobUserAgentFile(const std::string& id) { return jobsDir() / toPath(id + ".ua"); }
fs::path jobRumbleInfoFile(const std::string& id) { return jobsDir() / toPath(id + ".rumble.json"); }

void removeJobHandover(const std::string& id) {
    std::error_code ec;
    for (const fs::path& f : {jobCookieFile(id), jobUserAgentFile(id), jobRumbleInfoFile(id)}) fs::remove(f, ec);
}

const char* const kNoVideoPageText =
    "This page has no video or audio to download - it looks like a written article. To listen to an article, "
    "use the Report to MP3 extension instead (its button is \"Create MP3 of this page\").";

bool isNoVideoPage(const std::string& toolError) {
    const std::string t = toLower(toolError);
    return t.find("unsupported url") != std::string::npos ||
           (t.find("[generic]") != std::string::npos && t.find("no video formats found") != std::string::npos);
}

bool isNetworkError(const std::string& toolError) {
    const std::string t = toLower(toolError);
    // Cloudflare's "checking your browser" page (HTTP 503/403) is not a
    // network problem: the job retries that as a regular browser instead.
    if (t.find("cloudflare") != std::string::npos) return false;
    static const char* const kSigns[] = {
        // the name could not be looked up (no connection / switching networks)
        "getaddrinfo failed", "errno 11001", "errno 11002", "errno 11004", "name or service not known",
        "temporary failure in name resolution", "nodename nor servname", "failed to resolve",
        "no address associated with hostname",
        // no route / refused / dropped / too slow
        "network is unreachable", "no route to host", "connection refused", "connection reset",
        "connection aborted", "connectionreseterror", "remotedisconnected", "remote end closed connection",
        "connection broken", "incompleteread", "timed out", "unexpected eof", "eof occurred in violation of protocol",
        "errno 10050", "errno 10051", "errno 10053", "errno 10054", "errno 10060", "errno 10061", "errno 10065",
        // the server had a temporary problem
        "http error 500", "http error 502", "http error 503", "http error 504", "bad gateway",
        "service unavailable", "gateway time-out", "gateway timeout"};
    for (const char* s : kSigns)
        if (t.find(s) != std::string::npos) return true;
    return false;
}

int networkRetryDelay(int attempt) {
    static const int kDelays[kNetworkRetries] = {3, 5, 10, 15, 20, 30, 30, 30, 30, 30};
    return attempt >= 0 && attempt < kNetworkRetries ? kDelays[attempt] : -1;
}

std::string urlHost(const std::string& url) {
    size_t start = url.find("://");
    start = start == std::string::npos ? 0 : start + 3;
    size_t end = url.find_first_of("/?#", start);
    std::string host = toLower(url.substr(start, end == std::string::npos ? std::string::npos : end - start));
    size_t at = host.rfind('@');
    if (at != std::string::npos) host = host.substr(at + 1);
    size_t colon = host.find(':');
    if (colon != std::string::npos) host = host.substr(0, colon);
    if (startsWith(host, "www.")) host = host.substr(4);
    return host;
}

std::vector<JobStatus> listRecentJobs(size_t max) {
    std::vector<JobStatus> jobs;
    std::error_code ec;
    for (auto it = fs::directory_iterator(jobsDir(), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (it->path().extension() != ".json") continue;
        std::string text;
        JobStatus s;
        if (readTextFile(it->path(), text) && jobStatusFromJson(text, s)) jobs.push_back(s);
    }
    // Job ids start with a timestamp, so sorting by id is sorting by age.
    std::sort(jobs.begin(), jobs.end(), [](const JobStatus& a, const JobStatus& b) { return a.id > b.id; });
    if (jobs.size() > max) jobs.resize(max);
    return jobs;
}

void pruneOldJobs(size_t keep) {
    std::error_code ec;
    for (const fs::path& dir : {jobsDir(), logsDir()}) {
        std::vector<fs::path> files;
        for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec)) files.push_back(it->path());
        std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) { return a > b; });
        for (size_t i = keep; i < files.size(); ++i) fs::remove(files[i], ec);
    }
}

// ---------------------------------------------------------------------

JobRunner::JobRunner(JobRequest req, UpdateFn onUpdate, LogFn onLog)
    : req_(std::move(req)), onUpdate_(std::move(onUpdate)), onLog_(std::move(onLog)) {
    status_.id = req_.id;
    status_.url = req_.url;
    status_.speed = req_.speed;
    status_.speed2 = req_.video() ? 0 : req_.speed2;
    status_.speed3 = req_.video() ? 0 : req_.speed3;
    status_.bitrateKbps = req_.bitrateKbps;
    status_.volume = req_.volume;
    status_.balance = req_.balance;
    status_.channelDebug = req_.channelDebug && !req_.video();
    status_.version = PMP3_VERSION_FULL;
    req_.format = normalizeFormat(req_.format);
    status_.format = req_.format;
}

JobRunner::~JobRunner() = default;

// Every log line starts with the time ("[14:05:09.123] "), so a log shows
// where the time went; multi-line text (tool output) is stamped per line.
void JobRunner::log(const std::string& line) {
    const std::string stamp = "[" + nowLogStamp() + "] ";
    std::string stamped;
    size_t start = 0;
    while (start <= line.size()) {
        size_t end = line.find('\n', start);
        if (end == std::string::npos) end = line.size();
        std::string part = line.substr(start, end - start);
        if (!part.empty() && part.back() == '\r') part.pop_back();
        stamped += stamp + part + "\n";
        start = end + 1;
    }
    {
        std::error_code ec;
        fs::create_directories(logsDir(), ec);
        std::ofstream f(logsDir() / toPath(req_.id + ".log"), std::ios::app | std::ios::binary);
        f << stamped;
    }
    if (onLog_) onLog_(stamped.substr(0, stamped.size() - 1));
}

static double secondsSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

static std::string fmtSeconds(double s) {
    char buf[32];
    if (s < 60)
        std::snprintf(buf, sizeof(buf), "%.1f s", s);
    else
        return formatDuration(s);
    return buf;
}

void JobRunner::update() {
    std::lock_guard<std::mutex> lock(statusMutex_);
    publish();
}

void JobRunner::publish() {
    status_.updatedEpoch = nowEpochSeconds();
    writeTextFileAtomic(jobStatusFile(req_.id), jobStatusToJson(status_));
    if (onUpdate_) onUpdate_(status_);
}

void JobRunner::fail(const std::string& error) {
    if (cancelled_) {
        status_.state = JobState::Cancelled;
        status_.message = "Cancelled";
        status_.error.clear();
    } else {
        status_.state = JobState::Failed;
        status_.error = error;
        status_.message = "Failed";
        log("ERROR: " + error);
        log("Failed after " + fmtSeconds(secondsSince(started_)) +
            (status_.route.empty() ? std::string() : " (route: " + status_.route + ")"));
    }
    status_.finished = nowLocalString();
    update();
}

void JobRunner::cancel() {
    cancelled_ = true;
    std::lock_guard<std::mutex> lock(procMutex_);
    if (slot_) slot_->wake();
    if (current_) current_->kill();
}

static std::string describeArgs(const std::vector<std::string>& args) {
    std::string s;
    for (auto& a : args) {
        if (!s.empty()) s += ' ';
        s += a.find(' ') == std::string::npos ? a : "\"" + a + "\"";
    }
    return s;
}

// Last meaningful line of a tool's error output, for the user.
static std::string lastErrorLine(const std::string& text) {
    std::string best;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(start, end - start));
        if (!line.empty()) {
            if (line.find("ERROR") != std::string::npos || best.empty() ||
                best.find("ERROR") == std::string::npos)
                best = line;
        }
        start = end + 1;
    }
    if (best.size() > 400) best = best.substr(0, 400) + "...";
    return best;
}

bool JobRunner::runStep(const std::vector<std::string>& args,
                        const std::function<void(const std::string&)>& onLine, std::string& stderrOut,
                        int& exitCode) {
    log("> " + describeArgs(args));
    const auto stepStart = std::chrono::steady_clock::now();
    Process p;
    std::string err;
    {
        std::lock_guard<std::mutex> lock(procMutex_);
        if (cancelled_) return false;
        if (!p.start(args, err)) {
            stderrOut = err;
            exitCode = -1;
            return false;
        }
        current_ = &p;
    }
    std::string line;
    while (p.readLine(line))
        if (onLine) onLine(line);
    exitCode = p.wait();
    {
        std::lock_guard<std::mutex> lock(procMutex_);
        current_ = nullptr;
    }
    stderrOut = p.stderrText();
    if (!stderrOut.empty()) log(trim(stderrOut));
    log("< exit code " + std::to_string(exitCode) + " after " + fmtSeconds(secondsSince(stepStart)));
    return exitCode == 0 && !cancelled_;
}

bool JobRunner::runStepRetrying(const std::vector<std::string>& args,
                                const std::function<void(const std::string&)>& onLine, std::string& stderrOut,
                                int& exitCode, const std::string& what) {
    for (int attempt = 0;; ++attempt) {
        if (runStep(args, onLine, stderrOut, exitCode)) return true;
        if (cancelled_ || exitCode == -1 || !isNetworkError(stderrOut)) return false;
        const int wait = networkRetryDelay(attempt);
        if (wait < 0) {
            log("The network still fails after " + std::to_string(kNetworkRetries) + " tries; giving up");
            return false;
        }
        const std::string retry = "retry " + std::to_string(attempt + 1) + " of " + std::to_string(kNetworkRetries);
        log("Network problem (" + lastErrorLine(stderrOut) + "); trying again in " + std::to_string(wait) + " s (" +
            retry + ")");
        for (int left = wait; left > 0 && !cancelled_; --left) {
            status_.message = "Network problem: could not reach " + urlHost(req_.url) + ". Trying again in " +
                              std::to_string(left) + " s (" + retry + ")...";
            update();
            for (int q = 0; q < 4 && !cancelled_; ++q) std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        if (cancelled_) return false;
        status_.message = what + " (" + retry + ")...";
        update();
    }
}

// The final message when the network did not come back.
static std::string networkFailText(const std::string& url, const std::string& details) {
    return "Could not reach " + urlHost(url) +
           ": the network connection failed and did not come back within about 3.5 minutes of trying. "
           "Check the connection (or switch networks), then press Retry. Details: " +
           details;
}

std::string waitingText(int slots) {
    if (slots <= 1) return "Waiting: another download is running. This one starts when it is done.";
    return "Waiting: " + std::to_string(slots) +
           " downloads are running. This one starts when one of them is done.";
}

JobStatus JobRunner::run() {
    started_ = std::chrono::steady_clock::now();
    double tRead = 0, tDownload = 0, tConvert = 0;
    status_.started = nowLocalString();
    log(std::string(PMP3_PRODUCT_NAME " v") + PMP3_VERSION_FULL + " - " PMP3_BUILDER_NAME " - job " + req_.id);
    log("URL: " + req_.url + "  " + (req_.video() ? "MP4 video" : "MP3 audio") + "  speed " + formatSpeed(req_.speed) + "x" + (req_.speed2 > 0 ? " and " + formatSpeed(req_.speed2) + "x" : std::string()) + (req_.speed3 > 0 ? " and " + formatSpeed(req_.speed3) + "x" : std::string()) + "  " + std::to_string(req_.bitrateKbps) + " kbps  volume " + formatSpeed(req_.volume) + "x  balance " + balanceText(req_.balance) + (req_.channelDebug && !req_.video() ? "  channel debug on" : "") + "  output " + req_.outputDir);

    // Lets the browser extension cancel us by creating <id>.cancel.
    std::atomic<bool> watching{true};
    std::thread watcher([this, &watching] {
        for (int tick = 1; watching; ++tick) {
            std::error_code ec;
            if (fs::exists(jobCancelFile(req_.id), ec)) {
                cancel();
                fs::remove(jobCancelFile(req_.id), ec);
            }
            // A job waiting for a download slot rewrites its status file
            // every minute, so it still counts as running (e.g. Update waits).
            if (tick % 150 == 0) {
                std::lock_guard<std::mutex> lock(statusMutex_);
                if (waiting_) publish();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        }
    });
    struct StopWatcher {
        std::atomic<bool>& w;
        std::thread& t;
        ~StopWatcher() {
            w = false;
            if (t.joinable()) t.join();
        }
    } stopWatcher{watching, watcher};

    if (!looksLikeUrl(req_.url)) {
        fail("That does not look like a web address: " + req_.url);
        return status_;
    }

    // Only req_.maxParallel downloads run at once (all progress windows
    // together); this one waits until another is done. Waiting jobs start in
    // the order they were queued. The slot is given back when run() ends.
    DownloadSlot slot;
    {
        std::lock_guard<std::mutex> lock(procMutex_);
        slot_ = &slot;
    }
    struct ForgetSlot {
        JobRunner& r;
        ~ForgetSlot() {
            std::lock_guard<std::mutex> lock(r.procMutex_);
            r.slot_ = nullptr;
        }
    } forgetSlot{*this};
    if (cancelled_) {
        fail("Cancelled");
        return status_;
    }
    const int slots = std::max(1, std::min(kMaxDownloadSlots, req_.maxParallel));
    if (!slot.tryAcquire(slots)) {
        const auto waitStart = std::chrono::steady_clock::now();
        log("Waiting: " + std::to_string(slots) + (slots == 1 ? " download is" : " downloads are") +
            " already running (the most at once)");
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_.state = JobState::Queued;
            status_.message = waitingText(slots);
            waiting_ = true;
            publish();
        }
        const bool got = slot.acquire(slots);
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            waiting_ = false;
        }
        if (!got || cancelled_) {
            fail("Cancelled");
            return status_;
        }
        log("Starting after waiting " + fmtSeconds(secondsSince(waitStart)) + " for another download to finish");
        started_ = std::chrono::steady_clock::now();  // the times in the log count from here
    }

    const std::string ytdlp = ytDlpPath();
    const std::string ffmpeg = ffmpegPath();
    std::error_code ec;
    fs::path tmp = tempRootDir() / toPath(req_.id);
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code e;
            fs::remove_all(dir, e);
        }
    } cleanup{tmp};

    // Edge's cookies for the site (incl. Cloudflare's "passed the check"
    // cookie) and Edge's User-Agent, so the site sees the same visitor.
    std::vector<std::string> browserArgs;
    {
        fs::path handedOver = jobCookieFile(req_.id);
        if (fs::exists(handedOver, ec)) {
            fs::path cookies = tmp / "cookies.txt";
            if (fs::copy_file(handedOver, cookies, fs::copy_options::overwrite_existing, ec)) {
                std::string text;
                readTextFile(cookies, text);
                int n = 0;
                for (size_t p = 0; (p = text.find('\n', p)) != std::string::npos; ++p) ++n;
                n -= 1;  // header line
                log("Using " + std::to_string(n) + " browser cookie(s) handed over by Edge");
                browserArgs.insert(browserArgs.end(), {"--cookies", pathToUtf8(cookies)});
            }
        }
        std::string ua;
        if (readTextFile(jobUserAgentFile(req_.id), ua) && !trim(ua).empty()) {
            log("Using Edge's User-Agent: " + trim(ua));
            browserArgs.insert(browserArgs.end(), {"--user-agent", trim(ua)});
        }
    }
    // What the extension handed over is kept only if the job fails (for Retry).
    struct HandoverCleanup {
        const JobStatus& st;
        std::string id;
        ~HandoverCleanup() {
            if (st.state != JobState::Failed) removeJobHandover(id);
        }
    } handoverCleanup{status_, req_.id};

    VideoInfo info;
    fs::path media;
    std::string coverSrc;  // cover picture for ffmpeg: a local file or a web address
    std::string errText;
    int code = 0;
    bool ok = false;
    const std::string deno = denoPath();
    auto lastWrite = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    auto onDownloadLine = [&](const std::string& l) {
        DownloadProgress p;
        if (!parseDownloadProgress(l, p)) return;
        double frac = p.total > 0 ? std::min(1.0, p.downloaded / p.total) : 0;
        status_.percent = 3 + frac * 67;
        std::string m = "Downloading " + formatBytes(p.downloaded);
        if (p.total > 0) m += " of " + formatBytes(p.total);
        if (p.speed > 0) m += " at " + formatBytes(p.speed) + "/s";
        if (p.eta >= 0) m += ", " + formatDuration(p.eta) + " left";
        status_.message = m;
        auto now = std::chrono::steady_clock::now();
        if (now - lastWrite > std::chrono::milliseconds(300)) {
            lastWrite = now;
            update();
        }
    };
    const char* progressTemplate =
        "download:[PMP3] %(progress.downloaded_bytes)s %(progress.total_bytes)s "
        "%(progress.total_bytes_estimate)s %(progress.speed)s %(progress.eta)s";
    auto findDownloaded = [&](fs::path& cover) {
        media.clear();
        for (auto it = fs::directory_iterator(tmp, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::string name = pathToUtf8(it->path().filename());
            if (endsWith(name, ".part") || endsWith(name, ".ytdl") || name.find(".temp") != std::string::npos)
                continue;
            if (startsWith(name, "media.")) media = it->path();
            if (startsWith(name, "cover.")) cover = it->path();
        }
    };

    // ---- 0. Rumble: Edge already read the video info ------------------
    // Some connections (a VPN, for example) let Edge read Rumble's video info
    // but refuse yt-dlp. The extension then hands over what Edge read, and we
    // download the media file straight from Rumble's video servers.
    bool direct = false;
    {
        std::string handed;
        if (readTextFile(jobRumbleInfoFile(req_.id), handed)) {
            std::string mediaUrl, perr;
            if (parseRumbleEmbedJson(handed, info, mediaUrl, perr, req_.video())) {
                if (info.webpageUrl.empty()) info.webpageUrl = req_.url;
                status_.title = info.title;
                status_.channel = info.channel;
                status_.duration = info.duration;
                status_.state = JobState::Downloading;
                status_.message = "Starting download...";
                status_.percent = 3;
                update();
                log("Video info read by Edge: " + info.title + " | Channel: " + info.channel +
                    " | Duration: " + formatDuration(info.duration));
                log("Downloading directly from Rumble's video server: " + mediaUrl);
                std::vector<std::string> a = {ytdlp, "--ignore-config", "--newline", "--color", "never",
                                              "--no-mtime", "--retries", "10", "--retry-sleep", "http:exp=1:10",
                                              "--progress-template",
                                              progressTemplate, "-o", pathToUtf8(tmp / "media.%(ext)s"), mediaUrl};
                if (toPath(ffmpeg).is_absolute()) a.insert(a.begin() + 1, {"--ffmpeg-location", ffmpeg});
                a.insert(a.begin() + 1, browserArgs.begin(), browserArgs.end());
                const auto td = std::chrono::steady_clock::now();
                ok = runStepRetrying(a, onDownloadLine, errText, code, "Downloading");
                tDownload = secondsSince(td);
                fs::path unused;
                findDownloaded(unused);
                if (ok && !media.empty()) {
                    direct = true;
                    status_.route = "Edge";
                    log(std::string("Route: video info read by Edge, ") + (req_.video() ? "video" : "audio") +
                        " downloaded directly from Rumble's video server");
                    coverSrc = info.thumbnail;
                } else if (!cancelled_) {
                    log("Direct download failed (" + lastErrorLine(errText) + "); trying the normal way");
                    for (auto it = fs::directory_iterator(tmp, ec); !ec && it != fs::directory_iterator();
                         it.increment(ec))
                        if (startsWith(pathToUtf8(it->path().filename()), "media.")) fs::remove(it->path(), ec);
                    info = VideoInfo();
                }
            } else {
                log("Could not use the video info from Edge: " + perr);
            }
        }
    }
    if (cancelled_) {
        fail("Cancelled");
        return status_;
    }

    if (!direct) {
        // ---- 1. Ask yt-dlp what is on the page ---------------------------
        status_.state = JobState::Probing;
        status_.message = "Reading video page...";
        status_.percent = 1;
        update();

        // The page is read once: yt-dlp saves what it found to probe.info.json and
        // the download step later reuses that file instead of reading the page
        // again (on YouTube each read means solving its JavaScript challenge).
        const fs::path infoFile = tmp / "probe.info.json";
        std::vector<std::string> probeArgs = {ytdlp, "--ignore-config", "--no-playlist", "--playlist-items", "1",
                                              "--skip-download", "--write-info-json", "--no-write-playlist-metafiles",
                                              "--newline", "--color", "never", "-o", pathToUtf8(tmp / "probe.%(ext)s"),
                                              req_.url};
        // YouTube needs a JavaScript runtime to unlock its formats; we bundle Deno.
        if (!deno.empty()) probeArgs.insert(probeArgs.begin() + 1, {"--js-runtimes", "deno:" + deno});
        probeArgs.insert(probeArgs.begin() + 1, browserArgs.begin(), browserArgs.end());
        // Show what yt-dlp is doing ("Downloading webpage", "Solving JS challenges
        // using deno", ...) with a seconds counter, so a slow site does not look stuck.
        const auto probeStart = std::chrono::steady_clock::now();
        auto onProbeLine = [&](const std::string& l) {
            std::string t = trim(l);
            if (t.empty() || startsWith(t, "WARNING")) return;
            size_t br = t.find("] ");
            if (t[0] == '[' && br != std::string::npos) t = t.substr(br + 2);
            // "fDHiHqjzWpo: Downloading webpage" -> "Downloading webpage"
            size_t colon = t.find(": ");
            if (colon != std::string::npos && colon < 40 && t.find(' ') > colon) t = t.substr(colon + 2);
            if (t.size() > 70) t = t.substr(0, 70) + "...";
            long secs = (long)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() -
                                                                             probeStart).count();
            status_.message = "Reading video page (" + std::to_string(secs) + " s): " + t;
            status_.percent = std::min(2.5, status_.percent + 0.1);
            update();
        };
        ok = runStepRetrying(probeArgs, onProbeLine, errText, code, "Reading video page");
        // Sites behind Cloudflare sometimes refuse plain HTTP clients; yt-dlp can
        // present itself like a regular Chrome browser instead.
        bool impersonate = false;
        // (YouTube's "confirm you're not a bot" is not helped by this, so skip it there.)
        if (!ok && !cancelled_ && code != -1 && errText.find("not a bot") == std::string::npos &&
            (errText.find("Cloudflare") != std::string::npos ||
             (errText.find("403") != std::string::npos && siteOf(req_.url) != "youtube"))) {
            log("Site refused the request; retrying as a regular browser (--impersonate chrome)");
            impersonate = true;
            probeArgs.insert(probeArgs.begin() + 1, {"--impersonate", "chrome"});
            ok = runStep(probeArgs, onProbeLine, errText, code);
        }
        // X: yt-dlp normally asks X's app interface (with a "guest" pass), which
        // X sometimes refuses; the service behind embedded posts is a second way in.
        bool syndication = false;
        if (!ok && !cancelled_ && code != -1 && siteOf(req_.url) == "x" &&
            errText.find("No video could be found") == std::string::npos) {
            log("X refused the request; retrying through X's service for embedded posts (twitter:api=syndication)");
            syndication = true;
            probeArgs.insert(probeArgs.begin() + 1, {"--extractor-args", "twitter:api=syndication"});
            ok = runStep(probeArgs, onProbeLine, errText, code);
        }
        tRead = secondsSince(probeStart);
        status_.route = syndication ? "yt-dlp (X embed service)" : impersonate ? "yt-dlp (as browser)" : "yt-dlp";
        if (ok)
            log(std::string("Route: ") +
                (syndication   ? "yt-dlp, retried through X's service for embedded posts"
                 : impersonate ? "yt-dlp, retried presenting itself as a Chrome browser"
                               : "yt-dlp (normal)"));
        if (!ok) {
            if (code == -1)
                fail("Could not run yt-dlp (" + ytdlp + "): " + errText);
            else if (errText.find("not a bot") != std::string::npos)
                fail("YouTube asked to confirm this is not a bot. This happens now and then, mostly on shared or "
                     "cloud internet connections. Wait a while and try again, or use \"Update yt-dlp\". Details: " +
                     lastErrorLine(errText));
            else if (isNetworkError(errText))
                fail(networkFailText(req_.url, lastErrorLine(errText)));
            else if (errText.find("No video could be found") != std::string::npos)
                fail("This X post has no video of its own. If it quotes or links to another post with the video, "
                     "open that post and middle-click its video.");
            else if (siteOf(req_.url) == "x" &&
                     (errText.find("authentication") != std::string::npos ||
                      errText.find("authorized") != std::string::npos ||
                      errText.find("logged") != std::string::npos || errText.find("login") != std::string::npos))
                fail("X only shows this post to logged-in users (age-restricted, sensitive or protected), and "
                     "Podcast MP3 does not use your X login. Details: " +
                     lastErrorLine(errText));
            else if (errText.find("403") != std::string::npos)
                fail("The site refused the request (HTTP 403, usually its bot protection). Open the video in Edge, "
                     "wait for it to play, then try again; if it keeps failing, use \"Update yt-dlp\". Details: " +
                     lastErrorLine(errText));
            else if (isNoVideoPage(errText))
                fail(kNoVideoPageText);
            else
                fail("Could not read the video page. " + lastErrorLine(errText));
            return status_;
        }
        std::string perr, probeJson;
        if (!readTextFile(infoFile, probeJson)) {
            fail(siteOf(req_.url) == "telegram"
                     ? "This Telegram post has no video of its own (only videos posted in public channels can be "
                       "downloaded). If it links to a video on another site, open that link and middle-click the video."
                     : isNoVideoPage(errText) ? std::string(kNoVideoPageText)
                                              : "yt-dlp read the page but found no video on it. " + lastErrorLine(errText));
            return status_;
        }
        if (!parseVideoInfo(probeJson, info, perr)) {
            fail(perr);
            return status_;
        }
        if (info.isLive) {
            fail("This is a live stream. It can be downloaded after the broadcast has ended.");
            return status_;
        }
        if (info.webpageUrl.empty()) info.webpageUrl = req_.url;
        status_.title = info.title;
        status_.channel = info.channel;
        status_.duration = info.duration;
        log("Title: " + info.title + " | Channel: " + info.channel + " | Duration: " + formatDuration(info.duration));
        // MP3: one stream, chosen here (audio only if possible). MP4: yt-dlp
        // picks picture (up to 720p) + sound and joins them.
        std::vector<std::string> formatArgs;
        if (req_.video()) {
            formatArgs = {"-f", kVideoFormatSelector, "-S", kVideoFormatSort, "--merge-output-format", "mkv"};
            log(std::string("Video format: ") + kVideoFormatSelector + " sorted by " + kVideoFormatSort);
        } else {
            int fi = chooseFormat(info);
            if (fi < 0) {
                fail("No audio was found for this video.");
                return status_;
            }
            const FormatInfo& fmt = info.formats[(size_t)fi];
            log("Chosen format " + fmt.id + " (" + fmt.ext + ", " +
                (fmt.audioOnly() ? std::string("audio only") : std::to_string(fmt.height) + "p video") +
                (fmt.abr > 0 ? ", audio " + std::to_string((int)fmt.abr) + " kbps" : std::string()) + ", " +
                fmt.protocol + ")");
            formatArgs = {"-f", fmt.id};
        }

        // ---- 2. Download -------------------------------------------------
        status_.state = JobState::Downloading;
        status_.message = "Starting download...";
        status_.percent = 3;
        update();

        std::vector<std::string> dlArgs = {
            ytdlp, "--ignore-config", "--no-playlist", "--playlist-items", "1", "--newline", "--color", "never",
            "--downloader", "m3u8:native", "--retries", "10", "--retry-sleep", "http:exp=1:10",
            "--fragment-retries", "10", "--retry-sleep", "fragment:exp=1:10", "--no-mtime", "--write-thumbnail", "--progress-template", progressTemplate,
            "-o", pathToUtf8(tmp / "media.%(ext)s"), "-o", "thumbnail:" + pathToUtf8(tmp / "cover.%(ext)s"),
            "--load-info-json", pathToUtf8(infoFile)};
        dlArgs.insert(dlArgs.begin() + 1, formatArgs.begin(), formatArgs.end());
        if (toPath(ffmpeg).is_absolute()) dlArgs.insert(dlArgs.begin() + 1, {"--ffmpeg-location", ffmpeg});
        if (impersonate) dlArgs.insert(dlArgs.begin() + 1, {"--impersonate", "chrome"});
        if (!deno.empty()) dlArgs.insert(dlArgs.begin() + 1, {"--js-runtimes", "deno:" + deno});
        dlArgs.insert(dlArgs.begin() + 1, browserArgs.begin(), browserArgs.end());
        const auto td = std::chrono::steady_clock::now();
        // (a download cut off by the network continues where it stopped)
        ok = runStepRetrying(dlArgs, onDownloadLine, errText, code, "Downloading");
        tDownload = secondsSince(td);
        if (!ok) {
            fail(isNetworkError(errText) ? networkFailText(req_.url, lastErrorLine(errText))
                                         : "Download failed. " + lastErrorLine(errText));
            return status_;
        }

        fs::path cover;
        findDownloaded(cover);
        if (!cover.empty()) coverSrc = pathToUtf8(cover);
        if (media.empty()) {
            fail("yt-dlp finished but no media file was found.");
            return status_;
        }
    }

    // ---- 3. Convert to MP3 (or MP4), once per speed ------------------
    // A two-speed job converts the same download twice (e.g. 1.25x and 1.5x).
    const std::string kind = req_.video() ? "MP4" : "MP3";
    std::vector<double> speeds = {req_.speed};
    if (!req_.video()) {
        // A two- or three-speed job ("both" / "All 3" buttons).
        for (double extra : {req_.speed2, req_.speed3}) {
            bool dup = false;
            for (double have : speeds) dup = dup || std::fabs(extra - have) < 0.001;
            if (extra > 0 && !dup) speeds.push_back(extra);
        }
        std::sort(speeds.begin(), speeds.end());
    }
    status_.state = JobState::Converting;
    status_.percent = 70;
    status_.message = "Converting to " + kind + " at " + formatSpeed(speeds[0]) + "x...";
    update();

    fs::path outTmp = tmp / (req_.video() ? "out.mp4" : "out.mp3");
    bool sourceIsH264 = false;
    if (info.duration <= 0 || req_.video()) {
        // Some pages do not report a duration; ask ffmpeg so progress works.
        // (For MP4 also: is the picture already H.264, which can be kept as is at 1x?)
        std::string o, e;
        runCapture({ffmpeg, "-hide_banner", "-nostdin", "-i", pathToUtf8(media)}, o, e);
        double d = parseFfmpegDuration(e);
        if (d > 0 && info.duration <= 0) info.duration = d;
        status_.duration = info.duration;
        sourceIsH264 = e.find("Video: h264") != std::string::npos;
        if (req_.video() && e.find("Video: ") == std::string::npos) {
            fail("This video has no picture to save (the site only offers its sound). Use the MP3 button instead.");
            return status_;
        }
    }

    fs::path outDir = toPath(req_.outputDir.empty() ? pathToUtf8(defaultOutputDir()) : req_.outputDir);
    fs::create_directories(outDir, ec);
    if (ec) {
        fail("Cannot create the output folder " + pathToUtf8(outDir) + ": " + ec.message());
        return status_;
    }

    std::string engine = req_.tempoEngine;
    bool withCover = !coverSrc.empty() && !req_.video();  // (a video has its own picture)
    const auto tc = std::chrono::steady_clock::now();
    std::vector<std::string> savedParts;
    std::vector<fs::path> savedFiles;
    for (size_t si = 0; si < speeds.size(); ++si) {
        const double sp = speeds[si];
        const double pBase = 70 + 29.0 * (double)si / (double)speeds.size();
        const double pSpan = 29.0 / (double)speeds.size();
        status_.percent = pBase;
        update();
        fs::path metaFile = tmp / "tags.txt";
        {
            std::ofstream mf(metaFile, std::ios::binary | std::ios::trunc);
            mf << buildFfmetadata(buildTags(info, sp, req_.volume, req_.balance));
        }
        const double outDuration = info.duration > 0 ? info.duration / sp : 0;

        auto convert = [&](const std::string& eng, bool cover) {
            std::vector<std::string> a = {ffmpeg, "-hide_banner", "-nostdin", "-y", "-loglevel", "error",
                                          "-i", pathToUtf8(media), "-f", "ffmetadata", "-i", pathToUtf8(metaFile)};
            if (cover) {
                a.push_back("-i");
                a.push_back(coverSrc);
            }
            if (req_.video()) a.insert(a.end(), {"-map", "0:v:0"});
            a.insert(a.end(), {"-map", "0:a:0"});
            if (cover) a.insert(a.end(), {"-map", "2:v:0"});
            a.insert(a.end(), {"-map_metadata", "1", "-map_chapters", "-1"});
            std::string filter = audioFilter(sp, eng, req_.volume, req_.balance);
            if (!filter.empty()) a.insert(a.end(), {"-af", filter});
            if (req_.video()) {
                // The picture is sped up together with the sound. At 1x an H.264
                // picture is kept as it is (fast, no quality loss).
                std::string vf = videoFilter(sp);
                if (vf.empty() && sourceIsH264) {
                    a.insert(a.end(), {"-c:v", "copy"});
                } else {
                    if (!vf.empty()) a.insert(a.end(), {"-vf", vf});
                    a.insert(a.end(), {"-c:v", "libx264", "-preset", "veryfast", "-crf", "23", "-pix_fmt", "yuv420p",
                                       "-fpsmax", "60"});
                }
                a.insert(a.end(), {"-c:a", "aac", "-b:a", std::to_string(req_.bitrateKbps) + "k", "-ac", "2",
                                   "-movflags", "+faststart", "-progress", "pipe:1", "-nostats", pathToUtf8(outTmp)});
            } else {
                a.insert(a.end(), {"-c:a", "libmp3lame", "-b:a", std::to_string(req_.bitrateKbps) + "k", "-ar",
                                   "44100", "-ac", "2"});
                if (cover)
                    a.insert(a.end(), {"-c:v", "mjpeg", "-q:v", "3", "-vf",
                                       "scale='min(800,iw)':-2:flags=lanczos,format=yuvj420p", "-disposition:v:0",
                                       "attached_pic", "-metadata:s:v:0", "title=Album cover", "-metadata:s:v:0",
                                       "comment=Cover (front)"});
                a.insert(a.end(), {"-id3v2_version", "3", "-write_id3v1", "1", "-progress", "pipe:1", "-nostats",
                                   pathToUtf8(outTmp)});
            }
            return runStep(
                a,
                [&](const std::string& l) {
                    double t = parseFfmpegOutTime(l);
                    if (t < 0) return;
                    if (outDuration > 0) status_.percent = pBase + std::min(1.0, t / outDuration) * pSpan;
                    status_.message = "Converting to " + kind + " at " + formatSpeed(sp) + "x" +
                                      (speeds.size() > 1 ? " (" + std::to_string(si + 1) + " of " +
                                                               std::to_string(speeds.size()) + ")"
                                                         : std::string()) +
                                      ": " + formatDuration(t) +
                                      (outDuration > 0 ? " of " + formatDuration(outDuration) : std::string());
                    auto now = std::chrono::steady_clock::now();
                    if (now - lastWrite > std::chrono::milliseconds(300)) {
                        lastWrite = now;
                        update();
                    }
                },
                errText, code);
        };

        ok = convert(engine, withCover);
        if (!ok && !cancelled_ && engine == "rubberband" && errText.find("ubberband") != std::string::npos) {
            log("rubberband filter not available, retrying with atempo");
            engine = "atempo";
            ok = convert(engine, withCover);
        }
        if (!ok && !cancelled_ && withCover) {
            log("Conversion with cover art failed, retrying without cover art");
            withCover = false;
            ok = convert(engine, withCover);
        }
        if (!ok) {
            fail(kind + " conversion failed" + (speeds.size() > 1 ? " at " + formatSpeed(sp) + "x" : std::string()) +
                 ". " + lastErrorLine(errText));
            return status_;
        }

        std::string id3err;
        if (!req_.video() &&
            !addId3Extras(outTmp, info.webpageUrl, buildTags(info, sp, req_.volume, req_.balance).comment, id3err))
            log("Note: could not add source URL / comment frames: " + id3err);

        // ---- 4. Move into place -------------------------------------
        fs::path finalPath =
            uniquePath(outDir / toPath(buildFileName(req_.fileNameTemplate, info, sp) + "." + req_.format));
        std::string mverr;
        if (!moveFile(outTmp, finalPath, mverr)) {
            fail("Cannot save " + pathToUtf8(finalPath) + ": " + mverr);
            return status_;
        }
        log("Saved " + pathToUtf8(finalPath));
        savedFiles.push_back(finalPath);

        // ---- Audio channel debug: a copy with only the left, and one with
        // only the right channel's sound (each in its own ear).
        if (status_.channelDebug) {
            for (int side = 0; side < 2; ++side) {
                const char* name = side == 0 ? "LEFT" : "RIGHT";
                status_.message = std::string("Saving the ") + name + " channel test file" +
                                  (speeds.size() > 1 ? " at " + formatSpeed(sp) + "x" : std::string()) + "...";
                update();
                fs::path stem = finalPath.parent_path() / finalPath.stem();
                fs::path dbgPath = uniquePath(fs::path(stem.native() + toPath(std::string(" [") + name + " only].mp3").native()));
                fs::path dbgTmp = tmp / toPath(std::string("channel-") + name + ".mp3");
                std::vector<std::string> a = {
                    ffmpeg, "-hide_banner", "-nostdin", "-y", "-loglevel", "error", "-i", pathToUtf8(finalPath),
                    "-map", "0:a:0", "-map", "0:v?", "-map_metadata", "0", "-c:v", "copy",
                    "-af", channelOnlyFilter(side), "-c:a", "libmp3lame", "-b:a", std::to_string(req_.bitrateKbps) + "k",
                    "-ar", "44100", "-ac", "2", "-metadata", "title=" + info.title + " [" + name + " only]",
                    "-id3v2_version", "3", "-write_id3v1", "1", pathToUtf8(dbgTmp)};
                std::string dbgErr;
                if (!runStep(a, nullptr, errText, code) || !moveFile(dbgTmp, dbgPath, dbgErr)) {
                    if (cancelled_) {
                        fail("Cancelled");
                        return status_;
                    }
                    log(std::string("Could not save the ") + name + " channel test file: " +
                        (dbgErr.empty() ? lastErrorLine(errText) : dbgErr));
                    continue;
                }
                log("Saved " + pathToUtf8(dbgPath));
            }
            if (si == 0) {
                // How loud each channel of the normal file is (measured once).
                runStep({ffmpeg, "-hide_banner", "-nostdin", "-i", pathToUtf8(finalPath), "-af", kChannelLevelsFilter,
                         "-f", "null", "-"},
                        nullptr, errText, code);
                status_.channelLevels = describeChannelLevels(parseChannelLevels(errText));
                log("Channel loudness (average): " +
                    (status_.channelLevels.empty() ? std::string("could not be measured") : status_.channelLevels));
            }
        }
        savedParts.push_back(outDuration > 0 ? formatDuration(outDuration) + " at " + formatSpeed(sp) + "x"
                                             : formatSpeed(sp) + "x");
    }
    tConvert = secondsSince(tc);

    status_.state = JobState::Done;
    status_.percent = 100;
    status_.output = pathToUtf8(savedFiles.front());
    if (savedFiles.size() == 1) {
        auto size = fs::file_size(savedFiles.front(), ec);
        status_.message = "Saved " + formatBytes((double)size) +
                          (info.duration > 0 ? ", " + savedParts.front() : std::string());
    } else {
        std::string parts;
        for (size_t i = 0; i < savedParts.size(); ++i)
            parts += (i == 0 ? "" : i + 1 == savedParts.size() ? " and " : ", ") + savedParts[i];
        status_.message = "Saved " + std::to_string(savedFiles.size()) + " MP3s: " + parts;
    }
    if (status_.channelDebug)
        status_.message += " + LEFT / RIGHT test files" +
                           (status_.channelLevels.empty() ? std::string() : ". " + status_.channelLevels);
    status_.finished = nowLocalString();
    {
        double mediaBytes = (double)fs::file_size(media, ec);
        if (ec) mediaBytes = 0;
        std::string dl = fmtSeconds(tDownload);
        if (mediaBytes > 0 && tDownload > 0)
            dl += " (" + formatBytes(mediaBytes) + ", " + formatBytes(mediaBytes / tDownload) + "/s)";
        log("Finished in " + fmtSeconds(secondsSince(started_)) + " - route: " + status_.route +
            " | reading page: " + (direct ? std::string("done by Edge") : fmtSeconds(tRead)) +
            " | download: " + dl + " | conversion: " + fmtSeconds(tConvert));
    }
    update();
    return status_;
}

}  // namespace pmp3
