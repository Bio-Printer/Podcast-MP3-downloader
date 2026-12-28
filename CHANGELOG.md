# Changelog

## 0.1.33

- The cover picture in each MP3 is now a 600 x 600 square. A wide (16:9)
  thumbnail is fitted inside the square with black bars above and below, so
  nothing is cut off (earlier: up to 800 pixels wide, same shape as the
  thumbnail). Car stereos and phone players expect square album art.
- The cover JPEG now has the standard JFIF header that some strict players
  look for. It is still stored the same way otherwise: ID3v2.3, one picture,
  marked as the front cover.
- Tests: pmp3tests checks the cover picture settings.

## 0.1.32

- Many downloads can be queued without slowing the computer down. yt-dlp,
  deno and ffmpeg now run at low priority: idle CPU priority (they only use
  the processor when nothing else wants it, also every program they start),
  low disk priority and low memory priority. The progress windows and the
  helper Edge talks to run at above-normal priority, so a middle-click still
  opens its window at once while other downloads are busy. Downloads take
  longer while you keep the computer busy with something else.
- At most 3 downloads run at the same time; more wait in their progress
  window ("Waiting: 3 downloads are running. This one starts when one of
  them is done.") and start roughly in the order they were queued. Change the number
  under "Downloads at once" in the toolbar popup (1 to 15). Cancel works on
  a waiting download too. A changed number counts for downloads started
  after the change.
- The popup's "MP3 length" lookup still runs at normal priority, so it
  answers quickly while downloads are running.
- Tests: pmp3tests covers the download slots (taking, waiting, waking on
  cancel, a job waiting and then going on), the new setting and the lower
  priority of the tools (nice 10 on Linux).

## 0.1.31

- A page with no video or audio at all, such as a written news article (for
  example on ZeroHedge), now gets a plain message instead of yt-dlp's
  "ERROR: Unsupported URL": "This page has no video or audio to download - it
  looks like a written article. To listen to an article, use the Report to MP3
  extension instead".
- The toolbar popup finds this out while it works out the MP3 length: the top
  line then says "no video or audio on this page", the same advice appears
  below it, and "Download MP3 of this tab" shows the advice instead of
  starting a download that can only fail.
- Helper: the "probe" command adds "noVideo": true to its answer for such
  pages.
- Tests: pmp3tests covers recognising the "no video" errors; test_length.mjs
  the popup's new line.

## 0.1.30

- The download progress window no longer covers the taskbar's clock, date and
  tray icons. It still opens in the bottom-right corner, but now 24 pixels
  above the taskbar, also when the taskbar hides itself (Windows then reports
  the whole screen as free, so the window used to reach down over the bar
  whenever it popped up) and when the taskbar is on another edge.
- It opens on the screen you are working on (the one under the mouse) and is
  sized for that screen's scale; before, it always used the main screen.
- If the taskbar moves or changes, or the screen's scale changes, while the
  window is open, it moves back above the taskbar - unless you have dragged
  it somewhere yourself.
- Tests: pmp3tests covers the corner placement (taskbar at the bottom, hidden,
  on the top/right, on another monitor, window too big for the screen).

## 0.1.29

- The top of the toolbar popup now shows how long the MP3 of the current tab
  will be, at the chosen speed: "MP3 length: 55:50 at 1.5x (video 1:23:45)".
  It changes as soon as another speed is clicked, and each speed button's
  tooltip gives the length at that speed (the "both" and "All 3" buttons give
  each file's length). The line always takes the same space, so nothing below
  it moves.
- Where the length comes from, quickest first: the page's own player (once it
  has loaded the video; while YouTube plays an advert, the length in YouTube's
  player data for this video), Rumble's oEmbed lookup, and otherwise yt-dlp,
  asked through the helper without downloading anything ("asking yt-dlp..."
  shows meanwhile; the answer is kept for 6 hours, so reopening the popup is
  instant). A live stream says it has no set length; a page with several
  videos says the length of each is in the list.
- The chooser for pages with several videos shows each video's length and its
  MP3 length at the chosen speed(s), for players that have loaded their video
  as well as Rumble videos.
- Helper: new native messaging command "probe" (yt-dlp --skip-download
  --print duration and live status, given up after 45 seconds).
- Tests: tests/test_length.mjs (node, no browser) for the popup's length logic;
  pmp3tests covers the yt-dlp answer parsing.

## 0.1.28

- BitChute support: players on bitchute.com and BitChute players embedded on
  other sites (e.g. the reports on beforeitsnews.com), middle-click
  included. Before, such a page's BitChute video was not seen at all, so the
  toolbar button picked the only video it knew - a small YouTube player
  further down the page.
- Big video players from sites the extension does not know are now offered
  too (in the chooser, biggest first) instead of being skipped; adverts are
  left out. yt-dlp knows well over a thousand sites.
- The chooser shows BitChute titles.

## 0.1.27

- The popup's download buttons no longer jump down just after the popup
  opens. The version lines at the top always take the same space (they are
  filled in a moment later), the speed buttons' row keeps its height while
  it is being filled in, and messages ("Starting...", "Started", errors,
  the update progress) now appear below the download buttons instead of
  above them.

## 0.1.26

- "Audio channel debug" check box (popup, under the balance slider, and
  PodcastMP3.exe, next to Download MP3; off by default). When it is ticked,
  each MP3 is saved as usual plus two test copies next to it:
  "... [LEFT only].mp3" (only the left channel's sound, in the left ear;
  the right ear silent) and "... [RIGHT only].mp3" (the other way round).
  The job also measures how loud each channel is and says so in its message
  and notification, e.g. "Left -27 dB, Right -27 dB", with a warning such as
  "the RIGHT channel has no sound" or "the right channel is 17 dB quieter".
  MP3 only. Command line: --channel-debug
- The popup now sends the tab it was opened on with the click, so closing
  the tab immediately after clicking can never start the wrong tab (or none).

## 0.1.25

- Automatic recovery from network problems (no connection, the site's name
  cannot be looked up - e.g. while switching networks - connection refused,
  reset or timed out, temporary server errors 500/502/503/504): reading
  the video page and downloading are tried again after a pause, 10 times
  over about 3.5 minutes, with a countdown in the progress window ("Network
  problem: could not reach rumble.com. Trying again in 10 s (retry 3 of
  10)..."). A download that is cut off continues where it stopped, and
  yt-dlp now pauses between its own quick retries.
- "Retry" button in the progress window after a failure: the same job
  again (same settings and the same Edge cookies). Also a "Retry" button on
  the "download failed" notification. "Try again" in the popup now keeps
  the job's own speed.
- If the network does not come back, the message says so plainly ("Could
  not reach rumble.com: the network connection failed ...").

## 0.1.24

- PodcastMP3.exe has the left / right balance slider too, in its own row
  under speed, quality and volume boost: the value next to it reads e.g.
  "Right 1.5x louder", and "Even" sets it back. It is saved with the other
  settings when you press Download MP3.

## 0.1.23

- New "Left / right balance" slider in the popup, under Volume boost: makes
  one side louder than the other (up to 4x), for either side. "Even" (or a
  double-click on the slider) sets it back. The louder side is raised and
  the other lowered by the same amount, so the overall loudness stays about
  the same; mono sound is made stereo first. Applies to MP3 and MP4; the
  MP3's comment says e.g. "Balance: right 1.5x louder". Command line:
  --balance 0.5 (right 1.5x as loud), --balance -1 (left 2x as loud).
- Starting a download can no longer be lost by closing the tab or window
  right after clicking: each start is written down the moment you click and
  crossed off once the helper has it. If Edge was closed in between, it is
  sent the next time Edge starts (a notification says so), and never twice.
- After you click "Download MP3 of this tab", the popup says
  "Started - you can close this tab or window now" once it is safe.

## 0.1.22

- File names no longer include the channel: "2025-12-24 1.25x Title.mp3".
  (The channel is still in the MP3's tags, as artist.)
- "All 3" buttons above the "both" buttons, one over each gap between two
  "both" buttons, with a line to each of them. Clicking one saves three
  MP3s (e.g. 1.25x, 1.5x and 1.75x) from a single download. Hovering one
  highlights its two "both" buttons and its three speeds.
- Command line: --speed2 and --speed3 for two or three speeds.

## 0.1.21

- File names now show the speed right after the date, also at 1x:
  "2025-12-24 1.25x Channel - Title.mp3" (was "... Title (1.25x).mp3").
  Applies to MP3 and MP4. A saved name pattern that was the old default
  moves to the new one.
- Small "both" buttons above the speed buttons, one over each gap, with a
  line to each of the two speeds it stands for. Clicking one saves the tab's
  video as two MP3s (e.g. 1.25x and 1.5x) from a single download, so you can
  switch speed part way through a podcast. Hovering one highlights its two
  speeds. Also works with the video chooser on pages with several videos.
- The popup shows such jobs as "1.25x + 1.5x"; the notification says
  "2 MP3s ready". Command line: --speed 1.25 --speed2 1.5

## 0.1.20

- One-click "Update" button at the top right of the popup (and "Update" in
  PodcastMP3.exe, replacing "Update yt-dlp"). It installs the newest
  Podcast MP3 Downloader (helper programs and extension files) and updates
  the bundled yt-dlp, deno and ffmpeg (ffmpeg only when it is a month or more
  behind, it is a 200 MB download). Afterwards the extension reloads itself
  with the new files; the popup and a notification list what was updated.
- Runs in the background; programs in use are moved aside and replaced, so
  nothing has to be closed. It waits if a download is running.
- New releases are published on the repository's "update" branch
  (latest.json + a ZIP without the tools). A Visual Studio build ("EDN -
  Built") is never overwritten; its tools are still updated.
- Fixed: the old "Update yt-dlp" could not work with the bundled yt-dlp
  (the folder version of yt-dlp cannot update itself); it is now replaced
  with the newest release download.
- Command line: podcastmp3-host update-tools

## 0.1.19

- Right-click menu: "Download MP4 video of this video" next to "Download
  MP3 of this video", on video links, pages and embedded players. With two
  entries, Edge shows them under "Podcast MP3 Downloader" in the menu.

## 0.1.18

- New "Download MP4 video" button in the popup (next to the middle-click
  hint): saves the video itself as an MP4 instead of an MP3, with the same
  playback speed (picture and sound sped up together, pitch kept natural)
  and volume boost. Picture up to 720p (H.264), sound AAC at the chosen
  quality. At 1x an H.264 picture is kept as it is (fast, no quality loss).
- Works for every supported site, including Rumble's route through Edge
  (which then fetches the 720p MP4 instead of the audio-only file).
- The MP4 goes to the same folder as the MP3s, with the same name pattern.
  The popup marks MP4 jobs with 🎬; notifications say "MP4 video ready".
- The video chooser (pages with several videos) also works for MP4.
- Command line: podcastmp3-host download <url> --format mp4

## 0.1.17

- X (Twitter) and Telegram support. Middle-click the video in a post on
  x.com (timeline, post page, replies) or t.me (a single post or the channel
  view t.me/s/...), also posts embedded on other sites. The right post is
  found even on a timeline with many videos. Links to posts are left alone,
  because a post may be just text; right-click > "Download MP3 of this
  video" does work on them.
- X: if X refuses yt-dlp's normal request, it retries through X's service
  for embedded posts (log: "Route: yt-dlp, retried through X's service for
  embedded posts"; popup: "via yt-dlp (X embed service)").
- Titles for posts: the first line of the post text with words in it
  (links and emoji-only lines skipped, at most 100 characters); the full
  post text goes into the MP3 comment tag.
- "Download MP3 of this tab" / Alt+Shift+M skip embedded X posts that have
  no video, so a page with one video and a few text posts still downloads
  directly instead of showing the chooser.
- Clear messages for posts without a video and for X posts that need a
  login.
- Very long titles are shortened in file names so the speed tag stays.

## 0.1.16

- Job logs: every line starts with the time to the millisecond, each call of
  yt-dlp/ffmpeg shows how long it took ("< exit code 0 after 12.3 s"), a
  "Route:" line says how the video was fetched (via Edge directly from
  Rumble's video server, normal yt-dlp, or yt-dlp retrying as a browser),
  and a closing summary gives total time, page reading, download (size and
  average speed) and conversion times. Failed jobs end with "Failed after
  ...".
- Popup: "Recent downloads" shows the route ("via Edge", "via yt-dlp").

## 0.1.15

- Rumble through Edge: the extension reads Rumble's video info through
  Edge's own connection (which a VPN or Cloudflare lets in) and hands it to
  the helper, which then downloads the audio-only file straight from
  Rumble's video servers. This skips the request that was being refused
  with "HTTP 403 ... Unable to download JSON metadata". If anything in this
  route fails, the job falls back to the normal yt-dlp route automatically.
- Also faster for Rumble in general: the audio-only file is about 6x smaller
  than the video.

## 0.1.14

- Rumble downloads use Edge's rumble.com cookies (including Cloudflare's
  "passed the check" cookie) and Edge's User-Agent, so a computer whose
  connection Cloudflare challenges is let in the same way Edge is. The
  extension asks for the new "cookies" permission; it only reads rumble.com
  cookies, only for Rumble downloads. The helper keeps them in a temporary
  file in the job's private folder and deletes it when the job ends; logs
  show only how many cookies were used, never their values. Not used for
  YouTube (account cookies can get a YouTube account flagged).

## 0.1.13

- README: how to switch between the official build ("Claude build") and your
  own Visual Studio build ("EDN - Built"), and how to tell which is active.

## 0.1.12

- Builder label next to the version everywhere (window titles, version line,
  About, `podcastmp3-host --version`, job logs, Edge popup): programs built
  with Visual Studio say "EDN - Built", the official MinGW release builds say
  "Claude build" (src/core/builder.h).
- Right-click menu: fixed two identical "Download MP3 of this video" entries
  inside embedded players; there is now one entry, and it works on any web
  site (inside a player it takes that player's video; elsewhere the page's
  video, or the chooser when the page has several).

## 0.1.11

- Visual Studio 2026 build fix: "CVT1100 duplicate resource type:MANIFEST"
  and "LNK1123". The .rc files no longer embed the manifest when built with
  Visual Studio (PMP3_NO_RC_MANIFEST); the project hands app.manifest to
  Visual Studio's manifest tool instead. Same fix for CMake + MSVC.

## 0.1.10

- Video chooser shows every video at once (no drop-down to open), each with
  its real title, plus channel, length (Rumble), site and size. Titles come
  from YouTube's and Rumble's public oEmbed lookups, or from the embedded
  player itself. Click selects (and outlines the player on the page),
  double-click or Enter downloads, arrow keys move, Esc cancels.

## 0.1.9

- Pages with several embedded videos: Alt+Shift+M, the toolbar button and
  right-click > "Download MP3 of this video" show a chooser on the page with
  the videos sorted by size (largest first). The selected video is outlined
  in green and scrolled into view. (Middle-click still takes the video under
  the pointer directly.)
- Progress window: a click anywhere in it (text, progress bar, title bar)
  stops the auto-close countdown; it then stays until you close it.

## 0.1.8

- Fix: after the extension updated itself, middle-click on a page that was
  already open showed "Sending to Podcast MP3..." forever and nothing
  happened. The outdated page script now steps aside for the new one.
- If the extension ever doesn't answer within 20 seconds, the message says
  so and suggests reloading the page, instead of "Sending..." forever.

## 0.1.7

- Middle-click now works on YouTube players embedded in other sites before
  they start playing (YouTube shows only a picture there until you press
  play), on YouTube search/home thumbnails that play a hover preview, and
  after moving between YouTube videos without reloading the page.
- Tabs that were already open when the extension updated get the
  middle-click handler right away (no page reload needed).
- Faster start: the video page is read once instead of twice (yt-dlp reuses
  what it found for the download), and the bundled yt-dlp is now the
  unpacked folder build (tools\yt-dlp\), which starts much faster than the
  single-file exe that unpacks itself every time.
- "Reading video page" shows what yt-dlp is doing and a seconds counter.
- The browser-impersonation retry is no longer tried for YouTube bot checks
  (it cannot help there and only made the failure take longer).

## 0.1.6

- YouTube: watch pages, Shorts, youtu.be links, thumbnails, and YouTube
  players embedded on other web sites (middle-click inside the player).
- "Download MP3 of this tab" (toolbar button, Alt+Shift+M, right-click) finds
  a video player embedded in any page; if there is none it hands the page
  address to yt-dlp, which can find many other embedded players.
- Picks YouTube's original-language audio track and avoids the "DRC"
  (dynamic range compressed) copies.
- Bundles Deno (tools\deno.exe), the JavaScript runtime yt-dlp needs to read
  YouTube.

## 0.1.5

- The "MP3 ready" notification stays on screen for 30 seconds (Windows used
  to hide it after about 5), and the progress window waits 30 seconds before
  closing itself (was 8).
- README: close all Podcast MP3 windows before unzipping an update; Edge can
  stay open.

## 0.1.4

- Volume boost: slider in the Edge popup (1x-2x, default 1.25x) and a
  "Volume boost" choice in PodcastMP3.exe. A limiter keeps boosted peaks
  just below full scale so loud parts don't distort. The boost is noted in
  the MP3's comment tag. Command line: `--volume 1.25`.

## 0.1.3

- One ZIP per release. Files are at the top level of the ZIP, so extracting
  it into the install folder (e.g. `C:\Tmp\PodcastMP3`) updates everything in
  place. The full source tree of the build is included in `source\`.

## 0.1.2

- If Rumble (Cloudflare) refuses the first request, the download is retried
  automatically with yt-dlp presenting itself as a regular Chrome browser.

## 0.1.1

- MP3 files are saved to `C:\Tmp\Audio` by default (created if missing).
- File names start with the video's publish date, e.g.
  `2026-10-15 Channel - Title (1.5x).mp3` (today's date if the page has none).
- Settings saved by 0.1.0 with the old defaults move to the new ones
  automatically; a folder you chose yourself is kept.

## 0.1.0 - first release

- Edge extension: middle-click a Rumble video or video thumbnail to save its
  audio as MP3; right-click menu, toolbar button and Alt+Shift+M also work.
- Speed picker (1x-2.5x, default 1.5x) applied with pitch-preserving time
  stretching (ffmpeg rubberband, atempo as fallback).
- MP3: 128/160/192 kbps stereo, 44.1 kHz, ID3v2.3 tags with title, channel
  (artist/album), year and full date, genre Podcast, cover picture, comment,
  and the source web address (WOAS + TXXX:SOURCE_URL).
- Downloads the smallest video stream that carries the best audio (or an
  audio-only stream when the site offers one).
- PodcastMP3.exe: paste-a-link window, progress window for Edge jobs, folder
  and quality settings, "Update yt-dlp", About box with all versions.
- podcastmp3-host.exe: native messaging helper plus command line
  (`download`, `info`, `register`, `--version`).
- Version shown everywhere (popup, edge://extensions, window title, About,
  command line); the extension reloads itself when newer files are unzipped
  over the install folder.
