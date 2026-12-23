// Checks the popup's "MP3 length" logic without a browser:
//   node tests/test_length.mjs
// Loads sites.js and the functions frameLength / readFrameMedia (background.js)
// and hms / lengthLine (popup.js) from the extension's own files.
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import { fileURLToPath } from "node:url";

const ext = path.join(path.dirname(fileURLToPath(import.meta.url)), "..", "extension");
const read = (f) => fs.readFileSync(path.join(ext, f), "utf8");
// The text of a top-level function, from "function name(" to the "}" that
// starts a line.
function fn(src, name) {
  const at = src.indexOf(`function ${name}(`);
  if (at < 0) throw new Error("no function " + name);
  const end = src.indexOf("\n}\n", at);
  return src.slice(at, end + 2);
}
const ctx = { DEFAULTS: { speed: 1.5 }, URL };
vm.createContext(ctx);
vm.runInContext(read("sites.js") + "\nthis.PMP3Sites = PMP3Sites;", ctx);
const bgSrc = read("background.js"), popSrc = read("popup.js");
for (const [src, name] of [[bgSrc, "frameLength"], [bgSrc, "readFrameMedia"], [popSrc, "hms"], [popSrc, "lengthLine"]])
  vm.runInContext(fn(src, name), ctx);

let passed = 0, failed = 0;
function check(ok, what) {
  if (ok) passed++;
  else {
    failed++;
    console.log("FAILED: " + what);
  }
}
const eq = (a, b, what) => check(JSON.stringify(a) === JSON.stringify(b), `${what}: got ${JSON.stringify(a)}, want ${JSON.stringify(b)}`);

// hms
eq(ctx.hms(5025), "1:23:45", "hms hours");
eq(ctx.hms(3350), "55:50", "hms minutes");
eq(ctx.hms(59.6), "1:00", "hms rounds");

// frameLength: the tab's own page (frame 0) and an embedded player.
const watch = "https://www.youtube.com/watch?v=jNQXAC9IVRw";
const top = (video, yt, url = watch) => ({ frameId: 0, result: { url, video, yt } });
eq(ctx.frameLength([top({ area: 1e5, duration: 5025, live: false })], watch, true), { duration: 5025, source: "page" }, "video page");
eq(ctx.frameLength([top({ area: 1e5, duration: 5025, live: false })], watch, false), { duration: 5025, source: "page" }, "same URL counts without includeTop");
eq(ctx.frameLength([top({ area: 1e5, duration: 0, live: true })], watch, true), { live: true, source: "page" }, "live");
eq(
  ctx.frameLength([top({ area: 100, duration: 30, live: false }), { frameId: 0, result: { url: watch, video: { area: 9e5, duration: 4000, live: false } } }], watch, true),
  { duration: 4000, source: "page" },
  "largest player wins"
);
// An advert is playing (no video), but the page's player data names this video.
eq(ctx.frameLength([top(null, { id: "jNQXAC9IVRw", seconds: 19 })], watch, true), { duration: 19, source: "page" }, "YouTube player data");
eq(ctx.frameLength([top(null, { id: "aaaaaaaaaaa", seconds: 19 })], watch, true), null, "player data of another video (YouTube moved on)");
// Embedded: only the player's own frame counts, not the article around it.
const embedUrl = "https://www.youtube.com/embed/jNQXAC9IVRw?feature=oembed";
const article = { frameId: 0, result: { url: "https://news.example/a", video: { area: 9e9, duration: 12, live: false }, yt: null } };
const player = { frameId: 7, result: { url: embedUrl, video: { area: 2e5, duration: 212, live: false }, yt: null } };
eq(ctx.frameLength([article, player], watch, false), { duration: 212, source: "page" }, "embedded player");
eq(ctx.frameLength([article], watch, false), null, "article video is not the embedded one");
// Telegram: t.me/channel/1 shows the post in a t.me/channel/1?embed=1 frame.
const tg = "https://t.me/somechannel/123";
eq(
  ctx.frameLength([{ frameId: 0, result: { url: tg, video: null } }, { frameId: 3, result: { url: tg + "?embed=1", video: { area: 1, duration: 61, live: false } } }], tg, true),
  { duration: 61, source: "page" },
  "Telegram post frame"
);

// lengthLine
const strip = (h) => h.replace(/<[^>]+>/g, "");
eq(strip(ctx.lengthLine({ duration: 5025 }, 1.5)), "MP3 length: 55:50 at 1.5x (video 1:23:45)", "line at 1.5x");
eq(strip(ctx.lengthLine({ duration: 5025 }, 1)), "MP3 length: 1:23:45 at 1x", "line at 1x");
eq(strip(ctx.lengthLine({ duration: 3600 }, 2.5)), "MP3 length: 24:00 at 2.5x (video 1:00:00)", "line at 2.5x");
eq(strip(ctx.lengthLine({ checking: true }, 1.5)), "MP3 length: checking...", "checking");
eq(strip(ctx.lengthLine({ checking: true, slow: true }, 1.5)), "MP3 length: asking yt-dlp...", "asking yt-dlp");
eq(strip(ctx.lengthLine({ live: true }, 1.5)), "MP3 length: a live stream has no set length", "live line");
eq(strip(ctx.lengthLine({ choices: 3 }, 1.5)), "MP3 length: 3 videos here, each length is in the list", "choices");
eq(strip(ctx.lengthLine({ article: true }, 1.5)), "MP3 length: no video or audio on this page", "article (no video)");
eq(strip(ctx.lengthLine({ unknown: true }, 1.5)), "MP3 length: not known until the download starts", "unknown");
eq(strip(ctx.lengthLine({ none: true }, 1.5)), "MP3 length: this tab has no video", "no video");

// readFrameMedia on a fake page: skips an unloaded player, a YouTube advert.
function page({ host, videos, advert, scripts = [] }) {
  return {
    location: { hostname: host, href: "https://" + host + "/x" },
    document: {
      title: "t",
      scripts: scripts.map((s) => ({ textContent: s })),
      querySelector: (sel) => (advert && /ad-showing/.test(sel) ? {} : null),
      querySelectorAll: () => videos.map(([duration, w, h]) => ({ duration, getBoundingClientRect: () => ({ width: w, height: h }) })),
    },
  };
}
function runFrame(p) {
  const c = { ...p, Math, Number };
  vm.createContext(c);
  vm.runInContext(fn(bgSrc, "readFrameMedia"), c);
  return vm.runInContext("readFrameMedia()", c);
}
eq(runFrame(page({ host: "rumble.com", videos: [[NaN, 640, 360], [3000, 640, 360], [20, 100, 50]] })).video, { area: 230400, duration: 3000, live: false }, "frame video");
eq(runFrame(page({ host: "rumble.com", videos: [[Infinity, 640, 360]] })).video, { area: 230400, duration: 0, live: true }, "frame live");
const ytScript = 'var ytInitialPlayerResponse = {"videoDetails":{"videoId":"jNQXAC9IVRw","title":"Me at the zoo","lengthSeconds":"19","keywords":[]}};';
const yt = runFrame(page({ host: "www.youtube.com", videos: [[15, 640, 360]], advert: true, scripts: ["var a=1;", ytScript] }));
eq(yt.video, null, "advert playing: video ignored");
eq(yt.yt, { id: "jNQXAC9IVRw", seconds: 19 }, "YouTube player data read");

console.log(`${passed} passed, ${failed} failed`);
process.exit(failed ? 1 : 0);
