// (Not in the original.) Signing in to Xbox Live inside the dash: see
// LiveSession.h and docs/XBOX_LIVE.md.
//
// What the MS dashboard (5960) does, from its code (CLiveAccounts):
//   - XOnlineStartup at boot;
//   - to sign in: the account's passcode checked against the stored one,
//     then XOnlineLogon with the account as user 0 and the services
//     4 (content), 11 and 8 (feedback);
//   - every frame XOnlineTaskContinue on the logon task. The first
//     XONLINE_S_LOGON_CONNECTION_ESTABLISHED: XOnlineGetLogonUsers (user 0's
//     hr says whether the account has a message), XOnlineNotificationSetState
//     (online), XOnlineFriendsStartup and XOnlineFriendsEnumerate, and the
//     message of the day (XOnlineDownloadFile, service 11,
//     "/motd/<country>/<language>.txt"). A failure ends it;
//   - the friends feed's XONLINETASK_S_RESULTS_AVAIL: XOnlineFriendsGetLatest,
//     counting who's online, game invites and friend requests;
//   - signing out: the friends feed finished, the state cleared, and the
//     logon task closed (that's the log off).
//
// Xbox Live knows a title by its XBE certificate's title id, version and
// regions, which the library copies when it starts (CXo::Init reads the
// certificate at 0x10118). The service is known to let the MS dashboard
// (0xFFFE0000) sign in; so for that moment the dash's own certificate in
// memory takes the MS dashboard's (from C:\xboxdash.xbe, or the online
// dashboard's, which are the same), and gets its own back after. (The
// dash's own regions have the manufacturing bit, which marks a debug
// title, and Xbox Live services turn debug titles away.)
// The rest of the library's uses of the certificate (title updates,
// launching, content checks) aren't called here.
#include "LiveSession.h"

#include <cstring>
#include <cwchar>
#include <utility>

#include "../common/FileUtil.h"
#include "../common/StrUtil.h"
#include "../common/XboxKernel.h"
#include "../input/Gamepad.h"
#include "../net/Network.h"

#if !defined(UX_WIN32) && defined(__clang__)
#define LIVE_API 1
#include <xonline.h>
// (Not declared by RXDK's xonline.h; the arguments are the MS dashboard's
// call's and the library's CXo::XOnlineDownloadFile's.)
extern "C" HRESULT __stdcall XOnlineDownloadFile(DWORD serviceId, LPCSTR path, PBYTE buffer, DWORD bufferSize,
                                                 PBYTE extraHeaders, DWORD extraHeadersSize, DWORD flags,
                                                 LPCSTR localPath, DWORD timeoutMs, HANDLE workEvent,
                                                 XONLINETASK_HANDLE *task);
// (RXDK's library takes the user and the gamertag only.)
extern "C" HRESULT __stdcall XOnlineFriendsRequestByName2(DWORD userIndex, LPCSTR gamertag)
	__asm__("_XOnlineFriendsRequestByName@8");
#endif

CLiveSession g_liveSession;

// Results and states (the XDK's).
#define LIVE_S_CONNECTION_ESTABLISHED ((HRESULT)0x001510F0L)
#define LIVE_S_USER_HAS_MESSAGE ((HRESULT)0x001512F0L)
#define LIVE_S_RESULTS_AVAIL ((HRESULT)0x001500F1L)
#define LIVE_S_RUNNING_IDLE ((HRESULT)0x001500F2L)
#define LIVE_E_NO_NETWORK ((HRESULT)0x80151000L)
#define LIVE_E_CANNOT_ACCESS_SERVICE ((HRESULT)0x80151001L)
#define LIVE_E_UPDATE_REQUIRED ((HRESULT)0x80151002L)
#define LIVE_E_SERVERS_TOO_BUSY ((HRESULT)0x80151003L)
#define LIVE_E_CONNECTION_LOST ((HRESULT)0x80151004L)
#define LIVE_E_DUPLICATE_LOGON ((HRESULT)0x80151005L)
#define LIVE_E_INVALID_USER ((HRESULT)0x80151006L)
#define LIVE_E_REQUIRES_MANAGEMENT ((HRESULT)0x80151200L)
#define LIVE_E_SERVICE_NOT_AUTHORIZED ((HRESULT)0x80151101L)
// (Ours: the passcode entered isn't the account's; the DNS doesn't find
// Xbox Live.)
#define LIVE_E_WRONG_PASSCODE ((HRESULT)0x80070056L)
#define LIVE_E_NOT_IN_DNS ((HRESULT)0x80072AF9L)

#define LIVE_DASHBOARD_TITLE 0xFFFE0000
#define LIVE_DASHBOARD_VERSION 0x185EAD00   // (5960's, if no MS dashboard is found)
#define LIVE_DASHBOARD_REGIONS 0x7FFFFFFF   // (5960's)
#define LIVE_MOTD_FILE "E:\\TDATA\\9e115330\\motd.txt"

// ---- The library ------------------------------------------------------------

#ifdef LIVE_API

// What the library takes from the certificate (CXo::Init): the title id
// (+0x08), the version (+0xAC) and the game regions (+0xA0).
struct SCertIdentity
{
	DWORD titleId;
	DWORD version;
	DWORD regions;
};
#define CERT_TITLE_ID 0x08
#define CERT_REGIONS 0xA0
#define CERT_VERSION 0xAC

static void GetIdentity(const BYTE *cert, SCertIdentity *identity)
{
	identity->titleId = *(const DWORD *)(cert + CERT_TITLE_ID);
	identity->version = *(const DWORD *)(cert + CERT_VERSION);
	identity->regions = *(const DWORD *)(cert + CERT_REGIONS);
}

static void SetIdentity(BYTE *cert, const SCertIdentity &identity)
{
	*(DWORD *)(cert + CERT_TITLE_ID) = identity.titleId;
	*(DWORD *)(cert + CERT_VERSION) = identity.version;
	*(DWORD *)(cert + CERT_REGIONS) = identity.regions;
}

// The MS dashboard's, from its XBE. (The regions matter too: the dash's own
// XBE has the manufacturing bit, 0x80000000, which marks a debug title.)
static BOOL ReadDashboardIdentity(SCertIdentity *identity)
{
	static const char *const files[] = {"C:\\xboxdash.xbe", "C:\\msdash.xbe", "C:\\XODash\\xonlinedash.xbe"};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
	{
		HANDLE file = CreateFileA(files[i], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
		if (file == INVALID_HANDLE_VALUE)
			continue;
		BYTE header[0x1000];
		DWORD read = 0;
		BOOL ok = ReadFile(file, header, sizeof(header), &read, NULL);
		CloseHandle(file);
		if (!ok || read < 0x200 || memcmp(header, "XBEH", 4) != 0)
			continue;
		DWORD base = *(DWORD *)(header + 0x104);
		DWORD cert = *(DWORD *)(header + 0x118) - base;
		if (cert + 0xB0 > read)
			continue;
		if (*(DWORD *)(header + cert + CERT_TITLE_ID) != LIVE_DASHBOARD_TITLE)
			continue;   // (another dashboard there, this one perhaps)
		GetIdentity(header + cert, identity);
		return TRUE;
	}
	identity->titleId = LIVE_DASHBOARD_TITLE;
	identity->version = LIVE_DASHBOARD_VERSION;
	identity->regions = LIVE_DASHBOARD_REGIONS;
	return FALSE;
}

// XOnlineStartup done: until then the library has no CXo, so nothing else
// may be called.
static BOOL s_bStarted = FALSE;

static HRESULT StartXboxLive()
{
	if (s_bStarted)
		return S_OK;
	if (!g_bNetworkStarted)
		return LIVE_E_NO_NETWORK;
	SCertIdentity dashboard, own;
	ReadDashboardIdentity(&dashboard);
	// The certificate, as the library finds it.
	BYTE *cert = *(BYTE **)0x00010118;
	ULONG protect = MmQueryAddressProtect(cert);
	MmSetAddressProtect(cert, 0xB0, PAGE_READWRITE);
	GetIdentity(cert, &own);
	SetIdentity(cert, dashboard);
	HRESULT hr = XOnlineStartup(NULL);
	SetIdentity(cert, own);
	if (protect != 0)
		MmSetAddressProtect(cert, 0xB0, protect);
	if (SUCCEEDED(hr))
		s_bStarted = TRUE;
	return hr;
}

static HRESULT ApiLogon(const SLiveAccount &account, void **task)
{
	if (!s_bStarted)
		return E_FAIL;
	XONLINE_USER users[XONLINE_MAX_LOGON_USERS];
	memset(users, 0, sizeof(users));
	memcpy(&users[0], &account, sizeof(XONLINE_USER));
	users[0].hr = S_OK;
	static const DWORD services[] = {4, 11, 8};
	return XOnlineLogon(users, services, 3, NULL, (XONLINETASK_HANDLE *)task);
}

// The machine alone (no users), for the connection test: the MS online
// dashboard's network status screen logs on so, for the services 4, 5, 11
// and 20.
static HRESULT ApiLogonMachine(void **task)
{
	if (!s_bStarted)
		return E_FAIL;
	XONLINE_USER users[XONLINE_MAX_LOGON_USERS];
	memset(users, 0, sizeof(users));
	static const DWORD services[] = {4, 5, 11, 20};
	return XOnlineLogon(users, services, 4, NULL, (XONLINETASK_HANDLE *)task);
}

static HRESULT ApiContinue(void *task)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineTaskContinue((XONLINETASK_HANDLE)task);
}

static void ApiClose(void *task)
{
	if (!s_bStarted)
		return;
	XOnlineTaskClose((XONLINETASK_HANDLE)task);
}

static HRESULT ApiUserResult()
{
	if (!s_bStarted)
		return S_OK;
	XONLINE_USER *users = XOnlineGetLogonUsers();
	return users != NULL ? users[0].hr : S_OK;
}

static void ApiSetOnline(BOOL online)
{
	if (!s_bStarted)
		return;
	XNKID none;
	memset(&none, 0, sizeof(none));
	XOnlineNotificationSetState(0, online ? 1 : 0, none, 0, NULL);
}

static HRESULT ApiFriendsStartup(void **task)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineFriendsStartup(NULL, (XONLINETASK_HANDLE *)task);
}

static HRESULT ApiFriendsEnumerate(void **task)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineFriendsEnumerate(0, NULL, (XONLINETASK_HANDLE *)task);
}

static void ApiFriendsFinish(void *task)
{
	if (!s_bStarted)
		return;
	XOnlineFriendsEnumerateFinish((XONLINETASK_HANDLE)task);
}

static DWORD ApiFriendsLatest(SLiveFriend *friends, DWORD count)
{
	if (!s_bStarted)
		return 0;
	return XOnlineFriendsGetLatest(0, count, (XONLINE_FRIEND *)friends);
}

static HRESULT ApiAnswerRequest(const SLiveFriend &item, DWORD answer)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineFriendsAnswerRequest(0, (const XONLINE_FRIEND *)&item, (XONLINE_REQUEST_ANSWER_TYPE)answer);
}

static HRESULT ApiAnswerInvite(const SLiveFriend &item, DWORD answer)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineFriendsAnswerGameInvite(0, (const XONLINE_FRIEND *)&item, (XONLINE_GAMEINVITE_ANSWER_TYPE)answer);
}

static HRESULT ApiJoinGame(const SLiveFriend &item)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineFriendsJoinGame(0, (const XONLINE_FRIEND *)&item);
}

static HRESULT ApiRemoveFriend(const SLiveFriend &item)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineFriendsRemove(0, (const XONLINE_FRIEND *)&item);
}

static HRESULT ApiRequestFriend(const char *gamertag)
{
	if (!s_bStarted)
		return E_FAIL;
	return XOnlineFriendsRequestByName2(0, gamertag);
}

static BOOL ApiTitleName(DWORD titleId, std::wstring &name)
{
	if (!s_bStarted)
		return FALSE;
	wchar_t text[64];
	memset(text, 0, sizeof(text));
	if (FAILED(XOnlineFriendsGetTitleName(titleId, XGetLanguage(), 63, text)) || text[0] == 0)
		return FALSE;
	name = text;
	return TRUE;
}

static HRESULT ApiDownloadMotd(const char *path, const char *localPath, void **task)
{
	if (!s_bStarted)
		return E_FAIL;
	static BYTE s_buffer[0x10000];
	return XOnlineDownloadFile(11, path, s_buffer, sizeof(s_buffer), NULL, 0, 0, localPath, 30000, NULL,
	                           (XONLINETASK_HANDLE *)task);
}

// Whether the Xbox's DNS finds Xbox Live (its sign-in server), for a
// better message when signing in failed. (At most 3 seconds; it's
// usually answered at once from the last lookup.)
static BOOL ApiFindsXboxLive()
{
	XNDNS *result = NULL;
	if (XNetDnsLookup("macs.xbox.com", NULL, &result) != 0 || result == NULL)
		return TRUE;   // (can't tell)
	DWORD since = GetTickCount();
	while (result->iStatus == WSAEINPROGRESS && GetTickCount() - since < 3000)
		Sleep(20);
	BOOL found = result->iStatus != 0 ? FALSE : result->cina != 0;
	if (result->iStatus == WSAEINPROGRESS)
		found = TRUE;   // (can't tell)
	XNetDnsRelease(result);
	return found;
}

#else

// (The Windows build and the host checks: no Xbox Live.)
static HRESULT StartXboxLive()
{
	return E_NOTIMPL;
}
static HRESULT ApiLogon(const SLiveAccount &, void **)
{
	return E_NOTIMPL;
}
static HRESULT ApiLogonMachine(void **)
{
	return E_NOTIMPL;
}
static HRESULT ApiContinue(void *)
{
	return E_NOTIMPL;
}
static void ApiClose(void *)
{
}
static HRESULT ApiUserResult()
{
	return S_OK;
}
static void ApiSetOnline(BOOL)
{
}
static HRESULT ApiFriendsStartup(void **)
{
	return E_NOTIMPL;
}
static HRESULT ApiFriendsEnumerate(void **)
{
	return E_NOTIMPL;
}
static void ApiFriendsFinish(void *)
{
}
static DWORD ApiFriendsLatest(SLiveFriend *, DWORD)
{
	return 0;
}
static HRESULT ApiAnswerRequest(const SLiveFriend &, DWORD)
{
	return E_NOTIMPL;
}
static HRESULT ApiAnswerInvite(const SLiveFriend &, DWORD)
{
	return E_NOTIMPL;
}
static HRESULT ApiRemoveFriend(const SLiveFriend &)
{
	return E_NOTIMPL;
}
static HRESULT ApiJoinGame(const SLiveFriend &)
{
	return E_NOTIMPL;
}
static HRESULT ApiRequestFriend(const char *)
{
	return E_NOTIMPL;
}
static BOOL ApiTitleName(DWORD, std::wstring &)
{
	return FALSE;
}
static HRESULT ApiDownloadMotd(const char *, const char *, void **)
{
	return E_NOTIMPL;
}
static BOOL ApiFindsXboxLive()
{
	return TRUE;
}

#endif

// ---- The session ---------------------------------------------------------------

static std::wstring Gamertag(const char *tag)
{
	char name[17];
	memcpy(name, tag, 16);
	name[16] = 0;
	wchar_t wide[17];
	StrUtf8ToWide(name, wide, 16);
	return wide;
}

CLiveSession::CLiveSession()
{
	m_hLogon = NULL;
	m_hFriendsStartup = NULL;
	m_hFriends = NULL;
	m_hMotd = NULL;
	m_hTest = NULL;
	m_hrTest = S_OK;
	m_dwNoticeTime = 0;
	m_nNoticeSound = LIVE_SOUND_NONE;
	m_dwChanges = 0;
	memset(&m_account, 0, sizeof(m_account));
	Reset();
	m_hrResult = S_OK;
}

void CLiveSession::Reset()
{
	m_state = SIGNED_OUT;
	m_bConnected = FALSE;
	m_friends.clear();
	m_nFriendsOnline = 0;
	m_nGameInvites = 0;
	m_nFriendRequests = 0;
	m_bHasMessage = FALSE;
	m_bAppearOffline = FALSE;
	m_strMotd.clear();
	m_dwChanges++;
}

BOOL CLiveSession::IsSignedIn(const SLiveAccount &account) const
{
	return m_state == SIGNED_IN && account.xuid == m_account.xuid;
}

void CLiveSession::Notice(const std::wstring &text, int sound)
{
	m_strNotice = text;
	m_dwNoticeTime = GetTickCount() | 1;
	m_nNoticeSound = sound;
}

BOOL CLiveSession::SignIn(const SLiveAccount &account, const BYTE *passcode)
{
	SignOut();
	m_account = account;
	m_hrResult = S_OK;
	if ((account.options & LIVE_ACCOUNT_PASSCODE) &&
	    (passcode == NULL || memcmp(passcode, account.passcode, sizeof(account.passcode)) != 0))
	{
		m_hrResult = LIVE_E_WRONG_PASSCODE;
		m_state = FAILED;
		return FALSE;
	}
	HRESULT hr = StartXboxLive();
	if (SUCCEEDED(hr))
		hr = ApiLogon(account, &m_hLogon);
	if (FAILED(hr))
	{
		m_hLogon = NULL;
		m_hrResult = hr;
		m_state = FAILED;
		return FALSE;
	}
	m_state = SIGNING_IN;
	m_dwChanges++;
	return TRUE;
}

void CLiveSession::SignOut()
{
	StopFriends();
	if (m_hMotd != NULL)
	{
		ApiClose(m_hMotd);
		m_hMotd = NULL;
	}
	if (m_hLogon != NULL)
	{
		if (m_bConnected)
			ApiSetOnline(FALSE);
		ApiClose(m_hLogon);   // (closing the logon task logs off)
		m_hLogon = NULL;
	}
	Reset();
}

void CLiveSession::StartFriends()
{
	if (FAILED(ApiFriendsStartup(&m_hFriendsStartup)))
		m_hFriendsStartup = NULL;
	if (FAILED(ApiFriendsEnumerate(&m_hFriends)))
		m_hFriends = NULL;
}

void CLiveSession::StopFriends()
{
	if (m_hFriends != NULL)
	{
		ApiFriendsFinish(m_hFriends);
		// (Until it's done, at most a second.)
		for (int i = 0; i < 100 && ApiContinue(m_hFriends) == S_OK; i++)
			Sleep(10);
		ApiClose(m_hFriends);
		m_hFriends = NULL;
	}
	if (m_hFriendsStartup != NULL)
	{
		ApiClose(m_hFriendsStartup);
		m_hFriendsStartup = NULL;
	}
}

void CLiveSession::ReadFriends()
{
	std::vector<SLiveFriend> latest(LIVE_MAX_FRIENDS);
	DWORD count = ApiFriendsLatest(&latest[0], LIVE_MAX_FRIENDS);
	if (count > LIVE_MAX_FRIENDS)
		count = LIVE_MAX_FRIENDS;
	latest.resize(count);
	int online = 0, invites = 0, requests = 0;
	for (size_t i = 0; i < latest.size(); i++)
	{
		const SLiveFriend &item = latest[i];
		if (item.state & LIVE_FRIEND_ONLINE)
			online++;
		if (item.state & LIVE_FRIEND_RECEIVED_INVITE)
			invites++;
		if (item.state & LIVE_FRIEND_RECEIVED_REQUEST)
			requests++;
		// What's new since the last list, as a notice.
		DWORD before = 0;
		BOOL known = FALSE;
		for (size_t j = 0; j < m_friends.size() && !known; j++)
		{
			if (m_friends[j].xuid == item.xuid)
			{
				before = m_friends[j].state;
				known = TRUE;
			}
		}
		DWORD added = item.state & ~before;
		if (!m_friends.empty() || known)
		{
			DWORD removed = before & ~item.state;
			if (added & LIVE_FRIEND_RECEIVED_INVITE)
				Notice(L"Game invite from " + Gamertag(item.gamertag), LIVE_SOUND_INVITE);
			else if (added & LIVE_FRIEND_RECEIVED_REQUEST)
				Notice(L"Friend request from " + Gamertag(item.gamertag), LIVE_SOUND_REQUEST);
			else if ((added & LIVE_FRIEND_ONLINE) && known)
				Notice(Gamertag(item.gamertag) + L" is online", LIVE_SOUND_ONLINE);
			else if ((removed & LIVE_FRIEND_ONLINE) && known)
				Notice(Gamertag(item.gamertag) + L" went offline", LIVE_SOUND_OFFLINE);
		}
	}
	m_friends = latest;
	m_nFriendsOnline = online;
	m_nGameInvites = invites;
	m_nFriendRequests = requests;
	m_dwChanges++;
}

void CLiveSession::StartMotd()
{
	// (The MS dashboard's path: the account's country and the Xbox's
	// language. Only the United States' English one is asked for.)
	CreateDirectoryTree("E:\\TDATA\\9e115330");
	DeleteFileA(LIVE_MOTD_FILE);
	if (FAILED(ApiDownloadMotd("/motd/US/English.txt", LIVE_MOTD_FILE, &m_hMotd)))
		m_hMotd = NULL;
}

void CLiveSession::UpdateMotd()
{
	if (m_hMotd == NULL)
		return;
	HRESULT hr = ApiContinue(m_hMotd);
	if (hr == S_OK)
		return;   // (still going)
	ApiClose(m_hMotd);
	m_hMotd = NULL;
	if (FAILED(hr))
		return;
	std::string text = ReadTextFile(LIVE_MOTD_FILE);
	if (text.size() >= 2 && (BYTE)text[0] == 0xFF && (BYTE)text[1] == 0xFE)
	{
		// UTF-16
		std::wstring wide;
		for (size_t i = 2; i + 1 < text.size(); i += 2)
			wide += (wchar_t)((BYTE)text[i] | ((BYTE)text[i + 1] << 8));
		m_strMotd = wide;
	}
	else
	{
		std::vector<wchar_t> wide(text.size() + 1);
		StrUtf8ToWide(text.c_str(), &wide[0], (int)text.size());
		m_strMotd = &wide[0];
	}
	m_dwChanges++;
}

void CLiveSession::Update()
{
	if (m_hLogon == NULL)
		return;
	HRESULT hr = ApiContinue(m_hLogon);
	if (hr == LIVE_S_CONNECTION_ESTABLISHED && !m_bConnected)
	{
		m_bConnected = TRUE;
		HRESULT user = ApiUserResult();
		if (FAILED(user))
		{
			m_hrResult = user;
			SignOut();
			m_state = FAILED;
			Notice(L"Xbox Live: " + ResultText());
			return;
		}
		m_bHasMessage = user == LIVE_S_USER_HAS_MESSAGE;
		m_state = SIGNED_IN;
		m_hrResult = S_OK;
		ApiSetOnline(!m_bAppearOffline);
		StartFriends();
		StartMotd();
		Notice(Gamertag(m_account.gamertag) + L" signed in to Xbox Live");
		m_dwChanges++;
	}
	else if (FAILED(hr))
	{
		// (Not signed in yet and no Xbox Live in the DNS: that's why, more
		// likely than what the library says.)
		if (!m_bConnected && (hr == LIVE_E_CONNECTION_LOST || hr == LIVE_E_CANNOT_ACCESS_SERVICE) &&
		    !ApiFindsXboxLive())
			hr = LIVE_E_NOT_IN_DNS;
		m_hrResult = hr;
		SignOut();
		m_state = FAILED;
		Notice(L"Xbox Live: " + ResultText());
		return;
	}

	if (m_hFriendsStartup != NULL)
	{
		HRESULT done = ApiContinue(m_hFriendsStartup);
		if (FAILED(done))
		{
			ApiClose(m_hFriendsStartup);
			m_hFriendsStartup = NULL;
		}
	}
	if (m_hFriends != NULL)
	{
		HRESULT feed = ApiContinue(m_hFriends);
		if (feed == LIVE_S_RESULTS_AVAIL)
		{
			ReadFriends();
		}
		else if (FAILED(feed))
		{
			// The feed broke: start it again.
			StopFriends();
			StartFriends();
		}
	}
	UpdateMotd();
}

std::wstring CLiveSession::ResultText() const
{
	return ResultText(m_hrResult);
}

std::wstring CLiveSession::ResultText(HRESULT hr) const
{
	switch (hr)
	{
	case LIVE_E_WRONG_PASSCODE:
		return L"That's not the account's passcode.";
	case LIVE_E_NO_NETWORK:
		return L"The Xbox isn't connected to a network. Check the cable and the network settings.";
	case LIVE_E_CANNOT_ACCESS_SERVICE:
		return L"Xbox Live can't be reached. Check the network settings (DNS) and try again.";
	case LIVE_E_UPDATE_REQUIRED:
		return L"Xbox Live needs a dashboard update first. Sign in through the Online Dashboard to get it.";
	case LIVE_E_SERVERS_TOO_BUSY:
		return L"Xbox Live is too busy. Try again later.";
	case LIVE_E_CONNECTION_LOST:
		return L"The connection to Xbox Live was lost.";
	case LIVE_E_NOT_IN_DNS:
		return L"Xbox Live isn't found: set the DNS servers of an Xbox Live service (such as Insignia's) in the "
		       L"network settings.";
	case LIVE_E_DUPLICATE_LOGON:
		return L"This account signed in somewhere else.";
	case LIVE_E_INVALID_USER:
		return L"Xbox Live doesn't know this account. Try Recover Account.";
	case LIVE_E_REQUIRES_MANAGEMENT:
		return L"The account needs attention: open its Account Management.";
	case LIVE_E_SERVICE_NOT_AUTHORIZED:
		return L"Xbox Live didn't allow this dashboard to sign in.";
	case E_NOTIMPL:
		return L"This build has no Xbox Live.";
	}
	wchar_t text[64];
	swprintf(text, 64, L"Signing in failed (0x%08lX).", (unsigned long)hr);
	return text;
}

// A game's name from its saves on the hard disk (E:\UDATA\<id>\TitleMeta.xbx,
// "TitleName=..."), when Xbox Live doesn't give one.
static BOOL LocalTitleName(DWORD titleId, std::wstring &name)
{
	char path[64];
	sprintf(path, "E:\\UDATA\\%08lx\\TitleMeta.xbx", (unsigned long)titleId);
	std::string meta = ReadMetaFile(path);
	size_t key = meta.find("TitleName=");
	if (key == std::string::npos)
		return FALSE;
	std::string value = meta.substr(key + 10);
	size_t end = value.find_first_of("\r\n");
	if (end != std::string::npos)
		value = value.substr(0, end);
	value = value.c_str();   // (up to a NUL)
	if (value.size() == 0)
		return FALSE;
	std::vector<wchar_t> wide(value.size() + 1);
	StrUtf8ToWide(value.c_str(), &wide[0], (int)value.size());
	name = &wide[0];
	return TRUE;
}

std::wstring CLiveSession::FriendStatus(const SLiveFriend &item)
{
	if (item.state & LIVE_FRIEND_RECEIVED_REQUEST)
		return L"Wants to be your friend";
	if (item.state & LIVE_FRIEND_SENT_REQUEST)
		return L"Friend request sent";
	std::wstring text;
	if (!(item.state & LIVE_FRIEND_ONLINE))
		text = L"Offline";
	else if ((item.state & LIVE_FRIEND_PLAYING) && item.titleId != 0)
	{
		std::wstring name;
		BOOL found = FALSE;
		for (size_t i = 0; i < m_titleNames.size() && !found; i++)
		{
			if (m_titleNames[i].first == item.titleId)
			{
				name = m_titleNames[i].second;
				found = TRUE;
			}
		}
		if (!found)
		{
			if (!ApiTitleName(item.titleId, name) && !LocalTitleName(item.titleId, name))
			{
				wchar_t id[16];
				swprintf(id, 16, L"%08lX", (unsigned long)item.titleId);
				name = id;
			}
			m_titleNames.push_back(std::make_pair(item.titleId, name));
		}
		text = L"Playing " + name;
	}
	else
		text = L"Online";
	if (item.state & LIVE_FRIEND_RECEIVED_INVITE)
		text += L", invited you to play";
	return text;
}

HRESULT CLiveSession::AnswerRequest(const SLiveFriend &item, DWORD answer)
{
	return ApiAnswerRequest(item, answer);
}

HRESULT CLiveSession::AnswerInvite(const SLiveFriend &item, DWORD answer)
{
	return ApiAnswerInvite(item, answer);
}

void CLiveSession::SetAppearOffline(BOOL offline)
{
	m_bAppearOffline = offline;
	if (m_state == SIGNED_IN)
		ApiSetOnline(!offline);
	m_dwChanges++;
}

HRESULT CLiveSession::JoinGame(const SLiveFriend &item)
{
	return ApiJoinGame(item);
}

HRESULT CLiveSession::RemoveFriend(const SLiveFriend &item)
{
	return ApiRemoveFriend(item);
}

HRESULT CLiveSession::RequestFriend(const char *gamertag)
{
	return ApiRequestFriend(gamertag);
}

BOOL CLiveSession::StartServiceTest()
{
	StopServiceTest();
	m_hrTest = S_OK;
	if (m_state == SIGNED_IN)
		return TRUE;   // (signed in: that's connected)
	HRESULT hr = StartXboxLive();
	if (SUCCEEDED(hr))
		hr = ApiLogonMachine(&m_hTest);
	if (FAILED(hr))
	{
		m_hTest = NULL;
		m_hrTest = hr;
		return FALSE;
	}
	return TRUE;
}

int CLiveSession::PollServiceTest(HRESULT *result)
{
	if (m_state == SIGNED_IN && m_hTest == NULL)
	{
		*result = LIVE_S_CONNECTION_ESTABLISHED;
		return 1;
	}
	if (m_hTest == NULL)
	{
		*result = m_hrTest;
		return FAILED(m_hrTest) ? -1 : 1;
	}
	HRESULT hr = ApiContinue(m_hTest);
	if (hr == LIVE_S_CONNECTION_ESTABLISHED)
	{
		*result = hr;
		StopServiceTest();
		m_hrTest = hr;
		return 1;
	}
	if (FAILED(hr))
	{
		if ((hr == LIVE_E_CONNECTION_LOST || hr == LIVE_E_CANNOT_ACCESS_SERVICE) && !ApiFindsXboxLive())
			hr = LIVE_E_NOT_IN_DNS;
		*result = hr;
		StopServiceTest();
		m_hrTest = hr;
		return -1;
	}
	return 0;
}

void CLiveSession::StopServiceTest()
{
	if (m_hTest != NULL)
	{
		ApiClose(m_hTest);   // (logs the machine off)
		m_hTest = NULL;
	}
}

BYTE LivePasscodeFromInput(int action)
{
	switch (action)
	{
	case INPUT_UP:
		return LIVE_PASSCODE_UP;
	case INPUT_DOWN:
		return LIVE_PASSCODE_DOWN;
	case INPUT_LEFT:
		return LIVE_PASSCODE_LEFT;
	case INPUT_RIGHT:
		return LIVE_PASSCODE_RIGHT;
	case INPUT_X:
		return LIVE_PASSCODE_X;
	case INPUT_Y:
		return LIVE_PASSCODE_Y;
	case INPUT_LTRIGGER:
		return LIVE_PASSCODE_LTRIGGER;
	case INPUT_RTRIGGER:
		return LIVE_PASSCODE_RTRIGGER;
	}
	return 0;
}
