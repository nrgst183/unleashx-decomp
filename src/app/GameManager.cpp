// CGameManager, the game saves manager: the game and save lists, the scan,
// and the input (0x00119C3F-0x0011F187). See GameManager.h; the drawing
// is in GameManagerRender.cpp.
#include "GameManager.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "../audio/Sound.h"
#include "../audio/SoundEffects.h"
#include "../audio/MusicManager.h"
#include "../audio/SoundtrackDB.h"
#include "../common/FileUtil.h"
#include "../common/StrUtil.h"
#include "../input/Gamepad.h"
#include "../musicplayer/TrackOptions.h"
#include "../net/Http.h"
#include "../render/Draw.h"
#include "../render/Fonts.h"
#include "../render/ImageManager.h"
#include "../settings/AppSettings.h"
#include "../skin/Skin.h"
#include "../system/Drives.h"
#include "../system/FileOps.h"
#include "../system/SystemInfo.h"
#include "../ui/Language.h"
#include "../ui/StringIds.h"
#include "../ui/VirtualKeyboard.h"
#include "Screens.h"

// The text after the '=' of a "Key=Value" line, up to the line's end.
static std::string MetaValue(std::string text)
{
	int equals = StrFind(text, "=", 0);
	if (equals != -1)
		text = StrMid(text, equals + 1, (int)text.size() - (equals + 1));
	int end = StrFind(text, "\r", 0);
	if (end != -1)
		text = StrLeft(text, end);
	return text;
}

// (Not in the original.) The value of a "Key=Value" line, the key matched
// case-insensitively at a line's start; else, as MetaValue, the first
// line's. (SaveMeta.xbx and TitleMeta.xbx can hold more than one line.)
static bool MetaFind(const std::string &text, const char *key, std::string &value)
{
	size_t keyLength = strlen(key);
	size_t line = 0;
	while (line < text.size())
	{
		size_t end = text.find_first_of("\r\n", line);
		if (end == std::string::npos)
			end = text.size();
		if (end - line > keyLength && text[line + keyLength] == '=' &&
		    StrCmpNoCase(text.substr(line, keyLength), key) == 0)
		{
			value = text.substr(line + keyLength + 1, end - line - keyLength - 1);
			return true;
		}
		line = end + 1;
	}
	return false;
}

static std::string MetaField(const std::string &text, const char *key)
{
	std::string value;
	if (MetaFind(text, key, value))
		return value;
	return MetaValue(text);
}

// (Not in the original; the MS dashboard's GetDirectoryBlocks.) The 16 KB
// blocks a folder takes: one for the folder, each file rounded up to a
// block, and the folders inside counted the same way. It works on the
// memory units too, which MapFolderToDrive can't map.
static DWORD DirectoryBlocks(const char *folder)
{
	std::string base = folder;
	StrAddBackslash(base);
	std::string pattern = base;
	pattern.append("*");
	WIN32_FIND_DATAA found;
	HANDLE find = FindFirstFileA(pattern.c_str(), &found);
	if (find == INVALID_HANDLE_VALUE)
		return 1;
	DWORD blocks = 1;
	do
	{
		if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
			blocks += (found.nFileSizeLow + 0x3FFF) / 0x4000;
		else if (found.cFileName[0] != '.')
			blocks += DirectoryBlocks((base + found.cFileName).c_str());
	} while (FindNextFileA(find, &found));
	FindClose(find);
	return blocks;
}

// (Not in the original.) Newest first, as the MS dashboard lists saves.
static bool SaveNewer(const CGameSaveItem *a, const CGameSaveItem *b)
{
	if (a->m_ftWrite.dwHighDateTime != b->m_ftWrite.dwHighDateTime)
		return a->m_ftWrite.dwHighDateTime > b->m_ftWrite.dwHighDateTime;
	return a->m_ftWrite.dwLowDateTime > b->m_ftWrite.dwLowDateTime;
}

// ---- CGameSaveItem ---------------------------------------------------------

// 0x0011D4B0
CGameSaveItem::CGameSaveItem(const XGAME_FIND_DATA &data, const char *gamePath)
{
	Init(data, gamePath);
}

// (The save constructor's body, which the content one now uses too.)
void CGameSaveItem::Init(const XGAME_FIND_DATA &data, const char *gamePath)
{
	m_pszPath = NULL;
	m_pszTitle = NULL;
	m_pImage = NULL;
	m_pszPath = new char[0x104];
	memset(m_pszPath, 0, 0x104);
	if (gamePath != NULL)
	{
		strcpy(m_pszPath, gamePath);
		strcat(m_pszPath, data.wfd.cFileName);
	}
	else
	{
		strcpy(m_pszPath, data.szSaveGameDirectory);
	}
	StrUtf8ToWide(data.wfd.cFileName, m_szFolder, 20 - 1);   // (fix: the size excludes the terminator)
	m_pszTitle = new wchar_t[0x80];
	memset(m_pszTitle, 0, 0x80 * sizeof(wchar_t));
	swprintf(m_pszTitle, 0x80, L"\"%s\"", data.szSaveGameName);
	wchar_t date[12];
	wchar_t time[12];
	memset(date, 0, sizeof(date));
	memset(time, 0, sizeof(time));
	FormatFileTime(&data.wfd.ftLastWriteTime, date, time, FALSE, CAppSettings::GetInstance()->m_prefs.m_bUse24HFormat);
	swprintf(m_szDate, 20, L"%s %s", date, time);
	m_ftWrite = data.wfd.ftLastWriteTime;
	m_pAccount = NULL;
	m_bSoundtrack = FALSE;
	m_dwSoundtrack = 0;
	m_unknownC0 = 0;
	m_pImage = NULL;
	m_bImageTried = FALSE;
	m_fSizeKB = 0.0f;
	m_dwBlocks = 0;
	m_bContent = FALSE;
	m_unknownD8 = 0;
	ComputeSize();
}

// 0x0011D5DF
CGameSaveItem::CGameSaveItem(const XCONTENT_FIND_DATA &data, const char *gamePath)
{
	// The content as a save: its folder data, directory and name. (The
	// original copied only the first character of the directory and the
	// name.)
	XGAME_FIND_DATA save;
	memset(&save, 0, sizeof(save));
	save.wfd = data.wfd;
	// Its folder, from T:\ (the game's TDATA folder, mapped only for the
	// scan) moved onto gamePath. (Content is in $c\<offering id>\ there.)
	std::string folder = data.szContentDirectory;
	if (folder.size() >= 3 && StrCmpNoCase(StrLeft(folder, 3), "T:\\") == 0)
		folder = std::string(gamePath) + StrMid(folder, 3, (int)folder.size() - 3);
	else if (folder.size() < 2 || folder[1] != ':')
		folder = std::string(gamePath) + data.wfd.cFileName;
	StrReplaceAll(folder, "\\\\", "\\");
	while (folder.size() > 3 && folder[folder.size() - 1] == '\\')
		folder.erase(folder.size() - 1);
	strncpy(save.szSaveGameDirectory, folder.c_str(), sizeof(save.szSaveGameDirectory) - 1);
	size_t nameLength = sizeof(save.szSaveGameName) < sizeof(data.szDisplayName) ? sizeof(save.szSaveGameName)
	                                                                              : sizeof(data.szDisplayName);
	wcsncpy(save.szSaveGameName, data.szDisplayName, nameLength / sizeof(wchar_t) - 1);
	// (Fix: this item is filled in. The original constructed a temporary and
	// threw it away, leaving this item without a path or title, so moving
	// onto downloaded content crashed the screen.)
	Init(save, NULL);
	m_bContent = TRUE;
}

CGameSaveItem::CGameSaveItem(const SLiveAccount &account)
{
	m_pszPath = new char[0x104];
	memset(m_pszPath, 0, 0x104);
	m_pszTitle = new wchar_t[0x80];
	memset(m_pszTitle, 0, 0x80 * sizeof(wchar_t));
	char gamertag[sizeof(account.gamertag) + 1];
	memcpy(gamertag, account.gamertag, sizeof(account.gamertag));
	gamertag[sizeof(account.gamertag)] = 0;
	wchar_t wide[sizeof(gamertag)];
	StrUtf8ToWide(gamertag, wide, (int)sizeof(gamertag) - 1);
	swprintf(m_pszTitle, 0x80, L"\"%s\"", wide);
	memset(m_szDate, 0, sizeof(m_szDate));
	memset(m_szFolder, 0, sizeof(m_szFolder));
	wcscpy(m_szFolder, L"Xbox Live");
	memset(m_szSize, 0, sizeof(m_szSize));
	wcscpy(m_szSize, L"Xbox Live account");
	memset(m_szBlocks, 0, sizeof(m_szBlocks));
	if (account.options & LIVE_ACCOUNT_PASSCODE)
		wcscpy(m_szBlocks, L"Passcode on");
	m_unknownC0 = 0;
	m_pImage = NULL;
	m_bImageTried = TRUE;   // (no picture of its own: the default one)
	m_fSizeKB = 0.0f;
	m_dwBlocks = 0;
	m_bContent = FALSE;
	m_unknownD8 = 0;
	memset(&m_ftWrite, 0, sizeof(m_ftWrite));
	m_pAccount = new SLiveAccount(account);
	m_bSoundtrack = FALSE;
	m_dwSoundtrack = 0;
}

CGameSaveItem::CGameSaveItem(const XSOUNDTRACK_DATA &soundtrack)
{
	// Its folder, music\<id %04x> (the songs' WMA files).
	m_pszPath = new char[0x104];
	memset(m_pszPath, 0, 0x104);
	sprintf(m_pszPath, "%s%04x", SOUNDTRACK_MUSIC_DIR, soundtrack.uSoundtrackId);
	m_pszTitle = new wchar_t[0x80];
	memset(m_pszTitle, 0, 0x80 * sizeof(wchar_t));
	wchar_t name[33];
	memset(name, 0, sizeof(name));
	for (int i = 0; i < 32; i++)
		name[i] = (wchar_t)soundtrack.szName[i];   // (not always terminated)
	swprintf(m_pszTitle, 0x80, L"\"%ls\"", name);
	memset(m_szFolder, 0, sizeof(m_szFolder));
	wcscpy(m_szFolder, L"Soundtrack");
	// "n Songs, m:ss" where a save has its date.
	unsigned seconds = soundtrack.uSoundtrackLength / 1000;
	memset(m_szDate, 0, sizeof(m_szDate));
	swprintf(m_szDate, 20, soundtrack.uSongCount == 1 ? L"%u Song, %u:%02u" : L"%u Songs, %u:%02u",
	         soundtrack.uSongCount, seconds / 60, seconds % 60);
	memset(&m_ftWrite, 0, sizeof(m_ftWrite));
	m_pAccount = NULL;
	m_unknownC0 = 0;
	m_pImage = NULL;
	m_bImageTried = TRUE;   // (no picture of its own: the default one)
	m_bContent = FALSE;
	m_unknownD8 = 0;
	m_bSoundtrack = TRUE;
	m_dwSoundtrack = soundtrack.uSoundtrackId;
	ComputeSize();
}

// 0x0011BF60
CGameSaveItem::~CGameSaveItem()
{
	delete m_pAccount;
	m_pAccount = NULL;
	std::string image = m_pszPath != NULL ? m_pszPath : "";
	StrAddBackslash(image);
	image.append("saveimage.xbx");
	g_pImageManager->Remove(image.c_str());
	if (m_pImage != NULL)
	{
		m_pImage->Release();
		m_pImage = NULL;
	}
	delete[] m_pszPath;
	m_pszPath = NULL;
	delete[] m_pszTitle;
	m_pszTitle = NULL;
}

// 0x0011D34F
void CGameSaveItem::ComputeSize()
{
	memset(m_szSize, 0, sizeof(m_szSize));
	memset(m_szBlocks, 0, sizeof(m_szBlocks));
	// (Change: the MS dashboard's count, the same on the hard disk and the
	// memory units: see DirectoryBlocks. The original mapped the folder as
	// V: for XGetDisplayBlocks, which only works on the hard disk, and
	// otherwise counted the bytes through the file operations' counters.)
	m_dwBlocks = DirectoryBlocks(m_pszPath);
	m_fSizeKB = (float)(UINT)(m_dwBlocks << 4);
	FormatDoubleW(m_szSize, 2, TRUE, m_fSizeKB);
	FormatIntW(m_szBlocks, m_dwBlocks);
	wcscat(m_szSize, L" KB");
	wcscat(m_szBlocks, L" Blocks");
}

// 0x0011C3B0
BOOL CGameSaveItem::LoadImage()
{
	if (m_pImage == NULL && !m_bImageTried)
	{
		std::string path = m_pszPath;
		StrAddBackslash(path);
		path.append("saveimage.xbx");
		if (!FileExists(path.c_str()))
		{
			// The game's (the folder above).
			path = m_pszPath;
			int slash = StrReverseFind(path, "\\", -1);
			if (slash != -1)
			{
				path = StrLeft(path, slash);
				path.append("\\");
				path.append("saveimage.xbx");
			}
		}
		StrReplaceAll(path, "\\\\", "\\");
		if (FileExists(path.c_str()))
			m_pImage = g_pImageManager->Load(path.c_str(), 48, 48);
		m_bImageTried = TRUE;
	}
	return m_pImage != NULL;
}

// ---- SGameEntry ------------------------------------------------------------

// 0x0011BA03
SGameEntry::SGameEntry(const char *gamePath, const wchar_t *gameName, BOOL memoryUnit, const char *id)
{
	image = NULL;
	// (Fix: bounded copies. The folder name comes from the disk and can run
	// to 42 characters; the original strcpy'd it into 12 bytes.)
	strncpy(titleId, id, sizeof(titleId) - 1);
	titleId[sizeof(titleId) - 1] = '\0';
	strncpy(path, gamePath, sizeof(path) - 1);
	path[sizeof(path) - 1] = '\0';
	wcsncpy(name, gameName, sizeof(name) / sizeof(name[0]) - 1);
	name[sizeof(name) / sizeof(name[0]) - 1] = 0;
	StrUtf8ToWide(id, folderName, 20 - 1);   // (fix: the size excludes the terminator)
	titleNumber = 0;
	saveCount = 0;
	contentCount = 0;
	image = NULL;
	imagesLoaded = FALSE;
	onMemoryUnit = memoryUnit;
	broken = FALSE;
	liveAccounts = FALSE;
	soundtracks = FALSE;
	driveLetter = path[0];
	muPort = muSlot = 0;
	// (Not set by the original.)
	sizeKB = 0.0f;
	blocks = 0;
	unknown1C = 0;
	memset(sizeText, 0, sizeof(sizeText));
	memset(blocksText, 0, sizeof(blocksText));
	memset(countText, 0, sizeof(countText));
}

// 0x00119C82
SGameEntry::~SGameEntry()
{
	FreeSaves();
}

// 0x00119C3F
void SGameEntry::FreeSaves()
{
	if (saves.size() != 0)
	{
		for (std::vector<CGameSaveItem *>::iterator it = saves.begin(); it != saves.end(); ++it)
			delete *it;
		saves.clear();
	}
	if (image != NULL)
	{
		image->Release();
		image = NULL;
	}
}

// ---- Downloaded content (not in the original) -------------------------------
//
// A game's content is in its TDATA folder's $C\<offering id>\, each with a
// ContentMeta.xbx. The offering id is 16 hex digits (the MS dashboards'
// "%08X%08X"); RXDK's early XFindFirstContent wanted "XXXXXXXX.XXXXXXXX",
// which is taken too.

static BOOL IsHexDigits(const char *s, int count)
{
	for (int i = 0; i < count; i++)
		if (!isxdigit((unsigned char)s[i]))
			return FALSE;
	return TRUE;
}

static BOOL IsContentFolderName(const char *name)
{
	size_t length = strlen(name);
	if (length == 16)
		return IsHexDigits(name, 16);
	return length == 17 && name[8] == '.' && IsHexDigits(name, 8) && IsHexDigits(name + 9, 8);
}

// A ContentMeta.xbx's text: UTF-16 with a byte order mark, at the start, or
// in a signed one at the offset in its header's +0x34 (as XAPI reads it).
// As UTF-8; empty if there's none.
static std::string ContentMetaText(const std::string &file)
{
	FILE *fp = fopen(file.c_str(), "rb");
	if (fp == NULL)
		return std::string();
	std::vector<unsigned char> bytes;
	unsigned char buffer[4096];
	size_t n;
	while ((n = fread(buffer, 1, sizeof(buffer), fp)) > 0 && bytes.size() < 0x10000)
		bytes.insert(bytes.end(), buffer, buffer + n);
	fclose(fp);
	size_t at = 0;
	if (!(bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE))
	{
		if (bytes.size() < 0x38)
			return std::string();
		at = bytes[0x34] | (bytes[0x35] << 8) | (bytes[0x36] << 16) | ((size_t)bytes[0x37] << 24);
		if (at + 2 > bytes.size() || bytes[at] != 0xFF || bytes[at + 1] != 0xFE)
			return std::string();
	}
	std::wstring wide;
	for (size_t i = at + 2; i + 1 < bytes.size(); i += 2)
	{
		wchar_t c = (wchar_t)(bytes[i] | (bytes[i + 1] << 8));
		if (c == 0)
			break;
		wide += c;
	}
	return StrFromWide(wide);
}

// The content in a game's TDATA folder (titleFolder), as XFindFirstContent
// gives it: each folder's name, offering id, directory and display name (its
// ContentMeta.xbx Name, else the folder's name).
static void ListContent(const std::string &titleFolder, std::vector<XCONTENT_FIND_DATA> &items)
{
	std::string root = titleFolder;
	StrAddBackslash(root);
	root.append("$C\\");
	WIN32_FIND_DATAA found;
	HANDLE find = FindFirstFileA((root + "*").c_str(), &found);
	if (find == INVALID_HANDLE_VALUE)
		return;
	do
	{
		if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !IsContentFolderName(found.cFileName))
			continue;
		std::string folder = root + found.cFileName;
		std::string meta = folder + "\\ContentMeta.xbx";
		if (!FileExists(meta.c_str()))
			continue;
		XCONTENT_FIND_DATA data;
		memset(&data, 0, sizeof(data));
		data.wfd = found;
		std::string digits = found.cFileName;
		StrReplaceAll(digits, ".", "");
		data.qwOfferingId = (ULONGLONG)strtoul(digits.substr(0, 8).c_str(), NULL, 16) << 32 |
		                    strtoul(digits.substr(8, 8).c_str(), NULL, 16);
		strncpy(data.szContentDirectory, folder.c_str(), sizeof(data.szContentDirectory) - 1);
		std::string name = MetaField(ContentMetaText(meta), "Name").c_str();
		if (name.size() == 0)
			name = found.cFileName;
		StrUtf8ToWide(name.c_str(), data.szDisplayName,
		              (int)(sizeof(data.szDisplayName) / sizeof(data.szDisplayName[0])) - 1);
		items.push_back(data);
	} while (FindNextFileA(find, &found));
	FindClose(find);
}

// Whether a game's TDATA folder holds any content.
static BOOL HasContent(const std::string &titleFolder)
{
	std::vector<XCONTENT_FIND_DATA> items;
	ListContent(titleFolder, items);
	return items.size() != 0;
}

// 0x0011D64D
// (Change: the saves as the MS dashboard lists them (its TitleCollection's
// ScanSavedGames), the same on the hard disk and the memory units: every
// folder in the game's folder with a name of up to 15 characters is a save,
// named by its SaveMeta.xbx Name (else by the folder's name), newest first.
// The original listed the hard disk's with XFindFirstSaveGame, and on a
// memory unit read each save's name only to drop it, so those games showed
// "0 Saves". The sizes are the MS dashboard's blocks (DirectoryBlocks), on
// the hard disk the game's UDATA and TDATA folders together.)
void SGameEntry::LoadSaves()
{
	FreeSaves();
	UINT savesFound = 0;
	UINT contentFound = 0;
	std::string folder = path;
	StrAddBackslash(folder);
	std::string pattern = folder;
	pattern.append("*");
	WIN32_FIND_DATAA found;
	HANDLE find = FindFirstFileA(pattern.c_str(), &found);
	if (find != INVALID_HANDLE_VALUE)
	{
		do
		{
			if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || found.cFileName[0] == '.' ||
			    strlen(found.cFileName) > 15)
				continue;
			XGAME_FIND_DATA data;
			memset(&data, 0, sizeof(data));
			data.wfd = found;
			std::string name = found.cFileName;
			std::string meta = folder;
			meta.append(found.cFileName);
			meta.append("\\SaveMeta.xbx");
			meta = ReadMetaFile(meta.c_str());
			if (meta.size() != 0)
			{
				// (Up to a NUL: a damaged SaveMeta.xbx can be all zeros,
				// which is no name; then the folder's.)
				std::string value = MetaField(meta, "Name").c_str();
				if (value.size() != 0)
					name = value;
			}
			StrUtf8ToWide(name.c_str(), data.szSaveGameName,
			              (int)(sizeof(data.szSaveGameName) / sizeof(data.szSaveGameName[0])) - 1);
			CGameSaveItem *save = new CGameSaveItem(data, folder.c_str());
			if (save != NULL)
			{
				saves.push_back(save);
				savesFound++;
			}
		} while (FindNextFileA(find, &found));
		FindClose(find);
	}
	if (saves.size() > 1)
		std::sort(saves.begin(), saves.end(), SaveNewer);
	blocks = DirectoryBlocks(path);
	if (!onMemoryUnit)
	{
		// The downloaded content (the same folder under TDATA).
		// (Change: read here, as the MS dashboard reads it. The original
		// mapped the folder as T: and used XFindFirstContent, but RXDK's is
		// an early version that only takes "XXXXXXXX.XXXXXXXX" folders;
		// retail content is in 16-digit ones (offering ids), so a real
		// Xbox's content never showed.)
		std::string content = path;
		StrReplaceAll(content, "UDATA", "TDATA");
		if (DirectoryExists(content.c_str()))
		{
			std::vector<XCONTENT_FIND_DATA> items;
			ListContent(content, items);
			for (size_t i = 0; i < items.size(); i++)
			{
				CGameSaveItem *item = new CGameSaveItem(items[i], content.c_str());
				if (item != NULL)
				{
					item->m_bContent = TRUE;
					saves.push_back(item);
					contentFound++;
				}
			}
			blocks += DirectoryBlocks(content.c_str());
		}
	}
	sizeKB = (float)(UINT)(blocks << 4);
	// (Fix: the counts are kept; the original never set them, so the delete
	// question said "0 Saves".)
	saveCount = savesFound;
	contentCount = contentFound;
	FormatDoubleW(sizeText, 2, TRUE, sizeKB);
	FormatIntW(blocksText, blocks);
	wcscat(sizeText, L" KB");
	wcscat(blocksText, L" Blocks");
	if (!onMemoryUnit)
	{
		swprintf(countText, 44, L"%u Saves, %u Contents", savesFound, contentFound);
	}
	else
	{
		FormatIntW(countText, (int)savesFound);
		wcscat(countText, L" Saves");
	}
}

// 0x0011C792
BOOL SGameEntry::LoadImages()
{
	if (!imagesLoaded)
	{
		if (image == NULL)
		{
			std::string file = path;
			file.append("\\TitleImage.xbx");
			StrReplaceAll(file, "\\\\", "\\");
			if (FileExists(file.c_str()))
				image = g_pImageManager->Load(file.c_str(), 96, 96);
		}
		// A save without an image of its own shows the game's.
		for (std::vector<CGameSaveItem *>::iterator it = saves.begin(); it != saves.end(); ++it)
		{
			CGameSaveItem *save = *it;
			if (save == NULL)
				continue;
			save->LoadImage();
			if (save->m_pImage == NULL && image != NULL)
			{
				image->AddRef();
				save->m_pImage = image;
			}
		}
		imagesLoaded = TRUE;
	}
	return image != NULL;
}

// ---- CGameManager ----------------------------------------------------------

// 0x0011C649
CGameManager::CGameManager()
{
	m_fX = m_fY = m_fWidth = m_fHeight = 0.0f;
	m_pTitleFont = NULL;
	m_pFont = NULL;
	m_pSymbolFont = NULL;
	m_pSound48 = NULL;
	m_pSoundSelect = NULL;
	m_pSoundBack = NULL;
	m_pSoundGame = NULL;
	m_pSoundSlot = NULL;
	m_pDefaultIcon = NULL;
	m_pEnvMap = NULL;
	m_pMessageBox = NULL;
	m_bMessageShown = FALSE;
	m_bLoaded = FALSE;
	m_bOpen = FALSE;
	m_bInSaves = FALSE;
	m_nGame = 0;
	m_nSave = 0;
	m_nSaveColumn = 0;
	m_nSaveRow = 0;
	m_nSaveRows = 0;
	m_pCopyMenu = NULL;
	m_pDownloadMenu = NULL;
	m_pSession = NULL;
	m_bDownloadMode = FALSE;
	m_unknown178 = 0;
	m_bDownloading = FALSE;
	m_unknown174 = 0;
	m_bMenuShown = FALSE;
	m_bDownloadMenuShown = FALSE;
	m_bCopyMenuShown = FALSE;
	m_bDeletePending = FALSE;
	m_bWaitForCopy = FALSE;
	m_pTexture68 = NULL;
	m_fScaleX = 1.0f;
	m_fScaleY = 1.0f;
	if (g_pImageManager == NULL)
		g_pImageManager = new CImageManager;
	m_pSettings = CAppSettings::GetInstance();
	// (Not set by the original.)
	m_pSoundDone = NULL;
	m_bRescanAfterCopy = FALSE;
	m_bLiveCopyPending = FALSE;
	m_bSaveCopyPending = FALSE;
	m_nSaveCopyDestination = 0;
	m_bKeyboardOpen = FALSE;
	m_nLiveCopyDestination = 0;
	m_hRefreshThread = NULL;
	m_bRefreshDone = FALSE;
	m_bRefreshForce = FALSE;
	m_bRefreshRunForced = FALSE;
	m_dwNextRefresh = 0;
	m_dwListSignature = 0;
	m_dwPendingSignature = 0;
	m_pPendingGames = NULL;
	m_nColumns = 4;
	m_unknown1BC = 0;
	memset(m_world, 0, sizeof(m_world));
	memset(m_unknown204, 0, sizeof(m_unknown204));
}

// 0x0011BC38
CGameManager::~CGameManager()
{
	if (m_hRefreshThread != NULL)
	{
		WaitForSingleObject(m_hRefreshThread, INFINITE);
		CloseHandle(m_hRefreshThread);
		m_hRefreshThread = NULL;
	}
	if (m_pPendingGames != NULL)
	{
		for (size_t i = 0; i < m_pPendingGames->size(); i++)
			delete (*m_pPendingGames)[i];
		delete m_pPendingGames;
		m_pPendingGames = NULL;
	}
	m_pFont = NULL;
	m_pSymbolFont = NULL;
	m_pTitleFont = NULL;
	if (m_pSound48 != NULL)
	{
		delete m_pSound48;
		m_pSound48 = NULL;
	}
	if (m_pMessageBox != NULL)
	{
		delete m_pMessageBox;
		m_pMessageBox = NULL;
	}
	if (m_pDefaultIcon != NULL)
	{
		m_pDefaultIcon->Release();
		m_pDefaultIcon = NULL;
	}
	if (m_pEnvMap != NULL)
	{
		m_pEnvMap->Release();
		m_pEnvMap = NULL;
	}
	if (m_pTexture68 != NULL)
	{
		m_pTexture68->Release();
		m_pTexture68 = NULL;
	}
	// (The shared sounds are only forgotten.)
	m_pSoundSelect = NULL;
	m_pSoundBack = NULL;
	m_pSoundGame = NULL;
	m_pSoundSlot = NULL;
	m_pSoundDone = NULL;
	if (m_pCopyMenu != NULL)
	{
		delete m_pCopyMenu;
		m_pCopyMenu = NULL;
	}
	if (m_pDownloadMenu != NULL)
	{
		delete m_pDownloadMenu;
		m_pDownloadMenu = NULL;
	}
	if (m_pSession != NULL)
	{
		delete m_pSession;
		m_pSession = NULL;
	}
	if (m_games.size() != 0)
	{
		for (std::vector<SGameEntry *>::iterator it = m_games.begin(); it != m_games.end(); ++it)
			delete *it;
		m_games.clear();
	}
	if (g_pImageManager != NULL)
	{
		delete g_pImageManager;
		g_pImageManager = NULL;
	}
}

// 0x0011E048
HRESULT CGameManager::Init(CXBFont *font, IDirect3DTexture8 *defaultIcon, IDirect3DTexture8 *envMap)
{
	if (font == NULL)
		return E_FAIL;
	if (m_pFont == NULL)
	{
		m_pSettings = CAppSettings::GetInstance();
		m_pFont = font;
		if (defaultIcon != NULL)
		{
			defaultIcon->AddRef();
			m_pDefaultIcon = defaultIcon;
		}
		if (envMap != NULL)
		{
			envMap->AddRef();
			m_pEnvMap = envMap;
		}
		m_pSoundSelect = g_soundEffects.Find("Select");
		m_pSoundBack = g_soundEffects.Find("Back");
		m_pSoundDone = g_soundEffects.Find("Action Complete");
		g_soundEffects.Load("Game Save Select", m_pSettings->m_audio.m_strSound[SOUND_GAME_SAVE_SELECT].c_str(),
		                    &m_pSoundGame);
		g_soundEffects.Load("Memory Slot", m_pSettings->m_audio.m_strSound[SOUND_MEMORY_SLOT].c_str(), &m_pSoundSlot);
		Reload();
		m_menu.Create(font, L"Select", 0.0f, 0.0f, 0.0f, 0.0f, 10);
		m_menu.AddOption(L"Copy", 0);
		m_menu.AddOption(L"Delete", 0);
		m_menu.AddOption(L"Rename", 0);   // (not in the original: a soundtrack)
		g_fonts.Find("XboxDings", &m_pSymbolFont);
		m_pTitleFont = m_pSettings->m_pDialogFont;
		// A world transform: 45 back, tilted a quarter radian.
		memset(m_world, 0, sizeof(m_world));
		m_world[5] = m_world[10] = m_world[15] = 1.0f;
		BuildWorldMatrix(m_world, 0.0f, 0.0f, 45.0f, 1.0f, 1.0f, 1.0f, 0.25f, 0.0f, 0.0f);
	}
	Show();
	m_bOpen = TRUE;
	return S_OK;
}

// 0x0011BAFA
void CGameManager::Show()
{
	m_bOpen = TRUE;
	m_dwNextRefresh = GetTickCount();   // (not in the original: a look right away)
	if (m_pDownloadMenu != NULL)
		m_pDownloadMenu->Show(0);
	if (m_pSession != NULL)
		m_pSession->Cancel();
	Layout();
	CSound *sounds[4] = {m_pSoundSelect, m_pSoundBack, m_pSoundGame, m_pSoundSlot};
	for (int i = 0; i < 4; i++)
	{
		if (sounds[i] != NULL && sounds[i]->m_pBuffer != NULL)
			sounds[i]->m_pBuffer->SetVolume(m_pSettings->GetSoundVolume());
	}
}

void CGameManager::Layout()
{
	// 480x440 at (80, 20) on 640x480. Quirk: the height scales by the
	// raw factor, the width by the factor clamped to at least 1.
	m_fX = 80.0f;
	m_fWidth = 480.0f;
	m_fY = 20.0f;
	m_fHeight = 440.0f;
	m_fScaleX = 1.0f;
	m_fScaleY = 1.0f;
	ScaleToScreen(&m_fX, &m_fScaleX, &m_fY, &m_fScaleY, TRUE);
	m_fHeight = m_fScaleY * m_fHeight;
	if (m_fScaleX < 1.0f)
		m_fScaleX = 1.0f;
	if (m_fScaleY < 1.0f)
		m_fScaleY = 1.0f;
	m_fWidth = m_fScaleX * m_fWidth;

	// (Change: a picture wider than 4:3 (16:9, the Windows build's window)
	// gives the screen its extra width, the margins as they are, and the
	// save grid as many columns as fit, up to 8. The original's layout kept
	// to the 4:3 middle.)
	int columns = 4;
	float screenX = 0.0f, screenWidth = 0.0f;
	GetScreenOrigin(&screenX, NULL);
	GetScreenSize(&screenWidth, NULL);
	float units = screenWidth / m_fScaleX;   // the picture's width in 640x480 units
	if (units > 640.5f)
	{
		float extra = units - 640.0f;
		m_fX = screenX + m_fScaleX * 80.0f;
		m_fWidth = m_fScaleX * (480.0f + extra);
		columns = 4 + (int)(extra / 72.0f);
		if (columns > 8)
			columns = 8;
	}
	if (columns != m_nColumns)
	{
		// The selection stays on its save.
		m_nColumns = columns;
		m_nSaveColumn = m_nSave % m_nColumns;
		m_nSaveRow = m_nSave / m_nColumns;
		if (m_nGame >= 0 && m_nGame < (int)m_games.size() && m_games[m_nGame] != NULL)
			m_nSaveRows = RowsOf(m_games[m_nGame]->saves.size());
	}
}

// 0x0011C52C
void CGameManager::ShowMessage(const char *text, const wchar_t *title, int buttons)
{
	if (m_pMessageBox == NULL)
	{
		m_pMessageBox = new CMessageBox;
		if (m_pMessageBox != NULL)
		{
			if (FAILED(m_pMessageBox->Create(m_pFont, NULL, 0.0f, 0.0f, 0.0f, 0.0f, 10)))
			{
				delete m_pMessageBox;
				m_pMessageBox = NULL;
			}
			else
			{
				m_pMessageBox->SetButtonText(MSGBOX_OK, GetString(STR_OK));
				m_pMessageBox->SetButtonText(MSGBOX_CANCEL, GetString(STR_CANCEL));
				m_pMessageBox->SetButtonText(MSGBOX_ABORT, GetString(STR_ABORT));
				m_pMessageBox->SetButtonText(MSGBOX_RETRY, GetString(STR_RETRY));
				m_pMessageBox->SetButtonText(MSGBOX_IGNORE, GetString(STR_IGNORE));
				m_pMessageBox->SetButtonText(MSGBOX_YES, GetString(STR_YES));
				m_pMessageBox->SetButtonText(MSGBOX_NO, GetString(STR_NO));
			}
		}
	}
	if (m_pMessageBox != NULL)
	{
		m_pMessageBox->Show(text, title, buttons);
		m_bMessageShown = TRUE;
	}
}

// By name, case-insensitively. 0x00020C2D (Change: each drive's games are
// sorted, as in the MS dashboard. The original sorted only the hard disk's,
// and took any game on a memory unit as "less".)
static bool GameLess(const SGameEntry *a, const SGameEntry *b)
{
	return _wcsicmp(a->name, b->name) < 0;
}

// 0x0011DB91
void CGameManager::ScanGames()
{
	if (m_bLoaded)
		return;
	m_games.clear();
	m_dwListSignature = GamesSignature();
	ListGames(m_games);
	FinishScan();
}

// (Not in the original.) The hard disk's games that have downloaded content
// but no saves (a TDATA folder with content, no UDATA one): the MS
// dashboard lists them too. Named by the TDATA folder's TitleMeta.xbx, else
// by the title id. Games from start on are the drive's listed so far.
static void AddContentOnlyGames(std::vector<SGameEntry *> &games, size_t start)
{
	WIN32_FIND_DATAA found;
	HANDLE find = FindFirstFileA("E:\\TDATA\\*", &found);
	if (find == INVALID_HANDLE_VALUE)
		return;
	do
	{
		if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || strlen(found.cFileName) != 8 ||
		    !IsHexDigits(found.cFileName, 8) || StrCmpNoCase(found.cFileName, "fffe0000") == 0)
			continue;
		BOOL listed = FALSE;
		for (size_t i = start; i < games.size() && !listed; i++)
			listed = games[i] != NULL && StrCmpNoCase(games[i]->titleId, found.cFileName) == 0;
		std::string tdata = std::string("E:\\TDATA\\") + found.cFileName;
		if (listed || !HasContent(tdata))
			continue;
		std::string meta = ReadMetaFile((tdata + "\\TitleMeta.xbx").c_str());
		std::string title;
		if (meta.size() != 0)
			title = MetaField(meta, "TitleName").c_str();
		if (title.size() == 0)
			title = found.cFileName;
		wchar_t name[0x80];
		StrUtf8ToWide(title.c_str(), name, 0x80 - 1);
		std::string folder = std::string("E:\\UDATA\\") + found.cFileName + "\\";
		SGameEntry *game = new SGameEntry(folder.c_str(), name, FALSE, found.cFileName);
		if (game != NULL)
		{
			game->titleNumber = atol(found.cFileName);
			game->LoadSaves();
			games.push_back(game);
		}
	} while (FindNextFileA(find, &found));
	FindClose(find);
}

void CGameManager::ListGames(std::vector<SGameEntry *> &games)
{
	// First E:\UDATA, then the memory units H: to O: (slots 1-8).
	int first = 0;
	int last = 1;
	for (;;)
	{
		for (int slot = first; slot < last; slot++)
		{
			size_t slotStart = games.size();
			BOOL memoryUnit = FALSE;
			char root = 'E';
			WIN32_FIND_DATAA found;
			HANDLE find;
			if (slot == 0)
			{
				find = FindFirstFileA("E:\\UDATA\\*", &found);
			}
			else
			{
				char letter = (char)(slot + 'G');
				SDriveInfo *drive = GetDriveInfo(letter);
				if (drive == NULL || !drive->mounted)
					continue;
				std::string pattern;
				// (Fix: through the letter XAPI mounted the unit as (the
				// slot's letter field: memory unit 1A is F:, for one), not
				// the slot's own H: to O:, which only name the slots. The
				// original listed H: to O: and found nothing on a unit.)
				root = drive->letter;
				StrFormat(pattern, "%c:\\*", root);
				find = FindFirstFileA(pattern.c_str(), &found);
				memoryUnit = TRUE;
			}
			// (Change: M: is left alone. The original unmounted it here and
			// mounted it again after each drive, as LoadSaves borrowed it
			// for XFindFirstSaveGame; but M: is also memory unit slot 3B,
			// and unmounting that slot while it's empty unmounted memory
			// unit 1A (the slot's unit index is still 0), so a unit in 1A
			// was gone before its games were read.)
			if (find != INVALID_HANDLE_VALUE)
			{
				do
				{
					if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
						continue;
					// A game folder: TitleMeta.xbx has "TitleName=...".
					// (Change: as in the MS dashboard, a folder without a
					// readable one is a "Broken Game", so it can still be
					// seen and deleted; the original left it out. The
					// dashboard's own data, fffe0000, isn't a game.)
					if (StrCmpNoCase(found.cFileName, "fffe0000") == 0)
						continue;
					std::string folder = "E:\\UDATA\\";
					if (memoryUnit)
						StrFormat(folder, "%c:\\", root);
					folder.append(found.cFileName);
					folder.append("\\TitleMeta.xbx");
					std::string meta = ReadMetaFile(folder.c_str());
					if (meta.size() != 0)
						meta = MetaField(meta, "TitleName");
					BOOL broken = meta.size() == 0;
					if (broken)
						meta = "Broken Game";
					{
						if (!memoryUnit)
							StrFormat(folder, "E:\\UDATA\\%s\\", found.cFileName);
						else
							StrFormat(folder, "%c:\\%s\\", root, found.cFileName);
						wchar_t title[0x80];
						StrUtf8ToWide(meta.c_str(), title, 0x80 - 1);   // (fix: the size excludes the terminator)
						SGameEntry *game = new SGameEntry(folder.c_str(), title, slot != 0, found.cFileName);
						if (game != NULL)
						{
							game->titleNumber = atol(found.cFileName);
							game->broken = broken;
							game->LoadSaves();
							games.push_back(game);
							Sleep(5);
						}
					}
				} while (FindNextFileA(find, &found));
				CloseHandle(find);
			}
			if (!memoryUnit)
				AddContentOnlyGames(games, slotStart);
			Sleep(5);
			// This drive's games in order of name.
			if (games.size() - slotStart > 1)
				std::sort(games.begin() + slotStart, games.end(), GameLess);
			// (Not in the original.) The hard disk's soundtracks.
			if (!memoryUnit)
				AddSoundtracksRow(games);
			// Then its Xbox Live accounts, as the MS dashboard's row.
			AddLiveAccountsRow(games, memoryUnit, memoryUnit ? GetDriveInfo((char)(slot + 'G')) : NULL);
		}
		if (first != 0)
			break;
		// The hard disk, then the memory units.
		first = 1;
		last = 9;
	}
}

// (The end of ScanGames, split out.)
void CGameManager::FinishScan()
{
	// The first six games' images now (the rest when drawn).
	m_nSaveRows = 0;
	if (m_games.size() != 0)
	{
		Sleep(100);
		int index = 0;
		for (std::vector<SGameEntry *>::iterator it = m_games.begin(); it != m_games.end(); ++it, ++index)
		{
			if (*it == NULL)
				continue;
			(*it)->LoadImages();
			if (index >= 5)
				break;
		}
		if (m_games[0] != NULL)
			m_nSaveRows = RowsOf(m_games[0]->saves.size());
	}
	if (m_nGame > 0 && m_nGame > (int)m_games.size() - 1)
		m_nGame = (int)m_games.size() - 1 < 0 ? 0 : (int)m_games.size() - 1;
	m_bMessageShown = FALSE;
	m_bLoaded = TRUE;
}

// 0x0011DFC4
unsigned __stdcall CGameManager::ScanThread(void *param)
{
	if (param != NULL)
		((CGameManager *)param)->ScanGames();
	return param == NULL;
}

// 0x0011DFDD
void CGameManager::Reload()
{
	m_bLoaded = FALSE;
	// (Fix: the old games are freed; the original leaked them, with their
	// textures, on every rescan. No scan is running: input waits for it.)
	for (std::vector<SGameEntry *>::iterator it = m_games.begin(); it != m_games.end(); ++it)
		delete *it;
	m_games.clear();
	ShowMessage(GetStringA(STR_MSG_GAMESAVES_SEARCH), GetString(STR_INFORMATION), MSGBOX_BUTTONS_OK);
	HANDLE thread = (HANDLE)_beginthreadex(NULL, 0xA0000, ScanThread, this, CREATE_SUSPENDED, NULL);
	if (thread == NULL || thread == INVALID_HANDLE_VALUE)
	{
		ScanGames();
	}
	else
	{
		ResumeThread(thread);
		Sleep(5);
		CloseHandle(thread);
	}
}

// ---- Keeping the list current (not in the original) -----------------------

// One entry's part of a folder's signature (as the file manager's): its
// name, size, time and attributes, summed so the order doesn't matter.
static DWORD EntrySignature(const WIN32_FIND_DATAA &data)
{
	DWORD hash = 2166136261u;
	for (const char *p = data.cFileName; *p != 0; p++)
		hash = (hash ^ (BYTE)*p) * 16777619u;
	DWORD fields[5] = {data.nFileSizeLow, data.nFileSizeHigh, data.ftLastWriteTime.dwLowDateTime,
	                   data.ftLastWriteTime.dwHighDateTime, data.dwFileAttributes};
	for (int i = 0; i < 5; i++)
		hash = (hash ^ fields[i]) * 16777619u;
	return hash | 1;
}

// A folder's entries, and (depth > 1) its folders' too.
static DWORD FolderSignature(const std::string &folder, int depth)
{
	std::string base = folder;
	StrAddBackslash(base);
	WIN32_FIND_DATAA found;
	HANDLE find = FindFirstFileA((base + "*").c_str(), &found);
	if (find == INVALID_HANDLE_VALUE)
		return 0;
	DWORD signature = 0;
	do
	{
		signature += EntrySignature(found);
		if (depth > 1 && (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != '.')
			signature += FolderSignature(base + found.cFileName, depth - 1) * 31u;
	} while (FindNextFileA(find, &found));
	FindClose(find);
	return signature;
}

// What the list is made from: the hard disk's games and their saves (and
// downloaded content), which memory units are in and theirs, and the Xbox
// Live accounts.
DWORD CGameManager::GamesSignature()
{
	DWORD signature = FolderSignature("E:\\UDATA", 2) + FolderSignature("E:\\TDATA", 2) * 7u;
	signature += FolderSignature(SOUNDTRACK_MUSIC_DIR, 1) * 17u;   // (ST.DB, the soundtracks)
	SLiveAccount accounts[LIVE_ACCOUNTS_ON_HARD_DISK];
	memset(accounts, 0, sizeof(accounts));
	int count = ReadHardDiskLiveAccounts(accounts);
	for (int i = 0; i < count; i++)
		signature += (DWORD)(accounts[i].xuid ^ (accounts[i].xuid >> 32)) * 2654435761u + 0x5A5A;
	for (char slot = 'H'; slot <= 'O'; slot++)
	{
		SDriveInfo *drive = GetDriveInfo(slot);
		if (drive == NULL || !drive->mounted)
			continue;
		signature += ((DWORD)slot << 8 | (BYTE)drive->letter) * 2246822519u;
		std::string root;
		StrFormat(root, "%c:\\", drive->letter);
		signature += FolderSignature(root, 2) * 13u;
		SLiveAccount account;
		memset(&account, 0, sizeof(account));
		if (ReadMemoryUnitLiveAccount(drive->port, drive->slot, &account))
			signature += (DWORD)(account.xuid ^ (account.xuid >> 32)) * 3266489917u;
	}
	return signature;
}

unsigned __stdcall CGameManager::RefreshThread(void *param)
{
	CGameManager *self = (CGameManager *)param;
	DWORD signature = GamesSignature();
	if (self->m_bRefreshRunForced || signature != self->m_dwListSignature)
	{
		std::vector<SGameEntry *> *games = new std::vector<SGameEntry *>;
		if (games != NULL)
		{
			self->ListGames(*games);
			self->m_dwPendingSignature = signature;
			self->m_pPendingGames = games;
		}
	}
	self->m_bRefreshDone = TRUE;
	return 0;
}

// A refresh as soon as one can start (after a copy, once it's done).
// m_bRescanAfterCopy stays set until it's in (the test script waits on it).
void CGameManager::RequestRefresh()
{
	m_bRefreshForce = TRUE;
	m_bRescanAfterCopy = TRUE;
	m_dwNextRefresh = GetTickCount();
}

void CGameManager::UpdateRefresh()
{
	DWORD now = GetTickCount();
	if (m_hRefreshThread != NULL)
	{
		if (!m_bRefreshDone)
			return;
		CloseHandle(m_hRefreshThread);
		m_hRefreshThread = NULL;
		m_dwNextRefresh = now + 2000;
		if (m_pPendingGames == NULL && m_bRefreshRunForced && !m_bRefreshForce)
			m_bRescanAfterCopy = FALSE;
	}
	if (m_pPendingGames != NULL)
	{
		// Not while a menu or a question is about the list as it is.
		if (m_bMessageShown || m_bMenuShown || m_bCopyMenuShown || m_bDeletePending || m_bLiveCopyPending ||
		    m_bSaveCopyPending || m_bKeyboardOpen)
			return;
		ApplyRefresh();
		if (m_bRefreshRunForced && !m_bRefreshForce)
			m_bRescanAfterCopy = FALSE;
		return;
	}
	if (!m_bOpen || (LONG)(now - m_dwNextRefresh) < 0)
		return;
	if (g_bFileOperationQueued || g_bFileOperationActive)
	{
		m_dwNextRefresh = now + 500;
		return;
	}
	m_bRefreshRunForced = m_bRefreshForce;
	m_bRefreshForce = FALSE;
	m_bRefreshDone = FALSE;
	m_hRefreshThread = (HANDLE)_beginthreadex(NULL, 0xA0000, RefreshThread, this, CREATE_SUSPENDED, NULL);
	if (m_hRefreshThread == NULL || m_hRefreshThread == INVALID_HANDLE_VALUE)
	{
		m_hRefreshThread = NULL;
		m_dwNextRefresh = now + 2000;
		return;
	}
	SetThreadPriority(m_hRefreshThread, -1);   // (below normal)
	ResumeThread(m_hRefreshThread);
}

// The new list in, with the selection where it was: the same game (by its
// title id and drive; the same drive's accounts), the same save (by its
// folder) or account (by its id). A game that's gone leaves the selection
// at its place in the list, not at the top.
void CGameManager::ApplyRefresh()
{
	std::string titleId, savePath;
	BOOL onUnit = FALSE, accounts = FALSE, inSaves = m_bInSaves;
	char letter = 0;
	ULONGLONG xuid = 0;
	if (m_nGame >= 0 && m_nGame < (int)m_games.size() && m_games[m_nGame] != NULL)
	{
		SGameEntry *game = m_games[m_nGame];
		titleId = game->titleId;
		onUnit = game->onMemoryUnit;
		accounts = game->liveAccounts;
		letter = game->driveLetter;
		if (m_bInSaves && m_nSave >= 0 && m_nSave < (int)game->saves.size() && game->saves[m_nSave] != NULL)
		{
			CGameSaveItem *item = game->saves[m_nSave];
			savePath = item->m_pszPath;
			if (item->m_pAccount != NULL)
				xuid = item->m_pAccount->xuid;
		}
	}
	for (size_t i = 0; i < m_games.size(); i++)
		delete m_games[i];
	m_games = *m_pPendingGames;
	delete m_pPendingGames;
	m_pPendingGames = NULL;
	m_dwListSignature = m_dwPendingSignature;

	int found = -1;
	for (size_t i = 0; i < m_games.size() && found < 0; i++)
	{
		SGameEntry *game = m_games[i];
		if (game != NULL && game->liveAccounts == accounts && game->onMemoryUnit == onUnit &&
		    game->driveLetter == letter && (accounts || StrCmpNoCase(std::string(game->titleId), titleId.c_str()) == 0))
			found = (int)i;
	}
	m_bInSaves = FALSE;
	if (found < 0)
	{
		if (m_nGame > (int)m_games.size() - 1)
			m_nGame = (int)m_games.size() - 1;
		if (m_nGame < 0)
			m_nGame = 0;
		m_nSave = 0;
	}
	else
	{
		m_nGame = found;
		SGameEntry *game = m_games[found];
		int save = -1;
		for (size_t i = 0; inSaves && i < game->saves.size() && save < 0; i++)
		{
			CGameSaveItem *item = game->saves[i];
			if (item == NULL)
				continue;
			if (item->m_pAccount != NULL ? item->m_pAccount->xuid == xuid
			                             : StrCmpNoCase(std::string(item->m_pszPath), savePath.c_str()) == 0)
				save = (int)i;
		}
		if (inSaves && save < 0 && game->saves.size() != 0)
			save = m_nSave < (int)game->saves.size() ? m_nSave : (int)game->saves.size() - 1;   // (its place)
		if (save >= 0)
		{
			m_bInSaves = TRUE;
			m_nSave = save;
		}
		else
		{
			m_nSave = 0;
		}
	}
	SGameEntry *game = m_games.size() != 0 ? m_games[m_nGame] : NULL;
	m_nSaveRows = game != NULL ? RowsOf(game->saves.size()) : 0;
	m_nSaveColumn = m_nSave % m_nColumns;
	m_nSaveRow = m_nSave / m_nColumns;
}

// (inlined)
void CGameManager::OpenMenu()
{
	// Copy only works on a save; Rename (not in the original) on a
	// soundtrack.
	SGameEntry *game = m_games.size() != 0 ? m_games[m_nGame] : NULL;
	BOOL soundtracks = game != NULL && game->soundtracks;
	m_menu.SetOptionEnabled(0, m_bInSaves && !soundtracks);
	m_menu.SetOptionEnabled(2, m_bInSaves && soundtracks);
	m_menu.Show(0);
	m_bMenuShown = TRUE;
}

// (inlined)
void CGameManager::OpenCopyMenu(SGameEntry *game)
{
	if (m_pCopyMenu == NULL)
	{
		m_pCopyMenu = new COptionMenu;
		if (m_pCopyMenu == NULL)
			return;
		m_pCopyMenu->Create(m_pFont, L"Copy To", 0.0f, 0.0f, 0.0f, 0.0f, 10);
		m_pCopyMenu->AddOption(L"Xbox Hard Disk", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-1A", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-1B", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-2A", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-2B", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-3A", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-3B", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-4A", 0);
		m_pCopyMenu->AddOption(L"Memory Unit-4B", 0);
	}
	if (m_pCopyMenu == NULL)
		return;
	m_menu.m_bCancelled = FALSE;
	m_menu.m_bChosen = FALSE;
	m_bMenuShown = TRUE;
	// The hard disk only from a memory unit; the memory units present,
	// but not the one the game is on.
	// (Change, as the MS dashboard: each destination with its free blocks,
	// and one the save doesn't fit greyed out.)
	static const wchar_t *const names[9] = {L"Xbox Hard Disk", L"Memory Unit-1A", L"Memory Unit-1B",
	                                        L"Memory Unit-2A", L"Memory Unit-2B", L"Memory Unit-3A",
	                                        L"Memory Unit-3B", L"Memory Unit-4A", L"Memory Unit-4B"};
	CGameSaveItem *save = m_bInSaves && m_nSave < (int)game->saves.size() ? game->saves[m_nSave] : NULL;
	int destinations = 0;
	int present = 0;   // (the drives there, whether the save fits or not)
	for (int slot = 0; slot < 9; slot++)
	{
		SDriveInfo *drive = NULL;
		std::string gameFolder;
		BOOL usable = slot == 0 ? game->onMemoryUnit : TRUE;
		if (usable)
			usable = CopyDestination(game, slot, &drive, gameFolder) && drive->letter != game->path[0];
		std::wstring text = names[slot];
		if (usable)
		{
			GetDiskSpace(drive->letter, drive, 1);
			ULONGLONG freeBlocks = drive->freeBytes / 0x4000;
			wchar_t count[48];
			if (freeBlocks > 50000)
				wcscpy(count, L" (50,000+ blocks free)");   // (as the MS dashboard)
			else
			{
				wchar_t number[24];
				FormatIntW(number, (int)freeBlocks);
				swprintf(count, 48, L" (%ls %ls free)", number, freeBlocks == 1 ? L"block" : L"blocks");
			}
			text += count;
			present++;
			if (save != NULL && !game->liveAccounts && CopyBlocksNeeded(game, save, gameFolder) > freeBlocks)
				usable = FALSE;   // (too small)
		}
		if (slot < (int)m_pCopyMenu->m_options.size())
			m_pCopyMenu->m_options[slot].text = text;
		if (usable)
			destinations++;
		m_pCopyMenu->SetOptionEnabled(slot, usable);
	}
	m_pCopyMenu->Relayout();   // (the texts' widths)
	if (present == 0)
	{
		ShowMessage(GetStringA(STR_MSG_GAMESAVES_INSERT_MU), GetString(STR_INFORMATION), MSGBOX_BUTTONS_OK);
		return;
	}
	if (destinations == 0)
	{
		ShowMessage(GetStringA(STR_MSG_GAMESSAVES_BAD_DEST), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
		return;
	}
	m_pCopyMenu->Show(0);
	m_bCopyMenuShown = TRUE;
	PlaySound(m_pSoundSelect);
}

// (Not in the original; the MS dashboard's CanCopy.) A save can be copied
// when its SaveMeta.xbx has a Name and doesn't say NoCopy (other than 0),
// and its game isn't a "Broken Game".
static BOOL SaveCanBeCopied(const SGameEntry *game, const CGameSaveItem *save)
{
	if (game->broken || save->m_bContent)
		return FALSE;
	std::string meta = save->m_pszPath;
	StrAddBackslash(meta);
	meta.append("SaveMeta.xbx");
	meta = ReadMetaFile(meta.c_str());
	std::string value;
	if (!MetaFind(meta, "Name", value))
		return FALSE;
	if (!MetaFind(meta, "NoCopy", value))
		return TRUE;
	return atol(value.c_str()) == 0;
}

// The game folder's own files a copy brings along, if the destination
// lacks them (the MS dashboard's).
static const char *const s_gameFiles[] = {"TitleMeta.xbx", "TitleImage.xbx", "SaveImage.xbx"};

// (inlined) destination 0: the hard disk, 1-8: the memory units H: to O:.
// (Change, as the MS dashboard's StartSavedGameCopy: the space needed is the
// save's blocks plus those of the game's files the destination lacks, and
// only those files are copied. The original wanted a memory unit to have
// over a megabyte free, compared the save's size in KB with the free
// bytes, and copied every file of the game's folder.)
BOOL CGameManager::CopyDestination(const SGameEntry *game, int destination, SDriveInfo **drive,
                                   std::string &gameFolder)
{
	*drive = NULL;
	if (destination == 0)
	{
		*drive = GetDriveInfo('E');
		StrFormat(gameFolder, "E:\\UDATA\\%s\\", game->titleId);
	}
	else
	{
		SDriveInfo *unit = GetDriveInfo((char)(destination + 'G'));
		if (unit == NULL || !unit->mounted)
			return FALSE;
		*drive = unit;
		StrFormat(gameFolder, "%c:\\%s\\", unit->letter, game->titleId);
	}
	return *drive != NULL;
}

DWORD CGameManager::CopyBlocksNeeded(const SGameEntry *game, const CGameSaveItem *save, const std::string &gameFolder)
{
	DWORD blocks = DirectoryBlocks(save->m_pszPath);
	if (!DirectoryExists(gameFolder.c_str()))
		blocks++;
	for (size_t i = 0; i < sizeof(s_gameFiles) / sizeof(s_gameFiles[0]); i++)
	{
		std::string from = std::string(game->path) + s_gameFiles[i];
		std::string to = gameFolder + s_gameFiles[i];
		WIN32_FIND_DATAA found;
		HANDLE find = FindFirstFileA(from.c_str(), &found);
		if (find == INVALID_HANDLE_VALUE)
			continue;
		FindClose(find);
		if (!FileExists(to.c_str()))
			blocks += (found.nFileSizeLow + 0x3FFF) / 0x4000;
	}
	// A save of the same folder there is replaced: its blocks come back.
	std::string target = gameFolder + StrFromWide(save->m_szFolder);
	if (DirectoryExists(target.c_str()))
	{
		DWORD old = DirectoryBlocks(target.c_str());
		blocks = blocks > old ? blocks - old : 0;
	}
	return blocks;
}

void CGameManager::CopySave(SGameEntry *game, CGameSaveItem *save, int destination, BOOL overwrite)
{
	if (game->liveAccounts)
	{
		CopyLiveAccount(game, save, destination, FALSE);
		return;
	}
	if (!SaveCanBeCopied(game, save))
	{
		ShowMessage("This saved game can't be copied.", GetString(STR_INFORMATION), MSGBOX_BUTTONS_OK);
		return;
	}
	std::string gameFolder;   // the game's folder on the destination
	std::string target;       // the save's folder there
	SDriveInfo *drive;
	if (!CopyDestination(game, destination, &drive, gameFolder))
	{
		if (destination != 0)
			ShowMessage(GetStringA(STR_MSG_GAMESAVES_NO_DEST), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
		return;
	}
	PlaySound(m_pSoundSelect);
	target = gameFolder;
	target.append(StrFromWide(save->m_szFolder));

	// (Change, as the MS dashboard: a save of the same folder there is
	// replaced only after a Yes. The original copied over it, mixing the
	// two saves' files.)
	if (DirectoryExists(target.c_str()) && !overwrite)
	{
		ShowMessage("A saved game of the same name is already there. Replace it?", GetString(STR_CONFIRM),
		            MSGBOX_BUTTONS_YESNO);
		if (m_pMessageBox != NULL)
			m_pMessageBox->SetSelection(1);
		m_bSaveCopyPending = TRUE;
		m_nSaveCopyDestination = destination;
		return;
	}

	// The blocks needed.
	DWORD blocks = CopyBlocksNeeded(game, save, gameFolder);
	GetDiskSpace(drive->letter, drive, 1);
	if ((ULONGLONG)blocks * 0x4000 > drive->freeBytes)
	{
		ShowMessage(GetStringA(STR_MSG_GAMESSAVES_BAD_DEST), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
		return;
	}
	if (DirectoryExists(target.c_str()) && !DeleteAndWait(target.c_str()))
	{
		std::string text;
		StrFormat(text, GetStringA(STR_MSG_GAMESAVES_DELETE_ERROR), StrFromWide(save->m_pszTitle).c_str(),
		          g_dwOperationError);
		ShowMessage(text.c_str(), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
		return;
	}

	CreateDirectoryTree(gameFolder.c_str());
	for (size_t i = 0; i < sizeof(s_gameFiles) / sizeof(s_gameFiles[0]); i++)
	{
		std::string from = std::string(game->path) + s_gameFiles[i];
		std::string to = gameFolder + s_gameFiles[i];
		if (FileExists(from.c_str()))
			CopyFileA(from.c_str(), to.c_str(), TRUE);   // (not over the destination's own)
	}
	CopyFiles(save->m_pszPath, target.c_str());
	// The list is read again once it's done (UpdateRefresh).
	RequestRefresh();
}

// (inlined)
void CGameManager::AskDelete(SGameEntry *game)
{
	std::string text;
	if (game->soundtracks)
	{
		// (Not in the original.) A soundtrack, or all of them.
		if (m_bInSaves && m_nSave < (int)game->saves.size())
			StrFormat(text, "Delete the soundtrack %s? Its songs are deleted too.",
			          StrFromWide(game->saves[m_nSave]->m_pszTitle).c_str());
		else
			StrFormat(text, "Delete all %u soundtracks and their songs?", (unsigned)game->saves.size());
	}
	else if (game->liveAccounts)
	{
		// (Not in the original.) An account, or the drive's whole row.
		std::string where = game->onMemoryUnit ? "this memory unit" : "the Xbox hard disk";
		if (m_bInSaves && m_nSave < (int)game->saves.size())
			StrFormat(text, "Delete the Xbox Live account %s from %s?",
			          StrFromWide(game->saves[m_nSave]->m_pszTitle).c_str(), where.c_str());
		else
			StrFormat(text, "Delete all %u Xbox Live accounts on %s?", (unsigned)game->saves.size(), where.c_str());
	}
	else if (!m_bInSaves)
	{
		// Quirk: the save and content counts are never filled in (0).
		std::string name = StrFromWide(game->name);
		StrFormat(text, GetStringA(STR_MSG_GAMESAVES_DELETE), name.c_str(), game->blocks, game->saveCount,
		          game->contentCount);
	}
	else
	{
		CGameSaveItem *save = game->saves[m_nSave];
		if (save != NULL)
		{
			std::string name = StrFromWide(save->m_pszTitle);
			StrFormat(text, GetStringA(STR_MSG_GAMESAVES_DELETE_ITEM), name.c_str(), save->m_dwBlocks);
		}
	}
	if (text.size() != 0)
	{
		ShowMessage(text.c_str(), GetString(STR_CONFIRM), MSGBOX_BUTTONS_YESNO);
		if (m_pMessageBox != NULL)
			m_pMessageBox->SetSelection(1);
		m_bDeletePending = TRUE;
	}
	PlaySound(m_pSoundSelect);
}

// ---- Xbox Live accounts (not in the original) --------------------------------
//
// As the MS dashboard's memory screen: each drive with Xbox Live accounts
// has a row of them after its games (LiveAccounts.cpp reads and writes
// them). An account can be copied to the hard disk, which holds up to 8;
// the same account there is replaced after a Yes. One account, or the hard
// disk's whole row, can be deleted.
//
// Not to a memory unit, nor deleted from one: writing a unit's account
// (WriteMemoryUnitLiveAccount) overwrote the unit's first sector with
// garbage in xemu, which destroyed its file system; until that's
// understood on a real Xbox, units are only read.
static const char s_szNoUnitWrite[] =
    "Xbox Live accounts can't be written to memory units yet: it can damage the memory unit.";

void CGameManager::AddLiveAccountsRow(std::vector<SGameEntry *> &games, BOOL memoryUnit, SDriveInfo *drive)
{
	SLiveAccount accounts[LIVE_ACCOUNTS_ON_HARD_DISK];
	memset(accounts, 0, sizeof(accounts));
	int count = 0;
	if (!memoryUnit)
	{
		count = ReadHardDiskLiveAccounts(accounts);
	}
	else if (drive != NULL && drive->mounted)
	{
		count = ReadMemoryUnitLiveAccount(drive->port, drive->slot, &accounts[0]) ? 1 : 0;
	}
	if (count <= 0)
		return;
	std::string root;
	StrFormat(root, "%c:\\", memoryUnit ? drive->letter : 'E');
	SGameEntry *row = new SGameEntry(root.c_str(), L"Xbox Live Accounts", memoryUnit, "");
	if (row == NULL)
		return;
	row->liveAccounts = TRUE;
	if (memoryUnit)
	{
		row->muPort = drive->port;
		row->muSlot = drive->slot;
	}
	for (int i = 0; i < count; i++)
	{
		CGameSaveItem *item = new CGameSaveItem(accounts[i]);
		if (item != NULL)
			row->saves.push_back(item);
	}
	// The MS dashboard's account picture, for the row and each account
	// (else the default one). (Under the Direct3D lock: this can run on the
	// refresh thread.)
	if (g_pDashLiveAccount != NULL)
	{
		CD3DLock d3dLock;
		g_pDashLiveAccount->AddRef();
		row->image = g_pDashLiveAccount;
		for (size_t i = 0; i < row->saves.size(); i++)
		{
			g_pDashLiveAccount->AddRef();
			row->saves[i]->m_pImage = g_pDashLiveAccount;
		}
	}
	row->saveCount = (UINT)row->saves.size();
	swprintf(row->countText, 44, row->saves.size() == 1 ? L"%u Account" : L"%u Accounts", (unsigned)row->saves.size());
	wcscpy(row->folderName, L"Xbox Live");
	row->imagesLoaded = TRUE;   // (the default picture)
	games.push_back(row);
}

void CGameManager::CopyLiveAccount(SGameEntry *game, CGameSaveItem *item, int destination, BOOL overwrite)
{
	(void)game;
	if (item == NULL || item->m_pAccount == NULL)
		return;
	const SLiveAccount &account = *item->m_pAccount;
	HRESULT hr;
	if (destination == 0)
	{
		SLiveAccount existing[LIVE_ACCOUNTS_ON_HARD_DISK];
		memset(existing, 0, sizeof(existing));
		int count = ReadHardDiskLiveAccounts(existing);
		BOOL same = FALSE;
		for (int i = 0; i < count; i++)
			same |= existing[i].xuid == account.xuid;
		if (!same && count >= LIVE_ACCOUNTS_ON_HARD_DISK)
		{
			ShowMessage("The Xbox hard disk already holds 8 Xbox Live accounts. Delete one before copying another.",
			            GetString(STR_INFORMATION), MSGBOX_BUTTONS_OK);
			return;
		}
		if (same && !overwrite)
		{
			ShowMessage("This Xbox Live account is already on the Xbox hard disk. Replace it?", GetString(STR_CONFIRM),
			            MSGBOX_BUTTONS_YESNO);
			if (m_pMessageBox != NULL)
				m_pMessageBox->SetSelection(1);
			m_bLiveCopyPending = TRUE;
			m_nLiveCopyDestination = destination;
			return;
		}
		hr = WriteHardDiskLiveAccount(&account);
	}
	else if (!LIVE_ACCOUNTS_ON_UNITS)
	{
		ShowMessage(s_szNoUnitWrite, GetString(STR_INFORMATION), MSGBOX_BUTTONS_OK);
		return;
	}
	else
	{
		SDriveInfo *drive = GetDriveInfo((char)(destination + 'G'));
		if (drive == NULL || !drive->mounted)
		{
			ShowMessage(GetStringA(STR_MSG_GAMESAVES_NO_DEST), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
			return;
		}
		SLiveAccount there;
		memset(&there, 0, sizeof(there));
		if (!overwrite && ReadMemoryUnitLiveAccount(drive->port, drive->slot, &there))
		{
			ShowMessage(there.xuid == account.xuid
			                ? "This Xbox Live account is already on the memory unit. Replace it?"
			                : "The memory unit already holds an Xbox Live account, which this one would replace. Go on?",
			            GetString(STR_CONFIRM), MSGBOX_BUTTONS_YESNO);
			if (m_pMessageBox != NULL)
				m_pMessageBox->SetSelection(1);
			m_bLiveCopyPending = TRUE;
			m_nLiveCopyDestination = destination;
			return;
		}
		hr = WriteMemoryUnitLiveAccount(drive->letter, &account);
	}
	PlaySound(m_pSoundSelect);
	if (FAILED(hr))
	{
		std::string text;
		StrFormat(text, "The Xbox Live account couldn't be copied (0x%08lx).", (unsigned long)hr);
		ShowMessage(text.c_str(), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
		return;
	}
	RequestRefresh();   // (the destination's row)
}

void CGameManager::DeleteLiveAccounts(SGameEntry *game)
{
	if (game->onMemoryUnit && !LIVE_ACCOUNTS_ON_UNITS)
	{
		ShowMessage(s_szNoUnitWrite, GetString(STR_INFORMATION), MSGBOX_BUTTONS_OK);
		return;
	}
	HRESULT hr = S_OK;
	for (size_t i = 0; i < game->saves.size(); i++)
	{
		if (m_bInSaves && (int)i != m_nSave)
			continue;
		CGameSaveItem *item = game->saves[i];
		if (item == NULL || item->m_pAccount == NULL)
			continue;
		HRESULT result = game->onMemoryUnit ? WriteMemoryUnitLiveAccount(game->driveLetter, NULL)
		                                 : DeleteHardDiskLiveAccount(item->m_pAccount);
		if (FAILED(result))
			hr = result;
	}
	PlaySound(m_pSoundSelect);
	m_bInSaves = FALSE;
	m_nSave = 0;
	if (FAILED(hr))
	{
		std::string text;
		StrFormat(text, "The Xbox Live account couldn't be deleted (0x%08lx).", (unsigned long)hr);
		ShowMessage(text.c_str(), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
		return;
	}
	RequestRefresh();
}

// ---- Soundtracks (not in the original) ---------------------------------------
//
// The hard disk's soundtracks (the MS dashboard's music collection, ST.DB)
// as a row after its games: each soundtrack with its songs, length and
// blocks. One, or the whole row, can be deleted, and one renamed; they
// can't be copied (soundtracks live only on the hard disk). The edits are
// the music player's (SoundtrackDB.cpp).
void CGameManager::AddSoundtracksRow(std::vector<SGameEntry *> &games)
{
	XSOUNDTRACK_DATA data;
	memset(&data, 0, sizeof(data));
	HANDLE find = XFindFirstSoundtrack(&data);
	if (find == INVALID_HANDLE_VALUE)
		return;
	SGameEntry *row = new SGameEntry(SOUNDTRACK_MUSIC_DIR, L"Soundtracks", FALSE, "");
	if (row == NULL)
	{
		XFindClose(find);
		return;
	}
	row->soundtracks = TRUE;
	do
	{
		CGameSaveItem *item = new CGameSaveItem(data);
		if (item != NULL)
			row->saves.push_back(item);
	} while (XFindNextSoundtrack(find, &data));
	XFindClose(find);
	if (row->saves.size() == 0)
	{
		delete row;
		return;
	}
	row->blocks = 0;
	for (size_t i = 0; i < row->saves.size(); i++)
		row->blocks += row->saves[i]->m_dwBlocks;
	row->sizeKB = (float)(UINT)(row->blocks << 4);
	FormatDoubleW(row->sizeText, 2, TRUE, row->sizeKB);
	FormatIntW(row->blocksText, (int)row->blocks);
	wcscat(row->sizeText, L" KB");
	wcscat(row->blocksText, L" Blocks");
	row->saveCount = (UINT)row->saves.size();
	swprintf(row->countText, 44, row->saves.size() == 1 ? L"%u Soundtrack" : L"%u Soundtracks",
	         (unsigned)row->saves.size());
	wcscpy(row->folderName, L"Music");
	row->imagesLoaded = TRUE;   // (the default picture)
	games.push_back(row);
}

// (A soundtrack being played is stopped first: its song file is open.)
static void StopSoundtrack(DWORD soundtrackId)
{
	if (g_pMusicManager != NULL && g_pMusicManager->m_pSoundtrack != NULL &&
	    !g_pMusicManager->m_pSoundtrack->isFolder && g_pMusicManager->m_pSoundtrack->soundtrackId == soundtrackId &&
	    g_pMusicManager->IsPlaying())
		g_pMusicManager->Stop();
}

void CGameManager::DeleteSoundtracks(SGameEntry *game)
{
	BOOL ok = OpenSoundtrackDB();
	DWORD error = ok ? 0 : GetLastError();
	for (size_t i = 0; ok && i < game->saves.size(); i++)
	{
		if (m_bInSaves && (int)i != m_nSave)
			continue;
		CGameSaveItem *item = game->saves[i];
		if (item == NULL || !item->m_bSoundtrack)
			continue;
		StopSoundtrack(item->m_dwSoundtrack);
		if (!DeleteSoundtrack(item->m_dwSoundtrack))
		{
			error = GetLastError();
			ok = FALSE;
		}
	}
	CloseSoundtrackDB();
	PlaySound(m_pSoundSelect);
	m_bInSaves = FALSE;
	m_nSave = 0;
	if (!ok)
	{
		std::string text;
		StrFormat(text, "The soundtrack couldn't be deleted (error %lu).", (unsigned long)error);
		ShowMessage(text.c_str(), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
	}
	RequestRefresh();
}

void CGameManager::AskRenameSoundtrack(SGameEntry *game)
{
	if (!game->soundtracks || !m_bInSaves || m_nSave >= (int)game->saves.size())
		return;
	CGameSaveItem *item = game->saves[m_nSave];
	// The name without the quotes around it.
	std::wstring name = item->m_pszTitle;
	if (name.size() >= 2 && name[0] == L'"' && name[name.size() - 1] == L'"')
		name = name.substr(1, name.size() - 2);
	OpenTrackKeyboard(L"Rename Soundtrack", name.c_str(), FALSE, SOUNDTRACK_NAME_LENGTH - 1, 0, &m_bKeyboardOpen);
	PlaySound(m_pSoundSelect);
}

void CGameManager::RenameSelectedSoundtrack(const wchar_t *name)
{
	SGameEntry *game = m_games.size() != 0 ? m_games[m_nGame] : NULL;
	if (game == NULL || !game->soundtracks || !m_bInSaves || m_nSave >= (int)game->saves.size() || name == NULL ||
	    name[0] == 0)
		return;
	CGameSaveItem *item = game->saves[m_nSave];
	BOOL ok = OpenSoundtrackDB() && RenameSoundtrack(item->m_dwSoundtrack, name);
	DWORD error = ok ? 0 : GetLastError();
	CloseSoundtrackDB();
	PlaySound(m_pSoundSelect);
	if (!ok)
	{
		std::string text;
		StrFormat(text, "The soundtrack couldn't be renamed (error %lu).", (unsigned long)error);
		ShowMessage(text.c_str(), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
	}
	RequestRefresh();
}

BOOL CGameManager::DeleteAndWait(const char *path)
{
	g_bOperationFailed = FALSE;
	DeleteFolder(path);
	while (g_bFileOperationQueued)
		Sleep(10);
	return !g_bOperationFailed;
}

// (inlined) after a Yes to the delete question.
// (Change, as the MS dashboard's DeleteThread: a save is its folder; a whole
// game is its UDATA folder and, on the hard disk, its TDATA folder, and the
// publisher's shared TDATA folder (the title id's first four digits and
// ffff) once no other game of that publisher is left. (Its cache partition,
// which the MS dashboard also clears, isn't: the libraries have no call for
// it.) The original only deleted the UDATA folder, after an XDeleteSaveGame
// for each save that always failed (it was given the save's name in
// quotes), with the game's folder mapped as M:, which is memory unit slot
// 3B, so that unmounted memory unit 1A.)
void CGameManager::DeleteSelected()
{
	SGameEntry *game = m_games[m_nGame];
	if (game == NULL)
	{
		PlaySound(m_pSoundSelect);
		return;
	}
	if (game->liveAccounts)
	{
		DeleteLiveAccounts(game);
		return;
	}
	if (game->soundtracks)
	{
		DeleteSoundtracks(game);
		return;
	}
	std::string text;
	std::string name;
	BOOL ok = TRUE;
	if (!m_bInSaves)
	{
		name = StrFromWide(game->name);
		ok = DeleteAndWait(game->path);
		if (ok && !game->onMemoryUnit)
		{
			std::string content;
			StrFormat(content, "E:\\TDATA\\%s", game->titleId);
			if (DirectoryExists(content.c_str()))
				DeleteAndWait(content.c_str());
			// The publisher's shared folder, with its last game.
			std::string publisher = StrLeft(std::string(game->titleId), 4);
			BOOL others = FALSE;
			for (size_t i = 0; i < m_games.size(); i++)
			{
				SGameEntry *other = m_games[i];
				if (other != game && !other->onMemoryUnit &&
				    StrCmpNoCase(StrLeft(std::string(other->titleId), 4), publisher.c_str()) == 0)
					others = TRUE;
			}
			std::string shared;
			StrFormat(shared, "E:\\TDATA\\%sffff", publisher.c_str());
			if (!others && publisher.size() == 4 && DirectoryExists(shared.c_str()))
				DeleteAndWait(shared.c_str());
		}
	}
	else
	{
		CGameSaveItem *save = game->saves[m_nSave];
		if (save != NULL)
		{
			name = StrFromWide(save->m_pszTitle);
			ok = DeleteAndWait(save->m_pszPath);
		}
	}
	if (!ok)
	{
		StrFormat(text, GetStringA(STR_MSG_GAMESAVES_DELETE_ERROR), name.c_str(), g_dwOperationError);
		ShowMessage(text.c_str(), GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
	}
	else
	{
		StrFormat(text, GetStringA(STR_MSG_GAMESAVES_DELETE_SUCCESS), name.c_str());
		ShowMessage(text.c_str(), GetString(STR_SUCCESS), MSGBOX_BUTTONS_OK);
		if (m_bInSaves)
		{
			// (Change: the game is read again, so its counts and blocks are
			// up to date, as the MS dashboard counts them again. The
			// original only took the save out of the list.)
			game->LoadSaves();
			game->imagesLoaded = FALSE;
			game->LoadImages();
			if (game->saves.size() == 0)
			{
				m_nSave = 0;
				m_bInSaves = FALSE;
			}
			else if (m_nSave > (int)game->saves.size() - 1)
			{
				m_nSave = (int)game->saves.size() - 1;
			}
			m_nSaveColumn = m_nSave % m_nColumns;
			m_nSaveRow = m_nSave / m_nColumns;
		}
		else
		{
			// (Fix: the game is freed; the original leaked it.)
			delete game;
			m_games.erase(m_games.begin() + m_nGame);
			if (m_games.size() == 0)
				m_nGame = 0;
			else if (m_nGame >= (int)m_games.size() - 1)
				m_nGame = (int)m_games.size() - 1;
		}
		// (Fix: with the last game deleted there's none to read; the
		// original read past the empty list.)
		m_nSaveRows = m_games.size() != 0 ? RowsOf(m_games[m_nGame]->saves.size()) : 0;
		if (m_nSaveRow > m_nSaveRows)
			m_nSaveRow = m_nSaveRows;
		RequestRefresh();   // (the rest, as the files are now)
	}
	PlaySound(m_pSoundSelect);
}

// 0x0011E249
HRESULT CGameManager::ProcessInput(int *action, SGamepadState **pad)
{
	if (!m_bLoaded)
	{
		m_bWaitForCopy = TRUE;
		return S_OK;
	}
	// (Not in the original.) The list kept current (after a copy too).
	UpdateRefresh();
	if (m_bKeyboardOpen)
	{
		// (Not in the original.) A soundtrack's new name.
		g_virtualKeyboard.ProcessInput(action);
		if (!g_virtualKeyboard.IsDone())
			return S_OK;
		m_bKeyboardOpen = FALSE;
		if (!g_virtualKeyboard.m_bCancelled)
			RenameSelectedSoundtrack(g_virtualKeyboard.GetText());
		else
			PlaySound(m_pSoundBack);
		return S_OK;
	}
	if (m_bMessageShown)
	{
		m_pMessageBox->ProcessInput(action);
		if (m_pMessageBox->IsOpen())
			return S_OK;
		m_bMessageShown = FALSE;
		if (m_pMessageBox->GetResult() != MSGBOX_YES)
		{
			m_bDeletePending = FALSE;
			m_bLiveCopyPending = FALSE;
			m_bSaveCopyPending = FALSE;
			return S_OK;
		}
		if (m_bSaveCopyPending)
		{
			// (Not in the original.) Yes to replacing a save.
			m_bSaveCopyPending = FALSE;
			SGameEntry *game = m_games[m_nGame];
			if (game != NULL && m_bInSaves && m_nSave < (int)game->saves.size())
				CopySave(game, game->saves[m_nSave], m_nSaveCopyDestination, TRUE);
			return S_OK;
		}
		if (m_bLiveCopyPending)
		{
			// (Not in the original.) Yes to replacing an Xbox Live account.
			m_bLiveCopyPending = FALSE;
			SGameEntry *game = m_games[m_nGame];
			if (game != NULL && m_bInSaves && m_nSave < (int)game->saves.size())
				CopyLiveAccount(game, game->saves[m_nSave], m_nLiveCopyDestination, TRUE);
			return S_OK;
		}
		if (!m_bDeletePending)
			return S_OK;
		m_bDeletePending = FALSE;
		DeleteSelected();
		return S_OK;
	}

	// While a copy runs input is ignored; the first input after it plays
	// "Action Complete". (Quirk: so does the first after the scan.)
	if ((g_bFileOperationQueued || g_bFileOperationActive) && !g_bFileOperationPaused)
	{
		m_bWaitForCopy = TRUE;
	}
	else if (m_bWaitForCopy)
	{
		m_bWaitForCopy = FALSE;
		PlaySound(m_pSoundDone);
	}
	else if (*action == INPUT_LTHUMB)
	{
		// The left stick moves between the games.
		if (*pad != NULL)
		{
			if ((*pad)->fY1 == 1.0f)
				*action = INPUT_UP;
			else if ((*pad)->fY1 == -1.0f)
				*action = INPUT_DOWN;
		}
		if (*action != INPUT_LTHUMB)
			m_bInSaves = FALSE;
	}

	if (m_bCopyMenuShown)
	{
		m_pCopyMenu->ProcessInput(action, pad);
		if (m_pCopyMenu->IsOpen())
			return S_OK;
		m_bCopyMenuShown = FALSE;
		SGameEntry *game = m_games[m_nGame];
		CGameSaveItem *save = game->saves[m_nSave];
		if (save == NULL)
			return S_OK;
		if (save->m_bContent)
		{
			std::string text;
			StrFormat(text, GetStringA(STR_MSG_GAMESAVES_CONTENT), save->m_pszPath);
			ShowMessage(text.c_str(), GetString(STR_INFORMATION), MSGBOX_BUTTONS_OK);
			return S_OK;
		}
		int choice = m_pCopyMenu->GetSelection();
		if (choice == -1)
			PlaySound(m_pSoundBack);
		else
			CopySave(game, save, choice);
		return S_OK;
	}
	if (m_bMenuShown)
	{
		m_menu.ProcessInput(action, pad);
		if (m_menu.IsOpen())
			return S_OK;
		SGameEntry *game = m_games[m_nGame];
		m_bMenuShown = FALSE;
		int choice = m_menu.GetSelection();
		if (choice == -1)
			PlaySound(m_pSoundBack);
		else if (choice == 0)
			OpenCopyMenu(game);
		else if (choice == 1 && game != NULL)
			AskDelete(game);
		else if (choice == 2 && game != NULL)
			AskRenameSoundtrack(game);
		return S_OK;
	}
	if (m_bDownloadMode && m_bDownloadMenuShown)
	{
		// The removed save download (never reached: nothing sets it).
		if (m_pDownloadMenu != NULL && !m_bDownloading && !m_unknown174)
		{
			m_pDownloadMenu->ProcessInput(action, pad);
			if (!m_pDownloadMenu->IsOpen())
			{
				if (m_pDownloadMenu->GetSelection() == -1)
				{
					m_bDownloadMode = FALSE;
					m_bDownloadMenuShown = FALSE;
					PlaySound(m_pSoundBack);
				}
				else if (m_pDownloadMenu->GetSelection() > -1)
				{
					m_pDownloadMenu->Show(0);
				}
			}
		}
		if (*action != INPUT_BACK && *action != INPUT_B)
			return S_OK;
		*action = INPUT_NONE;
		if (m_pSession != NULL)
			m_pSession->Cancel();
		m_bDownloading = FALSE;
		return S_OK;
	}

	switch (*action)
	{
	case INPUT_A:
	case INPUT_START:
		OpenMenu();
		PlaySound(m_pSoundSelect);
		break;
	case INPUT_B:
	case INPUT_BACK:
		*action = INPUT_NONE;
		if (m_bDownloadMode)
		{
			if (m_pSession != NULL)
				m_pSession->Cancel();
			m_bDownloading = FALSE;
		}
		else
		{
			m_bOpen = FALSE;
		}
		PlaySound(m_pSoundBack);
		break;
	case INPUT_BLACK:
		// (Change: a refresh, without the "Searching" box; the list keeps
		// itself current anyway. The original scanned again from scratch.)
		RequestRefresh();
		PlaySound(m_pSoundSelect);
		break;
	case INPUT_LTRIGGER:
	case INPUT_UP:
		if (*action == INPUT_LTRIGGER)
			m_bInSaves = FALSE;
		if (m_bInSaves && m_nSaveRow != 0)
		{
			// Up a row of saves.
			m_nSaveRow--;
			m_nSave = m_nSave - m_nColumns < 0 ? 0 : m_nSave - m_nColumns;
			PlaySound(m_pSoundSlot);
			break;
		}
		if (m_nGame < 1)
			break;
		m_bInSaves = FALSE;
		m_nGame--;
		goto newGame;
	case INPUT_RTRIGGER:
	case INPUT_DOWN:
		if (*action == INPUT_RTRIGGER)
			m_bInSaves = FALSE;
		if (m_bInSaves && m_nSaveRow < m_nSaveRows - 1)
		{
			// Down a row of saves.
			m_nSaveRow++;
			SGameEntry *game = m_games[m_nGame];
			int save = m_nSave + m_nColumns;
			if (save >= (int)game->saves.size() - 1)
				save = (int)game->saves.size() - 1;
			m_nSave = save;
			m_nSaveColumn = save % m_nColumns;
			PlaySound(m_pSoundSlot);
			break;
		}
		if (m_nGame >= (int)m_games.size() - 1)
			break;
		m_bInSaves = FALSE;
		m_nGame++;
	newGame:
		PlaySound(m_pSoundGame);
		m_nSaveColumn = 0;
		m_nSaveRow = 0;
		m_nSaveRows = RowsOf(m_games[m_nGame]->saves.size());
		break;
	case INPUT_LEFT:
		if (m_nSave < 1)
		{
			// Back to the game.
			if (m_bInSaves)
				PlaySound(m_pSoundSlot);
			m_bInSaves = FALSE;
			break;
		}
		if (m_nSaveColumn != 0)
		{
			m_nSave--;
			m_nSaveColumn--;
		}
		else
		{
			m_bInSaves = FALSE;
		}
		PlaySound(m_pSoundSlot);
		break;
	case INPUT_RIGHT:
	{
		if (m_games.size() == 0 || m_games[m_nGame]->saves.size() == 0)
		{
			m_bInSaves = FALSE;
			break;
		}
		SGameEntry *game = m_games[m_nGame];
		if (!m_bInSaves)
		{
			// Into the saves, at the first.
			m_bInSaves = TRUE;
			m_nSave = 0;
			m_nSaveRow = 0;
			m_nSaveColumn = 0;
		}
		else
		{
			if (m_nSaveColumn > m_nColumns - 2 || m_nSave >= (int)game->saves.size() - 1)
				break;
			m_nSave++;
			m_nSaveColumn++;
		}
		PlaySound(m_pSoundSlot);
		break;
	}
	}
	return S_OK;
}
