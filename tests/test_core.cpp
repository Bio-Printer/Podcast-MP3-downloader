// Unit tests for the portable core. Run: pmp3tests  (exit code 0 = all passed)

#include "../src/core/childproc.h"
#include "../src/core/host.h"
#include "../src/core/job.h"
#include "../src/core/media.h"
#include "../src/core/settings.h"
#include "../src/core/util.h"
#include "../src/core/updater.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <thread>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace pmp3;

static int g_failed = 0, g_passed = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) {                                                          \
            ++g_passed;                                                      \
        } else {                                                             \
            ++g_failed;                                                      \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                                     \
    do {                                                                                   \
        auto va = (a);                                                                     \
        auto vb = (b);                                                                     \
        if (va == vb) {                                                                    \
            ++g_passed;                                                                    \
        } else {                                                                           \
            ++g_failed;                                                                    \
            std::ostringstream ss;                                                         \
            ss << va << " != " << vb;                                                      \
            std::printf("FAIL %s:%d  %s == %s  (%s)\n", __FILE__, __LINE__, #a, #b,        \
                        ss.str().c_str());                                                 \
        }                                                                                  \
    } while (0)

static void testSanitize() {
    CHECK_EQ(sanitizeFileName("Hello: World?"), std::string("Hello- World"));
    CHECK_EQ(sanitizeFileName("a/b\\c"), std::string("a-b-c"));
    CHECK_EQ(sanitizeFileName("  trailing dots... "), std::string("trailing dots"));
    CHECK_EQ(sanitizeFileName("CON"), std::string("_CON"));
    CHECK_EQ(sanitizeFileName(""), std::string("podcast"));
    CHECK_EQ(sanitizeFileName("tab\there\nnewline"), std::string("tab here newline"));
    // Multi-byte characters are never cut in half.
    std::string s;
    for (int i = 0; i < 100; ++i) s += "\xC3\xA9";  // é
    std::string r = sanitizeFileName(s, 151);
    CHECK_EQ(r.size(), (size_t)150);
    CHECK_EQ(sanitizeFileName("Emoji \xF0\x9F\x8E\xA7 ok"), std::string("Emoji \xF0\x9F\x8E\xA7 ok"));
}

static void testFormatting() {
    CHECK_EQ(formatSpeed(1.5), std::string("1.5"));
    CHECK_EQ(formatSpeed(1.25), std::string("1.25"));
    CHECK_EQ(formatSpeed(2.0), std::string("2"));
    CHECK_EQ(formatDuration(3723), std::string("1:02:03"));
    CHECK_EQ(formatDuration(65), std::string("1:05"));
    CHECK_EQ(formatBytes(1536), std::string("1.5 KB"));
    CHECK_EQ(prettyDate("20261018"), std::string("2026-10-18"));
    CHECK_EQ(prettyDate(""), std::string(""));
}

static const char* kRumbleLikeJson = R"({
  "id": "v6abc12", "title": "Episode 42: Big News", "channel": "Some Show",
  "upload_date": "20261015", "webpage_url": "https://rumble.com/v6abc12-episode-42.html",
  "thumbnail": "https://example/thumb.jpg", "duration": 3600, "extractor_key": "Rumble",
  "formats": [
    {"format_id": "mp4-1080p", "ext": "mp4", "protocol": "https", "height": 1080, "tbr": 4000},
    {"format_id": "mp4-360p", "ext": "mp4", "protocol": "https", "height": 360, "tbr": 800},
    {"format_id": "hls-240", "ext": "mp4", "protocol": "m3u8_native", "height": 240, "tbr": 500},
    {"format_id": "mp4-240p", "ext": "mp4", "protocol": "https", "height": 240, "tbr": 450},
    {"format_id": "sb0", "ext": "mhtml", "protocol": "mhtml", "acodec": "none", "vcodec": "none"}
  ]})";

static void testParseAndChoose() {
    VideoInfo info;
    std::string err;
    CHECK(parseVideoInfo(std::string("WARNING: something\n") + kRumbleLikeJson, info, err));
    CHECK_EQ(info.title, std::string("Episode 42: Big News"));
    CHECK_EQ(info.channel, std::string("Some Show"));
    CHECK_EQ(info.formats.size(), (size_t)4);  // storyboard dropped
    int i = chooseFormat(info);
    CHECK(i >= 0);
    // Smallest picture, plain https preferred over HLS at the same height.
    if (i >= 0) CHECK_EQ(info.formats[(size_t)i].id, std::string("mp4-240p"));

    // An audio-only stream always wins.
    VideoInfo a;
    CHECK(parseVideoInfo(R"({"id":"x","title":"t","formats":[
        {"format_id":"v","vcodec":"avc1","acodec":"mp4a","height":144},
        {"format_id":"a1","vcodec":"none","acodec":"opus","abr":64},
        {"format_id":"a2","vcodec":"none","acodec":"mp4a","abr":128}]})",
                         a, err));
    CHECK_EQ(a.formats[(size_t)chooseFormat(a)].id, std::string("a2"));

    // Better audio beats smaller picture when bitrates are known.
    VideoInfo b;
    CHECK(parseVideoInfo(R"({"id":"x","title":"t","formats":[
        {"format_id":"small","acodec":"mp4a","abr":48,"height":144},
        {"format_id":"big","acodec":"mp4a","abr":128,"height":720},
        {"format_id":"mute","acodec":"none","vcodec":"avc1","height":100}]})",
                         b, err));
    CHECK_EQ(b.formats[(size_t)chooseFormat(b)].id, std::string("big"));

    // YouTube: original-language, non-DRC track wins over a dubbed or DRC copy.
    VideoInfo yt;
    CHECK(parseVideoInfo(R"J({"id":"x","title":"t","formats":[
        {"format_id":"251-drc","vcodec":"none","acodec":"opus","abr":135,"language_preference":10,"format_note":"original (default), DRC"},
        {"format_id":"251-1","vcodec":"none","acodec":"opus","abr":140,"language_preference":-1,"format_note":"Spanish"},
        {"format_id":"140","vcodec":"none","acodec":"mp4a","abr":129,"language_preference":10,"format_note":"original (default)"},
        {"format_id":"251","vcodec":"none","acodec":"opus","abr":133,"language_preference":10,"format_note":"original (default)"},
        {"format_id":"18","vcodec":"avc1","acodec":"mp4a","height":360}]})J",
                         yt, err));
    CHECK_EQ(yt.formats[(size_t)chooseFormat(yt)].id, std::string("251"));

    VideoInfo none;
    CHECK(parseVideoInfo(R"({"id":"x","title":"t","formats":[{"format_id":"m","acodec":"none","vcodec":"avc1"}]})",
                         none, err));
    CHECK_EQ(chooseFormat(none), -1);

    VideoInfo list;
    CHECK(!parseVideoInfo(R"({"_type":"playlist","entries":[{"_type":"url","url":"x"}]})", list, err));
    CHECK(!parseVideoInfo("not json", list, err));
}

static void testFileName() {
    VideoInfo info;
    info.title = "Episode 42: Big News?";
    info.channel = "Some Show";
    info.uploadDate = "20261015";
    CHECK_EQ(buildFileName("{channel} - {title}{speedtag}", info, 1.5),
             std::string("Some Show - Episode 42- Big News (1.5x)"));
    CHECK_EQ(buildFileName("{channel} - {title}{speedtag}", info, 1.0), std::string("Some Show - Episode 42- Big News"));
    CHECK_EQ(buildFileName(Settings().fileNameTemplate, info, 1.5), std::string("2026-10-15 1.5x Episode 42- Big News"));
    CHECK_EQ(buildFileName(Settings().fileNameTemplate, info, 1.0), std::string("2026-10-15 1x Episode 42- Big News"));
    CHECK_EQ(buildFileName(Settings().fileNameTemplate, info, 1.25), std::string("2026-10-15 1.25x Episode 42- Big News"));
    info.uploadDate.clear();
    CHECK(startsWith(buildFileName(Settings().fileNameTemplate, info, 1.5), nowLocalString().substr(0, 10) + " "));
    info.uploadDate = "20261015";
    CHECK_EQ(buildFileName("{date} {title} [{speed}x]", info, 2.0), std::string("2026-10-15 Episode 42- Big News [2x]"));
}

static void testFfmeta() {
    CHECK_EQ(ffmetaEscape("a=b;c#d\\e"), std::string("a\\=b\\;c\\#d\\\\e"));
    CHECK_EQ(ffmetaEscape("line1\nline2"), std::string("line1\\\nline2"));
    VideoInfo info;
    info.title = "T=1";
    info.channel = "C";
    info.uploadDate = "20261015";
    info.webpageUrl = "https://rumble.com/v1.html";
    std::string m = buildFfmetadata(buildTags(info, 1.5));
    CHECK(startsWith(m, ";FFMETADATA1\n"));
    CHECK(m.find("title=T\\=1\n") != std::string::npos);
    CHECK(m.find("date=2026\n") != std::string::npos);
    CHECK(m.find("SOURCE_URL=https://rumble.com/v1.html\n") != std::string::npos);
    CHECK_EQ(tempoFilter(1.0, "rubberband"), std::string(""));
    CHECK_EQ(tempoFilter(1.5, "rubberband"), std::string("rubberband=tempo=1.5"));
    CHECK_EQ(tempoFilter(1.25, "atempo"), std::string("atempo=1.25"));
    CHECK_EQ(audioFilter(1.5, "rubberband", 1.25), std::string("rubberband=tempo=1.5,volume=1.25,alimiter=limit=0.97:level=0"));
    CHECK_EQ(audioFilter(1.0, "rubberband", 1.0), std::string(""));
    CHECK_EQ(audioFilter(1.0, "atempo", 0.8), std::string("volume=0.8"));
    CHECK(buildTags(info, 1.5, 1.25).comment.find("Volume: 1.25x") != std::string::npos);
    // Left/right balance: ratio 1 + |b|, split evenly between the two sides.
    CHECK_EQ(balanceFilter(0), std::string(""));
    CHECK_EQ(balanceFilter(3), std::string("aformat=channel_layouts=stereo,pan=stereo|c0=0.5000*c0|c1=2.0000*c1"));
    CHECK_EQ(balanceFilter(-3), std::string("aformat=channel_layouts=stereo,pan=stereo|c0=2.0000*c0|c1=0.5000*c1"));
    CHECK_EQ(balanceText(0), std::string("even"));
    CHECK_EQ(balanceText(0.5), std::string("right 1.5x louder"));
    CHECK_EQ(balanceText(-1), std::string("left 2x louder"));
    CHECK_EQ(audioFilter(1.0, "atempo", 1.0, 3),
             std::string("aformat=channel_layouts=stereo,pan=stereo|c0=0.5000*c0|c1=2.0000*c1,alimiter=limit=0.97:level=0"));
    CHECK_EQ(audioFilter(1.5, "atempo", 1.25, -1).find("atempo=1.5,aformat=channel_layouts=stereo,pan="), (size_t)0);
    CHECK(buildTags(info, 1.5, 1.25, 0.5).comment.find("Balance: right 1.5x louder") != std::string::npos);
    CHECK(buildTags(info, 1.5, 1.25, 0).comment.find("Balance") == std::string::npos);
}

static void testProgress() {
    DownloadProgress p;
    CHECK(parseDownloadProgress("[PMP3] 1048576 4194304 NA 524288.5 6", p));
    CHECK_EQ(p.downloaded, 1048576.0);
    CHECK_EQ(p.total, 4194304.0);
    CHECK_EQ(p.eta, 6.0);
    CHECK(parseDownloadProgress("[PMP3] 100 NA 1000 NA NA", p));
    CHECK_EQ(p.total, 1000.0);
    CHECK_EQ(p.eta, -1.0);
    CHECK(!parseDownloadProgress("[download] 10%", p));
    CHECK_EQ(parseFfmpegOutTime("out_time_us=2500000"), 2.5);
    CHECK_EQ(parseFfmpegOutTime("bitrate=1k"), -1.0);
}

static void testUrls() {
    CHECK(looksLikeUrl("https://rumble.com/v6abc-x.html"));
    CHECK(!looksLikeUrl("rumble.com/v6abc"));
    CHECK(!looksLikeUrl("https://a b"));
    CHECK_EQ(siteOf("https://rumble.com/v1.html"), std::string("rumble"));
    CHECK_EQ(siteOf("https://www.youtube.com/watch?v=1"), std::string("youtube"));
    CHECK_EQ(siteOf("https://notrumble.com/x"), std::string("other"));
}

static void testNativeFraming() {
    std::string framed = encodeNativeMessage("{\"cmd\":\"ping\"}");
    CHECK_EQ(framed.size(), (size_t)18);
    CHECK_EQ((int)(unsigned char)framed[0], 14);
    std::istringstream in(framed + framed);
    std::string msg;
    CHECK(readNativeMessage(in, msg));
    CHECK_EQ(msg, std::string("{\"cmd\":\"ping\"}"));
    CHECK(readNativeMessage(in, msg));
    CHECK(!readNativeMessage(in, msg));
    std::string reply = handleHostRequest("{\"cmd\":\"nope\",\"requestId\":7}");
    CHECK(reply.find("\"requestId\":7") != std::string::npos);
    CHECK(reply.find("\"ok\":false") != std::string::npos);
}

static void testClientJobIds() {
    CHECK(validClientJobId("20261203-142233-ab12cd"));
    CHECK(!validClientJobId("../../evil"));
    CHECK(!validClientJobId("a.b-cdefgh"));
    CHECK(!validClientJobId("short"));
}

static void testChannelDebug() {
    CHECK_EQ(channelOnlyFilter(0), std::string("pan=stereo|c0=c0|c1=0*c1"));
    CHECK_EQ(channelOnlyFilter(1), std::string("pan=stereo|c0=0*c0|c1=c1"));
    const std::string out =
        "[Parsed_astats_0 @ 0x55] Channel: 1\n[Parsed_astats_0 @ 0x55] Peak level dB: -26.72\n"
        "[Parsed_astats_0 @ 0x55] RMS level dB: -33.38\n[Parsed_astats_0 @ 0x55] Channel: 2\n"
        "[Parsed_astats_0 @ 0x55] Peak level dB: -inf\r\n[Parsed_astats_0 @ 0x55] RMS level dB: -inf\n";
    auto lv = parseChannelLevels(out);
    CHECK_EQ(lv.size(), (size_t)2);
    CHECK_EQ(lv[0].rmsDb, -33.38);
    CHECK_EQ(lv[1].peakDb, -200.0);
    CHECK_EQ(describeChannelLevels(lv), std::string("Left -33 dB, Right silent - the RIGHT channel has no sound"));
    lv[1] = {-50.2, -40};
    CHECK_EQ(describeChannelLevels(lv), std::string("Left -33 dB, Right -50 dB - the right channel is 17 dB quieter"));
    lv[1] = {-30.4, -20};
    CHECK_EQ(describeChannelLevels(lv), std::string("Left -33 dB, Right -30 dB"));
    CHECK_EQ(describeChannelLevels({}), std::string(""));
    Settings s;
    CHECK(!s.channelDebug);
    applySettingsJson(s, R"({"channelDebug": true})");
    CHECK(s.channelDebug);
    CHECK(settingsToJson(s).find("\"channelDebug\": true") != std::string::npos);
    JobStatus j, r;
    j.id = "20261206-120000-abcdef";
    j.channelDebug = true;
    j.channelLevels = "Left -33 dB, Right -30 dB";
    CHECK(jobStatusFromJson(jobStatusToJson(j), r));
    CHECK(r.channelDebug);
    CHECK_EQ(r.channelLevels, j.channelLevels);
}

static void testNetworkErrors() {
    // The error from a network switch on Windows (name lookup failed).
    CHECK(isNetworkError("ERROR: [RumbleEmbed] v7h4xv4: Unable to download JSON metadata: HTTPSConnection("
                         "host='rumble.com', port=443): Failed to resolve 'rumble.com' ([Errno 11001] getaddrinfo "
                         "failed) (caused by TransportError(...))"));
    CHECK(isNetworkError("ERROR: [generic] Unable to download webpage: <urlopen error [Errno 111] Connection refused>"));
    CHECK(isNetworkError("ERROR: unable to download video data: The read operation timed out"));
    CHECK(isNetworkError("[Errno 10054] An existing connection was forcibly closed by the remote host"));
    CHECK(isNetworkError("ERROR: unable to download video data: HTTP Error 503: Service Unavailable"));
    CHECK(isNetworkError("Temporary failure in name resolution"));
    CHECK(!isNetworkError("ERROR: [youtube] abc: Sign in to confirm you're not a bot"));
    CHECK(!isNetworkError("ERROR: unable to download video data: HTTP Error 403: Forbidden"));
    CHECK(!isNetworkError("ERROR: [generic] Got HTTP Error 503 caused by Cloudflare anti-bot challenge"));
    CHECK(!isNetworkError("ERROR: [youtube] abc: Video unavailable"));
    CHECK(!isNetworkError(""));
    // A page with no video at all (a written article): a clear message instead of yt-dlp's.
    CHECK(isNoVideoPage("WARNING: [generic] Falling back on generic information extractor\n"
                        "ERROR: Unsupported URL: https://www.zerohedge.com/geopolitical/uk-warns-saudis"));
    CHECK(isNoVideoPage("yt-dlp could not read the video (exit code 1): ERROR: Unsupported URL: https://x.org/a"));
    CHECK(isNoVideoPage("ERROR: [generic] Unable to extract: No video formats found!"));
    CHECK(!isNoVideoPage("ERROR: [youtube] abc: Video unavailable"));
    CHECK(!isNoVideoPage("ERROR: [generic] Unable to download webpage: HTTP Error 404: Not Found"));
    CHECK(!isNoVideoPage(""));
    CHECK(std::string(kNoVideoPageText).find("Report to MP3") != std::string::npos);
    int total = 0, n = 0;
    for (; networkRetryDelay(n) >= 0; ++n) total += networkRetryDelay(n);
    CHECK_EQ(n, kNetworkRetries);
    CHECK(total >= 180 && total <= 240);
    CHECK_EQ(networkRetryDelay(0), 3);
    CHECK_EQ(networkRetryDelay(-1), -1);
    CHECK_EQ(urlHost("https://rumble.com/embed/v7h4xv4/?pub=4n85c4"), std::string("rumble.com"));
    CHECK_EQ(urlHost("https://www.YouTube.com/watch?v=x"), std::string("youtube.com"));
    CHECK_EQ(urlHost("http://127.0.0.1:8765/episode.mp4"), std::string("127.0.0.1"));
    CHECK_EQ(urlHost("https://t.me#x"), std::string("t.me"));
}

static void testRumbleEmbed() {
    const char* sample = R"J({"fps":30,"w":1280,"h":720,
      "u":{"tar":{"url":"https://hugh.cdn.rumble.cloud/video/x/YtX7A.caa.tar?r_file=chunklist.m3u8"},
           "timeline":{"url":"https://hugh.cdn.rumble.cloud/video/x/YtX7A.Faa.mp4"},
           "audio":{"url":"https://hugh.cdn.rumble.cloud/video/x/YtX7A.Gaa.aac","meta":{"bitrate":196}},
           "hls":{"url":"https://rumble.com/hls-vod/5e_G1c920x8/playlist.m3u8"}},
      "i":"https://hugh.cdn.rumble.cloud/video/x/YtX7A.qR4e-small.jpg",
      "l":"/v7h19te-josh-reid-end-time-alert-10.18.26.html",
      "title":"Josh Reid: End-Time ALERT 10.18.26 - The War On Energy &amp; What’s Coming",
      "author":{"name":"Juan O' Savin","url":"https://rumble.com/c/JuanOSavinIntel"},
      "duration":4442,"pubDate":"2026-10-18T13:20:08+00:00","vid":448220156,"live":0})J";
    VideoInfo info;
    std::string url, err;
    CHECK(parseRumbleEmbedJson(sample, info, url, err));
    CHECK_EQ(url, std::string("https://hugh.cdn.rumble.cloud/video/x/YtX7A.Gaa.aac"));
    CHECK_EQ(info.title, std::string("Josh Reid: End-Time ALERT 10.18.26 - The War On Energy & What\xE2\x80\x99s Coming"));
    CHECK_EQ(info.channel, std::string("Juan O' Savin"));
    CHECK_EQ(info.uploadDate, std::string("20261018"));
    CHECK_EQ(info.duration, 4442.0);
    CHECK_EQ(info.webpageUrl, std::string("https://rumble.com/v7h19te-josh-reid-end-time-alert-10.18.26.html"));
    CHECK(endsWith(info.thumbnail, ".jpg"));
    // No audio-only file: the smallest MP4.
    CHECK(parseRumbleEmbedJson(R"({"title":"t","ua":{"mp4":{"720":{"url":"https://c/720.mp4"},"240":{"url":"https://c/240.mp4"}}}})",
                               info, url, err));
    CHECK_EQ(url, std::string("https://c/240.mp4"));
    // MP4 (video) wanted: the largest picture up to 720p, never the audio-only file.
    const char* withVideo = R"({"title":"t","u":{"audio":{"url":"https://c/a.aac"},"hls":{"url":"https://c/h.m3u8"}},
      "ua":{"mp4":{"1080":{"url":"https://c/1080.mp4"},"720":{"url":"https://c/720.mp4"},"480":{"url":"https://c/480.mp4"}}}})";
    CHECK(parseRumbleEmbedJson(withVideo, info, url, err, true));
    CHECK_EQ(url, std::string("https://c/720.mp4"));
    CHECK(parseRumbleEmbedJson(withVideo, info, url, err, false));
    CHECK_EQ(url, std::string("https://c/a.aac"));
    CHECK(parseRumbleEmbedJson(R"({"title":"t","ua":{"mp4":{"1080":{"url":"https://c/1080.mp4"}}}})", info, url, err, true));
    CHECK_EQ(url, std::string("https://c/1080.mp4"));
    CHECK(parseRumbleEmbedJson(sample, info, url, err, true));  // only HLS besides the audio
    CHECK_EQ(url, std::string("https://rumble.com/hls-vod/5e_G1c920x8/playlist.m3u8"));
    CHECK_EQ(videoFilter(1.0), std::string(""));
    CHECK_EQ(videoFilter(1.5), std::string("setpts=PTS/1.5"));
    CHECK_EQ(coverFilter(), std::string("scale=600:600:force_original_aspect_ratio=decrease:flags=lanczos,"
                                        "pad=600:600:(ow-iw)/2:(oh-ih)/2:color=black,setsar=1,format=yuvj420p"));
    CHECK_EQ(normalizeFormat("MP4"), std::string("mp4"));
    CHECK_EQ(normalizeFormat(""), std::string("mp3"));
    CHECK_EQ(normalizeFormat("wav"), std::string("mp3"));
    CHECK(!parseRumbleEmbedJson(R"({"title":"t","live":1,"u":{"audio":{"url":"x"}}})", info, url, err));
    CHECK(!parseRumbleEmbedJson(R"({"title":"t"})", info, url, err));
    CHECK(!parseRumbleEmbedJson("<html>", info, url, err));
}

static void testCookies() {
    int n = 0;
    std::string t = netscapeCookiesFromJson(R"([
        {"domain":".rumble.com","hostOnly":false,"path":"/","secure":true,"expirationDate":1800000000.5,"name":"cf_clearance","value":"abc"},
        {"domain":"rumble.com","hostOnly":true,"path":"/","secure":false,"name":"sess","value":"x y"},
        {"domain":"rumble.com","name":"bad\tname","value":"v"},
        {"domain":"","name":"nodomain","value":"v"}])", n);
    CHECK_EQ(n, 2);
    CHECK(startsWith(t, "# Netscape HTTP Cookie File\n"));
    CHECK(t.find(".rumble.com\tTRUE\t/\tTRUE\t1800000000\tcf_clearance\tabc\n") != std::string::npos);
    CHECK(t.find("rumble.com\tFALSE\t/\tFALSE\t0\tsess\tx y\n") != std::string::npos);
    CHECK(t.find("bad") == std::string::npos);
    netscapeCookiesFromJson("not json", n);
    CHECK_EQ(n, 0);
}

static void testJobStatusJson() {
    JobStatus s;
    s.id = "20261018-120000-abcdef";
    s.state = JobState::Converting;
    s.title = "Ünïcode title";
    s.percent = 42.5;
    s.balance = -0.5;
    JobStatus r;
    CHECK(jobStatusFromJson(jobStatusToJson(s), r));
    CHECK_EQ(r.title, s.title);
    CHECK(r.state == JobState::Converting);
    CHECK_EQ(r.percent, 42.5);
    CHECK_EQ(r.balance, -0.5);
}

static void testSettings() {
    Settings s;
    applySettingsJson(s, R"({"speed": 9, "bitrateKbps": 160, "tempoEngine": "bogus"})");
    normalizeSettings(s);
    CHECK_EQ(s.speed, 1.5);
    CHECK_EQ(s.bitrateKbps, 160);
    CHECK_EQ(s.tempoEngine, std::string("rubberband"));
    CHECK_EQ(s.volume, 1.25);
    CHECK_EQ(s.autoCloseSeconds, 30);
    applySettingsJson(s, R"({"autoCloseSeconds": 8})");
    normalizeSettings(s);
    CHECK_EQ(s.autoCloseSeconds, 30);
    applySettingsJson(s, R"({"volume": 1.5})");
    normalizeSettings(s);
    CHECK_EQ(s.volume, 1.5);
    applySettingsJson(s, R"({"volume": 50})");
    normalizeSettings(s);
    CHECK_EQ(s.volume, 1.25);
    CHECK_EQ(s.balance, 0.0);
    applySettingsJson(s, R"({"balance": -1.234})");
    normalizeSettings(s);
    CHECK_EQ(s.balance, -1.23);
    CHECK(settingsToJson(s).find("\"balance\": -1.23") != std::string::npos);
    applySettingsJson(s, R"({"balance": 7})");
    normalizeSettings(s);
    CHECK_EQ(s.balance, 0.0);
    CHECK(!s.outputDir.empty());
    CHECK(toPath(s.outputDir) == defaultOutputDir());
    // Downloads at once: default 3, 1..15.
    CHECK_EQ(Settings().maxParallel, 3);
    applySettingsJson(s, R"({"maxParallel": 6})");
    normalizeSettings(s);
    CHECK_EQ(s.maxParallel, 6);
    CHECK(settingsToJson(s).find("\"maxParallel\": 6") != std::string::npos);
    CHECK_EQ(requestFromSettings(s, "https://example.com/v").maxParallel, 6);
    applySettingsJson(s, R"({"maxParallel": 0})");
    normalizeSettings(s);
    CHECK_EQ(s.maxParallel, 3);
    applySettingsJson(s, R"({"maxParallel": 40})");
    normalizeSettings(s);
    CHECK_EQ(s.maxParallel, 3);
    applySettingsJson(s, R"({"maxParallel": 15})");
    normalizeSettings(s);
    CHECK_EQ(s.maxParallel, 15);
    Settings old;
    old.fileNameTemplate = "{channel} - {title}{speedtag}";
    normalizeSettings(old);
    CHECK_EQ(old.fileNameTemplate, Settings().fileNameTemplate);
    old.fileNameTemplate = "{date} {channel} - {title}{speedtag}";  // default before 0.1.21
    normalizeSettings(old);
    CHECK_EQ(old.fileNameTemplate, std::string("{date} {speed}x {title}"));
    old.fileNameTemplate = "{date} {speed}x {channel} - {title}";  // default of 0.1.21
    normalizeSettings(old);
    CHECK_EQ(old.fileNameTemplate, std::string("{date} {speed}x {title}"));
    JobStatus two;
    two.id = "x";
    two.speed = 1.25;
    two.speed2 = 1.5;
    two.speed3 = 1.75;
    JobStatus back;
    CHECK(jobStatusFromJson(jobStatusToJson(two), back));
    CHECK_EQ(back.speed2, 1.5);
    CHECK_EQ(back.speed3, 1.75);
}

// Builds a tiny file with an ID3v2.3 tag and checks the WOAS frame.
static void testId3() {
    fs::path p = fs::temp_directory_path() / ("pmp3-id3-test-" + randomHex(6) + ".mp3");
    {
        std::ofstream f(p, std::ios::binary);
        const char tit2[] = {'T', 'I', 'T', '2', 0, 0, 0, 3, 0, 0, 0, 'H', 'i'};
        unsigned char hdr[10] = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, (unsigned char)(sizeof(tit2) + 20)};
        f.write((const char*)hdr, 10);
        f.write(tit2, sizeof(tit2));
        std::string pad(20, '\0');
        f.write(pad.data(), (std::streamsize)pad.size());
        f << "AUDIODATA";
    }
    std::string err;
    CHECK(addId3Extras(p, "https://rumble.com/v1-é.html", "first", err));
    CHECK(addId3Extras(p, "https://rumble.com/v2.html", "Söurce", err));  // replaces, not duplicates
    std::string data;
    CHECK(readTextFile(p, data));
    CHECK(data.find("WOAS") != std::string::npos);
    CHECK(data.find("https://rumble.com/v2.html") != std::string::npos);
    CHECK(data.find("v1-") == std::string::npos);
    CHECK(data.find("TIT2") != std::string::npos);
    CHECK(endsWith(data, "AUDIODATA"));
    CHECK(data.find("COMM") != std::string::npos);
    CHECK(data.find("COMM") == data.rfind("COMM"));
    CHECK(data.find(utf16WithBom("S\xC3\xB6urce")) != std::string::npos);
    CHECK_EQ(utf16WithBom("A\xF0\x9F\x8E\xA7"), std::string("\xFF\xFE" "A\0" "\x3C\xD8\xA7\xDF", 8));
    CHECK_EQ(parseFfmpegDuration("  Duration: 01:02:03.50, start"), 3723.5);
    std::error_code ec;
    fs::remove(p, ec);
}

static void testPosts() {
    // X: yt-dlp's title is "Name - text..."; the description has the full text and a t.co link.
    VideoInfo info;
    std::string err;
    CHECK(parseVideoInfo(R"J({"id":"2116654931448922495","title":"Team Joe - This is the clip everyone is talking about. Watc...",
        "description":"This is the clip everyone is talking about.   Watch to the end!\n\nMore: https://t.co/AbCdEf123",
        "uploader":"Team Joe","uploader_id":"teameffujoe","upload_date":"20261030","extractor_key":"Twitter",
        "webpage_url":"https://twitter.com/teameffujoe/status/2116654931448922495",
        "formats":[{"format_id":"hls-audio-128000-Audio","ext":"mp4","acodec":"mp4a.40.2","vcodec":"none","abr":128,"protocol":"m3u8_native"},
                   {"format_id":"http-832","ext":"mp4","acodec":"mp4a","vcodec":"avc1","height":360,"tbr":832,"protocol":"https"}]})J",
                         info, err));
    CHECK_EQ(info.title, std::string("This is the clip everyone is talking about. Watch to the end!"));
    CHECK_EQ(info.channel, std::string("Team Joe"));
    CHECK(info.postText.find("https://t.co/AbCdEf123") != std::string::npos);
    CHECK(buildTags(info, 1.5, 1.0).comment.find("This is the clip everyone is talking about.   Watch to the end!") == 0);
    CHECK_EQ(buildFileName("{date} {channel} - {title}{speedtag}", info, 1.5),
             std::string("2026-10-30 Team Joe - This is the clip everyone is talking about. Watch to the end! (1.5x)"));
    CHECK(chooseFormat(info) == 0);

    // Telegram: the title is the whole message; first line with words, no links, shortened at a word.
    VideoInfo tg;
    CHECK(parseVideoInfo(R"J({"id":"54104","title":"x","channel":"Professor Patriot","channel_id":"professor_patriot_official",
        "description":"🔥🔥🔥\nhttps://x.com/teameffujoe/status/2116654931448922495\nTHIS is what they don't want you to see about the election results in several states and counties across the country",
        "upload_date":"20261031","extractor_key":"TelegramEmbed","formats":[{"format_id":"0","ext":"mp4","url":"https://cdn/x.mp4"}]})J",
                         tg, err));
    // (the emoji-only first line is skipped)
    CHECK_EQ(tg.title, std::string("THIS is what they don't want you to see about the election results in several states and counties..."));
    CHECK_EQ(titleFromPostText("🔥🔥🔥\n"), std::string("🔥🔥🔥"));
    CHECK_EQ(titleFromPostText("Видео: новости дня"), std::string("Видео: новости дня"));
    CHECK_EQ(titleFromPostText("https://t.co/x\n  \nHello   world  https://t.co/y"), std::string("Hello world"));
    CHECK_EQ(titleFromPostText("https://only.link/here"), std::string(""));
    std::string longText = "THIS is what they don't want you to see about the election results in several states and counties across the country";
    std::string shortT = titleFromPostText(longText, 60);
    CHECK(shortT.size() <= 60);
    CHECK_EQ(shortT, std::string("THIS is what they don't want you to see about the..."));
    // A post without any text gets "Telegram post <id>".
    VideoInfo empty;
    CHECK(parseVideoInfo(R"J({"id":"77","title":"","description":"","extractor_key":"TelegramEmbed","formats":[{"format_id":"0","ext":"mp4"}]})J",
                         empty, err));
    CHECK_EQ(empty.title, std::string("Telegram post 77"));
    // Long titles are shortened so the speed tag survives.
    VideoInfo lt;
    lt.title = std::string(200, 'a');
    lt.channel = "C";
    lt.uploadDate = "20260101";
    std::string fn = buildFileName("{date} {channel} - {title}{speedtag}", lt, 2.0);
    CHECK(endsWith(fn, "... (2x)"));

    CHECK_EQ(siteOf("https://x.com/a/status/1"), std::string("x"));
    CHECK_EQ(siteOf("https://mobile.twitter.com/a/status/1"), std::string("x"));
    CHECK_EQ(siteOf("https://t.me/professor_patriot_official/54104"), std::string("telegram"));
    CHECK_EQ(siteOf("https://notx.com/a"), std::string("other"));
}

static void testUpdater() {
    CHECK(compareVersions("0.1.20", "0.1.19") > 0);
    CHECK(compareVersions("0.1.9", "0.1.10") < 0);
    CHECK(compareVersions("v2.5.6", "2.5.6") == 0);
    CHECK(compareVersions("2026.10.22", "2026.11.20") < 0);
    CHECK(compareVersions("2026.11.20.123456", "2026.11.20") > 0);
    CHECK(compareVersions("1.0", "1.0.0") == 0);
    CHECK(ffmpegBuildDate("N-121234-gabcdef0123-20261101") == 20261101);
    CHECK(ffmpegBuildDate("7.1") == 0);
    CHECK(ffmpegBuildDate("") == 0);
    CHECK(httpDateToYmd("Fri, 27 Nov 2026 14:15:04 GMT") == 20261127);
    CHECK(httpDateToYmd("garbage") == 0);
    CHECK(daysBetween(20261101, 20261127) == 26);
    CHECK(daysBetween(20251231, 20260101) == 1);
    CHECK(daysBetween(20260301, 20260228) == -1);
    std::string hdr =
        "HTTP/1.1 302 Found\r\nLast-Modified: Mon, 01 Jan 2024 00:00:00 GMT\r\nLocation: x\r\n\r\n"
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nlast-modified: Fri, 27 Nov 2026 14:15:04 GMT\r\n\r\n";
    CHECK(lastModifiedHeader(hdr) == "Fri, 27 Nov 2026 14:15:04 GMT");
    CHECK(lastModifiedHeader("HTTP/1.1 200 OK\r\n\r\n").empty());
    AppRelease r;
    std::string why;
    const char* rel =
        R"J({"version":"0.1.21","build":"20261201-1000","versionFull":"0.1.21 (build 20261201-1000)",)J"
        R"J("win64":{"file":"PodcastMP3-app-v0.1.21-win64.zip","size":1234}})J";
    CHECK(parseAppRelease(rel, "win64", r, why));
    CHECK(r.file == "PodcastMP3-app-v0.1.21-win64.zip" && r.size == 1234);
    CHECK(appReleaseIsNewer(r, "0.1.20", "20261128-1500"));
    CHECK(!appReleaseIsNewer(r, "0.1.21", "20261201-1000"));
    CHECK(appReleaseIsNewer(r, "0.1.21", "20261130-0900"));
    CHECK(!appReleaseIsNewer(r, "0.1.22", "20261101-0900"));
    CHECK(!parseAppRelease(rel, "linux-x64", r, why));
    CHECK(!parseAppRelease(R"({"version":"1","win64":{"file":"../evil.zip"}})", "win64", r, why));
    CHECK(!parseAppRelease("not json", "win64", r, why));
}

static void testMediaLength() {
    MediaLength m;
    CHECK(parseMediaLengthLine("3725.4\tnot_live", m));
    CHECK(std::fabs(m.duration - 3725.4) < 1e-9 && !m.live);
    CHECK(parseMediaLengthLine("  61\tnot_live\r\n", m));
    CHECK(m.duration == 61 && !m.live);
    CHECK(parseMediaLengthLine("NA\tis_live", m));
    CHECK(m.duration == 0 && m.live);
    CHECK(parseMediaLengthLine("7200\tis_upcoming", m));
    CHECK(m.duration == 0 && m.live);
    CHECK(parseMediaLengthLine("NA\tNA", m));
    CHECK(m.duration == 0 && !m.live);
    CHECK(parseMediaLengthLine("1800\twas_live", m));
    CHECK(m.duration == 1800 && !m.live);
    CHECK(!parseMediaLengthLine("[youtube] abc: Downloading webpage", m));
    CHECK(!parseMediaLengthLine("12abc\tnot_live", m));
    CHECK(!parseMediaLengthLine("-5\tnot_live", m));
    CHECK(!parseMediaLengthLine("", m));
    auto a = mediaLengthArgs("https://youtu.be/x");
    CHECK(!a.empty() && a.back() == "https://youtu.be/x");
    CHECK(std::find(a.begin(), a.end(), "--skip-download") != a.end());
    // The host rejects anything that is not a web address before running yt-dlp.
    CHECK(handleHostRequest(R"({"cmd":"probe","url":"--exec calc"})").find("Not a web address") != std::string::npos);
}

static ScreenRect R(int l, int t, int r, int b) {
    ScreenRect x;
    x.left = l;
    x.top = t;
    x.right = r;
    x.bottom = b;
    return x;
}

static void testCornerPlacement() {
    const ScreenRect mon = R(0, 0, 1920, 1080);
    // Normal taskbar at the bottom: work area already ends above it.
    ScreenRect r = cornerPlacement(mon, R(0, 0, 1920, 1032), {R(0, 1032, 1920, 1080)}, 520, 200, 24);
    CHECK_EQ(r.left, 1920 - 520 - 24);
    CHECK_EQ(r.bottom, 1032 - 24);
    CHECK_EQ(r.right - r.left, 520);
    CHECK_EQ(r.bottom - r.top, 200);
    // Auto-hide taskbar, hidden (2 px left on screen): work area = whole screen,
    // but the window still stays clear of the bar's full height.
    r = cornerPlacement(mon, mon, {R(0, 1078, 1920, 1126)}, 520, 200, 24);
    CHECK_EQ(r.bottom, 1080 - 48 - 24);
    // Auto-hide taskbar while shown.
    r = cornerPlacement(mon, mon, {R(0, 1032, 1920, 1080)}, 520, 200, 24);
    CHECK_EQ(r.bottom, 1032 - 24);
    // Taskbar at the top or on the left: the bottom-right corner is free.
    r = cornerPlacement(mon, R(0, 48, 1920, 1080), {R(0, 0, 1920, 48)}, 520, 200, 24);
    CHECK_EQ(r.bottom, 1080 - 24);
    CHECK_EQ(r.right, 1920 - 24);
    // Taskbar on the right (auto-hide): keep left of it.
    r = cornerPlacement(mon, mon, {R(1918, 0, 1980, 1080)}, 520, 200, 24);
    CHECK_EQ(r.right, 1920 - 62 - 24);
    CHECK_EQ(r.bottom, 1080 - 24);
    // A taskbar on another monitor is ignored.
    r = cornerPlacement(mon, mon, {R(1920, 1032, 3840, 1080)}, 520, 200, 24);
    CHECK_EQ(r.bottom, 1080 - 24);
    // Second monitor to the right, 150% scale, with its own taskbar.
    const ScreenRect mon2 = R(1920, -200, 1920 + 2560, -200 + 1440);
    r = cornerPlacement(mon2, R(1920, -200, 4480, 1168), {R(1920, 1168, 4480, 1240)}, 780, 300, 36);
    CHECK_EQ(r.right, 4480 - 36);
    CHECK_EQ(r.bottom, 1168 - 36);
    // Bad work area data falls back to the monitor.
    r = cornerPlacement(mon, R(0, 0, 0, 0), {}, 520, 200, 24);
    CHECK_EQ(r.bottom, 1080 - 24);
    // Window bigger than the screen: top-left stays on the monitor.
    r = cornerPlacement(mon, R(0, 0, 1920, 1032), {}, 2500, 1500, 24);
    CHECK_EQ(r.left, 0);
    CHECK_EQ(r.top, 0);
}

// Waits up to ~5 s for pred().
template <class F>
static bool eventually(F pred) {
    for (int i = 0; i < 250; ++i) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return pred();
}

static void testDownloadSlots() {
#ifndef _WIN32
    // Private data folder, so a real Podcast MP3 on this machine is not involved.
    const char* oldData = std::getenv("XDG_DATA_HOME");
    const std::string keepData = oldData ? oldData : "";
    fs::path dir = fs::temp_directory_path() / ("pmp3-slots-" + newJobId());
    fs::create_directories(dir);
    setenv("XDG_DATA_HOME", pathToUtf8(dir).c_str(), 1);

    // Tools run at nice 10 unless told otherwise.
    {
        std::string out, err;
        const int base = std::atoi([] {
            std::string o, e;
            Process p;
            p.setLowPriority(false);
            if (!p.start({"nice"}, e)) return std::string("-100");
            std::string line;
            while (p.readLine(line)) o += line;
            p.wait();
            return o;
        }().c_str());
        CHECK(base >= 0);
        CHECK_EQ(runCapture({"nice"}, out, err), 0);
        CHECK_EQ(std::atoi(out.c_str()), std::min(19, base + 10));
    }

    CHECK(startsWith(waitingText(3), "Waiting: 3 downloads are running"));
    CHECK(startsWith(waitingText(1), "Waiting: another download is running"));
    {
        DownloadSlot a, b, c;
        CHECK(a.tryAcquire(2));
        CHECK(a.held());
        CHECK(b.tryAcquire(2));
        CHECK(!c.tryAcquire(2));  // both taken
        CHECK(!c.held());
        CHECK(c.tryAcquire(3));   // a higher limit has room
        c.release();
        b.release();
        CHECK(c.tryAcquire(2));   // b's slot is free again
        // A waiting acquire() ends when a slot frees up ...
        std::atomic<bool> got{false};
        std::thread t([&] { got = b.acquire(2); });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(!got);
        a.release();
        t.join();
        CHECK(got);
        CHECK(b.held());
        // ... or when it is woken (cancel).
        DownloadSlot d;
        std::atomic<int> result{-1};
        std::thread t2([&] { result = d.acquire(2) ? 1 : 0; });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK_EQ(result.load(), -1);
        d.wake();
        t2.join();
        CHECK_EQ(result.load(), 0);
        CHECK(!d.held());
    }

    // A job with all slots taken waits ("Waiting: ..."), and can be cancelled.
    {
        DownloadSlot busy;
        CHECK(busy.tryAcquire(1));
        JobRequest req;
        req.id = newJobId();
        req.url = "https://example.invalid/video";
        req.outputDir = pathToUtf8(dir / "out");
        req.maxParallel = 1;
        std::mutex m;
        std::vector<JobStatus> seen;
        JobRunner runner(req, [&](const JobStatus& s) {
            std::lock_guard<std::mutex> lock(m);
            seen.push_back(s);
        }, nullptr);
        JobStatus final;
        std::thread t([&] { final = runner.run(); });
        CHECK(eventually([&] {
            std::lock_guard<std::mutex> lock(m);
            return !seen.empty() && seen.back().state == JobState::Queued &&
                   startsWith(seen.back().message, "Waiting: another download");
        }));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        {
            std::lock_guard<std::mutex> lock(m);
            CHECK(seen.back().state == JobState::Queued);  // still waiting
        }
        runner.cancel();
        t.join();
        CHECK(final.state == JobState::Cancelled);
    }
    // Once the slot is free the job goes on (here it fails at once: the
    // address cannot be reached, or yt-dlp is missing).
    {
        auto busy = std::make_unique<DownloadSlot>();
        CHECK(busy->tryAcquire(1));
        JobRequest req;
        req.id = newJobId();
        req.url = "https://example.invalid/video";
        req.outputDir = pathToUtf8(dir / "out");
        req.maxParallel = 1;
        std::atomic<bool> queued{false};
        JobRunner runner(req, [&](const JobStatus& s) {
            if (s.state == JobState::Queued) queued = true;
        }, nullptr);
        JobStatus final;
        std::thread t([&] { final = runner.run(); });
        CHECK(eventually([&] { return queued.load(); }));
        busy.reset();  // the other download ends
        // Gives up quickly unless a network retry starts; cancel to be sure.
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        runner.cancel();
        t.join();
        CHECK(final.state == JobState::Failed || final.state == JobState::Cancelled);
        std::string log;
        CHECK(readTextFile(logsDir() / (req.id + ".log"), log));
        CHECK(log.find("Starting after waiting") != std::string::npos);
        // ... and gave its slot back.
        DownloadSlot after;
        CHECK(after.tryAcquire(1));
    }

    if (oldData)
        setenv("XDG_DATA_HOME", keepData.c_str(), 1);
    else
        unsetenv("XDG_DATA_HOME");
    std::error_code ec;
    fs::remove_all(dir, ec);
#endif
}

int main() {
    testDownloadSlots();
    testCornerPlacement();
    testMediaLength();
    testChannelDebug();
    testNetworkErrors();
    testClientJobIds();
    testSanitize();
    testFormatting();
    testParseAndChoose();
    testFileName();
    testFfmeta();
    testProgress();
    testUrls();
    testNativeFraming();
    testJobStatusJson();
    testCookies();
    testRumbleEmbed();
    testPosts();
    testUpdater();
    testSettings();
    testId3();
    std::printf("%d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
