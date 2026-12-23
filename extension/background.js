// Podcast MP3 Downloader - background service worker.
// Talks to the helper program (podcastmp3-host.exe) through native messaging.
/* global chrome, importScripts, PMP3Sites */
importScripts("sites.js");

const HOST = "com.bioprinter.podcastmp3";
const NOTIFY_SECONDS = 30; // how long the "MP3 ready" notification stays on screen
const DEFAULTS = { speed: 1.5, bitrateKbps: 192, volume: 1.25, balance: 0, channelDebug: false };
const MANIFEST = chrome.runtime.getManifest();
const MY_VERSION = MANIFEST.version_name || MANIFEST.version;

function native(msg) {
  return new Promise((resolve) => {
    try {
      chrome.runtime.sendNativeMessage(HOST, msg, (reply) => {
        if (chrome.runtime.lastError) {
          resolve({ ok: false, notInstalled: true, error: chrome.runtime.lastError.message });
        } else {
          resolve(reply || { ok: false, error: "No reply from helper" });
        }
      });
    } catch (e) {
      resolve({ ok: false, error: String(e) });
    }
  });
}

async function prefs() {
  const p = await chrome.storage.local.get(DEFAULTS);
  return {
    speed: Number(p.speed) || 1.5,
    bitrateKbps: Number(p.bitrateKbps) || 192,
    volume: Number(p.volume) || 1.25,
    balance: Number(p.balance) || 0,
    channelDebug: p.channelDebug === true,
  };
}

// ---- starts that must not get lost ------------------------------------------
// Every start is written down (chrome.storage.local) the moment the click
// arrives, before anything else happens, and crossed off once the helper has
// the job. If Edge is closed in between, the next time the extension starts
// it sends what is still written down. The job id is chosen here, so the
// helper can tell a repeat from a new job and never starts one twice.
const BOOT = Date.now();
const PENDING_KEY = "pendingStarts";
const PENDING_MAX_AGE = 24 * 3600 * 1000;

function newJobId() {
  const d = new Date();
  const two = (n) => String(n).padStart(2, "0");
  const hex = Array.from(crypto.getRandomValues(new Uint8Array(3)), (b) => b.toString(16).padStart(2, "0")).join("");
  return `${d.getFullYear()}${two(d.getMonth() + 1)}${two(d.getDate())}-${two(d.getHours())}${two(d.getMinutes())}${two(d.getSeconds())}-${hex}`;
}

// One pending start changes at a time, so two clicks cannot overwrite each other.
let pendingChain = Promise.resolve();
function changePending(fn) {
  pendingChain = pendingChain.then(async () => {
    const { [PENDING_KEY]: list = {} } = await chrome.storage.local.get(PENDING_KEY);
    fn(list);
    await chrome.storage.local.set({ [PENDING_KEY]: list });
  }).catch(() => {});
  return pendingChain;
}
const savePending = (id, entry) => changePending((list) => { list[id] = { ...(list[id] || {}), ...entry }; });
const dropPending = (id) => changePending((list) => { delete list[id]; });

// Sends the starts that a closed Edge interrupted (only those written down
// before this background page started, so none that is running right now).
async function resumePending() {
  const { [PENDING_KEY]: list = {} } = await chrome.storage.local.get(PENDING_KEY);
  for (const [id, e] of Object.entries(list)) {
    if (!e || !(e.created < BOOT)) continue;
    if (Date.now() - e.created > PENDING_MAX_AGE || !e.url) {
      await dropPending(id);
      continue;
    }
    const reply = await startJob(e.url, e.title || "", e.format, e.speeds, id);
    if (reply.ok && !reply.already) {
      chrome.notifications.create("resumed:" + id, {
        type: "basic",
        iconUrl: "icons/icon128.png",
        title: "Download started after all",
        message: (e.title || e.url) + "\nEdge was closed before it could start; it has started now.",
        priority: 0,
      });
    }
  }
}

// ---- version check / self reload -------------------------------------------
// After a new ZIP is unpacked over the install folder, the helper reports
// the version of the extension files on disk. If that differs from what
// Edge is running, reload so Edge picks up the new files.
async function checkVersion(reply) {
  const ping = reply || (await native({ cmd: "ping" }));
  if (!ping.ok || !ping.extensionOnDisk) return ping;
  if (ping.extensionOnDisk === MY_VERSION) {
    await chrome.storage.local.remove("reloadAttemptFor");
    return ping;
  }
  const self = await chrome.management.getSelf();
  const { reloadAttemptFor } = await chrome.storage.local.get("reloadAttemptFor");
  ping.versionMismatch = true;
  // Only an unpacked ("development") install re-reads its files on reload,
  // and only try once per version so we never loop.
  if (self.installType === "development" && reloadAttemptFor !== ping.extensionOnDisk) {
    await chrome.storage.local.set({ reloadAttemptFor: ping.extensionOnDisk });
    ping.reloading = true;
    setTimeout(() => chrome.runtime.reload(), 1200);
  }
  return ping;
}

// ---- one-click update -------------------------------------------------------
// The helper downloads and installs the newest Podcast MP3 Downloader and
// tools in a background process; we watch its status file. If the extension
// files changed, reload so Edge runs the new ones (checkVersion does that).
let updatePoll = null;
let updateMisses = 0;

async function startUpdate() {
  const r = await native({ cmd: "startUpdate" });
  if (r.status) await chrome.storage.local.set({ updateStatus: r.status });
  if (!r.ok) return { ok: false, error: r.error || "Could not start the update" };
  updateMisses = 0;
  pollUpdate();
  return { ok: true };
}

async function pollUpdate() {
  clearTimeout(updatePoll);
  const r = await native({ cmd: "updateStatus" });
  if (!r.ok || !r.status) {
    // The helper may be being replaced right now; try again for a while.
    if (++updateMisses < 60) updatePoll = setTimeout(pollUpdate, 2000);
    return;
  }
  updateMisses = 0;
  const st = r.status;
  await chrome.storage.local.set({ updateStatus: st });
  if (st.state === "running") {
    updatePoll = setTimeout(pollUpdate, 1000);
    return;
  }
  if (st.appUpdated) {
    await chrome.storage.local.set({ updateNotify: st.newVersion || "" });
    await chrome.storage.local.remove("reloadAttemptFor");
    const ping = await checkVersion();
    if (ping.reloading) return; // the notification comes after the reload
    await chrome.storage.local.remove("updateNotify");
  }
  notifyUpdate(st);
}

function notifyUpdate(st) {
  const ok = st.state === "done";
  chrome.notifications.create("update", {
    type: "basic",
    iconUrl: "icons/icon128.png",
    title: ok ? (st.appUpdated ? "Podcast MP3 Downloader updated" : "Podcast MP3 Downloader is up to date") : "Update had problems",
    message: (st.lines || []).join("\n") || st.step || "",
    priority: ok ? 0 : 1,
  });
  chrome.alarms.create("clear:update", { delayInMinutes: NOTIFY_SECONDS / 60 });
}

// After the reload that an update caused.
async function afterUpdateReload() {
  const { updateNotify } = await chrome.storage.local.get("updateNotify");
  if (updateNotify === undefined) return;
  await chrome.storage.local.remove("updateNotify");
  const r = await native({ cmd: "updateStatus" });
  const st = (r.ok && r.status) || { state: "done", appUpdated: true, lines: [] };
  if (st.state === "running") {
    await chrome.storage.local.set({ updateNotify });
    pollUpdate();
    return;
  }
  await chrome.storage.local.set({ updateStatus: st });
  notifyUpdate(st);
}

// ---- jobs ----------------------------------------------------------------
let pollTimer = null;
const known = {}; // jobId -> last state

// Edge's cookies for a site (both the normal ones and those Edge keeps
// separately for a site embedded in another site's page).
async function siteCookies(domain) {
  const out = [];
  const seen = new Set();
  const add = (list) => {
    for (const c of list || []) {
      const key = c.domain + "|" + c.path + "|" + c.name;
      if (seen.has(key)) continue;
      seen.add(key);
      out.push({ domain: c.domain, hostOnly: c.hostOnly, path: c.path, secure: c.secure,
                 expirationDate: c.expirationDate || 0, name: c.name, value: c.value });
    }
  };
  try {
    add(await chrome.cookies.getAll({ domain }));
  } catch (e) {
    /* ignore */
  }
  try {
    add(await chrome.cookies.getAll({ domain, partitionKey: {} }));
  } catch (e) {
    /* older Edge: no partitioned cookies */
  }
  return out;
}

// Rumble's video info, read through Edge's own connection. Some connections
// (a VPN, for example) let Edge in but not yt-dlp; with this the helper can
// download straight from Rumble's video servers. null if it can't be read.
function rumbleEmbedIdFromUrl(url) {
  const m = /rumble\.com\/embed\/(v[a-z0-9]+)/i.exec(url);
  return m ? m[1] : null;
}

async function rumbleEmbedId(url) {
  const direct = rumbleEmbedIdFromUrl(url);
  if (direct) return direct;
  // A video page (rumble.com/v...-title.html): its HTML names the player's id.
  try {
    const r = await fetch(url, { credentials: "include" });
    if (!r.ok) return null;
    const html = await r.text();
    const m =
      /"embedUrl"\s*:\s*"https?:\\?\/\\?\/rumble\.com\\?\/embed\\?\/(v[a-z0-9]+)/i.exec(html) ||
      /rumble\.com\/embed\/(v[a-z0-9]+)/i.exec(html);
    return m ? m[1] : null;
  } catch (e) {
    return null;
  }
}

async function rumbleInfo(url) {
  const id = await rumbleEmbedId(url);
  if (!id) return null;
  try {
    const r = await fetch(`https://rumble.com/embedJS/u3/?request=video&ver=2&v=${encodeURIComponent(id)}`, {
      credentials: "include",
    });
    if (!r.ok) return null;
    const text = await r.text();
    return text.trim().startsWith("{") && text.length < 2000000 ? text : null;
  } catch (e) {
    return null;
  }
}

// format: "mp3" (audio, the normal case) or "mp4" (video with the same speed
// and volume changes). speeds: optional [a, b] or [a, b, c] for one download
// saved as two or three MP3s (the popup's "both" / "All 3" buttons), or [a]
// for one given speed (Retry / Try again); otherwise the chosen speed.
async function startJob(url, title, format, speeds, jobId) {
  jobId = jobId || newJobId();
  format = format === "mp4" ? "mp4" : "mp3";
  const list = Array.isArray(speeds) ? speeds.map(Number).filter((n) => n > 0) : [];
  const two = format === "mp3" && list.length >= 2 ? list.slice(0, 3) : null;
  const p = await prefs();
  const speed = two ? two[0] : list[0] || p.speed;
  await savePending(jobId, { url, title, format, speeds: two || [speed], created: Date.now() });
  const msg = {
    cmd: "start", jobId, url, title, speed, bitrateKbps: p.bitrateKbps,
    volume: p.volume, balance: p.balance, format,
  };
  if (p.channelDebug && format === "mp3") msg.channelDebug = true;
  if (two) msg.speed2 = two[1];
  if (two && two[2]) msg.speed3 = two[2];
  const site = PMP3Sites.siteForUrl(url);
  if (site && site.cookieDomain) {
    msg.cookies = await siteCookies(site.cookieDomain);
    msg.userAgent = navigator.userAgent;
  }
  if (site && site.name === "Rumble") {
    const info = await rumbleInfo(url);
    if (info) msg.rumbleInfo = info;
  }
  const reply = await native(msg);
  // The helper has it (or said why not): nothing left to resend.
  await dropPending(jobId);
  if (reply.ok) {
    known[reply.jobId] = "queued";
    schedulePoll(1000);
  } else if (reply.notInstalled) {
    reply.error =
      "The Podcast MP3 helper program is not connected. Run PodcastMP3.exe once from its folder, then try again.";
  }
  return { ...reply, speed: two ? speedList(two) : speed, format, speeds: two };
}

// [1.25, 1.5, 1.75] -> "1.25x, 1.5x and 1.75" (the caller adds the last "x")
function speedList(list) {
  return list.slice(0, -1).join("x, ") + "x and " + list[list.length - 1];
}

// "MP3 download started at 1.5x" / "MP4 video download started at 1.5x"
function startedText(reply) {
  return `${reply.format === "mp4" ? "MP4 video" : reply.speeds ? (reply.speeds.length === 3 ? "Three MP3s" : "Two MP3s") : "MP3"} download started at ${reply.speed}x`;
}

function schedulePoll(ms) {
  clearTimeout(pollTimer);
  pollTimer = setTimeout(poll, ms);
}

async function poll() {
  const reply = await native({ cmd: "jobs", max: 10 });
  if (!reply.ok) return;
  let active = 0;
  for (const j of reply.jobs) {
    const before = known[j.id];
    const final = j.state === "done" || j.state === "failed" || j.state === "cancelled";
    if (!final) active++;
    if (before && before !== j.state && final) notifyFinished(j);
    if (before || !final) known[j.id] = j.state;
  }
  chrome.action.setBadgeBackgroundColor({ color: "#34a046" });
  chrome.action.setBadgeText({ text: active ? String(active) : "" });
  if (active) schedulePoll(2000);
}

function notifyFinished(j) {
  const ok = j.state === "done";
  const kind = j.format === "mp4" ? "MP4 video" : j.speed3 ? "3 MP3s" : j.speed2 ? "2 MP3s" : "MP3";
  chrome.notifications.create("job:" + j.id, {
    type: "basic",
    iconUrl: "icons/icon128.png",
    title: ok ? kind + " ready" : j.state === "cancelled" ? "Download cancelled" : kind + " download failed",
    message: (j.title || j.url) + (ok ? "\n" + j.message : "\n" + (j.error || "")),
    priority: ok ? 0 : 1,
    // Windows would hide it after ~5 s; keep it up and remove it after 30 s
    // (a failed one stays until dismissed, with its Retry button).
    requireInteraction: true,
    ...(ok ? {} : { buttons: [{ title: "Retry" }] }),
  });
  if (ok) chrome.alarms.create("clear:job:" + j.id, { delayInMinutes: NOTIFY_SECONDS / 60 });
  else
    chrome.storage.local.set({
      ["retry:" + j.id]: { url: j.url, title: j.title || "", format: j.format, speeds: [j.speed, j.speed2, j.speed3].filter(Boolean) },
    });
}

// "Retry" on a failed download's notification: the same video, speeds and
// format again (e.g. after switching to a network that works).
async function retryFromNotification(id) {
  if (!id.startsWith("job:")) return null;
  const key = "retry:" + id.slice(4);
  const { [key]: r } = await chrome.storage.local.get(key);
  chrome.notifications.clear(id);
  chrome.storage.local.remove(key);
  if (!r || !r.url) return null;
  const reply = await startJob(r.url, r.title, r.format, r.speeds);
  if (!reply.ok)
    chrome.notifications.create({ type: "basic", iconUrl: "icons/icon128.png", title: "Podcast MP3 could not start", message: reply.error || "" });
  return reply;
}
chrome.notifications.onButtonClicked.addListener((id) => retryFromNotification(id));
chrome.notifications.onClosed.addListener((id) => {
  if (id.startsWith("job:")) chrome.storage.local.remove("retry:" + id.slice(4));
});

chrome.notifications.onClicked.addListener((id) => {
  if (id.startsWith("job:")) native({ cmd: "open", jobId: id.slice(4) });
  chrome.notifications.clear(id);
});

// ---- messages from page / popup -----------------------------------------
chrome.runtime.onMessage.addListener((msg, sender, sendResponse) => {
  (async () => {
    switch (msg && msg.type) {
      case "start":
        sendResponse(await startJob(msg.url, msg.title || "", msg.format, msg.speeds));
        break;
      case "ping": {
        const ping = await native({ cmd: "ping", full: !!msg.full });
        sendResponse(await checkVersion(ping));
        break;
      }
      case "jobs": {
        const r = await native({ cmd: "jobs", max: msg.max || 8 });
        if (r.ok && r.jobs.some((j) => !["done", "failed", "cancelled"].includes(j.state))) {
          for (const j of r.jobs) known[j.id] = known[j.id] || j.state;
          schedulePoll(2000);
        }
        sendResponse(r);
        break;
      }
      case "sendTab": {
        // (the popup sends its tab along; look it up only if it did not)
        const tab = msg.tab && msg.tab.url ? msg.tab : (await chrome.tabs.query({ active: true, currentWindow: true }))[0];
        sendResponse(await sendTab(tab, msg.format, msg.speeds));
        break;
      }
      case "tabLength":
        sendResponse(await tabLength(msg.tab));
        break;
      case "probeLength":
        sendResponse(await probeLength(String(msg.url || "")));
        break;
      case "native":
        sendResponse(await native(msg.payload));
        break;
      case "updateTools":
        sendResponse(await startUpdate());
        break;
      case "updateStatus": {
        const r = await native({ cmd: "updateStatus" });
        if (r.ok && r.status && r.status.state === "running") pollUpdate(); // keep watching it
        sendResponse(r);
        break;
      }
      default:
        sendResponse({ ok: false, error: "unknown message" });
    }
  })();
  return true; // async response
});

// ---- toolbar shortcut and context menu ------------------------------------
// Human-readable titles for the chooser. First the site's public "oEmbed"
// lookup (title, channel, and for Rumble the length); if that fails, the
// title shown inside the embedded player itself.
async function fetchJson(url, ms) {
  const ctl = new AbortController();
  const timer = setTimeout(() => ctl.abort(), ms);
  try {
    const r = await fetch(url, { signal: ctl.signal, credentials: "omit" });
    return r.ok ? await r.json() : null;
  } catch (e) {
    return null;
  } finally {
    clearTimeout(timer);
  }
}

// BitChute has no oEmbed: read the title from the video's own page.
async function bitchuteInfo(url) {
  const ctl = new AbortController();
  const timer = setTimeout(() => ctl.abort(), 4000);
  try {
    const r = await fetch(url, { signal: ctl.signal, credentials: "omit" });
    if (!r.ok) return null;
    const html = (await r.text()).slice(0, 300000);
    const m = /<meta[^>]+property=["']og:title["'][^>]+content=["']([^"']+)/i.exec(html) || /<title>([^<]+)<\/title>/i.exec(html);
    if (!m) return null;
    const t = document_decode(m[1]).replace(/\s+[-|]\s+BitChute\s*$/i, "").trim();
    return t ? { title: t, channel: "", duration: 0 } : null;
  } catch (e) {
    return null;
  } finally {
    clearTimeout(timer);
  }
}
// (a service worker has no DOM to decode HTML entities with)
function document_decode(s) {
  return s.replace(/&(#\d+|#x[0-9a-f]+|amp|lt|gt|quot|apos|#39);/gi, (all, e) => {
    const named = { amp: "&", lt: "<", gt: ">", quot: '"', apos: "'" }[e.toLowerCase()];
    if (named) return named;
    const n = e[1] === "x" || e[1] === "X" ? parseInt(e.slice(2), 16) : parseInt(e.slice(1), 10);
    return Number.isFinite(n) ? String.fromCodePoint(n) : all;
  });
}

async function oembedInfo(video) {
  if (video.site === "BitChute") return bitchuteInfo(video.url);
  let api = null;
  if (video.site === "YouTube") api = "https://www.youtube.com/oembed?format=json&url=" + encodeURIComponent(video.url);
  else if (video.site === "Rumble") api = "https://rumble.com/api/Media/oembed.json?url=" + encodeURIComponent(video.url);
  if (!api) return null;
  const j = await fetchJson(api, 4000);
  if (!j || !j.title) return null;
  return { title: j.title, channel: j.author_name || "", duration: Number(j.duration) || 0 };
}

async function addVideoTitles(tabId, videos) {
  // Titles of the embedded players that have loaded ("Some title - Rumble").
  const frameTitles = {};
  const frameLengths = {}; // seconds, from a player that has loaded its video
  try {
    const results = await chrome.scripting.executeScript({
      target: { tabId, allFrames: true },
      func: readFrameMedia,
    });
    for (const r of results || []) {
      if (!r.result || !PMP3Sites.isVideoUrl(r.result.url)) continue;
      const url = PMP3Sites.cleanUrl(r.result.url);
      const t = (r.result.title || "").replace(/\s+[-|/]\s+(Rumble|YouTube|X|Telegram|BitChute)\s*$/i, "").trim();
      // (a player that has not loaded yet is titled just "YouTube")
      if (t && !/^(YouTube|Rumble)$/i.test(t)) frameTitles[url] = t;
      const d = frameLength([r], url);
      if (d && d.duration) frameLengths[url] = d.duration;
    }
  } catch (e) {
    /* frames we may not read */
  }
  const infos = await Promise.all(videos.map((v) => oembedInfo(v)));
  return videos.map((v, i) => {
    const info = infos[i] || {};
    return {
      ...v,
      title: info.title || frameTitles[v.url] || v.title || "",
      channel: info.channel || "",
      duration: info.duration || frameLengths[v.url] || 0,
    };
  });
}

// Finds the video for a tab: the tab itself if it is a video page, else a
// video player embedded in the page (e.g. a YouTube player on a news site),
// else the page address itself (yt-dlp can often find the video in it).
async function resolveTabVideo(tab, opts = {}) {
  const title = tab.title || "";
  if (PMP3Sites.isVideoUrl(tab.url || "")) return { url: PMP3Sites.cleanUrl(tab.url), title };
  try {
    // Allowed on any site because the user just clicked our button/menu/shortcut (activeTab).
    await chrome.scripting.executeScript({ target: { tabId: tab.id }, files: ["sites.js"] });
    const [res] = await chrome.scripting.executeScript({
      target: { tabId: tab.id },
      func: () => {
        const found = [];
        const seen = new Set();
        let index = -1;
        for (const f of document.querySelectorAll("iframe, embed, object")) {
          index++;
          const src = f.src || f.getAttribute("data-src") || f.data || "";
          if (!src) continue;
          const r = f.getBoundingClientRect();
          // A player from a site we know, or a big player from another site
          // (yt-dlp may well know it).
          const other = !PMP3Sites.isVideoUrl(src) && PMP3Sites.isOtherPlayer(src, r.width, r.height);
          if (!PMP3Sites.isVideoUrl(src) && !other) continue;
          const url = other ? src : PMP3Sites.cleanUrl(src);
          if (seen.has(url)) continue; // the same video embedded twice
          seen.add(url);
          const site = other ? { name: new URL(src).hostname.replace(/^www\./, "") } : PMP3Sites.siteForUrl(src);
          found.push({
            url,
            index, // position among iframe/embed/object, used to outline it
            title: (f.getAttribute("title") || "").trim(),
            site: site ? site.name : "",
            width: Math.round(r.width),
            height: Math.round(r.height),
          });
        }
        found.sort((a, b) => b.width * b.height - a.width * a.height); // biggest first
        return found;
      },
    });
    const videos = await dropPostsWithoutVideo(tab.id, (res && res.result) || []);
    if (videos.length === 1) return { url: videos[0].url, title: videos[0].title || title, embedded: true };
    if (videos.length > 1) return { choices: opts.titles === false ? videos : await addVideoTitles(tab.id, videos), title };
  } catch (e) {
    /* page we may not script (edge:// pages, store) */
  }
  if (/^https?:/i.test(tab.url || "")) return { url: tab.url, title, guessed: true };
  return null;
}

// ---- the length of the tab's video (shown at the top of the popup) --------
// Runs inside each frame of the page, so it must not use anything from this
// file. The page's own player is the quickest source: a <video> that has
// loaded knows its length (Infinity for a live stream). While YouTube plays
// an advert its <video> holds the advert, so then only the length in the
// page's own player data counts.
function readFrameMedia() {
  let best = null;
  const advert = !!document.querySelector(".ad-showing, .ad-interrupting");
  if (!advert) {
    for (const v of document.querySelectorAll("video")) {
      const d = v.duration;
      if (!(d > 0)) continue; // NaN (nothing loaded yet) or 0
      const r = v.getBoundingClientRect();
      const area = Math.max(0, r.width) * Math.max(0, r.height);
      if (!best || area > best.area) best = { area, duration: d === Infinity ? 0 : d, live: d === Infinity };
    }
  }
  let yt = null;
  if (/(^|\.)(youtube\.com|youtube-nocookie\.com)$/i.test(location.hostname)) {
    for (const s of document.scripts) {
      const text = s.textContent || "";
      const at = text.indexOf('"videoDetails":{"videoId":"');
      if (at < 0) continue;
      const chunk = text.slice(at, at + 30000);
      const id = /"videoId":"([A-Za-z0-9_-]{11})"/.exec(chunk);
      const len = /"lengthSeconds":"(\d+)"/.exec(chunk);
      if (id && len && Number(len[1]) > 0) yt = { id: id[1], seconds: Number(len[1]) };
      break;
    }
  }
  return { url: location.href, title: document.title, video: best, yt };
}

// From readFrameMedia's results, the length of the video at url:
// { duration } or { live: true }, or null if no frame knows it.
// includeTop: the tab's own page counts too (it is the video's page).
function frameLength(results, url, includeTop) {
  const ytId = (/[?&]v=([A-Za-z0-9_-]{11})/.exec(url) || [])[1];
  let best = null;
  let yt = null;
  for (const r of results || []) {
    const m = r && r.result;
    if (!m) continue;
    const mine = (includeTop && r.frameId === 0) || (PMP3Sites.isVideoUrl(m.url) && PMP3Sites.cleanUrl(m.url) === url);
    if (!mine) continue;
    if (m.video && (!best || m.video.area > best.area)) best = m.video;
    if (m.yt && ytId && m.yt.id === ytId) yt = m.yt;
  }
  if (best && best.live) return { live: true, source: "page" };
  if (best && best.duration > 0) return { duration: best.duration, source: "page" };
  if (yt) return { duration: yt.seconds, source: "page" };
  return null;
}

// The video "Download MP3 of this tab" would save, and its length if the
// page or (for Rumble) the site's oEmbed lookup tells it quickly. Otherwise
// needsProbe: the popup then asks probeLength (yt-dlp, a few seconds).
async function tabLength(tab) {
  if (!tab || !/^https?:/i.test(tab.url || "")) return { ok: false, none: true };
  const found = await resolveTabVideo(tab, { titles: false });
  if (!found) return { ok: false, none: true };
  if (found.choices) return { ok: true, choices: found.choices.length };
  const url = found.url;
  try {
    const results = await chrome.scripting.executeScript({ target: { tabId: tab.id, allFrames: true }, func: readFrameMedia });
    const len = frameLength(results, url, !found.embedded);
    if (len) return { ok: true, url, ...len };
  } catch (e) {
    /* a page we may not read */
  }
  const site = PMP3Sites.siteForUrl(url);
  if (site && site.name === "Rumble") {
    const info = await oembedInfo({ site: "Rumble", url });
    if (info && info.duration > 0) return { ok: true, url, duration: info.duration, source: "rumble" };
  }
  const cached = await cachedProbe(url);
  if (cached) return { ...cached, url };
  return { ok: true, url, needsProbe: true };
}

// yt-dlp reads the length without downloading (through the helper). The
// answer is kept for this browser session: 6 hours, a failure 10 minutes.
const PROBE_KEEP_MS = 6 * 3600 * 1000;
const PROBE_FAIL_KEEP_MS = 10 * 60 * 1000;
const probing = new Map();
async function cachedProbe(url) {
  try {
    const key = "len:" + url;
    const c = (await chrome.storage.session.get(key))[key];
    if (c && Date.now() - c.at < (c.ok ? PROBE_KEEP_MS : PROBE_FAIL_KEEP_MS)) return c;
  } catch (e) {
    /* no session storage */
  }
  return null;
}
async function probeLength(url) {
  if (!/^https?:/i.test(url)) return { ok: false, error: "No web address" };
  const cached = await cachedProbe(url);
  if (cached) return cached;
  if (!probing.has(url)) {
    probing.set(
      url,
      (async () => {
        const r = await native({ cmd: "probe", url });
        const v = r.ok
          ? { ok: true, duration: Number(r.duration) || 0, live: !!r.live, source: "yt-dlp", at: Date.now() }
          : { ok: false, error: r.error || "", noVideo: !!r.noVideo, at: Date.now() };
        // (a helper that is missing or too old to know "probe" is not the video's fault)
        if (r.ok || !(r.notInstalled || /unknown command/i.test(r.error || "")))
          await chrome.storage.session.set({ ["len:" + url]: v }).catch(() => {});
        return v;
      })().finally(() => probing.delete(url))
    );
  }
  return probing.get(url);
}

// Embedded X / Telegram posts are often just text. Look inside each one and
// keep only those that hold a video (or that could not be looked into).
async function dropPostsWithoutVideo(tabId, videos) {
  const isPost = (v) => {
    const s = PMP3Sites.siteForUrl(v.url);
    return !!(s && s.posts);
  };
  if (!videos.some(isPost)) return videos;
  const hasVideo = {};
  try {
    const results = await chrome.scripting.executeScript({
      target: { tabId, allFrames: true },
      func: () => ({
        url: location.href,
        video: !!document.querySelector(
          "video, .tgme_widget_message_video_player, .tgme_widget_message_roundvideo_player, " +
            "[data-testid='videoPlayer'], [data-testid='videoComponent'], [data-testid='playButton'], " +
            "[aria-label='Play'], [aria-label='Play video']"
        ),
      }),
    });
    for (const r of results || []) {
      if (r.result && PMP3Sites.isVideoUrl(r.result.url)) hasVideo[PMP3Sites.cleanUrl(r.result.url)] = r.result.video;
    }
  } catch (e) {
    return videos;
  }
  return videos.filter((v) => !isPost(v) || hasVideo[v.url] !== false);
}

// Shown in the page when it has several videos: a drop-down sorted by size
// (largest first); the selected player is outlined so it is clear which is
// which. Runs inside the page, so it must not use anything from this file.
function showVideoChooser(videos, speed, format, speeds) {
  const kind = format === "mp4" ? "MP4 video" : speeds ? (speeds.length === 3 ? "three MP3s" : "two MP3s") : "MP3";
  const outSpeeds = speeds || [Number(speed) || 1]; // the length of each file this makes
  if (speeds) speed = speeds.slice(0, -1).join("x, ") + "x and " + speeds[speeds.length - 1];
  const old = document.getElementById("pmp3-chooser");
  if (old) old.remove();
  const frames = document.querySelectorAll("iframe, embed, object");
  let outlined = null;
  const outline = (v) => {
    if (outlined) {
      outlined.el.style.outline = outlined.prev;
      outlined = null;
    }
    const el = v && frames[v.index];
    if (!el) return;
    outlined = { el, prev: el.style.outline };
    el.style.outline = "5px solid #34a046";
    el.scrollIntoView({ block: "center", behavior: "smooth" });
  };
  const esc = (t) => String(t).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
  const hms = (s) => {
    s = Math.round(s);
    const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), x = s % 60;
    return (h ? h + ":" + String(m).padStart(2, "0") : m) + ":" + String(x).padStart(2, "0");
  };
  const host = document.createElement("div");
  host.id = "pmp3-chooser";
  host.style.cssText = "all:initial;position:fixed;z-index:2147483647;top:16px;right:16px;";
  const root = host.attachShadow({ mode: "open" });
  root.innerHTML = `
    <style>
      .b { font: 14px/1.35 "Segoe UI", system-ui, sans-serif; color: #fff; background: #1f2a22; width: 470px;
           border-left: 5px solid #34a046; border-radius: 8px; padding: 12px 14px; box-shadow: 0 6px 24px rgba(0,0,0,.4); }
      .h { font-weight: 600; margin-bottom: 8px; }
      ul { list-style: none; margin: 0 0 10px; padding: 0; max-height: 60vh; overflow-y: auto; }
      li { background: #2b372e; border: 2px solid transparent; border-radius: 6px; padding: 7px 9px; margin-bottom: 6px;
           cursor: pointer; display: flex; gap: 8px; }
      li:hover { background: #33423a; }
      li[aria-selected="true"] { border-color: #34a046; background: #2f4535; }
      .n { font-weight: 700; color: #8fd19e; min-width: 1.4em; }
      .t { font-weight: 600; }
      .d { font-size: 12px; opacity: .75; margin-top: 2px; }
      .r { display: flex; gap: 8px; justify-content: flex-end; }
      button { font: inherit; padding: 6px 14px; border-radius: 6px; border: 0; cursor: pointer; }
      .go { background: #34a046; color: #fff; font-weight: 600; }
      .no { background: #3a463d; color: #fff; }
      .s { font-size: 12px; opacity: .8; margin-top: 8px; }
    </style>
    <div class="b">
      <div class="h">🎧 This page has ${videos.length} videos. Which one?</div>
      <ul role="listbox" tabindex="0"></ul>
      <div class="r"><button class="no">Cancel</button><button class="go">Download ${kind} at ${speed}x</button></div>
      <div class="s">Largest first. Click to select (outlined in green on the page), double-click to download.</div>
    </div>`;
  const list = root.querySelector("ul");
  let selected = 0;
  const items = videos.map((v, i) => {
    const li = document.createElement("li");
    li.setAttribute("role", "option");
    const id = (v.url.match(/[?&]v=([\w-]+)/) || v.url.match(/\/(?:embed|video|status)\/([\w-]+)/) || [])[1] || "";
    const name = v.title || `${v.site || "Video"} video${id ? " " + id : ""} (title not shown yet)`;
    const lengths = v.duration
      ? (format === "mp4" ? "MP4 " : "MP3 ") + outSpeeds.map((s) => hms(v.duration / s) + (outSpeeds.length > 1 || s !== 1 ? ` at ${s}x` : "")).join(", ")
      : "";
    const details = [v.channel, v.duration ? "video " + hms(v.duration) : "", lengths, v.site, `${v.width}x${v.height}`, i === 0 ? "largest" : ""]
      .filter(Boolean)
      .join(" · ");
    li.innerHTML = `<span class="n">${i + 1}</span><span><div class="t">${esc(name)}</div><div class="d">${esc(details)}</div></span>`;
    li.addEventListener("click", () => select(i));
    li.addEventListener("dblclick", () => {
      select(i);
      go();
    });
    list.appendChild(li);
    return li;
  });
  function select(i) {
    selected = i;
    items.forEach((li, k) => li.setAttribute("aria-selected", String(k === i)));
    items[i].scrollIntoView({ block: "nearest" });
    outline(videos[i]);
  }
  const close = () => {
    outline(null);
    host.remove();
    document.removeEventListener("keydown", onKey, true);
  };
  const onKey = (e) => {
    if (e.key === "Escape") close();
    else if (e.key === "ArrowDown") { select(Math.min(videos.length - 1, selected + 1)); e.preventDefault(); }
    else if (e.key === "ArrowUp") { select(Math.max(0, selected - 1)); e.preventDefault(); }
    else if (e.key === "Enter") { go(); e.preventDefault(); }
  };
  function go() {
    const v = videos[selected];
    if (!root.querySelector(".r")) return; // already sent
    root.querySelector(".r").remove();
    list.style.pointerEvents = "none";
    root.querySelector(".s").textContent = "Sending to Podcast MP3...";
    chrome.runtime.sendMessage({ type: "start", url: v.url, title: v.title, format, speeds }, (reply) => {
      root.querySelector(".s").textContent =
        reply && reply.ok ? `${kind[0].toUpperCase() + kind.slice(1)} download started at ${reply.speed}x: ${v.title || v.url}` : "Could not start: " + ((reply && reply.error) || "no answer");
      setTimeout(close, reply && reply.ok ? 3000 : 9000);
    });
  }
  document.addEventListener("keydown", onKey, true);
  root.querySelector(".no").addEventListener("click", close);
  root.querySelector(".go").addEventListener("click", go);
  (document.body || document.documentElement).appendChild(host);
  select(0);
}

async function sendTab(tab, format, speeds) {
  if (!tab) return { ok: false, error: "No tab" };
  // Written down first: if the tab or Edge is closed while the page is still
  // being looked at, the page address is sent the next time Edge starts.
  const jobId = newJobId();
  const early = /^https?:/i.test(tab.url || "")
    ? savePending(jobId, { url: PMP3Sites.isVideoUrl(tab.url) ? PMP3Sites.cleanUrl(tab.url) : tab.url, title: tab.title || "",
        format, speeds: Array.isArray(speeds) ? speeds : null, created: Date.now() })
    : null;
  const found = await resolveTabVideo(tab);
  if (early) await early;
  if (!found || found.choices) await dropPending(jobId); // nothing to start yet (or the chooser decides)
  if (!found) return { ok: false, error: "This tab does not show a web page with a video." };
  if (found.choices) {
    const p = await prefs();
    await chrome.scripting.executeScript({ target: { tabId: tab.id }, func: showVideoChooser, args: [found.choices, p.speed, format === "mp4" ? "mp4" : "mp3", format === "mp4" ? null : speeds || null] });
    return { ok: true, choosing: true, count: found.choices.length };
  }
  const { url, title } = found;
  const reply = await startJob(url, title, format, speeds, jobId);
  const text = reply.ok ? [startedText(reply), title] : ["Podcast MP3 could not start", reply.error];
  chrome.tabs.sendMessage(tab.id, { type: "toast", text, kind: reply.ok ? "" : "error" }).catch(() => {});
  return reply;
}

chrome.commands.onCommand.addListener(async (command, tab) => {
  if (command === "send-current-page") {
    if (!tab) [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
    sendTab(tab);
  }
});

// Each kind of target gets two entries: MP3 (audio) and MP4 (the video itself,
// with the same speed and volume changes). Edge groups them under
// "Podcast MP3 Downloader" in the right-click menu.
const LINK_PATTERNS = [
  "*://*.rumble.com/v*",
  "*://*.rumble.com/embed/*",
  "*://*.youtube.com/watch*",
  "*://*.youtube.com/shorts/*",
  "*://*.youtube.com/live/*",
  "*://youtu.be/*",
  "*://*.x.com/*/status/*",
  "*://*.twitter.com/*/status/*",
  "*://t.me/*/*",
  "*://telegram.me/*/*",
];
const MENU_TITLES = { mp3: "Download MP3 of this video", mp4: "Download MP4 video of this video" };

function setupMenus() {
  chrome.contextMenus.removeAll(() => {
    for (const format of ["mp3", "mp4"]) {
      const suffix = format === "mp4" ? "-mp4" : "";
      chrome.contextMenus.create({
        id: "pmp3-link" + suffix,
        title: MENU_TITLES[format],
        contexts: ["link"],
        targetUrlPatterns: LINK_PATTERNS,
      });
      // One entry for the page itself and for embedded players (right-clicking
      // inside an embedded player counts as both "page" and "frame"; separate
      // entries for each showed up twice). Works on any web site.
      chrome.contextMenus.create({
        id: "pmp3-page" + suffix,
        title: MENU_TITLES[format],
        contexts: ["page", "frame", "video"],
        documentUrlPatterns: ["http://*/*", "https://*/*"],
      });
    }
  });
}

function onMenuClick(info, tab) {
  const id = String(info.menuItemId);
  const format = id.endsWith("-mp4") ? "mp4" : "mp3";
  const startAndToast = (url, frameId) =>
    startJob(PMP3Sites.cleanUrl(url), "", format).then((reply) => {
      const text = reply.ok ? [startedText(reply), url] : ["Podcast MP3 could not start", reply.error];
      if (tab)
        chrome.tabs
          .sendMessage(tab.id, { type: "toast", text, kind: reply.ok ? "" : "error" }, frameId ? { frameId } : undefined)
          .catch(() => {});
    });
  if (id.startsWith("pmp3-link") && info.linkUrl && PMP3Sites.isVideoUrl(info.linkUrl)) {
    startAndToast(info.linkUrl);
  } else if (id.startsWith("pmp3-page")) {
    if (info.frameUrl && PMP3Sites.isVideoUrl(info.frameUrl)) {
      // Right-click inside an embedded player: that player's video.
      startAndToast(info.frameUrl, info.frameId);
    } else {
      sendTab(tab, format); // the page's video, or the chooser if it has several
    }
  }
}
chrome.contextMenus.onClicked.addListener(onMenuClick);

// ---- lifecycle -------------------------------------------------------------
// Pages that were already open when the extension was installed or updated
// have no page script yet; add it so middle-click works without a reload.
async function injectIntoOpenTabs() {
  const { content_scripts: [cs] } = chrome.runtime.getManifest();
  const tabs = await chrome.tabs.query({ url: cs.matches });
  for (const t of tabs) {
    chrome.scripting
      .executeScript({ target: { tabId: t.id, allFrames: true }, files: cs.js })
      .catch(() => {});
  }
  // Players embedded on other sites live in frames of tabs with any address.
  const all = await chrome.tabs.query({ url: ["http://*/*", "https://*/*"] });
  for (const t of all) {
    let frames = [];
    try {
      frames = (await chrome.webNavigation.getAllFrames({ tabId: t.id })) || [];
    } catch (e) {
      continue;
    }
    for (const f of frames) {
      if (f.frameId !== 0 && PMP3Sites.isVideoUrl(f.url))
        chrome.scripting.executeScript({ target: { tabId: t.id, frameIds: [f.frameId] }, files: cs.js }).catch(() => {});
    }
  }
}

chrome.runtime.onInstalled.addListener(() => {
  setupMenus();
  injectIntoOpenTabs();
  chrome.alarms.create("versionCheck", { periodInMinutes: 5 });
  checkVersion();
  afterUpdateReload();
});

chrome.runtime.onStartup.addListener(() => {
  chrome.alarms.create("versionCheck", { periodInMinutes: 5 });
  checkVersion();
});

// Each time the background page starts (Edge started, or it woke up).
resumePending();

chrome.alarms.onAlarm.addListener((a) => {
  if (a.name === "versionCheck") checkVersion();
  else if (a.name.startsWith("clear:")) chrome.notifications.clear(a.name.slice(6));
});
