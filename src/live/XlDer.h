// (Not in the original.) ASN.1 DER, as much as Kerberos needs: values are
// built bottom-up into byte vectors, and read back item by item. See
// XlDer.cpp.
#pragma once

#include "XlTypes.h"

#include <string>
#include <vector>

typedef std::vector<uint8_t> XlBytes;

// Tags.
#define XL_DER_BOOLEAN 0x01
#define XL_DER_INTEGER 0x02
#define XL_DER_BIT_STRING 0x03
#define XL_DER_OCTET_STRING 0x04
#define XL_DER_GENERALIZED_TIME 0x18
#define XL_DER_GENERAL_STRING 0x1B
#define XL_DER_SEQUENCE 0x30
#define XL_DER_CONTEXT(n) (0xA0 | (n))       // [n], constructed
#define XL_DER_APPLICATION(n) (0x60 | (n))   // [APPLICATION n], constructed

// Building.
XlBytes XlDerTlv(uint8_t tag, const XlBytes &content);
XlBytes XlDerTlv(uint8_t tag, const void *content, size_t length);
XlBytes XlDerInteger(int64_t value);
XlBytes XlDerOctets(const void *data, size_t length);
XlBytes XlDerGeneralString(const std::string &text);
// A FILETIME (100 ns since 1601, UTC) as "YYYYMMDDHHMMSSZ" (years past
// 2037 are 2037, as the Xbox's).
XlBytes XlDerTime(uint64_t fileTime);
XlBytes XlDerTimeText(const char *text);
// A 32-bit flags BIT STRING (the most significant bit first).
XlBytes XlDerFlags(uint32_t flags);
// [n] around a value.
XlBytes XlDerContext(int n, const XlBytes &value);
// The items one after another (for a SEQUENCE's content).
void XlDerAppend(XlBytes &to, const XlBytes &item);

// Reading.
struct XlDerItem
{
	uint8_t tag;
	const uint8_t *data;    // the content
	size_t length;
	const uint8_t *start;   // the whole item, tag and all
	size_t size;
};
// The item at *p (before end), *p moved past it; FALSE if malformed.
bool XlDerNext(const uint8_t **p, const uint8_t *end, XlDerItem *item);
// The single item filling buffer.
bool XlDerParse(const uint8_t *data, size_t length, XlDerItem *item);
// In a constructed item's content: the [n] field's value (the item inside
// the [n]); FALSE if it's not there.
bool XlDerField(const XlDerItem &sequence, int n, XlDerItem *value);
// The value inside a constructed item (a SEQUENCE in an [APPLICATION n]).
bool XlDerInner(const XlDerItem &outer, XlDerItem *inner);
bool XlDerGetInteger(const XlDerItem &item, int64_t *value);
std::string XlDerGetString(const XlDerItem &item);
// A GeneralizedTime as a FILETIME.
bool XlDerGetTime(const XlDerItem &item, uint64_t *fileTime);
