// Podcast MP3 Downloader - pure logic used by the download pipeline.
// Everything here is free of I/O on child processes so it can be unit tested.
#pragma once

#include "util.h"

#include <string>
#include <vector>

namespace pmp3 {

struct FormatInfo {
    std::string id;
    std::string ext;
    std::string protocol;
    std::string acodec;  // "" = unknown, "none" = no audio
    std::string vcodec;  // "" = unknown, "none" = no video
    double abr = 0;      // audio bitrate kbps, 0 = unknown
    double tbr = 0;
    int height = 0;      // 0 = unknown
    double filesize = 0; // bytes, 0 = unknown
    int languagePreference = -1;  // YouTube: 10 = original audio track, lower = dubbed
    std::string note;             // format_note, e.g. "original (default)", "DRC"

    bool hasAudio() const { return acodec != "none"; }
    bool audioOnly() const { return hasAudio() && vcodec == "none"; }
    // YouTube's "DRC" (dynamic range compressed) copies sound flatter.
    bool isDrc() const;
};

struct VideoInfo {
    std::string id;
    std::string title;
    std::string channel;
    std::string uploadDate;   // YYYYMMDD or ""
    std::string webpageUrl;
    std::string thumbnail;
    std::string description;
    std::string extractor;
    std::string postText;     // X / Telegram: the full text of the post (the title is a short version)
    double duration = 0;      // seconds
    bool isLive = false;
    bool isPlaylist = false;
    std::vector<FormatInfo> formats;
};

// Parses `yt-dlp -J` output. Returns false and sets err on failure.
bool parseVideoInfo(const std::string& json, VideoInfo& info, std::string& err);

// Parses Rumble's own video-info answer (rumble.com/embedJS/u3/?request=video
// &ver=2&v=<id>) that the Edge extension fetched through Edge's connection.
// Fills title/channel/date/duration/thumbnail/page and picks the media URL:
// the audio-only file if Rumble offers one, else the smallest MP4, else HLS.
// wantVideo: pick an MP4 with picture instead (the largest up to 720p).
bool parseRumbleEmbedJson(const std::string& json, VideoInfo& info, std::string& mediaUrl, std::string& err,
                          bool wantVideo = false);

// Picks the best audio with the least video weight:
//  1) an audio-only stream with the highest bitrate, otherwise
//  2) the muxed stream with the best audio, smallest resolution on ties.
// Returns the index into info.formats, or -1 if nothing has audio.
int chooseFormat(const VideoInfo& info);

// "2026-10-18" from "20261018".
std::string prettyDate(const std::string& yyyymmdd);

// Expands {title} {channel} {date} {speed} {speedtag} {id} and sanitizes.
std::string buildFileName(const std::string& tmpl, const VideoInfo& info, double speed);

// Escapes a value for an ffmpeg ";FFMETADATA1" file.
std::string ffmetaEscape(const std::string& value);

struct TagSet {
    std::string title, artist, album, date, year, genre, comment, sourceUrl;
};
TagSet buildTags(const VideoInfo& info, double speed, double volume = 1.0, double balance = 0);
std::string buildFfmetadata(const TagSet& tags);

// Audio filter for the chosen speed ("" for 1.0x).
std::string tempoFilter(double speed, const std::string& engine);
// Full ffmpeg -af chain: speed change, then volume boost with a limiter so
// louder peaks are held just below full scale instead of distorting.
// "" when nothing needs changing.
// balance (see Settings::balance) makes one side louder: the louder side is
// raised and the other lowered by the same amount, so the overall loudness
// stays about the same. Mono sound becomes stereo first.
std::string audioFilter(double speed, const std::string& engine, double volume, double balance = 0);
// ffmpeg filters for the balance alone ("" when even).
std::string balanceFilter(double balance);
// "even", "right 1.5x louder", "left 2x louder"
std::string balanceText(double balance);

// Audio channel debug. side 0 = left, 1 = right: the filter that keeps only
// that channel's sound (in its own ear; the other ear silent).
std::string channelOnlyFilter(int side);
// The ffmpeg filter that measures each channel's loudness, and its result.
extern const char* const kChannelLevelsFilter;
struct ChannelLevel {
    double rmsDb = -200, peakDb = -200;  // -200 = silent ("-inf")
};
std::vector<ChannelLevel> parseChannelLevels(const std::string& ffmpegStderr);
// "Left -33 dB, Right -27 dB" plus a warning when one side is silent or
// much quieter than the other ("" if there are not 2 channels).
std::string describeChannelLevels(const std::vector<ChannelLevel>& levels);
// ffmpeg -vf for MP4 output: the picture sped up to match the sound. "" at 1x.
std::string videoFilter(double speed);
// Size (pixels per side) of the square cover picture put into MP3 files.
constexpr int kCoverSize = 600;
// ffmpeg -vf for the MP3 cover picture: the whole thumbnail fitted into a
// kCoverSize square with black bars (nothing cut off), square pixels so the
// JPEG gets its standard JFIF header, and the colour layout JPEG players expect.
std::string coverFilter();
// yt-dlp format choice for MP4 output: picture up to 720p (H.264 preferred) plus the best sound.
extern const char* const kVideoFormatSelector;
extern const char* const kVideoFormatSort;

// Adds (or replaces) a WOAS "official audio source" URL frame and a COMM
// comment frame in the ID3v2.3/2.4 tag at the start of the file. ffmpeg
// writes "comment" as a TXXX frame, which most phone players ignore.
bool addId3Extras(const fs::path& mp3, const std::string& url, const std::string& comment, std::string& err);

// UTF-8 -> UTF-16LE bytes (with BOM), as ID3 text encoding 1 expects.
std::string utf16WithBom(const std::string& utf8);

// Parses "Duration: 01:02:03.45" from ffmpeg's stderr; -1 if absent.
double parseFfmpegDuration(const std::string& text);

// Progress lines we ask yt-dlp to print with --progress-template.
struct DownloadProgress {
    double downloaded = 0, total = 0, speed = 0, eta = -1;
};
bool parseDownloadProgress(const std::string& line, DownloadProgress& p);

// Parses "out_time_us=123456" from ffmpeg -progress; returns seconds or -1.
double parseFfmpegOutTime(const std::string& line);

// True if the URL looks like something we can handle (http/https).
bool looksLikeUrl(const std::string& s);
// "rumble", "youtube", "x", "telegram", "other".
std::string siteOf(const std::string& url);

// A short, readable title made from the text of a post (X, Telegram): links
// removed, the first line that has words in it, at most maxBytes long (cut
// at a word, with "..." added). Empty if the text has no words.
std::string titleFromPostText(const std::string& text, size_t maxBytes = 100);

// Shortens a title to at most maxBytes, cutting at a word ("..." added).
std::string shortenTitle(const std::string& title, size_t maxBytes);

// The length of a video as the popup shows it before the download, read with
// `yt-dlp --print "%(duration)s\t%(live_status)s"`, e.g. "3725.4\tnot_live"
// or "NA\tis_live". duration is 0 when yt-dlp does not know it.
struct MediaLength {
    double duration = 0;  // seconds
    bool live = false;    // a live stream (or one not started yet): no fixed length
};
// Parses one such line. False if the line is not in that form.
bool parseMediaLengthLine(const std::string& line, MediaLength& out);
// The yt-dlp arguments (after the program path) that print that line.
std::vector<std::string> mediaLengthArgs(const std::string& url);

}  // namespace pmp3
