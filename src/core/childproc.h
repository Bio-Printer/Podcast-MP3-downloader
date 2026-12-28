// Podcast MP3 Downloader - child process control (yt-dlp, ffmpeg).
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pmp3 {

// Runs a child program with stdin connected to the null device, stdout
// readable line by line and stderr collected in the background. The whole
// process tree (yt-dlp.exe spawns a second process) can be killed.
class Process {
public:
    Process();
    ~Process();
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // Tools run at low priority unless told otherwise: on Windows idle CPU
    // priority (also for every program the tool starts; they are all kept in
    // one job object), low disk and low memory priority; on Linux nice 10.
    // Downloads then never make the computer, Edge or the progress windows
    // sluggish. Call setLowPriority(false) before start() for quick work the
    // user is waiting for (e.g. the popup's "MP3 length" lookup).
    void setLowPriority(bool low);

    // args[0] is the program path. Returns false and sets err on failure.
    bool start(const std::vector<std::string>& args, std::string& err);

    // Blocks until a complete line (without the line ending) is available.
    // Carriage returns also end a line. Returns false at end of output.
    bool readLine(std::string& line);

    // Waits for the process to exit and returns its exit code.
    int wait();

    // Kills the process and all its children. Safe to call from any thread.
    void kill();

    // The last ~64 KB written to stderr.
    std::string stderrText();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Convenience: run to completion, capture all stdout.
int runCapture(const std::vector<std::string>& args, std::string& out, std::string& err);

// Gives the calling process above-normal CPU priority (Windows), for the
// windows the user clicks and the helper Edge talks to. Their own work is
// light; the heavy work runs in low-priority child processes.
void raiseOwnPriority();

// One of the "downloads at once" slots shared by every Podcast MP3 process
// of this user (the progress windows, the desktop app, the helper). A job
// takes a slot before it starts and gives it back when it ends; when all
// are taken it waits. Slots are named mutexes on Windows and locked files
// on Linux, so a job that crashes frees its slot. Waiting jobs get a free
// slot in the order they started waiting (Windows).
class DownloadSlot {
public:
    DownloadSlot();
    ~DownloadSlot();  // gives the slot back
    DownloadSlot(const DownloadSlot&) = delete;
    DownloadSlot& operator=(const DownloadSlot&) = delete;

    // Takes one of the first `limit` slots without waiting.
    bool tryAcquire(int limit);
    // Waits until one of the first `limit` slots is free and takes it.
    // Returns false (without a slot) once wake() is called. On Windows the
    // slot must be given back by the same thread that took it.
    bool acquire(int limit);
    // Ends a waiting acquire() (thread safe), e.g. when the job is cancelled.
    void wake();
    void release();
    bool held() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Launch a program that keeps running after we exit (no handles shared).
bool spawnDetached(const std::vector<std::string>& args, std::string& err, bool hideWindow = false);

#ifdef _WIN32
// Quote one argument the way CommandLineToArgvW / the MSVC runtime expect.
std::string quoteWindowsArg(const std::string& arg);
#endif

}  // namespace pmp3
