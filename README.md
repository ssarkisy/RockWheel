![RockWheel 3.1 on iPod Photo, iPod Video and iPod classic](docs/images/banner-3.1.png)

<a href="https://github.com/sponsors/ssarkisy"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/sponsor-dark.svg"><img src="docs/images/sponsor-light.svg" alt="Sponsor" width="104" height="32"></picture></a> <a href="https://buymeacoffee.com/sarkisian"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/coffee-dark.svg"><img src="docs/images/coffee-light.svg" alt="Buy me a coffee" width="158" height="32"></picture></a>


RockWheel is free firmware for the iPod Video, iPod Photo and iPod classic.

It feels like the iPod you remember. The main menu looks like Apple's and the click wheel works the same way. You can still sync with Finder or iTunes.

You can play FLAC and other audio formats, follow the lyrics as a song plays and make smart playlists on the iPod. The iPod Video and iPod classic also play the movies and TV shows you sync. Every theme has a dark version.

RockWheel also brings Cover Flow to the iPod Video and iPod Photo. On both models, menus and Cover Flow respond quickly. Songs start quickly and covers load as you browse. Library updates and USB transfers are fast too.

Use the free app for Mac, Windows or Linux to install RockWheel and keep it up to date. Apple's firmware stays on the iPod, so you can still start it whenever you like.

**[Download for Mac](https://github.com/ssarkisy/RockWheel/releases/latest/download/RockWheel-mac.dmg) · [Download for Windows](https://github.com/ssarkisy/RockWheel/releases/latest/download/RockWheel-windows-setup.exe) · [Download for Linux](https://github.com/ssarkisy/RockWheel/releases/latest/download/RockWheel-linux-x86_64.AppImage)** · [Which iPods](#supported-ipods)

<img src="docs/screenshots/3.0/1-main-menu.gif" width="320" alt="Classic's main menu with an album cover beside it">

Each menu item has its own preview. Select Music to see your album covers slide by.

<img src="docs/screenshots/3.0/2-cover-flow.gif" width="320" alt="Cover Flow, then an album's songs on the back of its cover">

Turn the wheel to browse albums in Cover Flow. Flip a cover over to see the track list.

<img src="docs/screenshots/3.0/3-large-lyrics.gif" width="320" alt="Large Lyrics in Now Playing, with the word being sung lit up">

Large Lyrics fills the screen. If the lyrics include word timings, each word lights up as it's sung.

<img src="docs/screenshots/3.0/4-control-center.gif" width="320" alt="The Control Center's two pages">

Press Select and Menu together to open the Control Center.

<img src="docs/screenshots/3.0/5-smart-mixes.gif" width="320" alt="Smart Mixes, each with a collage of its covers">

Use the wheel to browse Smart Mixes. Press Select to start a mix.

<img src="docs/screenshots/3.0/6-history-highlights.gif" width="320" alt="A year's Highlights in Listening History">

Select a year in Listening History to see your Highlights.

<img src="docs/screenshots/3.0/7-smart-playlist.gif" width="320" alt="A new smart playlist's conditions and its song count">

See how many songs match as you set the rules for a smart playlist.

<img src="docs/screenshots/3.0/8-classic-5g.gif" width="320" alt="Albums and Now Playing in the Classic (5G) theme">

The Classic (5G) theme brings the iPod Video's look to Albums and Now Playing.

## Syncing with Finder and iTunes

You can sync RockWheel with Finder on a Mac or iTunes on Windows, just as you would with Apple's firmware.

Finder doesn't copy playlist folders to the iPod Video or iPod Photo. To copy them, use **Playlist folders** in the RockWheel desktop app. The app reads your folders from Music on a Mac or iTunes on Windows. You'll see them under Playlists after your next sync. If you rearrange the folders, copy them again with the app.

You can also drag a folder of FLAC, ALAC, AAC or MP3 files onto the iPod. RockWheel reads the tags and artwork and adds the songs to the same library as your synced music. Ratings and play counts for these sideloaded songs stay on the iPod.

The iPod can't display PNG or progressive JPEG covers on its own. Use **Make Covers for Sideloaded Songs** in the app to convert them.

If synced covers are missing or blurry on your iPod Video or iPod Photo, choose **Rebuild Synced Covers** in Settings and sync again. The old covers stay visible until Finder replaces them. This can take more than one sync. The iPod lets you know if you need to sync again.

On the iPod classic, Finder copies every cover size the first time you sync, so there's no **Rebuild Synced Covers** option.

On Linux, you can drag music onto the iPod the same way. Apps such as Rhythmbox write to the iPod's library much like Finder does. I haven't tested them with RockWheel yet. See [Sync on Linux](docs/advanced.md#sync-on-linux).

<img src="docs/screenshots/3.0/9-syncing.gif" width="320" alt="The iPod displays sync arrows, OK to Disconnect and the steps in Updating Library">

The arrows move while your computer transfers data. After you eject the iPod, you'll see **OK to Disconnect**. Updating Library shows the current step and the total number of steps.

## Cover Flow

Apple added Cover Flow to the iPod lineup with the iPod classic. With RockWheel, you can flip through synced and sideloaded albums together on all three models. You can sort them by artist, year or name.

<img src="docs/screenshots/3.0/15-cover-flow-play-next.gif" width="320" alt="Cover Flow opens at the current album. The menu for an album cover shows Play Next.">

In Now Playing, press Select and Play together to open Cover Flow at the current album. To play an album after the current song, hold Select on its cover and choose **Play Next**.

## Finding music

Each artist's albums appear in release order. **All Songs** at the top groups that artist's songs by album. In Songs, you can sort by name, artist, album or year.

To change the order in Albums, Songs, Podcasts, Playlists or an artist's album list, hold Select on any row and choose **Sort By**. You can also press Select and Play together.

To see the albums you added most recently, turn on Recently Added in Settings › Music Menu. It's off by default.

Compilations have their own section. Artists who appear only on compilations don't show up in the Artists list. To include them, turn off Compilations in Settings › Music Menu. As in iTunes, compilations with the same title but different album artists appear as separate albums.

As you type in Search, the wheel skips letters that would leave you with no matches.

<img src="docs/screenshots/3.0/11-search.gif" width="320" alt="Typing in Search with the wheel, results under Artists, Albums and Songs, then Play">

Press Play to hide the letters and see your results.

## Playlists and Up Next

To hear an album in the middle of a playlist, hold Select on the album and choose **Play Next**. RockWheel finishes the current song, plays the album and resumes your playlist with the next song.

**Play Last** adds a song to the end of the queue. Open **Up Next** at the top of the Now Playing menu to see what's queued and what will play afterward.

<img src="docs/screenshots/3.0/song-menu.png" width="320" alt="A song's menu with Play Next and Play Last at the top">

<img src="docs/screenshots/3.0/playlists.png" width="320" alt="Playlists with collages of their albums, a smart playlist and two folders"> <img src="docs/screenshots/3.0/playlist-songs.png" width="320" alt="A playlist's songs under its collage, with its length">

You can create and name regular and smart playlists on the iPod. To make a smart playlist, hold Select in Playlists and choose **New Smart Playlist**. Filter by genre, artist, decade, year, date added, rating or play count. The song count updates as you go.

If you give a song five stars on the iPod, it appears in your five-star smart playlist, even if you sideloaded it.

## Smart Mixes and Listening History

Music › **Smart Mixes** groups songs by the most common genres and decades in your library. Each mix plays on shuffle and keeps going until you stop it. Forgotten Favorites brings back songs you haven't played in a while. Never Played picks songs you haven't played yet.

Each mix has its own page with a collage of album covers, much like Genius Mixes on an iPod classic. Choose **Start Mix** from a song's menu to hear similar songs.

The iPod keeps a log of what you play. Open Music › **Listening History** to see your top songs, artists and albums for a particular year or for all time. You can also see when you listen most during the day. Choose a year and open **Highlights** for a full-screen recap.

The log stays on the iPod. To stop logging plays, turn off Listening History in Settings › Listening History.

## Podcasts and audiobooks

You can play podcast episodes and audiobooks at up to twice the normal speed. Sort podcasts by name or by the date of the latest episode. On the iPod, you can delete individual sideloaded episodes or clear all the played episodes of a sideloaded show at once.

In Audiobooks, the books you've started appear first. You can see how much listening time is left in each one. Choose **Resume** to pick up where you left off, even if the book spans several files.

If you like to fall asleep to a book, start it and set the Sleep Timer to **End of Chapter**. The iPod plays to the end of the chapter and goes to sleep. Press Play the next day to start the next chapter. This works for podcasts too.

<img src="docs/screenshots/3.0/now-playing-episode.png" width="320" alt="A podcast episode playing at 1.5×, with its chapter and the time left"> <img src="docs/screenshots/3.0/audiobook.png" width="320" alt="An audiobook's screen with Resume and its parts">

## Videos

On the iPod Video and iPod classic, open **Videos** in the main menu to watch the movies, TV shows, music videos and video podcasts you sync with Finder or iTunes. Movies and shows have their covers beside them. A show with several seasons is divided by season.

<img src="docs/screenshots/3.1/videos.png" width="320" alt="The Videos menu with Continue at the top and a film strip beside it"> <img src="docs/screenshots/3.1/movies.png" width="320" alt="Movies with their posters. Half dots mark the ones already started.">

If you stop partway through a video, a half dot appears after its name. Below the name you can see how much you've watched. Choose **Continue** at the top of Videos to find everything you've started. The last one you watched comes first.

The wheel changes the volume, as in Apple's firmware. Press Select to move through the video with the wheel instead. Hold Previous or Next to rewind or fast-forward. Press Previous to start over.

RockWheel plays H.264 video in the Baseline profile up to level 3.0, with AAC sound. The picture can be up to 640 × 480 at 30 frames per second. Many videos made for these iPods are in this format. You can convert others on your computer. See [Videos](docs/advanced.md#videos) in the advanced guide.

I've tested videos on a 5.5th-generation iPod Video and an iPod classic from late 2008. I haven't tried a 5th-generation iPod Video yet.

## Themes and Now Playing

Choose a theme in Settings › Appearance › Theme. Classic looks like Apple's firmware on the iPod classic, with album covers sliding past in a pane beside the main menu. Classic (5G) recreates the look of the iPod Video. Modern and Neo have flatter menus and use more color. In Dieter, a needle moves across a radio dial as the song plays.

In Classic, Classic (5G) and Neo, turn on **Cover Colors** to match the background to the album cover. You can choose an accent color for Classic. Neo can match the Mac apps by using red for Music, purple for Podcasts and orange for Audiobooks. You can also pick one of thirteen colors for the whole theme.

<img src="docs/screenshots/3.0/10-side-panes.gif" width="320" alt="The main menu's side pane in Modern, Neo and Dieter">

On the iPod Video, Modern, Neo and Dieter also have a side pane. It shows album covers in Music, a clock in Extras and the song count in Shuffle Songs.

<img src="docs/screenshots/3.0/12-ipod-photo.gif" width="220" alt="The iPod Photo's main menu with Cover Beside Menu on">

On the iPod Photo, turn on Cover Beside Menu to preview the selected item. The list and the preview slide apart when you open a menu.

<img src="docs/screenshots/3.0/13-fill-notes.gif" width="320" alt="Now Playing's pages with Cover Colors set to Fill, ending on Album Notes">

Set Cover Colors to Fill to use the album's colors on every page of Now Playing, including Album Notes.

<img src="docs/screenshots/3.0/14-fill-songs.gif" width="320" alt="Now Playing changing color from song to song with Cover Colors set to Fill">

As you switch albums, the background changes to match the new cover.

**Large Lyrics** displays synced lyrics in large type with the current line at the top. If the file includes word timings, each word lights up as it's sung.

Set **Sound Check** to Albums to use the album gain stored in your files. This preserves the difference in volume between quiet and loud songs on the same album.

The equalizer has iTunes presets, presets for some headphones and user presets. You can create a preset in the editor or copy AutoEq files to the iPod. To hear the difference, hold Play in the editor. This bypasses the equalizer without changing the loudness.

In **Settings › Effects**, you can choose from three crossfeed levels and turn on **Crossfeed Delay**. **Surround** widens the stereo image by changing only the parts that differ between the left and right channels. **Analog Effect** lets you choose the sound of cassette tape, reel tape, worn tape or vinyl. **Mono Audio** plays both channels in each ear, for listening with one earphone.

By default, the EQ and these effects are off when you play music over USB in a car. Turn on **Effects in Car** to use them.

<img src="docs/screenshots/3.0/equalizer.png" width="320" alt="The ten-band equalizer and its response curve"> <img src="docs/screenshots/3.0/eq-presets.png" width="320" alt="The EQ menu shows Off, General Presets and My Presets. My Presets includes Custom, two folders and presets for several headphones.">

**Pitch** lets you speed up or slow down a song. The pitch rises or falls with the speed, as on a turntable. You can adjust it from 50 to 200% in Settings › Playback or hold Select in Now Playing and choose Pitch. Turn on **Pitch in Now Playing** to add a separate page for this control. Podcasts and audiobooks keep their own playback speeds. To change one, hold Select in Now Playing and choose **Speed**.

The iPod displays half-star ratings from your library. To rate songs in half-star steps with the wheel, turn on **Half-Star Ratings** in Settings.

Now Playing can show the format and bitrate of a song, such as FLAC 16/44.1 at 950 kbps. A small E appears after the title of a song marked explicit. The ℗ copyright notice appears at the end of the album's track list.

<img src="docs/screenshots/3.0/pitch.png" width="320" alt="Now Playing's Pitch view at 85%, with a tortoise and a hare at the ends of the bar"> <img src="docs/screenshots/3.0/half-stars.png" width="320" alt="Now Playing's rating view with four and a half stars">

## Settings and languages

Press Select and Menu together on almost any screen to open the **Control Center**. The first page has Volume, Brightness, Shuffle and Repeat. You can add up to 16 settings to the second page. Hold Select on a row in Settings and choose **Add to Control Center**.

**Battery Percentage** shows the charge level next to the battery icon. **Wheel Sensitivity** controls how far you turn the wheel to move one row.

Menus are available in more than forty languages. Built-in fonts let you read song titles in Korean, Japanese, Chinese, Hebrew, Arabic and Thai.

In Settings › Connections › USB, choose what happens when you connect the iPod to a computer. The options are Sync, Charge Only, USB DAC and Ask Every Time.

With **USB DAC**, your computer uses the iPod as its sound card. You hear the computer through the iPod's headphones, with the iPod's equalizer and effects. The wheel changes the volume. The iPod charges but doesn't sync. To sync once, hold any button as you connect the cable. This mode is for computers, so choose **Sync** before you connect the iPod to a car or dock. So far I've only tried USB DAC with a Mac.

<img src="docs/screenshots/3.0/settings.png" width="320" alt="About and the Music section in Settings. Shuffle is selected with a short explanation below the list.">

## Cars, docks and the Radio Remote

You can play music through car stereos and docks made for the iPod. Over USB, you can browse artists, albums and playlists on the car's screen.

If your stereo only recognizes iPhones, try the experimental **iPhone Mode** in Settings › Connections › Car.

For stereos that play music from USB sticks, choose **USB Drive** in the same menu. If the stereo doesn't recognize the iPod, RockWheel reconnects as a USB drive after about four seconds. Your computer still recognizes the iPod as usual.

I don't have a car to test with, so I test each change with a simulated car stereo on my computer. David Codesido tested a separate version of the USB code in a car. Since then, playback has been confirmed in two cars, one using iPhone Mode and the other using Standard.

If something doesn't work in your car or dock, please send me `accessory.log` from the iPod's `.rockbox` folder. It records what the stereo or dock requested, even if the connection failed early.

On the iPod Video, **Radio** appears in the main menu when you plug in Apple's Radio Remote.

<img src="docs/screenshots/3.0/radio.png" width="320" alt="The radio at 101.9 MHz, with favorites marked on the dial"> <img src="docs/screenshots/3.0/car-setting.png" width="320" alt="Settings › Connections › Car with Standard (iAP), iPhone Mode (iAP 2) and USB Drive, and the hint for Standard">

## Last.fm and ListenBrainz

On a Mac or Windows PC, turn on **Send my plays to Last.fm** or **Send my plays to ListenBrainz** in the RockWheel desktop app. Each time you connect the iPod to that computer, the app sends the songs you played and when. ListenBrainz also supports custom ListenBrainz-compatible server URLs, manual sending on Linux, and **Import History to iPod** to bring your past listens into Music › Listening History and Highlights.

Last.fm only accepts plays from the past two weeks, so connect your iPod at least that often if you use Last.fm (ListenBrainz accepts older plays too). RockWheel can only log plays when the iPod's clock is set. The app skips podcasts and audiobooks.

## Dark theme

Every theme has a dark version. Turn on **Dark Theme** in the Control Center or go to Settings › Appearance › Dark Theme.

<img src="docs/screenshots/3.0/dark-home.png" width="320" alt="The main menu in Classic dark, with the playing album beside it"> <img src="docs/screenshots/3.0/dieter-dark.png" width="320" alt="Now Playing in Dieter dark">

## Night Mode

If you listen in bed, **Night Mode** can switch to the dark theme, dim the screen, make the colors warmer, mute the click wheel and lower the volume limit. Turn it on manually or choose Automatic and set your own start and end times.

**Night Shift** reduces blue light to give the screen a warmer tint. You can adjust the effect from 10 to 100%. To leave it on all day, turn it on in Settings.

<img src="docs/screenshots/3.0/night-mode.png" width="320" alt="Night Mode set to Automatic, with its night hours, dark theme, Night Shift at 40%, silent wheel and dim screen"> <img src="docs/screenshots/3.0/dark-now-playing.png" width="320" alt="Now Playing in Classic dark, with the angled cover">

## Photos and Extras

You can browse your synced photos in a grid.

The five games in Extras are Brick, Solitaire, Jewels, Minesweeper and Blackjack. You can add up to eight more with the desktop app.

<img src="docs/screenshots/3.0/photos.png" width="320" alt="Synced photos in a grid"> <img src="docs/screenshots/3.0/games.png" width="320" alt="Extras › Games with the five built-in games">

## Other features

- **Shuffle Albums** in the main menu plays albums in random order.
- You can skip between chapters in podcast episodes, audiobooks and long mixes.
- Choose **Except Albums** in Settings › Shuffle to play albums in order and shuffle everything else.
- **Album Notes** adds a page of notes about the song after the lyrics.
- Set **Wake Screen** to Select & Menu to change the volume or skip tracks without lighting up the screen.

## Coming from Rockbox

RockWheel keeps Rockbox's audio formats and equalizer. You can still copy files straight to the iPod. RockWheel also syncs with Finder and iTunes, uses menus like Apple's and prepares album covers in advance.

I compared the two on my iPod Video. With RockWheel, lists scroll more smoothly while music plays, the Songs list opens faster and covers appear sooner after a track change. How big the difference is depends on your iPod, its disk or card and the size of your library.

RockWheel has five themes of its own. It still uses Rockbox plugins for Cover Flow, Photos, video playback, the clock, the calendar, the stopwatch and games.

## Good to know

- To start Apple's firmware, turn on Hold while the iPod starts up. This also works when the iPod restarts after an update. On the iPod Video and iPod classic, use it for copy-protected movies and other videos RockWheel can't play.
- Playlists you create on the iPod stay there, including On-The-Go playlists. Finder and iTunes don't import them.
- The iPod remembers where you paused a podcast and which episodes you finished. This information doesn't sync to Podcasts on your Mac.
- RockWheel plays DRM-free iTunes purchases. It can't play Apple Music downloads or copy-protected songs, audiobooks and videos.
- If RockWheel detects a freeze, it shows you how to restart the iPod. Please send me the `crash.log` file named on that screen.
- If your car has an AUX input, you can connect the iPod through its headphone jack or line out. See [Cars, docks and the Radio Remote](#cars-docks-and-the-radio-remote) for testing details and how to report a problem.
- In emulator tests, the library held about 45,000 songs with 32 MB of memory (iPod Photo and 30 GB iPod Video) and about 120,000 with 64 MB (iPod classic and 60 or 80 GB iPod Video). Very long titles lower these estimates. Larger libraries still work, but the Songs list appears in sections.
- The largest library I've tested outside the emulator was on my iPod classic, with 46,000 songs. See [Limits](docs/advanced.md#limits) for the separate limits on Cover Flow and album covers.
- On Linux, the app can't yet send plays to Last.fm or convert a Mac-formatted iPod Video or iPod Photo.
- If you install RockWheel over Rockbox on an iPod classic without using Apple's disk mode, Finder identifies it as a 120 GB model. The next time you update RockWheel in Apple's disk mode, the app or script restores the correct model information.
- To switch back to Apple's firmware permanently, choose **Remove RockWheel…** in the app. Your music stays on the iPod. For the iPod Video and iPod Photo, the only tests of this feature so far used disk images. For instructions on using the script instead, see [Removing RockWheel](docs/advanced.md#removing-rockwheel).
- Restoring the iPod in Finder or iTunes erases it. On an iPod classic, choose **Remove RockWheel…** in the app before you restore.

## Supported iPods

| Model | Tested hardware |
| --- | --- |
| iPod Video (5th and 5.5th generation) | I use a 30 GB 5.5G with about 13,000 songs and a flash card in an iFlash adapter. With the original hard drive, covers take longer to appear while the disk spins up. Library updates also take longer and the battery runs down sooner. I haven't tested the 60 and 80 GB models, which have more memory. |
| iPod Photo and 4th-generation iPod with a color screen | Support is newer than for the iPod Video. So far I've tested one 30 GB iPod Photo, first with its original hard drive and then with a 256 GB SD card. |
| iPod classic (6th, 6.5th and 7th generation) | Beta. I've tested one 120 GB iPod classic from late 2008 running Apple's software 2.0.1. It has a flash card in an iFlash adapter in place of the hard drive. I haven't tried the 80 or 160 GB models or the original hard drive. A contributor synced a 7th-generation iPod classic with Finder. If you try another iPod classic, please use **Send Logs…** in the app to send me the logs. |

I tested all three models with Finder on macOS 26.

On Windows, I used the app to update an iPod Video and copy playlist folders from iTunes. I also installed RockWheel on an iPod classic running Apple's firmware, then synced it with iTunes. My iPod Photo syncs with iTunes too. I haven't tested Last.fm or cover generation on Windows yet.

On Linux, I used a Steam Deck to install RockWheel on my iPod Photo and iPod classic. I haven't tested the iPod Video on Linux yet. See [Tested setups](docs/advanced.md#tested-setups).

## Install

The RockWheel app recognizes your iPod and downloads the firmware for your model.

- On **macOS 11 or later**, open the disk image and drag RockWheel into Applications.
- On **Windows 10 or 11 (64-bit)**, run the installer.
- On **Linux**, download the AppImage. In the file's properties, allow it to run as a program, then open it. You'll need a 64-bit Intel or AMD processor and a system at least as recent as Ubuntu 22.04.

**[Download for Mac](https://github.com/ssarkisy/RockWheel/releases/latest/download/RockWheel-mac.dmg) · [Download for Windows](https://github.com/ssarkisy/RockWheel/releases/latest/download/RockWheel-windows-setup.exe) · [Download for Linux](https://github.com/ssarkisy/RockWheel/releases/latest/download/RockWheel-linux-x86_64.AppImage)**

The Windows installer isn't signed yet, so Windows SmartScreen may warn you the first time. Click **More info**, then **Run anyway**.

On a Steam Deck, switch to Desktop Mode. Both the app and the script require your account password. A new Steam Deck has no password by default. To set one, open Konsole and type `passwd`. You'll need a USB-C adapter or dock to connect the iPod.

### Before your first install

Sync once to save your ratings and play counts on your computer. Back up any files you sideloaded.

Check the software version on the iPod's page in Finder or iTunes. If you need a newer version, choose **Update** there. Use a Mac or Windows PC for this step. You can't update Apple's software from Linux.

| Model | Apple software | Free space needed |
| --- | --- | --- |
| iPod Video | 1.3 | About 230 MB |
| iPod Photo | 1.2.1 | About 110 MB |
| iPod classic | Latest version for your model | About 230 MB |

On an iPod classic, update Apple's software **before installing RockWheel**. Updating it later in Finder or iTunes removes RockWheel's bootloader.

- If you're installing RockWheel on an iPod classic from Windows, install iTunes from Apple's website first.
- The first time you install RockWheel on an iPod classic, the app or script uses the iPod's update mode to install the bootloader in internal memory. Keep the cable connected and hold Menu and the center button when prompted.
- Before restoring an iPod classic in Finder or iTunes, choose **Remove RockWheel…** in the app.

RockWheel uses FAT32. If you set up the iPod with iTunes on Windows, it's already formatted as FAT32. Installing RockWheel on a FAT32 iPod keeps your music. The app shows you the current format before it changes anything.

**Converting a Mac-formatted iPod to FAT32 erases it.**

- For an **iPod Video or iPod Photo**, use the RockWheel app on a Mac and type `ERASE` when prompted. On Windows, choose **Restore** in iTunes before installing RockWheel. On Linux, neither the app nor the script can convert these models yet. Use a Mac or Windows PC first.
- For an **iPod classic**, the app and the script can convert the iPod on all three systems after you type `ERASE`.

### Install with the app

1. Connect your iPod, open the RockWheel app and choose **Install**. Enter your password on macOS or Linux, or approve the administrator prompt on Windows.

   - On the iPod Video and iPod Photo, the app backs up the firmware partition to your computer before writing the bootloader.
   - On the iPod classic, follow the prompts to enter update mode.
   - If you already have Rockbox, the app asks before renaming the Rockbox folder to `.rockbox-old-` followed by the date. Your Rockbox settings stay in that folder.

   The app reads each file back to verify it.

2. Wait for the app to eject the iPod, then unplug it. If the iPod doesn't restart on its own, hold Menu and Select until it restarts.

3. Reconnect the iPod. On a Mac or Windows PC, choose **Sync** in Finder or iTunes. **Restore erases the iPod and removes RockWheel.** On Linux, copy your music to the iPod with your file manager or try an app that syncs iPods. See [Sync on Linux](docs/advanced.md#sync-on-linux).

   When the transfer finishes, eject and unplug the iPod. Your music is ready once Updating Library finishes.

To update RockWheel later, connect the iPod and choose **Update** in the app. Your settings, ratings, play counts and playback positions carry over. If you're updating from 1.4.1, read “Before you update” in the [2.0 release notes](https://github.com/ssarkisy/RockWheel/releases/tag/v2.0.0). The wheel, the queue and Artists work a little differently.

The eight extra Rockbox games in **Options** are Rockblox, 2048, Sudoku, Sokoban, Reversi, Space Rocks, Bubbles and Clix. Check the games you want. Your selection takes effect the next time you install, update or reinstall RockWheel. The app remembers your choices for future updates. Removing a game leaves its high scores and saves on the iPod.

The **Covers** card in Options tells you if any covers are missing and how to restore them.

### Install with a script

Connect your iPod, then run one of the following commands.

On macOS or Linux, run this command in a terminal.

```sh
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.sh)"
```

On Linux systems without curl, including fresh Ubuntu installations, use wget.

```sh
/bin/bash -c "$(wget -qO- https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.sh)"
```

On Windows, open a regular PowerShell window without administrator privileges.

```powershell
irm https://raw.githubusercontent.com/ssarkisy/RockWheel/main/install.ps1 | iex
```

The script detects your iPod, then downloads and verifies the files for your model. Enter your password when prompted on macOS or Linux. On Windows, approve the administrator prompt.

On a Mac, the script can convert a Mac-formatted iPod to FAT32 after you type `ERASE`. On Linux and Windows, it can do this for the iPod classic.

If the iPod needs a bootloader, the script installs it. On the iPod Video and iPod Photo, it first saves a backup of the firmware partition on your computer. On the iPod classic, it walks you through entering update mode.

The script asks whether to install the extra games. You can also select games by name with a command-line option.

Once the script has copied the firmware and ejected the iPod, sync as described in step 3 above. To update later, run the same command again. See the [advanced guide](docs/advanced.md#script-options) for all script options.

[Advanced guide](docs/advanced.md) · [Removing RockWheel](docs/advanced.md#removing-rockwheel) · [Report a problem](https://github.com/ssarkisy/RockWheel/issues)

## Credits and license

RockWheel is based on [Rockbox](https://www.rockbox.org).

[PodBox](https://github.com/anthonyfletcher/podbox) provided bug fixes and assembly code for the ALAC and Ogg Vorbis decoders. Some of that code came through [AstraPod](https://github.com/gfhdhytghd/AstraPod). The equalizer editor uses PodBox's design and the same math to plot the curve. USB DAC is based on Anthony Fletcher's code in PodBox. It also uses a fix from AstraPod and one that John Harvey wrote for Rockbox. The ideas for End of Chapter and Continue Watching came from PodBox too. Some of the reliability improvements grew out of ideas from [ProkBox5g](https://github.com/prokbox/prokbox5g).

The iPod Video plays videos with a program that runs on its video chip. The program is based on prokopto-dev's work in ProkBox5g. RockWheel got it through PodBox. David Cormier, Viktor Krapivin and Vladislav Gavrya wrote Rockbox's video player and its video decoder for the iPod classic. RockWheel uses both.

USB support for car stereos comes from David Codesido's [work on RockWheel](https://github.com/ssarkisy/RockWheel/pull/27). iPhone Mode uses PodBox's iAP2 code.

Nick Andrade contributed fixes for song and list numbers sent by car stereos ([#41](https://github.com/ssarkisy/RockWheel/pull/41)), damaged files ([#42](https://github.com/ssarkisy/RockWheel/pull/42)) and the build ([#43](https://github.com/ssarkisy/RockWheel/pull/43)). He also contributed backup and verification steps for the install scripts ([#44](https://github.com/ssarkisy/RockWheel/pull/44)) and reported that RockWheel mistook an iPod Video hard drive for flash storage ([#45](https://github.com/ssarkisy/RockWheel/pull/45)).

epikorous made albums in Cover Flow open faster and turn the way they do on an iPod classic ([#19](https://github.com/ssarkisy/RockWheel/pull/19)).

0xwagyu found out why Finder wouldn't sync a 7th-generation iPod classic and contributed the fix ([#64](https://github.com/ssarkisy/RockWheel/pull/64)). Marbit911 sent a fix for sideloaded audiobooks that started at the wrong speed ([#72](https://github.com/ssarkisy/RockWheel/pull/72)). Ph1lipXu also traced USB read errors on an iPod Video to the disk working during a transfer ([#70](https://github.com/ssarkisy/RockWheel/pull/70)). Ilia Druta found that a fixed sample rate stops the playback stalls in a 2021 Lexus ([#66](https://github.com/ssarkisy/RockWheel/pull/66)). A patch in [issue #59](https://github.com/ssarkisy/RockWheel/issues/59) got the sound working on a Sony speaker dock, and another user's patch, signed Forge, dealt with missing covers in very large libraries.

The idea for Except Albums came from harry42203's [pull request #33](https://github.com/ssarkisy/RockWheel/pull/33). The Yes-or-No cards are adapted from [GlossySlate](https://github.com/H0NG-MUSH1/GlossySlate).

The firmware is licensed under the GNU General Public License, version 2 or later. The installer uses version 3 or later of the same license. [Firmware license](LICENSE) · [Installer source and license](https://github.com/ssarkisy/RockWheel-Installer) · [Theme and font credits](themes/README.md)

The firmware screenshots come from the iPod Video simulator.

RockWheel is an independent project. Apple, iPod, iTunes and Finder are trademarks of Apple Inc.
