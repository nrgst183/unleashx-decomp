// The XDK sample framework's packed resources (.xpr files) as UnleashX links
// them. Xbox only. See app/XBApp.h.
#include "../app/XBApp.h"

#include <stdio.h>

#define XPR0_MAGIC_VALUE 0x30525058
#define XPR1_MAGIC_VALUE 0x31525058

// 0x00093025: the file name as given if it has a drive, else under
// g_strMediaPath; fails if it can't be opened. (src in esi, dst in edi)
HRESULT XBUtil_FindMediaFile(char *dst, const char *src)
{
	if (src == NULL || dst == NULL || src[0] == 0)
		return E_INVALIDARG;
	// (Fix: the original strcpy'd and sprintf'd into dst unbounded, read src[1]
	// of an empty name, and formatted a message into a 340-byte buffer it never
	// used. Every caller's buffer is at least MAX_PATH.)
	if (src[1] != ':')
	{
		size_t mediaLen = strlen(g_strMediaPath);
		if (mediaLen + strlen(src) >= MAX_PATH)
			return E_INVALIDARG;
		strcpy(dst, g_strMediaPath);
		strcpy(dst + mediaLen, src);
	}
	else
	{
		if (strlen(src) >= MAX_PATH)
			return E_INVALIDARG;
		strcpy(dst, src);
	}
	HANDLE file = CreateFileA(dst, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return 0x82000004;
	CloseHandle(file);
	return S_OK;
}

// 0x000972B3 (this in eax)
CXBPackedResource::CXBPackedResource()
{
	m_pSysMemData = NULL;
	m_dwSysMemDataSize = 0;
	m_pVidMemData = NULL;
	m_dwVidMemDataSize = 0;
	m_pResourceTags = NULL;
	m_dwNumResourceTags = 0;
}

// 0x000972AE
CXBPackedResource::~CXBPackedResource()
{
	Destroy();
}

// XPR1 files carry their own tag table at the start of the system-memory
// part, with offsets to make into pointers. (Fix: FALSE when the table or a
// name or resource offset falls outside the data; the original trusted all
// of them, and the image viewer opens any .xpr.)
static BOOL FixupTags(CXBPackedResource *resource, DWORD sysSize)
{
	if (sysSize < 4)
		return FALSE;
	DWORD *data = (DWORD *)resource->m_pSysMemData;
	DWORD count = data[0];
	// (Fix: also needs room for the NULL-named entry after the last tag, which
	// GetData's search runs to; the original could read past the table.)
	if (count >= (sysSize - 4) / sizeof(XBRESOURCE))
		return FALSE;
	XBRESOURCE *tags = (XBRESOURCE *)(data + 1);
	if (tags[count].strName != NULL)
		return FALSE;
	for (DWORD i = 0; i < count; i++)
	{
		DWORD name = (DWORD)(uintptr_t)tags[i].strName;
		if (name >= sysSize || memchr(resource->m_pSysMemData + name, 0, sysSize - name) == NULL ||
		    tags[i].dwOffset >= sysSize)
			return FALSE;
	}
	resource->m_dwNumResourceTags = count;
	resource->m_pResourceTags = tags;
	for (DWORD i = 0; i < count; i++)
		tags[i].strName += (DWORD)(uintptr_t)resource->m_pSysMemData;
	return TRUE;
}

// An XPR header's sizes, when they make sense. (Fix: the original took them
// as they came, so a header size under 12 made the system-memory size wrap.)
#define XPR_MAX_SIZE 0x4000000
static BOOL XprSizesValid(const XPR_HEADER &header)
{
	return header.dwHeaderSize >= sizeof(XPR_HEADER) && header.dwTotalSize >= header.dwHeaderSize &&
	       header.dwTotalSize <= XPR_MAX_SIZE;
}

// 0x0009714B
HRESULT CXBPackedResource::Create(const char *fileName, DWORD numResourceTags, void *resourceTags)
{
	CD3DLock d3dLock;   // (fonts and resource.xpr load on the startup threads)
	char path[512];
	if (FAILED(XBUtil_FindMediaFile(path, fileName)))
		return E_FAIL;
	HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_READONLY,
	                          NULL);
	if (file == INVALID_HANDLE_VALUE)
		return E_FAIL;
	XPR_HEADER header;
	DWORD read = 0;
	memset(&header, 0, sizeof(header));
	ReadFile(file, &header, sizeof(header), &read, NULL);
	BOOL xpr1;
	if (header.dwMagic == XPR0_MAGIC_VALUE)
		xpr1 = FALSE;
	else if (header.dwMagic == XPR1_MAGIC_VALUE)
		xpr1 = TRUE;
	else
	{
		CloseHandle(file);
		return E_INVALIDARG;
	}
	if (read != sizeof(header) || !XprSizesValid(header))
	{
		CloseHandle(file);
		return E_INVALIDARG;
	}
	m_dwSysMemDataSize = header.dwHeaderSize - sizeof(header);
	m_dwVidMemDataSize = header.dwTotalSize - header.dwHeaderSize;
	m_pSysMemData = new BYTE[m_dwSysMemDataSize + 1];   // (+1: never a zero-size array)
	m_pVidMemData = (BYTE *)D3D_AllocContiguousMemory(m_dwVidMemDataSize, D3DTEXTURE_ALIGNMENT);
	if (m_pSysMemData == NULL || (m_pVidMemData == NULL && m_dwVidMemDataSize != 0))
	{
		CloseHandle(file);
		Destroy();
		return E_OUTOFMEMORY;
	}
	// (Fix: the original ignored the byte counts, so a truncated file left
	// uninitialized memory to be used as resources.)
	BOOL readSys = ReadFile(file, m_pSysMemData, m_dwSysMemDataSize, &read, NULL) && read == m_dwSysMemDataSize;
	BOOL readVid = readSys && (m_dwVidMemDataSize == 0 ||
	               (ReadFile(file, m_pVidMemData, m_dwVidMemDataSize, &read, NULL) && read == m_dwVidMemDataSize));
	CloseHandle(file);
	if (!readSys || !readVid)
	{
		Destroy();
		return E_FAIL;
	}
	if (xpr1 && !FixupTags(this, m_dwSysMemDataSize))
	{
		Destroy();
		return E_INVALIDARG;
	}
	if (numResourceTags != 0 || resourceTags != NULL)
	{
		m_pResourceTags = resourceTags;
		m_dwNumResourceTags = numResourceTags;
	}
	return S_OK;
}

// 0x00096F48: the same from an .xpr image in memory.
HRESULT CXBPackedResource::CreateFromMemory(const void *xpr, DWORD numResourceTags, void *resourceTags)
{
	CD3DLock d3dLock;
	if (xpr == NULL)
		return E_FAIL;
	const XPR_HEADER *header = (const XPR_HEADER *)xpr;
	BOOL xpr1;
	if (header->dwMagic == XPR0_MAGIC_VALUE)
		xpr1 = FALSE;
	else if (header->dwMagic == XPR1_MAGIC_VALUE)
		xpr1 = TRUE;
	else
		return E_INVALIDARG;
	if (!XprSizesValid(*header))
		return E_INVALIDARG;
	// Quirk: the sizes are used but not stored.
	DWORD sysSize = header->dwHeaderSize - sizeof(XPR_HEADER);
	DWORD vidSize = header->dwTotalSize - header->dwHeaderSize;
	m_pSysMemData = new BYTE[sysSize + 1];
	m_pVidMemData = (BYTE *)D3D_AllocContiguousMemory(vidSize, D3DTEXTURE_ALIGNMENT);
	if (m_pSysMemData == NULL || (m_pVidMemData == NULL && vidSize != 0))
	{
		Destroy();
		return E_OUTOFMEMORY;
	}
	memcpy(m_pSysMemData, (const BYTE *)xpr + sizeof(XPR_HEADER), sysSize);
	memcpy(m_pVidMemData, (const BYTE *)xpr + sizeof(XPR_HEADER) + sysSize, vidSize);
	if (xpr1 && !FixupTags(this, sysSize))
	{
		Destroy();
		return E_INVALIDARG;
	}
	if (numResourceTags != 0 || resourceTags != NULL)
	{
		m_pResourceTags = resourceTags;
		m_dwNumResourceTags = numResourceTags;
	}
	return S_OK;
}

// 0x00097104
void CXBPackedResource::Destroy()
{
	if (m_pSysMemData != NULL)
		delete[] m_pSysMemData;
	m_pSysMemData = NULL;
	m_dwSysMemDataSize = 0;
	if (m_pVidMemData != NULL)
		D3D_FreeContiguousMemory(m_pVidMemData);
	m_pVidMemData = NULL;
	m_dwVidMemDataSize = 0;
	m_pResourceTags = NULL;
	m_dwNumResourceTags = 0;
}

// 0x00097134
HRESULT CXBPackedResource::GetResourceTags(DWORD *count, XBRESOURCE **tags)
{
	if (count != NULL)
		*count = m_dwNumResourceTags;
	if (tags != NULL)
		*tags = (XBRESOURCE *)m_pResourceTags;
	return S_OK;
}

// 0x0009726F: the named resource in the system-memory data, by the tag
// table (names without case).
static void *GetData(CXBPackedResource *resource, const char *name)
{
	XBRESOURCE *tags = (XBRESOURCE *)resource->m_pResourceTags;
	if (tags == NULL || name == NULL)
		return NULL;
	for (int i = 0; tags[i].strName != NULL; i++)
		if (_stricmp(name, tags[i].strName) == 0)
			return resource->m_pSysMemData + tags[i].dwOffset;
	return NULL;
}

// 0x0001C7E4: registered on first use (or, for a push buffer in system
// memory, made absolute), and AddRef'd. (resource in esi)
static D3DResource *RegisterResource(CXBPackedResource *packed, D3DResource *resource)
{
	if (resource == NULL || (resource->Common & D3DCOMMON_REFCOUNT_MASK) != 1)
		return resource;
	// A push buffer (bit 17 of the type) whose data is in system memory
	// (the top bit) is fixed up instead of registered.
	if ((resource->Common & 0x00020000) == 0 || (int)resource->Common >= 0)
		D3DResource_Register(resource, packed->m_pVidMemData);
	else
		resource->Data += (DWORD)packed->m_pSysMemData;
	D3DResource_AddRef(resource);
	return resource;
}

D3DResource *CXBPackedResource::GetResource(DWORD offset)
{
	return RegisterResource(this, (D3DResource *)(m_pSysMemData + offset));
}

// 0x0001C81B
IDirect3DTexture8 *CXBPackedResource::GetTexture(const char *name)
{
	return (IDirect3DTexture8 *)RegisterResource(this, (D3DResource *)GetData(this, name));
}
