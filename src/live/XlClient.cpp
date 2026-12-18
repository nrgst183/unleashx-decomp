// (Not in the original.) The Xbox Live client: see XlClient.h.
//
// Signing in, as the retail library's CXo::XOnlineLogon does it:
//   1. without a machine account: an AS-REQ to the machine account service
//      (MACS.XBOXLIVE.COM) as "<serial>" in MACS.XBOX.COM, with the online
//      key; its reply carries the new account, to keep in config sector 1;
//   2. the machine's AS-REQ to AS.XBOXLIVE.COM for krbtgt/XBOX.COM;
//   3. each user's AS-REQ, with the ticket so far as a compound identity
//      (pre-authentication 130; the reply's ticket is for the machine and
//      the users so far);
//   4. the TGS-REQ to TGS.XBOXLIVE.COM for the security gateway (sg/S<the
//      first service>) with the users and the services: the reply gives the
//      gateway's address and each service's port;
//   5. the key exchange with the gateway (UDP port 3074), then the first
//      gateway message (0x5301) and the gateway's first packet.
// A KDC that says the clock is off (KRB_AP_ERR_SKEW, 37) sets it (its time
// less ours) and is asked again, twice at most, as the library does.
// Requests go again every 4 seconds (the KDCs) or 2 (the gateway), with a
// new nonce, time and random bytes each time.
//
// Once connected: a pulse (0x5302) every 15 seconds keeps the connection
// (its data, the sequence number of the last presence values the gateway
// sent), TCP segments go both ways through XSP, and a gateway's 0x5300
// ends it.
#include "XlClient.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "XlCrypto.h"
#include "XlDns.h"

static const uint16_t kKerberosPort = 88;
static const uint16_t kDnsPort = 53;
static const uint32_t kKdcInterval = 4000;
static const int kKdcTries = 5;
static const uint32_t kGatewayInterval = 2000;
static const int kGatewayTries = 8;
static const uint32_t kPulseInterval = 15000;
static const uint32_t kGatewaySilence = 120000;

void XlLogonConfigInit(XlLogonConfig *config)
{
	config->titleId = 0xFFFE0000;
	config->titleVersion = 0x185EAD00;
	config->titleRegions = 0x7FFFFFFF;
	config->libraryVersion = XL_LIBRARY_VERSION;
	config->libraryBuild = 5849;
	config->libraryQfe = 3;
	config->hasMachineAccount = false;
	memset(config->machineAccount, 0, sizeof(config->machineAccount));
	config->hasMachineIdentity = false;
	config->serial.clear();
	memset(config->onlineKey, 0, sizeof(config->onlineKey));
	config->userCount = 0;
	memset(config->users, 0, sizeof(config->users));
	config->serviceCount = 0;
	memset(config->services, 0, sizeof(config->services));
	config->macsHost = "MACS.XBOXLIVE.COM";
	config->asHost = "AS.XBOXLIVE.COM";
	config->tgsHost = "TGS.XBOXLIVE.COM";
}

XlClient::XlClient()
    : m_newMachineAccount(false), m_net(NULL), m_state(IDLE), m_result(XL_OK), m_kerberosSocket(-1),
      m_gatewaySocket(-1), m_dnsId(0), m_dnsNext(0), m_dnsTries(0), m_resolvedAddress(0), m_clockOffset(0),
      m_skewRetries(0), m_asWhich(0), m_nonceCount(0), m_gatewayAddress(0), m_authTimeCount(0), m_keyExNext(0),
      m_keyExTries(0), m_gatewaySpi(0), m_sendSequence(0), m_receiveSequence(0), m_lastHeard(0), m_nextPulse(0),
      m_nextInit(0), m_lastValues(0), m_nextPort(1025), m_job(NULL), m_jobStarted(0), m_presenceStarted(false),
      m_nextDequeue(0), m_dequeueDue(false), m_statePending(false), m_challengeSent(false), m_downloadResult(XL_OK)
{
	m_friendsChanged = 0;
	m_kerberos.active = false;
	memset(m_userResults, 0, sizeof(m_userResults));
	memset(&m_services, 0, sizeof(m_services));
}

XlClient::~XlClient()
{
	Stop();
}

static std::string Field(const uint8_t *record, int offset, int length)
{
	std::string text((const char *)record + offset, length);
	size_t end = text.find('\0');
	return end == std::string::npos ? text : text.substr(0, end);
}

int XlLogonServices(const uint32_t *services, int count, bool users, uint32_t *out)
{
	std::vector<uint32_t> list;
	for (int i = 0; i < count && i < XL_MAX_SERVICES; i++)
	{
		bool there = false;
		for (size_t j = 0; j < list.size(); j++)
			there |= list[j] == services[i];
		if (!there)
			list.push_back(services[i]);
	}
	struct Local
	{
		static bool Has(const std::vector<uint32_t> &l, uint32_t id)
		{
			for (size_t j = 0; j < l.size(); j++)
			{
				if (l[j] == id)
					return true;
			}
			return false;
		}
	};
	if (users)
	{
		if (!Local::Has(list, 1))
			list.push_back(1);
		if (!Local::Has(list, 18))
			list.push_back(18);
	}
	if (Local::Has(list, 6) && !Local::Has(list, 20))
		list.push_back(20);
	if (Local::Has(list, 19) && !Local::Has(list, 2))
		list.push_back(2);
	if (Local::Has(list, 18))
	{
		if (!Local::Has(list, 2))
			list.push_back(2);
		if (!Local::Has(list, 15))
			list.push_back(15);
	}
	for (size_t a = 0; a < list.size(); a++)
	{
		for (size_t b = a + 1; b < list.size(); b++)
		{
			if (list[a] > list[b])
			{
				uint32_t t = list[a];
				list[a] = list[b];
				list[b] = t;
			}
		}
	}
	if (list.size() > XL_MAX_SERVICES)
		list.resize(XL_MAX_SERVICES);
	memset(out, 0, XL_MAX_SERVICES * sizeof(uint32_t));
	for (size_t i = 0; i < list.size(); i++)
		out[i] = list[i];
	return (int)list.size();
}

void XlClient::Start(XlNet *net, const XlLogonConfig &config)
{
	Stop();
	m_net = net;
	m_config = config;
	m_config.serviceCount = XlLogonServices(config.services, config.serviceCount, config.userCount > 0,
	                                         m_config.services);
	m_result = XL_PENDING;
	m_newMachineAccount = false;
	m_clockOffset = 0;
	m_gatewayMessages.clear();
	for (int i = 0; i < XL_MAX_USERS; i++)
	{
		m_presence[i].result = XL_PENDING;
		m_presence[i].aliveSequence = 0;
		m_presence[i].friends.clear();
		m_presence[i].friendListVersion = 0;
		memset(&m_presence[i].state.session, 0, 8);
		m_presence[i].state.xuid = 0;
		if (i < config.userCount)
			memcpy(&m_presence[i].state.xuid, config.users[i] + XL_USER_XUID, 8);
		m_presence[i].state.state = XL_FRIEND_ONLINE;
		m_presence[i].state.changed = 1 | 2;
	}
	net->Random(m_sessionKey, sizeof(m_sessionKey));
	m_jobs.clear();
	m_job = NULL;
	m_presenceStarted = false;
	m_challengeSent = false;
	m_statePending = true;
	m_downloadResult = XL_OK;
	m_download.clear();
	m_kerberosSocket = net->UdpOpen();
	m_gatewaySocket = net->UdpOpen();
	if (m_kerberosSocket < 0 || m_gatewaySocket < 0)
	{
		Fail(XL_E_NO_SOCKET);
		return;
	}
	if (!config.hasMachineAccount && !config.hasMachineIdentity)
	{
		Fail(XL_E_NO_MACHINE_ACCOUNT);
		return;
	}
	m_state = config.hasMachineAccount ? MACHINE_TICKET : MACHINE_ACCOUNT;
	if (config.hasMachineAccount)
		memcpy(m_machineAccount, config.machineAccount, XL_USER_SIZE);
	StartAs(config.hasMachineAccount ? 0 : -1);
}

void XlClient::Stop()
{
	if (m_net != NULL && m_state == CONNECTED)
	{
		uint8_t reason[4] = {0, 0, 0, 0};
		SendGatewayMessage(0x5300, XlBytes(reason, reason + 4));
	}
	for (size_t i = 0; i < m_connections.size(); i++)
		delete m_connections[i];
	m_connections.clear();
	m_job = NULL;
	m_jobs.clear();
	m_closing.clear();
	if (m_net != NULL)
	{
		if (m_kerberosSocket >= 0)
			m_net->UdpClose(m_kerberosSocket);
		if (m_gatewaySocket >= 0)
			m_net->UdpClose(m_gatewaySocket);
	}
	m_kerberosSocket = m_gatewaySocket = -1;
	m_kerberos.active = false;
	if (m_state != FAILED)
		m_state = IDLE;
}

void XlClient::Fail(int32_t result)
{
	m_state = FAILED;
	m_result = result;
	m_kerberos.active = false;
}

uint64_t XlClient::Now()
{
	return (uint64_t)((int64_t)m_net->SystemTime() + m_clockOffset);
}

uint32_t XlClient::NewNonce()
{
	uint32_t nonce;
	m_net->Random((uint8_t *)&nonce, sizeof(nonce));
	if (m_nonceCount == 8)
	{
		memmove(m_nonces, m_nonces + 1, sizeof(m_nonces) - sizeof(m_nonces[0]));
		m_nonceCount--;
	}
	m_nonces[m_nonceCount++] = nonce;
	return nonce;
}

// ---- DNS ----

static bool ParseAddress(const std::string &text, uint32_t *address)
{
	unsigned a, b, c, d;
	char extra;
	if (sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
		return false;
	*address = (a << 24) | (b << 16) | (c << 8) | d;
	return true;
}

bool XlClient::Resolve(const std::string &host, uint32_t *address)
{
	if (ParseAddress(host, address))
		return true;
	if (host == m_resolvedHost)
	{
		*address = m_resolvedAddress;
		return true;
	}
	uint32_t now = m_net->NowMs();
	if (host != m_dnsHost)
	{
		m_dnsHost = host;
		m_dnsTries = 0;
		m_dnsNext = now;
	}
	if ((int32_t)(now - m_dnsNext) >= 0)
	{
		uint32_t servers[4];
		int count = m_net->DnsServers(servers, 4);
		if (count <= 0 || m_dnsTries >= 6)
		{
			Fail(XL_E_NO_DNS);
			return false;
		}
		m_net->Random((uint8_t *)&m_dnsId, sizeof(m_dnsId));
		std::vector<uint8_t> query = XlDnsQuery(m_dnsId, host);
		m_net->UdpSend(m_kerberosSocket, servers[m_dnsTries % count], kDnsPort, &query[0], query.size());
		m_dnsTries++;
		m_dnsNext = now + 2000;
	}
	return false;
}

// ---- Kerberos ----

void XlClient::SendKerberos(uint32_t address, const XlBytes &packet)
{
	m_net->UdpSend(m_kerberosSocket, address, kKerberosPort, &packet[0], packet.size());
}

// The account's AS-REQ fields from a record (XONLINE_USER).
static void FromRecord(const uint8_t *record, XlAsRequest *request)
{
	request->name = Field(record, XL_USER_GAMERTAG, 16);
	request->domain = Field(record, XL_USER_DOMAIN, 20);
	request->realm = Field(record, XL_USER_REALM, 24);
	memcpy(request->key, record + XL_USER_KEY, 16);
}

void XlClient::StartAs(int which)
{
	m_asWhich = which;
	m_nonceCount = 0;
	m_skewRetries = 0;
	m_kerberos.active = true;
	m_kerberos.tries = 0;
	m_kerberos.packet.clear();
	m_kerberos.nextSend = m_net->NowMs();
	m_kerberos.address = 0;
}

void XlClient::StartTgs()
{
	m_state = SERVICE_TICKET;
	m_asWhich = 1000;   // (the TGS-REQ)
	m_nonceCount = 0;
	m_skewRetries = 0;
	m_kerberos.active = true;
	m_kerberos.tries = 0;
	m_kerberos.packet.clear();
	m_kerberos.nextSend = m_net->NowMs();
}

void XlClient::PollKerberosSocket()
{
	uint8_t buffer[4096];
	uint32_t address;
	uint16_t port;
	int length;
	while ((length = m_net->UdpReceive(m_kerberosSocket, buffer, sizeof(buffer), &address, &port)) >= 0)
	{
		if (port == kDnsPort)
		{
			if (XlDnsAnswer(buffer, (size_t)length, m_dnsId, &m_dnsResult))
			{
				m_resolvedHost = m_dnsHost;
				m_resolvedAddress = m_dnsResult[0];
				m_dnsHost.clear();
			}
		}
		else if (port == kKerberosPort && m_kerberos.active)
			OnKdcReply(buffer, (size_t)length);
		if (m_state == FAILED)
			return;
	}
}

void XlClient::OnKdcReply(const uint8_t *data, size_t length)
{
	XlKdcReply reply;
	const uint8_t *key = m_asWhich == 1000 ? m_tgtSessionKey : m_asKey;
	if (!XlParseKdcReply(data, length, key, m_nonces, m_nonceCount, &reply))
		return;   // (not ours, or not right: the request goes again)
	if (reply.messageType == XL_KRB_ERROR)
	{
		if (reply.errorCode == XL_KRB_AP_ERR_SKEW && reply.serverTime != 0 && m_skewRetries < 2)
		{
			m_skewRetries++;
			m_clockOffset = (int64_t)reply.serverTime - (int64_t)m_net->SystemTime();
			m_kerberos.packet.clear();   // (made again with the right time)
			m_kerberos.nextSend = m_net->NowMs();
			return;
		}
		Fail(m_asWhich >= 1 && m_asWhich < 1000 ? XL_E_USER_REFUSED : XL_E_KDC_REFUSED);
		m_result = (int32_t)(0xAFFF0000u | (uint32_t)(reply.errorCode & 0xFFFF));
		return;
	}
	m_kerberos.active = false;
	if (m_asWhich == -1)
	{
		// The new machine account: xuid, name, domain, realm, key.
		if (!reply.hasMachineAccount)
		{
			Fail(XL_E_KDC_REFUSED);
			return;
		}
		const uint8_t *a = reply.machineAccount;
		memset(m_machineAccount, 0, sizeof(m_machineAccount));
		memcpy(m_machineAccount + XL_USER_XUID, a, 8);
		memcpy(m_machineAccount + XL_USER_GAMERTAG, a + 8, 16);
		memcpy(m_machineAccount + XL_USER_DOMAIN, a + 24, 20);
		memcpy(m_machineAccount + XL_USER_REALM, a + 44, 24);
		memcpy(m_machineAccount + XL_USER_KEY, a + 68, 16);
		m_newMachineAccount = true;
		m_state = MACHINE_TICKET;
		StartAs(0);
		return;
	}
	if (m_asWhich < 1000)
	{
		m_tgt = reply.ticket;
		memcpy(m_tgtSessionKey, reply.sessionKey, 16);
		m_tgtClientName = reply.clientName;
		m_tgtClientRealm = reply.clientRealm;
		if (m_asWhich < m_config.userCount)
		{
			m_state = USER_TICKETS;
			StartAs(m_asWhich + 1);
		}
		else
			StartTgs();
		return;
	}
	// The gateway's ticket and the services.
	if (!reply.hasServiceAddress || reply.serviceAddress.result < 0)
	{
		Fail(reply.hasServiceAddress ? reply.serviceAddress.result : XL_E_KDC_REFUSED);
		return;
	}
	m_services = reply.serviceAddress;
	for (int i = 0; i < XL_MAX_USERS; i++)
		m_userResults[i] = m_services.userResults[i];
	const uint8_t *g = m_services.gatewayAddress;
	m_gatewayAddress = ((uint32_t)g[0] << 24) | ((uint32_t)g[1] << 16) | ((uint32_t)g[2] << 8) | g[3];
	m_gatewayTicket = reply.ticket;
	memcpy(m_gatewaySessionKey, reply.sessionKey, 16);
	m_gatewayClient = reply.clientName.empty() ? m_tgtClientName : reply.clientName;
	m_gatewayClientRealm = reply.clientRealm.empty() ? m_tgtClientRealm : reply.clientRealm;
	StartKeyExchange();
}

// Builds the current Kerberos request (again, for each try).
static void FillTime(XlNet *net, uint64_t now, XlAsRequest *request)
{
	request->time = now;
	request->prePreAuthTime = now + 10;
	net->Random(request->confounder, 8);
}

// ---- The gateway ----

void XlClient::StartKeyExchange()
{
	m_state = KEY_EXCHANGE;
	uint8_t spi[3];
	m_net->Random(spi, 3);
	m_keyEx.spi = ((uint32_t)spi[0] << 8) | ((uint32_t)spi[1] << 16) | ((uint32_t)(spi[2] | 1) << 24);
	m_net->Random(m_keyEx.nonce, 8);
	m_keyEx.keyId = 0;
	m_keyEx.primary = false;
	m_net->Random(m_dhSecret, sizeof(m_dhSecret));
	XlDhPublic(m_dhSecret, m_keyEx.dhValue);
	m_keyEx.ap.ticket = m_gatewayTicket;
	memcpy(m_keyEx.ap.sessionKey, m_gatewaySessionKey, 16);
	m_keyEx.ap.clientName = m_gatewayClient;
	m_keyEx.ap.clientRealm = m_gatewayClientRealm;
	m_authTimeCount = 0;
	m_keyExTries = 0;
	m_keyExNext = m_net->NowMs();
}

void XlClient::SendKeyExchange()
{
	uint64_t now = Now();
	m_keyEx.ap.time = now;
	m_net->Random(m_keyEx.ap.confounder, 8);
	m_net->Random(m_keyEx.padding, sizeof(m_keyEx.padding));
	if (m_authTimeCount == 8)
	{
		memmove(m_authTimes, m_authTimes + 1, sizeof(m_authTimes) - sizeof(m_authTimes[0]));
		m_authTimeCount--;
	}
	m_authTimes[m_authTimeCount++] = now;
	XlBytes packet = XlBuildKeyExRequest(m_keyEx);
	m_net->UdpSend(m_gatewaySocket, m_gatewayAddress, XL_GATEWAY_PORT, &packet[0], packet.size());
}

void XlClient::SendXsp(const XlXspPacket &packet)
{
	XlBytes sealed = XlXspSeal(m_send, m_gatewaySpi, m_sendSequence++, packet);
	m_net->UdpSend(m_gatewaySocket, m_gatewayAddress, XL_GATEWAY_PORT, &sealed[0], sealed.size());
}

void XlClient::SendGatewayMessage(uint16_t type, const XlBytes &data)
{
	if (m_state != CONNECTED && m_state != CONNECTING)
		return;
	XlXspPacket packet;
	XlXspPacketInit(&packet, XL_XSP_MESSAGE);
	packet.data = XlSecureMessage(type, data);
	SendXsp(packet);
}

void XlClient::OnXsp(const uint8_t *data, size_t length)
{
	if (length >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 0)
	{
		if (m_state != KEY_EXCHANGE)
			return;
		XlKeyExReply reply;
		if (!XlParseKeyExReply(data, length, m_gatewaySessionKey, m_keyEx.spi, m_keyEx.nonce, m_dhSecret, m_authTimes,
		                       m_authTimeCount, &reply))
			return;
		m_send = reply.send;
		m_receive = reply.receive;
		memcpy(m_gatewaySettings, reply.settings, 32);
		memcpy(m_presenceContext.gatewayAddress, reply.settings, 20);
		m_presenceContext.sequence = 1;
		m_challenge = reply.config;
		m_gatewaySpi = reply.gatewaySpi;
		m_sendSequence = 1;
		m_receiveSequence = 0;
		m_state = CONNECTING;
		m_keyExTries = 0;
		m_nextInit = m_net->NowMs();
		return;
	}
	if (m_state != CONNECTING && m_state != CONNECTED)
		return;
	uint32_t spi, sequence;
	XlXspPacket packet;
	uint16_t high = (uint16_t)(m_receiveSequence >> 16);
	if (!XlXspOpen(m_receive, data, length, high, &spi, &sequence, &packet) &&
	    !XlXspOpen(m_receive, data, length, (uint16_t)(high + 1), &spi, &sequence, &packet))
		return;
	if (spi != m_keyEx.spi)
		return;
	if ((int32_t)(sequence - m_receiveSequence) > 0)
		m_receiveSequence = sequence;
	uint32_t now = m_net->NowMs();
	m_lastHeard = now;
	if (m_state == CONNECTING)
	{
		m_state = CONNECTED;
		m_result = XL_OK;
		m_nextPulse = now + kPulseInterval;
	}
	if (packet.type == XL_XSP_MESSAGE)
	{
		if (packet.data.size() < 4)
			return;
		uint16_t type = (uint16_t)(packet.data[0] | (packet.data[1] << 8));
		if (type == 0x5300)
		{
			Fail(XL_E_GATEWAY_CLOSED);
			return;
		}
		m_gatewayMessages.push_back(packet.data);
		if (type == 0x5309)
		{
			if (packet.data.size() > 8)
				m_lastValues = sequence;
			m_dequeueDue = true;
		}
		return;
	}
	if (packet.type == XL_XSP_TCP)
	{
		for (size_t i = 0; i < m_connections.size(); i++)
		{
			XlTcpConnection *c = m_connections[i];
			if (c->LocalPort() == packet.destPort && c->RemotePort() == packet.sourcePort)
			{
				c->Receive(packet, now);
				return;
			}
		}
	}
}

void XlClient::PollGateway()
{
	uint8_t buffer[2048];
	uint32_t address;
	uint16_t port;
	int length;
	while ((length = m_net->UdpReceive(m_gatewaySocket, buffer, sizeof(buffer), &address, &port)) >= 0)
	{
		if (address == m_gatewayAddress)
			OnXsp(buffer, (size_t)length);
		if (m_state == FAILED)
			return;
	}
	uint32_t now = m_net->NowMs();
	if (m_state == KEY_EXCHANGE && (int32_t)(now - m_keyExNext) >= 0)
	{
		if (m_keyExTries++ >= kGatewayTries)
		{
			Fail(XL_E_GATEWAY_NO_ANSWER);
			return;
		}
		SendKeyExchange();
		m_keyExNext = now + kGatewayInterval;
	}
	if (m_state == CONNECTING && (int32_t)(now - m_nextInit) >= 0)
	{
		if (m_keyExTries++ >= kGatewayTries)
		{
			Fail(XL_E_GATEWAY_NO_ANSWER);
			return;
		}
		SendGatewayMessage(0x5301, XlBytes());
		m_nextInit = now + kGatewayInterval;
	}
	if (m_state == CONNECTED)
	{
		if ((int32_t)(now - m_lastHeard) > (int32_t)kGatewaySilence)
		{
			Fail(XL_E_GATEWAY_CLOSED);
			return;
		}
		if ((int32_t)(now - m_nextPulse) >= 0)
		{
			std::vector<XlPresenceState> states;
			for (int i = 0; i < m_config.userCount; i++)
			{
				if (m_presence[i].result >= 0 && m_presence[i].result != XL_PENDING)
				{
					states.push_back(m_presence[i].state);
					m_presence[i].state.changed = 0;
				}
			}
			SendGatewayMessage(0x5302, XlBuildPulse(m_lastValues, states));
			m_nextPulse = now + kPulseInterval;
		}
		PollPresence();
		if (m_state != CONNECTED)
			return;
		for (size_t i = 0; i < m_closing.size();)
		{
			XlTcpConnection::State st = m_closing[i]->GetState();
			if (st == XlTcpConnection::CLOSED || st == XlTcpConnection::TIME_WAIT)
			{
				Release(m_closing[i]);
				m_closing.erase(m_closing.begin() + i);
			}
			else
				i++;
		}
		for (size_t i = 0; i < m_connections.size(); i++)
		{
			std::vector<XlXspPacket> out;
			m_connections[i]->Poll(now, out);
			for (size_t j = 0; j < out.size(); j++)
				SendXsp(out[j]);
		}
	}
}

// ---- Presence and friends ----
//
// Once connected (as the retail library's logon and XOnlineFriends*):
//   - the answer to the gateway's settings block (0x5887), message 0x530A
//     (296 bytes; IpLogonGetStatus): the SHA-1 of the block's buffer from
//     the offset at its +8 (zeros: no game disc sector is read here, and a
//     disc sector asked for is answered "E" and an error, as a failed read
//     is), then 20 bytes from the offset at its +10, then 256 bytes the
//     result of its signed code: "S" when there is one, since the dash
//     doesn't run it (as when its signature doesn't check);
//   - each user's alive, then the notification queues read (0 to 4), again
//     whenever the gateway's presence values come (0x5309) and each
//     minute; the friend operations as they're asked for; one HTTP request
//     at a time;
//   - each user's state in the pulses (online at first).

enum
{
	JOB_ALIVE = 1,
	JOB_DEQUEUE,
	JOB_OPERATION,
	JOB_DOWNLOAD,
};

void XlClient::QueueHttp(int kind, int user, uint32_t service, const char *path, const XlBytes &body)
{
	HttpJob job;
	job.kind = kind;
	job.user = user;
	job.service = service;
	job.path = path;
	job.body = body;
	job.get = false;
	m_jobs.push_back(job);
}

void XlClient::PollPresence()
{
	uint32_t now = m_net->NowMs();
	if (!m_presenceStarted)
	{
		m_presenceStarted = true;
		if (!m_challenge.empty() && !m_challengeSent)
		{
			m_challengeSent = true;
			XlBytes answer(296, 0);
			uint32_t sector = m_challenge.size() >= 8 ? (uint32_t)(m_challenge[0] | (m_challenge[1] << 8) |
			                                                       (m_challenge[2] << 16) | (m_challenge[3] << 24))
			                                          : 0;
			uint32_t hashOffset = m_challenge.size() >= 8 ? (uint32_t)(m_challenge[4] | (m_challenge[5] << 8)) : 0;
			if (sector != 0)
			{
				answer[0] = 'E';
				answer[1] = 0x01, answer[2] = 0x00, answer[3] = 0x00, answer[4] = 0xC0;   // STATUS_UNSUCCESSFUL
			}
			else if (hashOffset < 0x800)
			{
				XlBytes zeros(0x800 - hashOffset, 0);
				XlSha1Digest(&zeros[0], zeros.size(), &answer[0]);
			}
			if (m_challenge.size() > 0x118)
				answer[40] = 'S';
			SendGatewayMessage(0x530A, answer);
		}
		for (int i = 0; i < m_config.userCount; i++)
		{
			uint32_t address;
			uint8_t xnaddr[36];
			memset(xnaddr, 0, sizeof(xnaddr));
			m_net->LocalAddress(&address, xnaddr + 10);
			xnaddr[0] = (uint8_t)(address >> 24), xnaddr[1] = (uint8_t)(address >> 16);
			xnaddr[2] = (uint8_t)(address >> 8), xnaddr[3] = (uint8_t)address;
			memcpy(xnaddr + 16, m_gatewaySettings, 20);
			const uint8_t *user = m_config.users[i];
			uint64_t xuid;
			memcpy(&xuid, user + XL_USER_XUID, 8);
			XlBytes alive = XlBuildAlive(&m_presenceContext, xuid, Field(user, XL_USER_GAMERTAG, 16), xnaddr, m_sessionKey,
			                             m_presence[i].friendListVersion, 0, m_config.titleId,
			                             &m_presence[i].aliveSequence);
			QueueHttp(JOB_ALIVE, i, XL_SERVICE_PRESENCE, XL_PRESENCE_URL, alive);
		}
		m_dequeueDue = true;
		m_nextDequeue = now + 60000;
		m_nextPulse = now + 2000;   // (the users' state soon)
	}
	if ((int32_t)(now - m_nextDequeue) >= 0)
	{
		m_dequeueDue = true;
		m_nextDequeue = now + 60000;
	}
	if (m_dequeueDue && m_jobs.empty() && m_job == NULL)
	{
		m_dequeueDue = false;
		for (int i = 0; i < m_config.userCount; i++)
		{
			if (m_presence[i].result < 0 || m_presence[i].result == XL_PENDING)
				continue;
			for (uint16_t queue = 0; queue <= 4; queue++)
				QueueHttp(JOB_DEQUEUE, i, XL_SERVICE_PRESENCE, XL_NOTIFICATION_URL,
				          XlBuildDequeue(&m_presenceContext, m_presence[i].state.xuid, queue));
		}
	}
	// The request under way.
	if (m_job != NULL)
	{
		bool done = m_job->RemoteClosed() || m_job->Failed();
		int status = 0;
		int32_t error = 0;
		XlBytes body;
		bool complete = XlHttpReply(m_job->m_received, done, &status, &error, &body);
		if (complete || done || (int32_t)(now - m_jobStarted) > 30000)
		{
			OnHttpDone(complete && status == 200 && error >= 0, body);
			// (Closed in the background, then dropped.)
			m_job->Close();
			m_closing.push_back(m_job);
			m_job = NULL;
		}
		return;
	}
	if (m_jobs.empty())
		return;
	m_jobInfo = m_jobs.front();
	m_jobs.erase(m_jobs.begin());
	m_job = ConnectService(m_jobInfo.service);
	if (m_job == NULL)
	{
		OnHttpDone(false, XlBytes());
		return;
	}
	XlBytes request = m_jobInfo.get ? XlHttpGet(m_jobInfo.service, m_jobInfo.path)
	                                : XlHttpRequest(m_jobInfo.service, m_jobInfo.path, m_jobInfo.body);
	m_job->Send(&request[0], request.size());
	m_jobStarted = now;
}

void XlClient::OnHttpDone(bool ok, const XlBytes &body)
{
	int user = m_jobInfo.user;
	if (m_jobInfo.kind == JOB_ALIVE)
	{
		std::vector<XlAliveReply> replies;
		if (!ok || body.empty() || !XlParseAliveReply(&body[0], body.size(), &replies))
		{
			m_presence[user].result = (int32_t)0x80004005;
			m_friendsChanged++;
			return;
		}
		for (size_t r = 0; r < replies.size(); r++)
		{
			for (int i = 0; i < m_config.userCount; i++)
			{
				if (replies[r].sequence != m_presence[i].aliveSequence)
					continue;
				m_presence[i].result = replies[r].result;
				if (replies[r].friendListVersion != m_presence[i].friendListVersion)
				{
					m_presence[i].friends = replies[r].friends;
					m_presence[i].friendListVersion = replies[r].friendListVersion;
				}
			}
		}
		m_friendsChanged++;
	}
	else if (m_jobInfo.kind == JOB_DEQUEUE)
	{
		int32_t result;
		uint16_t queue;
		if (ok && !body.empty() && XlApplyQueueReply(&body[0], body.size(), &m_presence[user].friends, &result, &queue))
			m_friendsChanged++;
	}
	else if (m_jobInfo.kind == JOB_OPERATION)
		m_dequeueDue = true;   // (the queues tell what came of it)
	else if (m_jobInfo.kind == JOB_DOWNLOAD)
	{
		m_download = body;
		m_downloadResult = ok ? XL_OK : (int32_t)0x80004005;
	}
}

void XlClient::Download(uint32_t service, const std::string &path)
{
	m_download.clear();
	m_downloadResult = XL_PENDING;
	QueueHttp(JOB_DOWNLOAD, 0, service, path.c_str(), XlBytes());
	m_jobs.back().get = true;
}

void XlClient::SetPresenceState(int user, uint32_t state, const uint8_t session[8])
{
	if (user < 0 || user >= XL_MAX_USERS)
		return;
	XlPresenceState &s = m_presence[user].state;
	if (s.state != state)
		s.changed |= 1;
	if (memcmp(s.session, session, 8) != 0)
		s.changed |= 2;
	s.state = state;
	memcpy(s.session, session, 8);
	m_nextPulse = m_net != NULL ? m_net->NowMs() : 0;
}

void XlClient::FriendRequest(int user, uint64_t xuid)
{
	QueueHttp(JOB_OPERATION, user, XL_SERVICE_PRESENCE, XL_PRESENCE_URL,
	          XlBuildFriendMessage(&m_presenceContext, XL_P_ADD, m_presence[user].state.xuid, xuid));
}

void XlClient::FriendRequestByName(int user, const std::string &gamertag)
{
	QueueHttp(JOB_OPERATION, user, XL_SERVICE_PRESENCE, XL_PRESENCE_URL,
	          XlBuildAddByName(&m_presenceContext, m_presence[user].state.xuid, gamertag));
}

void XlClient::FriendRemove(int user, uint64_t xuid)
{
	QueueHttp(JOB_OPERATION, user, XL_SERVICE_PRESENCE, XL_PRESENCE_URL,
	          XlBuildFriendMessage(&m_presenceContext, XL_P_DELETE, m_presence[user].state.xuid, xuid));
	std::vector<XlFriend> &friends = m_presence[user].friends;
	for (size_t i = 0; i < friends.size(); i++)
	{
		if (friends[i].xuid == xuid)
		{
			friends.erase(friends.begin() + i);
			m_friendsChanged++;
			break;
		}
	}
}

void XlClient::FriendAnswer(int user, uint64_t xuid, int answer)
{
	uint64_t me = m_presence[user].state.xuid;
	if (answer == 1)
		QueueHttp(JOB_OPERATION, user, XL_SERVICE_PRESENCE, XL_PRESENCE_URL,
		          XlBuildFriendMessage(&m_presenceContext, XL_P_ACCEPT, me, xuid));
	else
		QueueHttp(JOB_OPERATION, user, XL_SERVICE_PRESENCE, XL_PRESENCE_URL,
		          XlBuildReject(&m_presenceContext, me, xuid, answer == 2));
	std::vector<XlFriend> &friends = m_presence[user].friends;
	for (size_t i = 0; i < friends.size(); i++)
	{
		if (friends[i].xuid != xuid)
			continue;
		if (answer == 1)
			friends[i].state &= ~XL_FRIEND_RECEIVED_REQUEST;
		else
			friends.erase(friends.begin() + i);
		m_friendsChanged++;
		break;
	}
}

void XlClient::InviteAnswer(int user, uint64_t xuid, const uint8_t session[8], int answer)
{
	uint64_t me = m_presence[user].state.xuid;
	if (answer == 2)
		FriendRemove(user, xuid);
	else
		QueueHttp(JOB_OPERATION, user, XL_SERVICE_PRESENCE, XL_PRESENCE_URL,
		          XlBuildInviteAnswer(&m_presenceContext, me, xuid, session, answer == 1));
	std::vector<XlFriend> &friends = m_presence[user].friends;
	for (size_t i = 0; i < friends.size(); i++)
	{
		if (friends[i].xuid == xuid)
		{
			friends[i].state &= ~XL_FRIEND_RECEIVED_INVITE;
			m_friendsChanged++;
		}
	}
}

XlTcpConnection *XlClient::ConnectService(uint32_t serviceId)
{
	if (m_state != CONNECTED)
		return NULL;
	for (int i = 0; i < XL_MAX_SERVICES; i++)
	{
		if (m_services.services[i].id != serviceId || m_services.services[i].result < 0 ||
		    m_services.services[i].port == 0)
			continue;
		XlTcpConnection *c = new XlTcpConnection();
		uint32_t sequence;
		m_net->Random((uint8_t *)&sequence, sizeof(sequence));
		c->Connect(m_nextPort, m_services.services[i].port, sequence, m_net->NowMs());
		m_nextPort = (uint16_t)(m_nextPort >= 4999 ? 1025 : m_nextPort + 1);
		m_connections.push_back(c);
		return c;
	}
	return NULL;
}

void XlClient::Release(XlTcpConnection *connection)
{
	for (size_t i = 0; i < m_connections.size(); i++)
	{
		if (m_connections[i] == connection)
		{
			// (A connection not closed yet is reset.)
			if (connection->GetState() != XlTcpConnection::CLOSED &&
			    connection->GetState() != XlTcpConnection::TIME_WAIT && m_state == CONNECTED)
			{
				XlXspPacket rst;
				XlXspPacketInit(&rst, XL_XSP_TCP);
				rst.sourcePort = connection->LocalPort();
				rst.destPort = connection->RemotePort();
				rst.tcpFlags = XL_TCP_RST;
				SendXsp(rst);
			}
			delete connection;
			m_connections.erase(m_connections.begin() + i);
			return;
		}
	}
}

// ---- Polling ----

void XlClient::Poll()
{
	if (m_net == NULL || m_state == IDLE || m_state == FAILED)
		return;
	PollKerberosSocket();
	if (m_state == FAILED)
		return;
	if (m_kerberos.active)
	{
		uint32_t now = m_net->NowMs();
		const std::string &host = m_asWhich == -1 ? m_config.macsHost
		                          : m_asWhich == 1000 ? m_config.tgsHost
		                                              : m_config.asHost;
		uint32_t address;
		if (!Resolve(host, &address))
			return;
		if (m_kerberos.packet.empty() || (int32_t)(now - m_kerberos.nextSend) >= 0)
		{
			if (!m_kerberos.packet.empty() && ++m_kerberos.tries >= kKdcTries)
			{
				Fail(XL_E_KDC_NO_ANSWER);
				return;
			}
			if (m_asWhich == 1000)
			{
				XlTgsRequest &r = m_tgs;
				r.clientName = m_tgtClientName;
				r.clientRealm = m_tgtClientRealm;
				r.ticket = m_tgt;
				memcpy(r.sessionKey, m_tgtSessionKey, 16);
				r.realm = "XBOX.COM";
				char gateway[16];
				sprintf(gateway, "S%u", m_config.serviceCount > 0 ? (unsigned)m_config.services[0] : 0u);
				r.gateway = gateway;
				r.titleId = m_config.titleId;
				r.titleVersion = m_config.titleVersion;
				r.titleRegions = m_config.titleRegions;
				r.libraryBuild = m_config.libraryBuild;
				r.libraryQfe = m_config.libraryQfe;
				r.libraryVersion = m_config.libraryVersion;
				memset(r.userXuids, 0, sizeof(r.userXuids));
				for (int i = 0; i < m_config.userCount && i < XL_MAX_USERS; i++)
					memcpy(&r.userXuids[i], m_config.users[i] + XL_USER_XUID, 8);
				r.serviceCount = (uint32_t)m_config.serviceCount;
				memcpy(r.services, m_config.services, sizeof(r.services));
				r.time = Now();
				r.nonce = NewNonce();
				m_net->Random(r.authenticatorConfounder, 8);
				m_net->Random(r.serviceRequestConfounder, 8);
				m_kerberos.packet = XlBuildTgsRequest(r);
				m_kerberos.interval = kGatewayInterval;
			}
			else
			{
				XlAsRequest r;
				r.titleId = m_config.titleId;
				r.titleVersion = m_config.titleVersion;
				r.libraryVersion = m_config.libraryVersion;
				if (m_asWhich == -1)
				{
					r.name = m_config.serial;
					r.domain = "";
					r.realm = XL_MACS_REALM;
					r.serviceRealm = XL_MACS_REALM;
					memcpy(r.key, m_config.onlineKey, 16);
					memcpy(m_asKey, r.key, 16);
				}
				else if (m_asWhich == 0)
				{
					FromRecord(m_machineAccount, &r);
					r.serviceRealm = "XBOX.COM";
					memcpy(m_asKey, r.key, 16);
				}
				else
				{
					FromRecord(m_config.users[m_asWhich - 1], &r);
					r.serviceRealm = "XBOX.COM";
					r.compoundTicket = m_tgt;
					XlCompoundKey(r.key, m_tgtSessionKey, r.compoundKey);
					memcpy(m_asKey, r.compoundKey, 16);
				}
				FillTime(m_net, Now(), &r);
				r.nonce = NewNonce();
				m_kerberos.packet = XlBuildAsRequest(r);
				m_kerberos.interval = kKdcInterval;
			}
			m_kerberos.address = address;
			SendKerberos(address, m_kerberos.packet);
			m_kerberos.nextSend = now + m_kerberos.interval;
		}
		return;
	}
	if (m_state == KEY_EXCHANGE || m_state == CONNECTING || m_state == CONNECTED)
		PollGateway();
}

// ---- HTTP ----

XlBytes XlHttpRequest(uint32_t serviceId, const std::string &path, const XlBytes &body)
{
	char head[512];
	int n = sprintf(head, "POST %.400s HTTP/1.0\r\nUser-Agent: %x/1.00.5849\r\nContent-type: xon/%x\r\nContent-Length: %u\r\n\r\n",
	                path.c_str(), (unsigned)serviceId, (unsigned)serviceId, (unsigned)body.size());
	XlBytes out(head, head + n);
	out.insert(out.end(), body.begin(), body.end());
	return out;
}

XlBytes XlHttpGet(uint32_t serviceId, const std::string &path)
{
	char head[512];
	int n = sprintf(head, "GET %.400s HTTP/1.0\r\nUser-Agent: %x/1.00.5849\r\n\r\n", path.c_str(), (unsigned)serviceId);
	return XlBytes(head, head + n);
}

bool XlHttpReply(const std::vector<uint8_t> &data, bool complete, int *status, int32_t *error, XlBytes *body)
{
	std::string text(data.begin(), data.end());
	size_t end = text.find("\r\n\r\n");
	if (end == std::string::npos)
		return false;
	*status = 0;
	*error = 0;
	long contentLength = -1;
	size_t lineEnd = text.find("\r\n");
	sscanf(text.substr(0, lineEnd).c_str(), "HTTP/%*d.%*d %d", status);
	size_t at = lineEnd + 2;
	while (at < end)
	{
		size_t next = text.find("\r\n", at);
		std::string line = text.substr(at, next - at);
		size_t colon = line.find(':');
		if (colon != std::string::npos)
		{
			std::string name = line.substr(0, colon);
			for (size_t i = 0; i < name.size(); i++)
				name[i] = (char)tolower((unsigned char)name[i]);
			const char *value = line.c_str() + colon + 1;
			while (*value == ' ')
				value++;
			if (name == "content-length")
				contentLength = strtol(value, NULL, 10);
			else if (name == "x-err")
				*error = (int32_t)strtoul(value, NULL, 16);
		}
		at = next + 2;
	}
	size_t bodyStart = end + 4;
	if (contentLength >= 0)
	{
		if (data.size() < bodyStart + (size_t)contentLength)
			return false;
		body->assign(data.begin() + bodyStart, data.begin() + bodyStart + contentLength);
		return true;
	}
	if (!complete)
		return false;
	body->assign(data.begin() + bodyStart, data.end());
	return true;
}
