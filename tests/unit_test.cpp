// Unit tests of the dashboard's pure logic: the string helpers, number
// formatting, Base64 and MD5 (as the original behaves), the screen scaling
// (the original's and the Windows build's even scaling), and the frame-time
// helpers. Built by the host Makefile (build/unit_test) and, on Windows, by
// win32/UnitTests.vcxproj, so it runs in Visual Studio too.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/common/Base64.h"
#include "../src/common/FileUtil.h"
#include "../src/common/FrameTime.h"
#include "../src/common/StrUtil.h"
#include "../src/app/LiveIcons.h"
#include "../src/live/XlAccounts.h"
#include "../src/live/XlCache.h"
#include "../src/live/XlClient.h"
#include "../src/live/XlCrypto.h"
#include "../src/live/XlDer.h"
#include "../src/live/XlDns.h"
#include "../src/live/XlKerberos.h"
#include "../src/live/XlPresence.h"
#include "../src/live/XlSecure.h"
#include "../src/live/XlTcp.h"
#include "../src/render/Draw.h"
#include "../src/settings/AppSettings.h"
#include "../src/system/SystemInfo.h"
#include "../src/system/XbePatchFiles.h"
#include "../src/thirdparty/Md5.h"

#ifdef main
#undef main   // (the PC build's headers rename the dashboard's main)
#endif

static int s_checks;
static int s_failures;

// A failure as compilers print errors, so Visual Studio's error list (the
// UnitTests project runs this after building) and editors go to the line.
#ifdef _MSC_VER
#define FAILED_AT "%s(%d): error: "
#else
#define FAILED_AT "%s:%d: "
#endif

#define CHECK(cond)                                                               \
	do                                                                            \
	{                                                                             \
		s_checks++;                                                               \
		if (!(cond))                                                              \
		{                                                                         \
			printf(FAILED_AT "CHECK(%s) failed\n", __FILE__, __LINE__, #cond);       \
			s_failures++;                                                         \
		}                                                                         \
	} while (0)

static void CheckStr(const char *what, const std::string &got, const char *expected, int line)
{
	s_checks++;
	if (got != expected)
	{
		printf(FAILED_AT "%s = \"%s\", expected \"%s\"\n", __FILE__, line, what, got.c_str(), expected);
		s_failures++;
	}
}
#define CHECK_STR(expr, expected) CheckStr(#expr, (expr), (expected), __LINE__)

static void CheckWide(const char *what, const wchar_t *got, const std::wstring &expected, int line)
{
	s_checks++;
	if (expected != got)
	{
		printf(FAILED_AT "%s = \"%s\", expected \"%s\"\n", __FILE__, line, what, StrFromWide(got).c_str(),
		       StrFromWide(expected).c_str());
		s_failures++;
	}
}

static void CheckNear(const char *what, double got, double expected, double tolerance, int line)
{
	s_checks++;
	if (!(fabs(got - expected) <= tolerance))
	{
		printf(FAILED_AT "%s = %f, expected %f\n", __FILE__, line, what, got, expected);
		s_failures++;
	}
}
#define CHECK_NEAR(expr, expected, tolerance) CheckNear(#expr, (double)(expr), (expected), (tolerance), __LINE__)

// ---- The original's string helpers -------------------------------------------

static void TestStrings()
{
	std::string s = "UnleashX";
	CHECK_STR(StrLeft(s, 3), "Unl");
	CHECK_STR(StrLeft(s, 100), "UnleashX");
	CHECK_STR(StrLeft(s, -1), "");
	CHECK_STR(StrRight(s, 1), "X");
	CHECK_STR(StrRight(s, 100), "UnleashX");
	CHECK_STR(StrRight(s, 0), "");
	CHECK_STR(StrMid(s, 2, 3), "lea");
	CHECK_STR(StrMid(s, 5, 100), "shX");
	CHECK_STR(StrMid(s, -3, 2), "Un");
	CHECK_STR(StrMid(s, 8, 1), "");
	CHECK_STR(StrMid(s, 20, 1), "");
	CHECK_STR(StrMidFrom(s, 7), "X");

	std::string t = "  \t padded \r\n";
	CHECK_STR(StrTrim(t), "padded");

	std::string path = "E:\\\\Apps\\\\UnleashX\\\\";
	CHECK(StrReplaceAll(path, "\\\\", "\\") == 3);
	CHECK_STR(path, "E:\\Apps\\UnleashX\\");
	std::string none = "abc";
	CHECK(StrReplaceAll(none, "", "x") == 0);
	CHECK(StrReplaceAll(none, "z", "x") == 0);
	std::string grow = "aaa";
	CHECK(StrReplaceAll(grow, "a", "aa") == 3);
	CHECK_STR(grow, "aaaaaa");

	CHECK(StrCmpNoCase("Config.XML", "config.xml") == 0);
	CHECK(StrCmpNoCase("abc", "abd") < 0);
	CHECK(StrFind(s, "eash") == 3);
	CHECK(StrFind(s, "zzz") == -1);
	CHECK(StrReverseFind("a\\b\\c", "\\") == 3);
	CHECK(StrReverseFind("abc", "\\") == -1);
	CHECK(StrFindChar(s, 'X') == 7);

	std::string dir = "E:\\Apps";
	StrAddBackslash(dir);
	CHECK_STR(dir, "E:\\Apps\\");
	StrAddBackslash(dir);
	CHECK_STR(dir, "E:\\Apps\\");
	CHECK_STR(StrToLower("MiXeD 123"), "mixed 123");

	// The settings' yes/no words, case-insensitive.
	CHECK(IsTrueString("Yes") && IsTrueString("TRUE") && IsTrueString("1"));
	CHECK(!IsTrueString("No") && !IsTrueString("") && !IsTrueString(NULL));
	CHECK(IsFalseString("no") && IsFalseString("False") && IsFalseString("0"));
	CHECK(!IsFalseString("yes") && !IsFalseString(NULL));

	// UTF-8 to wide. Latin-1 text converts properly...
	wchar_t wide[32];
	StrUtf8ToWide("Caf\xC3\xA9", wide, 31);
	CHECK(wcscmp(wide, L"Caf\x00E9") == 0);
	CHECK_STR(StrFromWide(wide), "Caf\xE9");   // (narrowed to Latin-1)
	// ...but a character past Latin-1 sends the whole string through the
	// original's hand-made fallback, which folds byte pairs: the euro sign's
	// three bytes become two characters, while the e-acute still comes out.
	StrUtf8ToWide("Caf\xC3\xA9 \xE2\x82\xAC", wide, 31);
	CHECK(wcscmp(wide, L"Caf\x00E9 \x00E1\x00AC") == 0);
	// The other way is real UTF-8.
	char utf8[32];
	StrWideToUtf8(L"Caf\x00E9 \x20AC", utf8, 31);
	CHECK_STR(std::string(utf8), "Caf\xC3\xA9 \xE2\x82\xAC");

	BYTE bytes[4] = {0, 0, 0, 0};
	CHECK(HexToBytes("0aFF10", bytes) == 0);
	CHECK(bytes[0] == 0x0A && bytes[1] == 0xFF && bytes[2] == 0x10);
	CHECK(HexToBytes("abc", bytes) == 1);   // an odd length is refused

	std::string formatted;
	CHECK_STR(StrFormat(formatted, "%s:%04d", "id", 42), "id:0042");
}

// ---- Number formatting (the free space, sizes, block counts) ------------------

static void TestNumbers()
{
	wchar_t comma = GetThousandsSeparator();
	wchar_t point = GetDecimalSeparator();
	wchar_t text[64];

	FormatIntW(text, 0);
	CheckWide("FormatIntW(0)", text, L"0", __LINE__);
	FormatIntW(text, 999);
	CheckWide("FormatIntW(999)", text, L"999", __LINE__);
	FormatIntW(text, 1000);
	CheckWide("FormatIntW(1000)", text, std::wstring(L"1") + comma + L"000", __LINE__);
	FormatIntW(text, 1234567);
	CheckWide("FormatIntW(1234567)", text, std::wstring(L"1") + comma + L"234" + comma + L"567", __LINE__);
	FormatIntW(text, -1234);
	CheckWide("FormatIntW(-1234)", text, std::wstring(L"-1") + comma + L"234", __LINE__);

	// As the menu shows free space: "59,362.42 MB free".
	FormatDoubleW(text, 2, TRUE, 59362.42);
	CheckWide("FormatDoubleW(59362.42)", text, std::wstring(L"59") + comma + L"362" + point + L"42", __LINE__);
	FormatDoubleW(text, 2, FALSE, 1234.5);
	CheckWide("FormatDoubleW(1234.5, no grouping)", text, std::wstring(L"1234") + point + L"50", __LINE__);
	FormatDoubleW(text, 2, TRUE, 0.5);
	CheckWide("FormatDoubleW(0.5)", text, std::wstring(L"0") + point + L"50", __LINE__);
	FormatDoubleW(text, 0, TRUE, 1234567.0);
	CheckWide("FormatDoubleW(1234567, 0 decimals)", text,
	          std::wstring(L"1") + comma + L"234" + comma + L"567", __LINE__);
}

// ---- Base64 and MD5 -------------------------------------------------------------

static std::string DigestHex(const unsigned char digest[16])
{
	char hex[33];
	for (int i = 0; i < 16; i++)
		sprintf(hex + i * 2, "%02x", digest[i]);
	return std::string(hex, 32);
}

static std::string Md5Hex(const char *text)
{
	MD5_CTX context;
	unsigned char digest[16];
	MD5Init(&context);
	MD5Update(&context, (const unsigned char *)text, (unsigned int)strlen(text));
	MD5Final(digest, &context);
	return DigestHex(digest);
}

static void TestEncodings()
{
	// RFC 4648's vectors.
	const char *plain[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
	const char *coded[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
	for (int i = 0; i < 7; i++)
	{
		std::string out;
		Base64Encode(plain[i], out);
		CheckStr("Base64Encode", out, coded[i], __LINE__);
		std::string back;
		Base64Decode(coded[i], back);
		CheckStr("Base64Decode", back, plain[i], __LINE__);
	}

	// RFC 1321's vectors.
	CHECK_STR(Md5Hex(""), "d41d8cd98f00b204e9800998ecf8427e");
	CHECK_STR(Md5Hex("abc"), "900150983cd24fb0d6963f7d28e17f72");
	CHECK_STR(Md5Hex("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
	CHECK_STR(Md5Hex("abcdefghijklmnopqrstuvwxyz"), "c3fcd3d76192e4007dfb496cca67e13b");
	CHECK_STR(Md5Hex("12345678901234567890123456789012345678901234567890123456789012345678901234567890"),
	          "57edf4a22be3c955ac49da2e2107b67a");

	// In pieces, as a file is read, the same as all at once.
	const char *text = "The quick brown fox jumps over the lazy dog";
	MD5_CTX context;
	unsigned char digest[16];
	MD5Init(&context);
	for (size_t at = 0, length = strlen(text); at < length; at += 5)
		MD5Update(&context, (const unsigned char *)text + at, (unsigned int)(length - at < 5 ? length - at : 5));
	MD5Final(digest, &context);
	CHECK_STR(DigestHex(digest), "9e107d9d372bb6826bd81d3542a419d6");
}

// ---- Screen scaling -------------------------------------------------------------

static void SetScreen(DWORD x, DWORD y, DWORD width, DWORD height, int skinWidth, int skinHeight, float aspect)
{
	g_pSettings->m_viewport.X = x;
	g_pSettings->m_viewport.Y = y;
	g_pSettings->m_viewport.Width = width;
	g_pSettings->m_viewport.Height = height;
	g_pSettings->m_nSkinWidth = skinWidth;
	g_pSettings->m_nSkinHeight = skinHeight;
	g_fPictureAspect = aspect;
}

static void TestScaling()
{
	float x, y, w, h;

	// The original: the skin's size on screen is left as it is.
	SetScreen(0, 0, 640, 480, 640, 480, 0.0f);
	x = 100.0f; y = 50.0f; w = 200.0f; h = 20.0f;
	ScaleToScreen(&x, &w, &y, &h, TRUE);
	CHECK(x == 100.0f && y == 50.0f && w == 200.0f && h == 20.0f);

	// 720p: each axis by its own scale (2 and 1.5), as the Xbox does.
	SetScreen(0, 0, 1280, 720, 640, 480, 0.0f);
	x = 100.0f; y = 50.0f; w = 200.0f; h = 20.0f;
	ScaleToScreen(&x, &w, &y, &h, TRUE);
	CHECK_NEAR(x, 200.0, 0.001);
	CHECK_NEAR(y, 75.0, 0.001);
	CHECK_NEAR(w, 400.0, 0.001);
	CHECK_NEAR(h, 30.0, 0.001);

	// The screen adjustment's offset is added to positions, not sizes.
	SetScreen(16, 8, 640 - 32, 480 - 16, 640, 480, 0.0f);
	x = 0.0f; y = 0.0f; w = 640.0f; h = 0.0f;
	ScaleToScreen(&x, &w, &y, &h, TRUE);
	CHECK_NEAR(x, 16.0, 0.001);
	CHECK_NEAR(y, 8.0, 0.001);
	CHECK_NEAR(w, 608.0, 0.001);
	CHECK(h == 0.0f);   // zero sizes stay zero

	// Whole numbers: zeros stay zero.
	SetScreen(0, 0, 1280, 960, 640, 480, 0.0f);
	DWORD ix = 10, iy = 0, iw = 0, ih = 5;
	ScaleToScreenInt(&ix, &iy, &iw, &ih);
	CHECK(ix == 20 && iy == 0 && iw == 0 && ih == 10);

	// Rectangles: positions round down, sizes up.
	SetScreen(0, 0, 960, 720, 640, 480, 0.0f);
	int rect[4] = {3, 3, 3, 3};
	ScaleRectToScreen(rect);
	CHECK(rect[0] == 4 && rect[1] == 4 && rect[2] == 5 && rect[3] == 5);

	// (Windows build) A window wider than 4:3: one scale (the height's), the
	// layout centered with bars at the sides.
	SetScreen(0, 0, 1920, 720, 640, 480, 1920.0f / 720.0f);
	x = 0.0f; y = 0.0f; w = 640.0f; h = 480.0f;
	ScaleToScreen(&x, &w, &y, &h, FALSE);
	CHECK_NEAR(x, 480.0, 0.001);   // (1920 - 640 * 1.5) / 2
	CHECK_NEAR(y, 0.0, 0.001);
	CHECK_NEAR(w, 960.0, 0.001);
	CHECK_NEAR(h, 720.0, 0.001);
	// A full-layout image scales the same way (texts on it stay on it).
	x = 0.0f; w = 640.0f;
	ScaleToScreen(&x, &w, NULL, NULL, FALSE);
	CHECK_NEAR(x, 480.0, 0.001);
	CHECK_NEAR(w, 960.0, 0.001);

	// A window taller than 4:3: the width's scale, bars above and below.
	SetScreen(0, 0, 640, 960, 640, 480, 640.0f / 960.0f);
	x = 10.0f; y = 0.0f; w = 100.0f; h = 100.0f;
	ScaleToScreen(&x, &w, &y, &h, FALSE);
	CHECK_NEAR(x, 10.0, 0.001);
	CHECK_NEAR(y, 240.0, 0.001);   // (960 - 480) / 2
	CHECK_NEAR(w, 100.0, 0.001);
	CHECK_NEAR(h, 100.0, 0.001);

	// (Xbox) 720x480 shown at 16:9: wide pixels. The layout is 480 tall
	// and, as seen, 640 wide: 640 * 720 / 853.3 = 540 pixels, centered.
	SetScreen(0, 0, 720, 480, 640, 480, 16.0f / 9.0f);
	g_fPixelShape = (16.0f / 9.0f) * 480.0f / 720.0f;
	x = 0.0f; y = 0.0f; w = 640.0f; h = 480.0f;
	ScaleToScreen(&x, &w, &y, &h, FALSE);
	CHECK_NEAR(x, 90.0, 0.01);
	CHECK_NEAR(w, 540.0, 0.01);
	CHECK_NEAR(y, 0.0, 0.01);
	CHECK_NEAR(h, 480.0, 0.01);
	// (1280x720 and 1920x1080 have square pixels: as the Windows build.)
	g_fPixelShape = 1.0f;

	// Text scale factors (a size of 1) come out even.
	SetScreen(0, 0, 2560, 720, 640, 480, 2560.0f / 720.0f);
	float scaleX = 1.0f, scaleY = 1.0f;
	ScaleToScreen(NULL, &scaleX, NULL, &scaleY, TRUE);
	CHECK_NEAR(scaleX, 1.5, 0.001);
	CHECK_NEAR(scaleY, 1.5, 0.001);

	SetScreen(0, 0, 640, 480, 640, 480, 0.0f);
}

// ---- Frame-rate independent animation ----------------------------------------------

static void TestFrameTime()
{
	SetFrameTime(1.0f / 60.0f);
	CHECK_NEAR(FrameScale(), 1.0, 0.0001);
	SetFrameTime(1.0f / 120.0f);
	CHECK_NEAR(FrameScale(), 0.5, 0.0001);
	CHECK_NEAR(FrameStep(0.008f), 0.004, 0.00001);
	// A long frame counts as 4 at most; nonsense counts as none.
	SetFrameTime(2.0f);
	CHECK_NEAR(FrameScale(), 4.0, 0.0001);
	SetFrameTime(-1.0f);
	CHECK(FrameScale() == 0.0f);
	SetFrameTime((float)sqrt(-1.0));
	CHECK(FrameScale() == 0.0f);

	// FrameTicks: a second at 144 fps is 60 ticks, the fraction carried.
	float carry = 0.0f;
	int ticks = 0;
	SetFrameTime(1.0f / 144.0f);
	for (int i = 0; i < 144; i++)
		ticks += FrameTicks(&carry);
	CHECK(ticks == 59 || ticks == 60);   // (float rounding at the last frame)

	// Easing and decay come out as two 60 fps frames at half the rate.
	SetFrameTime(2.0f / 60.0f);
	CHECK_NEAR(FrameRate(0.1f), 1.0 - 0.9 * 0.9, 0.0001);
	CHECK_NEAR(FrameFactor(0.9f), 0.81, 0.0001);
	CHECK(FrameRate(0.0f) == 0.0f && FrameRate(1.0f) == 1.0f);

	// A step "every n ms" took the next 60 Hz frame after n ms.
	CHECK_NEAR(FrameInterval(0), 1000.0 / 60.0, 0.01);
	CHECK_NEAR(FrameInterval(16), 1000.0 / 60.0, 0.01);
	CHECK_NEAR(FrameInterval(17), 2000.0 / 60.0, 0.01);
	CHECK_NEAR(FrameInterval(20), 2000.0 / 60.0, 0.01);
	CHECK_NEAR(FrameInterval(100), 7000.0 / 60.0, 0.01);

	// FrameDue keeps that pace at any frame rate: a 20 ms marquee steps 30
	// times a second at 60 fps and at 144 fps.
	for (int rate = 0; rate < 2; rate++)
	{
		double frame = rate == 0 ? 1000.0 / 60.0 : 1000.0 / 144.0;
		unsigned long tick = 0;
		int steps = 0;
		for (double now = frame; now <= 1000.0; now += frame)
			if (FrameDue(&tick, (unsigned long)now, 20))
				steps++;
		CHECK(steps >= 29 && steps <= 31);
	}
	// After a stall it starts again from now rather than catching up.
	unsigned long tick = 0;
	CHECK(FrameDue(&tick, 5000, 20));
	CHECK(!FrameDue(&tick, 5001, 20));
	// The smooth version: a 20 ms pace is half a pixel per 60 Hz frame.
	SetFrameTime(1.0f / 60.0f);
	CHECK_NEAR(FrameSteps(20), 0.5, 0.0001);
	SetFrameTime(1.0f / 120.0f);
	CHECK_NEAR(FrameSteps(20), 0.25, 0.0001);
	SetFrameTime(1.0f / 60.0f);
}

// ---- Names too long (or odd) for FATX -------------------------------------------

static void TestFatxNames()
{
	std::string out = "untouched";
	// Legal paths are left alone.
	CHECK(!MakeFatxPath("E:\\Games\\Halo\\default.xbe", out));
	CHECK_STR(out, "untouched");
	CHECK(!MakeFatxPath("E:\\", out));

	// A long file name: 42 characters, the extension kept.
	std::string longName = "An Extremely Long Game Name That Goes On And On Forever.iso";
	CHECK(MakeFatxPath(("E:\\Games\\" + longName).c_str(), out));
	std::string name = out.substr(9);
	CHECK(name.size() >= 40 && name.size() <= 42);   // (a space at the cut is dropped)
	CHECK_STR(name.substr(name.size() - 4), ".iso");
	CHECK_STR(out.substr(0, 9), "E:\\Games\\");

	// A disc tag at the end survives the cut, so a set's parts stay apart.
	std::string disc1 = MakeFatxName("Some Really Long Collection Of Games Edition cd1.iso", TRUE);
	std::string disc2 = MakeFatxName("Some Really Long Collection Of Games Edition cd2.iso", TRUE);
	CHECK(disc1.size() <= 42 && disc2.size() <= 42);
	CHECK_STR(disc1.substr(disc1.size() - 8), " cd1.iso");
	CHECK(disc1 != disc2);
	std::string part = MakeFatxName("A Very Long Archive Name For Some Big Download.part03.rar", TRUE);
	CHECK_STR(part.substr(part.size() - 11), ".part03.rar");

	// Characters FATX can't hold become '_'; accents are dropped (Latin-1 or
	// UTF-8); any other UTF-8 character is one '_'.
	CHECK_STR(MakeFatxName("a+b=c,d;e.txt", TRUE), "a_b_c_d_e.txt");
	CHECK_STR(MakeFatxName("Caf\xC3\xA9 Cr\xC3\xA8me.mp3", TRUE), "Cafe Creme.mp3");
	CHECK_STR(MakeFatxName("Caf\xE9.mp3", TRUE), "Cafe.mp3");
	CHECK_STR(MakeFatxName("\xE6\x97\xA5\xE6\x9C\xAC.txt", TRUE), "__.txt");

	// Folders too, and the same way whether they end the path or not, so a
	// folder made under a long name is found again when a file goes in it.
	std::string longFolder = "This Folder Name Is Much Too Long For The Xbox FATX";
	std::string folderAlone, fileInside;
	CHECK(MakeFatxPath(("F:\\" + longFolder).c_str(), folderAlone));
	CHECK(MakeFatxPath(("F:\\" + longFolder + "\\save.dat").c_str(), fileInside));
	CHECK_STR(fileInside, (folderAlone + "\\save.dat").c_str());
	CHECK(folderAlone.size() - 3 <= 42);

	// Cut names lose trailing spaces and dots.
	std::string spaced = MakeFatxName(std::string(41, 'x') + "   more text after.txt", TRUE);
	CHECK(spaced.size() <= 42 && spaced.find(" .") == std::string::npos);
}

// --- XBE patching (XbePatchFiles) ----------------------------------------

static std::vector<unsigned char> ReadBytes(const char *path)
{
	std::vector<unsigned char> data;
	FILE *file = fopen(path, "rb");
	if (file == NULL)
		return data;
	unsigned char buffer[4096];
	size_t n;
	while ((n = fread(buffer, 1, sizeof(buffer), file)) != 0)
		data.insert(data.end(), buffer, buffer + n);
	fclose(file);
	return data;
}

static void WriteBytes(const char *path, const std::vector<unsigned char> &data)
{
	FILE *file = fopen(path, "wb");
	if (file == NULL)
		return;
	fwrite(&data[0], 1, data.size(), file);
	fclose(file);
}

static void PutDword(std::vector<unsigned char> &data, size_t at, unsigned value)
{
	for (int i = 0; i < 4; i++)
		data[at + i] = (unsigned char)(value >> (i * 8));
}

static void PutBytes(std::vector<unsigned char> &data, size_t at, const char *hex)
{
	for (size_t i = 0; hex[i * 2] != 0; i++)
	{
		unsigned value;
		sscanf(hex + i * 2, "%2x", &value);
		data[at + i] = (unsigned char)value;
	}
}

static bool HasBytes(const std::vector<unsigned char> &data, size_t at, const char *hex)
{
	std::vector<unsigned char> expected(strlen(hex) / 2 + at, 0);
	PutBytes(expected, at, hex);
	return data.size() >= expected.size() && memcmp(&data[at], &expected[at], expected.size() - at) == 0;
}

// A made-up XBE: the base at 0x10000, the certificate at 0x200 (not at the
// image header's size), title ID 4D530004, region 1.
static std::vector<unsigned char> MadeUpXbe()
{
	std::vector<unsigned char> xbe(0x1000, 0);
	PutBytes(xbe, 0, "58424548");   // "XBEH"
	PutDword(xbe, 0x104, 0x10000);
	PutDword(xbe, 0x108, 0x178);    // (the image header's size: not where the certificate is)
	PutDword(xbe, 0x118, 0x10200);
	PutDword(xbe, 0x208, 0x4D530004);
	PutDword(xbe, 0x2A0, 1);
	return xbe;
}

static void TestXbePatching()
{
	const char *dir = "Z:\\uxunit";
	CreateDirectoryTree(dir);
	std::string xbePath = std::string(dir) + "\\default.xbe";

	// The certificate as the header places it.
	std::vector<unsigned char> xbe = MadeUpXbe();
	WriteBytes(xbePath.c_str(), xbe);
	CHECK(XbeCertificateOffset(xbePath.c_str()) == 0x200);
	DWORD id = 0, region = 0;
	CHECK(ReadXbeIds(xbePath.c_str(), &id, &region));
	CHECK(id == 0x4D530004 && region == 1);
	CHECK_STR(FlickerPatchedPath("E:\\Games\\x\\default.xbe"), "E:\\Games\\x\\default_ffp.xbe");

	// Flicker filter, type 1: jz / push 0 / push 3 / push 0Bh / push esi /
	// call. The jz goes, the 3 becomes the level.
	std::string ffpPath = std::string(dir) + "\\default_ffp.xbe";
	DeleteFileA(ffpPath.c_str());
	CHECK(FlickerPatchXbe(xbePath.c_str(), ffpPath.c_str(), 5) == 0);   // nothing to patch: no copy
	CHECK(!FileExists(ffpPath.c_str()));
	PutBytes(xbe, 0x800 - 6, "74046A006A03");
	PutBytes(xbe, 0x800, "6A0B56FF15");
	WriteBytes(xbePath.c_str(), xbe);
	CHECK(FlickerPatchXbe(xbePath.c_str(), ffpPath.c_str(), 5) == 1);
	std::vector<unsigned char> patched = ReadBytes(ffpPath.c_str());
	CHECK(patched.size() == xbe.size());
	CHECK(HasBytes(patched, 0x800 - 6, "90906A006A05"));
	CHECK(HasBytes(patched, 0x800, "6A0B56FF15"));
	CHECK(ReadBytes(xbePath.c_str()) == xbe);   // the original left alone
	// Type 2: jz / nop / push 0 / push esi / push 0Bh / push edi / call.
	// The jz's room gets the push 0, the level goes where the 0 was.
	std::vector<unsigned char> two = MadeUpXbe();
	PutBytes(two, 0x800 - 6, "7405906A0056");
	PutBytes(two, 0x800, "6A0B57FF15");
	WriteBytes(xbePath.c_str(), two);
	CHECK(FlickerPatchXbe(xbePath.c_str(), ffpPath.c_str(), 2) == 1);
	patched = ReadBytes(ffpPath.c_str());
	CHECK(HasBytes(patched, 0x800 - 6, "6A00906A0290"));
	DeleteFileA(ffpPath.c_str());

	// A patch file: copy, then change the copy; the original is kept.
	xbe = MadeUpXbe();
	PutBytes(xbe, 0x900, "AABBCCDD00AABBCCDD");
	WriteBytes(xbePath.c_str(), xbe);
	std::string wsPath = std::string(dir) + "\\defaultws.xbe";
	DeleteFileA(wsPath.c_str());
	std::string pfPath = std::string(dir) + "\\test.pf";
	const char *pf = "# Title: Test Game\r\n# TitleID: 4d530004\r\n# Author: Me\r\n"
	                 "CP|default.xbe|defaultws.xbe\r\n"
	                 "HR|defaultws.xbe|1|AABBCCDD|11223344\r\n"
	                 "OF|defaultws.xbe|16|CAFE\r\n"
	                 "SM|defaultws.xbe|400001FF\r\n"
	                 "SR|defaultws.xbe|80000007\r\n";
	WriteTextFile(pfPath.c_str(), pf, FALSE);
	SPatchFileInfo info;
	std::string detail;
	CHECK(ReadPatchFileInfo(pfPath.c_str(), &info));
	CHECK_STR(info.title, "Test Game");
	CHECK_STR(info.titleId, "4D530004");
	CHECK(ApplyPatchFile(pfPath.c_str(), dir, &info, &detail) == PATCHFILE_APPLIED);
	std::vector<unsigned char> ws = ReadBytes(wsPath.c_str());
	CHECK(ws.size() == xbe.size());
	CHECK(HasBytes(ws, 0x900, "1122334400AABBCCDD"));   // the first match only
	CHECK(HasBytes(ws, 16, "CAFE"));
	CHECK(HasBytes(ws, 0x200 + 0x9C, "FF010040"));      // at the real certificate
	CHECK(HasBytes(ws, 0x200 + 0xA0, "07000080"));
	CHECK(ReadBytes(xbePath.c_str()) == xbe);
	// Again: the copy is there, so it's been applied.
	CHECK(ApplyPatchFile(pfPath.c_str(), dir, &info, &detail) == PATCHFILE_ALREADY);
	// Another game's patch isn't applied.
	DeleteFileA(wsPath.c_str());
	WriteTextFile(pfPath.c_str(), "# TitleID: 41560017\r\nCP|default.xbe|defaultws.xbe\r\n", FALSE);
	CHECK(ApplyPatchFile(pfPath.c_str(), dir, &info, &detail) == PATCHFILE_WRONG_GAME);
	CHECK_STR(info.found, "4D530004");
	CHECK(!FileExists(wsPath.c_str()));
	// MULTI fits any game; RN and RM.
	WriteTextFile(pfPath.c_str(), "# TitleID: MULTI\r\nCP|default.xbe|a.xbe\r\nRN|a.xbe|b.xbe\r\nRM|b.xbe\r\n", FALSE);
	CHECK(ApplyPatchFile(pfPath.c_str(), dir, &info, &detail) == PATCHFILE_APPLIED);
	CHECK(!FileExists((std::string(dir) + "\\a.xbe").c_str()) && !FileExists((std::string(dir) + "\\b.xbe").c_str()));

	DeleteFileA(pfPath.c_str());
	DeleteFileA(xbePath.c_str());
}

// ---- The Xbox Live client (src/live) ----

static std::string HexOf(const unsigned char *bytes, size_t length)
{
	std::string text;
	char two[3];
	for (size_t i = 0; i < length; i++)
	{
		sprintf(two, "%02x", bytes[i]);
		text += two;
	}
	return text;
}

static void FromHex(const char *hex, unsigned char *out)
{
	for (size_t i = 0; hex[i * 2] != 0; i++)
	{
		unsigned value;
		sscanf(hex + i * 2, "%2x", &value);
		out[i] = (unsigned char)value;
	}
}

// Published vectors: FIPS 180 (SHA-1), RFC 2202 (HMAC-SHA1), the FIPS 46
// worked example (DES) and NIST SP 800-67's (triple DES).
static void TestLiveCrypto()
{
	unsigned char digest[20];
	XlSha1Digest("abc", 3, digest);
	CheckStr("sha1", HexOf(digest, 20), "a9993e364706816aba3e25717850c26c9cd0d89d", __LINE__);
	std::string million(1000000, 'a');
	XlSha1Digest(million.data(), million.size(), digest);
	CheckStr("sha1 million", HexOf(digest, 20), "34aa973cd4c4daa4f61eeb2bdbad27316534016f", __LINE__);
	unsigned char key[80];
	memset(key, 0x0B, 20);
	XlHmacSha1(key, 20, "Hi ", 3, "There", 5, digest);   // (in two parts, as XcHMAC takes it)
	CheckStr("hmac", HexOf(digest, 20), "b617318655057264e28bc0b6fb378c8ef146be00", __LINE__);
	memset(key, 0xAA, 80);
	const char *longText = "Test Using Larger Than Block-Size Key - Hash Key First";
	XlHmacSha1(key, 80, longText, strlen(longText), NULL, 0, digest);
	CheckStr("hmac long key", HexOf(digest, 20), "aa4ae5e15272d00e95705637ce8a3b55ed402112", __LINE__);

	unsigned char desKey[24];
	unsigned char block[16];
	FromHex("133457799bbcdff1", desKey);
	FromHex("0123456789abcdef", block);
	XlDesKey des;
	XlDesSetKey(&des, desKey, 0);
	XlDesBlock(&des, 1, block);
	CheckStr("des", HexOf(block, 8), "85e813540f0ab405", __LINE__);
	XlDesBlock(&des, 0, block);
	CheckStr("des back", HexOf(block, 8), "0123456789abcdef", __LINE__);
	FromHex("0123456789abcdef23456789abcdef01456789abcdef0123", desKey);
	memcpy(block, "The qufck brown f", 16);
	XlDesSetKey(&des, desKey, 1);
	XlDesBlock(&des, 1, block);
	CheckStr("3des", HexOf(block, 8), "a826fd8ce53b855f", __LINE__);
	// CBC: two blocks, the IV updated to the last cipher block.
	unsigned char iv[8] = {1, 2, 3, 4, 5, 6, 7, 8};
	unsigned char plain[16];
	memcpy(plain, "sixteen bytes!!!", 16);
	memcpy(block, plain, 16);
	XlDesCbc(&des, 1, block, 16, iv);
	CHECK(memcmp(iv, block + 8, 8) == 0);
	unsigned char iv2[8] = {1, 2, 3, 4, 5, 6, 7, 8};
	XlDesCbc(&des, 0, block, 16, iv2);
	CHECK(memcmp(block, plain, 16) == 0);
	unsigned char parity[4] = {0x00, 0x01, 0xFE, 0x83};
	XlDesKeyParity(parity, 4);
	CheckStr("parity", HexOf(parity, 4), "0101fe83", __LINE__);
}

// A config area in memory.
class CMemoryConfig : public XlSectorStore
{
public:
	CMemoryConfig() : m_failWrites(false)
	{
		memset(m_sectors, 0, sizeof(m_sectors));
	}
	bool ReadSector(unsigned sector, uint8_t raw[XL_SECTOR_SIZE])
	{
		if (sector >= 24)
			return false;
		memcpy(raw, m_sectors[sector], XL_SECTOR_SIZE);
		return true;
	}
	bool WriteSector(unsigned sector, const uint8_t raw[XL_SECTOR_SIZE])
	{
		if (sector >= 24 || m_failWrites)
			return false;
		memcpy(m_sectors[sector], raw, XL_SECTOR_SIZE);
		return true;
	}
	uint8_t m_sectors[24][XL_SECTOR_SIZE];
	bool m_failWrites;
};

static unsigned char s_nextRandom;

static void CountingRandom(uint8_t *out, size_t length)
{
	for (size_t i = 0; i < length; i++)
		out[i] = s_nextRandom++;
}

static void MadeUpUser(unsigned char *user, unsigned char id, const char *gamertag)
{
	memset(user, 0, XL_USER_SIZE);
	user[XL_USER_XUID] = id;
	user[XL_USER_XUID + 7] = 0x00;
	user[XL_USER_XUID + 6] = 0x09;   // (an account's xuids have 0x0009 at the top)
	strcpy((char *)user + XL_USER_GAMERTAG, gamertag);
	user[XL_USER_OPTIONS] = 1;       // a passcode
	user[XL_USER_PASSCODE] = 1;
	strcpy((char *)user + XL_USER_DOMAIN, "xbox.com");
	strcpy((char *)user + XL_USER_REALM, "PASSPORT.NET");
	for (int i = 0; i < 16; i++)
		user[XL_USER_KEY + i] = (unsigned char)(id * 16 + i);
	user[XL_USER_TIME] = 0x5A;
}

static void TestLiveAccounts()
{
	// A config sector: tag, versions, trailer and checksum.
	unsigned char data[XL_SECTOR_DATA];
	for (int i = 0; i < XL_SECTOR_DATA; i++)
		data[i] = (unsigned char)(i * 7);
	unsigned char raw[XL_SECTOR_SIZE];
	XlConfigSectorEncode(data, raw);
	CheckStr("sector head", HexOf(raw, 12), "682513790100000001000000", __LINE__);
	CheckStr("sector trailer", HexOf(raw + 0x1FC, 4), "000055aa", __LINE__);
	// (The checksum: the ones' complement of the dwords folded into 32 bits,
	// so the whole sector's sum folds to all ones.)
	unsigned long long sum = 0;
	for (int i = 0; i < XL_SECTOR_SIZE; i += 4)
		sum += (unsigned)(raw[i] | (raw[i + 1] << 8) | (raw[i + 2] << 16) | ((unsigned)raw[i + 3] << 24));
	unsigned folded = (unsigned)sum + (unsigned)(sum >> 32);
	if (folded < (unsigned)sum)
		folded++;
	CHECK(folded == 0xFFFFFFFF);
	unsigned char back[XL_SECTOR_DATA];
	CHECK(XlConfigSectorDecode(raw, back) && memcmp(back, data, sizeof(data)) == 0);
	raw[100] ^= 1;
	CHECK(!XlConfigSectorDecode(raw, back));
	raw[100] ^= 1;
	raw[4] = 0;   // (a version of 0)
	CHECK(!XlConfigSectorDecode(raw, back));

	// Records: signed and checked, with the hard disk's key and a memory
	// unit's (a made-up hard disk key: nothing of a real console's).
	unsigned char hdKey[16];
	for (int i = 0; i < 16; i++)
		hdKey[i] = (unsigned char)(0xA0 + i);
	unsigned char user[XL_USER_SIZE];
	MadeUpUser(user, 0x11, "Tester");
	unsigned char record[XL_USER_SIZE];
	memcpy(record, user, XL_USER_SIZE);
	unsigned char iv[8] = {9, 8, 7, 6, 5, 4, 3, 2};
	XlSignUserRecord(record, hdKey, iv);
	CHECK(memcmp(record + XL_USER_KEY, user + XL_USER_KEY, 16) != 0);   // (encrypted)
	CHECK(memcmp(record, user, XL_USER_KEY) == 0);
	unsigned char check[XL_USER_SIZE];
	memcpy(check, record, XL_USER_SIZE);
	CHECK(XlVerifyUserRecord(check, hdKey, iv));
	CHECK(memcmp(check + XL_USER_KEY, user + XL_USER_KEY, 16) == 0);   // (decrypted)
	memcpy(check, record, XL_USER_SIZE);
	unsigned char otherIv[8] = {9, 8, 7, 6, 5, 4, 3, 3};
	CHECK(!XlVerifyUserRecord(check, hdKey, otherIv));
	memcpy(check, record, XL_USER_SIZE);
	CHECK(!XlVerifyUserRecord(check, NULL, NULL));
	memcpy(check, record, XL_USER_SIZE);
	check[XL_USER_GAMERTAG] ^= 1;
	CHECK(!XlVerifyUserRecord(check, hdKey, iv));
	// A memory unit's: readable on any console, and says where it is.
	unsigned char muRecord[XL_USER_RECORD_SIZE];
	XlMemoryUnitRecordFromUser(user, muRecord);
	unsigned char fromUnit[XL_USER_SIZE];
	CHECK(XlUserFromMemoryUnitRecord(muRecord, 1 * 2 + 1, fromUnit));
	CHECK(memcmp(fromUnit + XL_USER_KEY, user + XL_USER_KEY, 16) == 0);
	CHECK(fromUnit[XL_USER_OPTIONS + 3] == 0xB0 && fromUnit[XL_USER_OPTIONS] == 1);
	unsigned char empty[XL_USER_RECORD_SIZE];
	XlMemoryUnitRecordFromUser(NULL, empty);
	CHECK(!XlUserFromMemoryUnitRecord(empty, 0, fromUnit));

	// The hard disk's accounts.
	CMemoryConfig config;
	s_nextRandom = 1;
	unsigned char users[XL_USERS_ON_HARD_DISK * XL_USER_SIZE];
	CHECK(XlGetHardDiskUsers(&config, hdKey, users) == 0);
	unsigned char second[XL_USER_SIZE];
	MadeUpUser(second, 0x22, "Second");
	CHECK(XlAddHardDiskUser(&config, hdKey, user, CountingRandom) == XL_S_OK);
	CHECK(XlAddHardDiskUser(&config, hdKey, second, CountingRandom) == XL_S_OK);
	CHECK(XlGetHardDiskUsers(&config, hdKey, users) == 2);
	CHECK(memcmp(users, user, XL_USER_SIGNATURE) == 0);   // (read back with its signature)
	CHECK(memcmp(users + XL_USER_SIZE, second, XL_USER_SIGNATURE) == 0);
	// The index: used, then the IV each record was signed with.
	unsigned char index[XL_SECTOR_DATA];
	CHECK(XlLoadConfigSector(&config, XL_SECTOR_INDEX, index));
	CheckStr("index", HexOf(index, 24), "01000000010203040506070801000000090a0b0c0d0e0f10", __LINE__);
	CHECK(XlGetHardDiskUsers(&config, otherIv, users) == 0);   // (another console's key)
	// The same account again replaces it, with a new IV.
	strcpy((char *)user + XL_USER_GAMERTAG, "Renamed");
	CHECK(XlAddHardDiskUser(&config, hdKey, user, CountingRandom) == XL_S_OK);
	CHECK(XlGetHardDiskUsers(&config, hdKey, users) == 2);
	CheckStr("replaced", std::string((char *)users + XL_USER_GAMERTAG), "Renamed", __LINE__);
	XlLoadConfigSector(&config, XL_SECTOR_INDEX, index);
	CheckStr("new iv", HexOf(index + 4, 8), "1112131415161718", __LINE__);
	// Removing clears the index entry; the slot is used again.
	CHECK(XlRemoveHardDiskUser(&config, hdKey, user) == XL_S_OK);
	CHECK(XlRemoveHardDiskUser(&config, hdKey, user) == XL_E_NOT_FOUND);
	CHECK(XlGetHardDiskUsers(&config, hdKey, users) == 1);
	CHECK(memcmp(users, second, XL_USER_SIGNATURE) == 0);
	for (int i = 0; i < 7; i++)
	{
		unsigned char more[XL_USER_SIZE];
		MadeUpUser(more, (unsigned char)(0x30 + i), "More");
		CHECK(XlAddHardDiskUser(&config, hdKey, more, CountingRandom) == XL_S_OK);
	}
	CHECK(XlGetHardDiskUsers(&config, hdKey, users) == 8);
	CHECK(users[XL_USER_XUID] == 0x30);   // (in slot 0, which was freed)
	unsigned char ninth[XL_USER_SIZE];
	MadeUpUser(ninth, 0x40, "Ninth");
	CHECK(XlAddHardDiskUser(&config, hdKey, ninth, CountingRandom) == XL_E_OUTOFMEMORY);
	// A record gone bad frees its slot for a new account.
	config.m_sectors[XL_SECTOR_FIRST_USER + 3][40] ^= 1;
	CHECK(XlGetHardDiskUsers(&config, hdKey, users) == 7);
	CHECK(XlAddHardDiskUser(&config, hdKey, ninth, CountingRandom) == XL_S_OK);
	config.m_failWrites = true;
	CHECK(XlAddHardDiskUser(&config, hdKey, second, CountingRandom) == XL_E_FAIL);
	config.m_failWrites = false;

	// The machine account (sector 1, the fixed IV).
	unsigned char machine[XL_USER_SIZE];
	CHECK(!XlLoadMachineAccount(&config, hdKey, machine));
	MadeUpUser(user, 0x77, "");
	memcpy(user + XL_USER_GAMERTAG, "123456789012", 12);
	CHECK(XlSaveMachineAccount(&config, hdKey, user));
	CHECK(XlLoadMachineAccount(&config, hdKey, machine));
	CHECK(memcmp(machine, user, XL_USER_SIGNATURE) == 0);
	CHECK(!XlLoadMachineAccount(&config, otherIv, machine));
}

static void TestLiveKerberosCrypto()
{
	unsigned char digest[20];
	XlMd5Digest("abc", 3, digest);
	CheckStr("md5", HexOf(digest, 16), "900150983cd24fb0d6963f7d28e17f72", __LINE__);
	unsigned char key[16];
	memset(key, 0x0B, 16);
	XlHmacMd5(key, 16, "Hi ", 3, "There", 5, digest);   // (RFC 2202)
	CheckStr("hmac-md5", HexOf(digest, 16), "9294727a3638bb1c13f48ef8158bfc9d", __LINE__);
	unsigned char text[9];
	memcpy(text, "Plaintext", 9);
	XlRc4 rc4;
	XlRc4Init(&rc4, "Key", 3);
	XlRc4Crypt(&rc4, text, 9);
	CheckStr("rc4", HexOf(text, 9), "bbf316e8d940af0ad3", __LINE__);

	// RC4-HMAC: back again with the same key and usage, not otherwise.
	for (int i = 0; i < 16; i++)
		key[i] = (unsigned char)(i * 3);
	const char *plain = "a Kerberos message";
	unsigned char confounder[8] = {1, 2, 3, 4, 5, 6, 7, 8};
	unsigned char cipher[64];
	XlRc4HmacEncrypt(key, 1, confounder, plain, strlen(plain), cipher);
	unsigned char back[64];
	unsigned char gotConfounder[8];
	CHECK(XlRc4HmacDecrypt(key, 1, cipher, strlen(plain) + 24, back, gotConfounder));
	CHECK(memcmp(back, plain, strlen(plain)) == 0 && memcmp(gotConfounder, confounder, 8) == 0);
	CHECK(!XlRc4HmacDecrypt(key, 2, cipher, strlen(plain) + 24, back));
	cipher[30] ^= 1;
	CHECK(!XlRc4HmacDecrypt(key, 1, cipher, strlen(plain) + 24, back));

	// DER.
	XlBytes value = XlDerInteger(0);
	CheckStr("int 0", HexOf(&value[0], value.size()), "020100", __LINE__);
	value = XlDerInteger(128);
	CheckStr("int 128", HexOf(&value[0], value.size()), "02020080", __LINE__);
	value = XlDerInteger(-1);
	CheckStr("int -1", HexOf(&value[0], value.size()), "0201ff", __LINE__);
	value = XlDerInteger(0x29FF1B8F);
	CheckStr("int nonce", HexOf(&value[0], value.size()), "020429ff1b8f", __LINE__);
	value = XlDerInteger(4294967295u);
	CheckStr("int unsigned", HexOf(&value[0], value.size()), "020500ffffffff", __LINE__);
	XlBytes big(300, 7);
	value = XlDerOctets(&big[0], big.size());
	CheckStr("long length", HexOf(&value[0], 4), "0482012c", __LINE__);
	// 2001-02-03 04:05:06 UTC.
	const unsigned long long when = 126256467060000000ull;
	value = XlDerTime(when);
	CheckStr("time", std::string((char *)&value[2], value.size() - 2), "20010203040506Z", __LINE__);
	XlDerItem item;
	unsigned long long back64 = 0;
	CHECK(XlDerParse(&value[0], value.size(), &item) && XlDerGetTime(item, (uint64_t *)&back64) && back64 == when);
	value = XlDerTime(when + 1000ull * 365 * 24 * 3600 * 10000000);   // (past 2037: 2037)
	CHECK(memcmp(&value[2], "2037", 4) == 0);
}

// A machine account service request and its reply, made up, the KDC's
// side played by the test.
static void TestLiveKerberos()
{
	XlAsRequest request;
	request.name = "123456789012";
	request.domain = "";
	request.realm = XL_MACS_REALM;
	request.serviceRealm = XL_MACS_REALM;
	for (int i = 0; i < 16; i++)
		request.key[i] = (unsigned char)(0x30 + i);
	request.titleId = 0xFFFE0000;
	request.titleVersion = 0x185EAD00;
	request.libraryVersion = XL_LIBRARY_VERSION;
	request.time = 130000000000000000ull + 1234560;
	request.prePreAuthTime = request.time + 10;
	request.nonce = 0x9234ABCD;   // (the top bit set: written as a negative INTEGER)
	memset(request.confounder, 0x5A, 8);
	XlBytes packet = XlBuildAsRequest(request);
	CheckStr("as-req head", HexOf(&packet[0], 2), "6a82", __LINE__);
	CHECK(HexOf(&packet[0], packet.size()).find("a70602049234abcd") != std::string::npos);
	// The client version text, as the retail library writes it.
	std::string all((char *)&packet[0], packet.size());
	CHECK(all.find(std::string("Xbox Version=1.00.5849.3 Title=0xFFFE0000 TitleVersion=408857856\0", 65)) !=
	      std::string::npos);
	CHECK(all.find("krbtgt") != std::string::npos && all.find("123456789012") != std::string::npos);
	// Read back (as the KDC does) and built again: the same bytes.
	XlAsRequest read;
	CHECK(XlReadAsRequest(&packet[0], packet.size(), request.key, &read));
	CHECK(read.name == request.name && read.realm == request.realm && read.serviceRealm == request.serviceRealm);
	CHECK(read.nonce == request.nonce && read.titleId == request.titleId && read.titleVersion == request.titleVersion);
	CHECK(read.prePreAuthTime == request.prePreAuthTime && read.time / 10 == request.time / 10);
	CHECK(memcmp(read.confounder, request.confounder, 8) == 0);
	XlBytes again = XlBuildAsRequest(read);
	CHECK(again == packet);
	unsigned char wrongKey[16];
	memset(wrongKey, 1, 16);
	CHECK(!XlReadAsRequest(&packet[0], packet.size(), wrongKey, &read));
	// A name with a domain and a space.
	CheckStr("client name", XlClientName("Some One", "xbox.com"), "Some_One@xbox.com", __LINE__);

	// The reply: a new machine account (pre-authentication 203, with the
	// nonce key), the ticket and the session key.
	unsigned char account[84];
	for (int i = 0; i < 84; i++)
		account[i] = (unsigned char)(i + 1);
	unsigned char nonceKey[16];
	XlNonceHmacKey(request.key, request.nonce, nonceKey);
	unsigned char conf[8] = {9, 9, 9, 9, 9, 9, 9, 9};
	unsigned char sealed[84 + 24];
	XlRc4HmacEncrypt(nonceKey, 1203, conf, account, 84, sealed);
	XlBytes encrypted;
	XlDerAppend(encrypted, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(encrypted, XlDerContext(2, XlDerOctets(sealed, sizeof(sealed))));
	XlBytes encryptedSeq = XlDerTlv(XL_DER_SEQUENCE, encrypted);
	XlBytes pa;
	XlDerAppend(pa, XlDerContext(1, XlDerInteger(XL_PA_XBOX_ACCOUNT_CREATION)));
	XlDerAppend(pa, XlDerContext(2, XlDerOctets(&encryptedSeq[0], encryptedSeq.size())));
	XlBytes padata = XlDerTlv(XL_DER_SEQUENCE, XlDerTlv(XL_DER_SEQUENCE, pa));
	XlBytes ticketSeq;
	XlDerAppend(ticketSeq, XlDerContext(0, XlDerInteger(5)));
	XlDerAppend(ticketSeq, XlDerContext(1, XlDerGeneralString("MACS.XBOX.COM")));
	XlBytes ticket = XlDerTlv((uint8_t)XL_DER_APPLICATION(1), XlDerTlv(XL_DER_SEQUENCE, ticketSeq));
	unsigned char session[16];
	for (int i = 0; i < 16; i++)
		session[i] = (unsigned char)(0xC0 + i);
	XlBytes keySeq;
	XlDerAppend(keySeq, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(keySeq, XlDerContext(1, XlDerOctets(session, 16)));
	XlBytes part;
	XlDerAppend(part, XlDerContext(0, XlDerTlv(XL_DER_SEQUENCE, keySeq)));
	XlDerAppend(part, XlDerContext(2, XlDerInteger((int32_t)request.nonce)));
	XlDerAppend(part, XlDerContext(5, XlDerTimeText("20261217010203Z")));
	XlDerAppend(part, XlDerContext(7, XlDerTimeText("20261217090203Z")));
	XlBytes partBytes = XlDerTlv((uint8_t)XL_DER_APPLICATION(25), XlDerTlv(XL_DER_SEQUENCE, part));
	XlBytes partSealed(partBytes.size() + 24);
	XlRc4HmacEncrypt(request.key, 8, conf, &partBytes[0], partBytes.size(), &partSealed[0]);
	XlBytes encPart;
	XlDerAppend(encPart, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(encPart, XlDerContext(2, XlDerOctets(&partSealed[0], partSealed.size())));
	XlBytes rep;
	XlDerAppend(rep, XlDerContext(0, XlDerInteger(5)));
	XlDerAppend(rep, XlDerContext(1, XlDerInteger(XL_KRB_AS_REP)));
	XlDerAppend(rep, XlDerContext(2, padata));
	XlDerAppend(rep, XlDerContext(3, XlDerGeneralString("MACS.XBOX.COM")));
	XlDerAppend(rep, XlDerContext(5, ticket));
	XlDerAppend(rep, XlDerContext(6, XlDerTlv(XL_DER_SEQUENCE, encPart)));
	XlBytes reply = XlDerTlv((uint8_t)XL_DER_APPLICATION(XL_KRB_AS_REP), XlDerTlv(XL_DER_SEQUENCE, rep));
	uint32_t nonces[2] = {0x11111111, request.nonce};
	XlKdcReply parsed;
	CHECK(XlParseKdcReply(&reply[0], reply.size(), request.key, nonces, 2, &parsed));
	CHECK(parsed.messageType == XL_KRB_AS_REP && parsed.nonce == request.nonce);
	CHECK(memcmp(parsed.sessionKey, session, 16) == 0 && parsed.ticket == ticket);
	CHECK(parsed.clientRealm == "MACS.XBOX.COM");
	CHECK(parsed.hasMachineAccount && memcmp(parsed.machineAccount, account, 84) == 0);
	CHECK(parsed.endTime > parsed.authTime);
	// Not a nonce sent, or another key: refused.
	CHECK(!XlParseKdcReply(&reply[0], reply.size(), request.key, nonces, 1, &parsed));
	CHECK(!XlParseKdcReply(&reply[0], reply.size(), wrongKey, nonces, 2, &parsed));

	// A KRB-ERROR: its code and the KDC's time.
	XlBytes error;
	XlDerAppend(error, XlDerContext(0, XlDerInteger(5)));
	XlDerAppend(error, XlDerContext(1, XlDerInteger(XL_KRB_ERROR)));
	XlDerAppend(error, XlDerContext(4, XlDerTimeText("20010203040506Z")));
	XlDerAppend(error, XlDerContext(5, XlDerInteger(0)));
	XlDerAppend(error, XlDerContext(6, XlDerInteger(XL_KRB_AP_ERR_SKEW)));
	XlBytes errorBytes = XlDerTlv((uint8_t)XL_DER_APPLICATION(XL_KRB_ERROR), XlDerTlv(XL_DER_SEQUENCE, error));
	CHECK(XlParseKdcReply(&errorBytes[0], errorBytes.size(), request.key, nonces, 2, &parsed));
	CHECK(parsed.messageType == XL_KRB_ERROR && parsed.errorCode == XL_KRB_AP_ERR_SKEW);
	CHECK(parsed.serverTime == 126256467060000000ull);
}

// A TGS-REQ for the security gateway and its reply, made up, with the
// service request checked against the one the MS online dashboard sent.
static void TestLiveKerberosTgs()
{
	XlTgsRequest request;
	request.clientName = "MACHINE0001";
	request.clientRealm = "MACHINES.XBOX.COM";
	XlBytes ticketSeq;
	XlDerAppend(ticketSeq, XlDerContext(0, XlDerInteger(5)));
	request.ticket = XlDerTlv((uint8_t)XL_DER_APPLICATION(1), XlDerTlv(XL_DER_SEQUENCE, ticketSeq));
	for (int i = 0; i < 16; i++)
		request.sessionKey[i] = (unsigned char)(0x70 + i);
	request.realm = "XBOX.COM";
	request.gateway = "S4";
	request.titleId = 0xFFFE0000;
	request.titleVersion = 0x185EAD00;
	request.titleRegions = 0x7FFFFFFF;
	request.libraryBuild = 5849;
	request.libraryQfe = 3;
	memset(request.userXuids, 0, sizeof(request.userXuids));
	const unsigned services[4] = {4, 5, 11, 20};
	request.serviceCount = 4;
	memset(request.services, 0, sizeof(request.services));
	memcpy(request.services, services, sizeof(services));
	request.libraryVersion = XL_LIBRARY_VERSION;
	request.time = 130000000000000000ull + 4567890;
	request.nonce = 0xB4D3A537;
	memset(request.authenticatorConfounder, 0x11, 8);
	memset(request.serviceRequestConfounder, 0x22, 8);

	// The service request, as the online dashboard (title FFFE0000,
	// library 5849 QFE 3, the machine alone) sent it.
	unsigned char service[108];
	XlServiceRequest(request, service);
	CheckStr("service request", HexOf(service, 108),
	         "01006c0001000000d91603000000feff00ad5e18ffffff7f000000000000000000000000000000000000000000000000"
	         "00000000000000000400000004000000050000000b000000140000000000000000000000000000000000000000000000"
	         "000000000000000000000000",
	         __LINE__);

	XlBytes packet = XlBuildTgsRequest(request);
	XlDerItem outer, seq, body, padata, entry, field;
	CHECK(XlDerParse(&packet[0], packet.size(), &outer) && outer.tag == XL_DER_APPLICATION(XL_KRB_TGS_REQ));
	CHECK(XlDerInner(outer, &seq) && XlDerField(seq, 4, &body) && XlDerField(seq, 3, &padata));
	// The body's nonce: signed.
	CHECK(HexOf(body.start, body.size).find("a7060204b4d3a537") != std::string::npos);
	// Pre-authentication: 201, 206, 1, 131.
	int types[8], count = 0;
	const unsigned char *p = padata.data;
	const unsigned char *end = padata.data + padata.length;
	XlDerItem apReq, serviceRequest;
	while (p < end && count < 8 && XlDerNext(&p, end, &entry))
	{
		int64_t type = 0;
		XlDerField(entry, 1, &field);
		XlDerGetInteger(field, &type);
		types[count++] = (int)type;
		if (type == XL_PA_TGS_REQ)
			XlDerField(entry, 2, &apReq);
		if (type == XL_PA_XBOX_SERVICE_REQUEST)
			XlDerField(entry, 2, &serviceRequest);
	}
	CHECK(count == 4 && types[0] == 201 && types[1] == 206 && types[2] == 1 && types[3] == 131);
	// The authenticator: with the session key, usage 7; its checksum the
	// MD5 of the body; the nonce again, unsigned.
	XlDerItem ap, apSeq, authenticator, cipher;
	CHECK(XlDerParse(apReq.data, apReq.length, &ap) && XlDerInner(ap, &apSeq) && XlDerField(apSeq, 4, &authenticator) &&
	      XlDerField(authenticator, 2, &cipher));
	std::vector<unsigned char> plain(cipher.length - 24);
	CHECK(XlRc4HmacDecrypt(request.sessionKey, 7, cipher.data, cipher.length, &plain[0]));
	unsigned char md5[16];
	XlMd5Digest(body.start, body.size, md5);
	std::string auth = HexOf(&plain[0], plain.size());
	CHECK(auth.find(HexOf(md5, 16)) != std::string::npos);
	CHECK(auth.find("a707020500b4d3a537") != std::string::npos);
	// The service request: with the nonce key, usage 1201.
	XlDerItem srEncrypted, srCipher;
	CHECK(XlDerParse(serviceRequest.data, serviceRequest.length, &srEncrypted) && XlDerField(srEncrypted, 2, &srCipher));
	unsigned char nonceKey[16];
	XlNonceHmacKey(request.sessionKey, request.nonce, nonceKey);
	unsigned char srPlain[108];
	CHECK(srCipher.length == 132 && XlRc4HmacDecrypt(nonceKey, 1201, srCipher.data, srCipher.length, srPlain) &&
	      memcmp(srPlain, service, 108) == 0);

	// The reply: the gateway's ticket and session key, and the service
	// addresses (pre-authentication 202).
	unsigned char raw[XL_SERVICE_ADDRESS_SIZE];
	memset(raw, 0, sizeof(raw));
	raw[36] = 0x40;                                          // bandwidth
	raw[72] = 10, raw[73] = 0, raw[74] = 2, raw[75] = 2;     // the gateway
	for (int i = 0; i < 4; i++)
	{
		raw[80 + i * 12] = (unsigned char)services[i];
		raw[80 + i * 12 + 8] = 80;
	}
	unsigned char conf[8] = {3, 3, 3, 3, 3, 3, 3, 3};
	unsigned char sealed[XL_SERVICE_ADDRESS_SIZE + 24];
	XlRc4HmacEncrypt(nonceKey, 1202, conf, raw, sizeof(raw), sealed);
	XlBytes encrypted;
	XlDerAppend(encrypted, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(encrypted, XlDerContext(2, XlDerOctets(sealed, sizeof(sealed))));
	XlBytes encryptedSeq = XlDerTlv(XL_DER_SEQUENCE, encrypted);
	XlBytes pa;
	XlDerAppend(pa, XlDerContext(1, XlDerInteger(XL_PA_XBOX_SERVICE_ADDRESS)));
	XlDerAppend(pa, XlDerContext(2, XlDerOctets(&encryptedSeq[0], encryptedSeq.size())));
	unsigned char gatewayKey[16];
	memset(gatewayKey, 0x5C, 16);
	XlBytes keySeq;
	XlDerAppend(keySeq, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(keySeq, XlDerContext(1, XlDerOctets(gatewayKey, 16)));
	XlBytes part;
	XlDerAppend(part, XlDerContext(0, XlDerTlv(XL_DER_SEQUENCE, keySeq)));
	XlDerAppend(part, XlDerContext(2, XlDerInteger((int32_t)request.nonce)));
	XlBytes partBytes = XlDerTlv((uint8_t)XL_DER_APPLICATION(26), XlDerTlv(XL_DER_SEQUENCE, part));
	XlBytes partSealed(partBytes.size() + 24);
	XlRc4HmacEncrypt(request.sessionKey, 8, conf, &partBytes[0], partBytes.size(), &partSealed[0]);
	XlBytes encPart;
	XlDerAppend(encPart, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(encPart, XlDerContext(2, XlDerOctets(&partSealed[0], partSealed.size())));
	XlBytes rep;
	XlDerAppend(rep, XlDerContext(0, XlDerInteger(5)));
	XlDerAppend(rep, XlDerContext(1, XlDerInteger(XL_KRB_TGS_REP)));
	XlDerAppend(rep, XlDerContext(2, XlDerTlv(XL_DER_SEQUENCE, XlDerTlv(XL_DER_SEQUENCE, pa))));
	XlDerAppend(rep, XlDerContext(3, XlDerGeneralString("MACHINES.XBOX.COM")));
	XlDerAppend(rep, XlDerContext(5, request.ticket));
	XlDerAppend(rep, XlDerContext(6, XlDerTlv(XL_DER_SEQUENCE, encPart)));
	XlBytes reply = XlDerTlv((uint8_t)XL_DER_APPLICATION(XL_KRB_TGS_REP), XlDerTlv(XL_DER_SEQUENCE, rep));
	XlKdcReply parsed;
	CHECK(XlParseKdcReply(&reply[0], reply.size(), request.sessionKey, &request.nonce, 1, &parsed));
	CHECK(parsed.messageType == XL_KRB_TGS_REP && memcmp(parsed.sessionKey, gatewayKey, 16) == 0);
	CHECK(parsed.hasServiceAddress && parsed.serviceAddress.bandwidth == 0x40);
	CHECK(memcmp(parsed.serviceAddress.gatewayAddress, raw + 72, 4) == 0);
	CHECK(parsed.serviceAddress.services[3].id == 20 && parsed.serviceAddress.services[3].port == 80);
}

static void FromHexBytes(const char *hex, std::vector<unsigned char> &out)
{
	out.clear();
	for (size_t i = 0; hex[i] && hex[i + 1]; i += 2)
	{
		unsigned value;
		sscanf(hex + i, "%2x", &value);
		out.push_back((unsigned char)value);
	}
}

// The security gateway's key exchange and XSP, the test playing the
// gateway. The Diffie-Hellman values were computed with Python's own big
// integers.
static void TestLiveSecure()
{
	unsigned char x[XL_DH_SIZE], y[XL_DH_SIZE], value[XL_DH_SIZE], shared[XL_DH_SIZE];
	for (int i = 0; i < XL_DH_SIZE; i++)
	{
		x[i] = (unsigned char)(i * 7 + 3);
		y[i] = (unsigned char)(i * 13 + 5);
	}
	XlDhPublic(x, value);
	CheckStr("g^x", HexOf(value, XL_DH_SIZE),
	         "325457ffa06a4a4aff27e3eb2a2012894ccecf2018fe84138a2b6ba8135380e75c8aff4591fd2f98a6f8f198d4cf1fd2"
	         "39bc8a5fe4431a7aad84c9a90b5f007f6d838166f6ea3dac9a9e38fb4c83ffe71ace25bef8e610d18bdb877cf2e53cd2",
	         __LINE__);
	unsigned char gy[XL_DH_SIZE];
	XlDhPublic(y, gy);
	CheckStr("g^y", HexOf(gy, XL_DH_SIZE),
	         "899d3862ab96674792fc4e8548ae5196a4b53f2d54a7777b921fe12d5c5e7c351dbcedb6de1df0cd06b8abf054a421e4"
	         "1dfdc06221a30724d33dc325cef52dff459fd2236fc142385d486a056d5b91a1d4e1ad1d913c15e9bc9e64497fcdef8e",
	         __LINE__);
	XlDhShared(x, gy, shared);
	CheckStr("shared", HexOf(shared, XL_DH_SIZE),
	         "636948679958029ec5538a428a8b4faefb056d2e5dd8b65a45bd2b8e876e4ab54373645f61860742b0392a770e39c18c"
	         "9e3fad039a94c73dff71bbe24dfe54da4b30c9ace5dff69d877dffe016317bc12741e09b2599f2368edd930e593cee2e",
	         __LINE__);
	unsigned char check[XL_DH_SIZE];
	memset(check, 0, sizeof(check));
	CHECK(XlDhValueInvalid(check));
	check[0] = 1;
	CHECK(XlDhValueInvalid(check));
	CHECK(!XlDhValueInvalid(value));
	memset(check, 0xFF, sizeof(check));
	CHECK(XlDhValueInvalid(check));

	unsigned char seed[8] = {1, 0, 0, 0, 2, 0, 0, 0};
	unsigned char iv[8];
	XlXspIv(seed, 3, iv);
	CheckStr("iv", HexOf(iv, 8), "0300000006000000", __LINE__);

	// The request.
	XlKeyExRequest request;
	request.spi = 0x00A65E00;
	for (int i = 0; i < 8; i++)
		request.nonce[i] = (unsigned char)(0xA0 + i);
	request.keyId = 0;
	request.primary = true;
	memcpy(request.dhValue, value, XL_DH_SIZE);
	XlBytes ticketSeq;
	XlDerAppend(ticketSeq, XlDerContext(0, XlDerInteger(5)));
	request.ap.ticket = XlDerTlv((uint8_t)XL_DER_APPLICATION(1), XlDerTlv(XL_DER_SEQUENCE, ticketSeq));
	unsigned char session[16];
	for (int i = 0; i < 16; i++)
		session[i] = (unsigned char)(0x90 + i);
	memcpy(request.ap.sessionKey, session, 16);
	request.ap.clientName = "MACHINE0001";
	request.ap.clientRealm = "MACHINES.XBOX.COM";
	request.ap.time = 130000000000000000ull + 7777770;
	memset(request.ap.confounder, 0x44, 8);
	memset(request.padding, 0x5A, sizeof(request.padding));
	XlBytes packet = XlBuildKeyExRequest(request);
	CHECK(packet.size() == 1336);
	CheckStr("kex head", HexOf(&packet[0], 12), "000000000258180000000100", __LINE__);
	// The AP-REQ's checksum: the HMAC of the header and the value.
	unsigned char mac[20];
	XlHmacSha1(session, 16, &packet[4], 124, NULL, 0, mac);
	CHECK(HexOf(&packet[0], packet.size()).find("a0040202ff7da1160414" + HexOf(mac, 20)) == std::string::npos);
	// (it's inside the encrypted authenticator: decrypt it.)
	XlDerItem ap, apSeq, auth, cipher;
	size_t apLength = packet[4 + 124 + 2] | (packet[4 + 124 + 3] << 8);
	CHECK(XlDerParse(&packet[4 + 128], apLength - 4, &ap) && XlDerInner(ap, &apSeq) && XlDerField(apSeq, 4, &auth) &&
	      XlDerField(auth, 2, &cipher));
	std::vector<unsigned char> authPlain(cipher.length - 24);
	CHECK(XlRc4HmacDecrypt(session, 11, cipher.data, cipher.length, &authPlain[0]));
	CHECK(HexOf(&authPlain[0], authPlain.size()).find("a0040202ff7da1160414" + HexOf(mac, 20)) != std::string::npos);

	// The gateway's answer, built here: its keys are the Xbox's the other
	// way round.
	unsigned char gatewayNonce[8] = {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7};
	XlXspKeys xboxSend, xboxReceive;
	XlDeriveXspKeys(session, shared, request.nonce, gatewayNonce, &xboxSend, &xboxReceive);
	XlBytes reply(4, 0);
	unsigned char header[64];
	memset(header, 0, sizeof(header));
	header[0] = 0x03, header[1] = 0x58, header[2] = 64, header[6] = 2;
	memcpy(header + 8, &packet[4 + 8], 4);              // the Xbox's SPI
	header[12] = 0x00, header[13] = 0xCD, header[14] = 0xAB, header[15] = 0x00;   // the gateway's
	memcpy(header + 16, request.nonce, 8);
	memcpy(header + 24, gatewayNonce, 8);
	unsigned char settings[32];
	memset(settings, 0, sizeof(settings));
	settings[26] = 12, settings[28] = 12;
	memcpy(header + 32, settings, 32);
	XlDesKey des;
	XlDesSetKey(&des, xboxReceive.desKey, 1);
	unsigned char feedback[8];
	memcpy(feedback, gatewayNonce, 8);
	XlDesCbc(&des, 1, header + 32, 32, feedback);
	reply.insert(reply.end(), header, header + 64);
	unsigned char head[4] = {0x80, 0x58, 100, 0};
	reply.insert(reply.end(), head, head + 4);
	reply.insert(reply.end(), gy, gy + XL_DH_SIZE);
	std::vector<unsigned char> config(0x118, 0x11);
	std::vector<unsigned char> sealedConfig = config;
	memcpy(feedback, gatewayNonce, 8);
	XlDesCbc(&des, 1, &sealedConfig[0], sealedConfig.size(), feedback);
	unsigned char configHead[4] = {0x87, 0x58, 0x1C, 0x01};
	reply.insert(reply.end(), configHead, configHead + 4);
	reply.insert(reply.end(), sealedConfig.begin(), sealedConfig.end());
	unsigned char signedMac[20];
	XlHmacSha1(session, 16, &reply[4], reply.size() - 4, NULL, 0, signedMac);
	XlBytes subkey;
	XlDerAppend(subkey, XlDerContext(0, XlDerInteger(-131)));
	XlDerAppend(subkey, XlDerContext(1, XlDerOctets(signedMac, 20)));
	XlBytes part;
	XlDerAppend(part, XlDerContext(0, XlDerTime(request.ap.time)));
	XlDerAppend(part, XlDerContext(1, XlDerInteger((int64_t)(request.ap.time / 10 % 1000000))));
	XlDerAppend(part, XlDerContext(2, XlDerTlv(XL_DER_SEQUENCE, subkey)));
	XlBytes partBytes = XlDerTlv((uint8_t)XL_DER_APPLICATION(27), XlDerTlv(XL_DER_SEQUENCE, part));
	XlBytes partSealed(partBytes.size() + 24);
	unsigned char conf[8] = {7, 7, 7, 7, 7, 7, 7, 7};
	XlRc4HmacEncrypt(session, 12, conf, &partBytes[0], partBytes.size(), &partSealed[0]);
	XlBytes encrypted;
	XlDerAppend(encrypted, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(encrypted, XlDerContext(2, XlDerOctets(&partSealed[0], partSealed.size())));
	XlBytes apRep;
	XlDerAppend(apRep, XlDerContext(0, XlDerInteger(5)));
	XlDerAppend(apRep, XlDerContext(1, XlDerInteger(15)));
	XlDerAppend(apRep, XlDerContext(2, XlDerTlv(XL_DER_SEQUENCE, encrypted)));
	XlBytes apRepBytes = XlDerTlv((uint8_t)XL_DER_APPLICATION(15), XlDerTlv(XL_DER_SEQUENCE, apRep));
	unsigned char apHead[4] = {0x83, 0x58, (unsigned char)(apRepBytes.size() + 4), (unsigned char)((apRepBytes.size() + 4) >> 8)};
	reply.insert(reply.end(), apHead, apHead + 4);
	reply.insert(reply.end(), apRepBytes.begin(), apRepBytes.end());

	XlKeyExReply parsed;
	uint64_t times[2] = {request.ap.time - 30000000, request.ap.time};
	CHECK(XlParseKeyExReply(&reply[0], reply.size(), session, request.spi, request.nonce, x, times, 2, &parsed));
	CHECK(parsed.gatewaySpi == 0x00ABCD00 && parsed.matchedTime == request.ap.time && parsed.send.triple);
	CHECK(memcmp(parsed.send.hmacKey, xboxSend.hmacKey, 16) == 0 && memcmp(parsed.receive.desKey, xboxReceive.desKey, 24) == 0);
	CHECK(parsed.settings[26] == 12 && parsed.config == config);
	// Tampered with, or not the request's: refused.
	reply[4 + 64 + 10] ^= 1;
	CHECK(!XlParseKeyExReply(&reply[0], reply.size(), session, request.spi, request.nonce, x, times, 2, &parsed));
	reply[4 + 64 + 10] ^= 1;
	CHECK(!XlParseKeyExReply(&reply[0], reply.size(), session, request.spi + 0x100, request.nonce, x, times, 2, &parsed));
	CHECK(!XlParseKeyExReply(&reply[0], reply.size(), session, request.spi, request.nonce, x, times, 1, &parsed));

	// XSP: a gateway message out, and back as the gateway reads it.
	XlXspPacket message;
	XlXspPacketInit(&message, XL_XSP_MESSAGE);
	message.data = XlSecureMessage(0x5301, XlBytes());
	CheckStr("message", HexOf(&message.data[0], message.data.size()), "01530400", __LINE__);
	XlBytes sealed = XlXspSeal(parsed.send, parsed.gatewaySpi, 1, message);
	CHECK(sealed.size() == 24 && sealed[0] == 0x80 && sealed[1] == 0xCD);   // (kind 0, 4 bytes of padding)
	uint32_t spi, sequence;
	XlXspPacket opened;
	CHECK(XlXspOpen(xboxSend, &sealed[0], sealed.size(), 0, &spi, &sequence, &opened));
	CHECK(spi == 0x00ABCD00 && opened.type == XL_XSP_MESSAGE && sequence == 1 && opened.data == message.data);
	CHECK(!XlXspOpen(xboxSend, &sealed[0], sealed.size(), 1, &spi, &sequence, &opened));
	sealed[6] ^= 1;
	CHECK(!XlXspOpen(xboxSend, &sealed[0], sealed.size(), 0, &spi, &sequence, &opened));
	// The other way: what the gateway sends, with the receiving keys.
	XlXspPacket fromGateway;
	XlXspPacketInit(&fromGateway, XL_XSP_MESSAGE);
	fromGateway.data.assign(16, 0x33);
	XlBytes back = XlXspSeal(xboxReceive, 0x00A65E00, 0x12345, fromGateway);
	CHECK(XlXspOpen(parsed.receive, &back[0], back.size(), 1, &spi, &sequence, &opened));
	CHECK(sequence == 0x12345 && opened.data == fromGateway.data);

	// TCP, as the online dashboard's SYN (1025 to 80, an MSS option): the
	// ports as WORDs (kind 3), the header's 12 bytes partly in the padding.
	XlXspPacket syn;
	XlXspPacketInit(&syn, XL_XSP_TCP);
	syn.sourcePort = 1025;
	syn.destPort = 80;
	syn.tcpSequence = 0x09A3450F;
	syn.tcpHeaderLength = 24;
	syn.tcpFlags = XL_TCP_SYN;
	syn.tcpWindow = 16952;
	const unsigned char mss[4] = {0x02, 0x04, 0x05, 0x18};
	syn.data.assign(mss, mss + 4);
	sealed = XlXspSeal(parsed.send, parsed.gatewaySpi, 3, syn);
	CHECK(sealed.size() == 36 && sealed[0] == 0x83);
	CHECK(XlXspOpen(xboxSend, &sealed[0], sealed.size(), 0, &spi, &sequence, &opened));
	CHECK(opened.type == XL_XSP_TCP && opened.sourcePort == 1025 && opened.destPort == 80 &&
	      opened.tcpSequence == 0x09A3450F && opened.tcpHeaderLength == 24 && opened.tcpFlags == XL_TCP_SYN &&
	      opened.tcpWindow == 16952 && opened.data == syn.data);
	// Ports near 1000: a byte each (kind 2); both 1000: none (kind 1). A
	// segment without data, and one of 100 bytes.
	syn.sourcePort = 1001;
	syn.destPort = 1200;
	syn.data.clear();
	syn.tcpHeaderLength = 20;
	syn.tcpFlags = XL_TCP_ACK;
	sealed = XlXspSeal(parsed.send, parsed.gatewaySpi, 4, syn);
	CHECK((sealed[0] & 0x1F) == 2 && XlXspOpen(xboxSend, &sealed[0], sealed.size(), 0, &spi, &sequence, &opened));
	CHECK(opened.sourcePort == 1001 && opened.destPort == 1200 && opened.data.empty() && opened.tcpFlags == XL_TCP_ACK);
	syn.sourcePort = syn.destPort = 1000;
	syn.data.assign(100, 0x61);
	sealed = XlXspSeal(parsed.send, parsed.gatewaySpi, 5, syn);
	CHECK((sealed[0] & 0x1F) == 1 && XlXspOpen(xboxSend, &sealed[0], sealed.size(), 0, &spi, &sequence, &opened));
	CHECK(opened.data == syn.data && opened.sourcePort == 1000);
	// UDP.
	XlXspPacket udp;
	XlXspPacketInit(&udp, XL_XSP_UDP);
	udp.sourcePort = 1030;
	udp.destPort = 3074;
	udp.data.assign(13, 0x77);
	sealed = XlXspSeal(parsed.send, parsed.gatewaySpi, 6, udp);
	CHECK((sealed[0] & 0x1F) == 6 && XlXspOpen(xboxSend, &sealed[0], sealed.size(), 0, &spi, &sequence, &opened));
	CHECK(opened.type == XL_XSP_UDP && opened.destPort == 3074 && opened.data == udp.data);
}

// Two TCP ends through a link that loses about one packet in dropEvery
// (none for 0, pseudo-random): an HTTP-sized exchange, then both close.
static bool RunTcpExchange(int dropEvery, size_t requestSize, size_t replySize)
{
	unsigned random = 12345;
	XlTcpConnection client, server;
	server.Listen(80, 0x40000000);
	client.Connect(1025, 80, 0xFFFFFF00, 0);   // (the sequence numbers wrap)
	std::vector<unsigned char> request(requestSize), reply(replySize);
	for (size_t i = 0; i < requestSize; i++)
		request[i] = (unsigned char)(i * 7);
	for (size_t i = 0; i < replySize; i++)
		reply[i] = (unsigned char)(i * 13);
	client.Send(&request[0], request.size());
	client.Close();
	bool replied = false;
	for (uint32_t now = 0; now < 400000; now += 50)
	{
		std::vector<XlXspPacket> toServer, toClient;
		client.Poll(now, toServer);
		server.Poll(now, toClient);
		for (size_t i = 0; i < toServer.size(); i++)
		{
			random = random * 1103515245 + 12345;
			if (dropEvery == 0 || (random >> 16) % dropEvery != 0)
				server.Receive(toServer[i], now);
		}
		for (size_t i = 0; i < toClient.size(); i++)
		{
			random = random * 1103515245 + 12345;
			if (dropEvery == 0 || (random >> 16) % dropEvery != 0)
				client.Receive(toClient[i], now);
		}
		if (!replied && server.RemoteClosed())
		{
			server.Send(&reply[0], reply.size());
			server.Close();
			replied = true;
		}
		if ((client.GetState() == XlTcpConnection::CLOSED || client.GetState() == XlTcpConnection::TIME_WAIT) &&
		    server.GetState() == XlTcpConnection::CLOSED)
			break;
	}
	return !client.Failed() && !server.Failed() && server.m_received == request && client.m_received == reply &&
	       server.GetState() == XlTcpConnection::CLOSED;
}

static void TestLiveTcp()
{
	CHECK(RunTcpExchange(0, 100, 50));
	CHECK(RunTcpExchange(0, 5000, 40000));    // (more than the window)
	CHECK(RunTcpExchange(3, 5000, 20000));    // (losing a third)
	CHECK(RunTcpExchange(5, 1, 1));
	// The SYN: an MSS of 1304, as the Xbox's.
	XlTcpConnection c;
	c.Connect(1025, 80, 0x09A3450F, 0);
	std::vector<XlXspPacket> out;
	c.Poll(0, out);
	CHECK(out.size() == 1 && out[0].tcpFlags == XL_TCP_SYN && out[0].tcpHeaderLength == 24 &&
	      HexOf(&out[0].data[0], 4) == "02040518" && out[0].tcpSequence == 0x09A3450F);
	// No answer: retries, then it fails.
	for (uint32_t now = 0; now < 200000 && !c.Failed(); now += 100)
	{
		out.clear();
		c.Poll(now, out);
	}
	CHECK(c.Failed());
	// A reset fails it at once.
	c.Connect(1025, 80, 1, 0);
	XlXspPacket rst;
	XlXspPacketInit(&rst, XL_XSP_TCP);
	rst.tcpFlags = XL_TCP_RST | XL_TCP_ACK;
	c.Receive(rst, 0);
	CHECK(c.Failed() && c.GetState() == XlTcpConnection::CLOSED);
}

static void PutLe(std::vector<unsigned char> *out, uint64_t value, int bytes)
{
	for (int i = 0; i < bytes; i++)
		out->push_back((unsigned char)(value >> (8 * i)));
}

static void PutText(std::vector<unsigned char> *out, const char *text)
{
	out->insert(out->end(), text, text + strlen(text));
}

// A presence reply: the 32-byte header (length set once it's done) and
// what follows.
static std::vector<unsigned char> PresenceHeader(uint32_t type, uint32_t sequence)
{
	std::vector<unsigned char> m;
	PutLe(&m, type, 4);
	PutLe(&m, 0, 4);
	PutLe(&m, sequence, 4);
	m.resize(32, 0);
	return m;
}

static void PresenceDone(std::vector<unsigned char> *m)
{
	uint32_t length = (uint32_t)m->size() - 32;
	for (int i = 0; i < 4; i++)
		(*m)[4 + i] = (unsigned char)(length >> (8 * i));
}

static void TestLiveDns()
{
	std::vector<uint8_t> query = XlDnsQuery(0x1234, "MACS.XBOXLIVE.COM");
	CHECK_STR(HexOf(&query[0], query.size()), "123401000001000000000000044d4143530858424f584c49564503434f4d0000010001");
	// An answer: a CNAME (skipped), then the address; names compressed.
	std::vector<unsigned char> answer(query.begin(), query.end());
	answer[2] = 0x81;
	answer[3] = 0x80;
	answer[7] = 2;
	const unsigned char cname[] = {0xC0, 0x0C, 0, 5, 0, 1, 0, 0, 0x0E, 0x10, 0, 2, 0xC0, 0x0C};
	const unsigned char a[] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0x0E, 0x10, 0, 4, 10, 0, 2, 2};
	answer.insert(answer.end(), cname, cname + sizeof(cname));
	answer.insert(answer.end(), a, a + sizeof(a));
	std::vector<uint32_t> found;
	CHECK(XlDnsAnswer(&answer[0], answer.size(), 0x1234, &found) && found.size() == 1 && found[0] == 0x0A000202);
	CHECK(!XlDnsAnswer(&answer[0], answer.size(), 0x1235, &found));                // another query's
	CHECK(!XlDnsAnswer(&answer[0], answer.size() - 1, 0x1234, &found));            // cut short
	answer[3] = 0x83;                                                              // no such name
	CHECK(!XlDnsAnswer(&answer[0], answer.size(), 0x1234, &found));
	CHECK(!XlDnsAnswer(&query[0], query.size(), 0x1234, &found));                  // a question
}

static void TestLivePresence()
{
	// The services asked for, as XOnlineLogon makes the list.
	uint32_t out[XL_MAX_SERVICES];
	const uint32_t dash[] = {4, 11, 8};
	int n = XlLogonServices(dash, 3, true, out);
	CHECK(n == 7 && out[0] == 1 && out[1] == 2 && out[2] == 4 && out[3] == 8 && out[4] == 11 && out[5] == 15 &&
	      out[6] == 18);
	const uint32_t test[] = {4, 5, 11, 20};
	n = XlLogonServices(test, 4, false, out);
	CHECK(n == 4 && out[0] == 4 && out[1] == 5 && out[2] == 11 && out[3] == 20);
	const uint32_t brings[] = {6, 19, 6};
	n = XlLogonServices(brings, 3, false, out);
	CHECK(n == 4 && out[0] == 2 && out[1] == 6 && out[2] == 19 && out[3] == 20);

	// Messages: the header, the sequence counting up.
	XlPresenceContext context;
	for (int i = 0; i < 20; i++)
		context.gatewayAddress[i] = (uint8_t)i;
	context.sequence = 1;
	const uint64_t me = XL_U64(0x0009000000000001), them = XL_U64(0x0009000000000002);
	XlBytes add = XlBuildFriendMessage(&context, XL_P_ADD, me, them);
	CHECK_STR(HexOf(&add[0], add.size()), "ec030000120000000100000000"
	                                       "0102030405060708090a0b0c0d0e0f10111213"
	                                       "010000000000090002000000000009000000");
	XlBytes reject = XlBuildReject(&context, me, them, true);
	CHECK(reject.size() == 52 && reject[8] == 2 && reject[0] == 0xEF && reject[48] == 1);
	XlBytes byName = XlBuildAddByName(&context, me, "SomeoneWithALongName");
	CHECK(byName.size() == 70 && byName[0] == 0x16 && byName[1] == 4 &&
	      std::string((const char *)&byName[54]) == "SomeoneWithALon");
	const uint8_t session[8] = {1, 2, 3, 4, 5, 6, 7, 8};
	XlBytes answer = XlBuildInviteAnswer(&context, me, them, session, true);
	CHECK(answer.size() == 58 && answer[0] == 0xF4 && answer[48] == 1 && answer[56] == 1);
	XlBytes dequeue = XlBuildDequeue(&context, me, 3);
	CHECK_STR(HexOf(&dequeue[32], 20), "0100000000000900030000000000140000080000");
	uint8_t xnaddr[36], key[24];
	memset(xnaddr, 0xAA, sizeof(xnaddr));
	memset(key, 0xBB, sizeof(key));
	uint32_t aliveSequence = 0;
	XlBytes alive = XlBuildAlive(&context, me, "Tester", xnaddr, key, 7, 3, 0xFFFE0000, &aliveSequence);
	CHECK(alive.size() == 159 && aliveSequence == 6 && alive[0] == 0x01 && alive[1] == 0x04 && alive[40] == 7 &&
	      alive[42] == 0xAA && alive[78] == 0xBB && alive[102] == 7 && alive[106] == 3 && alive[120] == 0xFE &&
	      std::string((const char *)&alive[152]) == "Tester");

	// The alive's reply: two friends (one asking us), one muted.
	std::vector<unsigned char> reply = PresenceHeader(XL_P_ALIVE, 6);
	PutLe(&reply, 0, 4);       // the result
	PutLe(&reply, 9, 4);       // friend list version
	PutLe(&reply, 2, 2);
	PutLe(&reply, 4, 4);       // mute list version
	PutLe(&reply, 1, 2);
	PutLe(&reply, them, 8);
	PutLe(&reply, 5, 2);
	reply.push_back(0);
	PutText(&reply, "Alpha");
	PutLe(&reply, them + 1, 8);
	PutLe(&reply, 4, 2);
	reply.push_back(2);
	PutText(&reply, "Beta");
	PutLe(&reply, them + 2, 8);
	PresenceDone(&reply);
	std::vector<XlAliveReply> replies;
	CHECK(XlParseAliveReply(&reply[0], reply.size(), &replies) && replies.size() == 1);
	if (replies.size() == 1)
	{
		const XlAliveReply &r = replies[0];
		CHECK(r.sequence == 6 && r.result == 0 && r.friendListVersion == 9 && r.muteListVersion == 4 &&
		      r.friends.size() == 2 && r.muted.size() == 1 && r.muted[0] == them + 2);
		CHECK(r.friends.size() == 2 && std::string(r.friends[0].gamertag) == "Alpha" && r.friends[0].state == 0 &&
		      std::string(r.friends[1].gamertag) == "Beta" && r.friends[1].state == XL_FRIEND_RECEIVED_REQUEST);
	}
	std::vector<XlFriend> friends = replies.size() == 1 ? replies[0].friends : std::vector<XlFriend>();
	CHECK(!XlParseAliveReply(&reply[0], reply.size() - 1, &replies));

	// Queue 2 (presence): Alpha playing, with title data.
	std::vector<unsigned char> q = PresenceHeader(0, 0);
	PutLe(&q, me, 8);
	PutLe(&q, 2, 2);           // the queue
	PutLe(&q, 0, 4);           // the result
	q.resize(52, 0);
	PutLe(&q, 1, 2);           // one message
	q.resize(58, 0);
	PutLe(&q, 0, 4);           // no presence values
	PutLe(&q, 0, 4);
	PutLe(&q, 31, 2);
	PutLe(&q, them, 8);
	PutLe(&q, 0x4D530001, 4);  // the title
	PutLe(&q, XL_FRIEND_ONLINE | XL_FRIEND_PLAYING, 4);
	PutText(&q, "SESSION!");
	PutLe(&q, 2, 2);
	PutLe(&q, 1, 2);
	PutText(&q, "ABC");
	PresenceDone(&q);
	int32_t result = 1;
	uint16_t queue = 9;
	CHECK(XlApplyQueueReply(&q[0], q.size(), &friends, &result, &queue) && result == 0 && queue == 2);
	CHECK(friends.size() == 2 && friends[0].titleId == 0x4D530001 && friends[0].state == 3 &&
	      memcmp(friends[0].session, "SESSION!", 8) == 0 && friends[0].stateDataSize == 3 &&
	      memcmp(friends[0].stateData, "CAB", 3) == 0);
	// Queue 0: Beta becomes a friend, Alpha's gone, someone new asks.
	q = PresenceHeader(0, 0);
	PutLe(&q, me, 8);
	PutLe(&q, 0, 2);
	PutLe(&q, 0, 4);
	q.resize(52, 0);
	PutLe(&q, 3, 2);
	q.resize(58, 0);
	PutLe(&q, 0, 4);
	const struct
	{
		uint64_t xuid;
		int operation;
		const char *name;
	} ops[] = {{them + 1, 3, "Beta"}, {them, 4, "Alpha"}, {them + 5, 2, "Gamma"}};
	for (int i = 0; i < 3; i++)
	{
		PutLe(&q, 0, 4);
		PutLe(&q, 20 + strlen(ops[i].name), 2);
		PutLe(&q, i + 1, 4);
		PutLe(&q, ops[i].xuid, 8);
		PutLe(&q, ops[i].operation, 2);
		PutLe(&q, 0, 4);
		PutLe(&q, strlen(ops[i].name), 2);
		PutText(&q, ops[i].name);
	}
	PresenceDone(&q);
	CHECK(XlApplyQueueReply(&q[0], q.size(), &friends, &result, &queue) && queue == 0);
	CHECK(friends.size() == 2 && friends[0].xuid == them + 1 && friends[0].state == 0 && friends[1].xuid == them + 5 &&
	      friends[1].state == XL_FRIEND_RECEIVED_REQUEST && std::string(friends[1].gamertag) == "Gamma");
	// A failed read: only the result.
	q[42] = 0x05;
	q[45] = 0x80;
	CHECK(XlApplyQueueReply(&q[0], q.size(), &friends, &result, &queue) && result == (int32_t)0x80000005);

	// A pulse: only the users that changed.
	std::vector<XlPresenceState> users(2);
	users[0].xuid = me;
	users[0].state = 5;
	users[0].changed = 1;
	users[1].xuid = them;
	users[1].changed = 0;
	XlBytes pulse = XlBuildPulse(9, users);
	CHECK_STR(HexOf(&pulse[0], pulse.size()), "0900000001010000000000090005000000");

	// HTTP.
	const unsigned char body[] = {1, 2};
	XlBytes post = XlHttpRequest(1, XL_PRESENCE_URL, XlBytes(body, body + 2));
	CHECK(std::string(post.begin(), post.end() - 2) ==
	      "POST /xpnfront/xpresence.srf HTTP/1.0\r\nUser-Agent: 1/1.00.5849\r\nContent-type: xon/1\r\n"
	      "Content-Length: 2\r\n\r\n" &&
	      post[post.size() - 1] == 2);
	XlBytes get = XlHttpGet(11, "/motd/US/English.txt");
	CHECK(std::string(get.begin(), get.end()) == "GET /motd/US/English.txt HTTP/1.0\r\nUser-Agent: b/1.00.5849\r\n\r\n");
	std::string text = "HTTP/1.1 200 OK\r\nx-err: 80151234\r\nContent-Length: 3\r\n\r\nabc";
	std::vector<uint8_t> data(text.begin(), text.end());
	int status = 0;
	int32_t error = 0;
	XlBytes got;
	CHECK(XlHttpReply(data, false, &status, &error, &got) && status == 200 && error == (int32_t)0x80151234 &&
	      std::string(got.begin(), got.end()) == "abc");
	data.pop_back();
	CHECK(!XlHttpReply(data, false, &status, &error, &got));
	text = "HTTP/1.0 404 Not Found\r\n\r\nno";
	data.assign(text.begin(), text.end());
	CHECK(!XlHttpReply(data, false, &status, &error, &got));
	CHECK(XlHttpReply(data, true, &status, &error, &got) && status == 404 && error == 0 && got.size() == 2);
}

static std::string Sha1Of(const XlBytes &data)
{
	uint8_t digest[20];
	XlSha1Digest(data.empty() ? NULL : &data[0], data.size(), digest);
	return HexOf(digest, 20);
}

static void TestLiveCache()
{
	// An accepted invite as the retail library leaves it (vectors from an
	// independent model of its cache code; a made-up hard disk key).
	uint8_t hdKey[16];
	for (int i = 0; i < 16; i++)
		hdKey[i] = (uint8_t)(0x10 + i);
	XlFriend inviter;
	memset(&inviter, 0, sizeof(inviter));
	inviter.xuid = XL_U64(0x0009000000000002);
	strcpy(inviter.gamertag, "Inviter");
	inviter.state = 0x08000003;
	inviter.inviteTime = XL_U64(0x01D9000000000000);
	memcpy(inviter.session, "SESSION!", 8);
	inviter.titleId = 0x4D530064;
	const uint64_t users[4] = {XL_U64(0x0009000000000001), 0, 0, 0};
	const uint32_t flags[4] = {0x20, 0, 0, 0};
	XlBytes record = XlGameInviteRecord(inviter, XL_U64(0x0009000000000001), XL_U64(0x01DA000000000000), users, flags);
	CHECK(record.size() == XL_GAME_INVITE_RECORD_SIZE && record[0x40] == 0x64 && record[0x43] == 0x4D);
	CHECK_STR(Sha1Of(record), "63c159f351028ddc703758b0eb78d87d6616a858");
	// Into a new file, then again (the counter goes on).
	XlBytes file = XlGameInviteCacheWrite(XlBytes(), hdKey, record);
	CHECK(file.size() == 512);
	CHECK_STR(Sha1Of(file), "0cfe9d03156915a644d285f65077b52302d7383b");
	XlBytes again = XlGameInviteCacheWrite(file, hdKey, record);
	CHECK_STR(Sha1Of(again), "03f0300b8e6db5ace40cea11c5e5833dcd7ccfbb");
	// Another Xbox's (signed with another key) is made again.
	uint8_t otherKey[16];
	memset(otherKey, 0x55, sizeof(otherKey));
	XlBytes other = XlGameInviteCacheWrite(XlBytes(), otherKey, record);
	CHECK(XlGameInviteCacheWrite(other, hdKey, record) == file);
	// As the game reads it.
	XlBytes got;
	CHECK(XlGameInviteCacheRead(file, hdKey, 0x4D530064, &got) && got == record);
	CHECK(!XlGameInviteCacheRead(file, hdKey, 0x4D530065, &got));
	CHECK(!XlGameInviteCacheRead(file, otherKey, 0x4D530064, &got));
}

static void TestLiveIcons()
{
	// Each icon: a tile (corners clear, the middle solid), something drawn
	// in both the picture's and the accent's colors (friends: both; the
	// plain person: no accent).
	const int size = 64;
	std::vector<DWORD> pixels(size * size);
	const DWORD tile = 0xFF102040, border = 0xFF808080, picture = 0xFFFFFFFF, accent = 0xFFFFFF00;
	const char *dump = getenv("UX_ICON_DUMP");
	for (int icon = 0; icon < LIVE_ICON_COUNT; icon++)
	{
		DrawLiveIconArt(icon, size, tile, border, picture, accent, &pixels[0]);
		int pictured = 0, accented = 0;
		for (int i = 0; i < size * size; i++)
		{
			pictured += pixels[i] == picture;
			accented += pixels[i] == accent;
		}
		CHECK((pixels[0] >> 24) == 0 && pixels[size / 2 * size + 2] >> 24 == 0xFF);
		CHECK(pictured > 60 && (icon == LIVE_ICON_ACCOUNT ? accented == 0 : accented > 30));
		if (dump != NULL)
		{
			// (A look at them: PPM files, the tile over grey.)
			char path[260];
			sprintf(path, "%s/icon%d.ppm", dump, icon);
#ifdef _WIN32
			// (Not fopen: the Windows build maps C: and the like to the Xbox's
			// drives.)
			wchar_t wide[260];
			mbstowcs(wide, path, 260);
			FILE *file = _wfopen(wide, L"wb");
#else
			FILE *file = fopen(path, "wb");
#endif
			if (file != NULL)
			{
				fprintf(file, "P6 %d %d 255\n", size, size);
				for (int i = 0; i < size * size; i++)
				{
					DWORD c = pixels[i];
					float a = (float)(c >> 24) / 255.0f;
					for (int shift = 16; shift >= 0; shift -= 8)
						fputc((int)(((c >> shift) & 0xFF) * a + 96.0f * (1.0f - a)), file);
				}
				fclose(file);
			}
		}
	}
}

int main()
{
	g_pSettings = CAppSettings::GetInstance();
	TestStrings();
	TestNumbers();
	TestEncodings();
	TestScaling();
	TestFrameTime();
	TestFatxNames();
	TestXbePatching();
	TestLiveCrypto();
	TestLiveAccounts();
	TestLiveKerberosCrypto();
	TestLiveKerberos();
	TestLiveKerberosTgs();
	TestLiveSecure();
	TestLiveTcp();
	TestLiveDns();
	TestLivePresence();
	TestLiveCache();
	TestLiveIcons();
	printf("unit_test: %d checks, %d failed\n", s_checks, s_failures);
	return s_failures == 0 ? 0 : 1;
}
