// (Not in the original.) The Xbox Live accounts and the machine account as
// a retail Xbox keeps them (the 5849 Xbox Live library's users.cpp, read
// from its code), so they're shared with the MS dashboards and games:
//
//   - the hard disk's config area: 512-byte sectors (sector n at byte
//     (n + 8) * 512 of partition 0), each tagged and checksummed
//     (XlConfigSectorEncode / XlConfigSectorDecode);
//   - sector 1: the machine account;
//   - sector 3: the index of the hard disk's accounts, 8 entries of {used,
//     an 8-byte random IV};
//   - sectors 4..11: one account each;
//   - a memory unit: one account in its volume metadata (at byte 80, 108
//     bytes).
//
// An account record is the first 0x6C bytes of XONLINE_USER, its key (16
// bytes at +0x50) triple-DES encrypted, then an 8-byte HMAC (+0x64) of the
// first 100 bytes, keyed with the console's hard disk key (a memory unit's:
// with a fixed key, so it works on any console). Pure logic here; the
// sectors come from an XlSectorStore. See XlAccounts.cpp.
#pragma once

#include "XlTypes.h"

// An account (the XDK's XONLINE_USER, 0x70 bytes).
#define XL_USER_SIZE 0x70
#define XL_USER_RECORD_SIZE 0x6C
#define XL_USER_XUID 0x00
#define XL_USER_XUID_FLAGS 0x08
#define XL_USER_GAMERTAG 0x0C
#define XL_USER_OPTIONS 0x1C
#define XL_USER_PASSCODE 0x20
#define XL_USER_DOMAIN 0x24
#define XL_USER_REALM 0x38
#define XL_USER_KEY 0x50
#define XL_USER_TIME 0x60
#define XL_USER_SIGNATURE 0x64
#define XL_USER_HR 0x6C

// The options' top nibble says where an account was read: 8 + its
// controller port * 2 + slot for a memory unit's.
#define XL_USER_OPTIONS_WHERE 0xF0000000u

// Config sectors.
#define XL_SECTOR_SIZE 512
#define XL_SECTOR_DATA 492
#define XL_SECTOR_MACHINE 1
#define XL_SECTOR_INDEX 3
#define XL_SECTOR_FIRST_USER 4
#define XL_USERS_ON_HARD_DISK 8

// Results (the library's HRESULTs).
#define XL_S_OK 0
#define XL_E_FAIL ((int32_t)0x80004005)
#define XL_E_OUTOFMEMORY ((int32_t)0x8007000E)   // no room for another account
#define XL_E_NOT_FOUND ((int32_t)0x80150006)     // no such account

// The config area: reads and writes whole 512-byte sectors by number.
class XlSectorStore
{
public:
	virtual ~XlSectorStore() {}
	virtual bool ReadSector(unsigned sector, uint8_t raw[XL_SECTOR_SIZE]) = 0;
	virtual bool WriteSector(unsigned sector, const uint8_t raw[XL_SECTOR_SIZE]) = 0;
};

// A sector's 492 bytes of data, FALSE if its tag, versions, trailer or
// checksum are wrong (XNetLoadConfigSector).
bool XlConfigSectorDecode(const uint8_t raw[XL_SECTOR_SIZE], uint8_t data[XL_SECTOR_DATA]);
void XlConfigSectorEncode(const uint8_t data[XL_SECTOR_DATA], uint8_t raw[XL_SECTOR_SIZE]);
// Through a store; a sector that can't be read or doesn't decode is zeros
// (and FALSE).
bool XlLoadConfigSector(XlSectorStore *store, unsigned sector, uint8_t data[XL_SECTOR_DATA]);
bool XlSaveConfigSector(XlSectorStore *store, unsigned sector, const uint8_t data[XL_SECTOR_DATA]);

// The IV a machine account is signed with (and a memory unit's account).
extern const uint8_t g_xlFixedIv[8];

// Signs a record in place: its key encrypted, the HMAC filled in. With
// hdKey (16 bytes), as the hard disk's (machine account: iv is
// g_xlFixedIv); without, as a memory unit's (iv ignored).
void XlSignUserRecord(uint8_t record[XL_USER_RECORD_SIZE], const uint8_t *hdKey, const uint8_t iv[8]);
// Checks a record, its key decrypted in place: TRUE if the HMAC is right
// and the fields that must be clear are.
bool XlVerifyUserRecord(uint8_t record[XL_USER_RECORD_SIZE], const uint8_t *hdKey, const uint8_t iv[8]);

// A random source for the index's IVs (the console's XNetRandom).
typedef void (*XlRandomFn)(uint8_t *out, size_t length);

// The hard disk's accounts, in index order, into users (room for
// XL_USERS_ON_HARD_DISK of XL_USER_SIZE bytes, keys decrypted); how many.
int XlGetHardDiskUsers(XlSectorStore *store, const uint8_t hdKey[16], uint8_t *users);
// Adds an account (XL_USER_SIZE bytes, key in the clear): the one with the
// same id is replaced, else it goes to the first free slot (or one whose
// record is bad).
int32_t XlAddHardDiskUser(XlSectorStore *store, const uint8_t hdKey[16], const uint8_t *user, XlRandomFn random);
int32_t XlRemoveHardDiskUser(XlSectorStore *store, const uint8_t hdKey[16], const uint8_t *user);
// A memory unit's metadata record (108 bytes) as an account: FALSE if it
// isn't a valid one. where is the port * 2 + slot.
bool XlUserFromMemoryUnitRecord(const uint8_t record[XL_USER_RECORD_SIZE], unsigned where, uint8_t *user);
// The record to write to a memory unit for user (NULL: an empty one).
void XlMemoryUnitRecordFromUser(const uint8_t *user, uint8_t record[XL_USER_RECORD_SIZE]);

// The machine account (sector 1): FALSE if there's none or it's bad.
bool XlLoadMachineAccount(XlSectorStore *store, const uint8_t hdKey[16], uint8_t *user);
bool XlSaveMachineAccount(XlSectorStore *store, const uint8_t hdKey[16], const uint8_t *user);
