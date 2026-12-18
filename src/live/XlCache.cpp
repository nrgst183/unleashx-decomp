// (Not in the original.) The accepted game invite cache: see XlCache.h.
//
// As the retail library keeps its caches (its CLocalCache, read from its
// code), for type 8:
//   - 512-byte sectors, each 500 bytes of data then the first 12 bytes of
//     HMAC-SHA1(the hard disk key, those 500 bytes);
//   - a header of six DWORDs: the most items (1), the recently-used list's
//     size (0), the index data's size (0x120), the key's size (8), the
//     record's size (0: the data is in the index), and a counter the next
//     index entry's timestamp comes from (1 when the cache is made);
//   - then the index: per item a check byte (42: a free entry), a DWORD
//     timestamp, the index data (the key first: the title id and 0).
// So type 8 is one sector. A cache whose size, header or signature is wrong
// is made again empty (CacheOpen does so), and adding an item takes the
// entry with the same key, else a free one, else the oldest (the only one).
//
// The record (CXo::WriteGameInvite): +0x00 the inviter's title id (and 0:
// the key), +0x08 the accepting user's xuid, +0x10 the friend's
// XONLINE_FRIEND (the game checks its title id at +0x40), +0x68 when it was
// accepted, +0x70 the four users signed in (xuid, flags). The game takes
// it if it's under 15 minutes old.
#include "XlCache.h"

#include <string.h>

#include "XlCrypto.h"

#define SECTOR 512
#define SECTOR_DATA 500
#define FREE_ENTRY 42
#define HEADER_SIZE 24
#define ENTRY_OFFSET HEADER_SIZE          // the index's only entry
#define ENTRY_SIZE (1 + 4 + XL_GAME_INVITE_RECORD_SIZE)

static void Put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t Get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void Put64(uint8_t *p, uint64_t v)
{
	Put32(p, (uint32_t)v);
	Put32(p + 4, (uint32_t)(v >> 32));
}

static const uint32_t s_header[5] = {1, 0, XL_GAME_INVITE_RECORD_SIZE, 8, 0};

static void Sign(uint8_t *sector, const uint8_t hdKey[16])
{
	uint8_t mac[20];
	XlHmacSha1(hdKey, 16, sector, SECTOR_DATA, NULL, 0, mac);
	memcpy(sector + SECTOR_DATA, mac, SECTOR - SECTOR_DATA);
}

// A valid type 8 cache for this hard disk key.
static bool Valid(const XlBytes &file, const uint8_t hdKey[16])
{
	if (file.size() != SECTOR)
		return false;
	for (int i = 0; i < 5; i++)
	{
		if (Get32(&file[4 * i]) != s_header[i])
			return false;
	}
	uint8_t mac[20];
	XlHmacSha1(hdKey, 16, &file[0], SECTOR_DATA, NULL, 0, mac);
	return memcmp(mac, &file[SECTOR_DATA], SECTOR - SECTOR_DATA) == 0;
}

XlBytes XlGameInviteRecord(const XlFriend &inviter, uint64_t acceptingXuid, uint64_t acceptTime,
                           const uint64_t logonXuids[4], const uint32_t logonFlags[4])
{
	XlBytes record(XL_GAME_INVITE_RECORD_SIZE, 0);
	Put32(&record[0x00], inviter.titleId);
	Put64(&record[0x08], acceptingXuid);
	memcpy(&record[0x10], &inviter, sizeof(XlFriend));
	Put64(&record[0x68], acceptTime);
	for (int i = 0; i < 4; i++)
	{
		Put64(&record[0x70 + 12 * i], logonXuids[i]);
		Put32(&record[0x78 + 12 * i], logonFlags[i]);
	}
	return record;
}

XlBytes XlGameInviteCacheWrite(const XlBytes &existing, const uint8_t hdKey[16], const XlBytes &record)
{
	XlBytes file;
	if (Valid(existing, hdKey))
		file = existing;
	else
	{
		// Made again: the header, the counter at 1, the entry free.
		file.assign(SECTOR, 0);
		for (int i = 0; i < 5; i++)
			Put32(&file[4 * i], s_header[i]);
		Put32(&file[20], 1);
		file[ENTRY_OFFSET] = FREE_ENTRY;
	}
	// (One item: whatever key it held, this one takes its place.)
	uint32_t counter = Get32(&file[20]);
	file[ENTRY_OFFSET] = 0;   // (the check byte: anything but 42)
	Put32(&file[ENTRY_OFFSET + 1], counter);
	memset(&file[ENTRY_OFFSET + 5], 0, XL_GAME_INVITE_RECORD_SIZE);
	memcpy(&file[ENTRY_OFFSET + 5], &record[0],
	       record.size() < XL_GAME_INVITE_RECORD_SIZE ? record.size() : XL_GAME_INVITE_RECORD_SIZE);
	Put32(&file[20], counter + 1);
	Sign(&file[0], hdKey);
	return file;
}

bool XlGameInviteCacheRead(const XlBytes &file, const uint8_t hdKey[16], uint32_t titleId, XlBytes *record)
{
	if (!Valid(file, hdKey) || file[ENTRY_OFFSET] == FREE_ENTRY)
		return false;
	const uint8_t *data = &file[ENTRY_OFFSET + 5];
	if (Get32(data) != titleId || Get32(data + 4) != 0 || Get32(data + 0x40) != titleId)
		return false;
	record->assign(data, data + XL_GAME_INVITE_RECORD_SIZE);
	return true;
}
