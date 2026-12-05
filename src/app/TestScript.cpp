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
//   end                         "PASS" in the log, then power off
//
// Blank lines and lines starting with '#' are skipped. What happens goes to
// E:\uxtest\log.txt; E:\uxtest\state.txt holds the next line across a
// launch. g_nTestLine, g_dwTestHeartbeat and g_nTestResult let the harness
// follow it through the debugger while it runs. Without the script none of
// this does anything.
#include "UnleashX.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../common/FileUtil.h"
#include "../filemgr/FileManager.h"
#include "../common/StrUtil.h"
#include "../input/Gamepad.h"
#include "../settings/AppSettings.h"
#include "../system/SystemControl.h"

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
