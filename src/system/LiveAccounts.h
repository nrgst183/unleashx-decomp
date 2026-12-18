// (Not in the original.) Xbox Live accounts on the hard disk and the memory
// units, as the MS dashboard's memory screen manages them: listed, copied
// between the drives and deleted. See LiveAccounts.cpp and
// docs/GAME_SAVES.md.
#pragma once

#include "../common/Platform.h"

// An account as the Xbox keeps it (the XDK's XONLINE_USER, 0x70 bytes).
#pragma pack(push, 4)
struct SLiveAccount
{
	ULONGLONG xuid;         // +0x00 the account's id
	DWORD xuidFlags;        // +0x08
	char gamertag[16];      // +0x0C
	DWORD options;          // +0x1C LIVE_ACCOUNT_*
	BYTE passcode[4];       // +0x20
	BYTE reserved[72];      // +0x24 the rest of the account (its key, realm...)
	HRESULT hr;             // +0x6C
};
#pragma pack(pop)

#define LIVE_ACCOUNT_PASSCODE 0x00000001   // a passcode is asked at sign-in
#define LIVE_ACCOUNT_FROM_MU 0x80000000    // read from a memory unit; port and slot below
#define LIVE_ACCOUNT_MU_BITS 0xF0000000

// At most this many on the hard disk; a memory unit holds one.
#define LIVE_ACCOUNTS_ON_HARD_DISK 8

// The hard disk's accounts into accounts (room for
// LIVE_ACCOUNTS_ON_HARD_DISK); how many, or -1 if they can't be read.
int ReadHardDiskLiveAccounts(SLiveAccount *accounts);
// A memory unit's account (by its port and slot); FALSE if it has none.
BOOL ReadMemoryUnitLiveAccount(DWORD port, DWORD slot, SLiveAccount *account);
// Adds an account to the hard disk (one with the same id is replaced).
HRESULT WriteHardDiskLiveAccount(const SLiveAccount *account);
HRESULT DeleteHardDiskLiveAccount(const SLiveAccount *account);
// Puts an account on the memory unit mounted as drive (its XAPI letter),
// replacing the one there; NULL leaves it without one.
// Not written yet (E_NOTIMPL; LIVE_ACCOUNTS_ON_UNITS is 0). RXDK's library
// did it before, but in xemu that overwrote the unit's first sector with
// garbage, destroying its file system.
HRESULT WriteMemoryUnitLiveAccount(char drive, const SLiveAccount *account);

// What the console asks Xbox Live's machine account service for its machine
// account with: its serial number (12 digits) and its online key. FALSE on
// a console without them (a development kit, or the Windows build).
BOOL ReadMachineServiceIdentity(char serial[13], BYTE key[16]);
// The console's machine account (config sector 1), key decrypted; FALSE if
// it has none.
BOOL ReadMachineAccount(SLiveAccount *account);
// Keeps the console's machine account (config sector 1, signed as retail
// signs it), as the machine account service gave it.
BOOL WriteMachineAccount(const SLiveAccount *account);
#define LIVE_ACCOUNTS_ON_UNITS 0
