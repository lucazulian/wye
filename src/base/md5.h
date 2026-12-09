// base/md5: RFC 1321. Only for PostgreSQL's "md5" password authentication, which older servers
// and some poolers still ask for; never for anything that needs a secure hash.
#ifndef WYE_MD5_H
#define WYE_MD5_H

#include "base/base.h"

typedef struct Md5 {
    u32 state[4];
    u64 length;
    u8 block[64];
} Md5;

void md5_init(Md5 *m);
void md5_update(Md5 *m, const void *data, usize len);
void md5_final(Md5 *m, u8 out[16]);
// Lowercase hexadecimal, NUL-terminated.
void md5_hex(const u8 digest[16], char hex[33]);

#endif
