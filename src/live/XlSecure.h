// (Not in the original.) The secure connection to Xbox Live's security
// gateway, as the retail (5849) network library makes it (its ip.cpp, read
// from its code, and checked against the MS online dashboard in xemu):
//
//   - the key exchange: UDP to the gateway's port 3074, a packet starting
//     with SPI 0 then tagged elements: the Xbox's header (0x5802), its
//     Diffie-Hellman value (0x5880, Oakley group 1, 768 bits), the AP-REQ
//     for the gateway's ticket (0x5882) whose checksum is an HMAC of the
//     header and the value, and padding (0x5886) to 1336 bytes. The
//     gateway's answer (0x5803) has its value, a block of settings and an
//     AP-REP carrying an HMAC of the rest;
//   - the keys: five HMAC-SHA1 rounds over the shared secret and both
//     sides' nonces, keyed with the ticket's session key: an HMAC key, a
//     triple DES key and an IV seed each way;
//   - XSP: each packet's SPI, its body in triple DES (CBC, the IV made from
//     the sequence number), then the sequence number's low 16 bits and a
//     10-byte HMAC. The gateway's own messages (kind 0) are a type and a
//     length, then their data.
//
// Pure logic, as XlKerberos: the caller supplies the random bytes. See
// XlSecure.cpp.
#pragma once

#include "XlTypes.h"

#include <string>

#include "XlDer.h"
#include "XlKerberos.h"

#define XL_GATEWAY_PORT 3074
#define XL_DH_SIZE 96

// a^e mod m, little-endian numbers of words 32-bit words (m odd).
void XlModExp(uint32_t *result, const uint32_t *a, const uint32_t *e, const uint32_t *m, int words);
// Oakley group 1 (768 bits, generator 2), as the Xbox writes the numbers:
// 96 bytes, little-endian.
void XlDhPublic(const uint8_t secret[XL_DH_SIZE], uint8_t value[XL_DH_SIZE]);
void XlDhShared(const uint8_t secret[XL_DH_SIZE], const uint8_t peerValue[XL_DH_SIZE], uint8_t shared[XL_DH_SIZE]);
// A value the library refuses: 0, 1, or p - 1 and up.
bool XlDhValueInvalid(const uint8_t value[XL_DH_SIZE]);

// One direction's keys.
struct XlXspKeys
{
	uint8_t hmacKey[16];
	uint8_t desKey[24];
	uint8_t ivSeed[8];
	int triple;            // 3DES (else DES with the first 8 bytes)
};
// The Xbox's sending and receiving keys (CXnIp::SecRegSetKey).
void XlDeriveXspKeys(const uint8_t sessionKey[16], const uint8_t shared[XL_DH_SIZE], const uint8_t xboxNonce[8],
                     const uint8_t gatewayNonce[8], XlXspKeys *send, XlXspKeys *receive);
// The IV for a sequence number (CXnIp::IpCalcIvAtSeq).
void XlXspIv(const uint8_t seed[8], uint32_t sequence, uint8_t iv[8]);

// The key exchange request (0x5802 ...).
struct XlKeyExRequest
{
	uint32_t spi;                    // the Xbox's, low byte 0
	uint8_t nonce[8];
	uint32_t keyId;                  // (+20; 0 seen)
	bool primary;                    // the logon's gateway
	uint8_t dhValue[XL_DH_SIZE];
	XlApRequest ap;                  // (its checksum is filled in)
	uint8_t padding[1336];           // random bytes for 0x5886
};
// The UDP payload (1336 bytes).
XlBytes XlBuildKeyExRequest(const XlKeyExRequest &request);

// The gateway's answer.
struct XlKeyExReply
{
	uint32_t gatewaySpi;
	uint8_t gatewayNonce[8];
	uint16_t flags;
	uint8_t settings[32];            // the header's encrypted block, decrypted
	uint8_t dhValue[XL_DH_SIZE];
	XlBytes config;                  // 0x5887, decrypted (if any)
	XlXspKeys send;
	XlXspKeys receive;
	uint64_t matchedTime;            // which authenticator it answered
};
// Checks and reads it: the request's SPI, nonce and Diffie-Hellman secret,
// the session key, the authenticator times sent. FALSE if anything's off.
bool XlParseKeyExReply(const uint8_t *data, size_t length, const uint8_t sessionKey[16], uint32_t spi,
                       const uint8_t nonce[8], const uint8_t dhSecret[XL_DH_SIZE], const uint64_t *times,
                       int timeCount, XlKeyExReply *reply);

// An XSP packet's contents: a gateway message (kind 0: its type, length
// and data) or a TCP segment or UDP datagram, its header compressed.
#define XL_XSP_MESSAGE 0
#define XL_XSP_TCP 1
#define XL_XSP_UDP 4
#define XL_TCP_FIN 0x01
#define XL_TCP_SYN 0x02
#define XL_TCP_RST 0x04
#define XL_TCP_PSH 0x08
#define XL_TCP_ACK 0x10
struct XlXspPacket
{
	int type;                 // XL_XSP_MESSAGE, XL_XSP_TCP or XL_XSP_UDP
	uint16_t sourcePort;
	uint16_t destPort;
	// TCP's header (without the ports, checksum and urgent pointer).
	uint32_t tcpSequence;
	uint32_t tcpAck;
	uint8_t tcpHeaderLength;  // 20 + the options' length
	uint8_t tcpFlags;
	uint16_t tcpWindow;
	// A message: all of it. TCP: the options, then the data. UDP: the data.
	XlBytes data;
};
void XlXspPacketInit(XlXspPacket *packet, int type);
XlBytes XlXspSeal(const XlXspKeys &keys, uint32_t spi, uint32_t sequence, const XlXspPacket &packet);
// FALSE if the HMAC or the layout is wrong (or it's a kind not handled:
// voice). sequenceHigh: the top 16 bits of the sequence number expected.
bool XlXspOpen(const XlXspKeys &keys, const uint8_t *data, size_t length, uint16_t sequenceHigh, uint32_t *spi,
               uint32_t *sequence, XlXspPacket *packet);
// A gateway message: its type, its length, its data.
XlBytes XlSecureMessage(uint16_t type, const XlBytes &data);
