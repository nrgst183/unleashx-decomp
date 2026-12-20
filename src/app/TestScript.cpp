// (Not in the original.) A test script for the dash, run by
// tools/xemu_test.py: when the dash boots from a disc holding
// D:\uxtest\script.txt, it follows the script, one command a line:
//
//   wait <ms>                   do nothing for that long
//   press <action> [n] [gap]    an input action (A, B, UP, DOWN, LTRIGGER...),
//                               n times (1), gap ms apart (150)
//   hold <action> <ms>          the action every frame for that long
//   launch <path>               launch the XBE as the menu does (the launch
//                               screen, then the handover); the script goes
//                               on when the dash starts again
//   log <text>                  a line in the log
//   filemanager <folder>        open the file manager at that folder
//   write <path> [text]         make a file (folders too) holding the text
//   remove <path>               delete a file
//   listed <name> [ms]          the active file manager pane lists the name
//                               within that time (3000), else fail
//   unlisted <name> [ms]        ... no longer lists it
//   perf <ms>                   the frames' average and worst cost over that time
//   timeline                    the frame rate by 250 ms since the main loop
//                               started, and the first 16 frames one by one
//   modes                       the display modes Direct3D offers, and the one in use
//   stats                       the frame stats on screen (as the right stick at boot)
//   drives                      each drive slot's state
//   ls <folder>                 its entries, as FindFirstFileA lists them
//   format <drive>              format a memory unit (H: to S:; xemu_test.py --mu)
//   action <name>               a menu item's Action (Settings, Skin, TextEditor...)
//   gamesaves                   open the game saves screen
//   savelist                    once its scan (and any copy) is done, the games
//                               and their first saves
//   savecopy <hd|mu> <title id> <save #> <destination> [yes]
//                               copy a save as the Select menu does (destination
//                               0 the hard disk, 1-8 memory units 1A-4B); "yes"
//                               answers the replace question
//   copymenu                    the Copy To menu for the selected save: its
//                               destinations, free blocks, which are greyed out
//   savedelete <hd|mu> <title id> [save #]
//                               delete a save, or without a number the game
//   saveselect <hd|mu> <title id> [item #]
//                               select it (for screenshots)
//                               (title id "live": the drive's Xbox Live accounts;
//                               "music": the hard disk's soundtracks)
//   soundtrack <songs> <name>   a made-up soundtrack on the hard disk
//   contentadd <title id> <offer folder> <signed 0|1> <name>
//                               made-up downloaded content on the hard disk
//   rename <name>               rename the selected soundtrack
//   liveaccounts                the Xbox Live accounts on the hard disk and units
//   liveadd <gamertag> [p1 p2 p3 p4]
//                               a made-up account on the hard disk (with a passcode)
//   livecopy <hd|mu> <account #> <destination> [yes]
//                               copy an account; "yes" answers the replace question
//   dns <host>                  the network settings in use, and host looked up
//   netconfig                   the Xbox's network settings as stored, and whether
//                               their HMAC is right
//   settingspage <n>            the Control Panel open on page n (4: Network)
//   settingsselect <item type>  that line of the open page selected
//   settingsvalue <type> <text> that line of the open page set to text
//   end                         "PASS" in the log, then power off
//
// Blank lines and lines starting with '#' are skipped. What happens goes to
// E:\uxtest\log.txt; E:\uxtest\state.txt holds the next line across a
// launch. g_nTestLine, g_dwTestHeartbeat and g_nTestResult let the harness
// follow it through the debugger while it runs. Without the script none of
// this does anything.
#include "UnleashX.h"
#include "GameManager.h"
#include "Screens.h"
#include "SettingsPages.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../audio/SoundtrackDB.h"
#include "../common/FileUtil.h"
#include "../filemgr/FileManager.h"
#include "../common/StrUtil.h"
#include "../input/Gamepad.h"
#include "../settings/AppSettings.h"
#include "../system/Drives.h"
#include "../system/LiveAccounts.h"
#include "../system/FileOps.h"
#include "../system/SystemControl.h"
#include "../xml/XmlDocument.h"
#include "../net/NetConfig.h"
#include "../net/XNet.h"

int g_nTestLine = -1;            // the script line being run (-1: no script)
DWORD g_dwTestHeartbeat;         // frames since the dash started
int g_nTestResult;               // 0 running, 1 passed, 2 failed

static const char SCRIPT_PATH[] = "D:\\uxtest\\script.txt";
static const char TEST_DIR[] = "E:\\uxtest";
static const char LOG_PATH[] = "E:\\uxtest\\log.txt";
static const char STATE_PATH[] = "E:\\uxtest\\state.txt";

// The frames' own cost (FrameMove, Render; not the wait for the screen),
// for 'perf'. (XBAppRun.cpp adds each frame.)
static LONGLONG s_llMoveTicks, s_llRenderTicks, s_llWorstTicks, s_llFrequency;
static LONGLONG s_llWorstMove, s_llWorstRender;
static DWORD s_dwCostFrames, s_dwSlowFrames;
static DWORD s_slowAt[16];         // when the first slow frames were (ms)
static float s_slowMs[16];

void AddFrameCost(LONGLONG moveTicks, LONGLONG renderTicks, LONGLONG frequency)
{
	s_llMoveTicks += moveTicks;
	s_llRenderTicks += renderTicks;
	if (moveTicks + renderTicks > s_llWorstTicks)
		s_llWorstTicks = moveTicks + renderTicks;
	if (moveTicks > s_llWorstMove)
		s_llWorstMove = moveTicks;
	if (renderTicks > s_llWorstRender)
		s_llWorstRender = renderTicks;
	if ((moveTicks + renderTicks) * 200 > frequency)   // (over 5 ms)
	{
		if (s_dwSlowFrames < 16)
		{
			s_slowAt[s_dwSlowFrames] = GetTickCount();
			s_slowMs[s_dwSlowFrames] = (float)((double)(moveTicks + renderTicks) * 1000.0 / (double)frequency);
		}
		s_dwSlowFrames++;
	}
	s_llFrequency = frequency;
	s_dwCostFrames++;
}

// Every frame by when it ended, in 250 ms buckets from the dash's start, for
// 'timeline': frames, the longest gap between two, and FrameMove's, Render's
// and the wait for the GPU's time (XBAppRun.cpp adds each frame).
#define TIMELINE_BUCKETS 80
struct STimelineBucket
{
	DWORD frames;
	double move, render, wait, longest;   // ms
};
static STimelineBucket s_timeline[TIMELINE_BUCKETS];
// The first frames one by one (ms): FrameMove, Render, the wait, the gap.
static float s_firstFrames[16][4];
static DWORD s_dwFirstFrames;
static DWORD s_dwTimelineLast;
static DWORD s_dwTimelineStart;

void AddFrameTimeline(LONGLONG moveTicks, LONGLONG renderTicks, LONGLONG waitTicks, LONGLONG frequency)
{
	DWORD now = GetTickCount();
	if (s_dwTimelineStart == 0)
		s_dwTimelineStart = now;
	DWORD bucket = (now - s_dwTimelineStart) / 250;
	double gap = s_dwTimelineLast != 0 ? (double)(now - s_dwTimelineLast) : 0.0;
	s_dwTimelineLast = now;
	if (bucket >= TIMELINE_BUCKETS || frequency == 0)
		return;
	double ms = 1000.0 / (double)frequency;
	if (s_dwFirstFrames < 16)
	{
		float *f = s_firstFrames[s_dwFirstFrames++];
		f[0] = (float)((double)moveTicks * ms);
		f[1] = (float)((double)renderTicks * ms);
		f[2] = (float)((double)waitTicks * ms);
		f[3] = (float)gap;
	}
	STimelineBucket &b = s_timeline[bucket];
	b.frames++;
	b.move += (double)moveTicks * ms;
	b.render += (double)renderTicks * ms;
	b.wait += (double)waitTicks * ms;
	if (gap > b.longest)
		b.longest = gap;
}

static void ResetFrameCost()
{
	s_llMoveTicks = s_llRenderTicks = s_llWorstTicks = s_llWorstMove = s_llWorstRender = 0;
	s_dwCostFrames = s_dwSlowFrames = 0;
}

static BOOL s_bStarted;
static std::vector<std::string> s_lines;
static DWORD s_dwStart;          // this boot's start (ms)
static DWORD s_dwStepStart;      // when the current command began
static int s_nDone;              // presses made of the current command

static void TestLog(const char *format, ...)
{
	std::string text;
	va_list args;
	va_start(args, format);
	StrFormatV(text, format, args);
	va_end(args);
	FILE *file = fopen(LOG_PATH, "ab");
	if (file == NULL)
		return;
	fprintf(file, "%6lu %s\r\n", (unsigned long)(GetTickCount() - s_dwStart), text.c_str());
	fclose(file);
}

// The game saves screen's game on the hard disk ("hd") or a memory unit
// ("mu") with that title id ("live": the drive's Xbox Live accounts),
// selected; -1 if it isn't listed.
static int SelectSavedGame(CGameManager *saves, const std::string &where, const std::string &titleId)
{
	for (size_t i = 0; i < saves->m_games.size(); i++)
	{
		SGameEntry *game = saves->m_games[i];
		BOOL match = titleId == "live"    ? game->liveAccounts
		             : titleId == "music" ? game->soundtracks
		                                  : !game->liveAccounts && !game->soundtracks &&
		                                        StrCmpNoCase(titleId, game->titleId) == 0;
		if ((where == "mu") == (game->onMemoryUnit != FALSE) && match)
		{
			// (As moving onto it does: the grid's rows from its first.)
			saves->m_nGame = (int)i;
			saves->m_bInSaves = FALSE;
			saves->m_nSave = 0;
			saves->m_nSaveColumn = 0;
			saves->m_nSaveRow = 0;
			saves->m_nSaveRows = saves->RowsOf(game->saves.size());
			game->LoadImages();
			return (int)i;
		}
	}
	return -1;
}

static void SaveState(int line)
{
	char text[16];
	sprintf(text, "%d", line);
	WriteTextFile(STATE_PATH, text, FALSE);
}

static int ActionByName(const std::string &name)
{
	static const struct
	{
		const char *name;
		int action;
	} s_actions[] = {
		{"A", INPUT_A}, {"B", INPUT_B}, {"X", INPUT_X}, {"Y", INPUT_Y}, {"START", INPUT_START},
		{"BACK", INPUT_BACK}, {"WHITE", INPUT_WHITE}, {"BLACK", INPUT_BLACK}, {"LTRIGGER", INPUT_LTRIGGER},
		{"RTRIGGER", INPUT_RTRIGGER}, {"UP", INPUT_UP}, {"DOWN", INPUT_DOWN}, {"LEFT", INPUT_LEFT},
		{"RIGHT", INPUT_RIGHT},
	};
	for (size_t i = 0; i < sizeof(s_actions) / sizeof(s_actions[0]); i++)
		if (StrCmpNoCase(name.c_str(), s_actions[i].name) == 0)
			return s_actions[i].action;
	return 0;
}

static void Fail(const char *why)
{
	TestLog("FAIL line %d: %s", g_nTestLine + 1, why);
	g_nTestResult = 2;
	DeleteFileA(STATE_PATH);
}

static void Start()
{
	s_bStarted = TRUE;
	if (!g_pSettings->m_bRunFromDVD || !FileExists(SCRIPT_PATH))
		return;
	std::string script = ReadTextFile(SCRIPT_PATH);
	size_t at = 0;
	while (at <= script.size())
	{
		size_t end = script.find('\n', at);
		if (end == std::string::npos)
			end = script.size();
		std::string line = script.substr(at, end - at);
		StrTrim(line);
		s_lines.push_back(line);
		at = end + 1;
	}
	CreateDirectoryTree(TEST_DIR);
	s_dwStart = GetTickCount();
	std::string state = ReadTextFile(STATE_PATH);
	if (state.size() != 0)
	{
		g_nTestLine = atoi(state.c_str());
		TestLog("returned: the dash started again, going on at line %d", g_nTestLine + 1);
	}
	else
	{
		g_nTestLine = 0;
		TestLog("start: %d lines", (int)s_lines.size());
	}
	s_dwStepStart = GetTickCount();
	s_nDone = 0;
}

static void Next()
{
	g_nTestLine++;
	s_dwStepStart = GetTickCount();
	s_nDone = 0;
}

DWORD g_dwBootTicks[BOOT_STEPS];

int TestScriptFrame()
{
	g_dwTestHeartbeat++;
	if (!s_bStarted)
		Start();
	static BOOL s_bBootLogged;
	if (!s_bBootLogged && g_dwBootTicks[BOOT_MENU_SHOWN] != 0 && s_lines.size() != 0)
	{
		s_bBootLogged = TRUE;
		const DWORD *t = g_dwBootTicks;
		TestLog("startup (ms after main): device %lu, config %lu, menu built %lu, splash done %lu, resources %lu, "
		        "menu shown %lu", t[1] - t[0], t[2] - t[0], t[3] - t[0], t[4] - t[0], t[5] - t[0], t[6] - t[0]);
		// (The next frame: the menu's first one drawn.)
		TestLog("startup: main %lu ms after power-on; the menu's first frame done %lu ms after main", t[0],
		        GetTickCount() - t[0]);
	}
	if (g_nTestLine < 0 || g_nTestResult != 0)
		return 0;
	while (g_nTestLine < (int)s_lines.size())
	{
		const std::string &line = s_lines[g_nTestLine];
		if (line.size() == 0 || line[0] == '#')
		{
			Next();
			continue;
		}
		size_t space = line.find(' ');
		std::string command = StrToLower(line.substr(0, space));
		std::string rest = space == std::string::npos ? "" : line.substr(space + 1);
		StrTrim(rest);
		DWORD elapsed = GetTickCount() - s_dwStepStart;

		if (command == "log")
		{
			TestLog("%s", rest.c_str());
			Next();
			continue;
		}
		if (command == "stats")
		{
			// stats: the frame stats on screen, as with the right stick held at boot.
			g_bShowFrameStats = TRUE;
			Next();
			continue;
		}
		if (command == "modes")
		{
			// modes: the display modes Direct3D offers, and the one in use.
#ifndef UX_WIN32
			UINT count = Direct3D_GetAdapterModeCount(0);
			for (UINT i = 0; i < count; i++)
			{
				D3DDISPLAYMODE mode;
				if (SUCCEEDED(Direct3D_EnumAdapterModes(0, i, &mode)))
					TestLog("mode %u: %ux%u %uHz flags %lx format %lx", i, mode.Width, mode.Height,
					        mode.RefreshRate, (unsigned long)mode.Flags, (unsigned long)mode.Format);
			}
			TestLog("in use: %ux%u flags %lx", g_pApp->m_d3dpp.BackBufferWidth, g_pApp->m_d3dpp.BackBufferHeight,
			        (unsigned long)g_pApp->m_d3dpp.Flags);
#endif
			Next();
			continue;
		}
		if (command == "timeline")
		{
			// timeline: the frames since the main loop started, by 250 ms
			// (and the first 16 one by one).
			for (DWORD i = 0; i < s_dwFirstFrames; i++)
				TestLog("frame %2lu: move %.1f, render %.1f, gpu wait %.1f, gap %.0f ms", (unsigned long)i,
				        s_firstFrames[i][0], s_firstFrames[i][1], s_firstFrames[i][2], s_firstFrames[i][3]);
			for (int i = 0; i < TIMELINE_BUCKETS; i++)
			{
				const STimelineBucket &b = s_timeline[i];
				if (b.frames == 0)
					continue;
				TestLog("timeline %5d ms: %2lu frames, longest gap %3.0f ms; per frame move %.1f, render %.1f, gpu wait %.1f ms",
				        i * 250, (unsigned long)b.frames, b.longest, b.move / b.frames, b.render / b.frames,
				        b.wait / b.frames);
			}
			Next();
			continue;
		}
		if (command == "perf")
		{
			// perf <ms>: the frames' average and worst cost over that time.
			if (s_nDone == 0)
			{
				ResetFrameCost();
				s_nDone = 1;
			}
			if (elapsed < (DWORD)atoi(rest.c_str()))
				return 0;
			if (s_dwCostFrames != 0 && s_llFrequency != 0)
			{
				double ms = 1000.0 / (double)s_llFrequency;
				TestLog("perf: %lu frames in %d ms (%.1f fps); per frame %.2f ms (FrameMove %.2f, Render %.2f), worst %.2f ms",
				        (unsigned long)s_dwCostFrames, atoi(rest.c_str()), s_dwCostFrames * 1000.0 / (double)elapsed,
				        (double)(s_llMoveTicks + s_llRenderTicks) * ms / s_dwCostFrames,
				        (double)s_llMoveTicks * ms / s_dwCostFrames, (double)s_llRenderTicks * ms / s_dwCostFrames,
				        (double)s_llWorstTicks * ms);
				TestLog("perf: worst FrameMove %.2f ms, worst Render %.2f ms; %lu frames over 5 ms",
				        (double)s_llWorstMove * ms, (double)s_llWorstRender * ms, (unsigned long)s_dwSlowFrames);
				std::string when;
				for (DWORD i = 0; i < s_dwSlowFrames && i < 16; i++)
				{
					std::string entry;
					StrFormat(entry, " %lu:%.1f", (unsigned long)(s_slowAt[i] - s_dwStart), (double)s_slowMs[i]);
					when += entry;
				}
				TestLog("perf: slow frames (ms since start:ms)%s", when.c_str());
			}
			Next();
			continue;
		}
		if (command == "format")
		{
			// format <drive>: formats it (for the memory unit the harness's
			// --mu adds), then mounts the drives again.
			if (rest.size() == 0 || rest[0] < 'H' || rest[0] > 'S')
			{
				Fail("format: only memory units (H: to S:)");
				return 0;
			}
			HRESULT hr = FormatDrive(rest[0]);
			RefreshDrives(TRUE);
			TestLog("format %c: %s (0x%08lx)", rest[0], SUCCEEDED(hr) ? "done" : "FAILED", (unsigned long)hr);
			if (FAILED(hr))
			{
				Fail("format failed");
				return 0;
			}
			Next();
			continue;
		}
		if (command == "ls")
		{
			// ls <folder>: its entries, as FindFirstFileA lists them.
			std::string pattern = rest;
			StrAddBackslash(pattern);
			pattern.append("*");
			WIN32_FIND_DATAA found;
			HANDLE find = FindFirstFileA(pattern.c_str(), &found);
			if (find == INVALID_HANDLE_VALUE)
			{
				TestLog("ls %s: nothing (error %lu)", rest.c_str(), (unsigned long)GetLastError());
			}
			else
			{
				do
				{
					TestLog("ls %s: %s %s %lu", rest.c_str(),
					        (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? "d" : "-", found.cFileName,
					        (unsigned long)found.nFileSizeLow);
				} while (FindNextFileA(find, &found));
				FindClose(find);
			}
			Next();
			continue;
		}
		if (command == "liveaccounts")
		{
			// liveaccounts: the Xbox Live accounts on the hard disk and on
			// each memory unit.
			SLiveAccount accounts[LIVE_ACCOUNTS_ON_HARD_DISK];
			memset(accounts, 0, sizeof(accounts));
			int count = ReadHardDiskLiveAccounts(accounts);
			TestLog("live: hard disk %d", count);
			for (int i = 0; i < count; i++)
				TestLog("live: hd %.16s options %08lx", accounts[i].gamertag, (unsigned long)accounts[i].options);
			for (char slot = 'H'; slot <= 'O'; slot++)
			{
				SDriveInfo *unit = GetDriveInfo(slot);
				if (unit == NULL || !unit->mounted)
					continue;
				SLiveAccount account;
				memset(&account, 0, sizeof(account));
				if (ReadMemoryUnitLiveAccount(unit->port, unit->slot, &account))
					TestLog("live: mu %c (%c:) %.16s options %08lx", slot, unit->letter, account.gamertag,
					        (unsigned long)account.options);
				else
					TestLog("live: mu %c (%c:) none", slot, unit->letter);
			}
			Next();
			continue;
		}
		if (command == "liveadd")
		{
			// liveadd <gamertag> [p1 p2 p3 p4]: a made-up account on the hard
			// disk (the test's copy of it), to have one to work with; with
			// a passcode, those four presses.
			SLiveAccount account;
			memset(&account, 0, sizeof(account));
			account.xuid = 0x0009000000000000ull | (ULONGLONG)GetTickCount();
			char gamertag[16] = "";
			int presses[4] = {0, 0, 0, 0};
			int got = sscanf(rest.c_str(), "%15s %d %d %d %d", gamertag, &presses[0], &presses[1], &presses[2], &presses[3]);
			strncpy(account.gamertag, gamertag, sizeof(account.gamertag) - 1);
			if (got >= 5)
			{
				account.options |= LIVE_ACCOUNT_PASSCODE;
				for (int i = 0; i < 4; i++)
					account.passcode[i] = (BYTE)presses[i];
			}
			// The rest as an account has it: domain (+0x24), realm (+0x38),
			// a made-up key (+0x50) and a time (+0x60).
			strcpy((char *)account.reserved, "xbox.com");
			strcpy((char *)account.reserved + 0x14, "PASSPORT.NET");
			for (int i = 0; i < 16; i++)
				account.reserved[0x2C + i] = (BYTE)(i * 7 + 1);
			account.reserved[0x3C] = 1;
			HRESULT hr = WriteHardDiskLiveAccount(&account);
			TestLog("liveadd %s: 0x%08lx", rest.c_str(), (unsigned long)hr);
			if (FAILED(hr))
			{
				Fail("liveadd failed");
				return 0;
			}
			Next();
			continue;
		}
		if (command == "drives")
		{
			// drives: each drive's state (memory units are H: to O:).
			for (char letter = 'C'; letter <= 'Z'; letter++)
			{
				SDriveInfo *drive = GetDriveInfo(letter);
				if (drive == NULL || drive->letter == 0)
					continue;
				TestLog("drive %c: letter %c, link %.10s, mounted %d, type %d, %s, port %lu slot %lu, %s, free %lu KB", letter, drive->letter, drive->linkName,
				        (int)drive->mounted, drive->type, drive->fileSystem, (unsigned long)drive->port,
				        (unsigned long)drive->slot, drive->devicePath, (unsigned long)(drive->freeBytes / 1024));
			}
			Next();
			continue;
		}
		if (command == "action")
		{
			// action <name>: a menu item's Action (Settings, Skin,
			// TextEditor...), as if chosen in the menu.
			CXmlElement *item = new CXmlElement;
			if (item != NULL)
			{
				item->m_strName = "Item";
				item->SetAttribute("Action", rest.c_str());
				TestLog("action %s", rest.c_str());
				g_pApp->m_menuEvent.OnItemSelected(item);
				delete item;
			}
			Next();
			return 0;
		}
		if (command == "gamesaves")
		{
			// gamesaves: the game saves screen.
			TestLog("game saves");
			OpenGameSaves(g_pApp);
			Next();
			return 0;
		}
		if (command == "savelist")
		{
			// savelist: once the game saves scan is done, what it found.
			CGameManager *saves = g_pApp->m_pGameManager;
			if (saves == NULL)
			{
				Fail("savelist: the game saves screen isn't open");
				return 0;
			}
			if (saves->m_bMessageShown && saves->m_pMessageBox != NULL)
			{
				TestLog("savelist: a message box was open (closed by the test)");
				saves->m_bMessageShown = FALSE;
			}
			if (!saves->m_bLoaded || saves->m_bRescanAfterCopy || g_bFileOperationQueued || g_bFileOperationActive)
				return 0;
			TestLog("savelist: %u games", (unsigned)saves->m_games.size());
			if (saves->m_nGame < (int)saves->m_games.size())
			{
				SGameEntry *selected = saves->m_games[saves->m_nGame];
				TestLog("selected: %s %s%s, %s, row %d of %d", selected->onMemoryUnit ? "mu" : "hd",
				        selected->liveAccounts ? "live" : selected->soundtracks ? "music" : selected->titleId,
				        saves->m_bInSaves ? "" : " (the game)",
				        saves->m_bInSaves && saves->m_nSave < (int)selected->saves.size()
				            ? selected->saves[saves->m_nSave]->m_pszPath : "-",
				        saves->m_nSaveRow, saves->m_nSaveRows);
			}
			for (size_t i = 0; i < saves->m_games.size(); i++)
			{
				SGameEntry *game = saves->m_games[i];
				TestLog("game %s %s \"%s\" %s, %s, %s", game->onMemoryUnit ? "mu" : "hd",
				        game->liveAccounts ? "live" : game->soundtracks ? "music" : game->titleId,
				        StrFromWide(game->name).c_str(), StrFromWide(game->countText).c_str(),
				        StrFromWide(game->blocksText).c_str(), StrFromWide(game->sizeText).c_str());
				for (size_t j = 0; j < game->saves.size() && j < 4; j++)
				{
					CGameSaveItem *save = game->saves[j];
					TestLog("  %s %s %s, %s, %s", save->m_bContent ? "content" : "save", save->m_pszPath,
					        StrFromWide(save->m_pszTitle).c_str(), StrFromWide(save->m_szBlocks).c_str(),
					        StrFromWide(save->m_szDate).c_str());
				}
			}
			Next();
			continue;
		}
		if (command == "saveselect")
		{
			// saveselect <hd|mu> <title id|live> [item #]: select it on the
			// game saves screen (for screenshots).
			CGameManager *saves = g_pApp->m_pGameManager;
			if (saves == NULL || !saves->m_bLoaded)
			{
				if (saves == NULL)
					Fail("the game saves screen isn't open");
				return 0;
			}
			char where[8] = "", titleId[16] = "";
			int item = -1;
			sscanf(rest.c_str(), "%7s %15s %d", where, titleId, &item);
			int game = SelectSavedGame(saves, where, titleId);
			if (game < 0)
			{
				Fail("no such game");
				return 0;
			}
			if (item >= 0 && item < (int)saves->m_games[game]->saves.size())
			{
				saves->m_bInSaves = TRUE;
				saves->m_nSave = item;
				saves->m_nSaveColumn = item % saves->m_nColumns;
				saves->m_nSaveRow = item / saves->m_nColumns;
			}
			Next();
			continue;
		}
		if (command == "livecopy")
		{
			// livecopy <hd|mu> <account #> <destination> [yes]: copy an
			// Xbox Live account as the Select menu does; "yes" answers the
			// question about replacing one.
			CGameManager *saves = g_pApp->m_pGameManager;
			if (saves == NULL || !saves->m_bLoaded)
			{
				if (saves == NULL)
					Fail("the game saves screen isn't open");
				return 0;
			}
			char where[8] = "", yes[8] = "";
			int account = -1, destination = -1;
			sscanf(rest.c_str(), "%7s %d %d %7s", where, &account, &destination, yes);
			int game = SelectSavedGame(saves, where, "live");
			if (game < 0 || account < 0 || account >= (int)saves->m_games[game]->saves.size())
			{
				Fail("no such account");
				return 0;
			}
			saves->m_bInSaves = TRUE;
			saves->m_nSave = account;
			TestLog("livecopy %s to %d%s", StrFromWide(saves->m_games[game]->saves[account]->m_pszTitle).c_str(),
			        destination, yes[0] != 0 ? " (replacing)" : "");
			saves->CopyLiveAccount(saves->m_games[game], saves->m_games[game]->saves[account], destination,
			                       yes[0] != 0);
			if (saves->m_bLiveCopyPending)
			{
				TestLog("  asked to replace it (no answer: not copied)");
				saves->m_bLiveCopyPending = FALSE;
				saves->m_bMessageShown = FALSE;
			}
			Next();
			continue;
		}
		if (command == "dns")
		{
			// dns <host>: the network settings in use (the config area's),
			// and the host looked up through XNet (the Xbox's DNS).
			XNetConfigParams config;
			memset(&config, 0, sizeof(config));
			XNetLoadConfigParams(&config);
			BOOL v2 = config.v2Tag == XNET_CONFIG_V2_TAG;
			DWORD dns1 = v2 ? config.v2Dns1 : config.v1Dns1, dns2 = v2 ? config.v2Dns2 : config.v1Dns2;
			TestLog("net config: %s, flags 0x%lx, dns %u.%u.%u.%u %u.%u.%u.%u", v2 ? "V2" : "V1",
			        (unsigned long)config.flags, dns1 & 0xFF, (dns1 >> 8) & 0xFF, (dns1 >> 16) & 0xFF, dns1 >> 24,
			        dns2 & 0xFF, (dns2 >> 8) & 0xFF, (dns2 >> 16) & 0xFF, dns2 >> 24);
#if !defined(UX_WIN32) && defined(__clang__)
			XNDNS *result = NULL;
			int started = XNetDnsLookup(rest.c_str(), NULL, &result);
			DWORD since = GetTickCount();
			while (started == 0 && result != NULL && result->iStatus == WSAEINPROGRESS && GetTickCount() - since < 15000)
				Sleep(50);
			if (started != 0 || result == NULL)
				TestLog("dns %s: lookup not started (%d)", rest.c_str(), started);
			else
			{
				TestLog("dns %s: status %d, %u addresses%s", rest.c_str(), result->iStatus, result->cina,
				        result->cina != 0 ? ", first:" : "");
				if (result->cina != 0)
				{
					DWORD a = result->aina[0].s_addr;
					TestLog("  %u.%u.%u.%u", a & 0xFF, (a >> 8) & 0xFF, (a >> 16) & 0xFF, a >> 24);
				}
				XNetDnsRelease(result);
			}
#endif
			Next();
			continue;
		}
		if (command == "settingspage")
		{
			// settingspage <n>: the Control Panel open on its page n (0
			// Auto Launch ... 4 Network ... 9 Display), as A on its icon.
			int page = 0;
			sscanf(rest.c_str(), "%d", &page);
			CXmlElement item;
			item.m_strName = "Item";
			item.SetAttribute("Action", "Settings");
			g_pApp->m_menuEvent.OnItemSelected(&item);
			CSettingsMenu *menu = g_pApp->m_pSettingsMenu;
			if (menu == NULL)
			{
				Fail("no Control Panel");
				return 0;
			}
			menu->m_nSelected = page;
			int press = INPUT_A;
			menu->HandleInput(&press, NULL);
			TestLog("settingspage %d: %s", page, menu->m_pPages[page] != NULL ? "open" : "not opened");
			Next();
			continue;
		}
		if (command == "settingsvalue")
		{
			// settingsvalue <item type> <text>: that line of the open page
			// set to text, as its editor would.
			int type = 0;
			char text[128] = "";
			sscanf(rest.c_str(), "%d %127[^\n]", &type, text);
			CSettingsMenu *menu = g_pApp->m_pSettingsMenu;
			CSettingsBase *page = menu != NULL && menu->m_nSelected >= 0 && menu->m_nSelected < 10
			                          ? menu->m_pPages[menu->m_nSelected]
			                          : NULL;
			int found = -1;
			for (size_t i = 0; page != NULL && i < page->m_items.size() && found < 0; i++)
			{
				if (page->m_items[i].m_nType == type)
					found = (int)i;
			}
			if (found < 0)
			{
				Fail("no such line");
				return 0;
			}
			std::string narrow = text;
			std::wstring wide(narrow.begin(), narrow.end());
			page->SetItemValue(&page->m_items[found], wide.c_str(), TRUE);
			TestLog("settingsvalue %d = %s", type, text);
			Next();
			continue;
		}
		if (command == "settingsselect")
		{
			// settingsselect <item type>: the open page's line of that type
			// selected (as the d-pad would), e.g. the Network page's Test
			// Connection.
			int type = 0;
			sscanf(rest.c_str(), "%d", &type);
			CSettingsMenu *menu = g_pApp->m_pSettingsMenu;
			CSettingsBase *page = menu != NULL && menu->m_nSelected >= 0 && menu->m_nSelected < 10
			                          ? menu->m_pPages[menu->m_nSelected]
			                          : NULL;
			int found = -1;
			for (size_t i = 0; page != NULL && i < page->m_items.size() && found < 0; i++)
			{
				if (page->m_items[i].m_nType == type)
					found = (int)i;
			}
			if (found < 0)
			{
				Fail("no such line");
				return 0;
			}
			page->m_nSelected = found;
			TestLog("settingsselect %d: \"%s\" = \"%s\"%s", type, StrFromWide(page->m_items[found].m_strLabel.c_str()).c_str(),
			        StrFromWide(page->m_items[found].m_strValue.c_str()).c_str(),
			        page->m_items[found].m_bEnabled ? "" : " (disabled)");
			Next();
			continue;
		}
		if (command == "netconfig")
		{
			// netconfig: the Xbox's network settings as stored, and whether
			// their HMAC is the one computed here (the MS XNet's check).
			XNetConfigParams config;
			memset(&config, 0, sizeof(config));
			XNetLoadConfigParams(&config);
			char mac[20];
			sprintf(mac, "%02x%02x%02x%02x%02x%02x", config.alternateMac[0], config.alternateMac[1],
			        config.alternateMac[2], config.alternateMac[3], config.alternateMac[4], config.alternateMac[5]);
			TestLog("netconfig: v2 tag %08lx, sector tag %08lx, flags 0x%04x, mac %s, host \"%.39s\", pppoe \"%.63s\" / \"%.39s\"",
			        (unsigned long)config.v2Tag, (unsigned long)config.sectorTag, (unsigned)config.flags, mac,
			        config.hostName, config.pppoeUser, config.pppoeService);
			DWORD tag = XNET_CONFIG_V2_TAG;
			BYTE digest[20];
			XcHMAC(XboxHDKey, 16, (BYTE *)&config + 0x3C, 0x1B0, (BYTE *)&tag, 4, digest);
			BOOL a = memcmp(digest, config.hmac, 20) == 0;
			XcHMAC(XboxHDKey, 16, (BYTE *)&config + 0x3C, 0x1B0, NULL, 0, digest);
			BOOL b2 = memcmp(digest, config.hmac, 20) == 0;
			BOOL zero = TRUE;
			for (int i = 0; i < 20; i++)
				zero &= config.hmac[i] == 0;
			TestLog("  hmac stored %02x%02x%02x%02x...%s; matches (data, 'XBV2'): %d, (data alone): %d", config.hmac[0],
			        config.hmac[1], config.hmac[2], config.hmac[3], zero ? " (zero)" : "", a, b2);
			// XNet's own state in the block (the DHCP lease, +0x154), raw.
			const DWORD *lease = (const DWORD *)((const BYTE *)&config + 0x154);
			for (int row = 0; row < 4; row++)
				TestLog("  lease +%03x: %08lx %08lx %08lx %08lx", 0x154 + row * 16, (unsigned long)lease[row * 4],
				        (unsigned long)lease[row * 4 + 1], (unsigned long)lease[row * 4 + 2],
				        (unsigned long)lease[row * 4 + 3]);
			// XNet's account of what's in use (XNetGetConfigStatus), raw.
			SNetConfigStatus status;
			int state = PollNetConfig(&status);
			const DWORD *words = (const DWORD *)&status;
			for (int row = 0; row < 4; row++)
				TestLog("  status (%d) +%02x: %08lx %08lx %08lx %08lx", state, row * 16, (unsigned long)words[row * 4],
				        (unsigned long)words[row * 4 + 1], (unsigned long)words[row * 4 + 2],
				        (unsigned long)words[row * 4 + 3]);
			Next();
			continue;
		}
		if (command == "copymenu")
		{
			// copymenu: the Copy To menu for the selected save, as A then
			// Copy opens it: each destination and whether it can be chosen.
			CGameManager *saves = g_pApp->m_pGameManager;
			if (saves == NULL || !saves->m_bLoaded || saves->m_nGame >= (int)saves->m_games.size())
			{
				if (saves == NULL)
					Fail("the game saves screen isn't open");
				return 0;
			}
			saves->OpenCopyMenu(saves->m_games[saves->m_nGame]);
			if (saves->m_pCopyMenu != NULL && saves->m_bCopyMenuShown)
			{
				for (size_t i = 0; i < saves->m_pCopyMenu->m_options.size(); i++)
				{
					COptionMenu::SOption &option = saves->m_pCopyMenu->m_options[i];
					TestLog("  copy to: %s%s", StrFromWide(option.text.c_str()).c_str(),
					        option.enabled ? "" : " (greyed out)");
				}
			}
			else
				TestLog("  no Copy To menu");
			saves->m_bCopyMenuShown = FALSE;
			saves->m_bMenuShown = FALSE;
			if (saves->m_bMessageShown)
			{
				TestLog("  message shown (closed by the test)");
				saves->m_bMessageShown = FALSE;
			}
			Next();
			continue;
		}
		if (command == "contentadd")
		{
			// contentadd <title id> <offer folder> <signed 0|1> <name>:
			// made-up downloaded content on the hard disk, its
			// ContentMeta.xbx plain UTF-16 or, signed, after a header
			// whose +0x34 has the text's offset (as XAPI reads it).
			char title[16] = "", offer[32] = "", name[64] = "";
			int sign = 0;
			sscanf(rest.c_str(), "%15s %31s %d %63[^\n]", title, offer, &sign, name);
			std::string folder;
			StrFormat(folder, "E:\\TDATA\\%s", title);
			CreateDirectoryA(folder.c_str(), NULL);
			folder += "\\$C";
			CreateDirectoryA(folder.c_str(), NULL);
			folder = folder + "\\" + offer;
			CreateDirectoryA(folder.c_str(), NULL);
			std::string text = std::string("[Default]\r\nName=") + name + "\r\n";
			std::string bytes;
			size_t textAt = sign ? 0x100 : 0;
			bytes.assign(textAt, '\0');
			if (sign)
			{
				bytes[0x34] = (char)(textAt & 0xFF);
				bytes[0x35] = (char)((textAt >> 8) & 0xFF);
			}
			bytes += "\xFF\xFE";
			for (size_t i = 0; i < text.size(); i++)
			{
				bytes += text[i];
				bytes += '\0';
			}
			FILE *fp = fopen((folder + "\\ContentMeta.xbx").c_str(), "wb");
			BOOL ok = fp != NULL && fwrite(bytes.data(), 1, bytes.size(), fp) == bytes.size();
			if (fp != NULL)
				fclose(fp);
			TestLog("contentadd %s %s %s: %s", title, offer, name, ok ? "done" : "FAILED");
			if (!ok)
			{
				Fail("couldn't make the content");
				return 0;
			}
			Next();
			continue;
		}
		if (command == "soundtrack")
		{
			// soundtrack <songs> <name>: a soundtrack on the hard disk with
			// that many made-up songs (a minute each), as the music
			// player's CD copy writes one.
			int songs = 0;
			char name[64] = "";
			sscanf(rest.c_str(), "%d %63[^\n]", &songs, name);
			wchar_t wide[64];
			StrUtf8ToWide(name, wide, 63);
			DWORD id = 0;
			BOOL ok = OpenSoundtrackDB() && CreateSoundtrack(wide, &id);
			for (int i = 0; ok && i < songs; i++)
			{
				DWORD songId = AllocateSongId(id);
				std::string file;
				StrFormat(file, "%s%04x\\%08x.wma", SOUNDTRACK_MUSIC_DIR, (unsigned)id, (unsigned)songId);
				std::string bytes(20000, 'x');
				ok = WriteTextFile(file.c_str(), bytes.c_str(), FALSE);
				wchar_t song[32];
				swprintf(song, 32, L"Song %d", i + 1);
				ok = ok && AddSong(id, songId, 60000, song);
			}
			CloseSoundtrackDB();
			TestLog("soundtrack %s (%04x), %d songs: %s", name, (unsigned)id, songs, ok ? "done" : "FAILED");
			if (!ok)
			{
				Fail("couldn't make the soundtrack");
				return 0;
			}
			Next();
			continue;
		}
		if (command == "rename")
		{
			// rename <name>: the selected soundtrack (saveselect hd music #)
			// renamed, as the keyboard's Done does.
			CGameManager *saves = g_pApp->m_pGameManager;
			if (saves == NULL || !saves->m_bLoaded)
			{
				if (saves == NULL)
					Fail("the game saves screen isn't open");
				return 0;
			}
			wchar_t wide[64];
			StrUtf8ToWide(rest.c_str(), wide, 63);
			TestLog("rename to %s", rest.c_str());
			saves->RenameSelectedSoundtrack(wide);
			if (saves->m_bMessageShown)
			{
				TestLog("  message shown (closed by the test)");
				saves->m_bMessageShown = FALSE;
			}
			Next();
			continue;
		}
		if (command == "savecopy" || command == "savedelete")
		{
			// savecopy <hd|mu> <title id> <save #> <destination: 0 the hard
			// disk, 1-8 memory units 1A-4B>; savedelete <hd|mu> <title id>
			// [save #] (no number: the whole game). As the Select menu does.
			CGameManager *saves = g_pApp->m_pGameManager;
			if (saves == NULL || !saves->m_bLoaded)
			{
				if (saves == NULL)
					Fail("the game saves screen isn't open");
				return 0;
			}
			char where[8] = "", titleId[16] = "", yes[8] = "";
			int save = -1, destination = -1;
			sscanf(rest.c_str(), "%7s %15s %d %d %7s", where, titleId, &save, &destination, yes);
			int game = SelectSavedGame(saves, where, titleId);
			if (game < 0 || (save >= 0 && save >= (int)saves->m_games[game]->saves.size()))
			{
				Fail("no such game or save");
				return 0;
			}
			if (save >= 0)
			{
				saves->m_bInSaves = TRUE;
				saves->m_nSave = save;
			}
			if (command == "savecopy")
			{
				TestLog("savecopy %s to %d%s", saves->m_games[game]->saves[save]->m_pszPath, destination,
				        yes[0] != 0 ? " (replacing)" : "");
				saves->CopySave(saves->m_games[game], saves->m_games[game]->saves[save], destination, yes[0] != 0);
				if (saves->m_bSaveCopyPending)
				{
					TestLog("  asked to replace it (no answer: not copied)");
					saves->m_bSaveCopyPending = FALSE;
				}
			}
			else
			{
				TestLog("savedelete %s", save >= 0 ? saves->m_games[game]->saves[save]->m_pszPath
				                                   : saves->m_games[game]->path);
				saves->DeleteSelected();
			}
			if (saves->m_bMessageShown)
			{
				TestLog("  message shown (closed by the test)");
				saves->m_bMessageShown = FALSE;
			}
			Next();
			continue;
		}
		if (command == "filemanager")
		{
			TestLog("file manager at %s", rest.c_str());
			OpenFileManagerAt(g_pApp, rest.c_str());
			Next();
			return 0;
		}
		if (command == "write" || command == "remove")
		{
			std::string path = rest, text;
			size_t gap = rest.find(' ');
			if (command == "write" && gap != std::string::npos)
			{
				path = rest.substr(0, gap);
				text = rest.substr(gap + 1);
			}
			BOOL done;
			if (command == "write")
			{
				size_t slash = path.rfind('\\');
				if (slash != std::string::npos)
					CreateDirectoryTree(path.substr(0, slash).c_str());
				done = WriteTextFile(path.c_str(), text.c_str(), FALSE);
			}
			else
				done = DeleteFileA(path.c_str());
			TestLog("%s %s: %s", command.c_str(), path.c_str(), done ? "done" : "FAILED");
			if (!done)
			{
				Fail("couldn't change the file");
				return 0;
			}
			Next();
			continue;
		}
		if (command == "listed" || command == "unlisted")
		{
			char name[260] = {0};
			int limit = 3000;
			sscanf(rest.c_str(), "%259s %d", name, &limit);
			BOOL want = command == "listed";
			BOOL found = FALSE;
			CFileManager *fm = g_pApp->m_pFileManager;
			IFileFolder *pane = fm != NULL ? fm->ActivePane() : NULL;
			if (pane != NULL && pane->m_bListed)
			{
				for (size_t i = 0; i < pane->m_items.size(); i++)
					if (StrCmpNoCase(pane->m_items[i]->GetName().c_str(), name) == 0)
						found = TRUE;
				if (found == want)
				{
					TestLog("%s %s after %lu ms", want ? "listed" : "unlisted", name, (unsigned long)elapsed);
					Next();
					continue;
				}
			}
			if (elapsed < (DWORD)limit)
				return 0;
			Fail(want ? "the pane doesn't list it" : "the pane still lists it");
			return 0;
		}
		if (command == "wait")
		{
			if (elapsed < (DWORD)atoi(rest.c_str()))
				return 0;
			Next();
			continue;
		}
		if (command == "press" || command == "hold")
		{
			char name[32] = {0};
			int count = 1, gap = 150;
			sscanf(rest.c_str(), "%31s %d %d", name, &count, &gap);
			int action = ActionByName(name);
			if (action == 0)
			{
				Fail("unknown action");
				return 0;
			}
			if (command == "hold")
			{
				// (count is the time here)
				if (elapsed >= (DWORD)count)
				{
					TestLog("held %s %d ms", name, count);
					Next();
					continue;
				}
				return action;
			}
			if (s_nDone >= count)
			{
				TestLog("pressed %s x%d", name, count);
				Next();
				continue;
			}
			if (elapsed < (DWORD)(s_nDone * gap))
				return 0;
			s_nDone++;
			return action;
		}
		if (command == "launch")
		{
			if (!FileExists(rest.c_str()))
			{
				Fail("no such XBE");
				return 0;
			}
			TestLog("launch %s", rest.c_str());
			SaveState(g_nTestLine + 1);
			LaunchXbe(rest.c_str(), NULL, -1, NULL);
			// (LaunchXbe returns only when the launch failed.)
			Fail("the launch returned");
			return 0;
		}
		if (command == "end")
		{
			TestLog("PASS");
			g_nTestResult = 1;
			DeleteFileA(STATE_PATH);
			Sleep(500);
			SmcPowerOff();
			return 0;
		}
		Fail("unknown command");
		return 0;
	}
	Fail("the script ended without 'end'");
	return 0;
}
