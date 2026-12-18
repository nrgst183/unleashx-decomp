// (Not in the original.) The Xbox's own network settings: see NetConfig.h.
//
// The layout and the rules are the MS online dashboard's (5960/5971), read
// from its code:
//   - the flags (+0x40, a WORD): 1 the alternate MAC (+0x42, set whenever an
//     address is there), 2 PPPoE, 4 the IP address set by hand (+0x48 IP,
//     +0x4C subnet, +0x50 gateway), 8 the DNS servers set by hand (+0x54,
//     +0x58). Neither 2 nor 4: DHCP, which sends the host name (+0x5C);
//   - PPPoE's user name (+0x84), password (+0xC4) and service name
//     (+0x12C), ASCII;
//   - each change saved at once, only the V2 block (the V1 one isn't used);
//   - saving signs the block: an HMAC-SHA1 keyed with XboxHDKey over
//     +0x3C..+0x1EB followed by the tag 'XBV2', at +0x28, and the tags
//     'XBV2' (+0x3C) and 'XBCP' (+0x1E8). The MS network library (the MS
//     dashboard's, the online dashboard's, the games') checks it when it
//     starts and wipes the block if it's wrong; RXDK's doesn't write it, so
//     it's computed here (tested against a block the MS dashboard wrote);
//   - settings apply with XNetConfig(settings, 0), and XNetGetConfigStatus
//     reports how it went. No restart.
#include "NetConfig.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../common/XboxKernel.h"
#include "Network.h"

// (The layout, checked.)
typedef char NetConfigCheck1[offsetof(XNetConfigParams, hmac) == 0x28 ? 1 : -1];
typedef char NetConfigCheck2[offsetof(XNetConfigParams, flags) == 0x40 ? 1 : -1];
typedef char NetConfigCheck3[offsetof(XNetConfigParams, v2Ip) == 0x48 ? 1 : -1];
typedef char NetConfigCheck4[offsetof(XNetConfigParams, hostName) == 0x5C ? 1 : -1];
typedef char NetConfigCheck5[offsetof(XNetConfigParams, pppoeService) == 0x12C ? 1 : -1];
typedef char NetConfigCheck6[offsetof(XNetConfigParams, sectorTag) == 0x1E8 ? 1 : -1];
typedef char NetConfigCheck7[sizeof(XNetConfigParams) == 0x6EC ? 1 : -1];

#if !defined(UX_WIN32) && defined(__clang__)
extern "C" int __stdcall XNetConfig(const XNetConfigParams *config, DWORD flags);
extern "C" int __stdcall XNetGetConfigStatus(SNetConfigStatus *status);

static XNDNS *s_pLookup = NULL;

BOOL StartHostLookup(const char *host)
{
	StopHostLookup();
	if (!g_bNetworkStarted)
		return FALSE;   // (no XNet yet: its calls would crash)
	return XNetDnsLookup(host, NULL, &s_pLookup) == 0 && s_pLookup != NULL;
}

int PollHostLookup(DWORD *address)
{
	if (s_pLookup == NULL)
		return -1;
	if (s_pLookup->iStatus == WSAEINPROGRESS)
		return 0;
	if (s_pLookup->iStatus != 0 || s_pLookup->cina == 0)
		return -1;
	*address = s_pLookup->aina[0].s_addr;
	return 1;
}

void StopHostLookup()
{
	if (s_pLookup != NULL)
	{
		XNetDnsRelease(s_pLookup);
		s_pLookup = NULL;
	}
}
#else
BOOL StartHostLookup(const char *)
{
	return FALSE;
}
int PollHostLookup(DWORD *)
{
	return -1;
}
void StopHostLookup()
{
}
// (No Xbox network settings off the Xbox.)
static int XNetConfig(const XNetConfigParams *, DWORD)
{
	return -1;
}
static int XNetGetConfigStatus(SNetConfigStatus *status)
{
	memset(status, 0, sizeof(*status));
	status->flags = NETCFG_STATUS_DONE | NETCFG_STATUS_FAILED;
	return 0;
}
#endif

static void ComputeHmac(const XNetConfigParams *config, BYTE *digest)
{
	DWORD tag = XNET_CONFIG_V2_TAG;
	XcHMAC(XboxHDKey, 16, (BYTE *)config + 0x3C, 0x1E8 + 4 - 0x3C, (BYTE *)&tag, 4, digest);
}

BOOL LoadXboxNetConfig(XNetConfigParams *config)
{
	memset(config, 0, sizeof(*config));
	XNetLoadConfigParams(config);
	if (config->v2Tag != XNET_CONFIG_V2_TAG)
	{
		// (A V1 block: the V2 one starts from it, as the MS dashboard's
		// first save does.)
		BYTE *start = (BYTE *)config + 0x3C;
		memset(start, 0, 0x1E8 - 0x3C);
		config->v2Tag = XNET_CONFIG_V2_TAG;
		if (config->v1Ip != 0 && config->v1Ip != 0xFFFFFFFF)
		{
			config->v2Ip = config->v1Ip;
			config->v2Subnet = config->v1Subnet;
			config->v2Gateway = config->v1Gateway;
			config->flags |= XNET_CONFIG_STATIC_IP;
		}
		if (config->v1Dns1 != 0 && config->v1Dns1 != 0xFFFFFFFF)
		{
			config->v2Dns1 = config->v1Dns1;
			config->v2Dns2 = config->v1Dns2;
			config->flags |= XNET_CONFIG_MANUAL_DNS;
		}
	}
	return TRUE;
}

BOOL XboxNetConfigSigned(const XNetConfigParams *config)
{
	BYTE digest[20];
	ComputeHmac(config, digest);
	return memcmp(digest, config->hmac, sizeof(digest)) == 0;
}

BOOL SaveXboxNetConfig(XNetConfigParams *config)
{
	BOOL mac = FALSE;
	for (int i = 0; i < 6; i++)
		mac |= config->alternateMac[i] != 0;
	if (mac)
		config->flags |= XNET_CONFIG_MAC;
	else
		config->flags &= ~XNET_CONFIG_MAC;
	// (As the MS dashboard: no addresses, not set by hand; no PPPoE user,
	// password or service, no PPPoE.)
	if (config->v2Ip == 0 && config->v2Subnet == 0 && config->v2Gateway == 0)
		config->flags &= ~XNET_CONFIG_STATIC_IP;
	if (config->v2Dns1 == 0 && config->v2Dns2 == 0)
		config->flags &= ~XNET_CONFIG_MANUAL_DNS;
	if (config->pppoeUser[0] == 0 && config->pppoePassword[0] == 0 && config->pppoeService[0] == 0)
		config->flags &= ~XNET_CONFIG_PPPOE;
	config->v2Tag = XNET_CONFIG_V2_TAG;
	config->sectorTag = XNET_CONFIG_SECTOR_TAG;
	ComputeHmac(config, config->hmac);
	XNetSaveConfigParams(config);
	// (Its result isn't the same in every XNet: read it back to know.)
	XNetConfigParams check;
	memset(&check, 0, sizeof(check));
	XNetLoadConfigParams(&check);
	return memcmp((BYTE *)&check + 0x28, (BYTE *)config + 0x28, 0x1EC - 0x28) == 0;
}

// (These need XNet started (g_bNetworkStarted): before, its calls crash.)
BOOL ApplyXboxNetConfig(const XNetConfigParams *config)
{
	if (!g_bNetworkStarted)
		return FALSE;
	return XNetConfig(config, 0) == 0;
}

BOOL GetNetConfigInUse(DWORD *addresses)
{
	if (!g_bNetworkStarted)
		return FALSE;
	SNetConfigStatus status;
	memset(&status, 0, sizeof(status));
	XNetGetConfigStatus(&status);
	if ((status.flags & NETCFG_STATUS_DONE) && !(status.flags & NETCFG_STATUS_FAILED) && status.ip != 0)
	{
		addresses[0] = status.ip;
		addresses[1] = status.subnet;
		addresses[2] = status.gateway;
		addresses[3] = status.dns1;
		addresses[4] = status.dns2;
		return TRUE;
	}
	// (RXDK's XNet reports only that it's done, without the addresses: then
	// the settings set by hand, and the DHCP lease XNet keeps in the block:
	// +0x160 the address, +0x164 the subnet mask, +0x16C the gateways and
	// +0x17C the DNS servers (4 each).)
	XNetConfigParams config;
	memset(&config, 0, sizeof(config));
	XNetLoadConfigParams(&config);
	return NetConfigInUseFrom(&config, addresses);
}

BOOL NetConfigInUseFrom(const XNetConfigParams *config, DWORD *addresses)
{
	const BYTE *block = (const BYTE *)config;
	DWORD leaseIp = *(const DWORD *)(block + 0x160);
	BOOL v2 = config->v2Tag == XNET_CONFIG_V2_TAG;
	BOOL staticIp = v2 && (config->flags & XNET_CONFIG_STATIC_IP);
	BOOL manualDns = v2 && (config->flags & XNET_CONFIG_MANUAL_DNS);
	if (!staticIp && leaseIp == 0)
		return FALSE;
	addresses[0] = staticIp ? config->v2Ip : leaseIp;
	addresses[1] = staticIp ? config->v2Subnet : *(const DWORD *)(block + 0x164);
	addresses[2] = staticIp ? config->v2Gateway : *(const DWORD *)(block + 0x16C);
	addresses[3] = manualDns ? config->v2Dns1 : *(const DWORD *)(block + 0x17C);
	addresses[4] = manualDns ? config->v2Dns2 : *(const DWORD *)(block + 0x180);
	return TRUE;
}

int PollNetConfig(SNetConfigStatus *status)
{
	memset(status, 0, sizeof(*status));
	if (!g_bNetworkStarted)
	{
		status->flags = NETCFG_STATUS_DONE | NETCFG_STATUS_FAILED | NETCFG_STATUS_NO_LINK;
		return -1;
	}
	XNetGetConfigStatus(status);
	if (status->flags & NETCFG_STATUS_FAILED)
		return -1;
	if (status->flags & NETCFG_STATUS_DONE)
		return 1;
	return 0;
}

std::string NetAddressText(DWORD address)
{
	if (address == 0 || address == 0xFFFFFFFF)
		return "";
	char text[16];
	sprintf(text, "%u.%u.%u.%u", address & 0xFF, (address >> 8) & 0xFF, (address >> 16) & 0xFF, address >> 24);
	return text;
}

DWORD NetAddressFromText(const char *text)
{
	unsigned a, b, c, d;
	char extra;
	if (text == NULL || sscanf(text, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 || c > 255 ||
	    d > 255)
		return 0;
	return a | (b << 8) | (c << 16) | ((DWORD)d << 24);
}

std::string NetMacText(const BYTE *mac)
{
	BOOL any = FALSE;
	for (int i = 0; i < 6; i++)
		any |= mac[i] != 0;
	if (!any)
		return "";
	char text[16];
	sprintf(text, "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	return text;
}

BOOL NetMacFromText(const char *text, BYTE *mac)
{
	if (text == NULL || strlen(text) != 12)
		return FALSE;
	BYTE bytes[6];
	for (int i = 0; i < 6; i++)
	{
		unsigned value;
		char pair[3] = {text[i * 2], text[i * 2 + 1], 0};
		char *end = NULL;
		value = (unsigned)strtoul(pair, &end, 16);
		if (end != pair + 2)
			return FALSE;
		bytes[i] = (BYTE)value;
	}
	if (bytes[0] & 1)
		return FALSE;   // (a multicast address)
	memcpy(mac, bytes, 6);
	return TRUE;
}
