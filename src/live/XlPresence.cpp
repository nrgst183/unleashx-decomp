// (Not in the original.) Presence and friends: see XlPresence.h.
//
// As the retail library has them:
//   - every message: type, length (less the 32-byte header), sequence
//     number (counting from 1), the gateway's 20 bytes, then its body
//     (CXo::PresenceCreateMsg);
//   - alive (CXo::AliveContinue): xuid, the gamertag's length (with its
//     0), the console's XNADDR, its session id and key (random, 24
//     bytes), the friend and mute lists' versions, the title id at +118,
//     the gamertag at +152. Its reply, per user: the result (+32), the
//     friend list's version (+36) and count (+40), the mute list's version
//     (+42) and count (+46), then the friends (xuid, the name's length, a
//     status: 0 a friend, 1 asked by us, 2 asking us; then the name) and the
//     muted xuids (CXo::ResetFriendlist);
//   - a queue read (CXo::NotificationSendDequeue): xuid, the queue, 0, 20,
//     2048. Its reply (CXo::ProcessNotifications): xuid (+32), queue (+40),
//     result (+42), the message count (+52), the presence values (a count
//     at +58, then DWORDs), then the messages: a DWORD and a size, then
//     the message. Queues 0 and 1: a sequence number, the friend's xuid,
//     the operation (1 asked by us, 2 asking us, 3 a friend, 4 and 5
//     gone), a result, the name. Queue 2: xuid, title id, state, session,
//     two data blocks' lengths (at most 24 and 8), the data. Queue 3 (a
//     game invite): xuid, session, title id, time. Queue 4 (an invite's
//     answer): xuid, ..., at +24 whether it was accepted;
//   - the friend operations: the user's xuid, the friend's (+ a 0 WORD for
//     a request, a DWORD "block" for a rejection, the session and a WORD
//     for an invite's answer); by gamertag (CXo::XOnlineFriendsRequestByNameEx):
//     the user, 0, the message's flags (0), its blob's size (0), the
//     gamertag (16 bytes).
#include "XlPresence.h"

#include <string.h>

static void Put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void Put32(uint8_t *p, uint32_t v)
{
	Put16(p, v);
	Put16(p + 2, v >> 16);
}

static void Put64(uint8_t *p, uint64_t v)
{
	Put32(p, (uint32_t)v);
	Put32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t Get16(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t Get32(const uint8_t *p)
{
	return Get16(p) | (Get16(p + 2) << 16);
}

static uint64_t Get64(const uint8_t *p)
{
	return (uint64_t)Get32(p) | ((uint64_t)Get32(p + 4) << 32);
}

XlBytes XlPresenceMessage(XlPresenceContext *context, uint32_t type, const XlBytes &body)
{
	XlBytes out(32 + body.size(), 0);
	Put32(&out[0], type);
	Put32(&out[4], (uint32_t)body.size());
	Put32(&out[8], context->sequence++);
	memcpy(&out[12], context->gatewayAddress, 20);
	if (!body.empty())
		memcpy(&out[32], &body[0], body.size());
	return out;
}

XlBytes XlBuildAlive(XlPresenceContext *context, uint64_t xuid, const std::string &gamertag, const uint8_t xnaddr[36],
                     const uint8_t sessionKey[24], uint32_t friendListVersion, uint32_t muteListVersion,
                     uint32_t titleId, uint32_t *sequence)
{
	size_t nameLength = gamertag.size() + 1;
	XlBytes body(120 + nameLength, 0);
	uint8_t *b = &body[0] - 32;   // (offsets as the whole message's)
	Put64(b + 32, xuid);
	Put16(b + 40, (uint32_t)nameLength);
	memcpy(b + 42, xnaddr, 36);
	memcpy(b + 78, sessionKey, 24);
	Put32(b + 102, friendListVersion);
	Put32(b + 106, muteListVersion);
	Put32(b + 118, titleId);
	memcpy(b + 152, gamertag.c_str(), nameLength);
	*sequence = context->sequence;
	return XlPresenceMessage(context, XL_P_ALIVE, body);
}

bool XlParseAliveReply(const uint8_t *data, size_t length, std::vector<XlAliveReply> *replies)
{
	replies->clear();
	size_t at = 0;
	while (at < length)
	{
		if (length - at < 48)
			return false;
		const uint8_t *m = data + at;
		size_t size = 32 + (size_t)Get32(m + 4);
		if (size < 48 || size > length - at)
			return false;
		XlAliveReply reply;
		reply.sequence = Get32(m + 8);
		reply.result = (int32_t)Get32(m + 32);
		reply.friendListVersion = Get32(m + 36);
		uint32_t friendCount = Get16(m + 40);
		reply.muteListVersion = Get32(m + 42);
		uint32_t muteCount = Get16(m + 46);
		reply.friendListSent = false;
		const uint8_t *p = m + 48;
		const uint8_t *end = m + size;
		if (friendCount > 100)
			return false;
		for (uint32_t i = 0; i < friendCount; i++)
		{
			if (end - p < 11)
				return false;
			uint32_t nameLength = Get16(p + 8);
			uint8_t status = p[10];
			if (nameLength > 16 || (size_t)(end - p) < 11 + nameLength || status > 2)
				return false;
			XlFriend f;
			memset(&f, 0, sizeof(f));
			f.xuid = Get64(p);
			memcpy(f.gamertag, p + 11, nameLength);
			f.gamertag[15] = 0;
			f.state = status == 1 ? XL_FRIEND_SENT_REQUEST : status == 2 ? XL_FRIEND_RECEIVED_REQUEST : 0;
			reply.friends.push_back(f);
			p += 11 + nameLength;
		}
		reply.friendListSent = true;
		for (uint32_t i = 0; i < muteCount && end - p >= 8; i++, p += 8)
			reply.muted.push_back(Get64(p));
		replies->push_back(reply);
		at += size;
	}
	return !replies->empty();
}

XlBytes XlBuildDequeue(XlPresenceContext *context, uint64_t xuid, uint16_t queue)
{
	XlBytes body(20, 0);
	uint8_t *b = &body[0] - 32;
	Put64(b + 32, xuid);
	Put16(b + 40, queue);
	Put32(b + 42, 0);
	Put16(b + 46, 20);
	Put32(b + 48, 2048);
	return XlPresenceMessage(context, XL_Q_DEQUEUE, body);
}

static XlFriend *FindFriend(std::vector<XlFriend> *friends, uint64_t xuid)
{
	for (size_t i = 0; i < friends->size(); i++)
	{
		if ((*friends)[i].xuid == xuid)
			return &(*friends)[i];
	}
	return NULL;
}

// Adds a friend (or updates one): the request flags replaced, the presence
// kept (CXo::AddFriend).
static void AddFriend(std::vector<XlFriend> *friends, uint64_t xuid, const uint8_t *name, size_t nameLength,
                      uint32_t flags)
{
	XlFriend *f = FindFriend(friends, xuid);
	if (f == NULL)
	{
		if (friends->size() >= 100)
			return;
		XlFriend added;
		memset(&added, 0, sizeof(added));
		added.xuid = xuid;
		friends->push_back(added);
		f = &friends->back();
	}
	f->state = flags | (f->state & 0x3FFFFFFF);
	if (name != NULL && nameLength > 0)
	{
		memset(f->gamertag, 0, sizeof(f->gamertag));
		memcpy(f->gamertag, name, nameLength > 15 ? 15 : nameLength);
	}
}

static void RemoveFriend(std::vector<XlFriend> *friends, uint64_t xuid)
{
	for (size_t i = 0; i < friends->size(); i++)
	{
		if ((*friends)[i].xuid == xuid)
		{
			friends->erase(friends->begin() + i);
			return;
		}
	}
}

bool XlApplyQueueReply(const uint8_t *data, size_t length, std::vector<XlFriend> *friends, int32_t *result,
                       uint16_t *queue)
{
	if (length < 62 || Get32(data + 4) + 32 != length)
		return false;
	*result = (int32_t)Get32(data + 42);
	*queue = (uint16_t)Get16(data + 40);
	if (*result < 0)
		return true;
	uint32_t values = Get32(data + 58);
	if (values > (length - 62) / 4)
		return false;
	const uint8_t *p = data + 62 + 4 * values;
	const uint8_t *end = data + length;
	uint32_t count = Get16(data + 52);
	for (uint32_t i = 0; i < count; i++)
	{
		if (end - p < 6)
			return false;
		size_t size = Get16(p + 4);
		p += 6;
		if ((size_t)(end - p) < size)
			return false;
		const uint8_t *m = p;
		p += size;
		if (*queue <= 1)
		{
			if (size < 20 || 20 + Get16(m + 18) > size)
				return false;
			uint64_t xuid = Get64(m + 4);
			uint32_t operation = Get16(m + 12);
			int32_t status = (int32_t)Get32(m + 14);
			size_t nameLength = Get16(m + 18);
			if (status < 0 || operation == 0)
				continue;
			if (operation == 1)
				AddFriend(friends, xuid, m + 20, nameLength, XL_FRIEND_SENT_REQUEST);
			else if (operation == 2)
				AddFriend(friends, xuid, m + 20, nameLength, XL_FRIEND_RECEIVED_REQUEST);
			else if (operation == 3)
				AddFriend(friends, xuid, m + 20, nameLength, 0);
			else if (operation == 4 || operation == 5)
				RemoveFriend(friends, xuid);
		}
		else if (*queue == 2)
		{
			if (size < 28)
				return false;
			uint32_t lengthA = Get16(m + 24), lengthB = Get16(m + 26);
			if (28 + lengthA + lengthB > size)
				return false;
			XlFriend *f = FindFriend(friends, Get64(m));
			if (f == NULL || lengthA > 24 || lengthB > 8)
				continue;
			f->titleId = Get32(m + 8);
			f->state = Get32(m + 12) | (f->state & 0xFC000000);
			memcpy(f->session, m + 16, 8);
			memset(f->stateData, 0, sizeof(f->stateData));
			memcpy(f->stateData, m + 28 + lengthA, lengthB);
			memcpy(f->stateData + lengthB, m + 28, lengthA);
			f->stateDataSize = (uint8_t)(lengthA + lengthB);
		}
		else if (*queue == 3)
		{
			if (size < 28)
				return false;
			XlFriend *f = FindFriend(friends, Get64(m));
			if (f == NULL)
				continue;
			memcpy(f->session, m + 8, 8);
			f->titleId = Get32(m + 16);
			f->inviteTime = Get64(m + 20);
			f->state |= XL_FRIEND_RECEIVED_INVITE;
		}
		else if (*queue == 4)
		{
			if (size < 26)
				return false;
			XlFriend *f = FindFriend(friends, Get64(m));
			if (f != NULL)
				f->state |= Get16(m + 24) ? XL_FRIEND_INVITE_ACCEPTED : XL_FRIEND_INVITE_REJECTED;
		}
	}
	return p == end;
}

XlBytes XlBuildFriendMessage(XlPresenceContext *context, uint32_t type, uint64_t xuid, uint64_t friendXuid)
{
	XlBytes body(type == XL_P_ADD ? 18 : 16, 0);
	Put64(&body[0], xuid);
	Put64(&body[8], friendXuid);
	return XlPresenceMessage(context, type, body);
}

XlBytes XlBuildReject(XlPresenceContext *context, uint64_t xuid, uint64_t friendXuid, bool block)
{
	XlBytes body(20, 0);
	Put64(&body[0], xuid);
	Put64(&body[8], friendXuid);
	Put32(&body[16], block ? 1 : 0);
	return XlPresenceMessage(context, XL_P_REJECT, body);
}

XlBytes XlBuildAddByName(XlPresenceContext *context, uint64_t xuid, const std::string &gamertag)
{
	XlBytes body(38, 0);
	Put64(&body[0], xuid);
	memcpy(&body[22], gamertag.c_str(), gamertag.size() > 15 ? 15 : gamertag.size());
	return XlPresenceMessage(context, XL_P_ADD_BY_NAME, body);
}

XlBytes XlBuildInviteAnswer(XlPresenceContext *context, uint64_t xuid, uint64_t friendXuid,
                            const uint8_t session[8], bool accept)
{
	XlBytes body(26, 0);
	Put64(&body[0], xuid);
	Put64(&body[8], friendXuid);
	memcpy(&body[16], session, 8);
	Put16(&body[24], accept ? 1 : 0);
	return XlPresenceMessage(context, XL_P_INVITE_ANSWER, body);
}

XlBytes XlBuildPulse(uint32_t lastValuesSequence, const std::vector<XlPresenceState> &users)
{
	XlBytes out(4);
	Put32(&out[0], lastValuesSequence);
	for (size_t i = 0; i < users.size(); i++)
	{
		const XlPresenceState &u = users[i];
		if (u.changed == 0)
			continue;
		uint8_t head[9];
		head[0] = u.changed;
		Put64(head + 1, u.xuid);
		out.insert(out.end(), head, head + 9);
		if (u.changed & 1)
		{
			uint8_t state[4];
			Put32(state, u.state);
			out.insert(out.end(), state, state + 4);
		}
		if (u.changed & 2)
			out.insert(out.end(), u.session, u.session + 8);
		if (u.changed & 4)
		{
			out.push_back((uint8_t)u.titleData.size());
			out.insert(out.end(), u.titleData.begin(), u.titleData.end());
		}
	}
	return out;
}
