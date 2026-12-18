// (Not in the original.) Xbox Live's presence and friends, as the retail
// (5849) library speaks them (its presence.cpp, presmsg.cpp and ip.cpp,
// read from their code): messages posted to the presence service (service
// 1, /xpnfront/xpresence.srf and /xpnfront/xnotification.srf) through the
// security gateway, and the presence state each user sends in the
// gateway's pulses. Pure builders and parsers; XlFriends (XlClient.h)
// drives them. See XlPresence.cpp.
#pragma once

#include "XlTypes.h"

#include <string>
#include <vector>

#include "XlDer.h"

#define XL_SERVICE_PRESENCE 1
#define XL_PRESENCE_URL "/xpnfront/xpresence.srf"
#define XL_NOTIFICATION_URL "/xpnfront/xnotification.srf"

// Message types.
#define XL_P_ADD 0x3EC              // ask someone to be a friend (by xuid)
#define XL_P_DELETE 0x3ED           // remove a friend (or decline an invite)
#define XL_P_ACCEPT 0x3EE           // accept a friend request
#define XL_P_REJECT 0x3EF           // decline it (or block)
#define XL_P_INVITE_ANSWER 0x3F4    // answer a game invite
#define XL_P_ALIVE 0x401            // a user signs in to presence
#define XL_P_ADD_BY_NAME 0x416      // ask someone to be a friend (by gamertag)
#define XL_Q_DEQUEUE 8              // read a notification queue

// A friend, as the XDK's XONLINE_FRIEND (86 bytes, packed; the dash's
// SLiveFriend).
#pragma pack(push, 1)
struct XlFriend
{
	uint64_t xuid;           // +0x00
	uint32_t xuidFlags;      // +0x08
	char gamertag[16];       // +0x0C
	uint32_t state;          // +0x1C XL_FRIEND_*
	uint64_t inviteTime;     // +0x20 (FILETIME)
	uint8_t session[8];      // +0x28
	uint32_t titleId;        // +0x30
	uint8_t stateDataSize;   // +0x34
	uint8_t stateData[32];   // +0x35
	uint8_t reserved;        // +0x55
};
#pragma pack(pop)
typedef char XlFriendSizeCheck[sizeof(XlFriend) == 86 ? 1 : -1];

#define XL_FRIEND_ONLINE 0x00000001
#define XL_FRIEND_PLAYING 0x00000002
#define XL_FRIEND_JOINABLE 0x00000010
#define XL_FRIEND_SENT_INVITE 0x04000000
#define XL_FRIEND_RECEIVED_INVITE 0x08000000
#define XL_FRIEND_INVITE_ACCEPTED 0x10000000
#define XL_FRIEND_INVITE_REJECTED 0x20000000
#define XL_FRIEND_SENT_REQUEST 0x40000000
#define XL_FRIEND_RECEIVED_REQUEST 0x80000000

// The 20 bytes every message carries after its sequence number: the
// gateway's own (the first 20 of the key exchange's settings block).
struct XlPresenceContext
{
	uint8_t gatewayAddress[20];
	uint32_t sequence;       // counts up from 1
};

// A message's 32-byte header and its body (the rest).
XlBytes XlPresenceMessage(XlPresenceContext *context, uint32_t type, const XlBytes &body);

// A user's alive message (signing in to presence). sessionKey: 24 random
// bytes for the console's session (made once). xnaddr: 36 bytes.
XlBytes XlBuildAlive(XlPresenceContext *context, uint64_t xuid, const std::string &gamertag, const uint8_t xnaddr[36],
                     const uint8_t sessionKey[24], uint32_t friendListVersion, uint32_t muteListVersion,
                     uint32_t titleId, uint32_t *sequence);
// Its reply (one block per user): the result and, if the version changed,
// the friend list. FALSE if it isn't one.
struct XlAliveReply
{
	uint32_t sequence;       // the alive's
	int32_t result;
	uint32_t friendListVersion;
	bool friendListSent;
	std::vector<XlFriend> friends;
	uint32_t muteListVersion;
	std::vector<uint64_t> muted;
};
bool XlParseAliveReply(const uint8_t *data, size_t length, std::vector<XlAliveReply> *replies);

// Reading a notification queue (0 and 1 the friend list, 2 friends'
// presence, 3 game invites, 4 invite answers).
XlBytes XlBuildDequeue(XlPresenceContext *context, uint64_t xuid, uint16_t queue);
// Its reply, applied to a friend list. FALSE if it isn't one; result: the
// server's.
bool XlApplyQueueReply(const uint8_t *data, size_t length, std::vector<XlFriend> *friends, int32_t *result,
                       uint16_t *queue);

// The friend operations.
XlBytes XlBuildFriendMessage(XlPresenceContext *context, uint32_t type, uint64_t xuid, uint64_t friendXuid);
XlBytes XlBuildReject(XlPresenceContext *context, uint64_t xuid, uint64_t friendXuid, bool block);
XlBytes XlBuildAddByName(XlPresenceContext *context, uint64_t xuid, const std::string &gamertag);
XlBytes XlBuildInviteAnswer(XlPresenceContext *context, uint64_t xuid, uint64_t friendXuid,
                            const uint8_t session[8], bool accept);

// A gateway pulse (message 0x5302): the sequence number of the last
// presence values the gateway sent, then each user's state that changed:
// flags (1 the state, 2 the session, 4 the title data), the xuid, then
// those.
struct XlPresenceState
{
	uint64_t xuid;
	uint32_t state;
	uint8_t session[8];
	std::vector<uint8_t> titleData;
	uint8_t changed;         // the flags
};
XlBytes XlBuildPulse(uint32_t lastValuesSequence, const std::vector<XlPresenceState> &users);
