// (Not in the original.) The Xbox Live screen (the "XboxLive" action, mode
// 11), as the MS dashboard's Xbox Live area and its Live Today:
//   - the Xbox Live accounts on the hard disk and the memory units. One can
//     be signed in here (its passcode asked first) and stays signed in
//     while the dash runs (CLiveSession, src/system/LiveSession.h): the
//     screen shows who's signed in, friends online, game invites, friend
//     requests and the message of the day, and notices of new ones show
//     over any screen;
//   - its friends: each friend's status; requests and game invites
//     answered, friends removed or asked for by gamertag;
//   - the MS online dashboard's pages (C:\XODash\xonlinedash.xbe), which
//     this reboots into with the account as the MS dashboard does (its
//     CLiveAccounts::LaunchEntryPoint): voice chat, messages, account
//     management, a new account, recovering an account, the network
//     settings, its main menu. Coming back from it (when this is the Xbox's
//     dashboard, C:\xboxdash.xbe) opens the screen again on that account.
// See XboxLive.cpp and docs/XBOX_LIVE.md.
#pragma once

#include <string>
#include <vector>

#include "../common/Platform.h"
#include "../system/LiveAccounts.h"
#include "../system/LiveSession.h"
#include "../ui/MenuDialogs.h"
#include "Screens.h"

class CXBFont;
class CSound;

// What the MS dashboard hands the online dashboard (and gets back): the
// launch data of a type 1 (LDT_LAUNCH_DASHBOARD) launch, 0xC00 bytes.
#pragma pack(push, 4)
struct SOnlineDashLaunch
{
	DWORD reason;          // +0x00 ONLINE_DASH_*
	DWORD context;         // +0x04
	DWORD parameter1;      // +0x08
	DWORD parameter2;      // +0x0C
	DWORD userOffset;      // +0x10 where the account is in this (0x1C), 0 for none
	DWORD port;            // +0x14 the controller's
	DWORD passcodeFlag;    // +0x18 1: ask for the account's passcode (back: it wasn't entered)
	SLiveAccount user;     // +0x1C
	BYTE rest[0xC00 - 0x1C - sizeof(SLiveAccount)];
};
#pragma pack(pop)

// The online dashboard's pages (the launch data's reason).
#define ONLINE_DASH_MAIN 0x0C
#define ONLINE_DASH_FRIENDS 0x0D
#define ONLINE_DASH_VOICE_CHAT 0x0E
#define ONLINE_DASH_MESSAGES 0x0F
#define ONLINE_DASH_ACCOUNT_MANAGEMENT 0x10
#define ONLINE_DASH_NEW_ACCOUNT 0x11
#define ONLINE_DASH_ACCOUNT_RECOVERY 0x12
#define ONLINE_DASH_NETWORK_SETTINGS 0x13

#define ONLINE_DASH_XBE "C:\\XODash\\xonlinedash.xbe"
#define LDT_LAUNCH_DASHBOARD 1

// The launch data for that page (with account, or NULL). passcodeEntered:
// the account's passcode was entered here, so the online dashboard
// doesn't ask again.
void MakeOnlineDashLaunch(SOnlineDashLaunch *launch, DWORD reason, const SLiveAccount *account, DWORD port,
                          BOOL passcodeEntered);
// (Not in the original.) The installed game with that title id (or one
// its XBE also answers to): the menu's XBE items, the game folders' too;
// "" if there's none.
std::string FindGameForTitle(DWORD titleId);
// Reboots into the online dashboard with it.
void LaunchOnlineDash(const SOnlineDashLaunch *launch);
// The page this dashboard was started back from (and its account's gamertag,
// if any), from its launch data; FALSE when it wasn't the online dashboard.
BOOL BackFromOnlineDash(DWORD *reason, std::string *gamertag);

class CXboxLive : public CAppFrame
{
public:
	CXboxLive();
	virtual ~CXboxLive();
	virtual BOOL Init(CXBFontEx *font);
	virtual BOOL IsOpen() { return m_bOpen; }
	virtual BOOL Render();
	virtual HRESULT ProcessInput(int *action, SGamepadState **pad);
	// Lists the accounts again and opens it (on the account with that
	// gamertag, if it's there).
	virtual void Show();
	void Show(const std::string &gamertag);
	void Layout();

	// An entry of the list.
	enum EntryKind
	{
		ENTRY_FRIENDS,      // (signed in) the friends view
		ENTRY_SIGN_OUT,     // (signed in)
		ENTRY_ACCOUNT,
		ENTRY_NEW_ACCOUNT,
		ENTRY_RECOVERY,
		ENTRY_NETWORK,
		ENTRY_ONLINE_DASH,
	};
	struct SEntry
	{
		EntryKind kind;
		std::wstring text;
		std::wstring detail;     // the account's drive, else what it does
		SLiveAccount account;    // ENTRY_ACCOUNT's
		DWORD port;              // the controller port it's launched for
	};
	// What an option of the pop-up menu does.
	enum MenuAction
	{
		ACT_SIGN_IN,
		ACT_SIGN_OUT,
		ACT_FRIENDS,             // the friends view (signed in), else the online dashboard's
		ACT_VOICE_CHAT,
		ACT_MESSAGES,
		ACT_ACCOUNT_MANAGEMENT,
		ACT_ACCEPT_REQUEST,
		ACT_DECLINE_REQUEST,
		ACT_BLOCK,
		ACT_ACCEPT_INVITE,
		ACT_DECLINE_INVITE,
		ACT_REMOVE_FRIEND,
		ACT_JOIN_GAME,
		ACT_APPEAR_OFFLINE,      // (and back online)
	};

	// The entries again (after signing in or out), the selection kept.
	void ListEntries();
	// The entry's page, launched (for an account, page is one of its
	// menu's: ONLINE_DASH_FRIENDS...). (The test script calls it with
	// launch FALSE to see the launch data.)
	void Choose(int entry, DWORD page, SOnlineDashLaunch *launch, BOOL launchIt);
	// Signs the account in, asking for its passcode first if it has one.
	void StartSignIn(const SLiveAccount &account);
	void DoMenuAction(MenuAction action);

	std::vector<SEntry> m_entries;
	int m_nSelected;
	int m_nFirst;
	BOOL m_bOpen;
	BOOL m_bFriendsView;     // the friends list, not the entries
	int m_nFriend;           // the friends view's selection
	int m_nFirstFriend;
	BOOL m_bMenuShown;
	COptionMenu m_menu;      // an account's or a friend's options
	std::vector<MenuAction> m_menuActions;
	BOOL m_bPasscodeShown;   // asking for the passcode of m_passcodeAccount
	SLiveAccount m_passcodeAccount;
	BYTE m_passcode[4];
	int m_nPasscodeLength;
	BOOL m_bKeyboardOpen;    // a gamertag to ask to be a friend
	CXBFont *m_pFont;
	CXBFont *m_pButtonFont;  // XboxDings (the controller's buttons)
	// The skin's Control Panel icons (CtlPanel.xpr): its Network one.
	CXBPackedResource m_resource;
	IDirect3DTexture8 *m_pNetworkIcon;
	// The entries' icons from the built-in media (Live*.png, from the Windows
	// XP icon pack: thirdparty/README.md), by LiveIcon (LIVE_ICON_ACCOUNT:
	// the network settings'); NULL where a file is missing (the drawn one
	// is used).
	IDirect3DTexture8 *m_pMediaIcons[6];
	CSound *m_pSoundMove;
	CSound *m_pSoundSelect;
	CSound *m_pSoundBack;
	float m_fX, m_fY, m_fWidth, m_fHeight;

private:
	void OpenMenu(const wchar_t *title);
	// The selected account's options (sign in, its online dashboard pages,
	// sign out).
	void OpenAccountMenu();
	// A button and what it does, along the bottom: the XboxDings letter
	// (A, B, C for X, D for Y) and its text.
	struct SHint
	{
		const wchar_t *button;
		std::wstring text;
	};
	// Draws them from x along y (the line's middle); returns the width.
	float RenderHints(const std::vector<SHint> &hints, float x, float y);
	// The group heading drawn above entry i, if it starts one (NULL if not).
	const wchar_t *GroupHeading(int i) const;
	// An entry's icon (NULL if the skin has none).
	IDirect3DTexture8 *EntryIcon(int i) const;
	// Text wrapped at width, up to maxLines; returns the height drawn.
	float DrawWrapped(float x, float y, float width, DWORD color, const std::wstring &text, int maxLines,
	                  float lineHeight);
	// Live Today: who's signed in and what's new, or how signing in went.
	void RenderStatus(float x, float y, float width, float bottom, float lineHeight);
	// The list on the left (x to right).
	void RenderEntries(float x, float right, float top, float bottom, float lineHeight);
	void RenderFriends(float x, float right, float top, float bottom, float lineHeight);
	// The panel on the right: the selection's picture, name and what it is,
	// then Live Today.
	void RenderDetails(float x, float y, float width, float height, float lineHeight);
	void RenderPasscode(float lineHeight);
	HRESULT FriendsInput(int *action);
	void PasscodeInput(int action);
	void ShowResult(HRESULT hr, const wchar_t *what);
};

extern CXboxLive *g_pXboxLive;

// The notice of something new on Xbox Live (a game invite...), for a few
// seconds over any screen. (AppRender)
void RenderLiveNotice(CXBFont *font);
