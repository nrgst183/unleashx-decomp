// (Not in the original.) Xbox Live accounts on the hard disk and the memory
// units (LiveAccounts.h), kept as a retail Xbox keeps them, so they're the
// same accounts the MS dashboards and games see: the store itself is the
// dash's own Xbox Live client's (src/live/XlAccounts.cpp); this gives it
// the hard disk's config area (partition 0, read and written a sector at a
// time) and the console's hard disk key, and reads the memory units'
// metadata.
//
// (This used to call RXDK's Xbox Live library, a March 2002 pre-release
// whose store is laid out differently: it listed none of a retail console's
// accounts, and adding one could overwrite the retail index.)
#include "LiveAccounts.h"

#include <cstring>

#include "../live/XlAccounts.h"
#include "../live/XlCrypto.h"
#include "../live/XlKerberos.h"

typedef char LiveAccountSizeCheck[sizeof(SLiveAccount) == XL_USER_SIZE ? 1 : -1];

#if !defined(UX_WIN32) && defined(__clang__)

#include "../common/XboxKernel.h"

extern "C" DWORD __stdcall XReadMUMetaData(DWORD port, DWORD slot, void *buffer, DWORD offset, DWORD length);

// The config area: sector n is at byte (n + 8) * 512 of partition 0.
class CHardDiskConfig : public XlSectorStore
{
public:
	CHardDiskConfig() : m_hDisk(INVALID_HANDLE_VALUE)
	{
		ANSI_STRING name;
		RtlInitAnsiString(&name, "\\Device\\Harddisk0\\Partition0");
		OBJECT_ATTRIBUTES attributes = {NULL, &name, OBJ_CASE_INSENSITIVE};
		IO_STATUS_BLOCK status;
		HANDLE disk;
		if (NtOpenFile(&disk, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attributes, &status,
		               FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT) >= 0)
			m_hDisk = disk;
	}
	~CHardDiskConfig()
	{
		if (IsOpen())
			NtClose(m_hDisk);
	}
	BOOL IsOpen() const
	{
		return m_hDisk != INVALID_HANDLE_VALUE;
	}
	bool ReadSector(unsigned sector, uint8_t raw[XL_SECTOR_SIZE])
	{
		DWORD done = 0;
		return Seek(sector) && ReadFile(m_hDisk, raw, XL_SECTOR_SIZE, &done, NULL) && done == XL_SECTOR_SIZE;
	}
	bool WriteSector(unsigned sector, const uint8_t raw[XL_SECTOR_SIZE])
	{
		DWORD done = 0;
		return Seek(sector) && WriteFile(m_hDisk, raw, XL_SECTOR_SIZE, &done, NULL) && done == XL_SECTOR_SIZE;
	}

private:
	bool Seek(unsigned sector)
	{
		// (Only the config area: its first 24 sectors.)
		if (!IsOpen() || sector >= 24)
			return false;
		LARGE_INTEGER at;
		at.QuadPart = (LONGLONG)(sector + 8) * XL_SECTOR_SIZE;
		return SetFilePointerEx(m_hDisk, at, NULL, FILE_BEGIN) != FALSE;
	}

	HANDLE m_hDisk;
};

// The index's IVs. (Not XNetRandom: it hangs until the network is
// started.) SHA-1 of the performance counter, the time and a count.
static void RandomBytes(uint8_t *out, size_t length)
{
	static DWORD s_count;
	while (length > 0)
	{
		struct
		{
			LARGE_INTEGER counter;
			DWORD ticks;
			DWORD count;
		} seed;
		QueryPerformanceCounter(&seed.counter);
		seed.ticks = GetTickCount();
		seed.count = ++s_count;
		uint8_t digest[20];
		XlSha1Digest(&seed, sizeof(seed), digest);
		size_t n = length < sizeof(digest) ? length : sizeof(digest);
		memcpy(out, digest, n);
		out += n;
		length -= n;
	}
}

int ReadHardDiskLiveAccounts(SLiveAccount *accounts)
{
	CHardDiskConfig config;
	if (!config.IsOpen())
		return -1;
	return XlGetHardDiskUsers(&config, XboxHDKey, (uint8_t *)accounts);
}

BOOL ReadMemoryUnitLiveAccount(DWORD port, DWORD slot, SLiveAccount *account)
{
	memset(account, 0, sizeof(*account));
	uint8_t record[XL_USER_RECORD_SIZE];
	if ((LONG)XReadMUMetaData(port, slot, record, 80, XL_USER_RECORD_SIZE) < 0)
		return FALSE;
	if (!XlUserFromMemoryUnitRecord(record, port * 2 + slot, (uint8_t *)account))
		return FALSE;
	// An emptied unit holds a record without a gamertag.
	return account->gamertag[0] != 0;
}

HRESULT WriteHardDiskLiveAccount(const SLiveAccount *account)
{
	CHardDiskConfig config;
	if (!config.IsOpen())
		return E_FAIL;
	SLiveAccount copy = *account;
	copy.options &= ~LIVE_ACCOUNT_MU_BITS;   // (it's the hard disk's now)
	copy.hr = S_OK;
	return (HRESULT)XlAddHardDiskUser(&config, XboxHDKey, (const uint8_t *)&copy, RandomBytes);
}

HRESULT DeleteHardDiskLiveAccount(const SLiveAccount *account)
{
	CHardDiskConfig config;
	if (!config.IsOpen())
		return E_FAIL;
	return (HRESULT)XlRemoveHardDiskUser(&config, XboxHDKey, (const uint8_t *)account);
}

HRESULT WriteMemoryUnitLiveAccount(char, const SLiveAccount *)
{
	// (Not yet: see LiveAccounts.h.)
	return E_NOTIMPL;
}

// EEPROM settings: the serial number and the online key (stored
// encrypted).
#define XC_FACTORY_SERIAL_NUMBER 0x100
#define XC_FACTORY_ONLINE_KEY 0x102

BOOL ReadMachineServiceIdentity(char serial[13], BYTE key[16])
{
	memset(serial, 0, 13);
	ULONG type, length;
	BYTE stored[16];
	static const BYTE zeros[16] = {0};
	// (As the retail library: not on a development kit, nor without a hard
	// disk key.)
	if ((XboxHardwareInfo.Flags & 2) != 0 || memcmp(XboxHDKey, zeros, 16) == 0 ||
	    ExQueryNonVolatileSetting(XC_FACTORY_SERIAL_NUMBER, &type, serial, 12, &length) != 0 ||
	    ExQueryNonVolatileSetting(XC_FACTORY_ONLINE_KEY, &type, stored, 16, &length) != 0)
		return FALSE;
	XlMachineServiceKey(XboxHDKey, stored, key);
	return TRUE;
}

BOOL ReadMachineAccount(SLiveAccount *account)
{
	CHardDiskConfig config;
	return config.IsOpen() && XlLoadMachineAccount(&config, XboxHDKey, (uint8_t *)account);
}

BOOL WriteMachineAccount(const SLiveAccount *account)
{
	CHardDiskConfig config;
	return config.IsOpen() && XlSaveMachineAccount(&config, XboxHDKey, (const uint8_t *)account);
}

#else

// (The Windows and VC7.1 builds have no accounts.)
int ReadHardDiskLiveAccounts(SLiveAccount *)
{
	return 0;
}

BOOL ReadMemoryUnitLiveAccount(DWORD, DWORD, SLiveAccount *)
{
	return FALSE;
}

HRESULT WriteHardDiskLiveAccount(const SLiveAccount *)
{
	return E_NOTIMPL;
}

HRESULT DeleteHardDiskLiveAccount(const SLiveAccount *)
{
	return E_NOTIMPL;
}

HRESULT WriteMemoryUnitLiveAccount(char, const SLiveAccount *)
{
	return E_NOTIMPL;
}

BOOL ReadMachineServiceIdentity(char serial[13], BYTE key[16])
{
	memset(serial, 0, 13);
	memset(key, 0, 16);
	return FALSE;
}

BOOL ReadMachineAccount(SLiveAccount *account)
{
	memset(account, 0, sizeof(*account));
	return FALSE;
}

BOOL WriteMachineAccount(const SLiveAccount *)
{
	return FALSE;
}

#endif
