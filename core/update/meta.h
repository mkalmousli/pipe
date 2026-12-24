// The signed description of a core. The same text is the update feed and the core.meta file beside an
// installed core, and host and core check it with the same code.
//
//   pipe-core 1
//   abi 1
//   build 1766590000
//   version 2026.12.24
//   platform linux-x86_64
//   file core-1766590000-linux-x86_64.so
//   size 6291456
//   blake2b <128 hex digits>
//   sig <128 hex digits: Ed25519 over every byte before this line>
#ifndef PIPE_META_H
#define PIPE_META_H
#include "../base/base.h"

typedef struct CoreMeta { u32 abi; u64 build, size; char version[32], platform[32], file[96]; u8 hash[64]; } CoreMeta;
extern const u8 PIPE_UPDATE_KEY[32];   // public key, generated into out/gen/update_key.c by the build
bool meta_verify(Str text, const u8 key[32], CoreMeta *out, char *err, size_t err_len);  // signature, then syntax
bool meta_check_file(const CoreMeta *m, const char *path);   // size and hash
void meta_write(Buf *out, const CoreMeta *m, const u8 secret[64]);   // for the release tool
#endif
