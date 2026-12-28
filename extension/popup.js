// Podcast MP3 Downloader - toolbar popup.
/* global chrome, PMP3Sites */
"use strict";

const SPEEDS = [1, 1.25, 1.5, 1.75, 2, 2.5];
const DEFAULTS = { speed: 1.5, bitrateKbps: 192, volume: 1.25, balance: 0, channelDebug: false, maxParallel: 3 };
const manifest = chrome.runtime.getManifest();
const myVersion = manifest.version_name || manifest.version;
const $ = (id) => document.getElementById(id);

function bg(msg) {
  return new Promise((resolve) => chrome.runtime.sendMessage(msg, (r) => resolve(r || { ok: false })));
}

function native(payload) {
  return bg({ type: "native", payload });
}

function notice(html, good) {
  const n = $("notice");
  if (!html) {
    n.hidden = true;
    return;
  }
  n.innerHTML = html;
  n.classList.toggle("good", !!good);
  n.hidden = false;
}

function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
}

// ---- the length of the MP3 this tab gives -----------------------------------
// tabLen: { duration } (seconds, before the speed change), { live },
// { choices: n }, { checking }, { unknown }, { none }, { article } (yt-dlp
// found no video or audio on the page at all); null = not asked yet.
let tabLen = null;
let currentSpeed = DEFAULTS.speed;

// 1:23:45 or 55:50
function hms(seconds) {
  const s = Math.round(seconds);
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), x = s % 60;
  return (h ? h + ":" + String(m).padStart(2, "0") : m) + ":" + String(x).padStart(2, "0");
}

// The text of the line at the top (HTML).
function lengthLine(len, speed) {
  const head = "MP3 length: ";
  const muted = (t) => `<span class="muted">${t}</span>`;
  if (!len || len.checking) return head + muted(len && len.slow ? "asking yt-dlp..." : "checking...");
  if (len.none) return head + muted("this tab has no video");
  if (len.article) return head + muted("no video or audio on this page");
  if (len.live) return head + muted("a live stream has no set length");
  if (len.choices) return head + muted(`${len.choices} videos here, each length is in the list`);
  if (!(len.duration > 0)) return head + muted("not known until the download starts");
  const at = Math.abs(speed - 1) < 0.001 ? " at 1x" : ` at ${speed}x`;
  return head + `<b>${hms(len.duration / speed)}</b>${at}` + (Math.abs(speed - 1) < 0.001 ? "" : " " + muted(`(video ${hms(len.duration)})`));
}

function showLength() {
  const el = $("length");
  el.innerHTML = lengthLine(tabLen, currentSpeed);
  el.title = el.innerText;
  // The length at each speed on the speed buttons' tooltips.
  const d = tabLen && tabLen.duration > 0 ? tabLen.duration : 0;
  [...$("speeds").children].forEach((b, i) => {
    b.title = d ? `MP3 length at ${SPEEDS[i]}x: ${hms(d / SPEEDS[i])}` : "";
  });
  for (const b of $("pairs").children) {
    const speeds = (b.dataset.speeds || "").split(",").map(Number).filter(Boolean);
    b.title = b.dataset.baseTitle + (d && speeds.length ? ` - lengths ${speeds.map((s) => hms(d / s)).join(", ")}` : "");
  }
}

async function loadLength() {
  tabLen = { checking: true };
  showLength();
  const tab = await myTab;
  const r = await bg({ type: "tabLength", tab });
  if (!r.ok) tabLen = r.none ? { none: true } : r.noVideo ? { article: true } : { unknown: true };
  else if (r.needsProbe) {
    tabLen = { checking: true, slow: true };
    showLength();
    const p = await bg({ type: "probeLength", url: r.url });
    tabLen = p.ok ? { duration: p.duration, live: p.live } : p.noVideo ? { article: true } : { unknown: true };
  } else tabLen = r;
  showLength();
  if (tabLen.article) notice(NO_VIDEO_TEXT);
}

async function renderSpeeds() {
  const p = await chrome.storage.local.get(DEFAULTS);
  currentSpeed = Number(p.speed) || DEFAULTS.speed;
  const box = $("speeds");
  box.innerHTML = "";
  for (const s of SPEEDS) {
    const b = document.createElement("button");
    b.textContent = s + "x";
    b.setAttribute("role", "radio");
    b.setAttribute("aria-checked", String(Math.abs(s - p.speed) < 0.001));
    b.addEventListener("click", async () => {
      await chrome.storage.local.set({ speed: s });
      native({ cmd: "setSettings", settings: { speed: s } });
      renderSpeeds();
    });
    box.appendChild(b);
  }
  renderPairs();
  showLength();
  $("bitrate").value = String(p.bitrateKbps);
  $("maxParallel").value = String(p.maxParallel);
  if (!$("maxParallel").value) $("maxParallel").value = "3";
  $("volume").value = String(p.volume);
  showVolume(p.volume);
  $("balance").value = String(Number(p.balance) || 0);
  showBalance(Number(p.balance) || 0);
  $("channelDebug").checked = p.channelDebug === true;
}

// Small "both" buttons centered over the gap between two neighbouring speed
// buttons, with a line to each of the two: one download saved as two MP3s
// (e.g. 1.25x and 1.5x), so the speed can be switched part way through.
// Above them, "All 3" buttons over the gap between two neighbouring "both"
// buttons, with a line to each: three MP3s (e.g. 1.25x, 1.5x and 1.75x).
const ROW = 29; // height of one row of small buttons plus its lines
function renderPairs() {
  const wrap = $("pairs").parentElement;
  const pairs = $("pairs");
  const svg = $("pairLines");
  const speedButtons = [...$("speeds").children];
  pairs.innerHTML = "";
  svg.innerHTML = "";
  if (speedButtons.length < 2) return;
  const base = wrap.getBoundingClientRect();
  const ns = "http://www.w3.org/2000/svg";
  // A line with a small arrow head from (x1, y1) down to (x2, y2).
  const arrow = (x1, y1, x2, y2) => {
    const line = document.createElementNS(ns, "line");
    line.setAttribute("x1", x1);
    line.setAttribute("y1", y1);
    line.setAttribute("x2", x2);
    line.setAttribute("y2", y2 - 1);
    const dx = x2 - x1, dy = y2 - y1, len = Math.hypot(dx, dy), ux = dx / len, uy = dy / len;
    const bx = x2 - ux * 4.5, by = y2 - uy * 4.5;
    const head = document.createElementNS(ns, "path");
    head.setAttribute("d", `M${x2},${y2} L${bx - uy * 2.6},${by + ux * 2.6} L${bx + uy * 2.6},${by - ux * 2.6} Z`);
    svg.append(line, head);
    return [line, head];
  };
  // One small button at (cx, top) pointing at two targets {el, x, y}.
  const make = (label, cx, top, speeds, targets, highlight) => {
    const btn = document.createElement("button");
    btn.textContent = label;
    btn.style.left = cx + "px";
    btn.style.top = top + "px";
    const list = speeds.slice(0, -1).join("x, ") + "x and " + speeds[speeds.length - 1] + "x";
    const n = speeds.length === 3 ? "three" : "two";
    btn.title = `Download ${n} MP3s of this tab: ${list} (downloaded once, saved at each speed)`;
    btn.dataset.baseTitle = btn.title;
    btn.dataset.speeds = speeds.join(",");
    btn.setAttribute("aria-label", `Download MP3s at ${list}`);
    btn.className = speeds.length === 3 ? "all3" : "pair";
    pairs.appendChild(btn);
    const marks = [];
    for (const t of targets) marks.push(...arrow(cx, top + 17, t.x, t.y));
    const hl = (on) => {
      for (const m of marks) m.classList.toggle("hl", on);
      for (const el of highlight) el.classList.toggle("pairhl", on);
    };
    btn.addEventListener("mouseenter", () => hl(true));
    btn.addEventListener("mouseleave", () => hl(false));
    btn.addEventListener("focus", () => hl(true));
    btn.addEventListener("blur", () => hl(false));
    btn.addEventListener("click", () => sendTab("mp3", speeds));
    return btn;
  };
  const speedTop = 2 * ROW; // the speed buttons start below both rows
  const both = [];
  for (let i = 0; i + 1 < speedButtons.length; i++) {
    const left = speedButtons[i].getBoundingClientRect();
    const right = speedButtons[i + 1].getBoundingClientRect();
    const cx = (left.right + right.left) / 2 - base.left;
    const b = make("both", cx, ROW, [SPEEDS[i], SPEEDS[i + 1]], [
      { x: left.left + left.width * 0.72 - base.left, y: speedTop - 1 },
      { x: right.left + right.width * 0.28 - base.left, y: speedTop - 1 },
    ], [speedButtons[i], speedButtons[i + 1]]);
    both.push({ b, cx });
  }
  // Measure the "both" buttons once they are laid out, then add "All 3".
  for (let i = 0; i + 1 < both.length; i++) {
    const l = both[i].b.getBoundingClientRect(), r = both[i + 1].b.getBoundingClientRect();
    const cx = (l.right + r.left) / 2 - base.left;
    make("All 3", cx, 0, [SPEEDS[i], SPEEDS[i + 1], SPEEDS[i + 2]], [
      { x: l.left + l.width * 0.75 - base.left, y: ROW - 1 },
      { x: r.left + r.width * 0.25 - base.left, y: ROW - 1 },
    ], [both[i].b, both[i + 1].b, speedButtons[i], speedButtons[i + 1], speedButtons[i + 2]]);
  }
}
window.addEventListener("resize", () => {
  renderPairs();
  showLength();
});

function showVolume(v) {
  $("volumeValue").textContent = Number(v).toFixed(2).replace(/0$/, "") + "x";
}

$("volume").addEventListener("input", () => showVolume($("volume").value));
$("volume").addEventListener("change", async () => {
  const v = Math.round(Number($("volume").value) * 100) / 100;
  await chrome.storage.local.set({ volume: v });
  native({ cmd: "setSettings", settings: { volume: v } });
});

// Left/right balance: 0 = even; 0.5 = the right side 1.5x as loud as the
// left; -1 = the left side 2x as loud as the right.
function showBalance(b) {
  b = Number(b);
  const n = (1 + Math.abs(b)).toFixed(1).replace(/\.0$/, "");
  $("balanceValue").textContent = Math.abs(b) < 0.05 ? "Even" : `${b > 0 ? "Right" : "Left"} ${n}x louder`;
}
async function saveBalance(b) {
  b = Math.abs(b) < 0.05 ? 0 : Math.round(b * 10) / 10;
  $("balance").value = String(b);
  showBalance(b);
  await chrome.storage.local.set({ balance: b });
  native({ cmd: "setSettings", settings: { balance: b } });
}
$("balance").addEventListener("input", () => showBalance($("balance").value));
$("balance").addEventListener("change", () => saveBalance(Number($("balance").value)));
$("balance").addEventListener("dblclick", () => saveBalance(0));
$("balanceEven").addEventListener("click", () => saveBalance(0));
$("channelDebug").addEventListener("change", async () => {
  const on = $("channelDebug").checked;
  await chrome.storage.local.set({ channelDebug: on });
  native({ cmd: "setSettings", settings: { channelDebug: on } });
});

$("bitrate").addEventListener("change", async () => {
  const v = Number($("bitrate").value);
  await chrome.storage.local.set({ bitrateKbps: v });
  native({ cmd: "setSettings", settings: { bitrateKbps: v } });
});

$("maxParallel").addEventListener("change", async () => {
  const v = Number($("maxParallel").value);
  await chrome.storage.local.set({ maxParallel: v });
  native({ cmd: "setSettings", settings: { maxParallel: v } });
});

async function showVersions() {
  $("extVersion").textContent = myVersion;
  const ping = await bg({ type: "ping", full: true });
  const v = $("versions");
  if (!ping.ok) {
    v.innerHTML = `Extension v${escapeHtml(myVersion)} &nbsp;·&nbsp; <span class="bad">Helper not connected</span>`;
    notice(
      "The helper program is not connected.<br>Open the folder where you unzipped Podcast MP3 and run " +
        "<b>PodcastMP3.exe</b> once. Then reopen this popup.<br><small>" +
        escapeHtml(ping.error || "") +
        "</small>"
    );
    $("sendTab").disabled = true;
    $("sendTabVideo").disabled = true;
    $("update").disabled = true;
    for (const b of $("pairs").children) b.disabled = true;
    return false;
  }
  const match = ping.hostVersionFull && myVersion === ping.hostVersionFull;
  v.innerHTML =
    `Extension v${escapeHtml(myVersion)}<br>Helper v${escapeHtml(ping.hostVersionFull)}` +
    (ping.builder ? ` · <b>${escapeHtml(ping.builder)}</b> ` : " ") +
    (match ? '<span class="ok">✓ matched</span>' : '<span class="bad">⚠ different version</span>') +
    (ping.ytdlp ? `<br>yt-dlp ${escapeHtml(ping.ytdlp)}` : "");
  v.title = v.innerText; // (the box has a fixed height; the full text on hover)
  if (ping.reloading) {
    notice(`New extension files found on disk (v${escapeHtml(ping.extensionOnDisk)}). Reloading the extension now - reopen this popup in a moment.`);
  } else if (ping.versionMismatch) {
    notice(
      `Edge is running extension v${escapeHtml(myVersion)}, but the files in <code>${escapeHtml(ping.extensionDir)}</code> ` +
        `are v${escapeHtml(ping.extensionOnDisk)}. Open <b>edge://extensions</b> and press <b>Reload</b> on Podcast MP3 Downloader ` +
        `(or check that Edge loaded the extension from that folder).`
    );
  } else if (!match) {
    notice("The helper program and the extension are from different releases. Unzip the latest release over your install folder.");
  }
  return true;
}

function jobLine(j) {
  const li = document.createElement("li");
  const title = (j.format === "mp4" ? "🎬 " : "") + (j.channel ? j.channel + " - " : "") + (j.title || j.url);
  const final = ["done", "failed", "cancelled"].includes(j.state);
  const msg = j.state === "failed" ? j.error || "Failed" : j.message || j.state;
  li.innerHTML =
    `<div class="t" title="${escapeHtml(title)}">${escapeHtml(title)}</div>` +
    (final ? "" : `<div class="bar"><div style="width:${Math.max(2, j.percent || 0)}%"></div></div>`) +
    `<div class="m ${j.state === "failed" ? "err" : ""}">${escapeHtml(msg)}${j.state === "done" ? "" : " · " + escapeHtml(j.speed) + "x" + (j.speed2 ? " + " + escapeHtml(j.speed2) + "x" : "") + (j.speed3 ? " + " + escapeHtml(j.speed3) + "x" : "")}` +
    `${j.route ? " · via " + escapeHtml(j.route) : ""}</div>` +
    `<div class="acts"></div>`;
  const acts = li.querySelector(".acts");
  const add = (label, fn) => {
    const b = document.createElement("button");
    b.className = "link";
    b.textContent = label;
    b.addEventListener("click", fn);
    acts.appendChild(b);
  };
  if (j.state === "done") add("Show file", () => native({ cmd: "open", jobId: j.id }));
  if (!final) add("Cancel", () => native({ cmd: "cancel", jobId: j.id }).then(refreshJobs));
  if (j.state === "failed")
    add("Try again", () =>
      bg({ type: "start", url: j.url, title: j.title, format: j.format, speeds: [j.speed, j.speed2, j.speed3].filter(Boolean) }).then(refreshJobs));
  return li;
}

let refreshTimer = null;
async function refreshJobs() {
  clearTimeout(refreshTimer);
  const r = await bg({ type: "jobs", max: 8 });
  const ul = $("jobs");
  if (!r.ok) return;
  ul.innerHTML = "";
  if (!r.jobs.length) ul.innerHTML = '<li class="empty">None yet</li>';
  for (const j of r.jobs) ul.appendChild(jobLine(j));
  const active = r.jobs.some((j) => !["done", "failed", "cancelled"].includes(j.state));
  refreshTimer = setTimeout(refreshJobs, active ? 1000 : 4000);
}

// The tab this popup belongs to, noted when the popup opens: the click then
// carries it along, so closing the tab right after clicking cannot make the
// extension pick another tab (or none).
const myTab = chrome.tabs
  .query({ active: true, currentWindow: true })
  .then(([t]) => (t && /^https?:/i.test(t.url || "") ? { id: t.id, url: t.url, title: t.title || "" } : null))
  .catch(() => null);

const NO_VIDEO_TEXT =
  "This page has no video or audio to download &ndash; it looks like a written article. " +
  "To listen to it, use the <b>Report to MP3</b> extension instead (its <b>Create MP3 of this page</b> button).";

async function sendTab(format, speeds) {
  // yt-dlp has already found nothing to download here: say so instead of starting a job that fails.
  if (tabLen && tabLen.article) return notice(NO_VIDEO_TEXT);
  notice("Starting...", true);
  const reply = await bg({ type: "sendTab", format, speeds, tab: await myTab });
  if (!reply.ok) notice(escapeHtml(reply.error || "Could not start"));
  else if (reply.choosing) {
    // The chooser is on the page; get out of its way.
    notice(`This page has ${reply.count} videos. Pick one in the box on the page.`);
    setTimeout(() => window.close(), 1200);
    return;
  } else {
    notice("&#10003; Started &mdash; the helper has it. You can close this tab or window now.", true);
  }
  refreshJobs();
}
$("sendTab").addEventListener("click", () => sendTab("mp3"));
$("sendTabVideo").addEventListener("click", () => sendTab("mp4"));

$("openFolder").addEventListener("click", () => native({ cmd: "open" }));
$("openApp").addEventListener("click", () => native({ cmd: "openApp" }));
// ---- one-click update (the background page runs it and keeps the status) ----
function showUpdate(st) {
  const box = $("updateBox");
  const btn = $("update");
  if (!st || !st.state || st.state === "idle") {
    box.hidden = true;
    btn.disabled = false;
    btn.textContent = "⟳ Update";
    return;
  }
  const running = st.state === "running";
  btn.disabled = running;
  btn.textContent = running ? "Updating..." : "⟳ Update";
  box.hidden = false;
  box.classList.toggle("failed", st.state === "failed");
  $("updateStep").textContent = st.step || (running ? "Updating..." : "");
  const ul = $("updateLines");
  ul.innerHTML = "";
  for (const line of st.lines || []) {
    const li = document.createElement("li");
    li.textContent = line;
    if (/could not|failed|in use|not complete|incomplete|running\./i.test(line)) li.className = "err";
    ul.appendChild(li);
  }
}

$("update").addEventListener("click", async () => {
  showUpdate({ state: "running", step: "Starting the update..." });
  const r = await bg({ type: "updateTools" });
  if (!r.ok) showUpdate({ state: "failed", step: r.error || "Could not start the update" });
});

chrome.storage.onChanged.addListener((changes, area) => {
  if (area === "local" && changes.updateStatus) showUpdate(changes.updateStatus.newValue);
});

async function restoreUpdate() {
  // The helper keeps the status of the last update (it survives a reload of
  // the extension); show a running one, or a finished one for 10 minutes.
  const r = await bg({ type: "updateStatus" });
  const st = r.ok && r.status ? r.status : (await chrome.storage.local.get("updateStatus")).updateStatus;
  const fresh = st && (st.state === "running" || Date.now() / 1000 - (st.updated || 0) < 600);
  showUpdate(fresh ? st : null);
}

(async () => {
  await renderSpeeds();
  loadLength();
  restoreUpdate();
  if (await showVersions()) refreshJobs();
})();
