// (Not in the original.) Xbox Live's Kerberos: see XlKerberos.h.
//
// As the retail library builds the AS-REQ (XkerbBuildAsRequest):
//   - pre-authentication, in this order: 205 (echo, if any), 204, 206, 2,
//     130 (a user's compound identity), 131 (each added at the front but
//     131, added at the end, and 130, added first);
//   - 204 (KerbAddPrePreAuth, 48 bytes): the time (8 bytes), then the
//     HMAC-SHA1 of the name (upper case, zero-padded to 16 bytes) keyed
//     with the key, then the SHA-1 of the first 8 bytes of the HMAC of the
//     name twice and the time;
//   - 206 (KerbAddClientVersionPreAuth): an HMAC-SHA1 of the text
//     "Xbox Version=... Title=0x... TitleVersion=..." (with its 0) keyed
//     with the nonce key (KerbComputeKdcRequestNonceHmacKey) for nonce 0
//     (the request's nonce isn't chosen yet when it's made), then the text;
//   - 2: the PA-ENC-TS-ENC (the time to the second and its microseconds)
//     RC4-HMAC encrypted with the key, usage 1, no key version;
//   - 131: a fixed PAC request;
//   - the body: KDC options 0x00010000 (canonicalize), the client name
//     (type 10, "name@domain"), the realm, krbtgt/<service realm> (type 2),
//     till 2037-09-13 02:48:05, the nonce, encryption type 23 only.
//
// And the reply (XkerbVerifyAsReply, XkerbVerifyTgsReply): the encrypted
// part with the key (the AS-REQ's, or the session key for a TGS-REQ), usage
// 8; its nonce must be one sent; the session key must be type 23, 16 bytes.
// Pre-authentication 203 is the machine account service's new account, 202
// the service addresses (a TGS-REP must have it), each RC4-HMAC encrypted
// (usage 1203, 1202) with the nonce key of a nonce sent.
#include "XlKerberos.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "XlCrypto.h"

static bool ReadPrincipal(const XlDerItem &name, std::string *first, std::string *second);

static const char *const kTill = "20370913024805Z";
static const uint32_t kKdcOptions = 0x00010000;
static const uint8_t kPacRequest[] = {0x30, 0x0F, 0xA0, 0x03, 0x01, 0x01, 0xFF, 0xA1, 0x08,
                                      0x30, 0x06, 0x02, 0x01, 0x0D, 0x02, 0x01, 0x0E};

std::string XlClientName(const std::string &name, const std::string &domain)
{
	std::string text = domain.empty() ? name : name + "@" + domain;
	if (text.size() > 63)
		text.resize(63);
	for (size_t i = 0; i < text.size(); i++)
	{
		if (text[i] == ' ')
			text[i] = '_';
	}
	return text;
}

void XlPrePreAuth(const std::string &name, const uint8_t key[16], uint64_t time, uint8_t out[48])
{
	uint8_t upper[16];
	memset(upper, 0, sizeof(upper));
	for (size_t i = 0; i < name.size() && i < 16 && name[i] != 0; i++)
		upper[i] = (uint8_t)toupper((unsigned char)name[i]);
	for (int i = 0; i < 8; i++)
		out[i] = (uint8_t)(time >> (i * 8));
	XlHmacSha1(key, 16, upper, 16, NULL, 0, out + 8);
	uint8_t twice[20];
	XlHmacSha1(key, 16, upper, 16, upper, 16, twice);
	XlSha1 sha;
	XlSha1Init(&sha);
	XlSha1Update(&sha, twice, 8);
	XlSha1Update(&sha, out, 8);
	XlSha1Final(&sha, out + 28);
}

void XlNonceHmacKey(const uint8_t key[16], uint32_t nonce, uint8_t out[16])
{
	uint8_t signatureKey[16];
	XlHmacMd5(key, 16, "signaturekey", 13, NULL, 0, signatureKey);
	uint8_t salted[8] = {0x02, 0x04, 0, 0, (uint8_t)nonce, (uint8_t)(nonce >> 8), (uint8_t)(nonce >> 16),
	                     (uint8_t)(nonce >> 24)};   // (1026, then the nonce)
	uint8_t digest[16];
	XlMd5Digest(salted, sizeof(salted), digest);
	XlHmacMd5(signatureKey, 16, digest, 16, NULL, 0, out);
}

void XlCompoundKey(const uint8_t userKey[16], const uint8_t ticketSessionKey[16], uint8_t out[16])
{
	uint8_t signatureKey[16];
	XlHmacMd5(userKey, 16, "signaturekey", 13, NULL, 0, signatureKey);
	uint8_t salted[20] = {0x00, 0x04, 0, 0};   // (1024)
	memcpy(salted + 4, ticketSessionKey, 16);
	uint8_t digest[16];
	XlMd5Digest(salted, sizeof(salted), digest);
	XlHmacMd5(signatureKey, 16, digest, 16, NULL, 0, out);
}

XlBytes XlClientVersionPreAuth(const uint8_t key[16], uint32_t nonce, uint32_t titleId, uint32_t titleVersion,
                               const std::string &libraryVersion)
{
	char text[128];
	int n = sprintf(text, "Xbox Version=%.40s Title=0x%08X TitleVersion=%d", libraryVersion.c_str(), (unsigned)titleId,
	                (int)titleVersion);
	uint8_t nonceKey[16];
	XlNonceHmacKey(key, nonce, nonceKey);
	XlBytes out(20 + n + 1);
	memcpy(&out[20], text, n + 1);
	XlHmacSha1(nonceKey, 16, &out[20], n + 1, NULL, 0, &out[0]);
	return out;
}

static XlBytes PaData(int type, const XlBytes &value)
{
	XlBytes seq;
	XlDerAppend(seq, XlDerContext(1, XlDerInteger(type)));
	XlDerAppend(seq, XlDerContext(2, XlDerOctets(value.empty() ? NULL : &value[0], value.size())));
	return XlDerTlv(XL_DER_SEQUENCE, seq);
}

static XlBytes EncryptedData(const uint8_t key[16], uint32_t usage, const uint8_t confounder[8],
                             const XlBytes &plain)
{
	XlBytes cipher(plain.size() + 24);
	XlRc4HmacEncrypt(key, usage, confounder, plain.empty() ? NULL : &plain[0], plain.size(), &cipher[0]);
	XlBytes seq;
	XlDerAppend(seq, XlDerContext(0, XlDerInteger(23)));
	XlDerAppend(seq, XlDerContext(2, XlDerOctets(&cipher[0], cipher.size())));
	return XlDerTlv(XL_DER_SEQUENCE, seq);
}

static XlBytes PrincipalName(int type, const std::string &first, const std::string &second)
{
	XlBytes names;
	XlDerAppend(names, XlDerGeneralString(first));
	if (!second.empty())
		XlDerAppend(names, XlDerGeneralString(second));
	XlBytes seq;
	XlDerAppend(seq, XlDerContext(0, XlDerInteger(type)));
	XlDerAppend(seq, XlDerContext(1, XlDerTlv(XL_DER_SEQUENCE, names)));
	return XlDerTlv(XL_DER_SEQUENCE, seq);
}

XlBytes XlBuildAsRequest(const XlAsRequest &request)
{
	// The encrypted timestamp.
	XlBytes timestamp;
	XlDerAppend(timestamp, XlDerContext(0, XlDerTime(request.time)));
	XlDerAppend(timestamp, XlDerContext(1, XlDerInteger((int64_t)(request.time / 10 % 1000000))));
	bool compound = !request.compoundTicket.empty();
	XlBytes encryptedTimestamp = EncryptedData(compound ? request.compoundKey : request.key, 1, request.confounder,
	                                           XlDerTlv(XL_DER_SEQUENCE, timestamp));

	uint8_t prePreAuth[48];
	XlPrePreAuth(request.name, request.key, request.prePreAuthTime, prePreAuth);

	XlBytes padata;
	if (!request.echo.empty())
		XlDerAppend(padata, PaData(XL_PA_XBOX_ECHO, request.echo));
	XlDerAppend(padata, PaData(XL_PA_XBOX_PRE_PRE_AUTH, XlBytes(prePreAuth, prePreAuth + 48)));
	// (Nonce 0: the AS-REQ's isn't chosen yet when the library makes it.)
	XlDerAppend(padata, PaData(XL_PA_XBOX_CLIENT_VERSION,
	                           XlClientVersionPreAuth(request.key, 0, request.titleId, request.titleVersion,
	                                                  request.libraryVersion)));
	XlDerAppend(padata, PaData(XL_PA_ENC_TIMESTAMP, encryptedTimestamp));
	if (compound)
		XlDerAppend(padata, PaData(XL_PA_COMPOUND_IDENTITY, XlDerTlv(XL_DER_SEQUENCE, request.compoundTicket)));
	XlDerAppend(padata, PaData(XL_PA_PAC_REQUEST, XlBytes(kPacRequest, kPacRequest + sizeof(kPacRequest))));

	XlBytes body;
	XlDerAppend(body, XlDerContext(0, XlDerFlags(kKdcOptions)));
	XlDerAppend(body, XlDerContext(1, PrincipalName(10, XlClientName(request.name, request.domain), "")));
	XlDerAppend(body, XlDerContext(2, XlDerGeneralString(request.realm)));
	XlDerAppend(body, XlDerContext(3, PrincipalName(2, "krbtgt", request.serviceRealm)));
	XlDerAppend(body, XlDerContext(5, XlDerTimeText(kTill)));
	// (A signed 32-bit INTEGER, as the library has it: a nonce with the top
	// bit set is negative.)
	XlDerAppend(body, XlDerContext(7, XlDerInteger((int32_t)request.nonce)));
	XlDerAppend(body, XlDerContext(8, XlDerTlv(XL_DER_SEQUENCE, XlDerInteger(23))));

	XlBytes seq;
	XlDerAppend(seq, XlDerContext(1, XlDerInteger(5)));
	XlDerAppend(seq, XlDerContext(2, XlDerInteger(XL_KRB_AS_REQ)));
	XlDerAppend(seq, XlDerContext(3, XlDerTlv(XL_DER_SEQUENCE, padata)));
	XlDerAppend(seq, XlDerContext(4, XlDerTlv(XL_DER_SEQUENCE, body)));
	return XlDerTlv((uint8_t)XL_DER_APPLICATION(XL_KRB_AS_REQ), XlDerTlv(XL_DER_SEQUENCE, seq));
}

// ---- TGS-REQ ----
//
// As the retail library builds it (XkerbBuildTgsRequest):
//   - pre-authentication 201, 206, 1, 131: the service request, RC4-HMAC
//     encrypted (usage 1201) with the nonce key of the session key and the
//     nonce; the client version (keyed with the session key and the nonce,
//     which is chosen first here); the AP-REQ; a PAC request of FALSE;
//   - the body: KDC options 0x00010000, the realm, sg/S<n> (type 2), till
//     2037-09-13 02:48:05, the nonce (signed), type 23 only;
//   - the AP-REQ (KerbCreateApRequest): no options, the ticket, the
//     authenticator encrypted with the session key, usage 7: the client's
//     realm and name (type 10), an RSA-MD5 checksum (type 7) of the body,
//     the microseconds, the time, and the nonce again as the sequence
//     number (unsigned there).

static void Put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void Put32le(uint8_t *p, uint32_t v)
{
	Put16(p, v);
	Put16(p + 2, v >> 16);
}

void XlServiceRequest(const XlTgsRequest &request, uint8_t out[108])
{
	memset(out, 0, 108);
	Put16(out, 1);                  // version
	Put16(out + 2, 108);            // size
	Put16(out + 4, 1);              // the library's version: 1.0
	Put16(out + 6, 0);
	Put16(out + 8, request.libraryBuild);
	Put16(out + 10, request.libraryQfe);
	Put32le(out + 12, request.titleId);
	Put32le(out + 16, request.titleVersion);
	Put32le(out + 20, request.titleRegions);
	for (int i = 0; i < XL_MAX_USERS; i++)
	{
		Put32le(out + 24 + i * 8, (uint32_t)request.userXuids[i]);
		Put32le(out + 28 + i * 8, (uint32_t)(request.userXuids[i] >> 32));
	}
	uint32_t count = request.serviceCount > XL_MAX_SERVICES ? XL_MAX_SERVICES : request.serviceCount;
	Put32le(out + 56, count);
	for (uint32_t i = 0; i < count; i++)
		Put32le(out + 60 + i * 4, request.services[i]);
}

XlBytes XlBuildApRequest(const XlApRequest &request)
{
	XlBytes cksum;
	XlDerAppend(cksum, XlDerContext(0, XlDerInteger(request.checksumType)));
	XlDerAppend(cksum, XlDerContext(1, XlDerOctets(request.checksum.empty() ? NULL : &request.checksum[0],
	                                               request.checksum.size())));
	XlBytes authenticator;
	XlDerAppend(authenticator, XlDerContext(0, XlDerInteger(5)));
	XlDerAppend(authenticator, XlDerContext(1, XlDerGeneralString(request.clientRealm)));
	XlDerAppend(authenticator, XlDerContext(2, PrincipalName(10, request.clientName, "")));
	XlDerAppend(authenticator, XlDerContext(3, XlDerTlv(XL_DER_SEQUENCE, cksum)));
	XlDerAppend(authenticator, XlDerContext(4, XlDerInteger((int64_t)(request.time / 10 % 1000000))));
	XlDerAppend(authenticator, XlDerContext(5, XlDerTime(request.time)));
	// (Unsigned here: a sequence number with the top bit set is positive.)
	XlDerAppend(authenticator, XlDerContext(7, XlDerInteger((int64_t)request.sequence)));
	XlBytes authenticatorBytes = XlDerTlv((uint8_t)XL_DER_APPLICATION(2), XlDerTlv(XL_DER_SEQUENCE, authenticator));

	XlBytes ap;
	XlDerAppend(ap, XlDerContext(0, XlDerInteger(5)));
	XlDerAppend(ap, XlDerContext(1, XlDerInteger(14)));
	XlDerAppend(ap, XlDerContext(2, XlDerFlags(request.options)));
	XlDerAppend(ap, XlDerContext(3, request.ticket));
	XlDerAppend(ap, XlDerContext(4, EncryptedData(request.sessionKey, request.usage, request.confounder,
	                                              authenticatorBytes)));
	return XlDerTlv((uint8_t)XL_DER_APPLICATION(14), XlDerTlv(XL_DER_SEQUENCE, ap));
}

XlBytes XlBuildTgsRequest(const XlTgsRequest &request)
{
	XlBytes body;
	XlDerAppend(body, XlDerContext(0, XlDerFlags(kKdcOptions)));
	XlDerAppend(body, XlDerContext(2, XlDerGeneralString(request.realm)));
	XlDerAppend(body, XlDerContext(3, PrincipalName(2, "sg", request.gateway)));
	XlDerAppend(body, XlDerContext(5, XlDerTimeText(kTill)));
	XlDerAppend(body, XlDerContext(7, XlDerInteger((int32_t)request.nonce)));
	XlDerAppend(body, XlDerContext(8, XlDerTlv(XL_DER_SEQUENCE, XlDerInteger(23))));
	XlBytes bodySeq = XlDerTlv(XL_DER_SEQUENCE, body);

	// The AP-REQ: an MD5 checksum of the body, the nonce as the sequence
	// number.
	XlApRequest ap;
	ap.ticket = request.ticket;
	memcpy(ap.sessionKey, request.sessionKey, 16);
	ap.clientName = request.clientName;
	ap.clientRealm = request.clientRealm;
	ap.options = 0;
	ap.checksumType = 7;
	ap.checksum.resize(16);
	XlMd5Digest(&bodySeq[0], bodySeq.size(), &ap.checksum[0]);
	ap.time = request.time;
	ap.sequence = request.nonce;
	ap.usage = 7;
	memcpy(ap.confounder, request.authenticatorConfounder, 8);
	XlBytes apReq = XlBuildApRequest(ap);

	uint8_t service[108];
	XlServiceRequest(request, service);
	uint8_t nonceKey[16];
	XlNonceHmacKey(request.sessionKey, request.nonce, nonceKey);
	XlBytes serviceRequest = EncryptedData(nonceKey, 1201, request.serviceRequestConfounder,
	                                       XlBytes(service, service + sizeof(service)));

	XlBytes clientVersion = XlClientVersionPreAuth(request.sessionKey, request.nonce, request.titleId,
	                                               request.titleVersion, request.libraryVersion);
	static const uint8_t noPac[] = {0x30, 0x05, 0xA0, 0x03, 0x01, 0x01, 0x00};

	XlBytes padata;
	XlDerAppend(padata, PaData(XL_PA_XBOX_SERVICE_REQUEST, serviceRequest));
	XlDerAppend(padata, PaData(XL_PA_XBOX_CLIENT_VERSION, clientVersion));
	XlDerAppend(padata, PaData(XL_PA_TGS_REQ, apReq));
	XlDerAppend(padata, PaData(XL_PA_PAC_REQUEST, XlBytes(noPac, noPac + sizeof(noPac))));

	XlBytes seq;
	XlDerAppend(seq, XlDerContext(1, XlDerInteger(5)));
	XlDerAppend(seq, XlDerContext(2, XlDerInteger(XL_KRB_TGS_REQ)));
	XlDerAppend(seq, XlDerContext(3, XlDerTlv(XL_DER_SEQUENCE, padata)));
	XlDerAppend(seq, XlDerContext(4, bodySeq));
	return XlDerTlv((uint8_t)XL_DER_APPLICATION(XL_KRB_TGS_REQ), XlDerTlv(XL_DER_SEQUENCE, seq));
}

static bool HasNonce(uint32_t nonce, const uint32_t *nonces, int count)
{
	for (int i = 0; i < count; i++)
	{
		if (nonces[i] == nonce)
			return true;
	}
	return false;
}

// An EncryptedData's cipher text decrypted (type 23 only).
static bool DecryptEncryptedData(const XlDerItem &encrypted, const uint8_t key[16], uint32_t usage, XlBytes *plain)
{
	XlDerItem field;
	int64_t type;
	if (!XlDerField(encrypted, 0, &field) || !XlDerGetInteger(field, &type) || type != 23 ||
	    !XlDerField(encrypted, 2, &field) || field.tag != XL_DER_OCTET_STRING || field.length < 24)
		return false;
	plain->resize(field.length - 24);
	return XlRc4HmacDecrypt(key, usage, field.data, field.length, plain->empty() ? NULL : &(*plain)[0]);
}

static bool ParseError(const XlDerItem &seq, XlKdcReply *reply)
{
	XlDerItem field;
	int64_t code;
	if (!XlDerField(seq, 6, &field) || !XlDerGetInteger(field, &code))
		return false;
	reply->errorCode = (int32_t)code;
	if (XlDerField(seq, 4, &field))
		XlDerGetTime(field, &reply->serverTime);
	if (XlDerField(seq, 12, &field) && field.tag == XL_DER_OCTET_STRING)
		reply->errorData.assign(field.data, field.data + field.length);
	return true;
}

// One of the Xbox's encrypted pre-authentication entries in a reply (203,
// the new machine account; 202, the service addresses), decrypted with the
// nonce key of a nonce sent: 0 not there, 1 read, -1 bad.
static int ParseXboxPreAuth(const XlDerItem &padata, int type, uint32_t usage, const uint8_t key[16],
                            const uint32_t *nonces, int nonceCount, uint8_t *out, size_t size)
{
	const uint8_t *p = padata.data;
	const uint8_t *end = padata.data + padata.length;
	XlDerItem entry;
	while (p < end)
	{
		if (!XlDerNext(&p, end, &entry))
			return -1;
		XlDerItem field;
		int64_t value;
		if (!XlDerField(entry, 1, &field) || !XlDerGetInteger(field, &value) || value != type)
			continue;
		XlDerItem octets, encrypted;
		if (!XlDerField(entry, 2, &octets) || octets.tag != XL_DER_OCTET_STRING ||
		    !XlDerParse(octets.data, octets.length, &encrypted))
			return -1;
		for (int i = 0; i < nonceCount; i++)
		{
			uint8_t nonceKey[16];
			XlNonceHmacKey(key, nonces[i], nonceKey);
			XlBytes plain;
			if (DecryptEncryptedData(encrypted, nonceKey, usage, &plain))
			{
				if (plain.size() != size)
					return -1;
				memcpy(out, &plain[0], size);
				return 1;
			}
		}
		return -1;
	}
	return 0;
}

static uint32_t Get32le(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void XlReadServiceAddress(const uint8_t raw[XL_SERVICE_ADDRESS_SIZE], XlServiceAddress *address)
{
	address->result = (int32_t)Get32le(raw);
	for (int i = 0; i < XL_MAX_USERS; i++)
	{
		address->userResults[i] = (int32_t)Get32le(raw + 4 + i * 4);
		address->userFlags[i] = Get32le(raw + 20 + i * 4);
	}
	address->bandwidth = Get32le(raw + 36);
	memcpy(address->gatewayAddress, raw + 72, 4);
	for (int i = 0; i < XL_MAX_SERVICES; i++)
	{
		const uint8_t *entry = raw + 80 + i * 12;
		address->services[i].id = Get32le(entry);
		address->services[i].result = (int32_t)Get32le(entry + 4);
		address->services[i].port = (uint16_t)(entry[8] | (entry[9] << 8));
	}
}

bool XlParseKdcReply(const uint8_t *data, size_t length, const uint8_t key[16], const uint32_t *nonces,
                     int nonceCount, XlKdcReply *reply)
{
	memset(reply->sessionKey, 0, sizeof(reply->sessionKey));
	reply->messageType = 0;
	reply->errorCode = 0;
	reply->serverTime = 0;
	reply->errorData.clear();
	reply->clientRealm.clear();
	reply->clientName.clear();
	reply->ticket.clear();
	reply->nonce = 0;
	reply->authTime = reply->startTime = reply->endTime = 0;
	reply->hasMachineAccount = false;
	reply->hasServiceAddress = false;

	XlDerItem outer, seq, field;
	if (!XlDerParse(data, length, &outer) || !XlDerInner(outer, &seq) || seq.tag != XL_DER_SEQUENCE)
		return false;
	if (outer.tag == XL_DER_APPLICATION(XL_KRB_ERROR))
	{
		reply->messageType = XL_KRB_ERROR;
		return ParseError(seq, reply);
	}
	if (outer.tag == XL_DER_APPLICATION(XL_KRB_AS_REP))
		reply->messageType = XL_KRB_AS_REP;
	else if (outer.tag == XL_DER_APPLICATION(XL_KRB_TGS_REP))
		reply->messageType = XL_KRB_TGS_REP;
	else
		return false;

	if (XlDerField(seq, 2, &field))
	{
		int got = ParseXboxPreAuth(field, XL_PA_XBOX_ACCOUNT_CREATION, 1203, key, nonces, nonceCount,
		                           reply->machineAccount, sizeof(reply->machineAccount));
		if (got < 0)
			return false;
		reply->hasMachineAccount = got > 0;
		got = ParseXboxPreAuth(field, XL_PA_XBOX_SERVICE_ADDRESS, 1202, key, nonces, nonceCount,
		                       reply->serviceAddressRaw, sizeof(reply->serviceAddressRaw));
		if (got < 0)
			return false;
		reply->hasServiceAddress = got > 0;
		if (reply->hasServiceAddress)
			XlReadServiceAddress(reply->serviceAddressRaw, &reply->serviceAddress);
	}
	// (The library takes no service ticket without its addresses.)
	if (reply->messageType == XL_KRB_TGS_REP && !reply->hasServiceAddress)
		return false;
	if (!XlDerField(seq, 3, &field))
		return false;
	reply->clientRealm = XlDerGetString(field);
	if (XlDerField(seq, 4, &field))
	{
		std::string second;
		ReadPrincipal(field, &reply->clientName, &second);
	}
	XlDerItem ticket;
	if (!XlDerField(seq, 5, &ticket))
		return false;
	reply->ticket.assign(ticket.start, ticket.start + ticket.size);

	XlDerItem encrypted;
	XlBytes plain;
	if (!XlDerField(seq, 6, &encrypted) || !DecryptEncryptedData(encrypted, key, 8, &plain) || plain.empty())
		return false;
	XlDerItem part, inner;
	if (!XlDerParse(&plain[0], plain.size(), &part) ||
	    (part.tag != XL_DER_APPLICATION(25) && part.tag != XL_DER_APPLICATION(26)) || !XlDerInner(part, &inner))
		return false;
	// The session key: type 23, 16 bytes.
	XlDerItem sessionKey, keyField;
	int64_t value;
	if (!XlDerField(inner, 0, &sessionKey) || !XlDerField(sessionKey, 0, &keyField) ||
	    !XlDerGetInteger(keyField, &value) || value != 23 || !XlDerField(sessionKey, 1, &keyField) ||
	    keyField.tag != XL_DER_OCTET_STRING || keyField.length != 16)
		return false;
	memcpy(reply->sessionKey, keyField.data, 16);
	if (!XlDerField(inner, 2, &field) || !XlDerGetInteger(field, &value))
		return false;
	reply->nonce = (uint32_t)value;
	if (!HasNonce(reply->nonce, nonces, nonceCount))
		return false;
	if (XlDerField(inner, 5, &field))
		XlDerGetTime(field, &reply->authTime);
	if (XlDerField(inner, 6, &field))
		XlDerGetTime(field, &reply->startTime);
	if (XlDerField(inner, 7, &field))
		XlDerGetTime(field, &reply->endTime);
	return true;
}

static const uint8_t kOnlineKeyHmac[16] = {0x60, 0x59, 0xE8, 0x2E, 0xDF, 0xBF, 0x7F, 0xD3,
                                           0x23, 0x35, 0x74, 0x2A, 0x64, 0x8B, 0xB1, 0x2C};

void XlMachineServiceKey(const uint8_t hdKey[16], const uint8_t storedOnlineKey[16], uint8_t key[16])
{
	uint8_t rc4Key[20];
	XlHmacSha1(kOnlineKeyHmac, 16, hdKey, 16, NULL, 0, rc4Key);
	memcpy(key, storedOnlineKey, 16);
	XlRc4 rc4;
	XlRc4Init(&rc4, rc4Key, sizeof(rc4Key));
	XlRc4Crypt(&rc4, key, 16);
}

// The first component (and the second, if any) of a PrincipalName.
static bool ReadPrincipal(const XlDerItem &name, std::string *first, std::string *second)
{
	XlDerItem names;
	if (!XlDerField(name, 1, &names) || names.tag != XL_DER_SEQUENCE)
		return false;
	const uint8_t *p = names.data;
	const uint8_t *end = names.data + names.length;
	XlDerItem part;
	if (!XlDerNext(&p, end, &part))
		return false;
	*first = XlDerGetString(part);
	if (second != NULL)
	{
		second->clear();
		if (p < end && XlDerNext(&p, end, &part))
			*second = XlDerGetString(part);
	}
	return true;
}

bool XlReadAsRequest(const uint8_t *data, size_t length, const uint8_t key[16], XlAsRequest *request)
{
	XlDerItem outer, seq, field, body;
	if (!XlDerParse(data, length, &outer) || outer.tag != XL_DER_APPLICATION(XL_KRB_AS_REQ) ||
	    !XlDerInner(outer, &seq) || !XlDerField(seq, 4, &body))
		return false;
	memcpy(request->key, key, 16);
	std::string clientName, krbtgt;
	if (!XlDerField(body, 1, &field) || !ReadPrincipal(field, &clientName, NULL) || !XlDerField(body, 2, &field))
		return false;
	request->realm = XlDerGetString(field);
	size_t at = clientName.find('@');
	request->name = clientName.substr(0, at);
	request->domain = at == std::string::npos ? "" : clientName.substr(at + 1);
	if (!XlDerField(body, 3, &field) || !ReadPrincipal(field, &krbtgt, &request->serviceRealm))
		return false;
	int64_t value;
	if (!XlDerField(body, 7, &field) || !XlDerGetInteger(field, &value))
		return false;
	request->nonce = (uint32_t)value;

	XlDerItem padata, entry;
	if (!XlDerField(seq, 3, &padata))
		return false;
	request->echo.clear();
	request->titleId = request->titleVersion = 0;
	request->libraryVersion.clear();
	bool timestamp = false;
	const uint8_t *p = padata.data;
	const uint8_t *end = padata.data + padata.length;
	while (p < end)
	{
		XlDerItem type, value2;
		if (!XlDerNext(&p, end, &entry) || !XlDerField(entry, 1, &type) || !XlDerGetInteger(type, &value) ||
		    !XlDerField(entry, 2, &value2))
			return false;
		if (value == XL_PA_XBOX_PRE_PRE_AUTH && value2.length == 48)
		{
			request->prePreAuthTime = 0;
			for (int i = 7; i >= 0; i--)
				request->prePreAuthTime = (request->prePreAuthTime << 8) | value2.data[i];
		}
		else if (value == XL_PA_XBOX_ECHO)
			request->echo.assign(value2.data, value2.data + value2.length);
		else if (value == XL_PA_XBOX_CLIENT_VERSION && value2.length > 20)
		{
			std::string text((const char *)value2.data + 20, value2.length - 20);
			char version[32] = "";
			unsigned titleId = 0;
			int titleVersion = 0;
			if (sscanf(text.c_str(), "Xbox Version=%31s Title=0x%x TitleVersion=%d", version, &titleId,
			           &titleVersion) == 3)
			{
				request->libraryVersion = version;
				request->titleId = titleId;
				request->titleVersion = (uint32_t)titleVersion;
			}
		}
		else if (value == XL_PA_ENC_TIMESTAMP)
		{
			XlDerItem encrypted, cipher;
			if (!XlDerParse(value2.data, value2.length, &encrypted) || !XlDerField(encrypted, 2, &cipher) ||
			    cipher.length < 24)
				return false;
			XlBytes plain(cipher.length - 24);
			if (plain.empty() ||
			    !XlRc4HmacDecrypt(key, 1, cipher.data, cipher.length, &plain[0], request->confounder))
				return false;
			XlDerItem ts, when;
			uint64_t seconds = 0;
			if (!XlDerParse(&plain[0], plain.size(), &ts) || !XlDerField(ts, 0, &when) ||
			    !XlDerGetTime(when, &seconds))
				return false;
			int64_t usec = 0;
			if (XlDerField(ts, 1, &when))
				XlDerGetInteger(when, &usec);
			request->time = seconds + (uint64_t)usec * 10;
			timestamp = true;
		}
	}
	return timestamp;
}
