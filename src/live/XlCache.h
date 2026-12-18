// (Not in the original.) The retail Xbox Live library's local caches
// (E:\CACHE\LocalCacheNN.bin, NN the cache type), as far as the accepted
// game invite needs them: cache type 8, where accepting an invite leaves
// it for the game (its XOnlineFriendsGetAcceptedGameInvite reads it when
// it starts, then deletes it). Pure builders and readers. See XlCache.cpp.
#pragma once

#include "XlTypes.h"

#include "XlDer.h"
#include "XlPresence.h"

#define XL_CACHE_GAME_INVITE 8
#define XL_CACHE_GAME_INVITE_FILE "E:\\CACHE\\LocalCache08.bin"
#define XL_GAME_INVITE_RECORD_SIZE 0x120

// The accepted invite's record: the friend (as their friend list entry),
// the accepting user, when (FILETIME, UTC), and the users signed in (up to
// four; their xuids and flags).
XlBytes XlGameInviteRecord(const XlFriend &inviter, uint64_t acceptingXuid, uint64_t acceptTime,
                           const uint64_t logonXuids[4], const uint32_t logonFlags[4]);

// The cache file with the record put in (existing: the file as it is, or
// empty; one that isn't a valid type 8 cache for this Xbox is started
// again, as the library does). hdKey: the Xbox's hard disk key (the
// sectors are signed with it). 512 bytes.
XlBytes XlGameInviteCacheWrite(const XlBytes &existing, const uint8_t hdKey[16], const XlBytes &record);

// As the game reads it: the record for that title id, if the file is valid
// and has one (the 15-minute limit isn't checked here).
bool XlGameInviteCacheRead(const XlBytes &file, const uint8_t hdKey[16], uint32_t titleId, XlBytes *record);
