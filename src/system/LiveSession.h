// (Not in the original.) Signing in to Xbox Live inside the dash, as the MS
// dashboard's Live Today does (its CLiveAccounts): an account is signed in
// and stays signed in while the dash runs; the friends list is kept
// current, with who's online, game invites and friend requests, which can
// be answered here; and the message of the day is fetched. It's the dash's
// own Xbox Live client (src/live), which speaks the retail protocol. Only
// the RXDK build has a network for it; elsewhere signing in fails. See
// LiveSession.cpp and docs/XBOX_LIVE.md.
#pragma once

#include <string>
#include <vector>

#include "../common/Platform.h"
#include "LiveAccounts.h"

class XlClient;

// A friend (the XDK's XONLINE_FRIEND, 86 bytes, packed).
#pragma pack(push, 1)
struct SLiveFriend
{
	ULONGLONG xuid;          // +0x00
	DWORD xuidFlags;         // +0x08
	char gamertag[16];       // +0x0C
	DWORD state;             // +0x1C LIVE_FRIEND_*
	FILETIME inviteTime;     // +0x20
	BYTE session[8];         // +0x28
	DWORD titleId;           // +0x30 the game they're playing
	BYTE stateDataSize;      // +0x34
	BYTE stateData[32];      // +0x35
	BYTE reserved;           // +0x55
};
#pragma pack(pop)

#define LIVE_FRIEND_ONLINE 0x00000001
#define LIVE_FRIEND_PLAYING 0x00000002
#define LIVE_FRIEND_VOICE 0x00000008
#define LIVE_FRIEND_JOINABLE 0x00000010
#define LIVE_FRIEND_SENT_INVITE 0x04000000
#define LIVE_FRIEND_RECEIVED_INVITE 0x08000000
#define LIVE_FRIEND_INVITE_ACCEPTED 0x10000000
#define LIVE_FRIEND_INVITE_REJECTED 0x20000000
#define LIVE_FRIEND_SENT_REQUEST 0x40000000
#define LIVE_FRIEND_RECEIVED_REQUEST 0x80000000

#define LIVE_MAX_FRIENDS 100

// The MS dashboard's Live sounds (C:\XODash\Audio\LiveNowAudio), for the
// notices.
#define LIVE_SOUND_NONE 0
#define LIVE_SOUND_INVITE 1
#define LIVE_SOUND_REQUEST 2
#define LIVE_SOUND_ONLINE 3
#define LIVE_SOUND_OFFLINE 4

// Answers to a friend request (XONLINE_REQUEST_*) and a game invite
// (XONLINE_GAMEINVITE_*).
#define LIVE_REQUEST_NO 0
#define LIVE_REQUEST_YES 1
#define LIVE_REQUEST_BLOCK 2
#define LIVE_INVITE_NO 0
#define LIVE_INVITE_YES 1
#define LIVE_INVITE_REMOVE 2

// The account's passcode (four presses) as the Xbox keeps it: up, down,
// left, right, X, Y, the left and right triggers are 1-6, 9 and 10.
#define LIVE_PASSCODE_UP 1
#define LIVE_PASSCODE_DOWN 2
#define LIVE_PASSCODE_LEFT 3
#define LIVE_PASSCODE_RIGHT 4
#define LIVE_PASSCODE_X 5
#define LIVE_PASSCODE_Y 6
#define LIVE_PASSCODE_LTRIGGER 9
#define LIVE_PASSCODE_RTRIGGER 10

class CLiveSession
{
public:
	enum State
	{
		SIGNED_OUT,
		SIGNING_IN,
		SIGNED_IN,
		FAILED,      // m_hrResult says why
	};

	CLiveSession();

	// Starts signing the account in (signing out another first). passcode:
	// the four presses entered, or NULL for an account without one. FAILED
	// at once (and FALSE) for a wrong passcode, no network or no Xbox Live.
	BOOL SignIn(const SLiveAccount &account, const BYTE *passcode);
	void SignOut();
	// Once a frame: keeps the connection and the friends list going.
	void Update();

	BOOL IsSignedIn() const { return m_state == SIGNED_IN; }
	BOOL IsSignedIn(const SLiveAccount &account) const;
	// What m_hrResult (or hr) means, for a message.
	std::wstring ResultText() const;
	std::wstring ResultText(HRESULT hr) const;
	// The connection test (Network Settings' Test Connection, as the MS
	// online dashboard's): the machine logged on to Xbox Live without an
	// account, then off again. PollServiceTest: 0 still going, 1 connected
	// (or an account is signed in), -1 failed (result says why).
	BOOL StartServiceTest();
	int PollServiceTest(HRESULT *result);
	void StopServiceTest();
	// A friend's line: "Online", "Playing <game>", "Wants to be your friend"...
	std::wstring FriendStatus(const SLiveFriend &item);
	// A game's name (from its saves on the hard disk); "" if unknown.
	std::wstring TitleName(DWORD titleId);
	// Leaves the friend's accepted game invite (or the game joined) where
	// the game's Xbox Live library looks for it when it starts
	// (XOnlineFriendsGetAcceptedGameInvite), as the MS dashboard does.
	HRESULT WriteAcceptedInvite(const SLiveFriend &item);

	// Answering a friend request or a game invite, removing a friend, and
	// asking someone to be a friend (by gamertag).
	HRESULT AnswerRequest(const SLiveFriend &item, DWORD answer);
	HRESULT AnswerInvite(const SLiveFriend &item, DWORD answer);
	HRESULT RemoveFriend(const SLiveFriend &item);
	// Joining the game a friend plays (when it's joinable): the game finds
	// it when it starts, as with an accepted invite.
	HRESULT JoinGame(const SLiveFriend &item);
	// Friends see the account offline (or online again), as the MS online
	// dashboard's "Appear Offline": the presence state only.
	void SetAppearOffline(BOOL offline);
	HRESULT RequestFriend(const char *gamertag);

	State m_state;
	HRESULT m_hrResult;            // the sign-in's result (an XONLINE_ code)
	SLiveAccount m_account;        // the account signed in (or being)
	std::vector<SLiveFriend> m_friends;
	int m_nFriendsOnline;
	int m_nGameInvites;
	int m_nFriendRequests;
	BOOL m_bHasMessage;            // the account has a message from Xbox Live
	BOOL m_bAppearOffline;         // friends see it offline (SetAppearOffline)
	std::wstring m_strMotd;        // the message of the day, if fetched
	// A notice to show for a few seconds ("Game invite from ..."), when
	// m_dwNoticeTime is set.
	std::wstring m_strNotice;
	DWORD m_dwNoticeTime;
	int m_nNoticeSound;            // LIVE_SOUND_* to play with it
	DWORD m_dwChanges;             // counts changes to the list (the screen redraws)

private:
	void Reset();
	void ReadFriends();
	void StartMotd();
	void UpdateMotd();
	void Notice(const std::wstring &text, int sound = LIVE_SOUND_NONE);
	void Failed(HRESULT hr);

	XlClient *m_client;            // the account's sign-in (and the gateway)
	XlClient *m_test;              // the connection test's (the machine alone)
	HRESULT m_hrTest;
	BOOL m_bConnected;             // signed in to presence
	BOOL m_bMotdAsked;
	DWORD m_dwFriendsSeen;         // the client's change count last read
	std::vector<std::pair<DWORD, std::wstring> > m_titleNames;
};

extern CLiveSession g_liveSession;

// The passcode presses an input stands for (LIVE_PASSCODE_*), else 0.
BYTE LivePasscodeFromInput(int action);
