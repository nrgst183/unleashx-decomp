// (Not in the original.) The retail account store: see XlAccounts.h.
//
// As the 5849 library does it:
//   - a config sector: +0x000 tag 0x79132568, +0x004 and +0x008 versions
//     (written 1, must be nonzero), +0x00C the data (492 bytes), +0x1F8 a
//     checksum, +0x1FC 0xAA550000. The checksum is the ones' complement of
//     the sector's dwords (checksum taken as 0) added into 64 bits, then the
//     two halves added with the carry;
//   - signing a record (SignOnlineUserStruct): the HMAC-SHA1 of its first
//     100 bytes, key in the clear, keyed with the hard disk key (a memory
//     unit's: the fixed HMAC key), the first 8 bytes at +0x64; then the
//     key (+0x50, 16 bytes) encrypted with triple DES in CBC mode, IV the
//     index entry's (fixed for the machine account and a memory unit's).
//     The triple DES key is 4 bytes of HMAC(key 1, base) then 20 of
//     HMAC(key 2, base), base being the hard disk key (or the fixed one),
//     with DES parity;
//   - checking one (VerifyOnlineUserSignature): the key decrypted, the HMAC
//     compared, and the xuid flags (+0x08), the options' top nibble and the
//     last bytes of the gamertag (+0x1B), domain (+0x37) and realm (+0x4F)
//     must be zero;
//   - read back (CopyAndAdjustUser): the record, xuid flags and the result
//     (+0x6C) zeroed, and for a memory unit's the options' top nibble set
//     to say where it is.
#include "XlAccounts.h"

#include <string.h>

#include "XlCrypto.h"

static const uint32_t kSectorTag = 0x79132568;
static const uint32_t kSectorTrailer = 0xAA550000;

// The triple DES key's two HMAC keys.
static const uint8_t kKeyHmac1[16] = {0x2B, 0xB8, 0xD9, 0xEF, 0xD2, 0x04, 0x6D, 0x9D,
                                      0x1F, 0x39, 0xB1, 0x5B, 0x46, 0x58, 0x01, 0xD7};
static const uint8_t kKeyHmac2[16] = {0x1E, 0x05, 0xD7, 0x3A, 0xA4, 0x20, 0x6A, 0x7B,
                                      0xA0, 0x5B, 0xCD, 0xDF, 0xAD, 0x26, 0xD3, 0xDE};
// A memory unit's: the base of its triple DES key, and its HMAC key.
static const uint8_t kMemoryUnitKey[16] = {0xA7, 0x14, 0x21, 0x3D, 0x94, 0x46, 0x1E, 0x05,
                                           0x97, 0x6D, 0xE8, 0x35, 0x21, 0x2A, 0xE5, 0x7C};
static const uint8_t kMemoryUnitHmacKey[16] = {0x62, 0xBD, 0x92, 0xB6, 0x4F, 0x45, 0x84, 0x70,
                                               0xD3, 0xFF, 0x4F, 0x22, 0x3C, 0x6E, 0xE7, 0xEA};
const uint8_t g_xlFixedIv[8] = {0x7B, 0x35, 0xA8, 0xB7, 0x27, 0xED, 0x43, 0x7A};

static uint32_t Get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void Put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t SectorChecksum(const uint8_t raw[XL_SECTOR_SIZE])
{
	uint64_t sum = 0;
	for (int i = 0; i < XL_SECTOR_SIZE; i += 4)
		sum += Get32(raw + i);
	uint32_t low = (uint32_t)sum;
	uint32_t high = (uint32_t)(sum >> 32);
	uint32_t folded = low + high;
	if (folded < low)
		folded++;
	return ~folded;
}

bool XlConfigSectorDecode(const uint8_t raw[XL_SECTOR_SIZE], uint8_t data[XL_SECTOR_DATA])
{
	if (Get32(raw) != kSectorTag || Get32(raw + 4) == 0 || Get32(raw + 8) == 0 ||
	    Get32(raw + 0x1FC) != kSectorTrailer)
		return false;
	uint8_t copy[XL_SECTOR_SIZE];
	memcpy(copy, raw, sizeof(copy));
	Put32(copy + 0x1F8, 0);
	if (SectorChecksum(copy) != Get32(raw + 0x1F8))
		return false;
	memcpy(data, raw + 12, XL_SECTOR_DATA);
	return true;
}

void XlConfigSectorEncode(const uint8_t data[XL_SECTOR_DATA], uint8_t raw[XL_SECTOR_SIZE])
{
	Put32(raw, kSectorTag);
	Put32(raw + 4, 1);
	Put32(raw + 8, 1);
	memcpy(raw + 12, data, XL_SECTOR_DATA);
	Put32(raw + 0x1F8, 0);
	Put32(raw + 0x1FC, kSectorTrailer);
	Put32(raw + 0x1F8, SectorChecksum(raw));
}

bool XlLoadConfigSector(XlSectorStore *store, unsigned sector, uint8_t data[XL_SECTOR_DATA])
{
	uint8_t raw[XL_SECTOR_SIZE];
	if (store->ReadSector(sector, raw) && XlConfigSectorDecode(raw, data))
		return true;
	memset(data, 0, XL_SECTOR_DATA);
	return false;
}

bool XlSaveConfigSector(XlSectorStore *store, unsigned sector, const uint8_t data[XL_SECTOR_DATA])
{
	uint8_t raw[XL_SECTOR_SIZE];
	XlConfigSectorEncode(data, raw);
	return store->WriteSector(sector, raw);
}

// The record's HMAC key and the base of its triple DES key.
static void RecordKeys(const uint8_t *hdKey, const uint8_t **hmacKey, XlDesKey *des)
{
	const uint8_t *base = hdKey != NULL ? hdKey : kMemoryUnitKey;
	*hmacKey = hdKey != NULL ? hdKey : kMemoryUnitHmacKey;
	uint8_t key[24];
	uint8_t digest[20];
	XlHmacSha1(kKeyHmac1, 16, base, 16, NULL, 0, digest);
	memcpy(key, digest, 4);
	XlHmacSha1(kKeyHmac2, 16, base, 16, NULL, 0, digest);
	memcpy(key + 4, digest, 20);
	XlDesKeyParity(key, sizeof(key));
	XlDesSetKey(des, key, 1);
}

void XlSignUserRecord(uint8_t record[XL_USER_RECORD_SIZE], const uint8_t *hdKey, const uint8_t iv[8])
{
	const uint8_t *hmacKey;
	XlDesKey des;
	RecordKeys(hdKey, &hmacKey, &des);
	uint8_t digest[20];
	XlHmacSha1(hmacKey, 16, record, 100, NULL, 0, digest);
	uint8_t feedback[8];
	memcpy(feedback, hdKey != NULL ? iv : g_xlFixedIv, 8);
	XlDesCbc(&des, 1, record + XL_USER_KEY, 16, feedback);
	memcpy(record + XL_USER_SIGNATURE, digest, 8);
}

bool XlVerifyUserRecord(uint8_t record[XL_USER_RECORD_SIZE], const uint8_t *hdKey, const uint8_t iv[8])
{
	const uint8_t *hmacKey;
	XlDesKey des;
	RecordKeys(hdKey, &hmacKey, &des);
	uint8_t feedback[8];
	memcpy(feedback, hdKey != NULL ? iv : g_xlFixedIv, 8);
	XlDesCbc(&des, 0, record + XL_USER_KEY, 16, feedback);
	uint8_t digest[20];
	XlHmacSha1(hmacKey, 16, record, 100, NULL, 0, digest);
	return memcmp(record + XL_USER_SIGNATURE, digest, 8) == 0 && (record[XL_USER_OPTIONS + 3] & 0xF0) == 0 &&
	       Get32(record + XL_USER_XUID_FLAGS) == 0 && record[XL_USER_GAMERTAG + 15] == 0 &&
	       record[XL_USER_DOMAIN + 19] == 0 && record[XL_USER_REALM + 23] == 0;
}

// A record read back as an account (CopyAndAdjustUser).
static void UserFromRecord(const uint8_t *record, uint32_t where, uint8_t *user)
{
	memset(user, 0, XL_USER_SIZE);
	memcpy(user, record, XL_USER_RECORD_SIZE);
	Put32(user + XL_USER_XUID_FLAGS, 0);
	Put32(user + XL_USER_OPTIONS, Get32(user + XL_USER_OPTIONS) | where);
}

// The index (sector 3): 8 x {DWORD used, BYTE iv[8]}.
static uint8_t *IndexEntry(uint8_t *index, int slot)
{
	return index + slot * 12;
}

int XlGetHardDiskUsers(XlSectorStore *store, const uint8_t hdKey[16], uint8_t *users)
{
	memset(users, 0, XL_USERS_ON_HARD_DISK * XL_USER_SIZE);
	uint8_t index[XL_SECTOR_DATA];
	XlLoadConfigSector(store, XL_SECTOR_INDEX, index);
	int count = 0;
	for (int slot = 0; slot < XL_USERS_ON_HARD_DISK; slot++)
	{
		uint8_t *entry = IndexEntry(index, slot);
		if (Get32(entry) == 0)
			continue;
		uint8_t record[XL_SECTOR_DATA];
		XlLoadConfigSector(store, XL_SECTOR_FIRST_USER + slot, record);
		if (XlVerifyUserRecord(record, hdKey, entry + 4))
			UserFromRecord(record, 0, users + XL_USER_SIZE * count++);
	}
	return count;
}

int32_t XlAddHardDiskUser(XlSectorStore *store, const uint8_t hdKey[16], const uint8_t *user, XlRandomFn random)
{
	uint8_t index[XL_SECTOR_DATA];
	XlLoadConfigSector(store, XL_SECTOR_INDEX, index);
	// The slot: the account's own if it's there, else the first one free
	// (or holding a bad record).
	int chosen = -1;
	uint8_t sector[XL_SECTOR_DATA];
	memset(sector, 0, sizeof(sector));
	for (int slot = 0; slot < XL_USERS_ON_HARD_DISK; slot++)
	{
		uint8_t *entry = IndexEntry(index, slot);
		if (Get32(entry) == 0)
		{
			if (chosen == -1)
				chosen = slot;
			continue;
		}
		uint8_t record[XL_SECTOR_DATA];
		XlLoadConfigSector(store, XL_SECTOR_FIRST_USER + slot, record);
		if (!XlVerifyUserRecord(record, hdKey, entry + 4))
		{
			if (chosen == -1)
				chosen = slot;
			continue;
		}
		if (memcmp(record, user, 8) == 0)
		{
			// (The rest of its sector is kept, as the library does.)
			chosen = slot;
			memcpy(sector, record, sizeof(sector));
			break;
		}
	}
	if (chosen == -1)
		return XL_E_OUTOFMEMORY;
	memcpy(sector, user, XL_USER_RECORD_SIZE);
	sector[XL_USER_OPTIONS + 3] &= 0x0F;
	Put32(sector + XL_USER_XUID_FLAGS, 0);
	uint8_t *entry = IndexEntry(index, chosen);
	random(entry + 4, 8);
	XlSignUserRecord(sector, hdKey, entry + 4);
	if (!XlSaveConfigSector(store, XL_SECTOR_FIRST_USER + chosen, sector))
		return XL_E_FAIL;
	Put32(entry, 1);
	if (!XlSaveConfigSector(store, XL_SECTOR_INDEX, index))
		return XL_E_FAIL;
	return XL_S_OK;
}

int32_t XlRemoveHardDiskUser(XlSectorStore *store, const uint8_t hdKey[16], const uint8_t *user)
{
	uint8_t index[XL_SECTOR_DATA];
	XlLoadConfigSector(store, XL_SECTOR_INDEX, index);
	for (int slot = 0; slot < XL_USERS_ON_HARD_DISK; slot++)
	{
		uint8_t *entry = IndexEntry(index, slot);
		if (Get32(entry) == 0)
			continue;
		uint8_t record[XL_SECTOR_DATA];
		if (!XlLoadConfigSector(store, XL_SECTOR_FIRST_USER + slot, record) || memcmp(record, user, 8) != 0 ||
		    !XlVerifyUserRecord(record, hdKey, entry + 4))
			continue;
		// Only the index entry is cleared; the record stays in its sector.
		memset(entry, 0, 12);
		return XlSaveConfigSector(store, XL_SECTOR_INDEX, index) ? XL_S_OK : XL_E_FAIL;
	}
	return XL_E_NOT_FOUND;
}

bool XlUserFromMemoryUnitRecord(const uint8_t record[XL_USER_RECORD_SIZE], unsigned where, uint8_t *user)
{
	uint8_t copy[XL_USER_RECORD_SIZE];
	memcpy(copy, record, sizeof(copy));
	if (!XlVerifyUserRecord(copy, NULL, NULL))
		return false;
	UserFromRecord(copy, (8u | (where & 7)) << 28, user);
	return true;
}

void XlMemoryUnitRecordFromUser(const uint8_t *user, uint8_t record[XL_USER_RECORD_SIZE])
{
	memset(record, 0, XL_USER_RECORD_SIZE);
	if (user == NULL)
		return;
	memcpy(record, user, XL_USER_RECORD_SIZE);
	record[XL_USER_OPTIONS + 3] &= 0x0F;
	Put32(record + XL_USER_XUID_FLAGS, 0);
	// (A record without an id is written as it is, unsigned.)
	static const uint8_t none[8] = {0};
	if (memcmp(record, none, 8) != 0)
		XlSignUserRecord(record, NULL, NULL);
}

bool XlLoadMachineAccount(XlSectorStore *store, const uint8_t hdKey[16], uint8_t *user)
{
	memset(user, 0, XL_USER_SIZE);
	uint8_t data[XL_SECTOR_DATA];
	if (!XlLoadConfigSector(store, XL_SECTOR_MACHINE, data))
		return false;
	memcpy(user, data, XL_USER_SIZE);
	if (!XlVerifyUserRecord(user, hdKey, g_xlFixedIv))
	{
		memset(user, 0, XL_USER_RECORD_SIZE);
		return false;
	}
	return true;
}

bool XlSaveMachineAccount(XlSectorStore *store, const uint8_t hdKey[16], const uint8_t *user)
{
	uint8_t data[XL_SECTOR_DATA];
	XlLoadConfigSector(store, XL_SECTOR_MACHINE, data);
	memcpy(data, user, XL_USER_SIZE);
	XlSignUserRecord(data, hdKey, g_xlFixedIv);
	return XlSaveConfigSector(store, XL_SECTOR_MACHINE, data);
}
