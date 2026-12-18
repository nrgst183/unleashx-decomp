// (Not in the original.) The Xbox Live screen: see XboxLive.h and
// docs/XBOX_LIVE.md.
//
// How the MS dashboard (5960) hands over to its online dashboard, from its
// code: CLiveAccounts::LaunchEntryPoint looks the page's name up (FRIENDS
// 0x0D, VOICE CHAT 0x0E, MESSAGE VIEWER 0x0F, ACCOUNT MANAGEMENT 0x10, NEW
// ACCOUNT 0x11, ACCOUNT RECOVERY 0x12, TROUBLE SHOOTER 0x13; its main menu,
// GoToXOnlineDash, is 0x0C), and reboots with XWriteTitleInfoAndReboot
// ("xonlinedash.xbe", "\Device\Harddisk0\Partition2\XODash", launch data
// type 1, the dashboard's title id 0xFFFE0000) and SOnlineDashLaunch: the
// page, the controller port, whether to ask for the passcode, and the
// account at +0x1C. The online dashboard opens that page (the account's
// pages sign the account in by itself, asking for its passcode when the
// flag is 1), and going back reboots into C:\xboxdash.xbe with the same
// kind of launch data: the page, and the account that was signed in.
#include "XboxLive.h"

#include <cstring>
#include <cwchar>

#include "../audio/Sound.h"
#include "../audio/SoundEffects.h"
#include "../common/FileUtil.h"
#include "../common/StrUtil.h"
#include "../common/XboxKernel.h"
#include "../input/Gamepad.h"
#include "../musicplayer/TrackOptions.h"
#include "../render/Draw.h"
#include "../render/Fonts.h"
#include "../settings/AppSettings.h"
#include "../skin/SkinColors.h"
#include "../system/Drives.h"
#include "../system/Storage.h"
#include "../ui/MenuDialogs.h"
#include "../ui/VirtualKeyboard.h"
#include "GameManager.h"
#include "UnleashX.h"

CXboxLive *g_pXboxLive = NULL;

// ---- The launch data -------------------------------------------------------

void MakeOnlineDashLaunch(SOnlineDashLaunch *launch, DWORD reason, const SLiveAccount *account, DWORD port,
                          BOOL passcodeEntered)
{
	memset(launch, 0, sizeof(*launch));
	launch->reason = reason;
	launch->port = port;
	if (account != NULL)
	{
		launch->userOffset = 0x1C;
		launch->user = *account;
		// The online dashboard asks for the passcode itself unless it was
		// entered here (as the MS dashboard asks first, then sends 0).
		launch->passcodeFlag = (account->options & LIVE_ACCOUNT_PASSCODE) && !passcodeEntered ? 1 : 0;
	}
}

void LaunchOnlineDash(const SOnlineDashLaunch *launch)
{
	g_liveSession.SignOut();
	g_bLaunching = TRUE;
	Sleep(50);
	QuiesceForLaunch();
	XWriteTitleInfoAndRebootA("xonlinedash.xbe", "\\Device\\Harddisk0\\Partition2\\XODash", LDT_LAUNCH_DASHBOARD,
	                          0xFFFE0000, (PLAUNCH_DATA)launch);
}

BOOL BackFromOnlineDash(DWORD *reason, std::string *gamertag)
{
	if (g_pSettings == NULL || g_pSettings->m_dwLaunchInfoResult == 0 ||
	    g_pSettings->m_dwLaunchDataType != LDT_LAUNCH_DASHBOARD)
		return FALSE;
	const SOnlineDashLaunch *launch = (const SOnlineDashLaunch *)g_pSettings->m_launchData;
	if (launch->reason < ONLINE_DASH_MAIN || launch->reason > ONLINE_DASH_NETWORK_SETTINGS)
		return FALSE;
	*reason = launch->reason;
	gamertag->clear();
	if (launch->userOffset != 0 && launch->userOffset <= sizeof(*launch) - sizeof(SLiveAccount))
	{
		const SLiveAccount *user = (const SLiveAccount *)(g_pSettings->m_launchData + launch->userOffset);
		char name[sizeof(user->gamertag) + 1];
		memcpy(name, user->gamertag, sizeof(user->gamertag));
		name[sizeof(user->gamertag)] = 0;
		*gamertag = name;
	}
	return TRUE;
}

// ---- Helpers ---------------------------------------------------------------

// After accepting an invite or joining a friend: the game started if its
// disc is in (it finds the invite then), else a message to insert it.
static void StartGameFor(const SLiveFriend &item, const std::wstring &gamertag)
{
	SXbeInfo info;
	info.titleId = 0;
	info.gameRegion = 0;
	if (item.titleId != 0 && FileExists("D:\\default.xbe") && ReadXbeInfo("D:\\default.xbe", &info) &&
	    info.titleId == item.titleId)
	{
		g_pApp->LaunchDVD(TRUE);
		return;
	}
	std::wstring text = L"Insert the game's disc to play with " + gamertag + L".";
	g_pApp->ShowMessage(StrFromWide(text.c_str()).c_str(), L"Xbox Live");
}

static std::wstring GamertagOf(const char *tag)
{
	char name[17];
	memcpy(name, tag, 16);
	name[16] = 0;
	wchar_t wide[17];
	StrUtf8ToWide(name, wide, 16);
	return wide;
}

static std::wstring Plural(int count, const wchar_t *single, const wchar_t *several)
{
	wchar_t text[64];
	swprintf(text, 64, L"%d %ls", count, count == 1 ? single : several);
	return text;
}

// ---- The screen ------------------------------------------------------------

CXboxLive::CXboxLive()
{
	m_nSelected = 0;
	m_nFirst = 0;
	m_bOpen = FALSE;
	m_bFriendsView = FALSE;
	m_nFriend = 0;
	m_nFirstFriend = 0;
	m_bMenuShown = FALSE;
	m_bPasscodeShown = FALSE;
	memset(&m_passcodeAccount, 0, sizeof(m_passcodeAccount));
	memset(m_passcode, 0, sizeof(m_passcode));
	m_nPasscodeLength = 0;
	m_bKeyboardOpen = FALSE;
	m_pFont = NULL;
	m_pSoundMove = NULL;
	m_pSoundSelect = NULL;
	m_pSoundBack = NULL;
	m_fX = m_fY = m_fWidth = m_fHeight = 0.0f;
}

CXboxLive::~CXboxLive()
{
}

BOOL CXboxLive::Init(CXBFontEx *font)
{
	if (font == NULL)
		return FALSE;
	m_pFont = font;
	m_pSoundMove = g_soundEffects.Find("Scroll");
	m_pSoundSelect = g_soundEffects.Find("Select");
	m_pSoundBack = g_soundEffects.Find("Back");
	m_menu.Create(font, L"Xbox Live", 0.0f, 0.0f, 0.0f, 0.0f, 10);
	return TRUE;
}

void CXboxLive::Layout()
{
	m_fX = 30.0f;
	m_fY = 20.0f;
	m_fWidth = 580.0f;
	m_fHeight = 440.0f;
	ScaleToScreenWide(&m_fX, &m_fWidth, &m_fY, &m_fHeight);
}

void CXboxLive::Show()
{
	Show(std::string());
}

void CXboxLive::Show(const std::string &gamertag)
{
	Layout();
	m_nSelected = 0;
	m_nFirst = 0;
	ListEntries();
	for (size_t i = 0; i < m_entries.size() && gamertag.size() != 0; i++)
	{
		if (m_entries[i].kind == ENTRY_ACCOUNT &&
		    StrCmpNoCase(StrFromWide(m_entries[i].text.c_str()), gamertag.c_str()) == 0)
		{
			m_nSelected = (int)i;
			break;
		}
	}
	m_bMenuShown = FALSE;
	m_bPasscodeShown = FALSE;
	m_bKeyboardOpen = FALSE;
	m_bFriendsView = FALSE;
	m_bOpen = TRUE;
}

void CXboxLive::ListEntries()
{
	// (The selection kept on the same entry.)
	EntryKind kind = ENTRY_ACCOUNT;
	ULONGLONG xuid = 0;
	if (m_nSelected >= 0 && m_nSelected < (int)m_entries.size())
	{
		kind = m_entries[m_nSelected].kind;
		xuid = m_entries[m_nSelected].account.xuid;
	}
	m_entries.clear();
	SEntry entry;
	memset(&entry.account, 0, sizeof(entry.account));
	entry.port = 0;

	if (g_liveSession.IsSignedIn())
	{
		entry.kind = ENTRY_FRIENDS;
		entry.text = L"Friends";
		entry.detail = Plural(g_liveSession.m_nFriendsOnline, L"friend online", L"friends online");
		if (g_liveSession.m_nGameInvites != 0)
			entry.detail += L", " + Plural(g_liveSession.m_nGameInvites, L"game invite", L"game invites");
		if (g_liveSession.m_nFriendRequests != 0)
			entry.detail += L", " + Plural(g_liveSession.m_nFriendRequests, L"friend request", L"friend requests");
		m_entries.push_back(entry);
		entry.kind = ENTRY_SIGN_OUT;
		entry.text = L"Sign Out";
		entry.detail = L"Sign " + GamertagOf(g_liveSession.m_account.gamertag) + L" out of Xbox Live";
		m_entries.push_back(entry);
	}

	// The hard disk's accounts, then each memory unit's.
	SLiveAccount accounts[LIVE_ACCOUNTS_ON_HARD_DISK];
	memset(accounts, 0, sizeof(accounts));
	int count = ReadHardDiskLiveAccounts(accounts);
	for (int i = 0; i < count; i++)
	{
		entry.kind = ENTRY_ACCOUNT;
		entry.account = accounts[i];
		entry.port = 0;
		entry.detail = L"Xbox Hard Disk";
		m_entries.push_back(entry);
	}
	for (int slot = 1; slot < 9; slot++)
	{
		SDriveInfo *drive = GetDriveInfo((char)(slot + 'G'));
		if (drive == NULL || !drive->mounted)
			continue;
		SLiveAccount account;
		memset(&account, 0, sizeof(account));
		if (!ReadMemoryUnitLiveAccount(drive->port, drive->slot, &account))
			continue;
		entry.kind = ENTRY_ACCOUNT;
		entry.account = account;
		entry.port = drive->port;   // (the controller the unit is in)
		wchar_t where[32];
		swprintf(where, 32, L"Memory Unit %d%lc", (slot - 1) / 2 + 1, (wint_t)((slot - 1) % 2 ? L'B' : L'A'));
		entry.detail = where;
		m_entries.push_back(entry);
	}
	for (size_t i = 0; i < m_entries.size(); i++)
	{
		SEntry &item = m_entries[i];
		if (item.kind != ENTRY_ACCOUNT)
			continue;
		item.text = GamertagOf(item.account.gamertag);
		if (g_liveSession.IsSignedIn(item.account))
			item.detail = L"Signed in, " + item.detail;
		else if (item.account.options & LIVE_ACCOUNT_PASSCODE)
			item.detail += L", passcode";
	}

	// The pages without an account.
	static const struct
	{
		EntryKind kind;
		const wchar_t *text;
		const wchar_t *detail;
	} others[] = {
		{ENTRY_NEW_ACCOUNT, L"New Account", L"Create an Xbox Live account"},
		{ENTRY_RECOVERY, L"Recover Account", L"Bring back an account from Xbox Live"},
		{ENTRY_NETWORK, L"Network Settings", L"Test and set up the connection to Xbox Live"},
		{ENTRY_ONLINE_DASH, L"Online Dashboard", L"The Xbox Live dashboard's main menu"},
	};
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++)
	{
		entry.kind = others[i].kind;
		entry.text = others[i].text;
		entry.detail = others[i].detail;
		memset(&entry.account, 0, sizeof(entry.account));
		entry.port = 0;
		m_entries.push_back(entry);
	}

	int found = -1;
	for (size_t i = 0; i < m_entries.size() && found < 0; i++)
	{
		if (m_entries[i].kind == kind && (kind != ENTRY_ACCOUNT || m_entries[i].account.xuid == xuid))
			found = (int)i;
	}
	if (found >= 0)
		m_nSelected = found;
	if (m_nSelected >= (int)m_entries.size())
		m_nSelected = (int)m_entries.size() - 1;
	if (m_nSelected < 0)
		m_nSelected = 0;
}

void CXboxLive::Choose(int index, DWORD page, SOnlineDashLaunch *launch, BOOL launchIt)
{
	if (index < 0 || index >= (int)m_entries.size())
		return;
	const SEntry &entry = m_entries[index];
	DWORD reason = page;
	switch (entry.kind)
	{
	case ENTRY_NEW_ACCOUNT:
		reason = ONLINE_DASH_NEW_ACCOUNT;
		break;
	case ENTRY_RECOVERY:
		reason = ONLINE_DASH_ACCOUNT_RECOVERY;
		break;
	case ENTRY_NETWORK:
		reason = ONLINE_DASH_NETWORK_SETTINGS;
		if (launchIt)
		{
			// (Changed: the dash's own network settings, which are the MS
			// dashboard's (src/net/NetConfig.h), with its connection test.)
			PlaySound(m_pSoundSelect);
			m_bOpen = FALSE;
			OpenSettingsPage(g_pApp, 4);
			return;
		}
		break;
	case ENTRY_ONLINE_DASH:
		reason = ONLINE_DASH_MAIN;
		break;
	default:
		break;
	}
	BOOL account = entry.kind == ENTRY_ACCOUNT;
	MakeOnlineDashLaunch(launch, reason, account ? &entry.account : NULL, entry.port,
	                     account && g_liveSession.IsSignedIn(entry.account));
	if (!launchIt)
		return;
	if (!FileExists(ONLINE_DASH_XBE))
	{
		g_pApp->ShowMessage("The Xbox Live dashboard (C:\\XODash\\xonlinedash.xbe) isn't on this Xbox. It comes with "
		                    "the Microsoft dashboard's update for Xbox Live.",
		                    L"Xbox Live");
		return;
	}
	PlaySound(m_pSoundSelect);
	LaunchOnlineDash(launch);
}

void CXboxLive::StartSignIn(const SLiveAccount &account)
{
	if (account.options & LIVE_ACCOUNT_PASSCODE)
	{
		// The passcode first (as the MS dashboard asks for it).
		m_passcodeAccount = account;
		memset(m_passcode, 0, sizeof(m_passcode));
		m_nPasscodeLength = 0;
		m_bPasscodeShown = TRUE;
		PlaySound(m_pSoundSelect);
		return;
	}
	PlaySound(m_pSoundSelect);
	if (!g_liveSession.SignIn(account, NULL))
		ShowResult(g_liveSession.m_hrResult, L"Xbox Live");
	ListEntries();
}

void CXboxLive::ShowResult(HRESULT hr, const wchar_t *what)
{
	(void)hr;
	g_pApp->ShowMessage(StrFromWide(g_liveSession.ResultText().c_str()).c_str(), what);
}

void CXboxLive::OpenMenu(const wchar_t *title)
{
	m_menu.Create(m_pFont, title, 0.0f, 0.0f, 0.0f, 0.0f, 10);
	// (New options: as Show(TRUE) clears them, without showing it yet.)
	m_menu.ClearOptions();
	m_menu.m_nOptionCount = 0;
	m_menu.m_nPageSize = 0;
	m_menu.m_nFirst = 0;
	m_menu.m_nSelection = 0;
	static const wchar_t *const names[] = {
		L"Sign In",        L"Sign Out",        L"Friends",           L"Voice Chat",         L"Messages",
		L"Account Management", L"Accept Friend Request", L"Decline Friend Request", L"Block",
		L"Accept Game Invite", L"Decline Game Invite", L"Remove Friend", L"Join Game", L"Appear Offline",
	};
	for (size_t i = 0; i < m_menuActions.size(); i++)
	{
		const wchar_t *name = names[m_menuActions[i]];
		if (m_menuActions[i] == ACT_APPEAR_OFFLINE && g_liveSession.m_bAppearOffline)
			name = L"Appear Online";
		m_menu.AddOption(name, (int)i);
	}
	m_menu.Relayout();
	m_menu.Show(0);
	m_bMenuShown = TRUE;
	PlaySound(m_pSoundSelect);
}

void CXboxLive::DoMenuAction(MenuAction action)
{
	if (m_bFriendsView)
	{
		if (m_nFriend < 0 || m_nFriend >= (int)g_liveSession.m_friends.size())
			return;
		SLiveFriend item = g_liveSession.m_friends[m_nFriend];
		HRESULT hr = S_OK;
		const wchar_t *done = NULL;
		switch (action)
		{
		case ACT_ACCEPT_REQUEST:
			hr = g_liveSession.AnswerRequest(item, LIVE_REQUEST_YES);
			done = L"accepted";
			break;
		case ACT_DECLINE_REQUEST:
			hr = g_liveSession.AnswerRequest(item, LIVE_REQUEST_NO);
			break;
		case ACT_BLOCK:
			hr = g_liveSession.AnswerRequest(item, LIVE_REQUEST_BLOCK);
			break;
		case ACT_ACCEPT_INVITE:
			hr = g_liveSession.AnswerInvite(item, LIVE_INVITE_YES);
			if (SUCCEEDED(hr))
				StartGameFor(item, GamertagOf(item.gamertag));
			break;
		case ACT_JOIN_GAME:
			hr = g_liveSession.JoinGame(item);
			if (SUCCEEDED(hr))
				StartGameFor(item, GamertagOf(item.gamertag));
			break;
		case ACT_DECLINE_INVITE:
			hr = g_liveSession.AnswerInvite(item, LIVE_INVITE_NO);
			break;
		case ACT_REMOVE_FRIEND:
			hr = g_liveSession.RemoveFriend(item);
			break;
		default:
			break;
		}
		(void)done;
		if (FAILED(hr))
		{
			char text[96];
			sprintf(text, "That didn't work (0x%08lX).", (unsigned long)hr);
			g_pApp->ShowMessage(text, L"Friends");
		}
		return;
	}

	if (m_nSelected < 0 || m_nSelected >= (int)m_entries.size())
		return;
	SEntry entry = m_entries[m_nSelected];
	SOnlineDashLaunch launch;
	switch (action)
	{
	case ACT_SIGN_IN:
		StartSignIn(entry.account);
		break;
	case ACT_SIGN_OUT:
		g_liveSession.SignOut();
		PlaySound(m_pSoundSelect);
		ListEntries();
		break;
	case ACT_APPEAR_OFFLINE:
		g_liveSession.SetAppearOffline(!g_liveSession.m_bAppearOffline);
		PlaySound(m_pSoundSelect);
		break;
	case ACT_FRIENDS:
		if (g_liveSession.IsSignedIn(entry.account))
		{
			m_bFriendsView = TRUE;
			m_nFriend = 0;
			m_nFirstFriend = 0;
			PlaySound(m_pSoundSelect);
		}
		else
			Choose(m_nSelected, ONLINE_DASH_FRIENDS, &launch, TRUE);
		break;
	case ACT_VOICE_CHAT:
		Choose(m_nSelected, ONLINE_DASH_VOICE_CHAT, &launch, TRUE);
		break;
	case ACT_MESSAGES:
		Choose(m_nSelected, ONLINE_DASH_MESSAGES, &launch, TRUE);
		break;
	case ACT_ACCOUNT_MANAGEMENT:
		Choose(m_nSelected, ONLINE_DASH_ACCOUNT_MANAGEMENT, &launch, TRUE);
		break;
	default:
		break;
	}
}

// ---- Input -----------------------------------------------------------------

void CXboxLive::PasscodeInput(int action)
{
	if (action == INPUT_B || action == INPUT_BACK)
	{
		m_bPasscodeShown = FALSE;
		PlaySound(m_pSoundBack);
		return;
	}
	BYTE press = LivePasscodeFromInput(action);
	if (press == 0 || m_nPasscodeLength >= 4)
		return;
	m_passcode[m_nPasscodeLength++] = press;
	PlaySound(m_pSoundMove);
	if (m_nPasscodeLength < 4)
		return;
	m_bPasscodeShown = FALSE;
	if (!g_liveSession.SignIn(m_passcodeAccount, m_passcode))
		ShowResult(g_liveSession.m_hrResult, L"Xbox Live");
	ListEntries();
}

HRESULT CXboxLive::FriendsInput(int *action)
{
	int count = (int)g_liveSession.m_friends.size();
	if (m_nFriend >= count)
		m_nFriend = count - 1;
	if (m_nFriend < 0)
		m_nFriend = 0;
	switch (*action)
	{
	case INPUT_UP:
		if (m_nFriend > 0)
		{
			m_nFriend--;
			PlaySound(m_pSoundMove);
		}
		break;
	case INPUT_DOWN:
		if (m_nFriend < count - 1)
		{
			m_nFriend++;
			PlaySound(m_pSoundMove);
		}
		break;
	case INPUT_A:
	case INPUT_START:
		if (m_nFriend < count)
		{
			const SLiveFriend &item = g_liveSession.m_friends[m_nFriend];
			m_menuActions.clear();
			if (item.state & LIVE_FRIEND_RECEIVED_REQUEST)
			{
				m_menuActions.push_back(ACT_ACCEPT_REQUEST);
				m_menuActions.push_back(ACT_DECLINE_REQUEST);
				m_menuActions.push_back(ACT_BLOCK);
			}
			else
			{
				if (item.state & LIVE_FRIEND_RECEIVED_INVITE)
				{
					m_menuActions.push_back(ACT_ACCEPT_INVITE);
					m_menuActions.push_back(ACT_DECLINE_INVITE);
				}
				if ((item.state & LIVE_FRIEND_ONLINE) && (item.state & LIVE_FRIEND_JOINABLE))
					m_menuActions.push_back(ACT_JOIN_GAME);
				m_menuActions.push_back(ACT_REMOVE_FRIEND);
			}
			OpenMenu(GamertagOf(item.gamertag).c_str());
		}
		break;
	case INPUT_Y:
		// Ask someone to be a friend, by gamertag.
		OpenTrackKeyboard(L"Add Friend: Gamertag", L"", FALSE, 15, 0, &m_bKeyboardOpen);
		PlaySound(m_pSoundSelect);
		break;
	case INPUT_B:
	case INPUT_BACK:
		*action = INPUT_NONE;
		m_bFriendsView = FALSE;
		PlaySound(m_pSoundBack);
		break;
	}
	return S_OK;
}

HRESULT CXboxLive::ProcessInput(int *action, SGamepadState **pad)
{
	if (!m_bOpen)
		return S_OK;
	// The list follows the session (signing in finished, friends changed).
	static DWORD s_dwChanges = 0;
	if (s_dwChanges != g_liveSession.m_dwChanges)
	{
		s_dwChanges = g_liveSession.m_dwChanges;
		if (!g_liveSession.IsSignedIn())
			m_bFriendsView = FALSE;
		ListEntries();
	}
	if (m_bKeyboardOpen)
	{
		g_virtualKeyboard.ProcessInput(action);
		if (!g_virtualKeyboard.IsDone())
			return S_OK;
		m_bKeyboardOpen = FALSE;
		if (!g_virtualKeyboard.m_bCancelled)
		{
			std::string gamertag = StrFromWide(g_virtualKeyboard.GetText());
			if (gamertag.size() != 0)
			{
				HRESULT hr = g_liveSession.RequestFriend(gamertag.c_str());
				std::string text = FAILED(hr) ? "The friend request couldn't be sent." : "Friend request sent to " + gamertag + ".";
				g_pApp->ShowMessage(text.c_str(), L"Add Friend");
			}
		}
		return S_OK;
	}
	if (m_bPasscodeShown)
	{
		PasscodeInput(*action);
		*action = INPUT_NONE;
		return S_OK;
	}
	if (m_bMenuShown)
	{
		m_menu.ProcessInput(action, pad);
		if (m_menu.IsOpen())
			return S_OK;
		m_bMenuShown = FALSE;
		int choice = m_menu.GetSelectedValue();
		if (choice < 0 || choice >= (int)m_menuActions.size())
		{
			PlaySound(m_pSoundBack);
			return S_OK;
		}
		DoMenuAction(m_menuActions[choice]);
		return S_OK;
	}
	if (*action == INPUT_LTHUMB && pad != NULL && *pad != NULL)
	{
		if ((*pad)->fY1 == 1.0f)
			*action = INPUT_UP;
		else if ((*pad)->fY1 == -1.0f)
			*action = INPUT_DOWN;
	}
	if (m_bFriendsView)
		return FriendsInput(action);

	switch (*action)
	{
	case INPUT_UP:
		if (m_nSelected > 0)
		{
			m_nSelected--;
			PlaySound(m_pSoundMove);
		}
		break;
	case INPUT_DOWN:
		if (m_nSelected < (int)m_entries.size() - 1)
		{
			m_nSelected++;
			PlaySound(m_pSoundMove);
		}
		break;
	case INPUT_A:
	case INPUT_START:
		if (m_nSelected >= (int)m_entries.size())
			break;
		switch (m_entries[m_nSelected].kind)
		{
		case ENTRY_FRIENDS:
			m_bFriendsView = TRUE;
			m_nFriend = 0;
			m_nFirstFriend = 0;
			PlaySound(m_pSoundSelect);
			break;
		case ENTRY_SIGN_OUT:
			g_liveSession.SignOut();
			PlaySound(m_pSoundSelect);
			ListEntries();
			break;
		case ENTRY_ACCOUNT:
		{
			const SLiveAccount &account = m_entries[m_nSelected].account;
			m_menuActions.clear();
			BOOL signedIn = g_liveSession.IsSignedIn(account);
			if (!signedIn)
				m_menuActions.push_back(ACT_SIGN_IN);
			m_menuActions.push_back(ACT_FRIENDS);
			m_menuActions.push_back(ACT_VOICE_CHAT);
			m_menuActions.push_back(ACT_MESSAGES);
			m_menuActions.push_back(ACT_ACCOUNT_MANAGEMENT);
			if (signedIn)
			{
				m_menuActions.push_back(ACT_APPEAR_OFFLINE);
				m_menuActions.push_back(ACT_SIGN_OUT);
			}
			OpenMenu(m_entries[m_nSelected].text.c_str());
			break;
		}
		default:
		{
			SOnlineDashLaunch launch;
			Choose(m_nSelected, 0, &launch, TRUE);
			break;
		}
		}
		break;
	case INPUT_B:
	case INPUT_BACK:
		*action = INPUT_NONE;
		m_bOpen = FALSE;
		PlaySound(m_pSoundBack);
		break;
	}
	return S_OK;
}

// ---- Drawing ---------------------------------------------------------------

// The Live Today part: who's signed in and what's new, or how signing in
// went.
void CXboxLive::RenderStatus(float x, float y, float width, float lineHeight)
{
	std::wstring first, second, third;
	DWORD firstColor = g_colorScheme.CAPTION_TEXTCOLOR;
	switch (g_liveSession.m_state)
	{
	case CLiveSession::SIGNED_OUT:
		first = L"Not signed in";
		second = L"Choose an account to sign in to Xbox Live.";
		firstColor = g_colorScheme.DIALOG_TEXTCOLOR;
		break;
	case CLiveSession::SIGNING_IN:
	{
		int dots = (int)((GetTickCount() / 400) % 4);
		first = L"Signing in " + GamertagOf(g_liveSession.m_account.gamertag) + std::wstring(dots, L'.');
		second = L"Connecting to Xbox Live";
		break;
	}
	case CLiveSession::SIGNED_IN:
		first = GamertagOf(g_liveSession.m_account.gamertag) + L" is signed in to Xbox Live";
		if (g_liveSession.m_bAppearOffline)
			first += L" (appearing offline)";
		second = Plural(g_liveSession.m_nFriendsOnline, L"friend online", L"friends online") + L", " +
		         Plural(g_liveSession.m_nGameInvites, L"game invite", L"game invites") + L", " +
		         Plural(g_liveSession.m_nFriendRequests, L"friend request", L"friend requests");
		if (g_liveSession.m_bHasMessage)
			third = L"You have a message from Xbox Live (Messages).";
		else if (g_liveSession.m_strMotd.size() != 0)
			third = g_liveSession.m_strMotd;
		break;
	case CLiveSession::FAILED:
		first = L"Not signed in";
		second = g_liveSession.ResultText();
		firstColor = g_colorScheme.DIALOG_TEXTCOLOR;
		break;
	}
	m_pFont->DrawText(x, y, firstColor, first.c_str(), XBFONT_TRUNCATED, width);
	m_pFont->DrawText(x, y + lineHeight, g_colorScheme.DIALOG_TEXTCOLOR, second.c_str(), XBFONT_TRUNCATED, width);
	if (third.size() != 0)
	{
		// (The message of the day's first line.)
		size_t end = third.find_first_of(L"\r\n");
		if (end != std::wstring::npos)
			third = third.substr(0, end);
		m_pFont->DrawText(x, y + lineHeight * 2.0f, g_colorScheme.OPTION_ACTIVETEXTCOLOR, third.c_str(),
		                  XBFONT_TRUNCATED, width);
	}
}

void CXboxLive::RenderEntries(float top, float bottom, float lineHeight)
{
	float iconSize = 32.0f;
	ScaleToScreen(NULL, &iconSize, NULL, NULL, FALSE);
	float rowHeight = (iconSize > lineHeight * 2.0f ? iconSize : lineHeight * 2.0f) + 8.0f;
	float x = m_fX + 8.0f;
	float right = m_fX + m_fWidth - 8.0f;
	int visible = (int)((bottom - top) / rowHeight);
	if (visible < 1)
		visible = 1;
	if (m_nSelected < m_nFirst)
		m_nFirst = m_nSelected;
	if (m_nSelected >= m_nFirst + visible)
		m_nFirst = m_nSelected - visible + 1;
	float y = top;
	for (int i = m_nFirst; i < (int)m_entries.size() && i < m_nFirst + visible; i++)
	{
		const SEntry &entry = m_entries[i];
		BOOL selected = i == m_nSelected;
		if (selected)
			DrawGradientRect(x - 2.0f, y - 2.0f, right - x, rowHeight - 4.0f, g_colorScheme.OPTION_ACTIVEBACKCOLOR,
			                 g_colorScheme.DIALOG_BACKCOLOR, FALSE, g_colorScheme.OPTION_ACTIVEBACKCOLOR);
		float textX = x + iconSize + 10.0f;
		if (entry.kind == ENTRY_ACCOUNT && g_pDashLiveAccount != NULL)
			DrawTexture(g_pDashLiveAccount, x, y + (rowHeight - 8.0f - iconSize) * 0.5f, iconSize, iconSize, 1.0f, NULL,
			            0.0f, NULL);
		DWORD color = selected ? g_colorScheme.OPTION_ACTIVETEXTCOLOR : g_colorScheme.OPTION_TEXTCOLOR;
		m_pFont->DrawText(textX, y, color, entry.text.c_str(), XBFONT_TRUNCATED, right - textX);
		m_pFont->DrawText(textX, y + lineHeight, g_colorScheme.DIALOG_TEXTCOLOR, entry.detail.c_str(), XBFONT_TRUNCATED,
		                  right - textX);
		y += rowHeight;
	}
}

void CXboxLive::RenderFriends(float top, float bottom, float lineHeight)
{
	float x = m_fX + 8.0f;
	float right = m_fX + m_fWidth - 8.0f;
	const std::vector<SLiveFriend> &friends = g_liveSession.m_friends;
	float hintY = bottom - lineHeight;
	m_pFont->DrawText(x, hintY, g_colorScheme.DIALOG_TEXTCOLOR, L"A: Options     Y: Add Friend     B: Back",
	                  XBFONT_TRUNCATED, right - x);
	bottom = hintY - 6.0f;
	if (friends.size() == 0)
	{
		m_pFont->DrawText(x, top, g_colorScheme.DIALOG_TEXTCOLOR, L"No friends yet. Press Y to add one.",
		                  XBFONT_TRUNCATED, right - x);
		return;
	}
	float rowHeight = lineHeight * 2.0f + 8.0f;
	int visible = (int)((bottom - top) / rowHeight);
	if (visible < 1)
		visible = 1;
	if (m_nFriend >= (int)friends.size())
		m_nFriend = (int)friends.size() - 1;
	if (m_nFriend < m_nFirstFriend)
		m_nFirstFriend = m_nFriend;
	if (m_nFriend >= m_nFirstFriend + visible)
		m_nFirstFriend = m_nFriend - visible + 1;
	float y = top;
	for (int i = m_nFirstFriend; i < (int)friends.size() && i < m_nFirstFriend + visible; i++)
	{
		const SLiveFriend &item = friends[i];
		BOOL selected = i == m_nFriend;
		if (selected)
			DrawGradientRect(x - 2.0f, y - 2.0f, right - x, rowHeight - 4.0f, g_colorScheme.OPTION_ACTIVEBACKCOLOR,
			                 g_colorScheme.DIALOG_BACKCOLOR, FALSE, g_colorScheme.OPTION_ACTIVEBACKCOLOR);
		// A dot: lit when they're online.
		float dot = lineHeight * 0.4f;
		BOOL online = (item.state & LIVE_FRIEND_ONLINE) != 0;
		DrawRect(x + 4.0f, y + (lineHeight - dot) * 0.5f, dot, dot, g_colorScheme.DIALOG_BORDERCOLOR,
		         online ? 0xFF40E040 : 0xFF404040, 1.0f, 1);
		float textX = x + dot + 14.0f;
		DWORD color = selected ? g_colorScheme.OPTION_ACTIVETEXTCOLOR : g_colorScheme.OPTION_TEXTCOLOR;
		m_pFont->DrawText(textX, y, color, GamertagOf(item.gamertag).c_str(), XBFONT_TRUNCATED, right - textX);
		DWORD statusColor = (item.state & (LIVE_FRIEND_RECEIVED_REQUEST | LIVE_FRIEND_RECEIVED_INVITE))
		                        ? g_colorScheme.CAPTION_TEXTCOLOR
		                        : g_colorScheme.DIALOG_TEXTCOLOR;
		m_pFont->DrawText(textX, y + lineHeight, statusColor, g_liveSession.FriendStatus(item).c_str(),
		                  XBFONT_TRUNCATED, right - textX);
		y += rowHeight;
	}
}

void CXboxLive::RenderPasscode(float lineHeight)
{
	float width = 360.0f, height = 150.0f;
	float x = (640.0f - width) * 0.5f, y = (480.0f - height) * 0.5f;
	ScaleToScreen(&x, &width, &y, &height, TRUE);
	DrawBevelBox(x, y, width, height, g_colorScheme.DIALOG_BORDERCOLOR, g_colorScheme.DIALOG_BACKCOLOR, 1.0f, 1);
	std::wstring title = L"Passcode for " + GamertagOf(m_passcodeAccount.gamertag);
	m_pFont->DrawText(x + width * 0.5f, y + 10.0f, g_colorScheme.CAPTION_TEXTCOLOR, title.c_str(), XBFONT_CENTER_X,
	                  0.0f);
	// Four boxes, a star in each press entered.
	float box = lineHeight * 1.4f;
	float gap = box * 0.5f;
	float boxesX = x + (width - (box * 4.0f + gap * 3.0f)) * 0.5f;
	float boxesY = y + 20.0f + lineHeight;
	for (int i = 0; i < 4; i++)
	{
		float bx = boxesX + i * (box + gap);
		DrawRect(bx, boxesY, box, box, g_colorScheme.DIALOG_BORDERCOLOR, g_colorScheme.DIALOG_INNER_BACKCOLOR, 1.0f, 1);
		if (i < m_nPasscodeLength)
			m_pFont->DrawText(bx + box * 0.5f, boxesY + box * 0.5f, g_colorScheme.OPTION_ACTIVETEXTCOLOR, L"*",
			                  XBFONT_CENTER_X | XBFONT_CENTER_Y, 0.0f);
	}
	m_pFont->DrawText(x + width * 0.5f, boxesY + box + 12.0f, g_colorScheme.DIALOG_TEXTCOLOR,
	                  L"D-pad, X, Y and the triggers. B: cancel", XBFONT_CENTER_X, 0.0f);
}

BOOL CXboxLive::Render()
{
	if (!m_bOpen || m_pFont == NULL)
		return TRUE;
	DimScreen(0.3f);
	DrawRect(m_fX, m_fY, m_fWidth, m_fHeight, g_colorScheme.DIALOG_BORDERCOLOR, g_colorScheme.DIALOG_BACKCOLOR, 1.0f, 1);
	m_pFont->SetScaleFactors(g_pSettings->m_fFontScale, g_pSettings->m_fFontScale);
	float lineHeight = m_pFont->m_fFontHeight * m_pFont->m_fScaleFactorY;

	// The caption.
	DrawRect(m_fX + 2.0f, m_fY + 2.0f, m_fWidth - 4.0f, lineHeight + 8.0f, g_colorScheme.DIALOG_BORDERCOLOR,
	         g_colorScheme.DIALOG_BACKCOLOR, 1.0f, 1);
	std::wstring caption = L"Xbox Live";
	if (m_bFriendsView)
		caption += L": Friends of " + GamertagOf(g_liveSession.m_account.gamertag);
	m_pFont->DrawText(m_fX + 8.0f, m_fY + 6.0f + lineHeight * 0.5f, g_colorScheme.CAPTION_TEXTCOLOR, caption.c_str(),
	                  XBFONT_CENTER_Y, 0.0f);

	// The status (Live Today), then the entries or the friends.
	float statusY = m_fY + lineHeight + 18.0f;
	float statusHeight = lineHeight * 3.0f + 10.0f;
	DrawRect(m_fX + 6.0f, statusY - 4.0f, m_fWidth - 12.0f, statusHeight, g_colorScheme.DIALOG_INNER_BORDERCOLOR,
	         g_colorScheme.DIALOG_INNER_BACKCOLOR, 1.0f, 1);
	RenderStatus(m_fX + 12.0f, statusY, m_fWidth - 24.0f, lineHeight);
	float top = statusY + statusHeight + 6.0f;
	float bottom = m_fY + m_fHeight - 8.0f;
	if (m_bFriendsView)
		RenderFriends(top, bottom, lineHeight);
	else
		RenderEntries(top, bottom, lineHeight);

	if (m_bMenuShown)
		m_menu.Render();
	if (m_bPasscodeShown)
		RenderPasscode(lineHeight);
	if (m_bKeyboardOpen)
		g_virtualKeyboard.Render();
	return TRUE;
}

// The MS dashboard's Live sounds, loaded on first use (none without the
// online dashboard's files).
static CSound *LiveSound(int kind)
{
	static CSound *s_sounds[5];
	static BOOL s_tried[5];
	static const char *const files[5] = {NULL, "Game Invite.wav", "Friend Request.wav", "Friend Online.wav",
	                                     "Friend Offline.wav"};
	if (kind <= LIVE_SOUND_NONE || kind > LIVE_SOUND_OFFLINE)
		return NULL;
	if (!s_tried[kind])
	{
		s_tried[kind] = TRUE;
		std::string path = std::string("C:\\XODash\\Audio\\LiveNowAudio\\") + files[kind];
		if (FileExists(path.c_str()))
		{
			CSound *sound = new CSound;
			if (sound != NULL && FAILED(sound->Create(path.c_str(), 0)))
			{
				delete sound;
				sound = NULL;
			}
			s_sounds[kind] = sound;
		}
	}
	return s_sounds[kind];
}

void RenderLiveNotice(CXBFont *font)
{
	// A new notice's sound, once.
	static DWORD s_dwPlayed = 0;
	if (g_liveSession.m_dwNoticeTime != 0 && g_liveSession.m_dwNoticeTime != s_dwPlayed)
	{
		s_dwPlayed = g_liveSession.m_dwNoticeTime;
		PlaySound(LiveSound(g_liveSession.m_nNoticeSound));
	}
	if (g_liveSession.m_dwNoticeTime == 0 || font == NULL)
		return;
	DWORD age = GetTickCount() - g_liveSession.m_dwNoticeTime;
	if (age > 5000)
	{
		g_liveSession.m_dwNoticeTime = 0;
		return;
	}
	// A box at the bottom right, fading out over its last half second.
	float alpha = age > 4500 ? (5000 - age) / 500.0f : 1.0f;
	font->SetScaleFactors(g_pSettings->m_fFontScale, g_pSettings->m_fFontScale);
	float lineHeight = font->m_fFontHeight * font->m_fScaleFactorY;
	float width = font->GetTextWidth(g_liveSession.m_strNotice.c_str()) + 24.0f;
	// (The picture's bottom right corner, in from it as the screens are.)
	float screenX = 0.0f, screenY = 0.0f, screenWidth = 0.0f, screenHeight = 0.0f;
	GetScreenOrigin(&screenX, &screenY);
	GetScreenSize(&screenWidth, &screenHeight);
	float unitX = 1.0f, unitY = 1.0f;
	ScaleToScreen(NULL, &unitX, NULL, &unitY, TRUE);
	float x = screenX + screenWidth - 36.0f * unitX - width;
	float y = screenY + screenHeight - 36.0f * unitY - (lineHeight + 12.0f);
	DWORD a = (DWORD)(alpha * 255.0f) << 24;
	DrawRect(x, y, width, lineHeight + 12.0f, (g_colorScheme.DIALOG_BORDERCOLOR & 0x00FFFFFF) | a,
	         (g_colorScheme.DIALOG_BACKCOLOR & 0x00FFFFFF) | (DWORD)(alpha * 230.0f) << 24, 1.0f, 1);
	font->DrawText(x + 12.0f, y + 6.0f, (g_colorScheme.CAPTION_TEXTCOLOR & 0x00FFFFFF) | a,
	               g_liveSession.m_strNotice.c_str(), 0, 0.0f);
}
