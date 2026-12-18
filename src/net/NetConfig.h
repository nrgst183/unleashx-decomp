// (Not in the original.) The Xbox's own network settings, as the MS
// dashboard keeps them (its online dashboard's Network Settings): in the
// config area's V2 block (XNetConfigParams), with the IP address and the
// DNS servers each automatic or set by hand, PPPoE, a host name and an
// alternate MAC address. Saved with the HMAC the MS network library checks
// (else it wipes them), and applied at once with XNetConfig. See
// NetConfig.cpp and docs/SETTINGS.md.
#pragma once

#include <string>

#include "../common/Platform.h"
#include "XNet.h"

// The settings (V2 block set up if the config area has none yet).
BOOL LoadXboxNetConfig(XNetConfigParams *config);
// Saves them: the alternate MAC flag follows the address, the tags are set
// and the HMAC computed (XboxHDKey over +0x3C..+0x1EB and 'XBV2').
BOOL SaveXboxNetConfig(XNetConfigParams *config);
// Whether the stored HMAC is the one computed (as the MS network library
// checks it).
BOOL XboxNetConfigSigned(const XNetConfigParams *config);

// The XNet's progress applying settings (XNetGetConfigStatus).
struct SNetConfigStatus
{
	DWORD flags;           // NETCFG_STATUS_*
	DWORD ip;
	DWORD subnet;
	DWORD gateway;
	DWORD unknown10[3];
	DWORD dns1;
	DWORD dns2;
	DWORD unknown24[2];
	DWORD pppoeServers;    // PPPoE servers that answered
	BYTE rest[0x100];      // (room: the XNet's struct is a little larger)
};
#define NETCFG_STATUS_DONE 0x00000001
#define NETCFG_STATUS_NO_LINK 0x00000010
#define NETCFG_STATUS_BAD_MAC 0x00000040
#define NETCFG_STATUS_BAD_DNS 0x00000080
#define NETCFG_STATUS_STATIC_IP_IN_USE 0x00000800
#define NETCFG_STATUS_FAILED 0x80000000

// Applies the settings now (XNetConfig): the address is got again (DHCP,
// PPPoE) or set. Then PollNetConfig until it's done: 1 done, -1 failed, 0
// still going.
BOOL ApplyXboxNetConfig(const XNetConfigParams *config);
// What's in use (the address, subnet, gateway, DNS 1 and 2, from DHCP or
// set), once the settings are applied; FALSE before.
BOOL GetNetConfigInUse(DWORD *addresses);
// The same from a block already loaded (the address and DNS servers set by
// hand, else the DHCP lease XNet keeps in it).
BOOL NetConfigInUseFrom(const XNetConfigParams *config, DWORD *addresses);
int PollNetConfig(SNetConfigStatus *status);

// A host name looked up with the Xbox's DNS servers (XNetDnsLookup), one
// at a time: PollHostLookup 0 still going, 1 found (address), -1 not.
BOOL StartHostLookup(const char *host);
int PollHostLookup(DWORD *address);
void StopHostLookup();

// An address as text ("" for none) and back (0 for "" or a bad one).
std::string NetAddressText(DWORD address);
DWORD NetAddressFromText(const char *text);
// The alternate MAC address as 12 hex digits ("" for none), and back
// (FALSE for anything but 12 hex digits of a unicast address, or "").
std::string NetMacText(const BYTE *mac);
BOOL NetMacFromText(const char *text, BYTE *mac);
