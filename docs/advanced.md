# RockWheel advanced guide

For a first install, follow the [installation instructions](../README.md#install). For a new release, see [Updating](#updating).

| Topic | Shortcuts |
| --- | --- |
| A problem | [Connection or startup](#diagnostics-and-troubleshooting) · [Missing songs](#missing-songs) · [Covers](#covers) · [Logs](#reporting-a-problem) |
| My library | [Linux sync](#sync-on-linux) · [Playlists and ratings](#playlists) · [Last.fm and ListenBrainz](#lastfm-and-listenbrainz) · [Formats and EQ](#formats) · [Videos](#videos) |
| Installation | [Script options](#script-options) · [Release files](#release-files-and-bootloaders) · [Manual install](#manual-installation) · [Removal](#removing-rockwheel) |
| Reference | [Limits](#limits) · [Tested setups](#tested-setups) · [Build from source](#build-from-source) |

## Diagnostics and troubleshooting

### The computer can't see the iPod

- **RockWheel** — Hold any button as you connect the cable to sync once. To make this the default, choose **Settings › Connections › USB › Sync**. With **USB DAC** selected, the computer sees a sound device and no disk.
- **Apple firmware** — Enable disk use in Finder or iTunes.
- **Mac** — In **System Settings › Privacy & Security › Files and Folders**, allow RockWheel to access **Removable Volumes**. If the app asks for **Full Disk Access**, you can turn it off again afterward.
- **Linux** — The app needs `udisks2` and an administrator account with a password. On a Steam Deck, switch to Desktop Mode and run `passwd` in Konsole.

If a car stereo can't see the iPod, make sure **Settings › Connections › USB** isn't set to **USB DAC**. In **USB Drive** mode, turn off **Charge Only** too. For other connection modes, see [Cars and docks](../README.md#cars-docks-and-the-radio-remote).

### Startup and interrupted updates

- **Interrupted update.** Reconnect the iPod and choose **Finish the Update** in the app. If the cable came out while the app was writing the bootloader, choose **Continue** so the app can finish or undo the change.
- **The iPod won't start.** Hold **Menu + Select** until it restarts, then immediately hold **Select + Play** to enter disk mode. Reconnect it and try the app again.

**Restore erases the iPod.** If the app says a format conversion left neither format intact, restore the iPod in Finder, then run the app again. On an iPod classic, [remove RockWheel](#removing-rockwheel) before restoring or the restore may fail.

If an iPod classic starts Apple's firmware, check that Hold is off. If an Apple software update removed the bootloader, choose **Reinstall Bootloader…** in the app or use [the bootloader option](#script-options).

### Missing songs

Open **Options › Damaged files** in the app. It lists skipped tracks, playback errors and damaged artwork. On the iPod, `.rockbox/damaged.txt` gives the path of each file with unreadable tags. Repair the tags or replace the file, then eject and unplug the iPod. RockWheel remembers up to 1,024 unreadable files and checks each one again when it changes.

- Copy music into a folder outside `iPod_Control`. Check **Podcasts** and **Audiobooks** if the folder name, genre or `.m4b` extension identifies a file as spoken audio.
- If the Music menu still looks like Rockbox's, rename `.rockbox/tagnavi_user.config` and restart.
- If the iPod reports that it's out of memory, check [library limits](#limits).

### Covers

Check **Options › Covers** in the app. On the iPod, **Settings › Appearance › Why No Cover** explains why a picture won't display.

**Synced music**

1. Check the artwork in Music or iTunes. If it's missing there, add it and sync again.
2. On an iPod Video or Photo, choose **Settings › Rebuild Synced Covers** and sync. Old covers stay visible until their replacements arrive. To cancel before syncing, choose the same option again. The iPod classic gets all cover sizes automatically.
3. If some covers are still missing, sync again or choose **Rebuild Synced Covers** and answer yes to **Make them on this iPod instead?** This uses artwork embedded in the songs.

With iOpenPod, a sync only rewrites artwork when something in the library changes.

Before 3.1, one wide cover could stop Finder from copying covers to an iPod Video or Photo. That cover and the ones after it were missing, and some albums could get the wrong covers later. To fix both, choose **Rebuild Synced Covers** once after updating, then sync.

On the iPod Video and iPod Photo, Finder adds white bars to album covers that aren't square. You'll see the bars in lists, Cover Flow and Now Playing. The iPod Video's main menu shows these covers without the bars. On the iPod classic, Finder crops them to a square.

**Music you copied by hand**

Use a baseline JPEG, ideally 400 × 400 or 600 × 600. For PNG or progressive JPEG artwork, choose **Options › Covers › Make Covers for Sideloaded Songs** in the app. It looks for embedded pictures, `cover.jpg` or `folder.jpg`.

Songs with the same album tag in the same folder share one cover. If two albums share a title, put them in separate folders. Songs without an album tag keep their own pictures.

### Reporting a problem

After a crash or freeze, restart the iPod so it can write `crash.log`. For a car or dock problem, connect the iPod to a computer or shut it down normally to save `accessory.log`.

In the app, choose **Send Logs…** next to **Check iPod**. Check the preview and attach the zip from Downloads to a [GitHub issue](https://github.com/ssarkisy/RockWheel/issues) or email. The app sends nothing on its own. For an installer error, use **Copy Report** on the error screen.

| File in `.rockbox` | What to look for |
| --- | --- |
| `health.log` | Library, USB, playback and battery errors |
| `crash.log` | Crash details and firmware version |
| `accessory.log` | Messages exchanged with a car, dock or Radio Remote |
| `drive.txt` | Drive details without the serial number |

The zip includes these logs and older copies, up to 1 MB each. It excludes listening history, settings and `damaged.txt`. The app hides song, album, file and iPod names and paths by default, and always hides them for GitHub. Check raw files for personal details before sharing them separately.

## Sync on Linux

Copy music anywhere outside `iPod_Control`, eject the iPod and unplug it. RockWheel reads the tags and adds the songs to the same library as synced music. If deleting files doesn't free up space, empty the trash with the iPod connected.

For an iTunes-style sync, Rhythmbox with its iPod plugin, Strawberry with libgpod, gtkpod and [iOpenPod](https://github.com/TheRealSavi/iOpenPod) write a database RockWheel can read. These apps haven't been tested with RockWheel on Linux. Whether ratings and play counts sync back depends on the app. Playlist folder import requires Music on a Mac or iTunes on Windows.

## Music

### Playlists

Copy `.m3u` or `.m3u8` files to `/Playlists`. Paths can be relative to the playlist or start at the iPod's root, with or without a leading slash. If **Up Next** shows `(ERR)`, check that the path points to a song in the library.

Playlists you create on the iPod or copy into `/Playlists` stay there. RockWheel keeps the playlist order from Finder or iTunes. In a live smart playlist sorted in descending order, new matches appear at the top because the iPod database omits the sort direction.

### Ratings

Synced songs keep their ratings and play counts when you edit their tags. If Finder skips them during a podcast sync on macOS 26, RockWheel tries again at the next connection without counting plays twice. Podcast positions and completion status don't sync back to Podcasts on the Mac.

Ratings and play counts for sideloaded songs stay on the iPod. Moving or renaming a file preserves them. Removing it and adding it back at a later sync starts a new record.

If Music only shows whole stars on a Mac, quit Music, run `defaults write com.apple.Music allow-half-stars -bool TRUE` in Terminal and reopen Music.

### Last.fm and ListenBrainz

If plays are missing, check **Settings › Date & Time**. RockWheel skips plays when the clock isn't set. A song longer than 30 seconds counts once you've heard half of it or four minutes, whichever comes first. Podcasts and audiobooks don't count.

For **Last.fm**, connect at least once every two weeks; Last.fm rejects older plays. For **ListenBrainz**, enter your User Token (and an optional custom server URL) in **Options › Send my plays to ListenBrainz**—ListenBrainz accepts older plays as well, and **Import History to iPod** writes your past listens to `.rockbox/history/lastfm.dat` so they appear in **Music › Listening History** and **Highlights** after you eject the iPod. When both services are turned on, the helper empties `/.scrobbler.log` only once both have received your plays.

The background helper on Mac and Windows uses the computer's time zone. On a Mac, keep the app in Applications. On Linux, ListenBrainz supports manual **Send Now** and **Import History to iPod** directly in the app; for Last.fm on Linux, use an uploader that reads `/.scrobbler.log`.

### Formats

- Apple Music subscription tracks and copy-protected purchases won't play.
- Now Playing shows the file's original resolution. Output is 16-bit, up to 48 kHz on the Video and 44.1 kHz on the Photo. HE-AAC plays without SBR.
- If high-compression WavPack or APE files stutter, try 16-bit WavPack or APE Normal. For silent 5.1-channel Vorbis or WAV files, use a stereo mix.
- Some WMA Pro files won't play. Opus seeks can land slightly early. MOD files don't stop on their own.

### EQ presets

Copy Rockbox or RockWheel `.cfg` presets or AutoEq folders containing `ParametricEQ.txt` to `.rockbox/eqs`. Eject and unplug the iPod, then open **My Presets**.

My Presets lists up to 256 files and folders, nested up to four levels deep. AutoEq files can contain up to ten filters of types `PK`, `LSC` and `HSC`. Separate channel settings aren't supported. RockWheel calculates its own preamp adjustment from the curve.

## Videos

The iPod Video and iPod classic list the videos you sync with Finder or iTunes. On a Mac, add movies and shows to the TV app and music videos to Music. Then select what to sync on the iPod's page in Finder. Video files you copy by hand don't appear in Videos.

RockWheel plays H.264 video in the Baseline profile up to level 3.0, with AAC sound. The picture can be up to 640 × 480 at 30 frames per second. MPEG-4 (Part 2), other H.264 profiles, larger pictures and copy-protected videos don't play. If you open one, RockWheel tells you it can't be played. Videos play only on the iPod's own screen, not on a TV.

**Recommended settings**

| | Recommended | Largest |
|---|---|---|
| Picture | 320 × 240 | 640 × 480 |
| Video bitrate | Up to 768 kbps | Up to 1,500 kbps |
| Frame rate | Up to 30 fps | Up to 30 fps |
| Sound | AAC at 128 kbps, 44.1 kHz stereo | AAC at 128 kbps, 44.1 kHz stereo |

I recommend 320 × 240 because it's the size of the iPod's screen. The files are also about half as large as at 640 × 480. Widescreen videos keep their shape, so a 16:9 video becomes 320 × 180.

At 640 × 480, I've tested the iPod Video only up to about 1,500 kbps. Fast scenes at that bitrate are already close to the most it can decode.

To convert a video, install [FFmpeg](https://ffmpeg.org) and run this command. Replace `film.mkv` and `Film` with your own names.

```sh
ffmpeg -i film.mkv -map 0:v:0 -map "0:a:0?" -sn -dn -vf "scale=320:240:force_original_aspect_ratio=decrease:force_divisible_by=2,setsar=1" -fpsmax 30 -c:v libx264 -profile:v baseline -level 3.0 -refs 1 -pix_fmt yuv420p -crf 18 -maxrate 768k -bufsize 768k -c:a aac -b:a 128k -ar 44100 -ac 2 -movflags +faststart -metadata title="Film" Film.m4v
```

- **640 × 480.** To make a larger video, change `320:240` to `640:480`, `-crf 18` to `-crf 21` and both `768k` values to `1500k`.
- **Other sizes.** For the iPod Video, make the picture 320 or 640 pixels wide. It shows anything larger than 320 × 240 at half size, so a 480 × 270 video fills only part of the screen.
- **Keep the `.m4v` extension in the command.** FFmpeg then marks the video as made for an iPod. Finder may refuse to copy an `.mp4` video to an iPod Video, and renaming the file may not be enough.
- **Reference frames.** The iPod classic can't play videos with three or more reference frames. At 640 × 480, the iPod Video can't play videos with four or more. The command above uses one.
- **Trimmed videos.** If a video was cut without re-encoding, you may not hear the first few seconds. The sound starts together with the first picture.
- **Continue.** A video counts as started once you've watched 10 seconds. It counts as finished once you've watched 95% of it. The iPod remembers your place in the last 200 videos you started. This doesn't sync to the TV app.
- **Night Shift.** Night Shift doesn't change the colors of a video.

## Updating

Update the RockWheel app first, then choose **Update** for the iPod or rerun the [install command](../README.md#install-with-a-script). Your settings, ratings, play counts, playlists, playback positions and game selection carry over.

**Updating by hand?** Extract the [firmware zip for your model](#release-files-and-bootloaders) at the root of the iPod, replacing existing files. If you installed extra games, extract the matching games zip or the individual games you use. Older games won't run on the new firmware. Saves and high scores carry over.

Eject before unplugging, especially on the iPod classic. It may still be writing data after the computer shows the copy as complete. Turn Hold off so RockWheel starts. Expect **Scanning disk…** on the first startup after [updating from 3.0.0 or earlier](https://github.com/ssarkisy/RockWheel/releases/tag/v3.0.1).

<details>
<summary>Updating from a version older than 3.0</summary>

Find your current version below and read “Before you update” in the linked release notes.

| Installed version | Release notes |
| --- | --- |
| 2.2.1 | [3.0](https://github.com/ssarkisy/RockWheel/releases/tag/v3.0.0) |
| 2.2.0 | [2.2.1](https://github.com/ssarkisy/RockWheel/releases/tag/v2.2.1) |
| 2.1.1 | [2.2.0](https://github.com/ssarkisy/RockWheel/releases/tag/v2.2.0) |
| 2.1.0 | [2.1.1](https://github.com/ssarkisy/RockWheel/releases/tag/v2.1.1) |
| 2.0 or 2.0.1 | [2.1](https://github.com/ssarkisy/RockWheel/releases/tag/v2.1.0) |
| 1.4.1 | [2.0](https://github.com/ssarkisy/RockWheel/releases/tag/v2.0.0) |
| 1.3 or earlier | [Updating to 1.4](updating-to-1.4.md) |

</details>

## Removing RockWheel

To start Apple's firmware just once, turn Hold on while the iPod starts.

To switch back permanently, choose **Remove RockWheel…** in the app or run the [install script](#script-options) with `--uninstall` on Mac or Linux or `-Uninstall` on Windows. This removes the bootloader and keeps your music. Once Apple's firmware starts, you can delete `.rockbox`.

**Remove RockWheel before restoring an iPod classic in Finder or iTunes.** Follow the prompts to enter update mode and keep the cable connected. A restore can fail with RockWheel's bootloader installed.

Removal has been tested on a classic with the Mac app and on a Photo with the Linux script. Tests of the app's removal option on Video and Photo used disk images only.

## Script options

Start with [Before your first install](../README.md#before-your-first-install). **Converting a Mac-formatted iPod to FAT32 erases it.** Sync first and back up anything you copied by hand.

On **Mac or Linux**, append options to the [install command](../README.md#install-with-a-script). This example adds all eight games.

```sh
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.sh)" --games
```

On **Windows**, open a regular PowerShell window. Use this form to pass options.

```powershell
& ([scriptblock]::Create((irm https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.ps1))) -Games
```

| Task | Mac and Linux | Windows |
|---|---|---|
| Preview the installation without making changes | `--dry-run` | `-DryRun` |
| Import playlist folders for the next sync | `--folders` (Mac only) | `-Folders` |
| Add or remove the extra games | `--games`, `--no-games` | `-Games`, `-NoGames` |
| Add only some of the extra games | `--games=sudoku,2048` | `-GameList sudoku,2048` |
| Take the files from a folder instead of downloading them | `--from DIR` | `-From DIR` |
| Keep the firmware partition's backup in another folder (iPod Video and Photo) | `--backup DIR` | `-Backup DIR` |
| Choose an iPod when more than one is connected | — | `-Drive E:` |
| Remove the bootloader | `--uninstall` | `-Uninstall` |
| Install an iPod classic's bootloader again | `--bootloader` | `-Bootloader` |

For a local preview, download [install.sh](../install.sh) and run `bash install.sh --dry-run`, or download [install.ps1](../install.ps1) and run `powershell -ExecutionPolicy Bypass -File .\install.ps1 -DryRun`.

- **Games** — Separate names with commas and no spaces. Choose from `2048`, `bubbles`, `clix`, `reversi`, `rockblox`, `sokoban`, `spacerocks` and `sudoku`. The script removes unselected extras but keeps their saves and high scores.
- **Playlist folders** — Allow Terminal to read Music on a Mac. On Windows, install iTunes from Apple's website. The script can't read folders from the Microsoft Store version.
- **Linux** — The script runs on x86_64 and aarch64. It needs root access or `sudo`, curl or wget, and one of `unzip`, `bsdtar` or Python 3.

### Bootloader backups

On Video and Photo, the script backs up the firmware partition before installing or removing the bootloader. If the backup fails, the script stops. On Windows with the Photo's Rockbox v4.0 bootloader, the script saves the existing bootloader itself.

| System | Default backup folder |
| --- | --- |
| Mac | `~/Library/Application Support/io.github.ssarkisy.rockwheel-installer/bootloader-backups` |
| Linux | `~/.local/share/io.github.ssarkisy.rockwheel-installer/bootloader-backups` or the same path relative to `$XDG_DATA_HOME` |
| Windows | `%APPDATA%\io.github.ssarkisy.rockwheel-installer\bootloader-backups` |

Save the recovery command the script prints. Check the disk identifier again before using it, since it can change when you reconnect the iPod.

### Installing on an iPod classic

The bootloader goes into internal memory. Update Apple's software first. The script can't check its version while Rockbox or RockWheel is running. On Windows, install iTunes from Apple's website.

When prompted, keep the cable connected, slide Hold on and off, then hold **Menu + Select** until the iPod restarts and the screen stays black. Wait for the script to finish. If Finder still shows the iPod after you unplug it, relaunch Finder and reconnect.

## Release files and bootloaders

Download the files for your model from [Releases](https://github.com/ssarkisy/RockWheel/releases). In the app, **Install from a Folder…** accepts a release folder or a local build containing `rockbox.zip`.

| iPod | Firmware | Extra games | Bootloader |
| --- | --- | --- | --- |
| Video | `rockbox.zip` | `rockbox-games.zip` | `bootloader-ipodvideo.ipod` |
| Photo | `rockbox-ipodcolor.zip` | `rockbox-games-ipodcolor.zip` | `bootloader-ipodcolor.ipod` |
| classic | `rockbox-ipod6g.zip` | `rockbox-games-ipod6g.zip` | Use the app or script |

<details>
<summary>Files for an offline script install</summary>

With `--from DIR` or `-From DIR`, include the matching tool alongside the release files.

| Model | Mac | Windows | Linux |
| --- | --- | --- | --- |
| Video, Photo | `ipodpatcher` | `ipodpatcher.exe` | `ipodpatcher-linux-x86_64` or `ipodpatcher-linux-aarch64` |
| classic | `rwclassic` | `rwclassic.exe` | `rwclassic-linux-x86_64` or `rwclassic-linux-aarch64` |

For the classic, include `bootloader-ipod6g-install.dfu` and, for removal, `bootloader-ipod6g-uninstall.dfu`.

Include the release's checksum files (`SHA256SUMS`, `SHA256SUMS-games`, `SHA256SUMS-linux` and `SHA256SUMS-windows`). The script stops on a mismatch. Files missing from the lists are used without verification.

</details>

## Manual installation

These steps cover the **Video and Photo** on Mac and Linux, and the **Video** on Windows. Use the app or script for the iPod classic.

1. Sync your ratings and play counts and back up your music. In Finder or iTunes, choose **Update** to install Apple's software 1.3 on Video or 1.2.1 on Photo. Older versions can hang at the Apple logo.
2. Download the [files for your model](#release-files-and-bootloaders). Allow about 230 MB on Video or 110 MB on Photo. If you're switching from Rockbox, rename its `.rockbox` folder first.
3. Follow the steps for your system below. **Skip conversion if the iPod is already FAT32. Conversion erases the iPod.** On Photo, use RockWheel's bootloader. Rockbox v4.0 can't load a fragmented firmware file.

<details>
<summary>Mac</summary>

Build `ipodpatcher` from this repository's `utils/ipodpatcher` directory.

1. Run `sudo ipodpatcher --scan`. Verify the disk before using it. Replace `/dev/disk4` below with the disk from the scan.
2. Only if the scan reports `macpod`, run `sudo ipodpatcher /dev/disk4 --convert`. If the tool prints a formatting command for a disk with 2,048-byte sectors, run it as printed.
3. Run `sudo ipodpatcher --add-bootloader bootloader-ipodvideo.ipod`. For Photo, substitute `bootloader-ipodcolor.ipod`.

</details>

<details>
<summary>Linux</summary>

The examples use x86_64. On ARM, substitute `ipodpatcher-linux-aarch64`.

1. Run `chmod +x ipodpatcher-linux-x86_64`, then `lsblk -o NAME,TRAN,MODEL,SIZE` and `sudo ./ipodpatcher-linux-x86_64 --scan`. Verify the iPod's disk and music partition. Replace `sdb` and `sdb2` throughout with the names on your system.
2. If the scan reports `macpod`, first run `cat /sys/block/sdb/queue/logical_block_size`. **Stop unless the result is 512.** On a 2,048-byte disk the tool rewrites the partition table but can't finish formatting. Use the Mac app or restore in iTunes on Windows instead.
3. Only for a `macpod` with 512-byte sectors, run `sudo ./ipodpatcher-linux-x86_64 /dev/sdb --convert`. Reconnect the iPod and verify the disk names again.
4. Unmount the music partition with `udisksctl unmount -b /dev/sdb2`. Run `sudo ./ipodpatcher-linux-x86_64 /dev/sdb --add-bootloader bootloader-ipodvideo.ipod`. For Photo, substitute `bootloader-ipodcolor.ipod`.
5. Remount with `udisksctl mount -b /dev/sdb2`.

</details>

<details>
<summary>Windows (Video only)</summary>

If the iPod is Mac-formatted, **Restore** in iTunes for Windows converts it to FAT32 and erases it. If the iPod already starts Rockbox, keep its bootloader. Otherwise run [Rockbox Utility](https://www.rockbox.org/wiki/RockboxUtility) as administrator, choose iPod Video and install only the bootloader.

</details>

**Finish on all systems.** Extract the firmware zip so `.rockbox` is at the root of the iPod. Extract the optional games zip there too. Eject, unplug and hold **Menu + Select** to restart. Reconnect the iPod to sync or [copy music on Linux](#sync-on-linux).

## Limits

| iPod | RAM | Approximate library size in emulator tests |
| --- | --- | --- |
| Photo, 30 GB Video | 32 MB | 45,000 songs |
| classic, 60 and 80 GB Video | 64 MB | 120,000 songs |

Long titles and artist names leave room for fewer songs. The largest library tested on a physical iPod had 46,000 sideloaded tracks on a classic. On 32 MB models, libraries much larger than 25,000 tracks remain untested.

If the full list won't fit, **Songs** opens in sections. If memory runs out during a sync, RockWheel still processes deletions and saves ratings and play counts. It retries skipped songs at the next sync, or at the next startup for sideloaded files.

| Feature | What happens at the limit |
| --- | --- |
| Cover Flow | At about 30,000 albums, fewer with long names, Cover Flow can run out of memory. Lists and Now Playing still show artwork. |
| Album covers | Up to 26,000 distinct pictures. After you delete albums, restart to reuse the space. |
| Main menu | Beyond 18,396 large pictures on Video and classic or 33,825 on Photo, the menu enlarges a smaller copy. |
| Playback queue | Up to 200,000 songs if 3 MB remains for playback. Otherwise the queue holds at most 32,000. |
| Smart playlists | The iPod keeps the first 150,000 matches. More matches disable Smart Mixes for that playlist. Finder playlists over 150,000 songs won't open. |
| Search | Titles in Chinese characters and Japanese kanji appear in the library, but you can't enter those characters in Search. |

## Tested setups

| Model | Hardware tested | Coverage |
| --- | --- | --- |
| Video | 5.5G, 30 GB, iFlash | Finder on macOS 26. The 60 and 80 GB models haven't had the same tests. |
| Photo | 30 GB M9829, Apple 1.2.1, original disk and SD adapter | Finder and iTunes. Only screen type 0 has been tested. Check the `lcd` line in `health.log` for yours. |
| classic (beta) | Late 2008, 120 GB, Apple 2.0.1, iFlash | Finder, iTunes and installation over Rockbox. Finder sync also worked on a 7th-generation classic with Apple 2.0.4. The original hard drive hasn't been tested. |

- **Mac** — The app installed RockWheel on Photo and classic and updated Video and classic. Rebuilding synced covers was tested with Finder on macOS 26. Tests with iOpenPod used a disk image. Rebuilding with iTunes on Windows remains untested.
- **Windows** — The app updated Video, imported iTunes playlist folders and installed RockWheel on classic. First installs on Video and Photo, cover generation and Last.fm uploads remain untested.
- **Linux** — On Steam Deck, the script installed RockWheel on Photo and classic. The app installed it on Photo and updated classic. Video hasn't been tested on Linux hardware. The x86_64 AppImage requires a system as recent as Ubuntu 22.04 with `udisks2`, a polkit agent, `fusermount3` and OpenSSL 3.
- **Videos** — Tested on the 5.5G Video and the late 2008 classic from the table, synced with Finder on macOS 26. The 5th-generation Video (5G), original hard drives and iTunes on Windows remain untested.
- **USB DAC** — Tested on all three models with a Mac. Windows and Linux remain untested.
- **Cars** — Standard and iPhone Mode worked in cars with 2.2.0. Later changes through 3.1 haven't been tested in a car.

## Build from source

From the repository root, build the ARM toolchain with `tools/rockboxdev.sh --target=a`. For the iPod Video, run the following commands.

```sh
mkdir build && cd build
../tools/configure --target=ipodvideo --type=n
make -j8 && make zip     # gives rockbox.zip
make gameszip            # gives rockbox-games.zip, the extra games
```

For Photo, use `--target=ipodcolor`. For classic, use `--target=ipod6g`. To build a bootloader, use `--type=b`. For the simulator, use `--type=s` and run `make -j8 && make install && ./rockboxui`.

Run `make -C tests check` from the repository root for the Mac tests. Use `tools/crash_symbols.py` with the matching build to resolve addresses in `crash.log`.

For the desktop app, see [RockWheel-Installer](https://github.com/ssarkisy/RockWheel-Installer).
