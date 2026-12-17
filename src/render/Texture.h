// Texture loading (jpg/png/bmp/dds through the virtual file layer, so files
// inside zipped skins work too).
#pragma once

#include <vector>

#include "../common/Platform.h"
#include "D3D.h"

struct IDirect3DDevice8;
struct IDirect3DTexture8;
struct IDirect3DSurface8;

// D3DXIMAGE_INFO (Xbox): the file's own picture.
struct SImageInfo
{
	int width;
	int height;
	DWORD depth;
	DWORD mipLevels;
	D3DFORMAT format;
};

extern IDirect3DDevice8 *g_pd3dDevice;   // 0x00277664

// Reads the file (through the virtual file layer) and makes a texture of
// its own size; if that fails, one that fits the display mode (width and
// height below 2: the picture's size), and then a 16-bit one that fits
// the TV. Big pictures are DXT3 with <TextureCompression>. info gets the
// picture's own size. FALSE on failure (and *texture = NULL). (path in ecx)
BOOL LoadTextureFromFile(const char *path, IDirect3DDevice8 *device, IDirect3DTexture8 **texture,
                         int width, int height, SImageInfo *info);   // 0x0009ECB3
// LoadTextureFromFile for a picture drawn into a box of at most maxWidth x
// maxHeight (menu icons, album art, previews): a bigger one is scaled down
// to that once loaded, so it doesn't keep its full size in memory. (Not for
// skin images, drawn at the screen's scale.)
BOOL LoadTextureFromFileMax(const char *path, IDirect3DDevice8 *device, IDirect3DTexture8 **texture,
                            int maxWidth, int maxHeight);

// D3DResource_Release (XDK) and clear the pointer.
void ReleaseTexture(IDirect3DTexture8 *&texture);   // inlined everywhere in the original

// The display mode's size (cached: read again when refresh is set or no
// height was cached yet). Either pointer may be NULL. The original takes
// width in esi and height in edi.
void GetDisplaySize(float *width, float *height, BOOL refresh);    // 0x0009F14B
// The picture the previous program (or the boot animation) left on the
// screen, as a new 640x480 texture. (device isn't used.)
HRESULT CaptureSavedScreen(IDirect3DTexture8 **texture, IDirect3DDevice8 *device);   // 0x0009F23D
// A 640x480 copy of the front or back buffer into *texture (released
// first). (texture in eax)
HRESULT CaptureBackBuffer(IDirect3DTexture8 **texture, BOOL backBuffer);   // 0x0009F19C

// The start of an .xbx (and of an XBE's XPR title image): the XPR header
// with one texture's resource header. 0x24 bytes.
struct SXbxHeader
{
	DWORD magic;          // "XPR0" or "XPR1"
	DWORD totalSize;
	DWORD headerSize;     // 0x800: the data starts there
	D3DResource texture;  // Common, Data, Lock
	DWORD format;
	DWORD size;
	DWORD endMarker;      // 0xFFFFFFFF
};

// The title image ($$XTIMAGE section) of an XBE: an XPR texture or a DDS.
// (XbeImage.cpp)
BOOL LoadXbeIcon(const char *xbePath, IDirect3DTexture8 **texture);  // 0x0009FAAF
// Writes a copy of texture's top level as an .xpr file (creating its
// folder). (texture in a register; XbeImage.cpp)
BOOL SaveTextureToXpr(const char *path, IDirect3DTexture8 *texture);   // 0x000A4225
// A texture from an .xpr file holding one texture (the MS dashboard's .xbx
// files), read straight into it, then with black as the color key (black
// turns transparent). (Not in the original: colorKey FALSE leaves it as
// it is.)
bool LoadXprTexture(const char *path, IDirect3DTexture8 **texture, BOOL colorKey = TRUE);   // 0x0009F909
// Whether an XPR's texture data (dataSize bytes, from the file's header) fits
// the level-0 surface of the texture made for it and locked as locked.
BOOL XprTextureDataFits(IDirect3DTexture8 *texture, const D3DLOCKED_RECT &locked, DWORD *dataSize);
// The first texture of an .xpr file, copied with black as the color key.
// (Not in the original: colorKey FALSE copies it as it is.) (path in eax)
BOOL LoadXprFileTexture(const char *path, IDirect3DTexture8 **texture, BOOL colorKey = TRUE);   // 0x000A2371

// A named texture, owned or not. 0x10C bytes.
struct STextureEntry
{
	// A given texture is AddRef'd; texture NULL: loads the file name
	// (owned when it worked). (owned in eax, this in esi)
	STextureEntry(const char *name, IDirect3DTexture8 *texture, BOOL owned);   // 0x0002E307

	char name[0x104];                      // +0x000
	IDirect3DTexture8 *texture;            // +0x104
	BOOL owned;                            // +0x108
};

// Name -> texture table: the textures the dialogs share ("Keyboard", set
// from the skin's resource at startup). Names match in any case. See
// TextureTable.cpp.
class CTextureTable
{
public:
	CTextureTable() {}                                                 // (inlined: 0x00137DD2)
	// Releases every texture.
	~CTextureTable();                                                  // 0x00137BB9
	// Not in the table: loads the file name and adds it (not owned).
	// (texture in edi)
	HRESULT Find(const char *name, IDirect3DTexture8 **texture);           // 0x00137FA0
	// Replaces the texture of that name, or adds it. E_FAIL for no
	// texture.
	HRESULT Add(const char *name, IDirect3DTexture8 *texture, BOOL owned);  // 0x00137F1F

private:
	IDirect3DTexture8 *FindTexture(const char *name);                  // 0x00137ACD
	STextureEntry *FindEntry(const char *name);                        // 0x00137B37

	std::vector<STextureEntry> m_entries;  // +0x00
};

extern CTextureTable g_textures;   // 0x002784E8
