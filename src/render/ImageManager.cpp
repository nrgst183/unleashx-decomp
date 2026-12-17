// CImageManager (0x0013A2C5-0x0013A5F2). See ImageManager.h.
#include "ImageManager.h"

#include "../common/StrUtil.h"
#include "D3D.h"
#include "Texture.h"

CImageManager *g_pImageManager;   // 0x002761E0

// 0x0013A58E
CImageManager::~CImageManager()
{
	for (std::map<std::string, IDirect3DTexture8 *>::iterator it = m_textures.begin(); it != m_textures.end(); ++it)
	{
		if (it->second != NULL)
			it->second->Release();
	}
	m_textures.clear();
}

// 0x0013A38E
IDirect3DTexture8 *CImageManager::Load(const char *path, UINT width, UINT height)
{
	CD3DLock d3dLock;   // (the game saves scan loads on its thread; the map too)
	std::map<std::string, IDirect3DTexture8 *>::iterator it = m_textures.find(path);
	if (it != m_textures.end())
	{
		if (it->second != NULL)
			it->second->AddRef();
		return it->second;
	}
	if (g_pd3dDevice->IsBusy())
		Sleep(1);
	IDirect3DTexture8 *texture = NULL;
	if (StrCmpNoCase(StrRight(std::string(path), 4), ".xbx") == 0)
	{
		// An .xbx: an .xpr image, else anything D3DX reads (at the asked
		// size, then at the file's own). (Fix: without the color key. The
		// original turned every black pixel of a game's or save's picture
		// transparent, so the screen behind showed through black parts
		// that the MS dashboard shows black.)
		if (!LoadXprTexture(path, &texture, FALSE) && !LoadXprFileTexture(path, &texture, FALSE))
		{
			if (FAILED(D3DXCreateTextureFromFileExA(g_pd3dDevice, path, width != 0 ? width : D3DX_DEFAULT,
			                                        height != 0 ? height : D3DX_DEFAULT, 1, 0, (D3DFORMAT)-1, 1,
			                                        D3DX_FILTER_NONE, D3DX_FILTER_NONE, 0, NULL, NULL, &texture)) &&
			    FAILED(D3DXCreateTextureFromFileExA(g_pd3dDevice, path, D3DX_DEFAULT, D3DX_DEFAULT, 1, 0,
			                                        (D3DFORMAT)-1, 1, D3DX_FILTER_NONE, D3DX_FILTER_NONE, 0, NULL,
			                                        NULL, &texture)))
				texture = NULL;
		}
	}
	else if (!LoadTextureFromFileMax(path, g_pd3dDevice, &texture, (int)width, (int)height))
	{
		texture = NULL;
	}
	// (Fix: the caller gets a reference of its own. The original handed the
	// first caller the cache's, so when that caller released it (a deleted
	// save, a game's saves freed) the cache kept a freed texture. Its memory
	// went to the next texture made, often the menu's preview of an XBE, and
	// the saves screen then showed that XBE's picture for the game or save.)
	if (texture != NULL)
	{
		m_textures[path] = texture;
		texture->AddRef();
	}
	return texture;
}

// 0x0013A320
IDirect3DTexture8 *CImageManager::Find(const char *path)
{
	CD3DLock d3dLock;   // (fix: the saves scan's Load changes the map on its thread)
	std::map<std::string, IDirect3DTexture8 *>::iterator it = m_textures.find(path);
	return it != m_textures.end() ? it->second : NULL;
}

// 0x0013A2C5
BOOL CImageManager::Remove(const char *path)
{
	CD3DLock d3dLock;   // (fix: as Find)
	std::map<std::string, IDirect3DTexture8 *>::iterator it = m_textures.find(path);
	if (it == m_textures.end())
		return FALSE;
	if (it->second != NULL)
		it->second->Release();
	m_textures.erase(it);
	return TRUE;
}
