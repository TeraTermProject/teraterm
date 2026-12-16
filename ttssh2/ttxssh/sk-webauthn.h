/*
 * (C) 2026- TeraTerm Project
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHORS ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#ifndef SK_WEBAUTHN_H
#define SK_WEBAUTHN_H

#include "ttxssh.h"

// FIDO セキュリティキー(sk-ssh-ed25519@openssh.com, sk-ecdsa-sha2-nistp256@openssh.com)の署名を
// Windows WebAuthn API (webauthn.dll) で作成し、SSH の署名形式で返す。
// hint: "security-key" ならセキュリティキーの案内に直接進む。
//       NULL や "" なら Windows 標準の選択画面から。
// 返値: 0=成功, それ以外は SSH_ERR_*
int sk_webauthn_sign(Key *key, HWND hwnd, const char *hint, const char *data, int datalen, char **sigp, int *lenp);

// webauthn.dll (Windows 10 1903 以降) を使えるか
BOOL sk_webauthn_available(void);

#endif /* SK_WEBAUTHN_H */
