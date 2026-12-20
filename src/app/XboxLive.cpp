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
#include "../render/Texture.h"
#include "../settings/AppSettings.h"
#include "../skin/SkinColors.h"
#include "../system/Drives.h"
#include "../system/Storage.h"
#include "../ui/MenuDialogs.h"
#include "../ui/Menu.h"
#include "../ui/VirtualKeyboard.h"
#include "../xml/XmlDocument.h"
#include "GameManager.h"
#include "LiveIcons.h"
#include "UnleashX.h"

CXboxLive *g_pXboxLive = NULL;

typedef char MediaIconsCheck[sizeof(((CXboxLive *)0)->m_pMediaIcons) / sizeof(IDirect3DTexture8 *) == LIVE_ICON_COUNT ? 1 : -1];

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

// Whether the XBE is the title's: its title id, or one of its certificate's
// alternate title ids (another region's or edition's id the game also
// answers to).
static BOOL XbeIsTitle(const char *path, DWORD titleId)
{
	SXbeHeaderInfo header;
	if (titleId == 0 || !FileExists(path) || !ReadXbeHeader(path, &header))
		return FALSE;
	if (header.certificate.titleId == titleId)
		return TRUE;
	for (int i = 0; i < 16; i++)
	{
		if (header.certificate.alternateTitleIds[i] == titleId)
			return TRUE;
	}
	return FALSE;
}

// The <Item>s under element that run an XBE (the menu's own and the game
// folders' scanned ones), with the title id the scan stored (ID; 0 if none).
static void CollectXbeItems(CXmlElement *element, std::vector<std::pair<std::string, DWORD> > *items, int depth)
{
	if (element == NULL || depth > 16)
		return;
	// (Its own walk: the elements' find positions are left alone.)
	POSITION pos = element->m_children.GetHeadPosition();
	while (pos != NULL)
	{
		CXmlElement *child = (CXmlElement *)element->m_children.GetNext(pos);
		if (child == NULL)
			continue;
		if (StrCmpNoCase(child->m_strName, "Item") == 0)
		{
			std::string action = child->GetAttribute("Action");
			if (action.size() > 4 && StrCmpNoCase(action.substr(action.size() - 4), ".xbe") == 0)
			{
				std::string id = child->GetAttribute("ID");
				DWORD titleId = id.size() != 0 ? (DWORD)strtoul(id.c_str(), NULL, 16) : 0;
				items->push_back(std::make_pair(action, titleId));
			}
		}
		CollectXbeItems(child, items, depth + 1);
	}
}

std::string FindGameForTitle(DWORD titleId)
{
	if (titleId == 0)
		return std::string();
	std::vector<std::pair<std::string, DWORD> > items;
	if (g_pApp != NULL && g_pApp->m_menu.m_pMenuDoc != NULL)
		CollectXbeItems(&g_pApp->m_menu.m_pMenuDoc->m_root, &items, 0);
	if (g_pItemCache != NULL)
		CollectXbeItems(&g_pItemCache->m_root, &items, 0);
	// The title ids the folder scan stored first (no XBE read), then each
	// XBE's own ids.
	for (size_t i = 0; i < items.size(); i++)
	{
		if (items[i].second == titleId && FileExists(items[i].first.c_str()))
			return items[i].first;
	}
	std::vector<std::string> tried;
	for (size_t i = 0; i < items.size(); i++)
	{
		BOOL seen = FALSE;
		for (size_t j = 0; j < tried.size() && !seen; j++)
			seen = StrCmpNoCase(tried[j], items[i].first.c_str()) == 0;
		if (seen)
			continue;
		tried.push_back(items[i].first);
		if (XbeIsTitle(items[i].first.c_str(), titleId))
			return items[i].first;
	}
	return std::string();
}

// After accepting an invite or joining a friend: the game started (from
// its disc if that's in, else the menu's installed copy), with the invite
// left where the game looks for it. A message if it can't be.
static void StartGameFor(const SLiveFriend &item, const std::wstring &gamertag)
{
	std::wstring game = g_liveSession.TitleName(item.titleId);
	if (game.size() == 0)
		game = L"the game";
	if (!g_pSettings->m_prefs.m_bLiveLaunchGames)
	{
		std::wstring text = L"Start " + game + L" to play with " + gamertag + L".";
		g_pApp->ShowMessage(StrFromWide(text.c_str()).c_str(), L"Xbox Live");
		return;
	}
	BOOL disc = XbeIsTitle("D:\\default.xbe", item.titleId);
	std::string path = disc ? std::string() : FindGameForTitle(item.titleId);
	if (!disc && path.size() == 0)
	{
		std::wstring text = game + L" isn't on this Xbox. Install it or insert its disc to play with " + gamertag + L".";
		g_pApp->ShowMessage(StrFromWide(text.c_str()).c_str(), L"Xbox Live");
		return;
	}
	// The invite, where the game's Xbox Live library finds it (as the MS
	// dashboard leaves it), then signed out: the game signs in itself.
	HRESULT hr = g_liveSession.WriteAcceptedInvite(item);
	if (FAILED(hr))
		TestLogLine("live: the accepted invite couldn't be written (0x%08lX)", (unsigned long)hr);
	g_liveSession.SignOut();
	if (disc)
	{
		g_pApp->LaunchDVD(TRUE);
		return;
	}
	TestLogLine("live: starting %s for %s", path.c_str(), StrFromWide(gamertag.c_str()).c_str());
	if (!LaunchXbe(path.c_str(), NULL, -1, NULL))
		g_pApp->ShowMessage("The game couldn't be started.", L"Xbox Live");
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
	m_pButtonFont = NULL;
	m_pNetworkIcon = NULL;
	memset(m_pMediaIcons, 0, sizeof(m_pMediaIcons));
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
	g_fonts.Find("XboxDings", &m_pButtonFont);
	// (As the Control Panel loads them.)
	std::string file = g_pSettings->m_strDataPath;
	StrReplaceAll(file, "U:\\", "E:\\UDATA\\");
	file.append("CtlPanel.xpr");
	if (SUCCEEDED(m_resource.Create(file.c_str(), 0, NULL)))
	{
		m_pNetworkIcon = m_resource.GetTexture("Network");
	}
	// The entries' icons, unpacked with the media next to CtlPanel.xpr.
	static const char *const names[LIVE_ICON_COUNT] = {"LiveFriends.png", "LiveSignOut.png",   "LiveNewAccount.png",
	                                                   "LiveRecover.png", "LiveDashboard.png", "LiveNetwork.png"};
	std::string folder = file.substr(0, file.size() - strlen("CtlPanel.xpr"));
	for (int i = 0; i < LIVE_ICON_COUNT; i++)
	{
		std::string path = folder + names[i];
		if (m_pMediaIcons[i] == NULL && FileExists(path.c_str()))
			LoadTextureFromFileMax(path.c_str(), g_pd3dDevice, &m_pMediaIcons[i], 128, 128);
	}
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
			// A signs in (it's what an account is chosen for); once it's in,
			// its options.
			if (g_liveSession.IsSignedIn(m_entries[m_nSelected].account) ||
			    g_liveSession.m_state == CLiveSession::SIGNING_IN)
				OpenAccountMenu();
			else
				StartSignIn(m_entries[m_nSelected].account);
			break;
		default:
		{
			SOnlineDashLaunch launch;
			Choose(m_nSelected, 0, &launch, TRUE);
			break;
		}
		}
		break;
	case INPUT_X:
		// An account's options without signing it in.
		if (m_nSelected < (int)m_entries.size() && m_entries[m_nSelected].kind == ENTRY_ACCOUNT)
			OpenAccountMenu();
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

void CXboxLive::OpenAccountMenu()
{
	if (m_nSelected < 0 || m_nSelected >= (int)m_entries.size())
		return;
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
}

// ---- Drawing ---------------------------------------------------------------

float CXboxLive::DrawWrapped(float x, float y, float width, DWORD color, const std::wstring &text, int maxLines,
                             float lineHeight)
{
	int lines = 0;
	size_t at = 0;
	while (at < text.size() && lines < maxLines)
	{
		// As many words as fit (a word wider than the line is cut).
		size_t end = at;
		size_t fits = at;
		while (end < text.size())
		{
			size_t next = text.find(L' ', end + 1);
			if (next == std::wstring::npos)
				next = text.size();
			std::wstring part = text.substr(at, next - at);
			if (m_pFont->GetTextWidth(part.c_str()) > width && fits > at)
				break;
			fits = next;
			end = next;
			if (text[next - 1] == L'\n')
				break;
		}
		std::wstring line = text.substr(at, fits - at);
		m_pFont->DrawText(x, y + lineHeight * lines, color, line.c_str(), XBFONT_TRUNCATED, width);
		lines++;
		at = fits;
		while (at < text.size() && text[at] == L' ')
			at++;
	}
	return lineHeight * lines;
}

void CXboxLive::RenderStatus(float x, float y, float width, float bottom, float lineHeight)
{
	int room = (int)((bottom - y) / lineHeight);
	if (room < 1)
		return;
	std::wstring first, second, third;
	DWORD firstColor = g_colorScheme.OPTION_TEXTCOLOR;
	switch (g_liveSession.m_state)
	{
	case CLiveSession::SIGNED_OUT:
		first = L"Not signed in";
		second = L"Choose an account and press A to sign in.";
		break;
	case CLiveSession::SIGNING_IN:
	{
		int dots = (int)((GetTickCount() / 400) % 4);
		first = L"Signing in" + std::wstring(dots, L'.');
		second = L"Connecting " + GamertagOf(g_liveSession.m_account.gamertag) + L" to Xbox Live";
		break;
	}
	case CLiveSession::SIGNED_IN:
		first = g_liveSession.m_bAppearOffline ? L"Online (appearing offline)" : L"Online";
		firstColor = 0xFF40E040;
		second = Plural(g_liveSession.m_nFriendsOnline, L"friend online", L"friends online");
		if (g_liveSession.m_nGameInvites != 0)
			second += L", " + Plural(g_liveSession.m_nGameInvites, L"game invite", L"game invites");
		if (g_liveSession.m_nFriendRequests != 0)
			second += L", " + Plural(g_liveSession.m_nFriendRequests, L"friend request", L"friend requests");
		if (g_liveSession.m_bHasMessage)
			third = L"You have a message from Xbox Live (Messages).";
		else if (g_liveSession.m_strMotd.size() != 0)
		{
			third = g_liveSession.m_strMotd;
			for (size_t i = 0; i < third.size(); i++)
			{
				if (third[i] == L'\r' || third[i] == L'\n' || third[i] == L'\t')
					third[i] = L' ';
			}
		}
		break;
	case CLiveSession::FAILED:
		first = L"Couldn't sign in";
		second = g_liveSession.ResultText();
		break;
	}
	m_pFont->DrawText(x, y, firstColor, first.c_str(), XBFONT_TRUNCATED, width);
	y += lineHeight;
	room--;
	float used = DrawWrapped(x, y, width, g_colorScheme.DIALOG_TEXTCOLOR, second, room, lineHeight);
	y += used;
	room -= (int)(used / lineHeight + 0.5f);
	if (third.size() != 0 && room > 0)
		DrawWrapped(x, y + 4.0f, width, g_colorScheme.OPTION_ACTIVETEXTCOLOR, third, room, lineHeight);
}

void CXboxLive::RenderEntries(float x, float right, float top, float bottom, float lineHeight)
{
	float iconSize = 28.0f;
	ScaleToScreen(NULL, &iconSize, NULL, NULL, FALSE);
	float rowHeight = (iconSize > lineHeight ? iconSize : lineHeight) + 8.0f;
	float headingHeight = lineHeight + 6.0f;
	// (Scrolled so the selection fits, the groups' headings counted.)
	if (m_nSelected < m_nFirst)
		m_nFirst = m_nSelected;
	for (;;)
	{
		float used = 0.0f;
		for (int i = m_nFirst; i <= m_nSelected && i < (int)m_entries.size(); i++)
			used += rowHeight + (GroupHeading(i) != NULL ? headingHeight : 0.0f);
		if (used <= bottom - top || m_nFirst >= m_nSelected)
			break;
		m_nFirst++;
	}
	float y = top;
	for (int i = m_nFirst; i < (int)m_entries.size(); i++)
	{
		const wchar_t *heading = GroupHeading(i);
		if (y + rowHeight + (heading != NULL ? headingHeight : 0.0f) > bottom)
			break;
		if (heading != NULL)
		{
			// The group's name over a line.
			m_pFont->DrawText(x, y, g_colorScheme.CAPTION_TEXTCOLOR, heading, 0, 0.0f);
			DrawRect(x, y + lineHeight + 1.0f, right - x, 1.0f, g_colorScheme.DIALOG_INNER_BORDERCOLOR,
			         g_colorScheme.DIALOG_INNER_BORDERCOLOR, 1.0f, 1);
			y += headingHeight;
		}
		const SEntry &entry = m_entries[i];
		BOOL selected = i == m_nSelected;
		if (selected)
			DrawGradientRect(x - 2.0f, y - 2.0f, right - x + 2.0f, rowHeight - 4.0f, g_colorScheme.OPTION_ACTIVEBACKCOLOR,
			                 g_colorScheme.DIALOG_BACKCOLOR, FALSE, g_colorScheme.OPTION_ACTIVEBACKCOLOR);
		float iconY = y + (rowHeight - 8.0f - iconSize) * 0.5f;
		IDirect3DTexture8 *icon = EntryIcon(i);
		if (icon != NULL)
			DrawTexture(icon, x, iconY, iconSize, iconSize, 1.0f,
			            NULL, 0.0f, NULL);
		if (entry.kind == ENTRY_ACCOUNT && g_liveSession.IsSignedIn(entry.account))
		{
			// Signed in: a lit dot on the picture's corner.
			float dot = iconSize * 0.3f;
			DrawRect(x + iconSize - dot, iconY + iconSize - dot, dot, dot, g_colorScheme.DIALOG_BORDERCOLOR, 0xFF40E040,
			         1.0f, 1);
		}
		float textX = x + iconSize + 10.0f;
		DWORD color = selected ? g_colorScheme.OPTION_ACTIVETEXTCOLOR : g_colorScheme.OPTION_TEXTCOLOR;
		m_pFont->DrawText(textX, y + (rowHeight - 8.0f) * 0.5f, color, entry.text.c_str(),
		                  XBFONT_CENTER_Y | XBFONT_TRUNCATED, right - textX);
		y += rowHeight;
	}
}

void CXboxLive::RenderFriends(float x, float right, float top, float bottom, float lineHeight)
{
	const std::vector<SLiveFriend> &friends = g_liveSession.m_friends;
	if (friends.size() == 0)
	{
		DrawWrapped(x, top, right - x, g_colorScheme.DIALOG_TEXTCOLOR, L"No friends yet. Add one with the Y button.", 3,
		            lineHeight);
		return;
	}
	float rowHeight = lineHeight + 10.0f;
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
			DrawGradientRect(x - 2.0f, y - 2.0f, right - x + 2.0f, rowHeight - 4.0f, g_colorScheme.OPTION_ACTIVEBACKCOLOR,
			                 g_colorScheme.DIALOG_BACKCOLOR, FALSE, g_colorScheme.OPTION_ACTIVEBACKCOLOR);
		// A dot: lit when they're online, the caption's color when they want
		// something (a request, an invite).
		float dot = lineHeight * 0.4f;
		BOOL online = (item.state & LIVE_FRIEND_ONLINE) != 0;
		BOOL asking = (item.state & (LIVE_FRIEND_RECEIVED_REQUEST | LIVE_FRIEND_RECEIVED_INVITE)) != 0;
		float middle = y + (rowHeight - 8.0f) * 0.5f;
		DrawRect(x + 4.0f, middle - dot * 0.5f, dot, dot, g_colorScheme.DIALOG_BORDERCOLOR,
		         asking ? g_colorScheme.CAPTION_TEXTCOLOR : online ? 0xFF40E040 : 0xFF404040, 1.0f, 1);
		float textX = x + dot + 14.0f;
		DWORD color = selected ? g_colorScheme.OPTION_ACTIVETEXTCOLOR : g_colorScheme.OPTION_TEXTCOLOR;
		m_pFont->DrawText(textX, middle, color, GamertagOf(item.gamertag).c_str(), XBFONT_CENTER_Y | XBFONT_TRUNCATED,
		                  right - textX);
		y += rowHeight;
	}
}

void CXboxLive::RenderDetails(float x, float y, float width, float height, float lineHeight)
{
	DrawRect(x, y, width, height, g_colorScheme.DIALOG_INNER_BORDERCOLOR, g_colorScheme.DIALOG_INNER_BACKCOLOR, 1.0f, 1);
	float pad = 10.0f;
	float left = x + pad;
	float inner = width - pad * 2.0f;
	float top = y + pad;
	float bottom = y + height - pad;

	// What's selected: its picture, name and what it is.
	IDirect3DTexture8 *icon = NULL;
	std::wstring title, text;
	DWORD textColor = g_colorScheme.DIALOG_TEXTCOLOR;
	if (m_bFriendsView)
	{
		icon = g_pDashLiveAccount != NULL ? g_pDashLiveAccount : GetLiveIcon(LIVE_ICON_ACCOUNT);
		if (m_nFriend >= 0 && m_nFriend < (int)g_liveSession.m_friends.size())
		{
			const SLiveFriend &item = g_liveSession.m_friends[m_nFriend];
			title = GamertagOf(item.gamertag);
			text = g_liveSession.FriendStatus(item);
			if (item.state & (LIVE_FRIEND_RECEIVED_REQUEST | LIVE_FRIEND_RECEIVED_INVITE))
				textColor = g_colorScheme.CAPTION_TEXTCOLOR;
		}
		else
		{
			title = L"Friends";
			text = L"Ask someone to be your friend with the Y button.";
		}
	}
	else if (m_nSelected >= 0 && m_nSelected < (int)m_entries.size())
	{
		const SEntry &entry = m_entries[m_nSelected];
		icon = EntryIcon(m_nSelected);
		title = entry.text;
		switch (entry.kind)
		{
		case ENTRY_FRIENDS:
			text = L"See who's online, answer friend requests and game invites, and add friends.";
			break;
		case ENTRY_SIGN_OUT:
			text = L"Sign " + GamertagOf(g_liveSession.m_account.gamertag) + L" out of Xbox Live.";
			break;
		case ENTRY_ACCOUNT:
		{
			BOOL signedIn = g_liveSession.IsSignedIn(entry.account);
			text = signedIn ? L"Signed in. " : L"";
			// (The drive, without the "Signed in" ListEntries put first.)
			std::wstring where = entry.detail;
			if (where.compare(0, 11, L"Signed in, ") == 0)
				where = where.substr(11);
			size_t comma = where.find(L", passcode");
			BOOL passcode = comma != std::wstring::npos;
			if (passcode)
				where = where.substr(0, comma);
			text += L"On the " + where + L".";
			if (passcode)
				text += L" Protected by a passcode.";
			if (!signedIn)
				text += L" Press A to sign in, X for its options.";
			break;
		}
		default:
			text = entry.detail + L".";
			break;
		}
	}
	float iconSize = 64.0f;
	ScaleToScreen(NULL, &iconSize, NULL, NULL, FALSE);
	if (icon != NULL)
		DrawTexture(icon, left, top, iconSize, iconSize, 1.0f, NULL, 0.0f, NULL);
	float titleX = icon != NULL ? left + iconSize + 10.0f : left;
	m_pFont->DrawText(titleX, top + iconSize * 0.5f, g_colorScheme.CAPTION_TEXTCOLOR, title.c_str(),
	                  XBFONT_CENTER_Y | XBFONT_TRUNCATED, left + inner - titleX);
	float textY = top + iconSize + 8.0f;
	float liveTop = y + height * 0.55f;
	DrawWrapped(left, textY, inner, textColor, text, (int)((liveTop - 8.0f - textY) / lineHeight), lineHeight);

	// Live Today, under a line.
	m_pFont->DrawText(left, liveTop, g_colorScheme.CAPTION_TEXTCOLOR, L"Live Today", 0, 0.0f);
	DrawRect(left, liveTop + lineHeight + 1.0f, inner, 1.0f, g_colorScheme.DIALOG_INNER_BORDERCOLOR,
	         g_colorScheme.DIALOG_INNER_BORDERCOLOR, 1.0f, 1);
	RenderStatus(left, liveTop + lineHeight + 6.0f, inner, bottom, lineHeight);
}

void CXboxLive::RenderPasscode(float lineHeight)
{
	float width = 380.0f, height = 170.0f;
	float x = (640.0f - width) * 0.5f, y = (480.0f - height) * 0.5f;
	ScaleToScreen(&x, &width, &y, &height, TRUE);
	DimScreen(0.5f);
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
	                  L"Enter it with the d-pad, X, Y and the triggers", XBFONT_CENTER_X, 0.0f);
	std::vector<SHint> hints(1);
	hints[0].button = L"B";
	hints[0].text = L"Cancel";
	float hintsY = y + height - 8.0f - lineHeight * 0.5f;
	float hintsWidth = RenderHints(hints, 0.0f, -10000.0f);   // (measured)
	RenderHints(hints, x + (width - hintsWidth) * 0.5f, hintsY);
}

float CXboxLive::RenderHints(const std::vector<SHint> &hints, float x, float y)
{
	float start = x;
	BOOL draw = y > -1000.0f;
	for (size_t i = 0; i < hints.size(); i++)
	{
		if (m_pButtonFont != NULL)
		{
			if (draw)
				m_pButtonFont->DrawText(x, y, 0xFFFFFFFF, hints[i].button, XBFONT_CENTER_Y, 0.0f);
			x += m_pButtonFont->GetTextWidth(hints[i].button) + 5.0f;
		}
		else
		{
			// (No XboxDings: the button's letter.)
			static const wchar_t *const letters[] = {L"A:", L"B:", L"X:", L"Y:"};
			int index = hints[i].button[0] >= L'A' && hints[i].button[0] <= L'D' ? hints[i].button[0] - L'A' : 0;
			if (draw)
				m_pFont->DrawText(x, y, g_colorScheme.DIALOG_TEXTCOLOR, letters[index], XBFONT_CENTER_Y, 0.0f);
			x += m_pFont->GetTextWidth(letters[index]) + 5.0f;
		}
		if (draw)
			m_pFont->DrawText(x, y, g_colorScheme.DIALOG_TEXTCOLOR, hints[i].text.c_str(), XBFONT_CENTER_Y, 0.0f);
		x += m_pFont->GetTextWidth(hints[i].text.c_str());
		if (i + 1 < hints.size())
			x += 28.0f;
	}
	return x - start;
}

IDirect3DTexture8 *CXboxLive::EntryIcon(int i) const
{
	// Accounts: the MS dashboard's account picture (else a drawn person);
	// the rest: the media's icons, else drawn in the skin's colors
	// (LiveIcons.h) (the network settings: else the skin's Network icon).
	IDirect3DTexture8 *account = g_pDashLiveAccount != NULL ? g_pDashLiveAccount : GetLiveIcon(LIVE_ICON_ACCOUNT);
	if (i < 0 || i >= (int)m_entries.size())
		return account;
	int icon = -1;
	switch (m_entries[i].kind)
	{
	case ENTRY_FRIENDS:
		icon = LIVE_ICON_FRIENDS;
		break;
	case ENTRY_SIGN_OUT:
		icon = LIVE_ICON_SIGN_OUT;
		break;
	case ENTRY_NEW_ACCOUNT:
		icon = LIVE_ICON_NEW_ACCOUNT;
		break;
	case ENTRY_RECOVERY:
		icon = LIVE_ICON_RECOVER;
		break;
	case ENTRY_ONLINE_DASH:
		icon = LIVE_ICON_DASHBOARD;
		break;
	case ENTRY_NETWORK:
		// (LiveNetwork.png is in the last slot, LIVE_ICON_ACCOUNT's.)
		if (m_pMediaIcons[LIVE_ICON_ACCOUNT] != NULL)
			return m_pMediaIcons[LIVE_ICON_ACCOUNT];
		return m_pNetworkIcon != NULL ? m_pNetworkIcon : GetLiveIcon(LIVE_ICON_DASHBOARD);
	default:
		return account;
	}
	return m_pMediaIcons[icon] != NULL ? m_pMediaIcons[icon] : GetLiveIcon(icon);
}

const wchar_t *CXboxLive::GroupHeading(int i) const
{
	if (i < 0 || i >= (int)m_entries.size())
		return NULL;
	EntryKind kind = m_entries[i].kind;
	EntryKind before = i > 0 ? m_entries[i - 1].kind : ENTRY_FRIENDS;
	if (kind == ENTRY_ACCOUNT && (i == 0 || before != ENTRY_ACCOUNT))
		return L"Accounts";
	if (kind == ENTRY_NEW_ACCOUNT)
		return L"More";
	return NULL;
}

BOOL CXboxLive::Render()
{
	if (!m_bOpen || m_pFont == NULL)
		return TRUE;
	DimScreen(0.3f);
	DrawRect(m_fX, m_fY, m_fWidth, m_fHeight, g_colorScheme.DIALOG_BORDERCOLOR, g_colorScheme.DIALOG_BACKCOLOR, 1.0f, 1);
	// The selection's picture, faint behind it all (as the Control Panel's).
	// (Pictures only: a drawn icon's tile would show as a big box.) Square,
	// as big as fits and centered, as the Control Panel's.
	IDirect3DTexture8 *watermark = EntryIcon(m_bFriendsView ? -1 : m_nSelected);
	for (int i = 0; i < LIVE_ICON_COUNT && watermark != NULL; i++)
	{
		if (watermark == GetLiveIcon(i))
			watermark = g_pDashLiveAccount;
	}
	if (watermark != NULL)
	{
		float unitX = 1.0f, unitY = 1.0f;
		ScaleToScreen(NULL, &unitX, NULL, &unitY, TRUE);
		float roomW = m_fWidth - 4.0f, roomH = m_fHeight - 4.0f;
		float side = unitX > 0.0f && unitY > 0.0f ? (roomW / unitX < roomH / unitY ? roomW / unitX : roomH / unitY)
		                                          : (roomW < roomH ? roomW : roomH);
		float w = unitX > 0.0f ? side * unitX : side;
		float h = unitY > 0.0f ? side * unitY : side;
		DrawTexture(watermark, m_fX + 2.0f + (roomW - w) * 0.5f, m_fY + 2.0f + (roomH - h) * 0.5f, w, h, 0.12f, NULL,
		            0.0f, NULL);
	}
	m_pFont->SetScaleFactors(g_pSettings->m_fFontScale, g_pSettings->m_fFontScale);
	float lineHeight = m_pFont->m_fFontHeight * m_pFont->m_fScaleFactorY;

	// The caption: where this is, and on the right who's signed in.
	float captionHeight = lineHeight + 8.0f;
	DrawRect(m_fX + 2.0f, m_fY + 2.0f, m_fWidth - 4.0f, captionHeight, g_colorScheme.DIALOG_BORDERCOLOR,
	         g_colorScheme.DIALOG_BACKCOLOR, 1.0f, 1);
	float captionY = m_fY + 6.0f + lineHeight * 0.5f;
	m_pFont->DrawText(m_fX + 8.0f, captionY, g_colorScheme.CAPTION_TEXTCOLOR,
	                  m_bFriendsView ? L"Xbox Live: Friends" : L"Xbox Live", XBFONT_CENTER_Y, 0.0f);
	if (g_liveSession.m_state == CLiveSession::SIGNED_IN || g_liveSession.m_state == CLiveSession::SIGNING_IN)
	{
		std::wstring who = GamertagOf(g_liveSession.m_account.gamertag);
		float whoRight = m_fX + m_fWidth - 10.0f;
		m_pFont->DrawText(whoRight, captionY, g_colorScheme.OPTION_TEXTCOLOR, who.c_str(), XBFONT_RIGHT | XBFONT_CENTER_Y,
		                  0.0f);
		float dot = lineHeight * 0.4f;
		BOOL online = g_liveSession.m_state == CLiveSession::SIGNED_IN && !g_liveSession.m_bAppearOffline;
		DrawRect(whoRight - m_pFont->GetTextWidth(who.c_str()) - dot - 8.0f, captionY - dot * 0.5f, dot, dot,
		         g_colorScheme.DIALOG_BORDERCOLOR, online ? 0xFF40E040 : 0xFF808080, 1.0f, 1);
	}

	// The buttons along the bottom, under a line.
	float buttonHeight = lineHeight;
	if (m_pButtonFont != NULL && m_pButtonFont->m_fFontHeight * m_pButtonFont->m_fScaleFactorY > buttonHeight)
		buttonHeight = m_pButtonFont->m_fFontHeight * m_pButtonFont->m_fScaleFactorY;
	float hintsY = m_fY + m_fHeight - 6.0f - buttonHeight * 0.5f;
	float lineY = m_fY + m_fHeight - buttonHeight - 12.0f;
	DrawRect(m_fX + 6.0f, lineY, m_fWidth - 12.0f, 1.0f, g_colorScheme.DIALOG_INNER_BORDERCOLOR,
	         g_colorScheme.DIALOG_INNER_BORDERCOLOR, 1.0f, 1);
	std::vector<SHint> hints;
	SHint hint;
	if (m_bFriendsView)
	{
		if (g_liveSession.m_friends.size() != 0)
		{
			hint.button = L"A";
			hint.text = L"Options";
			hints.push_back(hint);
		}
		hint.button = L"D";
		hint.text = L"Add Friend";
		hints.push_back(hint);
	}
	else if (m_nSelected >= 0 && m_nSelected < (int)m_entries.size())
	{
		const SEntry &entry = m_entries[m_nSelected];
		hint.button = L"A";
		switch (entry.kind)
		{
		case ENTRY_FRIENDS:
			hint.text = L"Friends";
			break;
		case ENTRY_SIGN_OUT:
			hint.text = L"Sign Out";
			break;
		case ENTRY_ACCOUNT:
			hint.text = g_liveSession.IsSignedIn(entry.account) || g_liveSession.m_state == CLiveSession::SIGNING_IN
			                ? L"Options"
			                : L"Sign In";
			break;
		default:
			hint.text = L"Open";
			break;
		}
		hints.push_back(hint);
		if (entry.kind == ENTRY_ACCOUNT && hint.text == L"Sign In")
		{
			hint.button = L"C";
			hint.text = L"Options";
			hints.push_back(hint);
		}
	}
	hint.button = L"B";
	hint.text = L"Back";
	hints.push_back(hint);
	RenderHints(hints, m_fX + 14.0f, hintsY);

	// The list on the left, the selection's details and Live Today on the
	// right (as the MS dashboard's Xbox Live pages are laid out).
	float top = m_fY + captionHeight + 12.0f;
	float bottom = lineY - 8.0f;
	float split = m_fX + m_fWidth * 0.5f;
	if (m_bFriendsView)
		RenderFriends(m_fX + 10.0f, split - 6.0f, top, bottom, lineHeight);
	else
		RenderEntries(m_fX + 10.0f, split - 6.0f, top, bottom, lineHeight);
	RenderDetails(split + 6.0f, top - 4.0f, m_fX + m_fWidth - 8.0f - (split + 6.0f), bottom - top + 4.0f, lineHeight);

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
	// (Over the Xbox Live screen: above its buttons.)
	if (g_pXboxLive != NULL && g_pXboxLive->IsOpen())
		y = g_pXboxLive->m_fY + g_pXboxLive->m_fHeight - lineHeight * 2.0f - 40.0f;
	DWORD a = (DWORD)(alpha * 255.0f) << 24;
	DrawRect(x, y, width, lineHeight + 12.0f, (g_colorScheme.DIALOG_BORDERCOLOR & 0x00FFFFFF) | a,
	         (g_colorScheme.DIALOG_BACKCOLOR & 0x00FFFFFF) | (DWORD)(alpha * 230.0f) << 24, 1.0f, 1);
	font->DrawText(x + 12.0f, y + 6.0f, (g_colorScheme.CAPTION_TEXTCOLOR & 0x00FFFFFF) | a,
	               g_liveSession.m_strNotice.c_str(), 0, 0.0f);
}
