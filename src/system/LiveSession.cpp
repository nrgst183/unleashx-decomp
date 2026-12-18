// (Not in the original.) Signing in to Xbox Live inside the dash: see
// LiveSession.h and docs/XBOX_LIVE.md.
//
// What the MS dashboard (5960) does, from its code (CLiveAccounts), here
// with the dash's own client (XlClient, src/live):
//   - to sign in: the account's passcode checked against the stored one,
//     then the console's machine account and the account signed in, for the
//     services 4 (content), 11 and 8 (feedback) (the client adds presence's
//     as the library does);
//   - once connected: the account's state online, its friends kept
//     current, and the message of the day (service 11,
//     "/motd/<country>/<language>.txt");
//   - signing out: the gateway told, everything closed.
// The client signs in as the MS dashboard (title 0xFFFE0000, with the MS
// dashboard's version and regions, from its XBE when there's one): the
// services let the dashboard sign in, and the dash's own XBE is marked a
// debug title.
// A console without a machine account gets one from the machine account
// service with its serial number and online key, and keeps it in config
// sector 1, as the MS dashboards do.
#include "LiveSession.h"

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <utility>

#include "../common/FileUtil.h"
#include "../common/StrUtil.h"
#include "../common/XboxKernel.h"
#include "../input/Gamepad.h"
#include "../live/XlCache.h"
#include "../live/XlClient.h"
#include "../net/Network.h"
#include "LiveNet.h"

CLiveSession g_liveSession;

// Results (the XDK's, and the client's).
#define LIVE_S_CONNECTION_ESTABLISHED ((HRESULT)0x001510F0L)
#define LIVE_S_USER_HAS_MESSAGE ((HRESULT)0x001512F0L)
#define LIVE_E_NO_NETWORK ((HRESULT)0x80151000L)
// (Ours: the passcode entered isn't the account's.)
#define LIVE_E_WRONG_PASSCODE ((HRESULT)0x80070056L)

#define LIVE_DASHBOARD_TITLE 0xFFFE0000
#define LIVE_DASHBOARD_VERSION 0x185EAD00   // (5960's, if no MS dashboard is found)
#define LIVE_DASHBOARD_REGIONS 0x7FFFFFFF   // (5960's)
#define LIVE_MOTD_FILE "E:\\TDATA\\9e115330\\motd.txt"

// The MS dashboard's identity, from its XBE's certificate: title id
// (+0x08), version (+0xAC), game regions (+0xA0).
static void DashboardIdentity(XlLogonConfig *config)
{
	config->titleId = LIVE_DASHBOARD_TITLE;
	config->titleVersion = LIVE_DASHBOARD_VERSION;
	config->titleRegions = LIVE_DASHBOARD_REGIONS;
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
		if (cert + 0xB0 > read || *(DWORD *)(header + cert + 0x08) != LIVE_DASHBOARD_TITLE)
			continue;   // (another dashboard there, this one perhaps)
		config->titleVersion = *(DWORD *)(header + cert + 0xAC);
		config->titleRegions = *(DWORD *)(header + cert + 0xA0);
		return;
	}
}

// What the client signs in with: the dashboard's identity, the console's
// machine account (or what gets one), and the account (if any).
static BOOL MakeConfig(const SLiveAccount *account, const DWORD *services, int serviceCount, XlLogonConfig *config)
{
	XlLogonConfigInit(config);
	DashboardIdentity(config);
	SLiveAccount machine;
	if (ReadMachineAccount(&machine))
	{
		config->hasMachineAccount = true;
		memcpy(config->machineAccount, &machine, XL_USER_SIZE);
	}
	else
	{
		char serial[13];
		BYTE key[16];
		if (!ReadMachineServiceIdentity(serial, key))
			return FALSE;
		config->hasMachineIdentity = true;
		config->serial = serial;
		memcpy(config->onlineKey, key, 16);
	}
	if (account != NULL)
	{
		config->userCount = 1;
		memcpy(config->users[0], account, XL_USER_SIZE);
	}
	config->serviceCount = serviceCount;
	for (int i = 0; i < serviceCount; i++)
		config->services[i] = services[i];
	return TRUE;
}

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
	m_client = NULL;
	m_test = NULL;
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
	m_bMotdAsked = FALSE;
	m_dwFriendsSeen = 0;
	m_friends.clear();
	m_nFriendsOnline = 0;
	m_nGameInvites = 0;
	m_nFriendRequests = 0;
	m_bHasMessage = FALSE;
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

void CLiveSession::Failed(HRESULT hr)
{
	m_hrResult = hr;
	SignOut();
	m_state = FAILED;
	Notice(L"Xbox Live: " + ResultText());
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
	if (!g_bNetworkStarted)
	{
		m_hrResult = LIVE_E_NO_NETWORK;
		m_state = FAILED;
		return FALSE;
	}
	static const DWORD services[] = {4, 11, 8};
	XlLogonConfig config;
	if (!MakeConfig(&account, services, 3, &config))
	{
		m_hrResult = XL_E_NO_MACHINE_ACCOUNT;
		m_state = FAILED;
		return FALSE;
	}
	m_client = new XlClient();
	m_client->Start(GetLiveNet(), config);
	m_state = SIGNING_IN;
	m_dwChanges++;
	return TRUE;
}

void CLiveSession::SignOut()
{
	if (m_client != NULL)
	{
		m_client->Stop();   // (tells the gateway)
		delete m_client;
		m_client = NULL;
	}
	BOOL appearOffline = m_bAppearOffline;
	Reset();
	m_bAppearOffline = appearOffline;
}

void CLiveSession::ReadFriends()
{
	const std::vector<XlFriend> &list = m_client->Friends(0);
	std::vector<SLiveFriend> latest(list.size());
	if (!list.empty())
		memcpy(&latest[0], &list[0], list.size() * sizeof(SLiveFriend));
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
	m_bMotdAsked = TRUE;
	m_client->Download(11, "/motd/US/English.txt");
}

void CLiveSession::UpdateMotd()
{
	if (!m_bMotdAsked || m_client->DownloadResult() == XL_PENDING)
		return;
	m_bMotdAsked = FALSE;
	if (m_client->DownloadResult() != XL_OK || m_client->m_download.empty())
		return;
	const XlBytes &file = m_client->m_download;
	CreateDirectoryTree("E:\\TDATA\\9e115330");
	HANDLE out = CreateFileA(LIVE_MOTD_FILE, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (out != INVALID_HANDLE_VALUE)
	{
		DWORD written;
		WriteFile(out, &file[0], (DWORD)file.size(), &written, NULL);
		CloseHandle(out);
	}
	std::string text(file.begin(), file.end());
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
	if (m_test != NULL)
		m_test->Poll();
	if (m_client == NULL)
		return;
	m_client->Poll();
	if (m_client->m_newMachineAccount)
	{
		// The machine account service gave this console its account: kept,
		// as the MS dashboards keep it.
		m_client->m_newMachineAccount = false;
		WriteMachineAccount((const SLiveAccount *)m_client->m_machineAccount);
	}
	if (m_client->GetState() == XlClient::FAILED)
	{
		Failed(m_client->Result());
		return;
	}
	if (m_client->GetState() != XlClient::CONNECTED)
		return;
	if (!m_bConnected)
	{
		int32_t presence = m_client->PresenceResult(0);
		if (presence == XL_PENDING)
			return;
		if (presence < 0)
		{
			Failed(presence);
			return;
		}
		m_bConnected = TRUE;
		m_bHasMessage = presence == 0x00151270 || presence == 0x00151271 ||
		                m_client->m_userResults[0] == LIVE_S_USER_HAS_MESSAGE;
		m_state = SIGNED_IN;
		m_hrResult = S_OK;
		SetAppearOffline(m_bAppearOffline);
		StartMotd();
		Notice(Gamertag(m_account.gamertag) + L" signed in to Xbox Live");
		m_dwChanges++;
	}
	if (m_client->m_friendsChanged != m_dwFriendsSeen)
	{
		m_dwFriendsSeen = m_client->m_friendsChanged;
		ReadFriends();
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
	case XL_E_NO_DNS:
		return L"Xbox Live isn't found: set the DNS servers of an Xbox Live service (such as Insignia's) in the "
		       L"network settings.";
	case XL_E_KDC_NO_ANSWER:
		return L"Xbox Live doesn't answer. Check the network settings (DNS) and try again.";
	case XL_E_GATEWAY_NO_ANSWER:
		return L"Xbox Live's secure connection couldn't be made. Try again later.";
	case XL_E_GATEWAY_CLOSED:
		return L"The connection to Xbox Live was lost.";
	case XL_E_NO_MACHINE_ACCOUNT:
		return L"This Xbox has no machine account, and its serial number or online key can't be read.";
	case XL_E_KDC_REFUSED:
		return L"Xbox Live refused this Xbox.";
	case XL_E_USER_REFUSED:
		return L"Xbox Live refused this account. Try Recover Account.";
	case E_NOTIMPL:
		return L"This build has no Xbox Live.";
	}
	wchar_t text[96];
	if (((DWORD)hr & 0xFFFF0000) == 0xAFFF0000)
	{
		// A Kerberos error from Xbox Live: 6, the account (or this Xbox)
		// isn't known; 24, its key is wrong; 37, the clock.
		DWORD code = (DWORD)hr & 0xFFFF;
		if (code == 6)
			return L"Xbox Live doesn't know this account (or this Xbox). Try Recover Account.";
		if (code == 24)
			return L"Xbox Live says the account's key is wrong. Try Recover Account.";
		swprintf(text, 96, L"Xbox Live refused to sign in (Kerberos error %lu).", (unsigned long)code);
		return text;
	}
	swprintf(text, 96, L"Signing in failed (0x%08lX).", (unsigned long)hr);
	return text;
}

// A game's name from its saves on the hard disk (E:\UDATA\<id>\TitleMeta.xbx,
// "TitleName=...").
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

std::wstring CLiveSession::TitleName(DWORD titleId)
{
	if (titleId == 0)
		return std::wstring();
	for (size_t i = 0; i < m_titleNames.size(); i++)
	{
		if (m_titleNames[i].first == titleId)
			return m_titleNames[i].second;
	}
	std::wstring name;
	if (!LocalTitleName(titleId, name))
		name.clear();
	m_titleNames.push_back(std::make_pair(titleId, name));
	return name;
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
		std::wstring name = TitleName(item.titleId);
		if (name.size() == 0)
		{
			wchar_t id[16];
			swprintf(id, 16, L"%08lX", (unsigned long)item.titleId);
			name = id;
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
	if (m_state != SIGNED_IN)
		return E_FAIL;
	m_client->FriendAnswer(0, item.xuid, (int)answer);
	return S_OK;
}

HRESULT CLiveSession::AnswerInvite(const SLiveFriend &item, DWORD answer)
{
	if (m_state != SIGNED_IN)
		return E_FAIL;
	m_client->InviteAnswer(0, item.xuid, item.session, (int)answer);
	return S_OK;
}

void CLiveSession::SetAppearOffline(BOOL offline)
{
	m_bAppearOffline = offline;
	if (m_state == SIGNED_IN && m_client != NULL)
	{
		// (Offline is online and cloaked (4), as the library sets it.)
		static const uint8_t none[8] = {0};
		m_client->SetPresenceState(0, offline ? 0x5 : XL_FRIEND_ONLINE, none);
	}
	m_dwChanges++;
}

HRESULT CLiveSession::JoinGame(const SLiveFriend &item)
{
	// (Joining is the game's: it starts and finds the friend's session
	// itself. The accepted invite the library leaves for it isn't written
	// here yet.)
	return m_state == SIGNED_IN && (item.state & LIVE_FRIEND_JOINABLE) ? S_OK : E_FAIL;
}

typedef char SLiveFriendSizeCheck[sizeof(SLiveFriend) == sizeof(XlFriend) ? 1 : -1];

HRESULT CLiveSession::WriteAcceptedInvite(const SLiveFriend &item)
{
#if !defined(UX_WIN32)
	static const uint8_t zeros[16] = {0};
	if (memcmp(XboxHDKey, zeros, 16) == 0)
		return E_FAIL;
	const uint8_t *hdKey = XboxHDKey;
#else
	static const uint8_t hdKey[16] = {0};   // (the Windows build: a stand-in)
#endif
	XlFriend inviter;
	memcpy(&inviter, &item, sizeof(inviter));
	FILETIME now;
	GetSystemTimeAsFileTime(&now);
	uint64_t users[4] = {m_account.xuid, 0, 0, 0};
	uint32_t flags[4] = {m_account.xuidFlags, 0, 0, 0};
	XlBytes record = XlGameInviteRecord(inviter, m_account.xuid,
	                                    ((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime, users, flags);
	// The file as it is (made again if it isn't this Xbox's), the invite put in.
	XlBytes file;
	FILE *in = fopen(XL_CACHE_GAME_INVITE_FILE, "rb");
	if (in != NULL)
	{
		uint8_t buffer[1024];
		size_t n = fread(buffer, 1, sizeof(buffer), in);
		fclose(in);
		file.assign(buffer, buffer + n);
	}
	file = XlGameInviteCacheWrite(file, hdKey, record);
	CreateDirectoryA("E:\\CACHE", NULL);
	FILE *out = fopen(XL_CACHE_GAME_INVITE_FILE, "wb");
	if (out == NULL)
		return E_FAIL;
	size_t written = fwrite(&file[0], 1, file.size(), out);
	fclose(out);
	return written == file.size() ? S_OK : E_FAIL;
}

HRESULT CLiveSession::RemoveFriend(const SLiveFriend &item)
{
	if (m_state != SIGNED_IN)
		return E_FAIL;
	m_client->FriendRemove(0, item.xuid);
	return S_OK;
}

HRESULT CLiveSession::RequestFriend(const char *gamertag)
{
	if (m_state != SIGNED_IN)
		return E_FAIL;
	m_client->FriendRequestByName(0, gamertag);
	return S_OK;
}

BOOL CLiveSession::StartServiceTest()
{
	StopServiceTest();
	m_hrTest = S_OK;
	if (m_state == SIGNED_IN)
		return TRUE;   // (signed in: that's connected)
	if (!g_bNetworkStarted)
	{
		m_hrTest = LIVE_E_NO_NETWORK;
		return FALSE;
	}
	// The machine alone, as the MS online dashboard's network status
	// screen: the services 4, 5, 11 and 20.
	static const DWORD services[] = {4, 5, 11, 20};
	XlLogonConfig config;
	if (!MakeConfig(NULL, services, 4, &config))
	{
		m_hrTest = XL_E_NO_MACHINE_ACCOUNT;
		return FALSE;
	}
	m_test = new XlClient();
	m_test->Start(GetLiveNet(), config);
	return TRUE;
}

int CLiveSession::PollServiceTest(HRESULT *result)
{
	if (m_state == SIGNED_IN && m_test == NULL)
	{
		*result = LIVE_S_CONNECTION_ESTABLISHED;
		return 1;
	}
	if (m_test == NULL)
	{
		*result = m_hrTest;
		return FAILED(m_hrTest) ? -1 : 1;
	}
	m_test->Poll();
	if (m_test->m_newMachineAccount)
	{
		m_test->m_newMachineAccount = false;
		WriteMachineAccount((const SLiveAccount *)m_test->m_machineAccount);
	}
	if (m_test->GetState() == XlClient::CONNECTED)
	{
		*result = LIVE_S_CONNECTION_ESTABLISHED;
		StopServiceTest();
		m_hrTest = LIVE_S_CONNECTION_ESTABLISHED;
		return 1;
	}
	if (m_test->GetState() == XlClient::FAILED)
	{
		*result = m_test->Result();
		m_hrTest = *result;
		StopServiceTest();
		return -1;
	}
	return 0;
}

void CLiveSession::StopServiceTest()
{
	if (m_test != NULL)
	{
		m_test->Stop();   // (logs the machine off)
		delete m_test;
		m_test = NULL;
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
