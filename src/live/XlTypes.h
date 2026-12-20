// (Not in the original.) The Xbox Live client's integer types: <stdint.h>,
// which Visual C++ .NET 2003 (the XDK build) doesn't have.
#pragma once

#include <stddef.h>

#if defined(_MSC_VER) && _MSC_VER < 1600
typedef unsigned __int8 uint8_t;
typedef unsigned __int16 uint16_t;
typedef unsigned __int32 uint32_t;
typedef unsigned __int64 uint64_t;
typedef __int8 int8_t;
typedef __int16 int16_t;
typedef __int32 int32_t;
typedef __int64 int64_t;
#define XL_U64(value) value##ui64
#else
#include <stdint.h>
#define XL_U64(value) value##ull
#endif
