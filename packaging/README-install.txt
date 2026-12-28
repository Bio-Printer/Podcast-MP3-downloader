PODCAST MP3 DOWNLOADER - INSTALL AND UPDATE
===========================================

Saves the audio of a Rumble video as an MP3 file (stereo, 128-192 kbps) at the
playback speed you choose (default 1.5x, pitch kept natural), with title,
channel, date, cover picture and source web address stored in the MP3.

The exact version of this package is in VERSION.txt.


FIRST INSTALL (once)
--------------------
1. Right-click the downloaded ZIP > Properties > tick "Unblock" > OK.
   (Otherwise Windows may warn about every program in it.)
2. Extract the ZIP into the folder you want to keep the program in, e.g.
       C:\Tmp\PodcastMP3
   The ZIP has no folder of its own inside, so the files land directly
   there. Use the same folder for every future version.
3. Open that folder and double-click PodcastMP3.exe once.
   This connects the helper to Edge. The window's bottom line should say
   "Edge link OK". If Windows SmartScreen appears, click
   "More info" > "Run anyway" (the program is not code-signed).
4. In Edge, go to   edge://extensions
   - Turn on "Developer mode" (left side or bottom).
   - Click "Load unpacked" and choose the "extension" folder inside it,
     e.g.   C:\Tmp\PodcastMP3\extension
   - Optional: click the puzzle-piece icon on the toolbar and pin
     "Podcast MP3 Downloader" so its button is always visible.


USING IT
--------
- Click the toolbar button to choose the speed (1x ... 2.5x, default 1.5x),
  the volume boost (slider, 1x ... 2x, default 1.25x), the left / right
  balance (slider: make the left or right side up to 4x louder; "Even"
  sets it back) and quality. Your choices are remembered.
- AUDIO CHANNEL DEBUG (check box, off by default): also saves a
  "[LEFT only]" and a "[RIGHT only]" copy of each MP3 - each with just that
  channel's sound, in its own ear - and shows how loud each channel is
  (e.g. "Left -27 dB, Right silent - the RIGHT channel has no sound").
  If the RIGHT copy is silent, the video itself has no sound on the right;
  if it has sound but you do not hear it, check the right earphone/speaker.
- After clicking "Download MP3 of this tab", wait for "Started - you can
  close this tab or window now" (a split second). Even if you close it
  sooner, the download is not lost: it starts the next time Edge starts.
- TWO SPEEDS AT ONCE: above the speed buttons are small "both" buttons,
  each over the gap between two speeds, with lines to those two. Click
  one (e.g. between 1.25x and 1.5x) to save the tab's video as two MP3s,
  one per speed; it is downloaded only once. Handy when you don't know yet
  how fast the speaker talks: switch files part way through.
  Above those, "All 3" buttons sit over the gap between two "both" buttons
  and point at them: three MP3s (e.g. 1.25x, 1.5x and 1.75x), one download.
- On rumble.com, youtube.com or bitchute.com, MIDDLE-CLICK a playing
  video, or the thumbnail of any video, to save its MP3. This also works on
  a YouTube, Rumble or BitChute player embedded in another web site (a news
  article, a blog - e.g. beforeitsnews.com).
- A page with several videos: the toolbar button shows a chooser on the
  page, biggest video first. Big players from other sites are offered too. A small window shows progress and closes itself
  when done.
- On x.com and t.me (Telegram), MIDDLE-CLICK the video inside a post.
  Plain links to posts are left alone (a post may be just text). For a
  post you see in the Telegram app, use "Copy Post Link" and open it in
  Edge. Only public posts and public channels work.
- MP4 VIDEO instead of MP3: open the video's page and click the smaller
  "Download MP4 video" button in the toolbar popup, or right-click >
  Podcast MP3 Downloader > "Download MP4 video of this video". Same speed and volume
  boost; picture up to 720p; saved next to the MP3s as  2026-10-15 1.5x Title.mp4
- Other ways: right-click > "Download MP3 of this video", the toolbar
  button's "Download MP3 of this tab", or Alt+Shift+M. On a page that only
  has an embedded player, "Download MP3 of this tab" finds the player; if
  the page has several, a box lists them by size so you can pick one (the
  selected one is outlined in green).
- The progress window closes itself 30 seconds after finishing. Click
  anywhere in it to keep it open.
- Queue as many downloads as you like: 3 run at the same time (change it
  under "Downloads at once" in the toolbar popup, 1 to 15); the others say
  "Waiting" and start, in order, as soon as one finishes. Downloads run at
  low priority (yt-dlp, deno and ffmpeg), so Edge and the progress windows
  stay quick even while several are running.
- Or paste a link into PodcastMP3.exe directly (no Edge needed). It has the
  same speed, quality, volume boost and left / right balance settings.
- MP3 files go to   C:\Tmp\Audio   (change it in PodcastMP3.exe), named
  like   2026-10-15 1.5x Title.mp3   (the video's publish date;
  today's date if the page does not give one).
- Copy the MP3 files to your phone and play them with any media player.


UPDATING TO A NEW VERSION
-------------------------
The easy way (from version 0.1.20 on): click the small "Update" button at
the top right of the toolbar popup. It downloads and installs the newest
Podcast MP3 Downloader, yt-dlp, deno and (when it is a month or more
behind) ffmpeg, then the extension reloads itself. The popup shows what was
updated. Wait until running downloads have finished first. The same button
is in PodcastMP3.exe. (Needs internet access to github.com,
raw.githubusercontent.com, api.github.com and dl.deno.land.)

By hand, with a release ZIP:
1. Close every Podcast MP3 window: the main PodcastMP3.exe window and any
   progress window (bottom-right of the screen). A running PodcastMP3.exe
   can't be replaced, and the unzip program will say "being used by another
   process". Edge can stay open; it does not need to be restarted.
2. Unblock the new ZIP (step 1 above) and extract it into the same folder
   again. Choose "Replace the files in the destination" when Windows asks.
3. That's it. The Edge extension notices the new files and reloads itself
   within a few minutes (or right away when you click its toolbar button).
   No uninstall, no new "Load unpacked".


CHECKING WHICH VERSION IS RUNNING
---------------------------------
- Toolbar button popup: shows "Extension v..." and "Helper v..." with the
  build number, and "matched" when both are from the same release.
- edge://extensions shows the same version text under the extension name.
- PodcastMP3.exe: version in the title bar, the bottom line and "About".
- VERSION.txt in the program folder.
- Command line: podcastmp3-host.exe --version  (in the program folder)


SWITCHING BETWEEN THE OFFICIAL BUILD AND YOUR OWN BUILD
------------------------------------------------------
Edge uses the copy of Podcast MP3 whose PodcastMP3.exe was started last.
- Official release ("Claude build"): close all Podcast MP3 windows, then
  start PodcastMP3.exe in this folder (the root of the unpacked ZIP) once.
- Your Visual Studio build ("EDN - Built"): close all Podcast MP3 windows,
  then start PodcastMP3.exe from your build folder once, for example
  source\build\vs\x64\Release\. That folder needs a copy of this
  folder's "tools" folder next to the program.
Unpacking a new ZIP does not switch builds by itself. Check which one is
active in the Edge toolbar popup ("Helper v... · Claude build" or
"· EDN - Built") or in PodcastMP3.exe's title bar.
Details: source\README.md, section "Switching between the official build
and your own build".


IF SOMETHING GOES WRONG
-----------------------
- Rumble says "HTTP 403" / "bot protection": open rumble.com in Edge on
  that computer, pass any "Verify you are human" check and play a video,
  then try again. Podcast MP3 hands Edge's rumble.com cookies to the
  download, so once Edge is let in, the download is too.
- The network drops or you switch networks during a download: Podcast MP3
  waits and tries again by itself for about 3.5 minutes ("Network problem
  ... trying again in 10 s"); a cut-off download continues where it
  stopped. If it still fails, press "Retry" in the progress window or on
  the "download failed" notification (or "Try again" in the popup).
- "Helper not connected" in the popup: run PodcastMP3.exe once.
- A download fails: click "Show log" in the progress window (logs are in
  %LOCALAPPDATA%\PodcastMP3\logs). Sites change; the "Update" button in
  the popup or in PodcastMP3.exe usually fixes it.
- Uninstall: in edge://extensions click Remove, run
  "podcastmp3-host.exe unregister" from the program folder, delete the folder.

SOURCE CODE
-----------
The complete source of this exact build is in the "source" folder
(open source\PodcastMP3.sln in Visual Studio 2026; see
source\docs\BUILD-VS2026.md). Also at
https://github.com/Bio-Printer/Podcast-MP3-downloader
