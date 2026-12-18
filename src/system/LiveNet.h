// (Not in the original.) What the dash's Xbox Live client (src/live) needs
// from the Xbox: UDP sockets, the clock, random bytes, and the network
// settings' DNS servers (the ones set by hand first: RXDK's network library
// ignores them, and an Xbox Live service is usually reached through its
// own). See LiveNet.cpp.
#pragma once

#include "../live/XlClient.h"

XlNet *GetLiveNet();
// A host name looked up with the Xbox's DNS servers (the ones set by hand
// first), one at a time: LiveDnsPoll 0 still going, 1 found, -1 not.
bool LiveDnsStart(const char *host);
int LiveDnsPoll(uint32_t *address);   // (address: in network order)
void LiveDnsStop();
// The last socket error (WSAGetLastError), for the tests.
int LiveNetLastError();
