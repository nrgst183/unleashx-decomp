// (Not in the original.) XBE patching the way XBMC4Gamers does it:
//
// - The flicker filter patch: a copy of a game's XBE ("x_ffp.xbe" next to
//   "x.xbe") whose call setting the flicker filter uses the dashboard's
//   level instead of the game's, and whose check that skips the call is
//   gone. (XBMC's CGFFPatch, after hargle and VooD's Win32 patcher.)
// - Patch files (.pf, XBMC4Gamers' File Patcher): a list of changes for
//   one game, checked against its title ID first:
//       # Title: <name>        # TitleID: <8 hex digits, or MULTI>
//       # Author: <name>
//       CP|<from>|<to>                     copy (an XBE is checked first)
//       HR|<file>|<n>|<find>|<replace>...  hex replace, the first n matches
//       OF|<file>|<offset>|<hex>...        write at a (decimal) offset
//       SM|<file>|<hex>                    the certificate's allowed media
//       SR|<file>|<hex>                    the certificate's game region
//       MV|<from>|<to>  RN|<from>|<to>     move, rename
//       RM|<file>[|<file>...]              delete
//   Names are in the game's folder. A patch whose CP copies are all there
//   already counts as applied before.
#pragma once

#include <string>

#include "../common/Platform.h"

// The certificate's file offset (its address less the base address), or
// -1 if the file isn't an XBE.
long XbeCertificateOffset(const char *xbePath);
// The certificate's title ID and game region (1 NA, 2 Japan, 4 the rest,
// 0x80000000 debug). FALSE if the file isn't an XBE.
BOOL ReadXbeIds(const char *xbePath, DWORD *titleId, DWORD *gameRegion);

// "E:\Games\x\default.xbe" -> "E:\Games\x\default_ffp.xbe".
std::string FlickerPatchedPath(const char *xbePath);
// Writes outPath: the XBE with its flicker filter set to level (0..5).
// The number of places patched; 0 when there's nothing to patch (homebrew,
// an XBE patched before; outPath isn't written), -1 on a read or write
// error.
int FlickerPatchXbe(const char *xbePath, const char *outPath, int level);

enum PatchFileResult
{
	PATCHFILE_APPLIED = 0,
	PATCHFILE_ALREADY = 1,      // its copies are there already
	PATCHFILE_WRONG_GAME = 2,   // the XBE's title ID isn't the patch's
	PATCHFILE_FAILED = 3,       // unreadable, or a file couldn't be changed
};

struct SPatchFileInfo
{
	std::string title;     // "Unknown" when the file doesn't say
	std::string titleId;   // upper case; "MULTI" fits every game
	std::string author;
	std::string found;     // the title ID of the game's XBE, when checked
};

// Reads the patch file's header lines. FALSE if it can't be read or holds
// no changes.
BOOL ReadPatchFileInfo(const char *patchPath, SPatchFileInfo *info);
// Applies the patch file to the game in folder (an Xbox path). detail
// gets what went wrong (or what was done).
int ApplyPatchFile(const char *patchPath, const char *folder, SPatchFileInfo *info, std::string *detail);
