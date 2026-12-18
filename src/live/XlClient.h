// (Not in the original.) The Xbox Live client: signing in (the console's
// machine account, the users, the services' ticket), the secure connection
// to the security gateway kept up, TCP connections through it, and HTTP
// requests to the services, as the retail (5849) library does them (its
// logon.cpp and ip.cpp, read from their code). Everything is driven by
// Poll() once a frame and goes through an XlNet (sockets, the clock), so
// it runs on a PC as well as on the Xbox. See XlClient.cpp and
// docs/XBOX_LIVE.md.
#pragma once

#include "XlTypes.h"

#include <string>
#include <vector>

#include "XlAccounts.h"
#include "XlKerberos.h"
#include "XlPresence.h"
#include "XlSecure.h"
#include "XlTcp.h"

// What the client needs from the platform.
class XlNet
{
public:
	virtual ~XlNet() {}
	virtual uint32_t NowMs() = 0;
	// The time (FILETIME: 100 ns since 1601, UTC).
	virtual uint64_t SystemTime() = 0;
	virtual void Random(uint8_t *out, size_t length) = 0;
	// UDP sockets (non-blocking): a handle, or -1. Addresses are 0xAABBCCDD
	// for A.B.C.D.
	virtual int UdpOpen() = 0;
	virtual void UdpClose(int socket) = 0;
	virtual bool UdpSend(int socket, uint32_t address, uint16_t port, const uint8_t *data, size_t length) = 0;
	// A datagram's length, or -1 if none is waiting.
	virtual int UdpReceive(int socket, uint8_t *buffer, size_t size, uint32_t *address, uint16_t *port) = 0;
	// The DNS servers to ask (the ones set by hand, else DHCP's).
	virtual int DnsServers(uint32_t *servers, int max) = 0;
	// The console's own address and network adapter's MAC (for its XNADDR).
	virtual void LocalAddress(uint32_t *address, uint8_t mac[6]) = 0;
};

// Results (the library's HRESULTs where it has them).
#define XL_PENDING 1
#define XL_OK 0
#define XL_E_NO_DNS ((int32_t)0x80151901)            // no DNS servers, or the names aren't found
#define XL_E_KDC_NO_ANSWER ((int32_t)0x80151006)     // XONLINE_E_LOGON_CANNOT_ACCESS_SERVICE
#define XL_E_KDC_REFUSED ((int32_t)0x80151005)       // the KDC said no (machine)
#define XL_E_USER_REFUSED ((int32_t)0x80151007)      // the KDC said no (a user)
#define XL_E_GATEWAY_NO_ANSWER ((int32_t)0x80151100)
#define XL_E_GATEWAY_CLOSED ((int32_t)0x80151101)
#define XL_E_NO_MACHINE_ACCOUNT ((int32_t)0x80151008)
#define XL_E_NO_SOCKET ((int32_t)0x80151009)             // a UDP socket couldn't be made

// Signing in.
struct XlLogonConfig
{
	// The title signing in, and the library it says it is.
	uint32_t titleId;
	uint32_t titleVersion;
	uint32_t titleRegions;
	std::string libraryVersion;      // "1.00.5849.3"
	uint16_t libraryBuild;           // 5849
	uint16_t libraryQfe;             // 3
	// The console: its machine account (if it has one), else what asks the
	// machine account service for one.
	bool hasMachineAccount;
	uint8_t machineAccount[XL_USER_SIZE];
	bool hasMachineIdentity;
	std::string serial;
	uint8_t onlineKey[16];
	// The users (keys in the clear) and the services wanted.
	int userCount;
	uint8_t users[XL_MAX_USERS][XL_USER_SIZE];
	int serviceCount;
	uint32_t services[XL_MAX_SERVICES];
	// The KDCs' names.
	std::string macsHost;            // MACS.XBOXLIVE.COM
	std::string asHost;              // AS.XBOXLIVE.COM
	std::string tgsHost;             // TGS.XBOXLIVE.COM
};
void XlLogonConfigInit(XlLogonConfig *config);
// The services asked for, as XOnlineLogon makes the list: each once; with
// users, presence (1) and 18 too; 6 brings 20, 19 brings 2, 18 brings 2 and
// 15; then in order. out: XL_MAX_SERVICES; returns how many.
int XlLogonServices(const uint32_t *services, int count, bool users, uint32_t *out);

class XlClient
{
public:
	enum State
	{
		IDLE,
		MACHINE_ACCOUNT,     // asking the machine account service for one
		MACHINE_TICKET,      // the machine's ticket-granting ticket
		USER_TICKETS,        // each user's (with the ones before)
		SERVICE_TICKET,      // the security gateway's ticket and the services
		KEY_EXCHANGE,        // with the gateway
		CONNECTING,          // keys made, waiting for the gateway's first packet
		CONNECTED,
		FAILED,
	};

	XlClient();
	~XlClient();
	void Start(XlNet *net, const XlLogonConfig &config);
	// Signs out: tells the gateway (0x5300) and closes everything.
	void Stop();
	void Poll();

	State GetState() const { return m_state; }
	int32_t Result() const { return m_result; }

	// A new machine account came (save it: config sector 1).
	bool m_newMachineAccount;
	uint8_t m_machineAccount[XL_USER_SIZE];
	// The services' addresses (once past SERVICE_TICKET), each user's result.
	XlServiceAddress m_services;
	int32_t m_userResults[XL_MAX_USERS];
	// The gateway's own messages that came (0x5309: presence values), raw.
	std::vector<XlBytes> m_gatewayMessages;

	// A TCP connection to a service (once CONNECTED): NULL if it's not
	// known. The client keeps the object; Release it when done.
	XlTcpConnection *ConnectService(uint32_t serviceId);
	void Release(XlTcpConnection *connection);
	// Sends a gateway message (0x5302 pulses and the like).
	void SendGatewayMessage(uint16_t type, const XlBytes &data);

	// Presence and friends (once CONNECTED), per user (0..):
	// the alive's result (XL_PENDING until it comes), the friend list.
	int32_t PresenceResult(int user) const { return m_presence[user].result; }
	const std::vector<XlFriend> &Friends(int user) const { return m_presence[user].friends; }
	// Counts changes to the friend lists (the screen redraws).
	uint32_t m_friendsChanged;
	// The user's own state (XL_FRIEND_ONLINE...), sent in the next pulse.
	void SetPresenceState(int user, uint32_t state, const uint8_t session[8]);
	// The friend operations (queued; their results show in the list).
	void FriendRequest(int user, uint64_t xuid);
	void FriendRequestByName(int user, const std::string &gamertag);
	void FriendRemove(int user, uint64_t xuid);
	// answer: 0 no, 1 yes, 2 no and block.
	void FriendAnswer(int user, uint64_t xuid, int answer);
	// answer: 0 no, 1 yes, 2 no and remove the friend.
	void InviteAnswer(int user, uint64_t xuid, const uint8_t session[8], int answer);

	// A file from a service (an HTTP GET, as XOnlineDownloadFile): its state
	// (XL_PENDING, XL_OK with m_download, or a failure).
	void Download(uint32_t service, const std::string &path);
	int32_t DownloadResult() const { return m_downloadResult; }
	XlBytes m_download;

private:
	struct Pending
	{
		bool active;
		uint32_t address;
		uint16_t port;
		XlBytes packet;
		uint32_t nextSend;
		int tries;
		int maxTries;
		uint32_t interval;
	};

	void Fail(int32_t result);
	bool Resolve(const std::string &host, uint32_t *address);
	void SendKerberos(uint32_t address, const XlBytes &packet);
	void PollKerberosSocket();
	void OnKdcReply(const uint8_t *data, size_t length);
	void StartAs(int which);   // -1 the machine account service, 0 the machine, 1.. a user
	void StartTgs();
	void StartKeyExchange();
	void SendKeyExchange();
	void PollGateway();
	void PollPresence();
	void QueueHttp(int kind, int user, uint32_t service, const char *path, const XlBytes &body);
	void OnHttpDone(bool ok, const XlBytes &body);
	void SendXsp(const XlXspPacket &packet);
	void OnXsp(const uint8_t *data, size_t length);
	uint64_t Now();
	uint32_t NewNonce();

	XlNet *m_net;
	XlLogonConfig m_config;
	State m_state;
	int32_t m_result;
	int m_kerberosSocket;
	int m_gatewaySocket;
	// DNS.
	std::string m_dnsHost;
	uint16_t m_dnsId;
	uint32_t m_dnsNext;
	int m_dnsTries;
	std::vector<uint32_t> m_dnsResult;
	std::string m_resolvedHost;
	uint32_t m_resolvedAddress;
	// Kerberos.
	int64_t m_clockOffset;              // the KDC's time less ours
	int m_skewRetries;
	int m_asWhich;
	uint8_t m_asKey[16];                // the key the reply is in
	uint32_t m_nonces[8];
	int m_nonceCount;
	Pending m_kerberos;
	XlBytes m_tgt;                      // the machine's, then with the users
	uint8_t m_tgtSessionKey[16];
	std::string m_tgtClientName;
	std::string m_tgtClientRealm;
	XlTgsRequest m_tgs;
	// The gateway.
	uint32_t m_gatewayAddress;
	XlBytes m_gatewayTicket;
	uint8_t m_gatewaySessionKey[16];
	std::string m_gatewayClient;
	std::string m_gatewayClientRealm;
	XlKeyExRequest m_keyEx;
	uint8_t m_dhSecret[XL_DH_SIZE];
	uint64_t m_authTimes[8];
	int m_authTimeCount;
	uint32_t m_keyExNext;
	int m_keyExTries;
	XlXspKeys m_send;
	XlXspKeys m_receive;
	uint32_t m_gatewaySpi;
	uint32_t m_sendSequence;
	uint32_t m_receiveSequence;
	uint32_t m_lastHeard;
	uint32_t m_nextPulse;
	uint32_t m_nextInit;
	uint32_t m_lastValues;              // the last presence values' sequence number
	// TCP.
	std::vector<XlTcpConnection *> m_connections;
	uint16_t m_nextPort;
	// Presence.
	struct PresenceUser
	{
		int32_t result;
		uint32_t aliveSequence;
		std::vector<XlFriend> friends;
		uint32_t friendListVersion;
		XlPresenceState state;
	};
	struct HttpJob
	{
		int kind;
		int user;
		uint32_t service;
		std::string path;
		XlBytes body;
		bool get;
	};
	PresenceUser m_presence[XL_MAX_USERS];
	XlPresenceContext m_presenceContext;
	uint8_t m_sessionKey[24];
	uint8_t m_gatewaySettings[32];
	std::vector<HttpJob> m_jobs;
	XlTcpConnection *m_job;
	std::vector<XlTcpConnection *> m_closing;
	HttpJob m_jobInfo;
	uint32_t m_jobStarted;
	bool m_presenceStarted;
	uint32_t m_nextDequeue;
	bool m_dequeueDue;
	bool m_statePending;
	bool m_challengeSent;
	XlBytes m_challenge;
	int32_t m_downloadResult;
};

// An HTTP request to a service, as the retail library sends one: "POST
// <path> HTTP/1.0", "User-Agent: <service, hex>/1.00.5849", "Content-type:
// xon/<service, hex>", "Content-Length", then the body.
XlBytes XlHttpRequest(uint32_t serviceId, const std::string &path, const XlBytes &body);
// A GET: "GET <path> HTTP/1.0", the same User-Agent, no body.
XlBytes XlHttpGet(uint32_t serviceId, const std::string &path);
// A reply, once it's all there: the status, X-Err (an HRESULT; 0 if
// none), the body. FALSE while more is to come (complete: the connection
// is closed, so whatever came is all).
bool XlHttpReply(const std::vector<uint8_t> &data, bool complete, int *status, int32_t *error, XlBytes *body);
