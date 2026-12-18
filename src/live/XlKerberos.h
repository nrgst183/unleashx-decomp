// (Not in the original.) Xbox Live's Kerberos, as the retail (5849) Xbox
// Live library speaks it (its kerberos.cpp, read from its code, and checked
// byte for byte against what the MS online dashboard sends):
//
//   - an AS-REQ for a ticket-granting ticket, with the Xbox's own
//     pre-authentication: 204 (the name and the time, signed with the
//     key), 206 (the client's version, signed), 2 (the encrypted
//     timestamp) and 131 (asking for a PAC), plus 205 (echoing what the
//     KDC asked for) when it asked;
//   - the AS-REP: the session key and ticket, and for the machine account
//     service (MACS) the new machine account (pre-authentication 203);
//   - a KRB-ERROR's code and the KDC's time (to try again, the clock set).
//
// Every encryption is RC4-HMAC (type 23). Pure logic: the caller supplies
// the time, the nonce and the random bytes, so the requests are
// reproducible. See XlKerberos.cpp.
#pragma once

#include "XlTypes.h"

#include <string>
#include <vector>

#include "XlDer.h"

// The library version the requests carry (the MS online dashboard's: the
// 5849 library, its third build).
#define XL_LIBRARY_VERSION "1.00.5849.3"

// Message types.
#define XL_KRB_AS_REQ 10
#define XL_KRB_AS_REP 11
#define XL_KRB_TGS_REQ 12
#define XL_KRB_TGS_REP 13
#define XL_KRB_ERROR 30

// Pre-authentication types.
#define XL_PA_TGS_REQ 1
#define XL_PA_ENC_TIMESTAMP 2
#define XL_PA_COMPOUND_IDENTITY 130
#define XL_PA_PAC_REQUEST 131
#define XL_PA_XBOX_SERVICE_REQUEST 201
#define XL_PA_XBOX_SERVICE_ADDRESS 202
#define XL_PA_XBOX_ACCOUNT_CREATION 203
#define XL_PA_XBOX_PRE_PRE_AUTH 204
#define XL_PA_XBOX_ECHO 205
#define XL_PA_XBOX_CLIENT_VERSION 206

// Errors the KDC sends that mean "try again".
#define XL_KDC_ERR_PREAUTH_REQUIRED 25
#define XL_KRB_AP_ERR_SKEW 37

// An AS-REQ's inputs.
struct XlAsRequest
{
	// The account: its name (the gamertag, or the console's serial for the
	// machine account service) and its domain (none: ""), its realm, and its
	// key.
	std::string name;
	std::string domain;
	std::string realm;
	uint8_t key[16];
	// krbtgt/<this realm> is asked for: the account's realm, or "XBOX.COM"
	// for the machine account's ticket.
	std::string serviceRealm;
	// The title the request is for, and the library version.
	uint32_t titleId;
	uint32_t titleVersion;
	std::string libraryVersion;
	// FILETIMEs (100 ns since 1601, UTC): the encrypted timestamp's, and
	// pre-authentication 204's (the library reads the clock again, and a
	// second read in the same tick is 1 us later).
	uint64_t time;
	uint64_t prePreAuthTime;
	uint32_t nonce;
	uint8_t confounder[8];   // the encrypted timestamp's
	XlBytes echo;            // pre-authentication 205's data (none if empty)
	// A user signs in with the machine's ticket (or the one for the machine
	// and the users before it): pre-authentication 130 carries it, and the
	// timestamp is encrypted with the compound key
	// (XlCompoundKey(key, that ticket's session key)), as the reply is.
	XlBytes compoundTicket;  // (none if empty)
	uint8_t compoundKey[16];
};

// The key a user's AS-REQ with a compound identity uses
// (KerbComputeCompoundIdentityKey): HMAC-MD5 keyed with HMAC-MD5(the user's
// key, "signaturekey" and a 0) of MD5(1024, the ticket's session key).
void XlCompoundKey(const uint8_t userKey[16], const uint8_t ticketSessionKey[16], uint8_t out[16]);

// The AS-REQ (UDP to the KDC's port 88).
XlBytes XlBuildAsRequest(const XlAsRequest &request);
// Reads one back (as a KDC would), the encrypted timestamp decrypted with
// key: everything XlBuildAsRequest takes but the key. FALSE if it isn't an
// AS-REQ or the timestamp doesn't decrypt.
bool XlReadAsRequest(const uint8_t *data, size_t length, const uint8_t key[16], XlAsRequest *request);

// The machine account service (MACS.XBOXLIVE.COM): a console without a
// machine account asks it for one as the account "<serial>" in realm
// MACS.XBOX.COM, its key the console's online key (EEPROM setting 0x102),
// which is stored encrypted: RC4 keyed with an HMAC-SHA1 of the hard disk
// key.
#define XL_MACS_REALM "MACS.XBOX.COM"
void XlMachineServiceKey(const uint8_t hdKey[16], const uint8_t storedOnlineKey[16], uint8_t key[16]);

// The pieces, for the tests and the KDC's side.
void XlPrePreAuth(const std::string &name, const uint8_t key[16], uint64_t time, uint8_t out[48]);
void XlNonceHmacKey(const uint8_t key[16], uint32_t nonce, uint8_t out[16]);
XlBytes XlClientVersionPreAuth(const uint8_t key[16], uint32_t nonce, uint32_t titleId, uint32_t titleVersion,
                               const std::string &libraryVersion);
// The client's name as the request has it: "name@domain" (or the name),
// spaces as underscores.
std::string XlClientName(const std::string &name, const std::string &domain);

// An AP-REQ (KerbCreateApRequest): the ticket, and the authenticator
// encrypted with the session key: the client's realm and name (type 10), a
// checksum, the time (FILETIME), the sequence number.
struct XlApRequest
{
	XlBytes ticket;
	uint8_t sessionKey[16];
	std::string clientName;
	std::string clientRealm;
	uint32_t options;           // AP options
	int32_t checksumType;
	XlBytes checksum;
	uint64_t time;
	uint32_t sequence;
	uint32_t usage;             // 7 in a TGS-REQ, 11 to a gateway
	uint8_t confounder[8];
};
XlBytes XlBuildApRequest(const XlApRequest &request);

// A TGS-REQ's inputs: a ticket for the security gateway (sg/S<n>) with
// the services wanted, for the users signed in with the machine.
#define XL_MAX_USERS 4
#define XL_MAX_SERVICES 12
struct XlTgsRequest
{
	// The ticket-granting ticket: whose (the client's name and realm, as
	// the AS-REP had them), the ticket and its session key, and the realm
	// asked in ("XBOX.COM").
	std::string clientName;
	std::string clientRealm;
	XlBytes ticket;
	uint8_t sessionKey[16];
	std::string realm;
	std::string gateway;          // the gateway's name: "S<n>"
	// The service request (pre-authentication 201).
	uint32_t titleId;
	uint32_t titleVersion;
	uint32_t titleRegions;
	uint16_t libraryBuild;        // 5849
	uint16_t libraryQfe;          // 3
	uint64_t userXuids[XL_MAX_USERS];
	uint32_t serviceCount;
	uint32_t services[XL_MAX_SERVICES];
	std::string libraryVersion;   // pre-authentication 206's text
	// The authenticator's time (FILETIME), the nonce, the random bytes.
	uint64_t time;
	uint32_t nonce;
	uint8_t authenticatorConfounder[8];
	uint8_t serviceRequestConfounder[8];
};

XlBytes XlBuildTgsRequest(const XlTgsRequest &request);
// The service request's 108 bytes (pre-authentication 201, before it's
// encrypted).
void XlServiceRequest(const XlTgsRequest &request, uint8_t out[108]);

// The service addresses a TGS-REP carries (pre-authentication 202, 224
// bytes; the fields the retail library reads, XkerbVerifyTgsReply and its
// logon): the result, each user's result and flags, the bandwidth limit
// (CXoBase::XnLogonSetBwLimit: the top 24 bits, then the low byte), the
// security gateway's address (to XnLogon), and each service's result and
// port.
#define XL_SERVICE_ADDRESS_SIZE 224
struct XlServiceAddress
{
	int32_t result;                      // +0
	int32_t userResults[XL_MAX_USERS];   // +4
	uint32_t userFlags[XL_MAX_USERS];    // +20
	uint32_t bandwidth;                  // +36
	uint8_t gatewayAddress[4];           // +72 (an IPv4 address, in order)
	struct
	{
		uint32_t id;
		int32_t result;
		uint16_t port;
	} services[XL_MAX_SERVICES];         // +80, 12 bytes each
};
void XlReadServiceAddress(const uint8_t raw[XL_SERVICE_ADDRESS_SIZE], XlServiceAddress *address);

// A KDC's reply.
struct XlKdcReply
{
	int messageType;           // XL_KRB_AS_REP, XL_KRB_TGS_REP or XL_KRB_ERROR
	// An error's.
	int32_t errorCode;
	uint64_t serverTime;       // the KDC's clock
	XlBytes errorData;         // e-data
	// A ticket's.
	std::string clientRealm;
	std::string clientName;    // (its first component)
	XlBytes ticket;            // the Ticket, as received
	uint8_t sessionKey[16];
	uint32_t nonce;
	uint64_t authTime;
	uint64_t startTime;
	uint64_t endTime;
	// The machine account service's: the new account (pre-authentication
	// 203, 84 bytes: xuid, name, domain, realm, key), if it came.
	bool hasMachineAccount;
	uint8_t machineAccount[84];
	// A TGS-REP's: the service addresses.
	bool hasServiceAddress;
	uint8_t serviceAddressRaw[XL_SERVICE_ADDRESS_SIZE];
	XlServiceAddress serviceAddress;
};

// Reads an AS-REP or a TGS-REP (key: the AS-REQ's key, or the ticket's
// session key for a TGS-REQ) or a KRB-ERROR. nonces: the ones sent (the
// reply must have one of them). FALSE if it isn't one of those or doesn't
// decrypt.
bool XlParseKdcReply(const uint8_t *data, size_t length, const uint8_t key[16], const uint32_t *nonces,
                     int nonceCount, XlKdcReply *reply);
