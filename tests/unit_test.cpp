// Unit tests of the dashboard's pure logic: the string helpers, number
// formatting, Base64 and MD5 (as the original behaves), the screen scaling
// (the original's and the Windows build's even scaling), and the frame-time
// helpers. Built by the host Makefile (build/unit_test) and, on Windows, by
// win32/UnitTests.vcxproj, so it runs in Visual Studio too.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/common/Base64.h"
#include "../src/common/FileUtil.h"
#include "../src/common/FrameTime.h"
#include "../src/common/StrUtil.h"
#include "../src/live/XlAccounts.h"
#include "../src/live/XlCrypto.h"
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
	printf("unit_test: %d checks, %d failed\n", s_checks, s_failures);
	return s_failures == 0 ? 0 : 1;
}
