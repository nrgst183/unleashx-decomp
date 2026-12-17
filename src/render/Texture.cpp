// Texture loading and screen captures. See Texture.h.
#include "Texture.h"

#include <cstdlib>
#include <cstring>

#include "../app/UnleashX.h"
#include "../app/XBApp.h"
#include "../settings/AppSettings.h"
#include "../system/FileIO.h"
#include "D3D.h"
#include "../common/XboxKernel.h"

// The Direct3D lock (D3D.h).
static struct SD3DLock
{
	SD3DLock() { RtlInitializeCriticalSection(&section); }
	RTL_CRITICAL_SECTION section;
} s_d3dLock;

void LockD3D()
{
	RtlEnterCriticalSection(&s_d3dLock.section);
}

void UnlockD3D()
{
	RtlLeaveCriticalSection(&s_d3dLock.section);
}

// The display mode, cached by GetDisplaySize. 0x00278D9C
static D3DDISPLAYMODE s_displayMode;

// (inlined everywhere)
void ReleaseTexture(IDirect3DTexture8 *&texture)
{
	if (texture != NULL)
	{
		texture->Release();
		texture = NULL;
	}
}

// 0x0009F14B (width in esi, height in edi)
void GetDisplaySize(float *width, float *height, BOOL refresh)
{
	if (refresh || s_displayMode.Height == 0)
		g_pd3dDevice->GetDisplayMode(&s_displayMode);
	if (width != NULL)
		*width = (float)s_displayMode.Width;
	if (height != NULL)
		*height = (float)s_displayMode.Height;
}

// Shrinks width x height (keeping the aspect) until it fits limitWidth x
// limitHeight. (inlined twice)
static void FitInside(int &width, int &height, unsigned limitWidth, unsigned limitHeight)
{
	if ((unsigned)width <= limitWidth && (unsigned)height <= limitHeight)
		return;
	float aspect = (float)(unsigned)width / (float)(unsigned)height;
	if (limitWidth < (unsigned)width)
	{
		width = (int)limitWidth;
		height = (int)((float)limitWidth / aspect);
	}
	if (limitHeight < (unsigned)height)
	{
		height = (int)limitHeight;
		width = (int)((float)limitHeight * aspect);
	}
}

// 0x0009ECB3 (path in ecx)
BOOL LoadTextureFromFile(const char *path, IDirect3DDevice8 *device, IDirect3DTexture8 **texture, int width, int height,
                         SImageInfo *info)
{
	if (texture == NULL)
		return FALSE;
	*texture = NULL;
	if (device == NULL || path == NULL)
		return FALSE;
	IFile *file = CreateFileObject(path);
	if (file == NULL)
		return FALSE;
	if (file->OpenRead(path, 0x1000, FALSE))
	{
		DWORD size = file->GetSize();
		char *data = (char *)malloc(size);
		if (data != NULL)
		{
			DWORD read = file->Read(data, size);
			if (read != 0 && data[0] != 0)
			{
				CD3DLock d3dLock;   // (the file is read; Direct3D from here)
				// (The info is also what each try asks for: D3DX fills
				// it in, and its format is passed on.)
				SImageInfo image;
				memset(&image, 0, sizeof(image));
				if (read <= 153600 || !g_pSettings->m_video.m_bTextureCompression)
				{
					image.format = D3DFMT_A8R8G8B8;
				}
				else
				{
					D3DXSetDXT3DXT5(TRUE);
					image.format = D3DFMT_DXT3;
				}
				image.width = g_pSettings->m_nSkinWidth;
				image.height = g_pSettings->m_nSkinHeight;
				// 1: its own size.
				HRESULT hr = D3DXCreateTextureFromFileInMemoryEx(g_pd3dDevice, data, read, D3DX_DEFAULT, D3DX_DEFAULT, 1, 0,
				                                                 image.format, 1, D3DX_DEFAULT, D3DX_FILTER_NONE, 0,
				                                                 XDK_CAST(D3DXIMAGE_INFO *, &image), NULL, texture);
				if (hr != S_OK)
				{
					// 2: no bigger than the display mode.
					D3DDISPLAYMODE mode;
					g_pd3dDevice->GetDisplayMode(&mode);
					if ((unsigned)width < 2 || (unsigned)height < 2)
					{
						width = image.width;
						height = image.height;
					}
					FitInside(width, height, mode.Width, mode.Height);
					hr = D3DXCreateTextureFromFileInMemoryEx(g_pd3dDevice, data, read, width, height, 1, 0, image.format, 1,
					                                         D3DX_DEFAULT, D3DX_FILTER_NONE, 0, XDK_CAST(D3DXIMAGE_INFO *, &image), NULL, texture);
					if (hr != S_OK)
					{
						// 3: 16-bit, no bigger than the TV (720 wide for
						// widescreen, 576 high for PAL), through a surface.
						D3DXSetDXT3DXT5(TRUE);
						image.format = D3DFMT_DXT3;
						unsigned limitWidth = g_pSettings->m_video.m_bWidescreen ? 720 : 640;
						unsigned limitHeight = g_pSettings->m_video.m_bPAL ? 576 : 480;
						FitInside(width, height, limitWidth, limitHeight);
						image.format = D3DFMT_A4R4G4B4;
						hr = D3DXCreateTextureFromFileInMemoryEx(g_pd3dDevice, data, read, width, height, 1, 0,
						                                         D3DFMT_A4R4G4B4, 1, D3DX_DEFAULT, D3DX_FILTER_NONE, 0,
						                                         XDK_CAST(D3DXIMAGE_INFO *, &image), NULL, texture);
						if (hr != S_OK)
						{
							if (XGIsSwizzledFormat(image.format))
							{
								image.width = 1024;
								image.height = 512;
							}
							IDirect3DSurface8 *surface = NULL;
							g_pd3dDevice->CreateImageSurface(image.width, image.height, image.format, &surface);
							hr = surface != NULL ? S_OK : E_OUTOFMEMORY;
							if (hr == S_OK)
							{
								hr = D3DXLoadSurfaceFromFileInMemory(surface, NULL, NULL, data, read, NULL, D3DX_DEFAULT, 0,
								                                     XDK_CAST(D3DXIMAGE_INFO *, &image));
								if (hr == S_OK &&
								    SUCCEEDED(D3DXCreateTexture(g_pd3dDevice, width, height, 1, 0, image.format, 0, texture)))
								{
									IDirect3DSurface8 *level = NULL;
									(*texture)->GetSurfaceLevel(0, &level);
									D3DXLoadSurfaceFromSurface(level, NULL, NULL, surface, NULL, NULL, D3DX_FILTER_TRIANGLE, 0);
									level->Release();
								}
								surface->Release();
							}
						}
					}
				}
				if (info != NULL && *texture != NULL)
					*info = image;
			}
			free(data);
		}
		file->Close();
	}
	delete file;
	return *texture != NULL;
}

// (Not in the original.) The texture scaled down (filtered) to fit
// maxWidth x maxHeight; it stays as it was if that fails.
static void ShrinkTexture(IDirect3DDevice8 *device, IDirect3DTexture8 **texture, UINT maxWidth, UINT maxHeight)
{
	D3DSURFACE_DESC desc;
	if (*texture == NULL || FAILED((*texture)->GetLevelDesc(0, &desc)))
		return;
	if (desc.Width <= maxWidth && desc.Height <= maxHeight)
		return;
	UINT width = desc.Width < maxWidth ? desc.Width : maxWidth;
	UINT height = desc.Height < maxHeight ? desc.Height : maxHeight;
	IDirect3DTexture8 *scaled = NULL;
	if (FAILED(D3DXCreateTexture(device, width, height, 1, 0, D3DFMT_A8R8G8B8, 0, &scaled)) || scaled == NULL)
		return;
	IDirect3DSurface8 *source = NULL;
	IDirect3DSurface8 *target = NULL;
	HRESULT hr = (*texture)->GetSurfaceLevel(0, &source);
	if (SUCCEEDED(hr))
		hr = scaled->GetSurfaceLevel(0, &target);
	if (SUCCEEDED(hr))
		hr = D3DXLoadSurfaceFromSurface(target, NULL, NULL, source, NULL, NULL, D3DX_FILTER_LINEAR, 0);
	if (target != NULL)
		target->Release();
	if (source != NULL)
		source->Release();
	if (FAILED(hr))
	{
		scaled->Release();
		return;
	}
	(*texture)->Release();
	*texture = scaled;
}

BOOL LoadTextureFromFileMax(const char *path, IDirect3DDevice8 *device, IDirect3DTexture8 **texture,
                            int maxWidth, int maxHeight)
{
	if (!LoadTextureFromFile(path, device, texture, maxWidth, maxHeight, NULL))
		return FALSE;
	if (maxWidth > 1 && maxHeight > 1)
	{
		CD3DLock d3dLock;
		ShrinkTexture(device, texture, (UINT)maxWidth, (UINT)maxHeight);
	}
	return TRUE;
}

// 0x0009F19C (texture in eax)
HRESULT CaptureBackBuffer(IDirect3DTexture8 **texture, BOOL backBuffer)
{
	HRESULT hr = E_FAIL;
	ReleaseTexture(*texture);
	IDirect3DSurface8 *surface = NULL;
	g_pd3dDevice->GetBackBuffer(backBuffer ? 0 : -1, 0, &surface);
	if (surface == NULL)
		return E_FAIL;   // (fix: no buffer, as during a mode change)
	D3DSURFACE_DESC desc;
	surface->GetDesc(&desc);
	if (desc.Width != 0 && desc.Height != 0)
	{
		D3DDISPLAYMODE mode;
		g_pd3dDevice->GetDisplayMode(&mode);
		g_pd3dDevice->CreateTexture(640, 480, 1, 0, mode.Format, 0, texture);
		if (*texture != NULL)
		{
			IDirect3DSurface8 *level = NULL;
			(*texture)->GetSurfaceLevel(0, &level);
			if (level != NULL)
			{
				D3DXLoadSurfaceFromSurface(level, NULL, NULL, surface, NULL, NULL, D3DX_FILTER_NONE, 0);
				level->Release();
				hr = S_OK;
			}
		}
	}
	surface->Release();
	return hr;
}

#ifndef UX_WIN32
// (Not in the original.) Whether the screen the last program left (its
// AvSetSavedDataAddress) is a real frame buffer: in RAM, a surface, of a
// screen's size and a frame buffer's format, its pixels in RAM too. The
// kernel keeps only what that program marked persistent; a program that
// left a pointer to anything else (some homebrew SDKs' D3D) left the next
// one reading whatever was there since, and the copy below then ran off
// into memory: a hang, or garbage drawn in the fade-in.
static BOOL IsSavedScreenValid(const void *saved)
{
	// (The XDK's D3D resource header fields, spelled out: the host check
	// builds this without the Xbox headers.)
	const DWORD COMMON_TYPE_MASK = 0x00070000, COMMON_TYPE_SURFACE = 0x00050000;
	const DWORD SIZE_WIDTH_MASK = 0x00000FFF, SIZE_HEIGHT_MASK = 0x00FFF000, SIZE_HEIGHT_SHIFT = 12;
	const DWORD SIZE_PITCH_MASK = 0xFF000000, SIZE_PITCH_SHIFT = 24;
	MEMORYSTATUS memory;
	memory.dwLength = sizeof(memory);
	GlobalMemoryStatus(&memory);
	DWORD ram = memory.dwTotalPhys > 64u * 1024 * 1024 ? 128u * 1024 * 1024 : 64u * 1024 * 1024;
	DWORD address = (DWORD)(uintptr_t)saved;
	if ((address & 3) != 0 || address < 0x80000000u || address >= 0x80000000u + ram - 0x14)
		return FALSE;
	const DWORD *fields = (const DWORD *)saved;   // Common, Data, Lock, Format, Size
	if ((fields[0] & COMMON_TYPE_MASK) != COMMON_TYPE_SURFACE || fields[4] == 0)
		return FALSE;
	DWORD width = (fields[4] & SIZE_WIDTH_MASK) + 1;
	DWORD height = ((fields[4] & SIZE_HEIGHT_MASK) >> SIZE_HEIGHT_SHIFT) + 1;
	DWORD pitch = (((fields[4] & SIZE_PITCH_MASK) >> SIZE_PITCH_SHIFT) + 1) * 64;
	DWORD format = (fields[3] >> 8) & 0xFF;   // linear R5G6B5, A8R8G8B8, X1R5G5B5, X8R8G8B8
	if (format != 0x11 && format != 0x12 && format != 0x1C && format != 0x1E)
		return FALSE;
	DWORD bytes = format == 0x12 || format == 0x1E ? 4 : 2;
	if (width < 320 || width > 1920 || height < 240 || height > 1088 || pitch < width * bytes)
		return FALSE;
	DWORD data = fields[1] & 0x0FFFFFFF;   // (physical)
	return data < ram && pitch * height <= ram - data;
}
#endif

// 0x0009F23D
HRESULT CaptureSavedScreen(IDirect3DTexture8 **texture, IDirect3DDevice8 * /*device*/)
{
	IDirect3DSurface8 *saved = (IDirect3DSurface8 *)AvGetSavedDataAddress();
	if (saved == NULL)
		return S_OK;
#ifndef UX_WIN32
	if (!IsSavedScreenValid(saved))
		return S_OK;   // (no fade from it)
#endif
	D3DSURFACE_DESC desc;
	saved->GetDesc(&desc);
	if (desc.Width != 0 && desc.Height != 0)
	{
		D3DDISPLAYMODE mode;
		g_pd3dDevice->GetDisplayMode(&mode);
		// (Fix: nothing when the texture can't be made; the original used it
		// regardless.)
		if (FAILED(g_pd3dDevice->CreateTexture(640, 480, 1, 0, mode.Format, 0, texture)) || *texture == NULL)
			return S_OK;
		IDirect3DSurface8 *level = NULL;
		(*texture)->GetSurfaceLevel(0, &level);
		D3DXLoadSurfaceFromSurface(level, NULL, NULL, saved, NULL, NULL, D3DX_FILTER_TRIANGLE, 0);
		level->Release();
	}
	return S_OK;
}

// 0x0009AEB8
// The captured screen (a linear texture, texel coordinates) over the
// width x height display at alpha. Afterwards it puts back modulate, wrap
// and no blending, then turns texturing off.
void DrawSavedScreen(IDirect3DTexture8 *texture, DWORD width, DWORD height, float alpha)
{
	struct STexelVertex
	{
		float x, y, z, rhw;
		float u, v;
	};
	float w = (float)(int)width;
	float h = (float)(int)height;
	STexelVertex v[4] = {
		{-0.5f, -0.5f, 1.0f, 0.0f, 0.0f, 0.0f},
		{w - 0.5f, -0.5f, 1.0f, 0.0f, w, 0.0f},
		{w - 0.5f, h - 0.5f, 1.0f, 0.0f, w, h},
		{-0.5f, h - 0.5f, 1.0f, 0.0f, 0.0f, h},
	};

	g_pd3dDevice->SetTexture(0, texture);
	g_pd3dDevice->SetPixelShader(0);
	// (The original writes these into D3D's texture stage state cache.)
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
	g_pd3dDevice->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	g_pd3dDevice->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
	g_pd3dDevice->SetRenderState(D3DRS_TEXTUREFACTOR, (DWORD)(int)(alpha * 255.0f) << 24);
	g_pd3dDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	g_pd3dDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	g_pd3dDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	g_pd3dDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	g_pd3dDevice->SetRenderState(D3DRS_ZENABLE, FALSE);
	g_pd3dDevice->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
	g_pd3dDevice->DrawVerticesUP(D3DPT_QUADLIST, 4, v, sizeof(STexelVertex));

	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	g_pd3dDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
	g_pd3dDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
	g_pd3dDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	g_pd3dDevice->SetRenderState(D3DRS_TEXTUREFACTOR, 0xFF000000);
	// Then texturing off again (both stages disabled).
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_DISABLE);
	g_pd3dDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	g_pd3dDevice->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	g_pd3dDevice->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	g_pd3dDevice->SetTexture(0, NULL);
}

// 0x0009F909
bool LoadXprTexture(const char *path, IDirect3DTexture8 **texture, BOOL colorKey)
{
	CD3DLock d3dLock;
	if (texture == NULL)
		return false;
	*texture = NULL;
	HANDLE file = CreateFileA(path, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return *texture != NULL;
	SXbxHeader header;
	memset(&header, 0, sizeof(header));
	DWORD read;
	if (!ReadFile(file, &header, sizeof(header), &read, NULL))
	{
		CloseHandle(file);
		return false;
	}
	BOOL ok = read == sizeof(header) && (header.magic == 0x30525058 || header.magic == 0x31525058) &&
	          header.headerSize == 0x800 && header.endMarker == 0xFFFFFFFF && header.texture.Common < 0x828480 &&
	          D3DResource_GetType(&header.texture) == D3DRTYPE_TEXTURE;
	if (ok)
	{
		D3DSURFACE_DESC desc;
		Get2DSurfaceDesc(&header.texture, 0, &desc);
		ok = SUCCEEDED(D3DXCreateTexture(g_pd3dDevice, desc.Width, desc.Height, 1, 0, desc.Format, 0, texture));
		if (ok)
		{
			// The data straight into the texture. (It's never unlocked.)
			// (Fix: the file's size is checked against the texture first.)
			D3DLOCKED_RECT locked;
			locked.pBits = NULL;
			(*texture)->LockRect(0, &locked, NULL, D3DLOCK_READONLY);
			DWORD dataSize = header.totalSize - header.headerSize;
			SetFilePointer(file, 0x800, NULL, FILE_BEGIN);
			ok = header.totalSize >= header.headerSize && XprTextureDataFits(*texture, locked, &dataSize) &&
			     ReadFile(file, locked.pBits, dataSize, &read, NULL);
			ok &= read == dataSize;
			if (ok)
			{
				// (Onto itself, with black as the color key.)
				if (colorKey)
				{
					IDirect3DSurface8 *level = NULL;
					(*texture)->GetSurfaceLevel(0, &level);
					D3DXLoadSurfaceFromSurface(level, NULL, NULL, level, NULL, NULL, D3DX_FILTER_NONE, 0xFF000000);
					level->Release();
				}
				CloseHandle(file);
				return *texture != NULL;
			}
		}
		// Quirk: a texture that failed to fill is dropped, not released.
		*texture = NULL;
	}
	CloseHandle(file);
	return false;
}

// 0x000A2371 (path in eax)
BOOL LoadXprFileTexture(const char *path, IDirect3DTexture8 **texture, BOOL colorKey)
{
	CD3DLock d3dLock;
	if (texture == NULL)
		return FALSE;
	*texture = NULL;
	BOOL ok = FALSE;
	CXBPackedResource xpr;
	if (SUCCEEDED(xpr.Create(path, 1, NULL)))
	{
		IDirect3DTexture8 *source = (IDirect3DTexture8 *)xpr.GetResource(0);
		if (source != NULL)
		{
			D3DSURFACE_DESC desc;
			Get2DSurfaceDesc((D3DResource *)source, 0, &desc);
			if (SUCCEEDED(D3DXCreateTexture(g_pd3dDevice, desc.Width, desc.Height, 1, 0, desc.Format, 0, texture)))
			{
				IDirect3DSurface8 *from = NULL;
				IDirect3DSurface8 *to = NULL;
				source->GetSurfaceLevel(0, &from);
				(*texture)->GetSurfaceLevel(0, &to);
				D3DXLoadSurfaceFromSurface(to, NULL, NULL, from, NULL, NULL, D3DX_FILTER_NONE, colorKey ? 0xFF000000 : 0);
				to->Release();
				from->Release();
				ok = TRUE;
			}
		}
		xpr.Destroy();
	}
	return ok;
}

// (Fix for the .xbx/.xpr loaders: the original read the header's data size
// into the texture unchecked, so a bad icon or skin image overran it. Data
// past the first level (padding, mipmaps) is now left unread: *dataSize is
// cut to what the texture holds.)
BOOL XprTextureDataFits(IDirect3DTexture8 *texture, const D3DLOCKED_RECT &locked, DWORD *dataSize)
{
	D3DSURFACE_DESC level;
	if (texture == NULL || locked.pBits == NULL || FAILED(texture->GetLevelDesc(0, &level)))
		return FALSE;
	if (*dataSize > level.Size)
		*dataSize = level.Size;
	return TRUE;
}
