#include "tweetnacl.h"

#define FOR(i,n) for (i = 0; i < n; ++i)
#define sv static void

typedef unsigned char u8;
typedef unsigned long u32;
typedef unsigned long long u64;
typedef long long i64;
typedef i64 gf[16];

static const u8 _9[32] = {9};
static const gf _121665 = {0xDB41, 1};
