// (Not in the original.) XBMC4Gamers' XBE patching: the flicker filter
// patch and its File Patcher's .pf patch files. See XbePatchFiles.h.
#include "XbePatchFiles.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../common/FileUtil.h"
#include "../common/StrUtil.h"

// --- XBE header -------------------------------------------------------------

static BOOL ReadDword(FILE *file, long offset, DWORD *value)
{
	BYTE bytes[4];
	if (fseek(file, offset, SEEK_SET) != 0 || fread(bytes, 1, 4, file) != 4)
		return FALSE;
	*value = bytes[0] | (bytes[1] << 8) | (bytes[2] << 16) | ((DWORD)bytes[3] << 24);
	return TRUE;
}

static long CertificateOffset(FILE *file)
{
	DWORD magic, base, certificate;
	if (!ReadDword(file, 0, &magic) || magic != 0x48454258 ||   // "XBEH"
	    !ReadDword(file, 0x104, &base) || !ReadDword(file, 0x118, &certificate) || certificate <= base ||
	    certificate - base > 0x100000)
		return -1;
	return (long)(certificate - base);
}

long XbeCertificateOffset(const char *xbePath)
{
	FILE *file = fopen(xbePath, "rb");
	if (file == NULL)
		return -1;
	long offset = CertificateOffset(file);
	fclose(file);
	return offset;
}

BOOL ReadXbeIds(const char *xbePath, DWORD *titleId, DWORD *gameRegion)
{
	FILE *file = fopen(xbePath, "rb");
	if (file == NULL)
		return FALSE;
	long certificate = CertificateOffset(file);
	DWORD id = 0, region = 0;
	BOOL ok = certificate >= 0 && ReadDword(file, certificate + 0x08, &id) &&
	          ReadDword(file, certificate + 0xA0, &region);
	fclose(file);
	if (!ok)
		return FALSE;
	if (titleId != NULL)
		*titleId = id;
	if (gameRegion != NULL)
		*gameRegion = region;
	return TRUE;
}

// (Not CopyFileA: the host build's is a stub, and the unit tests copy.)
static BOOL CopyFileBytes(const char *from, const char *to)
{
	FILE *in = fopen(from, "rb");
	if (in == NULL)
		return FALSE;
	SetFileAttributesA(to, FILE_ATTRIBUTE_NORMAL);
	FILE *out = fopen(to, "wb");
	if (out == NULL)
	{
		fclose(in);
		return FALSE;
	}
	static BYTE s_buffer[0x10000];
	BOOL ok = TRUE;
	size_t read;
	while ((read = fread(s_buffer, 1, sizeof(s_buffer), in)) != 0)
	{
		if (fwrite(s_buffer, 1, read, out) != read)
		{
			ok = FALSE;
			break;
		}
	}
	fclose(in);
	if (fclose(out) != 0)
		ok = FALSE;
	if (!ok)
		DeleteFileA(to);
	return ok;
}

// --- The flicker filter patch -----------------------------------------------
//
// The games set the flicker filter with D3DDevice_SetFlickerFilter, called
// as "push 0Bh / push reg / call [...]" (6A 0B 5x FF) after a "jz" that
// skips it. The jz becomes two nops and the level pushed becomes the
// dashboard's; four arrangements of the pushes before the call are known
// (types 1 to 4, as XBMC numbers them). Each place is looked at in the
// original file and then changed in the copy, in file order.

#define FFP_BEFORE 48              // bytes kept before a match (the patch reaches back 43)
#define FFP_AFTER 8
#define FFP_WINDOW (FFP_BEFORE + FFP_AFTER)
#define FFP_MAX_PLACES 50

// A "jz" (74 xx, a short jump) within range bytes before *at, not just
// after a "mov" (8B); *at moves to it.
static BOOL FindConditionalJump(const BYTE *w, int *at, int range)
{
	for (int i = *at; i > *at - range; i--)
	{
		if (w[i] == 0x74 && w[i + 1] < range + 0x10 && w[i - 3] != 0x8B)
		{
			*at = i;
			return TRUE;
		}
	}
	return FALSE;
}

static void ReplaceConditionalJump(BYTE *w, int *at, int range)
{
	if (FindConditionalJump(w, at, range))
	{
		w[*at] = 0x90;
		w[*at + 1] = 0x90;
	}
}

static BOOL IsPushReg(BYTE b)
{
	return (b & 0x50) == 0x50;
}

// The arrangement at the match (w[FFP_BEFORE]), or 0 for none.
static int ExaminePlace(const BYTE *w)
{
	const int at = FFP_BEFORE;
	int jump = at;
	if (!FindConditionalJump(w, &jump, 0x20))
		return 0;
	if (w[at - 2] == 0x6A && w[at - 1] < 6 &&
	    ((w[at - 3] == 0 && w[at - 4] == 0x6A) || IsPushReg(w[at - 3])))
		return 1;
	if (IsPushReg(w[at - 1]) && w[at - 2] == 0 && w[at - 3] == 0x6A)
		return 2;
	if (IsPushReg(w[at - 1]) && IsPushReg(w[at - 2]) && w[at - 3] == 0x00)
		return 3;
	if (IsPushReg(w[at - 1]) && IsPushReg(w[at - 2]) && w[at - 5] == 0x00)
		return 4;
	return 0;
}

static void PatchPlace(BYTE *w, int type, BYTE level)
{
	const int at = FFP_BEFORE;
	int jump = at;
	ReplaceConditionalJump(w, &jump, 0x20);
	switch (type)
	{
	case 1:
		// "push n" (n < 6): the level instead.
		w[at - 1] = level;
		break;
	case 2:
		// "push 0 / push reg": the jz's room gets the push 0.
		w[jump] = 0x6A;
		w[jump + 1] = 0x00;
		w[at - 2] = level;
		w[at - 1] = 0x90;
		ReplaceConditionalJump(w, &jump, 10);   // (a second jz)
		break;
	case 3:
		// Two one-byte pushes: the first moves to the jz's room.
		w[jump] = w[at - 2];
		w[at - 2] = 0x6A;
		w[at - 1] = level;
		ReplaceConditionalJump(w, &jump, 10);
		break;
	case 4:
		// The two bytes before the pushes (an "xor reg, reg") move to the
		// jz's room, the push moves up.
		w[jump] = w[at - 4];
		w[jump + 1] = w[at - 3];
		w[at - 4] = w[at - 2];
		w[at - 3] = 0x6A;
		w[at - 2] = level;
		w[at - 1] = 0x90;
		ReplaceConditionalJump(w, &jump, 10);
		break;
	}
}

static BOOL ReadWindow(FILE *file, long place, BYTE *w)
{
	memset(w, 0, FFP_WINDOW);
	if (fseek(file, place - FFP_BEFORE, SEEK_SET) != 0)
		return FALSE;
	return fread(w, 1, FFP_WINDOW, file) >= FFP_BEFORE + 4;
}

std::string FlickerPatchedPath(const char *xbePath)
{
	std::string path = xbePath;
	if (path.size() > 4 && StrCmpNoCase(path.substr(path.size() - 4), ".xbe") == 0)
		path.erase(path.size() - 4);
	return path + "_ffp.xbe";
}

int FlickerPatchXbe(const char *xbePath, const char *outPath, int level)
{
	if (level < 0)
		level = 0;
	else if (level > 5)
		level = 5;
	FILE *file = fopen(xbePath, "rb");
	if (file == NULL)
		return -1;

	// The places: every match, from 4 bytes after the last one on.
	long places[FFP_MAX_PLACES];
	int types[FFP_MAX_PLACES];
	int count = 0;
	std::vector<long> matches;
	{
		static BYTE s_chunk[0x10000 + 3];
		long base = 0;
		long next = FFP_BEFORE;   // (a match closer to the start can't be patched)
		size_t carry = 0;
		for (;;)
		{
			size_t read = fread(s_chunk + carry, 1, 0x10000, file);
			size_t have = carry + read;
			if (have < 4)
				break;
			for (size_t i = 0; i + 3 < have; i++)
			{
				long at = base + (long)i;
				if (at < next)
					continue;
				if (s_chunk[i] == 0x6A && s_chunk[i + 1] == 0x0B && IsPushReg(s_chunk[i + 2]) && s_chunk[i + 3] == 0xFF)
				{
					matches.push_back(at);
					next = at + 4;
				}
			}
			if (read == 0)
				break;
			// The last 3 bytes go again with the next chunk.
			memmove(s_chunk, s_chunk + have - 3, 3);
			base += (long)(have - 3);
			carry = 3;
		}
	}
	for (size_t i = 0; i < matches.size() && count < FFP_MAX_PLACES; i++)
	{
		BYTE w[FFP_WINDOW];
		if (!ReadWindow(file, matches[i], w))
			continue;
		int type = ExaminePlace(w);
		if (type != 0)
		{
			places[count] = matches[i];
			types[count] = type;
			count++;
		}
	}
	fclose(file);
	if (count == 0)
		return 0;

	// The copy, then each place changed in it.
	if (!CopyFileBytes(xbePath, outPath))
		return -1;
	FILE *out = fopen(outPath, "r+b");
	if (out == NULL)
		return -1;
	BOOL ok = TRUE;
	for (int i = 0; i < count && ok; i++)
	{
		BYTE w[FFP_WINDOW];
		if (!ReadWindow(out, places[i], w))
		{
			ok = FALSE;
			break;
		}
		PatchPlace(w, types[i], (BYTE)level);
		ok = fseek(out, places[i] - FFP_BEFORE, SEEK_SET) == 0 && fwrite(w, 1, FFP_BEFORE + 4, out) == FFP_BEFORE + 4;
	}
	if (fclose(out) != 0)
		ok = FALSE;
	if (!ok)
	{
		DeleteFileA(outPath);
		return -1;
	}
	return count;
}

// --- Patch files ------------------------------------------------------------

static int HexDigit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static BOOL ParseHex(const std::string &hex, std::vector<BYTE> &out)
{
	out.clear();
	if (hex.size() == 0 || (hex.size() & 1) != 0)
		return FALSE;
	for (size_t i = 0; i < hex.size(); i += 2)
	{
		int high = HexDigit(hex[i]), low = HexDigit(hex[i + 1]);
		if (high < 0 || low < 0)
			return FALSE;
		out.push_back((BYTE)(high * 16 + low));
	}
	return TRUE;
}

static std::vector<std::string> SplitFields(const std::string &line)
{
	std::vector<std::string> fields;
	size_t at = 0;
	for (;;)
	{
		size_t bar = line.find('|', at);
		std::string field = line.substr(at, bar == std::string::npos ? std::string::npos : bar - at);
		StrTrim(field);
		fields.push_back(field);
		if (bar == std::string::npos)
			break;
		at = bar + 1;
	}
	return fields;
}

struct SPatchCommand
{
	std::string type;   // "cp", "hr", ...
	std::vector<std::string> fields;
	BOOL inFolder;      // its files are all in the game's folder
};

// The names a command's files are given by: none of them may leave the
// folder ("..", a drive). (Leading slashes are dropped, by InFolder.)
static BOOL FilesInFolder(const SPatchCommand &command)
{
	size_t files = command.type == "rm" ? command.fields.size()
	             : command.type == "cp" || command.type == "mv" || command.type == "rn" ? 2 : 1;
	for (size_t i = 0; i < files && i < command.fields.size(); i++)
	{
		size_t start = command.fields[i].find_first_not_of("\\/");
		if (start == std::string::npos || !IsSafeArchiveName(command.fields[i].c_str() + start))
			return FALSE;
	}
	return TRUE;
}

static BOOL ReadPatchFile(const char *patchPath, SPatchFileInfo *info, std::vector<SPatchCommand> *commands)
{
	std::string text = ReadTextFile(patchPath);
	if (text.size() == 0)
		return FALSE;

	info->title = "Unknown";
	info->titleId = "Unknown";
	info->author = "Unknown";
	info->found.clear();
	size_t at = 0;
	while (at < text.size())
	{
		size_t end = text.find('\n', at);
		if (end == std::string::npos)
			end = text.size();
		std::string line = text.substr(at, end - at);
		at = end + 1;
		StrTrim(line);
		if (line.size() == 0)
			continue;
		if (line[0] == '#')
		{
			size_t colon;
			if ((colon = line.find("Title: ")) != std::string::npos)
				info->title = line.substr(colon + 7);
			else if (line.find("TitleID:") != std::string::npos || line.find("Title ID:") != std::string::npos)
			{
				colon = line.find(": ");
				if (colon != std::string::npos)
					info->titleId = line.substr(colon + 2);
			}
			else if ((colon = line.find("Author: ")) != std::string::npos)
				info->author = line.substr(colon + 8);
			continue;
		}
		std::string type = StrToLower(line.substr(0, 2));
		if (line.size() < 4 || line[2] != '|' ||
		    (type != "cp" && type != "hr" && type != "mv" && type != "of" && type != "rm" && type != "rn" &&
		     type != "sm" && type != "sr"))
			continue;
		SPatchCommand command;
		command.type = type;
		command.fields = SplitFields(line.substr(3));
		command.inFolder = FilesInFolder(command);
		commands->push_back(command);
	}
	StrTrim(info->title);
	StrTrim(info->titleId);
	StrTrim(info->author);
	StrMakeUpper(info->titleId);
	return commands->size() != 0;
}

BOOL ReadPatchFileInfo(const char *patchPath, SPatchFileInfo *info)
{
	std::vector<SPatchCommand> commands;
	return ReadPatchFile(patchPath, info, &commands);
}

static std::string InFolder(const char *folder, const std::string &name)
{
	std::string path = folder;
	if (path.size() != 0)
		StrAddBackslash(path);
	std::string local = name;
	StrReplaceChar(local, '/', '\\');
	while (local.size() != 0 && local[0] == '\\')
		local.erase(0, 1);
	return path + local;
}

static BOOL EndsWithXbe(const std::string &name)
{
	return name.size() > 4 && StrCmpNoCase(name.substr(name.size() - 4), ".xbe") == 0;
}

static std::string TitleIdText(const char *xbePath)
{
	DWORD id;
	if (!ReadXbeIds(xbePath, &id, NULL))
		return "";
	char text[16];
	sprintf(text, "%08X", (unsigned)id);
	return text;
}

// Replaces the first count matches of find in the file (same length),
// each search going on after the last replacement. FALSE on an I/O error.
static BOOL HexReplace(const char *path, const std::vector<BYTE> &find, const std::vector<BYTE> &replace, int count,
                       int *done)
{
	*done = 0;
	FILE *file = fopen(path, "r+b");
	if (file == NULL)
		return FALSE;
	const size_t chunk = 0x10000;
	std::vector<BYTE> buffer(chunk + find.size());
	long base = 0;
	BOOL ok = TRUE;
	while (*done < count)
	{
		if (fseek(file, base, SEEK_SET) != 0)
			break;
		size_t have = fread(&buffer[0], 1, buffer.size(), file);
		if (have < find.size())
			break;
		size_t i = 0;
		long next = base + (long)(have - find.size() + 1);
		BOOL found = FALSE;
		for (; i + find.size() <= have; i++)
		{
			if (memcmp(&buffer[i], &find[0], find.size()) == 0)
			{
				found = TRUE;
				break;
			}
		}
		if (found)
		{
			long at = base + (long)i;
			if (fseek(file, at, SEEK_SET) != 0 || fwrite(&replace[0], 1, replace.size(), file) != replace.size())
			{
				ok = FALSE;
				break;
			}
			(*done)++;
			next = at + (long)replace.size();
		}
		if (have < buffer.size() && !found)
			break;
		base = next;
	}
	if (fclose(file) != 0)
		ok = FALSE;
	return ok;
}

// The certificate field at offset (0x9C media, 0xA0 region) from hex as
// the patch files write it: most significant byte first.
static BOOL WriteCertificateField(const char *path, long field, const std::string &hex)
{
	std::vector<BYTE> bytes;
	if (!ParseHex(hex, bytes) || bytes.size() > 8)
		return FALSE;
	std::vector<BYTE> reversed(bytes.rbegin(), bytes.rend());
	long certificate = XbeCertificateOffset(path);
	if (certificate < 0)
		return FALSE;
	SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
	FILE *file = fopen(path, "r+b");
	if (file == NULL)
		return FALSE;
	BOOL ok = fseek(file, certificate + field, SEEK_SET) == 0 &&
	          fwrite(&reversed[0], 1, reversed.size(), file) == reversed.size();
	if (fclose(file) != 0)
		ok = FALSE;
	return ok;
}

static int Fail(std::string *detail, const std::string &why, int result = PATCHFILE_FAILED)
{
	if (detail != NULL)
		*detail = why;
	return result;
}

// Whether the XBE at path is the patch's game (info->found gets its ID).
// (A patch without a title ID may change, but not copy, an XBE.)
static BOOL IsPatchGame(SPatchFileInfo *info, const std::string &path, BOOL anyGame, BOOL unknownFits)
{
	info->found = TitleIdText(path.c_str());
	return anyGame || (unknownFits && info->titleId == "UNKNOWN") || info->found == info->titleId;
}

static int WrongGame(std::string *detail, const SPatchFileInfo *info)
{
	return Fail(detail, "This patch is for title ID " + info->titleId + "; the game's is " + info->found + ".",
	            PATCHFILE_WRONG_GAME);
}

static void RemoveFiles(const std::vector<std::string> &paths)
{
	for (size_t i = 0; i < paths.size(); i++)
	{
		SetFileAttributesA(paths[i].c_str(), FILE_ATTRIBUTE_NORMAL);
		DeleteFileA(paths[i].c_str());
	}
}

// The rest of a patch file, after its copies.
static int ApplyChanges(const std::vector<SPatchCommand> &commands, const char *folder, SPatchFileInfo *info,
                        BOOL anyGame, std::string *detail)
{
	// The XBE the changes are made to: the patch's game (each looked at once).
	std::string checked;
	for (size_t i = 0; i < commands.size(); i++)
	{
		const SPatchCommand &c = commands[i];
		if ((c.type != "hr" && c.type != "of" && c.type != "sm" && c.type != "sr") || c.fields.size() == 0 ||
		    !EndsWithXbe(c.fields[0]))
			continue;
		std::string path = InFolder(folder, c.fields[0]);
		if (StrCmpNoCase(path.c_str(), checked.c_str()) == 0)
			continue;
		if (!FileExists(path.c_str()))
			return Fail(detail, c.fields[0] + " isn't in this folder.");
		if (!IsPatchGame(info, path, anyGame, TRUE))
			return WrongGame(detail, info);
		checked = path;
	}

	// The changes, then the moves, renames and deletes.
	static const char *const s_order[] = {"hr", "of", "sm", "sr", "mv", "rn", "rm"};
	int changes = 0;
	for (size_t step = 0; step < sizeof(s_order) / sizeof(s_order[0]); step++)
	{
		for (size_t i = 0; i < commands.size(); i++)
		{
			const SPatchCommand &c = commands[i];
			if (c.type != s_order[step] || c.fields.size() == 0)
				continue;
			const std::vector<std::string> &f = c.fields;
			std::string path = InFolder(folder, f[0]);
			if (c.type == "hr")
			{
				SetFileAttributesA(path.c_str(), FILE_ATTRIBUTE_NORMAL);
				// (count|find|replace, as many times as given)
				for (size_t k = 1; k + 2 < f.size(); k += 3)
				{
					std::vector<BYTE> find, replace;
					int count = atoi(f[k].c_str());
					if (!ParseHex(f[k + 1], find) || !ParseHex(f[k + 2], replace) || find.size() != replace.size())
						return Fail(detail, "A hex replace in the patch isn't valid.");
					int done;
					if (!HexReplace(path.c_str(), find, replace, count, &done))
						return Fail(detail, "Couldn't change " + f[0] + ".");
					changes += done;
				}
			}
			else if (c.type == "of")
			{
				SetFileAttributesA(path.c_str(), FILE_ATTRIBUTE_NORMAL);
				FILE *file = fopen(path.c_str(), "r+b");
				if (file == NULL)
					return Fail(detail, "Couldn't open " + f[0] + ".");
				BOOL ok = TRUE;
				for (size_t k = 1; k + 1 < f.size() && ok; k += 2)
				{
					std::vector<BYTE> bytes;
					ok = ParseHex(f[k + 1], bytes) && fseek(file, atol(f[k].c_str()), SEEK_SET) == 0 &&
					     fwrite(&bytes[0], 1, bytes.size(), file) == bytes.size();
					changes++;
				}
				if (fclose(file) != 0)
					ok = FALSE;
				if (!ok)
					return Fail(detail, "Couldn't change " + f[0] + ".");
			}
			else if (c.type == "sm" || c.type == "sr")
			{
				for (size_t k = 1; k < f.size(); k++)
				{
					if (!WriteCertificateField(path.c_str(), c.type == "sm" ? 0x9C : 0xA0, f[k]))
						return Fail(detail, "Couldn't change " + f[0] + "'s certificate.");
					changes++;
				}
			}
			else if (c.type == "mv" || c.type == "rn")
			{
				if (f.size() < 2)
					continue;
				std::string to = InFolder(folder, f[1]);
				if (FileExists(path.c_str()) && !FileExists(to.c_str()))
				{
					if (!MoveFileA(path.c_str(), to.c_str()))
						return Fail(detail, "Couldn't move " + f[0] + ".");
					changes++;
				}
			}
			else if (c.type == "rm")
			{
				for (size_t k = 0; k < f.size(); k++)
				{
					std::string target = InFolder(folder, f[k]);
					if (FileExists(target.c_str()))
					{
						SetFileAttributesA(target.c_str(), FILE_ATTRIBUTE_NORMAL);
						DeleteFileA(target.c_str());
						changes++;
					}
				}
			}
		}
	}
	if (detail != NULL)
	{
		char text[64];
		sprintf(text, "%d change%s made.", changes, changes == 1 ? "" : "s");
		*detail = text;
	}
	return PATCHFILE_APPLIED;
}

int ApplyPatchFile(const char *patchPath, const char *folder, SPatchFileInfo *info, std::string *detail)
{
	SPatchFileInfo local;
	if (info == NULL)
		info = &local;
	std::vector<SPatchCommand> commands;
	if (!ReadPatchFile(patchPath, info, &commands))
		return Fail(detail, "The patch file can't be read or holds no changes.");
	BOOL anyGame = info->titleId == "MULTI";
	// (Every file the patch names stays in the game's folder.)
	for (size_t i = 0; i < commands.size(); i++)
		if (!commands[i].inFolder)
			return Fail(detail, "The patch names a file outside the game's folder.");

	// Copies first; an XBE copied must be the patch's game.
	BOOL hasCopies = FALSE;
	std::vector<std::string> copies;
	for (size_t i = 0; i < commands.size(); i++)
	{
		const SPatchCommand &c = commands[i];
		if (c.type != "cp" || c.fields.size() < 2)
			continue;
		hasCopies = TRUE;
		std::string from = InFolder(folder, c.fields[0]), to = InFolder(folder, c.fields[1]);
		if (EndsWithXbe(c.fields[0]) && FileExists(from.c_str()) && !IsPatchGame(info, from, anyGame, FALSE))
			return WrongGame(detail, info);
		if (FileExists(from.c_str()) && !FileExists(to.c_str()))
		{
			if (!CopyFileBytes(from.c_str(), to.c_str()))
			{
				RemoveFiles(copies);
				return Fail(detail, "Couldn't copy " + c.fields[0] + ".");
			}
			copies.push_back(to);
		}
	}
	if (hasCopies && copies.size() == 0)
		return Fail(detail, "The patch has been applied already.", PATCHFILE_ALREADY);

	// (If the rest fails, the copies go: the patch isn't half there, to be
	// taken as applied next time.)
	int result = ApplyChanges(commands, folder, info, anyGame, detail);
	if (result != PATCHFILE_APPLIED)
		RemoveFiles(copies);
	return result;
}
