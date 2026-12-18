// (Not in the original.) The Xbox Live client's sockets and clock: see
// LiveNet.h.
#include "LiveNet.h"

#include <cstring>
#include <string>
#include <vector>

#include "../common/Platform.h"
#include "../common/XboxKernel.h"
#include "../live/XlCrypto.h"
#include "../live/XlDns.h"
#include "../net/NetConfig.h"
#include "../net/Network.h"

static int s_lastError;

int LiveNetLastError()
{
	return s_lastError;
}

#if !defined(UX_WIN32) && defined(__clang__)

#define XC_FACTORY_ETHERNET_ADDR 0x101

class CXboxLiveNet : public XlNet
{
public:
	uint32_t NowMs()
	{
		return GetTickCount();
	}
	uint64_t SystemTime()
	{
		FILETIME now;
		GetSystemTimeAsFileTime(&now);
		return ((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime;
	}
	void Random(uint8_t *out, size_t length)
	{
		if (g_bNetworkStarted)
		{
			XNetRandom(out, (UINT)length);
			return;
		}
		// (Before the network starts XNetRandom waits for it.)
		static DWORD s_count;
		while (length > 0)
		{
			struct
			{
				LARGE_INTEGER counter;
				DWORD ticks;
				DWORD count;
			} seed;
			QueryPerformanceCounter(&seed.counter);
			seed.ticks = GetTickCount();
			seed.count = ++s_count;
			uint8_t digest[20];
			XlSha1Digest(&seed, sizeof(seed), digest);
			size_t n = length < sizeof(digest) ? length : sizeof(digest);
			memcpy(out, digest, n);
			out += n;
			length -= n;
		}
	}
	int UdpOpen()
	{
		SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (s == INVALID_SOCKET)
		{
			s_lastError = WSAGetLastError();
			return -1;
		}
		u_long on = 1;
		ioctlsocket(s, FIONBIO, &on);
		sockaddr_in local;
		memset(&local, 0, sizeof(local));
		local.sin_family = AF_INET;
		bind(s, (sockaddr *)&local, sizeof(local));
		// (The handles are pointers, so they're kept in slots.)
		for (size_t i = 0; i < m_sockets.size(); i++)
		{
			if (m_sockets[i] == INVALID_SOCKET)
			{
				m_sockets[i] = s;
				return (int)i;
			}
		}
		m_sockets.push_back(s);
		return (int)m_sockets.size() - 1;
	}
	void UdpClose(int slot)
	{
		if (slot >= 0 && (size_t)slot < m_sockets.size() && m_sockets[slot] != INVALID_SOCKET)
		{
			closesocket(m_sockets[slot]);
			m_sockets[slot] = INVALID_SOCKET;
		}
	}
	SOCKET Socket(int slot)
	{
		return slot >= 0 && (size_t)slot < m_sockets.size() ? m_sockets[slot] : INVALID_SOCKET;
	}
	bool UdpSend(int s, uint32_t address, uint16_t port, const uint8_t *data, size_t length)
	{
		sockaddr_in to;
		memset(&to, 0, sizeof(to));
		to.sin_family = AF_INET;
		to.sin_port = htons(port);
		to.sin_addr.s_addr = htonl(address);
		return sendto(Socket(s), (const char *)data, (int)length, 0, (sockaddr *)&to, sizeof(to)) == (int)length;
	}
	int UdpReceive(int s, uint8_t *buffer, size_t size, uint32_t *address, uint16_t *port)
	{
		sockaddr_in from;
		memset(&from, 0, sizeof(from));
		int fromLength = sizeof(from);
		int n = recvfrom(Socket(s), (char *)buffer, (int)size, 0, (sockaddr *)&from, &fromLength);
		if (n < 0)
			return -1;
		*address = ntohl(from.sin_addr.s_addr);
		*port = ntohs(from.sin_port);
		return n;
	}
	int DnsServers(uint32_t *servers, int max)
	{
		int count = 0;
		XNetConfigParams config;
		LoadXboxNetConfig(&config);
		if (config.flags & XNET_CONFIG_MANUAL_DNS)
		{
			if (config.v2Dns1 != 0 && count < max)
				servers[count++] = ntohl(config.v2Dns1);
			if (config.v2Dns2 != 0 && count < max)
				servers[count++] = ntohl(config.v2Dns2);
			if (count > 0)
				return count;
		}
		DWORD addresses[5];
		if (GetNetConfigInUse(addresses))
		{
			if (addresses[3] != 0 && count < max)
				servers[count++] = ntohl(addresses[3]);
			if (addresses[4] != 0 && count < max)
				servers[count++] = ntohl(addresses[4]);
		}
		return count;
	}
	void LocalAddress(uint32_t *address, uint8_t mac[6])
	{
		DWORD addresses[5];
		*address = GetNetConfigInUse(addresses) ? ntohl(addresses[0]) : 0;
		ULONG type, length;
		memset(mac, 0, 6);
		ExQueryNonVolatileSetting(XC_FACTORY_ETHERNET_ADDR, &type, mac, 6, &length);
	}

private:
	std::vector<SOCKET> m_sockets;
};

#else

// (The Windows build and the host checks: no Xbox Live network.)
class CXboxLiveNet : public XlNet
{
public:
	uint32_t NowMs()
	{
		return GetTickCount();
	}
	uint64_t SystemTime()
	{
		return 0;
	}
	void Random(uint8_t *out, size_t length)
	{
		memset(out, 0, length);
	}
	int UdpOpen()
	{
		return -1;
	}
	void UdpClose(int)
	{
	}
	bool UdpSend(int, uint32_t, uint16_t, const uint8_t *, size_t)
	{
		return false;
	}
	int UdpReceive(int, uint8_t *, size_t, uint32_t *, uint16_t *)
	{
		return -1;
	}
	int DnsServers(uint32_t *, int)
	{
		return 0;
	}
	void LocalAddress(uint32_t *address, uint8_t mac[6])
	{
		*address = 0;
		memset(mac, 0, 6);
	}
};

#endif

XlNet *GetLiveNet()
{
	static CXboxLiveNet s_liveNet;
	return &s_liveNet;
}

// ---- A host name lookup (the client's own DNS) ----

static int s_dnsSocket = -1;
static std::string s_dnsHost;
static uint16_t s_dnsId;
static DWORD s_dnsNext;
static int s_dnsTries;

bool LiveDnsStart(const char *host)
{
	LiveDnsStop();
	XlNet *net = GetLiveNet();
	s_dnsSocket = net->UdpOpen();
	if (s_dnsSocket < 0)
		return false;
	s_dnsHost = host;
	s_dnsTries = 0;
	s_dnsNext = GetTickCount();
	return true;
}

int LiveDnsPoll(uint32_t *address)
{
	if (s_dnsSocket < 0)
		return -1;
	XlNet *net = GetLiveNet();
	uint8_t buffer[1024];
	uint32_t from;
	uint16_t port;
	int length;
	while ((length = net->UdpReceive(s_dnsSocket, buffer, sizeof(buffer), &from, &port)) >= 0)
	{
		std::vector<uint32_t> found;
		if (port == 53 && XlDnsAnswer(buffer, (size_t)length, s_dnsId, &found))
		{
			*address = htonl(found[0]);
			LiveDnsStop();
			return 1;
		}
	}
	if ((int)(GetTickCount() - s_dnsNext) >= 0)
	{
		uint32_t servers[4];
		int count = net->DnsServers(servers, 4);
		if (count <= 0 || s_dnsTries >= 6)
		{
			LiveDnsStop();
			return -1;
		}
		net->Random((uint8_t *)&s_dnsId, sizeof(s_dnsId));
		std::vector<uint8_t> query = XlDnsQuery(s_dnsId, s_dnsHost);
		net->UdpSend(s_dnsSocket, servers[s_dnsTries % count], 53, &query[0], query.size());
		s_dnsTries++;
		s_dnsNext = GetTickCount() + 2000;
	}
	return 0;
}

void LiveDnsStop()
{
	if (s_dnsSocket >= 0)
		GetLiveNet()->UdpClose(s_dnsSocket);
	s_dnsSocket = -1;
}
