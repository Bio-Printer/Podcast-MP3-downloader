// Podcast MP3 Downloader - one "page URL -> MP3 file" job.
#pragma once

#include "media.h"
#include "settings.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace pmp3 {

class Process;
class DownloadSlot;

enum class JobState { Queued, Probing, Downloading, Converting, Done, Failed, Cancelled };
const char* jobStateName(JobState s);
bool jobStateFinal(JobState s);

struct JobRequest {
    std::string id;       // unique job id (also the status file name)
    std::string url;      // page URL as given by the user
    double speed = 1.5;
    double speed2 = 0;    // > 0: also make a second MP3 at this speed (one download)
    double speed3 = 0;    // > 0: and a third one
    int bitrateKbps = 192;
    double volume = 1.25;
    double balance = 0;   // left/right, see Settings::balance
    bool channelDebug = false;  // also save [LEFT only] / [RIGHT only] copies (MP3)
    std::string outputDir;
    std::string tempoEngine = "rubberband";
    std::string fileNameTemplate = "{date} {speed}x {title}";
    std::string source = "app";  // "app", "extension", "cli"
    std::string format = "mp3";  // "mp3" (audio) or "mp4" (video with the same speed/volume changes)
    int maxParallel = 3;  // downloads at once (Settings::maxParallel); this job waits for a free slot
    bool video() const { return format == "mp4"; }
};

struct JobStatus {
    std::string id;
    std::string url;
    JobState state = JobState::Queued;
    double percent = 0;    // overall 0..100
    std::string message;   // short human text: "Downloading 12.3 MB of 40 MB"
    std::string title;
    std::string channel;
    std::string output;    // final MP3 path when done
    std::string error;
    double speed = 1.5;
    double speed2 = 0;     // second speed of a two/three-speed job, else 0
    double speed3 = 0;     // third speed of a three-speed job, else 0
    int bitrateKbps = 192;
    double volume = 1.25;
    double balance = 0;
    bool channelDebug = false;
    std::string channelLevels;  // "Left -24 dB, Right -25 dB" (channel debug)
    double duration = 0;   // source duration (seconds)
    std::string started;
    std::string finished;
    int64_t updatedEpoch = 0;
    std::string version;   // program version that ran the job
    std::string route;     // how it was fetched: "Edge", "yt-dlp", "yt-dlp (as browser)"
    std::string format = "mp3";  // "mp3" or "mp4"
};

// "mp4" for anything that asks for video ("mp4", "video"), else "mp3".
std::string normalizeFormat(const std::string& f);

std::string jobStatusToJson(const JobStatus& s);
bool jobStatusFromJson(const std::string& text, JobStatus& s);

std::string newJobId();
JobRequest requestFromSettings(const Settings& s, const std::string& url);

// Status files live in jobsDir()/<id>.json; a <id>.cancel file asks the
// running job to stop (written by the native host for the extension).
fs::path jobStatusFile(const std::string& id);
fs::path jobCancelFile(const std::string& id);
// Browser cookies (Netscape cookies.txt) and the browser's User-Agent handed
// over by the extension for sites behind Cloudflare (Rumble). The job copies
// them into its private temp folder; the originals are deleted when the job
// ends, unless it failed (kept for "Retry" in the progress window, which
// deletes them when it closes - see removeJobHandover).
fs::path jobCookieFile(const std::string& id);
fs::path jobUserAgentFile(const std::string& id);
// Rumble's video info as fetched by Edge (see parseRumbleEmbedJson).
fs::path jobRumbleInfoFile(const std::string& id);
// Deletes what the extension handed over for a job (cookies, User-Agent, Rumble info).
void removeJobHandover(const std::string& id);
std::vector<JobStatus> listRecentJobs(size_t max);

// True if a tool's error output says the network failed: no connection, the
// site's name could not be looked up, the connection was refused, reset or
// timed out, or the server had a temporary problem (HTTP 5xx). Such errors
// are worth trying again after a pause (e.g. while switching networks).
bool isNetworkError(const std::string& toolError);
// True if yt-dlp's error output says the page has no video or audio it can
// find: "Unsupported URL" (no site-specific reader, and its general reader
// found no player either), e.g. a written news article.
bool isNoVideoPage(const std::string& toolError);
// What to tell the user then (also suggests Report to MP3 for articles).
extern const char* const kNoVideoPageText;
// Seconds to wait before network retry number n (0 = first retry); -1 when
// it is time to give up (after about 3.5 minutes in all).
int networkRetryDelay(int attempt);
const int kNetworkRetries = 10;
// "rumble.com" from "https://rumble.com/embed/v7h4xv4/?pub=4n85c4".
std::string urlHost(const std::string& url);
void pruneOldJobs(size_t keep);

// Status text of a job waiting for one of `slots` running downloads.
std::string waitingText(int slots);

class JobRunner {
public:
    using UpdateFn = std::function<void(const JobStatus&)>;
    using LogFn = std::function<void(const std::string&)>;

    JobRunner(JobRequest req, UpdateFn onUpdate, LogFn onLog);
    ~JobRunner();

    // Runs the whole pipeline on the calling thread. Returns final status.
    JobStatus run();
    // Thread safe; stops the current step as soon as possible.
    void cancel();

private:
    bool runStep(const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
                 std::string& stderrOut, int& exitCode);
    // runStep, tried again (after a pause, with a countdown in the status)
    // while it fails with a network error. "what" is the status text.
    bool runStepRetrying(const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
                         std::string& stderrOut, int& exitCode, const std::string& what);
    void update();    // writes the status file and reports it (takes statusMutex_)
    void publish();   // the same, statusMutex_ already held
    void fail(const std::string& error);
    void log(const std::string& line);

    JobRequest req_;
    UpdateFn onUpdate_;
    LogFn onLog_;
    JobStatus status_;
    std::atomic<bool> cancelled_{false};
    std::mutex procMutex_;
    Process* current_ = nullptr;
    DownloadSlot* slot_ = nullptr;  // while waiting for a free download slot (procMutex_)
    std::mutex statusMutex_;
    bool waiting_ = false;  // waiting for a slot; the cancel watcher keeps the status file fresh (statusMutex_)
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
};

}  // namespace pmp3
