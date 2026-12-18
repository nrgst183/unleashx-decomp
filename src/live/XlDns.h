// (Not in the original.) DNS for the Xbox Live client: an A query and its
// answer. The client asks the Xbox's own DNS servers itself, since RXDK's
// network library ignores the ones set by hand (an Xbox Live service is
// usually reached through its own DNS servers). See XlDns.cpp.
#pragma once

#include "XlTypes.h"

#include <string>
#include <vector>

// An A query for name (id: matched in the answer).
std::vector<uint8_t> XlDnsQuery(uint16_t id, const std::string &name);
// The answer's IPv4 addresses (each as 0xAABBCCDD for A.B.C.D), following
// CNAMEs; FALSE if it isn't the answer to that query or has none.
bool XlDnsAnswer(const uint8_t *data, size_t length, uint16_t id, std::vector<uint32_t> *addresses);
