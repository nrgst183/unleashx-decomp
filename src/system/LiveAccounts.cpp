// (Not in the original.) Xbox Live accounts on the hard disk and the memory
// units (LiveAccounts.h).
//
// The XDK's Xbox Live library keeps these in its CXo object: the hard
// disk's accounts in the network configuration sectors (each signed with an
// HMAC, the account's key encrypted with the console's hard disk key), a
// memory unit's in the unit's volume metadata. Those functions (users.cpp in
// the library) only use the object for the configuration volume's handle,
// at +0x20, which the library's XOnlineStartup opens with
// XNetOpenConfigVolume. So they're called here on a stand-in object holding
// just that handle, without starting Xbox Live (which needs the online
// network library) at all. The four other CXo functions users.cpp refers to
// are for paths not used here; empty ones below keep the linker from
// pulling in the rest of the library.
#include "LiveAccounts.h"

#include <cstring>

// (The RXDK build only: these bind the library's functions by name with
// clang's assembler labels. The Windows and the VC7.1 builds have none.)
#if !defined(UX_WIN32) && defined(__clang__)

// The library's CXo functions, by their (Microsoft C++) names: the dash is
// built with the other C++ name mangling, so they're bound by name and
// called as __thiscall with the object first.
struct SXo
{
	BYTE unknown00[0x20];
	HANDLE configVolume;      // +0x20
	BYTE unknown24[0x100];    // (unused by these; room to spare)
};
#define XO_THISCALL __attribute__((thiscall))
long XO_THISCALL XoGetUsersFromHD(SXo *xo, void *users, unsigned long *count)
	__asm__("?_XOnlineGetUsersFromHD@CXo@@QAEJPAUXONLINE_USER@@PAK@Z");
long XO_THISCALL XoAddUserToHD(SXo *xo, void *user) __asm__("?_XOnlineAddUserToHD@CXo@@QAEJPAUXONLINE_USER@@@Z");
long XO_THISCALL XoRemoveUserFromHD(SXo *xo, void *user)
	__asm__("?_XOnlineRemoveUserFromHD@CXo@@QAEJPAUXONLINE_USER@@@Z");
long XO_THISCALL XoGetUserFromMU(SXo *xo, unsigned long port, unsigned long slot, void *user)
	__asm__("?_XOnlineGetUserFromMU@CXo@@QAEJKKPAUXONLINE_USER@@@Z");
long XO_THISCALL XoSetUserInMU(SXo *xo, char drive, void *user)
	__asm__("?_XOnlineSetUserInMU@CXo@@QAEJDPAUXONLINE_USER@@@Z");

// The four other CXo functions users.cpp refers to, for paths not used here.
long XO_THISCALL XoTaskClose(SXo *xo, void *task) __asm__("?XOnlineTaskClose@CXo@@QAEJPAUXONLINETASK_HANDLE__@@@Z");
long XO_THISCALL XoTaskContinue(SXo *xo, void *task)
	__asm__("?XOnlineTaskContinue@CXo@@QAEJPAUXONLINETASK_HANDLE__@@@Z");
long XO_THISCALL XoCacheClose(SXo *xo, void *cache) __asm__("?CacheClose@CXo@@IAEJPAX@Z");
long XO_THISCALL XoCacheLookup(SXo *xo, void *cache, void *context)
	__asm__("?CacheLookup@CXo@@IAEJPAXPAUXONLC_CONTEXT@@@Z");

long XO_THISCALL XoTaskClose(SXo *, void *)
{
	return E_NOTIMPL;
}

long XO_THISCALL XoTaskContinue(SXo *, void *)
{
	return E_NOTIMPL;
}

long XO_THISCALL XoCacheClose(SXo *, void *)
{
	return E_NOTIMPL;
}

long XO_THISCALL XoCacheLookup(SXo *, void *, void *)
{
	return E_NOTIMPL;
}

extern "C" HANDLE __stdcall XNetOpenConfigVolume();
extern "C" void __stdcall XNetCloseConfigVolume(HANDLE volume);

// A stand-in CXo with the configuration volume open, for the hard disk's.
class CLiveUsers
{
public:
	CLiveUsers()
	{
		memset(&m_xo, 0, sizeof(m_xo));
		m_xo.configVolume = XNetOpenConfigVolume();
	}
	~CLiveUsers()
	{
		if (IsOpen())
			XNetCloseConfigVolume(m_xo.configVolume);
	}
	BOOL IsOpen() const
	{
		return m_xo.configVolume != NULL && m_xo.configVolume != INVALID_HANDLE_VALUE;
	}
	SXo m_xo;
};

static void *User(const SLiveAccount *account)
{
	return (void *)const_cast<SLiveAccount *>(account);
}

int ReadHardDiskLiveAccounts(SLiveAccount *accounts)
{
	CLiveUsers users;
	if (!users.IsOpen())
		return -1;
	// (The library clears room for 8 and fills in up to that many.)
	unsigned long count = 0;
	if (XoGetUsersFromHD(&users.m_xo, User(accounts), &count) < 0)
		return -1;
	return (int)(count > LIVE_ACCOUNTS_ON_HARD_DISK ? LIVE_ACCOUNTS_ON_HARD_DISK : count);
}

BOOL ReadMemoryUnitLiveAccount(DWORD port, DWORD slot, SLiveAccount *account)
{
	SXo xo;
	memset(&xo, 0, sizeof(xo));
	if (XoGetUserFromMU(&xo, port, slot, User(account)) < 0)
		return FALSE;
	// An emptied unit (WriteMemoryUnitLiveAccount with NULL) holds a
	// valid record without a gamertag.
	return account->gamertag[0] != 0;
}

HRESULT WriteHardDiskLiveAccount(const SLiveAccount *account)
{
	CLiveUsers users;
	if (!users.IsOpen())
		return E_FAIL;
	SLiveAccount copy = *account;
	copy.options &= ~LIVE_ACCOUNT_MU_BITS;   // (it's the hard disk's now)
	copy.hr = S_OK;
	// The same account replaced.
	SLiveAccount existing[LIVE_ACCOUNTS_ON_HARD_DISK];
	unsigned long count = 0;
	if (XoGetUsersFromHD(&users.m_xo, User(existing), &count) >= 0)
	{
		for (unsigned long i = 0; i < count && i < LIVE_ACCOUNTS_ON_HARD_DISK; i++)
		{
			if (existing[i].xuid == copy.xuid)
				XoRemoveUserFromHD(&users.m_xo, User(&existing[i]));
		}
	}
	return XoAddUserToHD(&users.m_xo, User(&copy));
}

HRESULT DeleteHardDiskLiveAccount(const SLiveAccount *account)
{
	CLiveUsers users;
	if (!users.IsOpen())
		return E_FAIL;
	SLiveAccount copy = *account;
	return XoRemoveUserFromHD(&users.m_xo, User(&copy));
}

HRESULT WriteMemoryUnitLiveAccount(char drive, const SLiveAccount *account)
{
	SLiveAccount copy;
	memset(&copy, 0, sizeof(copy));
	if (account != NULL)
	{
		copy = *account;
		copy.options &= ~LIVE_ACCOUNT_MU_BITS;
		copy.hr = S_OK;
	}
	SXo xo;
	memset(&xo, 0, sizeof(xo));
	return XoSetUserInMU(&xo, drive, User(&copy));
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

#endif
