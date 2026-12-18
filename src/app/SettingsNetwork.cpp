// Control Panel: Network Settings. Writes <Network>, <FTP>, <FTPClient> and
// <HTTP> (see docs/SETTINGS.md).
#include "SettingsPages.h"

#include <cstdio>
#include <cstring>
#include <cwchar>

#include "../audio/Sound.h"
#include "../common/StrUtil.h"
#include "../net/FtpServer.h"
#include "../net/NetConfig.h"
#include "../net/Network.h"
#include "../net/XNet.h"
#include "../render/Draw.h"
#include "../render/Fonts.h"
#include "../settings/AppSettings.h"
#include "../settings/ConfigLoader.h"
#include "../skin/Skin.h"
#include "../skin/SkinColors.h"
#include "../skin/SkinText.h"
#include "../system/LiveNet.h"
#include "../system/LiveSession.h"
#include "../system/SystemInfo.h"
#include "../ui/Language.h"
#include "../ui/StringIds.h"
#include "../ui/VirtualKeyboard.h"
#include "Screens.h"

// 0x000C1B1A
CNetworkSetting::~CNetworkSetting()
{
	FreePopups();
}

// Converts a narrow setting for a line. Quirk (noted where used): some
// callers pass the length without the '\0', leaving the text unterminated.
static void ToWide(const std::string &text, wchar_t *out, int length, int size)
{
	MultiByteToWideChar(CP_ACP, 0, text.c_str(), length, out, size);
}

// 0x000CF410
HRESULT CNetworkSetting::Init(CXBFont *font)
{
	if (font == NULL)
		return E_FAIL;
	if (m_pFont != NULL)
		return S_OK;

	LoadSounds();
	SetTitle(L"Network Settings");
	m_pFont = font;
	GetScreenSize(&m_fWidth, &m_fHeight);
	m_fY = 30.0f;
	m_fX = 40.0f;
	m_fWidth = 560.0f;
	m_fHeight = 420.0f;
	m_items.clear();

	SNetworkSettings &net = g_pSettings->m_network;
	SFTPSettings &ftp = g_pSettings->m_ftp;
	wchar_t text[80];

	AddItem(GetString(STR_CURRENT_IP), GetSkinTextValue(TEXT_IP), ITEM_CURRENT_IP, FALSE, TRUE);
	AddItem(GetString(STR_LINK_STATUS), GetSkinTextValue(TEXT_LINKSTATUS), ITEM_LINK_STATUS, FALSE, TRUE);
	AddItem(GetString(STR_MAC_ADDRESS), GetSkinTextValue(TEXT_MAC), ITEM_MAC_ADDRESS, FALSE, TRUE);
	AddItem(GetString(STR_ENABLE), net.m_bEnable ? L"Yes" : L"No", ITEM_ENABLE, FALSE, TRUE);
	// (Changed, as the MS dashboard: the Xbox's own settings, the address and
	// the DNS servers each Automatic or Manual; set by hand, the lines show
	// what's set, else what's in use. The original had DHCP / Static from
	// Config.xml, which it wrote over the Xbox's at every start.)
	LoadXboxNetConfig(&m_config);
	BOOL manualIp = (m_config.flags & XNET_CONFIG_STATIC_IP) != 0;
	BOOL manualDns = (m_config.flags & XNET_CONFIG_MANUAL_DNS) != 0;
	AddItem(L"IP Address", manualIp ? L"Manual" : L"Automatic", ITEM_TYPE, FALSE, net.m_bEnable);
	AddItem(L"DNS Servers", manualDns ? L"Manual" : L"Automatic", ITEM_DNS_MODE, FALSE, net.m_bEnable);
	{
		std::string set[5] = {NetAddressText(m_config.v2Ip), NetAddressText(m_config.v2Subnet),
		                      NetAddressText(m_config.v2Gateway), NetAddressText(m_config.v2Dns1),
		                      NetAddressText(m_config.v2Dns2)};
		static const int labels[3] = {STR_IP_ADDRESS, STR_SUBNET_MASK, STR_GATEWAY};
		static const int inUse[5] = {TEXT_IP, TEXT_SUBNET, TEXT_GATEWAY, TEXT_DNS1, TEXT_DNS2};
		for (int i = 0; i < 5; i++)
		{
			BOOL manual = i < 3 ? manualIp : manualDns;
			std::wstring value;
			if (manual)
				value = std::wstring(set[i].begin(), set[i].end());
			else
				value = GetSkinTextValue(inUse[i]);
			const wchar_t *label = i < 3 ? GetString(labels[i]) : (i == 3 ? L"Primary DNS" : L"Secondary DNS");
			AddItem(label, value.c_str(), ITEM_IP + i, FALSE, net.m_bEnable && manual);
		}
	}

	BOOL pppoe = (m_config.flags & XNET_CONFIG_PPPOE) != 0;
	AddItem(L"PPPoE", L"", ITEM_PPPOE_HEADER, TRUE, TRUE);
	AddItem(L"PPPoE", pppoe ? L"On" : L"Off", ITEM_PPPOE, FALSE, net.m_bEnable);
	{
		char field[65];
		memcpy(field, m_config.pppoeUser, 64);
		field[64] = 0;
		ToWide(field, text, (int)strlen(field) + 1, 80);
		AddItem(L"User Name", text, ITEM_PPPOE_USER, FALSE, net.m_bEnable && pppoe);
		memcpy(field, m_config.pppoePassword, 64);
		field[64] = 0;
		m_strPppoePassword = field;
		AddItem(L"Password", m_strPppoePassword.size() != 0 ? L"**********" : L"", ITEM_PPPOE_PASSWORD, FALSE,
		        net.m_bEnable && pppoe);
		memcpy(field, m_config.pppoeService, 40);
		field[40] = 0;
		ToWide(field, text, (int)strlen(field) + 1, 80);
		AddItem(L"Service Name", text, ITEM_PPPOE_SERVICE, FALSE, net.m_bEnable && pppoe);
		AddItem(L"Advanced", L"", ITEM_ADVANCED_HEADER, TRUE, TRUE);
		memcpy(field, m_config.hostName, 40);
		field[40] = 0;
		ToWide(field, text, (int)strlen(field) + 1, 80);
		AddItem(L"Host Name", text, ITEM_HOST_NAME, FALSE, net.m_bEnable);
		std::string mac = NetMacText(m_config.alternateMac);
		AddItem(L"Alternate MAC", mac.size() != 0 ? std::wstring(mac.begin(), mac.end()).c_str() : L"None",
		        ITEM_ALT_MAC, FALSE, net.m_bEnable);
	}
	AddItem(L"Test Connection", L"Cable, IP, DNS, Xbox Live", ITEM_TEST, FALSE, net.m_bEnable);

	AddItem(GetString(STR_FTP_SERVER), L"", ITEM_FTP_HEADER, TRUE, TRUE);
	AddItem(GetString(STR_ENABLE), ftp.m_bEnable ? L"Yes" : L"No", ITEM_FTP_ENABLE, FALSE, TRUE);
	ToWide(ftp.m_strUser, text, (int)ftp.m_strUser.size() + 1, 80);
	AddItem(GetString(STR_USER), text, ITEM_FTP_USER, FALSE, ftp.m_bEnable);
	// (Shown as plain text, not masked.)
	ToWide(ftp.m_strPassword, text, (int)ftp.m_strPassword.size() + 1, 80);
	AddItem(GetString(STR_PASSWORD), text, ITEM_FTP_PASSWORD, FALSE, ftp.m_bEnable);
	swprintf(text, 80, L"%d", ftp.m_nPort);
	AddItem(GetString(STR_PORT), text, ITEM_FTP_PORT, FALSE, ftp.m_bEnable);
	swprintf(text, 80, L"%d", ftp.m_nMaxUsers);
	AddItem(GetString(STR_MAX_NO_USER), text, ITEM_FTP_MAX_USERS, FALSE, ftp.m_bEnable);
	AddItem(GetString(STR_ALLOW_ANON), ftp.m_bAllowAnon ? L"Yes" : L"No", ITEM_FTP_ALLOW_ANON, FALSE, ftp.m_bEnable);
	swprintf(text, 80, L"%d", ftp.m_nMinPasvPort);
	AddItem(GetString(STR_MIN_PASV_PORT), text, ITEM_FTP_MIN_PASV_PORT, FALSE, ftp.m_bEnable);
	swprintf(text, 80, L"%d", ftp.m_nMaxPasvPort);
	AddItem(GetString(STR_MAX_PASV_PORT), text, ITEM_FTP_MAX_PASV_PORT, FALSE, ftp.m_bEnable);
	// Quirk: converted without the '\0'.
	ToWide(ftp.m_strSyst, text, (int)ftp.m_strSyst.size(), 80);
	AddItem(GetString(STR_SYST_NAME), text, ITEM_FTP_SYST, FALSE, ftp.m_bEnable);
	AddItem(GetString(STR_BOOST_MODE), ftp.m_bBoost ? L"Yes" : L"No", ITEM_FTP_BOOST, FALSE, ftp.m_bEnable);
	// Quirk: enabled with the FTP server here, but with the network in
	// SetItemEnabled.
	AddItem(GetString(STR_AUTO_DETECT), net.m_bAutoDetect ? L"Yes" : L"No", ITEM_AUTO_DETECT, FALSE, ftp.m_bEnable);

	AddItem(GetString(STR_FTP_CLIENT), L"", ITEM_CLIENT_HEADER, TRUE, TRUE);
	swprintf(text, 80, L"%d", ftp.m_nClientMinPort);
	AddItem(GetString(STR_MIN_PORT), text, ITEM_CLIENT_MIN_PORT, FALSE, TRUE);
	swprintf(text, 80, L"%d", ftp.m_nClientMaxPort);
	AddItem(GetString(STR_MAX_PORT), text, ITEM_CLIENT_MAX_PORT, FALSE, TRUE);
	AddItem(GetString(STR_DETECT_PEERS), ftp.m_bClientDetectPeers ? L"Yes" : L"No", ITEM_CLIENT_DETECT_PEERS, FALSE,
	        TRUE);

	AddItem(GetString(STR_HTTP_CONNECTION), L"", ITEM_HTTP_HEADER, TRUE, TRUE);
	AddItem(GetString(STR_ENABLE_PROXY), net.m_bUseProxy ? L"Yes" : L"No", ITEM_PROXY_ENABLE, FALSE, TRUE);
	ToWide(net.m_strProxy, text, (int)net.m_strProxy.size() + 1, 80);
	AddItem(GetString(STR_PROXY), text, ITEM_PROXY, FALSE, net.m_bUseProxy);
	swprintf(text, 80, L"%d", net.m_nProxyPort);
	AddItem(GetString(STR_PORT), text, ITEM_PROXY_PORT, FALSE, net.m_bUseProxy);

	AddItem(GetString(STR_SAVE), L"", ITEM_SAVE_HEADER, TRUE, TRUE);
	AddItem(GetString(STR_SAVE), L"", ITEM_SAVE, FALSE, TRUE);
	AddItem(GetString(STR_RESET), L"(Cancel changes)", ITEM_RESET, FALSE, TRUE);
	AddItem(GetString(STR_EXIT), L"", ITEM_EXIT, FALSE, TRUE);
	ShowAddresses(FALSE);   // (the Automatic lines: what's in use)
	ClearChanged();
	return S_OK;
}

// 0x000BED3F
void CNetworkSetting::SetItemEnabled(int index, BOOL enabled)
{
	switch (index)
	{
	case 0:
		SetItemEnabled(ITEM_ENABLE, g_pSettings->m_network.m_bEnable);
		SetItemEnabled(ITEM_FTP_ENABLE, g_pSettings->m_ftp.m_bEnable);
		SetItemEnabled(ITEM_PROXY_ENABLE, g_pSettings->m_network.m_bUseProxy);
		break;
	case ITEM_ENABLE:
	{
		static const int lines[] = {ITEM_TYPE, ITEM_DNS_MODE, ITEM_PPPOE, ITEM_HOST_NAME, ITEM_ALT_MAC, ITEM_TEST,
		                            ITEM_AUTO_DETECT};
		for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
			m_items[lines[i]].m_bEnabled = enabled;
		SetItemEnabled(ITEM_TYPE, enabled && m_items[ITEM_TYPE].m_strValue == L"Manual");
		SetItemEnabled(ITEM_DNS_MODE, enabled && m_items[ITEM_DNS_MODE].m_strValue == L"Manual");
		SetItemEnabled(ITEM_PPPOE, enabled && m_items[ITEM_PPPOE].m_strValue == L"On");
		break;
	}
	case ITEM_TYPE:
		m_items[ITEM_IP].m_bEnabled = enabled;
		m_items[ITEM_SUBNET].m_bEnabled = enabled;
		m_items[ITEM_GATEWAY].m_bEnabled = enabled;
		break;
	case ITEM_DNS_MODE:
		m_items[ITEM_DNS1].m_bEnabled = enabled;
		m_items[ITEM_DNS2].m_bEnabled = enabled;
		break;
	case ITEM_PPPOE:
		m_items[ITEM_PPPOE_USER].m_bEnabled = enabled;
		m_items[ITEM_PPPOE_PASSWORD].m_bEnabled = enabled;
		m_items[ITEM_PPPOE_SERVICE].m_bEnabled = enabled;
		break;
	case ITEM_FTP_ENABLE:
		for (int i = ITEM_FTP_USER; i <= ITEM_FTP_BOOST; i++)
			m_items[i].m_bEnabled = enabled;
		break;
	case ITEM_PROXY_ENABLE:
		m_items[ITEM_PROXY].m_bEnabled = enabled;
		m_items[ITEM_PROXY_PORT].m_bEnabled = enabled;
		break;
	}
}

// 0x000C0107
void CNetworkSetting::ShowAddresses(BOOL current)
{
	// (Changed: the lines that are Automatic show what's in use; the Manual
	// ones keep what's set or typed. current: also the Manual ones' in-use
	// values, when switching one to Manual with nothing set.)
	static const int inUse[5] = {TEXT_IP, TEXT_SUBNET, TEXT_GATEWAY, TEXT_DNS1, TEXT_DNS2};
	// (In use: XNet's own account of it (the DHCP lease's gateway and DNS
	// servers too), else the skin's texts.)
	DWORD addresses[5];
	BOOL known = GetNetConfigInUse(addresses);
	BOOL manualIp = m_items[ITEM_TYPE].m_strValue == L"Manual";
	BOOL manualDns = m_items[ITEM_DNS_MODE].m_strValue == L"Manual";
	for (int i = 0; i < 5; i++)
	{
		CSettingItem &item = m_items[ITEM_IP + i];
		BOOL manual = i < 3 ? manualIp : manualDns;
		if (!manual || (current && item.m_strValue.size() == 0))
		{
			std::string text = known ? NetAddressText(addresses[i]) : std::string();
			std::wstring value = known ? std::wstring(text.begin(), text.end()) : std::wstring(GetSkinTextValue(inUse[i]));
			SetItemValue(&item, value.c_str(), manual);
		}
	}
}

// 0x000BEF1A
BOOL ValidateSettingValue(int index, wchar_t *text, char *message)
{
	// The range and the value put back on failure for each number line.
	unsigned minimum, maximum, fallback;
	const char *emptyMessage;
	const char *rangeMessage;
	switch (index)
	{
	case CNetworkSetting::ITEM_HOST_NAME:
		// (As the MS dashboard: printable, no spaces.)
		for (const wchar_t *c = text; c != NULL && *c != 0; c++)
		{
			if (*c <= 0x20 || *c > 0x7D)
			{
				sprintf(message, "A host name can't have spaces or special characters.");
				text[0] = 0;
				return FALSE;
			}
		}
		return TRUE;
	case CNetworkSetting::ITEM_FTP_PORT:
		minimum = 1;
		maximum = 0xFFFF;
		fallback = 21;
		emptyMessage = "FTP Port can not be empty.";
		rangeMessage = "%d is an invalid port for FTP Server.";
		break;
	case CNetworkSetting::ITEM_FTP_MAX_USERS:
		minimum = 1;
		maximum = 10;
		fallback = 2;
		emptyMessage = "Maximum number of FTP user can not be empty.";
		rangeMessage = "Maxumum number of users allowed is %d.";
		break;
	case CNetworkSetting::ITEM_FTP_MIN_PASV_PORT:
	case CNetworkSetting::ITEM_FTP_MAX_PASV_PORT:
		minimum = 1024;
		maximum = 0xFFFF;
		fallback = index == CNetworkSetting::ITEM_FTP_MIN_PASV_PORT ? 1024 : 0xFFFF;
		emptyMessage = "PASV Port can not be empty.";
		rangeMessage = "%d is an invalid port for PASV port.";
		break;
	case CNetworkSetting::ITEM_CLIENT_MIN_PORT:
	case CNetworkSetting::ITEM_CLIENT_MAX_PORT:
		minimum = 0;
		maximum = 0xFFFF;
		// Quirk: compares with the PASV line (17), so it's always 65535.
		fallback = index != CNetworkSetting::ITEM_FTP_MIN_PASV_PORT ? 0xFFFF : 0;
		emptyMessage = "Port can not be empty.";
		rangeMessage = "%d is an invalid port for port.";
		break;
	case CNetworkSetting::ITEM_PROXY_PORT:
		minimum = 1;
		maximum = 0xFFFF;
		fallback = 1081;
		emptyMessage = "HTTP Proxy Port can not be empty.";
		rangeMessage = "%d is an invalid port for HTTP Proxy address.";
		break;
	default:
		return TRUE;
	}

	if (text == NULL || wcslen(text) == 0)
	{
		sprintf(message, "%s", emptyMessage);
		swprintf(text, 100, L"%d", fallback);
		return FALSE;
	}
	unsigned value = (unsigned)_wtol(text);
	if (value >= minimum && value <= maximum)
		return TRUE;
	swprintf(text, 100, L"%d", fallback);
	sprintf(message, rangeMessage, value);
	return FALSE;
}

// 0x000CEC23
HRESULT CNetworkSetting::HandleInput(int *action, SGamepadState **pad)
{
	if (m_bClosed)
		return S_FALSE;

	if (m_bKeyboardOpen)
	{
		g_virtualKeyboard.ProcessInput(action);
		m_bKeyboardOpen = !g_virtualKeyboard.IsDone();
		if (m_bKeyboardOpen)
			return S_OK;
		if (g_virtualKeyboard.m_bCancelled == 0)
		{
			wchar_t text[260];
			char message[260];
			wcscpy(text, g_virtualKeyboard.GetText());
			if (ValidateSettingValue(m_nSelected, text, message))
			{
				// Numbers as checked; the text lines as typed.
				switch (m_nSelected)
				{
				case ITEM_PPPOE_PASSWORD:
					// (Kept here; the line shows stars.)
					m_strPppoePassword = StrFromWide(text);
					SetItemValue(&m_items[m_nSelected], m_strPppoePassword.size() != 0 ? L"**********" : L"", TRUE);
					m_items[m_nSelected].m_bChanged = TRUE;
					m_bModified = TRUE;
					break;
				case ITEM_ALT_MAC:
				{
					BYTE mac[6];
					std::string typed = StrFromWide(text);
					if (typed.size() == 0)
						SetItemValue(&m_items[m_nSelected], L"None", TRUE);
					else if (NetMacFromText(typed.c_str(), mac))
					{
						std::string shown = NetMacText(mac);
						SetItemValue(&m_items[m_nSelected], std::wstring(shown.begin(), shown.end()).c_str(), TRUE);
					}
					else
						ShowMessage("An alternate MAC address is 12 hex digits (0-9, A-F), and its second digit is "
						            "even (not a group address). Leave it empty for none.",
						            L"Invalid Value", MSGBOX_BUTTONS_OK);
					break;
				}
				case ITEM_FTP_PORT:
				case ITEM_FTP_MAX_USERS:
				case ITEM_FTP_MIN_PASV_PORT:
				case ITEM_FTP_MAX_PASV_PORT:
				case ITEM_CLIENT_MIN_PORT:
				case ITEM_CLIENT_MAX_PORT:
				case ITEM_PROXY_PORT:
					SetItemValue(&m_items[m_nSelected], text, TRUE);
					break;
				default:
					SetItemValue(&m_items[m_nSelected], g_virtualKeyboard.GetText(), TRUE);
					break;
				}
			}
			else
			{
				ShowMessage(message, L"Invalid Value", MSGBOX_BUTTONS_OK);
			}
		}
		if (g_virtualKeyboard.m_bNumeric != 0)
			g_virtualKeyboard.Open();
		g_virtualKeyboard.m_bNumeric = 0;
		return S_OK;
	}
	if (m_bIPEditorOpen)
	{
		m_pIPEditor->ProcessInput(action, pad);
		m_bIPEditorOpen = m_pIPEditor->m_bOpen;
		if (!m_bIPEditorOpen && !m_pIPEditor->m_bCancelled)
		{
			wchar_t address[24];
			m_pIPEditor->GetAddress(address);
			SetItemValue(&m_items[m_nSelected], address, TRUE);
		}
		return S_OK;
	}

	if (FAILED(CSettingsBase::HandleInput(action, pad)))
		return S_OK;
	if (m_bModified && m_bAskSave && Save())
	{
		m_bClosed = TRUE;
		m_bAskSave = FALSE;
		return S_OK;
	}

	CSettingItem item = m_items[m_nSelected];
	static DWORD s_dwNextRefresh = GetTickCount() + 3000;   // 0x0027A42C

	if (m_bTesting)
	{
		// (Not in the original.) The connection test takes the input: B
		// closes it (and stops it).
		UpdateTest();
		if (*action == INPUT_B || *action == INPUT_BACK || *action == INPUT_A)
		{
			if (*action == INPUT_A && m_nTestStep < TEST_STEPS)
				return S_OK;   // (A closes it once it's done)
			*action = INPUT_NONE;
			m_bTesting = FALSE;
			StopHostLookup();
			g_liveSession.StopServiceTest();
			PlaySound(m_pSoundSelect);
		}
		return S_OK;
	}

	switch (*action)
	{
	case INPUT_NONE:
	{
		// Every few seconds: the current address and link.
		if (s_dwNextRefresh >= GetTickCount())
			return S_OK;
		s_dwNextRefresh = GetTickCount() + 3000;
		// (Changed: the link as the sensor thread reads it; asking here held
		// the page for seconds at a time with no cable, which looked hung.)
		if (!SkinLinkIsUp())
		{
			SetItemValue(&m_items[ITEM_CURRENT_IP], L"No Link", FALSE);
			SetItemValue(&m_items[ITEM_LINK_STATUS], L"", FALSE);
			return S_OK;
		}
		SetItemValue(&m_items[ITEM_CURRENT_IP], GetSkinTextValue(TEXT_IP), FALSE);
		SetItemValue(&m_items[ITEM_LINK_STATUS], GetSkinTextValue(TEXT_LINKSTATUS), FALSE);
		// (The Automatic lines: what's in use.)
		ShowAddresses(FALSE);
		return S_OK;
	}

	case INPUT_A:
	case INPUT_START:
		break;

	case INPUT_X:
		// Clears the user, password or SYST.
		if (IsSelectedDisabled())
			return S_OK;
		if (item.m_nType == ITEM_FTP_USER || item.m_nType == ITEM_FTP_PASSWORD || item.m_nType == ITEM_FTP_SYST ||
		    item.m_nType == ITEM_PPPOE_USER || item.m_nType == ITEM_PPPOE_SERVICE || item.m_nType == ITEM_HOST_NAME)
			SetItemValue(&m_items[m_nSelected], L"", TRUE);
		else if (item.m_nType == ITEM_PPPOE_PASSWORD)
		{
			m_strPppoePassword.clear();
			SetItemValue(&m_items[m_nSelected], L"", TRUE);
		}
		else if (item.m_nType == ITEM_ALT_MAC)
			SetItemValue(&m_items[m_nSelected], L"None", TRUE);
		return S_OK;

	default:
		// (B/BACK is handled here too, the same as in the base class, which
		// has always used it.)
		return S_OK;
	}

	if (IsSelectedDisabled())
		return S_OK;
	CSettingItem *selected = &m_items[m_nSelected];
	const wchar_t *label = item.m_strLabel.c_str();
	const wchar_t *value = item.m_strValue.c_str();
	switch (item.m_nType)
	{
	case ITEM_TYPE:
	case ITEM_DNS_MODE:
	{
		// Automatic / Manual. (Changed: the address and the DNS servers
		// each, as the MS dashboard; the original's DHCP / Static was both.)
		BOOL manual = _wcsicmp(value, L"Manual") != 0;
		SetItemValue(selected, manual ? L"Manual" : L"Automatic", TRUE);
		SetItemEnabled(item.m_nType, manual);
		ShowAddresses(TRUE);
		break;
	}
	case ITEM_PPPOE:
	{
		BOOL on = _wcsicmp(value, L"On") != 0;
		SetItemValue(selected, on ? L"On" : L"Off", TRUE);
		SetItemEnabled(ITEM_PPPOE, on);
		break;
	}
	case ITEM_PPPOE_USER:
		OpenKeyboard(label, value, FALSE, 63, 0);
		break;
	case ITEM_PPPOE_PASSWORD:
	{
		std::wstring password(m_strPppoePassword.begin(), m_strPppoePassword.end());
		OpenKeyboard(label, password.c_str(), TRUE, 63, 0);
		break;
	}
	case ITEM_PPPOE_SERVICE:
	case ITEM_HOST_NAME:
		OpenKeyboard(label, value, FALSE, 39, 0);
		break;
	case ITEM_ALT_MAC:
		OpenKeyboard(L"Alternate MAC (12 hex digits, empty for none)", _wcsicmp(value, L"None") == 0 ? L"" : value,
		             FALSE, 12, 0);
		break;
	case ITEM_TEST:
		StartTest();
		break;

	case ITEM_IP:
	case ITEM_SUBNET:
	case ITEM_GATEWAY:
	case ITEM_DNS1:
	case ITEM_DNS2:
	case ITEM_PROXY:
		ShowIPEditor(value, label);
		break;

	case ITEM_ENABLE:
	case ITEM_FTP_ENABLE:
	case ITEM_PROXY_ENABLE:
		SetItemEnabled(item.m_nType, item.m_strValue == L"No");
		// fall through
	case ITEM_FTP_ALLOW_ANON:
	case ITEM_FTP_BOOST:
	case ITEM_AUTO_DETECT:
	case ITEM_CLIENT_DETECT_PEERS:
		SetItemValue(selected, item.m_strValue != L"Yes" ? L"Yes" : L"No", TRUE);
		break;

	case ITEM_FTP_USER:
	case ITEM_FTP_PASSWORD:
		OpenKeyboard(label, value, FALSE, 15, 0);
		break;
	case ITEM_FTP_SYST:
		OpenKeyboard(label, value, FALSE, 40, 0);
		break;
	case ITEM_FTP_MAX_USERS:
		OpenKeyboard(label, value, FALSE, 2, 1);
		break;
	case ITEM_FTP_PORT:
	case ITEM_FTP_MIN_PASV_PORT:
	case ITEM_FTP_MAX_PASV_PORT:
	case ITEM_CLIENT_MIN_PORT:
	case ITEM_CLIENT_MAX_PORT:
	case ITEM_PROXY_PORT:
		OpenKeyboard(label, value, FALSE, 5, 1);
		break;

	case ITEM_SAVE:
		if (m_bModified)
			Save();
		else
			m_bClosed = TRUE;
		break;
	case ITEM_RESET:
		RevertChanges();
		SetItemEnabled(0, TRUE);
		break;
	case ITEM_EXIT:
		AskToSave();
		break;

	default:
		return S_OK;
	}
	PlaySound(m_pSoundSelect);
	return S_OK;
}

// One line of the Network page as it's saved: <parent> (under <Settings>),
// optionally its child <child>, and the message when that can't be made.
struct SNetworkSaveTarget
{
	int type;
	const char *parent;
	const char *child;          // NULL: an attribute of parent
	const char *error;
};

static const SNetworkSaveTarget s_saveTargets[] = {
	{ CNetworkSetting::ITEM_ENABLE, "Network", NULL, "Unable to set Enable value for Networking. Error Code: %d" },
	{ CNetworkSetting::ITEM_TYPE, "Network", NULL, "Unable to set Networking Type. Error Code: %d" },
	{ CNetworkSetting::ITEM_IP, "Network", "IP", "Unable to set IP Address: %d" },
	{ CNetworkSetting::ITEM_SUBNET, "Network", "Subnet", "Unable to set Subnet mask: %d" },
	{ CNetworkSetting::ITEM_GATEWAY, "Network", "Gateway", "Unable to set Default Gateway: %d" },
	{ CNetworkSetting::ITEM_DNS1, "Network", "DNS1", "Unable to set Primary DNS Server: %d" },
	{ CNetworkSetting::ITEM_DNS2, "Network", "DNS2", "Unable to set Secondary DNS Server: %d" },
	{ CNetworkSetting::ITEM_AUTO_DETECT, "Network", "AutoDetect", "Unable to set Auto-Detect settings: %d" },
	{ CNetworkSetting::ITEM_CLIENT_MIN_PORT, "FTPClient", NULL, "Unable to set Port: %d" },
	{ CNetworkSetting::ITEM_CLIENT_MAX_PORT, "FTPClient", NULL, "Unable to set Port: %d" },
	// Quirk: the FTP server's message.
	{ CNetworkSetting::ITEM_CLIENT_DETECT_PEERS, "FTPClient", NULL,
	  "Unable to set Enable value for FTP Server. Error Code: %d" },
	{ CNetworkSetting::ITEM_FTP_ENABLE, "FTP", NULL, "Unable to set Enable value for FTP Server. Error Code: %d" },
	{ CNetworkSetting::ITEM_FTP_USER, "FTP", "User", "Unable to set FTP User: %d" },
	{ CNetworkSetting::ITEM_FTP_PASSWORD, "FTP", "Password", "Unable to set FTP Password: %d" },
	{ CNetworkSetting::ITEM_FTP_PORT, "FTP", "Port", "Unable to set FTP Port: %d" },
	{ CNetworkSetting::ITEM_FTP_MAX_USERS, "FTP", "MaxUsers", "Unable to set FTP Maximum Number of User: %d" },
	{ CNetworkSetting::ITEM_FTP_ALLOW_ANON, "FTP", "AllowAnon", "Unable to set FTP Maximum Number of User: %d" },
	{ CNetworkSetting::ITEM_FTP_BOOST, "FTP", "Boost", "Unable to set Boost settings: %d" },
	{ CNetworkSetting::ITEM_FTP_MIN_PASV_PORT, "FTP", "MinPASVPort", "Unable to set FTP PASV Port: %d" },
	{ CNetworkSetting::ITEM_FTP_MAX_PASV_PORT, "FTP", "MaxPASVPort", "Unable to set FTP PASV Port: %d" },
	// Quirk: the password's message.
	{ CNetworkSetting::ITEM_FTP_SYST, "FTP", "SYST", "Unable to set FTP Password: %d" },
	{ CNetworkSetting::ITEM_PROXY_ENABLE, "HTTP", NULL, "Unable to set Enable value for HTTP Proxy. Error Code: %d" },
	{ CNetworkSetting::ITEM_PROXY, "HTTP", NULL, "Unable to set HTTP Proxy address: %d" },
	{ CNetworkSetting::ITEM_PROXY_PORT, "HTTP", NULL, "Unable to set HTTP Proxy Port: %d" },
};

// 0x000C66FD
BOOL CNetworkSetting::Save()
{
	BOOL ok = TRUE;
	BOOL changed = FALSE;
	BOOL needRestart = FALSE;
	char message[100];
	if (!m_bModified)
		return TRUE;

	std::string text;
	g_config.m_pCurrent = &g_config.m_root;
	CXmlElement *settings = g_config.FindElement(&g_config.m_root, "Settings");
	if (settings == NULL)
	{
		StrFormatBuf(message, sizeof(message), GetStringA(STR_MSG_SETTING_NOCONFIG), STR_MSG_SETTING_NOCONFIG);
		ShowMessage(message, GetString(STR_ERROR), MSGBOX_BUTTONS_OK);
		return FALSE;
	}

	SNetworkSettings &net = g_pSettings->m_network;
	SFTPSettings &ftp = g_pSettings->m_ftp;
	for (std::vector<CSettingItem>::iterator it = m_items.begin(); it != m_items.end() && ok; ++it)
	{
		if (!it->m_bChanged || !it->m_bVisible || !it->m_bEnabled || it->m_bHeader)
			continue;
		const SNetworkSaveTarget *target = NULL;
		for (size_t i = 0; i < sizeof(s_saveTargets) / sizeof(s_saveTargets[0]); i++)
		{
			if (s_saveTargets[i].type == it->m_nType)
				target = &s_saveTargets[i];
		}
		if (target == NULL)
			continue;

		CXmlElement *parent = g_config.FindElement(settings, target->parent);
		CXmlElement *element = NULL;
		if (GetOrAddChildElement(target->parent, settings, &parent))
		{
			element = parent;
			if (target->child != NULL)
			{
				element = parent->FindFirstChild(target->child);
				if (!GetOrAddChildElement(target->child, parent, &element))
					element = NULL;
			}
		}
		if (element == NULL)
		{
			sprintf(message, target->error, GetLastError());
			ok = FALSE;
			continue;
		}

		const wchar_t *value = it->m_strValue.c_str();
		switch (it->m_nType)
		{
		case ITEM_ENABLE:
			net.m_bEnable = !IsNoW(value);
			element->SetAttribute("Enable", net.m_bEnable ? "Yes" : "No");
			changed = needRestart = TRUE;
			break;
		case ITEM_TYPE:
			// (Changed: the Xbox's own settings from now on (they're saved
			// and applied below), not Config.xml's at every start.)
			net.m_bDHCP = _wcsicmp(value, L"Automatic") == 0;
			net.m_bUseXbox = TRUE;
			element->SetAttribute("Type", "Xbox");
			changed = TRUE;
			break;
		case ITEM_IP:
		case ITEM_SUBNET:
		case ITEM_GATEWAY:
		case ITEM_DNS1:
		case ITEM_DNS2:
		{
			std::string *strings[] = { &net.m_strIP, &net.m_strSubnet, &net.m_strGateway, &net.m_strDNS1,
			                           &net.m_strDNS2 };
			text = StrFromWide(value);
			element->SetValue(text.c_str());
			changed = TRUE;   // (applied below, without a restart)
			*strings[it->m_nType - ITEM_IP] = text;
			break;
		}
		case ITEM_AUTO_DETECT:
			net.m_bAutoDetect = !IsNoW(value);
			element->SetValue(net.m_bAutoDetect ? "Yes" : "No");
			changed = TRUE;
			break;
		case ITEM_CLIENT_MIN_PORT:
		case ITEM_CLIENT_MAX_PORT:
			text = StrFromWide(value);
			element->SetAttribute(it->m_nType == ITEM_CLIENT_MIN_PORT ? "MinPort" : "MaxPort", text.c_str());
			changed = TRUE;
			if (it->m_nType == ITEM_CLIENT_MIN_PORT)
				ftp.m_nClientMinPort = _wtol(value);
			else
				ftp.m_nClientMaxPort = _wtol(value);
			break;
		case ITEM_CLIENT_DETECT_PEERS:
			ftp.m_bClientDetectPeers = !IsNoW(value);
			element->SetAttribute("DetectPeer", ftp.m_bClientDetectPeers ? "Yes" : "No");
			changed = TRUE;
			break;
		case ITEM_FTP_ENABLE:
			ftp.m_bEnable = !IsNoW(value);
			element->SetAttribute("Enable", ftp.m_bEnable ? "Yes" : "No");
			changed = needRestart = TRUE;
			break;
		case ITEM_FTP_USER:
		case ITEM_FTP_PASSWORD:
			text = StrFromWide(value);
			element->SetValue(text.c_str());
			changed = needRestart = TRUE;
			if (it->m_nType == ITEM_FTP_USER)
				ftp.m_strUser = text;
			else
				ftp.m_strPassword = text;
			break;
		case ITEM_FTP_PORT:
		case ITEM_FTP_MAX_USERS:
			text = StrFromWide(value);
			element->SetValue(text.c_str());
			changed = needRestart = TRUE;
			if (it->m_nType == ITEM_FTP_PORT)
				ftp.m_nPort = _wtol(value);
			else
				ftp.m_nMaxUsers = _wtol(value);
			break;
		case ITEM_FTP_ALLOW_ANON:
			ftp.m_bAllowAnon = !IsNoW(value);
			element->SetValue(ftp.m_bAllowAnon ? "Yes" : "No");
			changed = needRestart = TRUE;
			break;
		case ITEM_FTP_BOOST:
			ftp.m_bBoost = !IsNoW(value);
			element->SetValue(ftp.m_bBoost ? "Yes" : "No");
			changed = TRUE;
			g_ftpServer.m_bBoost = ftp.m_bBoost;   // applies right away
			break;
		case ITEM_FTP_MIN_PASV_PORT:
		case ITEM_FTP_MAX_PASV_PORT:
			text = StrFromWide(value);
			element->SetValue(text.c_str());
			changed = TRUE;
			if (it->m_nType == ITEM_FTP_MIN_PASV_PORT)
				ftp.m_nMinPasvPort = _wtol(value);
			else
				ftp.m_nMaxPasvPort = _wtol(value);
			break;
		case ITEM_FTP_SYST:
			text = StrFromWide(value);
			element->SetValue(text.c_str());
			changed = TRUE;
			ftp.m_strSyst = text;
			g_ftpServer.SetSyst(ftp.m_strSyst.c_str());   // applies right away
			break;
		case ITEM_PROXY_ENABLE:
			net.m_bUseProxy = !IsNoW(value);
			element->SetAttribute("UseProxy", net.m_bUseProxy ? "Yes" : "No");
			changed = needRestart = TRUE;
			break;
		case ITEM_PROXY:
			text = StrFromWide(value);
			element->SetAttribute("Proxy", text.c_str());
			changed = TRUE;
			net.m_strProxy = text;
			break;
		case ITEM_PROXY_PORT:
			text = StrFromWide(value);
			element->SetAttribute("Port", text.c_str());
			changed = needRestart = TRUE;
			net.m_nProxyPort = _wtol(value);
			break;
		}
	}
	// (Not in the original.) The Xbox's network settings, as the MS
	// dashboard keeps them: saved (signed) and applied at once, and
	// Config.xml told to leave them alone at startup.
	BOOL network = FALSE;
	for (int i = ITEM_TYPE; i <= ITEM_ALT_MAC; i++)
		network |= m_items[i].m_bChanged && !m_items[i].m_bHeader;
	if (ok && network)
	{
		if (!SaveXboxSettings())
		{
			sprintf(message, "Unable to save the Xbox's network settings.");
			ok = FALSE;
		}
		CXmlElement *element = g_config.FindElement(settings, "Network");
		if (element != NULL || GetOrAddChildElement("Network", settings, &element))
		{
			element->SetAttribute("Type", "Xbox");
			net.m_bUseXbox = TRUE;
			net.m_bDHCP = m_items[ITEM_TYPE].m_strValue == L"Automatic";
		}
		changed = TRUE;
	}
	return FinishSave(ok, message, changed, needRestart);
}

void CNetworkSetting::ConfigFromItems(XNetConfigParams *config)
{
	*config = m_config;
	// Each line Automatic/Manual, its addresses kept either way (as the MS
	// dashboard: switching back to Manual finds them again).
	config->flags &= ~(XNET_CONFIG_STATIC_IP | XNET_CONFIG_MANUAL_DNS | XNET_CONFIG_PPPOE);
	if (m_items[ITEM_TYPE].m_strValue == L"Manual")
	{
		config->flags |= XNET_CONFIG_STATIC_IP;
		config->v2Ip = NetAddressFromText(StrFromWide(m_items[ITEM_IP].m_strValue.c_str()).c_str());
		config->v2Subnet = NetAddressFromText(StrFromWide(m_items[ITEM_SUBNET].m_strValue.c_str()).c_str());
		config->v2Gateway = NetAddressFromText(StrFromWide(m_items[ITEM_GATEWAY].m_strValue.c_str()).c_str());
	}
	if (m_items[ITEM_DNS_MODE].m_strValue == L"Manual")
	{
		config->flags |= XNET_CONFIG_MANUAL_DNS;
		config->v2Dns1 = NetAddressFromText(StrFromWide(m_items[ITEM_DNS1].m_strValue.c_str()).c_str());
		config->v2Dns2 = NetAddressFromText(StrFromWide(m_items[ITEM_DNS2].m_strValue.c_str()).c_str());
	}
	if (m_items[ITEM_PPPOE].m_strValue == L"On")
		config->flags |= XNET_CONFIG_PPPOE;
	std::string text = StrFromWide(m_items[ITEM_PPPOE_USER].m_strValue.c_str());
	memset(config->pppoeUser, 0, sizeof(config->pppoeUser));
	strncpy(config->pppoeUser, text.c_str(), sizeof(config->pppoeUser) - 1);
	memset(config->pppoePassword, 0, sizeof(config->pppoePassword));
	strncpy(config->pppoePassword, m_strPppoePassword.c_str(), sizeof(config->pppoePassword) - 1);
	text = StrFromWide(m_items[ITEM_PPPOE_SERVICE].m_strValue.c_str());
	memset(config->pppoeService, 0, sizeof(config->pppoeService));
	strncpy(config->pppoeService, text.c_str(), sizeof(config->pppoeService) - 1);
	text = StrFromWide(m_items[ITEM_HOST_NAME].m_strValue.c_str());
	memset(config->hostName, 0, sizeof(config->hostName));
	strncpy(config->hostName, text.c_str(), sizeof(config->hostName) - 1);
	text = StrFromWide(m_items[ITEM_ALT_MAC].m_strValue.c_str());
	if (!NetMacFromText(text.c_str(), config->alternateMac))
		memset(config->alternateMac, 0, sizeof(config->alternateMac));
}

BOOL CNetworkSetting::SaveXboxSettings()
{
	XNetConfigParams config;
	ConfigFromItems(&config);
	if (!SaveXboxNetConfig(&config))
		return FALSE;
	m_config = config;
	XNetLoadConfigParams(&g_netConfig);
	ApplyXboxNetConfig(&config);   // (at once, as the MS dashboard)
	return TRUE;
}

// ---- The connection test (not in the original) -----------------------------
//
// As the MS online dashboard's network status screen: four lines, each
// tested in turn, the first that fails with what to do about it.
//   Cable: the link (XNetGetEthernetLinkStatus).
//   IP Settings: the page's settings saved and applied (XNetConfig), and
//     XNetGetConfigStatus until it's done (30 seconds at most).
//   DNS: DNS servers known, and Xbox Live's sign-in server (macs.xbox.com)
//     found with them. (The MS dashboard only checks there are DNS servers
//     and learns the rest from the logon; looking it up says plainly that
//     it's the DNS that doesn't know Xbox Live, which is what an Xbox Live
//     service's DNS servers fix.)
//   Xbox Live: the machine logs on (no account), as the MS dashboard's test.

static const wchar_t *const s_testLines[] = {L"Cable", L"IP Settings", L"DNS", L"Xbox Live"};

void CNetworkSetting::StartTest()
{
	m_bTesting = TRUE;
	m_nTestStep = 0;
	m_bTestStepStarted = FALSE;
	m_strTestHelp.clear();
	for (int i = 0; i < TEST_STEPS; i++)
	{
		m_testState[i] = TEST_NOT_RUN;
		m_testDetail[i].clear();
	}
}

void CNetworkSetting::UpdateTest()
{
	if (m_nTestStep >= TEST_STEPS)
		return;
	int step = m_nTestStep;
	if (!m_bTestStepStarted)
	{
		m_bTestStepStarted = TRUE;
		m_dwTestStart = GetTickCount();
		m_testState[step] = TEST_RUNNING;
		if (step == TEST_IP)
		{
			// The settings as the page shows them, saved and applied.
			if (!SaveXboxSettings())
			{
				m_testState[step] = TEST_FAILED;
				m_testDetail[step] = L"Not saved";
				m_strTestHelp = L"The network settings couldn't be saved.";
				m_nTestStep = TEST_STEPS;
				return;
			}
			// (The page stays changed: leaving it still saves Config.xml.)
		}
		else if (step == TEST_DNS)
		{
			// (The machine account service's name, asked of the DNS servers
			// set, as the client asks it.)
			LiveDnsStart("MACS.XBOXLIVE.COM");
		}
		else if (step == TEST_LIVE)
		{
			g_liveSession.StartServiceTest();
		}
	}
	DWORD elapsed = GetTickCount() - m_dwTestStart;
	int result = 0;   // 1 passed, -1 failed
	switch (step)
	{
	case TEST_CABLE:
		// (The sensor thread's reading: up to 5 seconds for its first.)
		if (SkinLinkIsUp())
			result = 1;
		else if (elapsed > 5000)
		{
			result = -1;
			m_testDetail[step] = L"Check cables";
			m_strTestHelp = L"Make sure the network cable is plugged in to the Xbox and to your modem or router.";
		}
		break;
	case TEST_IP:
	{
		SNetConfigStatus status;
		int done = PollNetConfig(&status);
		if (done > 0)
		{
			result = 1;
			// (The address in use: XNet's account, else the dash's.)
			std::string ip = status.ip != 0 ? NetAddressText(status.ip) : GetIPAddressString();
			m_testDetail[step] = std::wstring(ip.begin(), ip.end());
		}
		else if (done < 0 || elapsed > 30000)
		{
			result = -1;
			if (status.flags & NETCFG_STATUS_NO_LINK)
				m_testDetail[step] = L"No link";
			else if (status.flags & NETCFG_STATUS_STATIC_IP_IN_USE)
				m_testDetail[step] = L"Address in use";
			else if (status.flags & NETCFG_STATUS_BAD_MAC)
				m_testDetail[step] = L"Bad MAC address";
			else
				m_testDetail[step] = L"IP not confirmed";
			if (m_items[ITEM_PPPOE].m_strValue == L"On")
				m_strTestHelp = L"Check the PPPoE user name, password and service name your provider gave you.";
			else if (m_items[ITEM_TYPE].m_strValue == L"Manual")
				m_strTestHelp = L"Check the IP address, subnet mask and gateway, or set IP Address to Automatic.";
			else
				m_strTestHelp = L"No address came from your router (DHCP). Restart the router, or set the address by "
				                L"hand.";
		}
		break;
	}
	case TEST_DNS:
	{
		uint32_t address = 0;
		int found = LiveDnsPoll(&address);
		if (found > 0)
		{
			result = 1;
			m_testDetail[step] = L"Xbox Live found";
		}
		else if (found < 0 || elapsed > 15000)
		{
			result = -1;
			if (m_testDetail[step].size() == 0)
				m_testDetail[step] = L"Xbox Live not found";
			m_strTestHelp = L"The DNS servers don't know Xbox Live. Set DNS Servers to Manual with an Xbox Live "
			                L"service's (such as Insignia's), then test again.";
		}
		break;
	}
	case TEST_LIVE:
	{
		HRESULT hr = S_OK;
		int connected = g_liveSession.PollServiceTest(&hr);
		if (connected > 0)
		{
			result = 1;
			m_testDetail[step] = L"Connected";
			m_strTestHelp = L"Your Xbox is connected to Xbox Live.";
		}
		else if (connected < 0 || elapsed > 60000)
		{
			result = -1;
			g_liveSession.StopServiceTest();
			m_testDetail[step] = L"Not connected";
			m_strTestHelp = g_liveSession.ResultText(connected < 0 ? hr : (HRESULT)0x80151001L);
		}
		break;
	}
	}
	if (result == 0)
		return;
	if (step == TEST_DNS)
		LiveDnsStop();
	m_testState[step] = result > 0 ? TEST_PASSED : TEST_FAILED;
	m_bTestStepStarted = FALSE;
	m_nTestStep = result > 0 ? step + 1 : TEST_STEPS;
	if (result > 0)
		PlaySound(m_pSoundMove);
}

HRESULT CNetworkSetting::Render()
{
	HRESULT hr = CSettingsBase::Render();
	if (!m_bTesting || m_pFont == NULL)
		return hr;
	// A box over the page: the four lines, each with its state, then what
	// to do about a failure.
	float width = 440.0f, height = 230.0f;
	float x = (640.0f - width) * 0.5f, y = (480.0f - height) * 0.5f;
	ScaleToScreen(&x, &width, &y, &height, TRUE);
	DrawBevelBox(x, y, width, height, g_colorScheme.DIALOG_BORDERCOLOR, g_colorScheme.DIALOG_BACKCOLOR, 1.0f, 1);
	float lineHeight = m_pFont->m_fFontHeight * m_pFont->m_fScaleFactorY;
	float textX = x + 14.0f;
	float textY = y + 10.0f;
	m_pFont->DrawText(textX, textY, g_colorScheme.CAPTION_TEXTCOLOR, L"Test Connection", 0, 0.0f);
	textY += lineHeight + 10.0f;
	float valueX = x + width * 0.45f;
	for (int i = 0; i < TEST_STEPS; i++)
	{
		const wchar_t *state;
		DWORD color = g_colorScheme.DIALOG_TEXTCOLOR;
		switch (m_testState[i])
		{
		case TEST_RUNNING:
			state = (GetTickCount() / 400) % 2 ? L"Testing..." : L"Testing";
			color = g_colorScheme.OPTION_ACTIVETEXTCOLOR;
			break;
		case TEST_PASSED:
			state = L"OK";
			color = 0xFF40E040;
			break;
		case TEST_FAILED:
			state = L"Failed";
			color = 0xFFFF5040;
			break;
		default:
			state = L"-";
			break;
		}
		m_pFont->DrawText(textX, textY, g_colorScheme.DIALOG_TEXTCOLOR, s_testLines[i], 0, 0.0f);
		std::wstring shown = state;
		if (m_testDetail[i].size() != 0 && m_testState[i] != TEST_NOT_RUN && m_testState[i] != TEST_RUNNING)
			shown += L": " + m_testDetail[i];
		m_pFont->DrawText(valueX, textY, color, shown.c_str(), XBFONT_TRUNCATED, x + width - 10.0f - valueX);
		textY += lineHeight + 6.0f;
	}
	textY += 6.0f;
	if (m_strTestHelp.size() != 0)
	{
		// (Wrapped by words over two lines at most.)
		std::wstring help = m_strTestHelp;
		float room = width - 28.0f;
		for (int line = 0; line < 3 && help.size() != 0; line++)
		{
			size_t cut = help.size();
			while (cut > 0 && m_pFont->GetTextWidth(help.substr(0, cut).c_str()) > room)
			{
				size_t space = help.rfind(L' ', cut - 1);
				cut = space == std::wstring::npos ? cut - 1 : space;
			}
			if (cut == 0)
				cut = help.size();
			m_pFont->DrawText(textX, textY, g_colorScheme.OPTION_ACTIVETEXTCOLOR, help.substr(0, cut).c_str(), 0, 0.0f);
			textY += lineHeight + 2.0f;
			help = cut < help.size() ? help.substr(cut + 1) : std::wstring();
		}
	}
	m_pFont->DrawText(x + width - 14.0f, y + height - 10.0f - lineHeight, g_colorScheme.DIALOG_TEXTCOLOR,
	                  m_nTestStep >= TEST_STEPS ? L"A/B: Close" : L"B: Cancel", XBFONT_RIGHT, 0.0f);
	return hr;
}
