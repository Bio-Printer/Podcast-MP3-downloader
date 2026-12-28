#include "media.h"

#include "nlohmann/json.hpp"
#include "version.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace pmp3 {

using json = nlohmann::json;

static std::string str(const json& j, const char* key) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return std::string();
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<long long>());
    if (it->is_number()) return std::to_string(it->get<double>());
    return std::string();
}

static double num(const json& j, const char* key) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return 0;
    return it->get<double>();
}

bool parseVideoInfo(const std::string& text, VideoInfo& info, std::string& err) {
    // yt-dlp may print warnings before the JSON; start at the first '{'.
    size_t start = text.find('{');
    if (start == std::string::npos) {
        err = "yt-dlp returned no video information.";
        return false;
    }
    json j = json::parse(text.begin() + (std::ptrdiff_t)start, text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        err = "Could not read the video information returned by yt-dlp.";
        return false;
    }
    std::string type = str(j, "_type");
    if (type == "playlist" || type == "multi_video") {
        // A page with several videos: use the first real entry.
        auto it = j.find("entries");
        if (it != j.end() && it->is_array() && !it->empty() && (*it)[0].is_object() &&
            (*it)[0].contains("formats")) {
            info.isPlaylist = true;
            json first = (*it)[0];
            j = first;
        } else {
            err = "This page is a list of videos, not a single video. Open the video itself and try again.";
            return false;
        }
    }
    info.id = str(j, "id");
    info.title = str(j, "title");
    if (info.title.empty()) info.title = str(j, "fulltitle");
    info.channel = str(j, "channel");
    if (info.channel.empty()) info.channel = str(j, "uploader");
    if (info.channel.empty()) info.channel = str(j, "uploader_id");
    info.uploadDate = str(j, "upload_date");
    if (info.uploadDate.empty()) info.uploadDate = str(j, "release_date");
    info.webpageUrl = str(j, "webpage_url");
    info.thumbnail = str(j, "thumbnail");
    info.description = str(j, "description");
    info.extractor = str(j, "extractor_key");
    info.duration = num(j, "duration");
    info.isLive = j.value("is_live", false) == true;

    auto fit = j.find("formats");
    if (fit != j.end() && fit->is_array()) {
        for (const auto& f : *fit) {
            if (!f.is_object()) continue;
            FormatInfo fi;
            fi.id = str(f, "format_id");
            fi.ext = str(f, "ext");
            fi.protocol = str(f, "protocol");
            fi.acodec = str(f, "acodec");
            fi.vcodec = str(f, "vcodec");
            fi.abr = num(f, "abr");
            fi.tbr = num(f, "tbr");
            fi.height = (int)num(f, "height");
            fi.filesize = num(f, "filesize");
            if (f.contains("language_preference") && f["language_preference"].is_number())
                fi.languagePreference = f["language_preference"].get<int>();
            fi.note = str(f, "format_note");
            if (fi.filesize <= 0) fi.filesize = num(f, "filesize_approx");
            // Storyboards / image tracks are not media we can use.
            if (fi.ext == "mhtml" || startsWith(fi.protocol, "mhtml")) continue;
            if (!fi.id.empty()) info.formats.push_back(fi);
        }
    }
    if (info.formats.empty()) {
        // Single-format result: yt-dlp puts the format fields on the root.
        FormatInfo fi;
        fi.id = str(j, "format_id");
        fi.ext = str(j, "ext");
        fi.protocol = str(j, "protocol");
        fi.acodec = str(j, "acodec");
        fi.vcodec = str(j, "vcodec");
        fi.height = (int)num(j, "height");
        if (!fi.id.empty()) info.formats.push_back(fi);
    }
    // X and Telegram have no titles: yt-dlp uses the post text ("Name - text..."
    // for X, the whole message for Telegram). Make a short title from the text
    // and keep the full text for the comment tag.
    if (info.extractor == "Twitter" || startsWith(info.extractor, "Telegram")) {
        info.postText = trim(info.description);
        std::string t = titleFromPostText(info.postText);
        if (t.empty()) {
            t = info.title;
            if (!info.channel.empty() && startsWith(t, info.channel + " - ")) t = t.substr(info.channel.size() + 3);
            t = titleFromPostText(t);
        }
        info.title = t.empty() ? (info.extractor == "Twitter" ? "X post " : "Telegram post ") + info.id : t;
    }
    if (info.title.empty()) info.title = info.id.empty() ? "Podcast" : info.id;
    return true;
}

std::string shortenTitle(const std::string& title, size_t maxBytes) {
    std::string t = trim(title);
    if (t.size() <= maxBytes) return t;
    size_t cut = maxBytes > 3 ? maxBytes - 3 : maxBytes;
    while (cut > 0 && ((unsigned char)t[cut] & 0xC0) == 0x80) --cut;  // not inside a UTF-8 character
    size_t space = t.rfind(' ', cut);
    if (space != std::string::npos && space > cut / 2) cut = space;
    t = trim(t.substr(0, cut));
    while (!t.empty() && std::string(",;:-").find(t.back()) != std::string::npos) t = trim(t.substr(0, t.size() - 1));
    return t + "...";
}

std::string titleFromPostText(const std::string& text, size_t maxBytes) {
    // Drop links (https://t.co/..., t.me/...), they mean nothing in a file name.
    std::string noLinks;
    for (size_t i = 0; i < text.size();) {
        std::string rest = toLower(text.substr(i, 8));
        if (startsWith(rest, "http://") || startsWith(rest, "https://")) {
            while (i < text.size() && !std::isspace((unsigned char)text[i])) ++i;
            continue;
        }
        noLinks.push_back(text[i++]);
    }
    // Counts letters/digits in a line: ASCII, 2-byte UTF-8 (Latin accents, Greek,
    // Cyrillic, Hebrew, Arabic...) and CJK/kana/Hangul; not emoji or symbols.
    auto letters = [](const std::string& line) {
        int n = 0;
        for (size_t i = 0; i < line.size();) {
            unsigned char c = (unsigned char)line[i];
            if (c < 0x80) {
                if (std::isalnum(c)) ++n;
                ++i;
            } else if ((c & 0xE0) == 0xC0) {
                ++n;
                i += 2;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < line.size()) {
                unsigned cp = ((c & 0x0Fu) << 12) | (((unsigned char)line[i + 1] & 0x3Fu) << 6) |
                              ((unsigned char)line[i + 2] & 0x3Fu);
                if ((cp >= 0x3040 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF)) ++n;
                i += 3;
            } else {
                ++i;
            }
        }
        return n;
    };
    auto tidy = [&](const std::string& line) {
        std::string out;
        bool sp = false;
        for (char c : line) {
            if (std::isspace((unsigned char)c)) {
                sp = true;
                continue;
            }
            if (sp && !out.empty()) out.push_back(' ');
            sp = false;
            out.push_back(c);
        }
        return shortenTitle(out, maxBytes);
    };
    // The first line with words in it; failing that, the first non-empty line (emoji only).
    std::vector<std::string> lines;
    for (size_t start = 0; start <= noLinks.size();) {
        size_t end = noLinks.find('\n', start);
        if (end == std::string::npos) end = noLinks.size();
        lines.push_back(noLinks.substr(start, end - start));
        start = end + 1;
    }
    for (const auto& l : lines)
        if (letters(l) >= 2) return tidy(l);
    for (const auto& l : lines)
        if (!trim(l).empty()) return tidy(l);
    return "";
}

bool FormatInfo::isDrc() const {
    return id.find("-drc") != std::string::npos || toLower(note).find("drc") != std::string::npos;
}

static std::string htmlUnescape(std::string s) {
    static const std::pair<const char*, const char*> named[] = {
        {"&amp;", "&"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"}, {"&lt;", "<"}, {"&gt;", ">"}};
    for (auto& n : named) s = replaceAll(s, n.first, n.second);
    return s;
}

bool parseRumbleEmbedJson(const std::string& text, VideoInfo& info, std::string& mediaUrl, std::string& err,
                          bool wantVideo) {
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) {
        err = "not Rumble video data";
        return false;
    }
    if (j.contains("live") && j["live"].is_number() && j["live"].get<int>() != 0) {
        err = "live stream";
        return false;
    }
    info = VideoInfo();
    info.title = htmlUnescape(str(j, "title"));
    if (j.contains("author") && j["author"].is_object()) info.channel = htmlUnescape(str(j["author"], "name"));
    std::string pub = str(j, "pubDate");  // 2026-10-18T13:20:08+00:00
    if (pub.size() >= 10) info.uploadDate = pub.substr(0, 4) + pub.substr(5, 2) + pub.substr(8, 2);
    info.duration = num(j, "duration");
    info.thumbnail = str(j, "i");
    std::string l = str(j, "l");
    if (startsWith(l, "/")) info.webpageUrl = "https://rumble.com" + l;
    info.id = str(j, "vid");
    info.extractor = "Rumble (via Edge)";

    auto urlAt = [](const json& o) -> std::string {
        return o.is_object() && o.contains("url") && o["url"].is_string() ? o["url"].get<std::string>() : "";
    };
    mediaUrl.clear();
    const json u = j.value("u", json::object()), ua = j.value("ua", json::object());
    if (wantVideo && ua.contains("mp4") && ua["mp4"].is_object()) {
        // The largest picture up to 720p; if there is none, the smallest above.
        int bestLow = 0, bestHigh = 1 << 30;
        std::string low, high;
        for (auto it = ua["mp4"].begin(); it != ua["mp4"].end(); ++it) {
            int h = std::atoi(it.key().c_str());
            std::string url = urlAt(it.value());
            if (url.empty() || h <= 0) continue;
            if (h <= 720 && h > bestLow) bestLow = h, low = url;
            if (h > 720 && h < bestHigh) bestHigh = h, high = url;
        }
        mediaUrl = !low.empty() ? low : high;
    }
    if (!wantVideo && u.contains("audio")) mediaUrl = urlAt(u["audio"]);
    if (mediaUrl.empty() && ua.contains("mp4") && ua["mp4"].is_object()) {
        int best = 1 << 30;
        for (auto it = ua["mp4"].begin(); it != ua["mp4"].end(); ++it) {
            int h = std::atoi(it.key().c_str());
            std::string url = urlAt(it.value());
            if (!url.empty() && h > 0 && h < best) {
                best = h;
                mediaUrl = url;
            }
        }
    }
    if (mediaUrl.empty() && u.contains("mp4")) mediaUrl = urlAt(u["mp4"]);
    if (mediaUrl.empty() && u.contains("hls")) mediaUrl = urlAt(u["hls"]);
    if (mediaUrl.empty()) {
        err = "no downloadable media in Rumble's answer";
        return false;
    }
    if (info.title.empty()) info.title = "Rumble video";
    return true;
}

static int protocolPenalty(const FormatInfo& f) {
    // Plain HTTP downloads are fastest and most reliable; HLS/DASH next.
    if (f.protocol == "https" || f.protocol == "http" || f.protocol.empty()) return 0;
    if (startsWith(f.protocol, "m3u8")) return 1;
    return 2;
}

int chooseFormat(const VideoInfo& info) {
    int best = -1;
    // 1) audio-only streams
    for (int i = 0; i < (int)info.formats.size(); ++i) {
        const auto& f = info.formats[i];
        if (!f.audioOnly()) continue;
        if (best < 0) {
            best = i;
            continue;
        }
        const auto& b = info.formats[best];
        // Original-language track first, then non-DRC, then bitrate.
        if (f.languagePreference != b.languagePreference) {
            if (f.languagePreference > b.languagePreference) best = i;
            continue;
        }
        if (f.isDrc() != b.isDrc()) {
            if (!f.isDrc()) best = i;
            continue;
        }
        double fa = f.abr > 0 ? f.abr : f.tbr, ba = b.abr > 0 ? b.abr : b.tbr;
        if (fa > ba || (fa == ba && protocolPenalty(f) < protocolPenalty(b))) best = i;
    }
    if (best >= 0) return best;

    // 2) muxed streams: best audio bitrate, then smallest picture.
    for (int i = 0; i < (int)info.formats.size(); ++i) {
        const auto& f = info.formats[i];
        if (!f.hasAudio()) continue;
        if (best < 0) {
            best = i;
            continue;
        }
        const auto& b = info.formats[best];
        if (f.abr != b.abr) {
            if (f.abr > b.abr) best = i;
            continue;
        }
        int fh = f.height > 0 ? f.height : 100000, bh = b.height > 0 ? b.height : 100000;
        if (fh != bh) {
            if (fh < bh) best = i;
            continue;
        }
        if (protocolPenalty(f) != protocolPenalty(b)) {
            if (protocolPenalty(f) < protocolPenalty(b)) best = i;
            continue;
        }
        double fs = f.filesize > 0 ? f.filesize : 1e18, bs = b.filesize > 0 ? b.filesize : 1e18;
        if (fs < bs) best = i;
    }
    return best;
}

std::string prettyDate(const std::string& d) {
    if (d.size() == 8 && std::all_of(d.begin(), d.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return d.substr(0, 4) + "-" + d.substr(4, 2) + "-" + d.substr(6, 2);
    return d;
}

std::string buildFileName(const std::string& tmpl, const VideoInfo& info, double speed) {
    std::string channel = info.channel.empty() ? "Unknown channel" : info.channel;
    std::string name = tmpl;
    // (long titles are shortened first so the speed tag at the end survives)
    name = replaceAll(name, "{title}", shortenTitle(info.title, 110));
    name = replaceAll(name, "{channel}", channel);
    // Pages without a publish date get today's date so names still sort.
    std::string date = info.uploadDate.empty() ? nowLocalString().substr(0, 10) : prettyDate(info.uploadDate);
    name = replaceAll(name, "{date}", date);
    name = replaceAll(name, "{id}", info.id);
    name = replaceAll(name, "{speed}", formatSpeed(speed));
    name = replaceAll(name, "{speedtag}", std::fabs(speed - 1.0) < 0.001 ? "" : " (" + formatSpeed(speed) + "x)");
    // Template pieces whose values were empty leave "- -" or "[]" behind.
    name = replaceAll(name, "[]", "");
    name = replaceAll(name, "()", "");
    name = replaceAll(name, " -  - ", " - ");
    return sanitizeFileName(name);
}

std::string ffmetaEscape(const std::string& v) {
    std::string out;
    for (char c : v) {
        if (c == '=' || c == ';' || c == '#' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\\n";
        } else if (c == '\r') {
            continue;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

TagSet buildTags(const VideoInfo& info, double speed, double volume, double balance) {
    TagSet t;
    t.title = info.title;
    t.artist = info.channel;
    t.album = info.channel.empty() ? std::string("Podcasts") : info.channel;
    t.date = prettyDate(info.uploadDate);
    t.year = info.uploadDate.size() >= 4 ? info.uploadDate.substr(0, 4) : std::string();
    t.genre = "Podcast";
    t.sourceUrl = info.webpageUrl;
    std::string c;
    if (!info.postText.empty()) c += info.postText + "\n\n";
    if (!info.webpageUrl.empty()) c += "Source: " + info.webpageUrl + "\n";
    if (!t.date.empty()) c += "Published: " + t.date + "\n";
    c += "Speed: " + formatSpeed(speed) + "x\n";
    if (std::fabs(volume - 1.0) >= 0.001) c += "Volume: " + formatSpeed(volume) + "x\n";
    if (std::fabs(balance) >= 0.005) c += "Balance: " + balanceText(balance) + "\n";
    c += "Downloaded " + nowLocalString() + " with " PMP3_PRODUCT_NAME " v" PMP3_VERSION;
    t.comment = c;
    return t;
}

std::string buildFfmetadata(const TagSet& t) {
    std::string s = ";FFMETADATA1\n";
    auto add = [&s](const char* key, const std::string& value) {
        if (value.empty()) return;
        s += key;
        s += '=';
        s += ffmetaEscape(value);
        s += '\n';
    };
    add("title", t.title);
    add("artist", t.artist);
    add("album_artist", t.artist);
    add("album", t.album);
    add("date", t.year);           // ID3v2.3 TYER (4 digits)
    add("RELEASEDATE", t.date);    // TXXX with the full date
    add("genre", t.genre);
    add("SOURCE_URL", t.sourceUrl);  // TXXX:SOURCE_URL
    return s;
}

std::string tempoFilter(double speed, const std::string& engine) {
    if (std::fabs(speed - 1.0) < 0.001) return std::string();
    char buf[64];
    if (engine == "atempo")
        std::snprintf(buf, sizeof(buf), "atempo=%.4g", speed);
    else
        std::snprintf(buf, sizeof(buf), "rubberband=tempo=%.4g", speed);
    return buf;
}

const char* const kVideoFormatSelector = "bv*+ba/b";
const char* const kVideoFormatSort = "res:720,vcodec:h264,acodec:aac";

std::string videoFilter(double speed) {
    if (std::fabs(speed - 1.0) < 0.001) return "";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "setpts=PTS/%.4g", speed);
    return buf;
}

std::string coverFilter() {
    const std::string n = std::to_string(kCoverSize);
    return "scale=" + n + ":" + n + ":force_original_aspect_ratio=decrease:flags=lanczos,pad=" + n + ":" + n +
           ":(ow-iw)/2:(oh-ih)/2:color=black,setsar=1,format=yuvj420p";
}

std::string balanceFilter(double balance) {
    if (std::fabs(balance) < 0.005) return "";
    // Ratio louder/quieter = 1 + |balance|, split evenly in loudness.
    const double up = std::sqrt(1.0 + std::fabs(balance)), down = 1.0 / up;
    const double left = balance > 0 ? down : up, right = balance > 0 ? up : down;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "aformat=channel_layouts=stereo,pan=stereo|c0=%.4f*c0|c1=%.4f*c1", left, right);
    return buf;
}

std::string balanceText(double balance) {
    if (std::fabs(balance) < 0.005) return "even";
    return std::string(balance > 0 ? "right " : "left ") + formatSpeed(1.0 + std::fabs(balance)) + "x louder";
}

std::string channelOnlyFilter(int side) {
    return side == 0 ? "pan=stereo|c0=c0|c1=0*c1" : "pan=stereo|c0=0*c0|c1=c1";
}

const char* const kChannelLevelsFilter = "astats=measure_overall=none:measure_perchannel=RMS_level+Peak_level";

static double parseDb(const std::string& s) {
    std::string t = trim(s);
    if (t.empty() || t.find("inf") != std::string::npos) return -200;
    char* end = nullptr;
    double v = std::strtod(t.c_str(), &end);
    return end == t.c_str() ? -200 : std::max(-200.0, v);
}

std::vector<ChannelLevel> parseChannelLevels(const std::string& text) {
    std::vector<ChannelLevel> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        start = end + 1;
        size_t br = line.find("] ");
        if (br != std::string::npos) line = line.substr(br + 2);
        line = trim(line);
        if (startsWith(line, "Channel:"))
            out.push_back(ChannelLevel());
        else if (!out.empty() && startsWith(line, "RMS level dB:"))
            out.back().rmsDb = parseDb(line.substr(13));
        else if (!out.empty() && startsWith(line, "Peak level dB:"))
            out.back().peakDb = parseDb(line.substr(14));
    }
    return out;
}

std::string describeChannelLevels(const std::vector<ChannelLevel>& lv) {
    if (lv.size() != 2) return "";
    auto db = [](double v) { return v <= -199 ? std::string("silent") : std::to_string((int)std::lround(v)) + " dB"; };
    std::string s = "Left " + db(lv[0].rmsDb) + ", Right " + db(lv[1].rmsDb);
    const double kSilent = -70;  // (quieter than this is no usable sound)
    bool leftSilent = lv[0].peakDb < kSilent, rightSilent = lv[1].peakDb < kSilent;
    if (leftSilent && rightSilent)
        s += " - both channels are silent";
    else if (leftSilent || rightSilent)
        s += std::string(" - the ") + (rightSilent ? "RIGHT" : "LEFT") + " channel has no sound";
    else if (std::fabs(lv[0].rmsDb - lv[1].rmsDb) >= 10)
        s += std::string(" - the ") + (lv[1].rmsDb < lv[0].rmsDb ? "right" : "left") + " channel is " +
             std::to_string((int)std::lround(std::fabs(lv[0].rmsDb - lv[1].rmsDb))) + " dB quieter";
    return s;
}

std::string audioFilter(double speed, const std::string& engine, double volume, double balance) {
    std::string chain = tempoFilter(speed, engine);
    double peak = 1.0;  // the biggest gain any channel gets
    std::string bal = balanceFilter(balance);
    if (!bal.empty()) {
        if (!chain.empty()) chain += ",";
        chain += bal;
        peak = std::sqrt(1.0 + std::fabs(balance));
    }
    if (std::fabs(volume - 1.0) >= 0.001) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "volume=%.4g", volume);
        if (!chain.empty()) chain += ",";
        chain += buf;
        peak *= volume;
    }
    // Louder peaks are held just below full scale instead of distorting.
    if (peak > 1.0001) chain += ",alimiter=limit=0.97:level=0";
    return chain;
}

// ---- ID3 -------------------------------------------------------------

static uint32_t readSyncsafe(const unsigned char* p) {
    return ((uint32_t)(p[0] & 0x7f) << 21) | ((uint32_t)(p[1] & 0x7f) << 14) | ((uint32_t)(p[2] & 0x7f) << 7) |
           (uint32_t)(p[3] & 0x7f);
}
static void writeSyncsafe(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)((v >> 21) & 0x7f);
    p[1] = (unsigned char)((v >> 14) & 0x7f);
    p[2] = (unsigned char)((v >> 7) & 0x7f);
    p[3] = (unsigned char)(v & 0x7f);
}
static uint32_t readBE(const unsigned char* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static void writeBE(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

// URL frames are ISO-8859-1; percent-encode anything outside printable ASCII.
static std::string asciiUrl(const std::string& url) {
    std::string out;
    static const char* hex = "0123456789ABCDEF";
    for (unsigned char c : url) {
        if (c > 0x20 && c < 0x7f) {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

std::string utf16WithBom(const std::string& utf8) {
    std::string out = "\xFF\xFE";
    auto put = [&out](uint32_t u) {
        out.push_back((char)(u & 0xff));
        out.push_back((char)(u >> 8));
    };
    for (size_t i = 0; i < utf8.size();) {
        unsigned char c = (unsigned char)utf8[i];
        uint32_t cp;
        int len;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { cp = 0xFFFD; len = 1; }
        if (i + (size_t)len > utf8.size()) { cp = 0xFFFD; len = 1; }
        for (int k = 1; k < len; ++k) cp = (cp << 6) | ((unsigned char)utf8[i + (size_t)k] & 0x3F);
        i += (size_t)len;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            put(0xD800 + (cp >> 10));
            put(0xDC00 + (cp & 0x3FF));
        } else {
            put(cp);
        }
    }
    return out;
}

bool addId3Extras(const fs::path& mp3, const std::string& url, const std::string& comment, std::string& err) {
    std::ifstream in(mp3, std::ios::binary);
    if (!in) {
        err = "cannot open MP3";
        return false;
    }
    unsigned char hdr[10];
    if (!in.read((char*)hdr, 10) || hdr[0] != 'I' || hdr[1] != 'D' || hdr[2] != '3') {
        err = "no ID3v2 tag";
        return false;
    }
    int major = hdr[3];
    unsigned char flags = hdr[5];
    if ((major != 3 && major != 4) || (flags & 0x80) || (flags & 0x40)) {
        err = "unsupported ID3 layout";
        return false;
    }
    uint32_t tagSize = readSyncsafe(hdr + 6);
    std::vector<unsigned char> body(tagSize);
    if (!in.read((char*)body.data(), tagSize)) {
        err = "truncated ID3 tag";
        return false;
    }
    size_t footer = (major == 4 && (flags & 0x10)) ? 10 : 0;
    in.seekg((std::streamoff)(10 + tagSize + footer));

    // Copy all frames except an existing WOAS; measure the padding.
    std::vector<unsigned char> frames;
    size_t pos = 0;
    while (pos + 10 <= body.size()) {
        const unsigned char* f = body.data() + pos;
        if (f[0] == 0) break;  // padding
        uint32_t fsize = major == 4 ? readSyncsafe(f + 4) : readBE(f + 4);
        if (pos + 10 + fsize > body.size()) break;
        std::string id((const char*)f, 4);
        bool replaced = (id == "WOAS" && !url.empty()) || (id == "COMM" && !comment.empty());
        if (!replaced) frames.insert(frames.end(), f, f + 10 + fsize);
        pos += 10 + fsize;
    }

    auto addFrame = [&](const char* id, const std::string& data) {
        unsigned char fh[10] = {(unsigned char)id[0], (unsigned char)id[1], (unsigned char)id[2],
                                (unsigned char)id[3], 0, 0, 0, 0, 0, 0};
        if (major == 4)
            writeSyncsafe(fh + 4, (uint32_t)data.size());
        else
            writeBE(fh + 4, (uint32_t)data.size());
        frames.insert(frames.end(), fh, fh + 10);
        frames.insert(frames.end(), data.begin(), data.end());
    };
    if (!url.empty()) addFrame("WOAS", asciiUrl(url));
    if (!comment.empty()) {
        // encoding 1 (UTF-16 with BOM), language, empty description, text
        std::string data = std::string("\x01") + "eng" + utf16WithBom("") + std::string(2, '\0') +
                           utf16WithBom(comment);
        addFrame("COMM", data);
    }
    const size_t padding = 1024;
    frames.resize(frames.size() + padding, 0);

    fs::path tmp = mp3;
    tmp += ".id3tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            err = "cannot write temporary MP3";
            return false;
        }
        unsigned char nh[10];
        std::copy(hdr, hdr + 10, nh);
        nh[5] = (unsigned char)(flags & ~0x10);  // we drop any footer
        writeSyncsafe(nh + 6, (uint32_t)frames.size());
        out.write((const char*)nh, 10);
        out.write((const char*)frames.data(), (std::streamsize)frames.size());
        std::vector<char> buf(1 << 20);
        while (in) {
            in.read(buf.data(), (std::streamsize)buf.size());
            std::streamsize n = in.gcount();
            if (n > 0) out.write(buf.data(), n);
        }
        if (!out) {
            err = "write failed";
            return false;
        }
    }
    in.close();
    std::error_code ec;
    fs::rename(tmp, mp3, ec);
    if (ec) {
        fs::remove(tmp, ec);
        err = "rename failed";
        return false;
    }
    return true;
}

// ---- progress ---------------------------------------------------------

static double parseNumberOrNA(const std::string& s) {
    if (s.empty() || s == "NA" || s == "None") return -1;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return -1;
    return v;
}

bool parseDownloadProgress(const std::string& line, DownloadProgress& p) {
    // Template: "[PMP3] <downloaded> <total> <total_estimate> <speed> <eta>"
    const std::string tag = "[PMP3] ";
    size_t at = line.find(tag);
    if (at == std::string::npos) return false;
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = at + tag.size(); i <= line.size(); ++i) {
        if (i == line.size() || line[i] == ' ') {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(line[i]);
        }
    }
    if (parts.size() < 5) return false;
    p.downloaded = std::max(0.0, parseNumberOrNA(parts[0]));
    double total = parseNumberOrNA(parts[1]);
    if (total <= 0) total = parseNumberOrNA(parts[2]);
    p.total = std::max(0.0, total);
    p.speed = std::max(0.0, parseNumberOrNA(parts[3]));
    p.eta = parseNumberOrNA(parts[4]);
    return true;
}

double parseFfmpegDuration(const std::string& text) {
    size_t p = text.find("Duration: ");
    if (p == std::string::npos) return -1;
    int h = 0, m = 0;
    double sec = 0;
    if (std::sscanf(text.c_str() + p + 10, "%d:%d:%lf", &h, &m, &sec) != 3) return -1;
    return h * 3600.0 + m * 60.0 + sec;
}

double parseFfmpegOutTime(const std::string& line) {
    const char* keys[] = {"out_time_us=", "out_time_ms="};  // both are microseconds
    for (auto k : keys) {
        if (startsWith(line, k)) {
            double v = parseNumberOrNA(line.substr(std::string(k).size()));
            return v < 0 ? -1 : v / 1e6;
        }
    }
    return -1;
}

bool looksLikeUrl(const std::string& s) {
    std::string t = toLower(trim(s));
    return (startsWith(t, "http://") || startsWith(t, "https://")) && t.size() > 10 &&
           t.find(' ') == std::string::npos;
}

std::string siteOf(const std::string& url) {
    std::string t = toLower(url);
    size_t p = t.find("://");
    if (p == std::string::npos) return "other";
    std::string host = t.substr(p + 3);
    host = host.substr(0, host.find_first_of("/?#"));
    auto is = [&host](const std::string& domain) { return host == domain || endsWith(host, "." + domain); };
    if (is("rumble.com")) return "rumble";
    if (is("youtube.com") || is("youtu.be")) return "youtube";
    if (is("x.com") || is("twitter.com")) return "x";
    if (host == "t.me" || host == "telegram.me") return "telegram";
    return "other";
}

bool parseMediaLengthLine(const std::string& line, MediaLength& out) {
    out = MediaLength();
    std::string l = trim(line);
    size_t tab = l.find('\t');
    if (tab == std::string::npos) return false;
    std::string d = trim(l.substr(0, tab)), status = trim(l.substr(tab + 1));
    if (d != "NA" && !d.empty()) {
        char* end = nullptr;
        double v = std::strtod(d.c_str(), &end);
        if (end == d.c_str() || *end != '\0' || !(v >= 0) || v > 1e7) return false;
        out.duration = v;
    }
    out.live = status == "is_live" || status == "is_upcoming";
    if (out.live) out.duration = 0;
    return true;
}

std::vector<std::string> mediaLengthArgs(const std::string& url) {
    return {"--ignore-config", "--no-playlist", "--playlist-items", "1", "--skip-download", "--no-warnings",
            "--color", "never", "--print", "%(duration)s\t%(live_status)s", url};
}

}  // namespace pmp3
