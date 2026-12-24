// Verifies a binary detached v4 RSA signature using a pinned public-key packet.
#ifndef PIPE_EXTRACT_OPENPGP_H
#define PIPE_EXTRACT_OPENPGP_H
#include "../base/base.h"
extern const Str yt_dlp_release_key;
bool xpgp_verify(Str key, Str message, Str signature);
#endif
