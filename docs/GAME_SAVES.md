# Game saves manager

The `SavesManager` / `GameManager` menu action (application mode 3). It lists the games that have saved
data, in the style of the MS dashboard's memory screen, and lets you copy
or delete saves. (Change: it also opens when UnleashX runs from DVD; the
original refused it there.) The code is `CGameManager` in `src/app/GameManager.cpp`
(scan, copy, delete, input) and `src/app/GameManagerRender.cpp` (drawing).

## Scan

Opening the screen the first time runs a scan on a thread. "Searching
for game saves" (`MSG_GAMESAVES_SEARCH`) shows while it runs. (The original
scanned the same way on Black.)

### Keeping current

(Not in the original.) The list keeps itself current, as the file
manager does its folders. Every 2 seconds while the screen is open (and
right away when it's opened again), a below-normal thread takes a
signature of what the list is made from: `E:\UDATA` and `E:\TDATA` two
levels down (the games, their saves and content), which memory units are
in and their roots two levels down, and the Xbox Live accounts. When it
changed (a memory unit went in or out, the file manager or FTP changed a
save) the thread lists the games again, and the new list is swapped in
once no menu or question is open, with the selection where it was: the
same game, the same save or account, found by its title id and drive and
the save's folder, not its place, so new saves above it don't move it; a
game or save that's gone leaves the selection at its place. After a copy
or a delete the list is read again the same way, without the "Searching"
box; Black does that too. (`CGameManager::UpdateRefresh`.)

1. **Hard disk.** Each folder of `E:\UDATA` is a game. Its name is the
   `TitleName=` value in its `TitleMeta.xbx`, which can be UTF-16 with a BOM
   or plain text (`ReadMetaFile`). The image is `TitleImage.xbx`, at 96x96.
   - (Change, as in the MS dashboard: a folder without a readable
     `TitleMeta.xbx` is listed as "Broken Game", so it can be deleted; the
     original left it out. `fffe0000`, the MS dashboard's own data, isn't a
     game.)
   - Saves (changed, as the MS dashboard's `ScanSavedGames`): every folder
     in the game's folder with a name of up to 15 characters, named by the
     `Name=` value in its `SaveMeta.xbx` (else, or if that's empty, as in
     a damaged all-zero one, by the folder's name), newest
     first. The original listed them with `XFindFirstSaveGame` on the game's
     folder mapped as `M:`. Each save's image is its `saveimage.xbx`, at
     48x48, or the one in its parent folder.
   - Downloaded content: the same folder under `E:\TDATA`. Each item is a
     `$C\<offering id>` folder there with a `ContentMeta.xbx`, named by
     its `Name=` value (else by the folder's name); its image is the
     game's. (Change: read directly, as the MS dashboard does. The
     original mapped the folder as `T:` and used `XFindFirstContent`, but
     RXDK's is an early version that only takes folders named
     `XXXXXXXX.XXXXXXXX`; retail content is in 16-digit folders, the
     offering id as the MS dashboards' `%08X%08X`, so a real Xbox's content
     never showed. Both forms are taken.) The meta file's text is UTF-16
     with a byte order mark, at the start or, in a signed one, at the
     offset in its header's +0x34.
   - (Not in the original, as the MS dashboard:) a title with content but
     no saves (an `E:\TDATA` folder with content and no `E:\UDATA` one) is
     listed as a game too, named by that folder's `TitleMeta.xbx`, else by
     its title id.
   - Sizes (changed, as the MS dashboard's `GetDirectoryBlocks`): 16 KB
     blocks, one for each folder and each file rounded up to a block. A
     game's is its `UDATA` and `TDATA` folders together. The original used
     `XGetDisplayBlocks` on the folder mapped as a drive, which only works
     on the hard disk. The KB shown is the blocks times 16.
   - Each drive's games are sorted by name, case-insensitively. (The
     original sorted only the hard disk's.)
2. **Memory units.** The slots `H:` to `O:` (1A to 4B), the same way.
   (Fix: their saves are listed. The original read each save's name and
   dropped it, so every game on a memory unit showed "0 Saves".) A unit is
   read through the drive letter XAPI mounted it as, which isn't the
   slot's: memory unit 1A is the slot `H:` but the drive `F:`, for one.
   (Fix: the original listed `H:` to `O:` themselves, where nothing is
   mounted, and it also unmounted and remounted `M:` around each drive,
   left over from mapping game folders as `M:`. `M:` is the slot of
   memory unit 3B; unmounting it while empty unmounted memory unit 1A.)

The first six games' images load right after the scan; the rest load when
they're drawn. Images go through `CImageManager`
(`src/render/ImageManager.cpp`), which is a reference-counted texture cache
keyed by path.

### Quirks

- (Fixed) The pictures (`TitleImage.xbx`, `SaveImage.xbx`) were loaded with
  black as the color key, so every black pixel turned transparent and the
  screen behind showed through what the MS dashboard shows black. They're
  now loaded as they are (`CImageManager::Load`); the menu's icons and the
  dashboard wall keep the color key.
- (Fixed) The original's content items were empty (no title, path or
  size): their constructor built a temporary item and threw it away, so
  moving onto one crashed the screen.
- (Fixed) A reload, or deleting a game, leaked the old games.
- (Fixed) The image cache gave the first caller the cache's own reference, so a
  freed save or game left a dead texture in the cache. Its memory went to
  the next texture made, usually the menu's XBE preview, and the screen then
  showed that XBE's picture for the game or save.

## Screen

- **Wide screens:** (Not in the original, whose layout kept to the 4:3
  middle.) On a picture wider than 4:3 (16:9, or the Windows build's
  window) the screen takes the extra width with the same margins: the
  header, name plates and save panels stretch, the title stays centered
  in the header, and the save grid gets a column for every 72 units of
  extra width, up to 8 (6 at 16:9), spread over the panel. Moving through
  the grid follows the columns; the selection stays on its save when the
  count changes. (`CGameManager::Layout`, `m_nColumns`.)
- **Header (top left):** "Xbox Game Saves" and the free space on `E:` (in
  KB under 10 MB).
- **Game list:** each game has a name plate, a picture and a grid of save
  pictures, four to a row and up to three rows. The list starts at the
  selected game. Each game below it is fainter than the one above, until
  the screen is full.
- **Grid arrows:** on the selected game's grid, arrows show when there are
  more rows above or below. (Not in the original: between them, a scroll
  bar when the saves take more than the three rows shown; the thumb's
  height is the share of the rows shown, its place the first of them.)
- **Info panel (left):** for a game, the name, "n Saves, n Contents", the
  size in KB and blocks, and the folder. For a selected save, its name,
  date, blocks and folder. The last line is "Hard disk" or "Mem Unit".
  (Change, as the MS dashboard's: the save's date where the original had
  its size in KB, as blocks are what the Xbox counts. Downloaded content
  says "Downloaded content" where a save has its folder; a soundtrack has
  its songs and length where a save has its date.)
- **Button hint:** (Removed: the list keeps itself current.) The original
  wrote "J Reload Game Saves" (J: Black in the XboxDings font) across the
  bottom of the screen, after an empty space as wide as "Download Game
  Saves", a feature that was removed, and the list of games ran over it.
  The download's code is still in the binary but nothing turns it on.
- **Selection frame:** the selected picture gets a pulsing frame.
- **Copy progress:** while a copy runs, a box shows "Copying. Please
  Wait..." and a progress bar (by bytes, or by files when sizes are
  unknown).

The original used the wrong axis' scale factor for some panel sizes (x for
y and the other way round) and left a few offsets unscaled, which showed at
16:9 resolutions (the info panel came out narrow and too tall). Each size
now uses its own axis' scale.

## Controls

| Button | Action |
|---|---|
| Up / Down, left stick | Previous / next game, or a row up / down in the grid |
| L / R triggers | Previous / next game, leaving the grid |
| Right | Into the grid (first save), then the next save in the row |
| Left | Previous save; from the first column, back to the game |
| A / Start | The "Select" menu: Copy (only on a save), Delete, Rename (only on a soundtrack) |
| Black | Read the list again (it keeps itself current anyway; the original rescanned from scratch) |
| B / Back | Close |

Sounds: "Game Save Select" when the game changes, "Memory Slot" when the
save changes, "Action Complete" on the first input after a copy finishes.
As a quirk, "Action Complete" also plays on the first input after a scan.

## Copy

"Copy To" lists the possible targets:
- the Xbox hard disk, which is only offered for a game on a memory unit;
- memory units 1A to 4B (`H:` to `O:`) that are inserted, except the one
  the game is on.

(Change, as the MS dashboard: each target shows its free blocks, "(503
blocks free)", or "(50,000+ blocks free)" past that, and a target the save
doesn't fit is greyed out (the blocks needed, below). With targets that
are all too small, `MSG_GAMESSAVES_BAD_DEST` shows instead of the menu.
`CGameManager::OpenCopyMenu`.)

With no targets you get `MSG_GAMESAVES_INSERT_MU`. Content can't be copied
(`MSG_GAMESAVES_CONTENT`).

(Changed, as the MS dashboard's `CanCopy` and `StartSavedGameCopy`:)

1. A save can be copied only when its `SaveMeta.xbx` has a `Name=` and no
   `NoCopy=` other than 0, and its game isn't a "Broken Game"; otherwise
   "This saved game can't be copied."
2. (Not in the original, as the MS dashboard.) When the destination
   already has a save of the same folder, it asks "A saved game of the same
   name is already there. Replace it?" (No selected); after a Yes that save
   is deleted first and the copy takes its place. The original copied over
   it, mixing the two saves' files.
3. The space needed is the save's blocks, plus the blocks of whichever of
   the game's `TitleMeta.xbx`, `TitleImage.xbx` and `SaveImage.xbx` the
   destination lacks, plus one for the game's folder if it's new, less the
   blocks of a save it replaces. Not
   enough free gives `MSG_GAMESSAVES_BAD_DEST`. (The original wanted a
   memory unit to have over 1 MB free, `MSG_GAMESAVES_NO_DEST`, and then
   compared the save's size in KB with the free bytes.)
4. Those three files are copied to the game's folder there (`<unit>:\<title
   id>\` on a memory unit, `E:\UDATA\<title id>\` on the hard disk) when it
   lacks them; the destination's own are kept. (The original copied every
   file in the game's folder.)
5. The save folder is copied with the file operations thread.
6. When it's done, the lists are read again, so the copy shows on its
   drive. (Not in the original.)

If the copy fails, `MSG_GAMESAVES_COPY_ERROR` shows the file and error code.

(Fix, in the file operations: the space check and the file system lookup
go by the drive mounted at a letter, so a memory unit at `F:` is found
when the hard disk's `F:` is enabled but not there. Before, a copy to or
from memory unit 1A failed then, and a copy whose source couldn't be
opened never ended, so the screen waited for it for good.)

## Delete

Delete asks first. For a save, `MSG_GAMESAVES_DELETE_ITEM` shows its name
and blocks. For a whole game, `MSG_GAMESAVES_DELETE` shows the name,
blocks and the save and content counts. (Fix: the original never filled in
the counts, so they showed 0.) "No" is selected by default.

(Changed, as the MS dashboard's `DeleteThread`:)

- A save, or a piece of content, is its folder.
- A whole game is its `UDATA` folder and, on the hard disk, its
  `E:\TDATA\<title id>` folder, and the publisher's shared
  `E:\TDATA\<first four digits>ffff` folder when no other game of that
  publisher is left on the hard disk. The MS dashboard also clears the
  game's cache partition, which isn't done: the libraries have no call for
  it.

The original only deleted the `UDATA` folder. Before that it mapped the
game's folder as `M:` (memory unit 3B's slot, which unmounted memory unit
1A) and called `XDeleteSaveGame` for each save with the save's name in
quotes, which always failed.

The result is `MSG_GAMESAVES_DELETE_SUCCESS` or `MSG_GAMESAVES_DELETE_ERROR`.
On success, a deleted game leaves the list (and is freed; the original
leaked it); after a save is deleted its game is read again, so its counts
and blocks are current (the original only took the save out of the list).

## Soundtracks

(Not in the original.) After the hard disk's games comes a "Soundtracks"
row: the soundtracks ripped to the hard disk (the MS dashboard's music
collection, `E:\TDATA\fffe0000\music\ST.DB`, listed with
`XFindFirstSoundtrack`). Each soundtrack is an item: its name, songs and
length, and the blocks of its folder (`music\<id>`, its songs' WMA files).
The row's total is all of them.

- **Rename** (Select, Rename, on a soundtrack): the keyboard, with the
  name (up to 31 characters).
- **Delete**: one soundtrack (on it), or all of them (on the row), with
  their songs. Asks first. A soundtrack the music player is playing is
  stopped first.
- Soundtracks can't be copied: they only live on the hard disk.

The edits are the music player's own (`src/audio/SoundtrackDB.cpp`). The
list keeps current as the rest does (`ST.DB` is in the signature), but the
music player's own list of soundtracks is read when it starts.

## Xbox Live accounts

(Not in the original; as the MS dashboard's memory screen.) After each
drive's games comes an "Xbox Live Accounts" row when the drive holds any:
the hard disk up to 8, a memory unit one. Each account is an item; the
info panel has its gamertag, "Xbox Live account", and "Passcode on" when
it asks for one. The row and its accounts show the MS dashboard's own
Xbox Live account picture, `XboxLiveAccount128.xbx` (`XboxLiveAccount64.xbx`
at 640x480) from `memory_files2.xip` in `C:\xboxdashdata.*`, extracted to
the data folder with the wall and logo (`LoadDashboardTextures`,
`src/app/Resources.cpp`); without that archive, the default picture. Its
names aren't in its files' order, so it's looked up through the archive's
name table (`CXipArchive::FindItem`), which the original's reader ignores.

- **Copy** (Select, Copy, on an account): to the hard disk, from a memory
  unit. The same account already there is replaced after a Yes; a ninth
  is refused ("Delete one before copying another").
- **Delete**: one account (on it), or the whole row (on the row). Asks
  first.
- **Memory units are only read.** Writing an account to a unit (copying
  one there, or deleting a unit's) is turned off and says so: it isn't
  written yet. (RXDK's Xbox Live library did it before, and in xemu that
  overwrote the unit's first sector with garbage, destroying its file
  system.) `LIVE_ACCOUNTS_ON_UNITS` in `src/system/LiveAccounts.h` is the
  switch for it.

How (`src/system/LiveAccounts.cpp`, `src/live/XlAccounts.cpp`): as a
retail Xbox keeps them (the 5849 Xbox Live library's `users.cpp`, read
from the MS online dashboard's code), so they're the same accounts the MS
dashboards and games see:

- The hard disk's config area (partition 0, config sector n at byte
  (n + 8) * 512), each sector tagged and checksummed: sector 3 is an index
  of 8 entries (in use, an 8-byte random IV), sectors 4 to 11 one account
  each.
- An account record is the first 0x6C bytes of `XONLINE_USER`, its key (16
  bytes at +0x50) triple-DES encrypted with that IV, then an 8-byte
  HMAC-SHA1 of the first 100 bytes at +0x64, keyed with the console's hard
  disk key.
- A memory unit's account is in its volume metadata (byte 80, 108 bytes),
  signed with a fixed key so it works on any console.

(Change: this used RXDK's Xbox Live library, a March 2002 pre-release
whose store is laid out differently, in sectors 2 and 3 with another
signature. It listed none of a retail console's accounts, and adding one
could overwrite the retail index.) Checked in xemu: accounts this dash
saved were read back by the MS online dashboard's own library, passcode
included. The Windows and VC7.1 builds have no accounts.

## Testing

`tools/xemu_test.py --mu` plugs a blank memory unit into controller 1's
slot A. `tests/xemu/gamesaves.txt` lists the hard disk's games and saves,
`tests/xemu/gamesaves_mu.txt` a game made on the memory unit, and
`tests/xemu/gamesaves_copy.txt` copies saves both ways and deletes a save
and a whole game, `tests/xemu/gamesaves_refresh.txt` makes saves behind the
screen's back and checks they show up with the selection kept,
`tests/xemu/gamesaves_content.txt` makes up downloaded content (retail and
older folder names, plain and signed meta files, and a title with content
but no saves), and `tests/xemu/liveaccounts.txt` makes up Xbox Live
accounts on the hard disk (on the test's copy of it), lists, copies and
deletes them. `tests/xemu/gamesaves_more.txt` makes up soundtracks, renames
and deletes them, copies a save onto one of the same folder (the question,
then Yes), and lists the Copy To menu's targets. The test commands
(`gamesaves`, `savelist`, `saveselect`, `savecopy`, `savedelete`,
`copymenu`, `soundtrack`, `contentadd`, `rename`, `liveaccounts`, `liveadd`, `livecopy`,
`format`, `drives`, `ls`) are described in `src/app/TestScript.cpp`.
