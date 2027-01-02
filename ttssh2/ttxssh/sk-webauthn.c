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

/*
 * FIDO セキュリティキーによる署名
 * (sk-ecdsa-sha2-nistp256@openssh.com, sk-ssh-ed25519@openssh.com)
 *
 * 管理者権限のないプロセスは FIDO デバイスに直接アクセスできないため、
 * Windows WebAuthn API (webauthn.dll, Windows 10 1903 以降) を使う。
 * 古い Windows でも起動できるよう、DLL は動的に読み込む。
 *
 * 署名データの形式は OpenSSH の PROTOCOL.u2f を参照。
 *   rpId       = 鍵の application (通常 "ssh:")
 *   clientData = 署名対象データ (WebAuthn API が SHA-256 したものを署名する)
 *   SSH の署名 = string 鍵の種類名
 *                string signature (Ed25519 はそのまま、ECDSA は mpint r, mpint s)
 *                byte   flags
 *                uint32 counter
 */

#include "key.h"
#include "ssherr.h"
#include "sk-webauthn.h"

#include "webauthn.h"	// microsoft/webauthn の版を同梱 (MinGW / 古い SDK の webauthn.h は API version 3 まで)
#include <openssl/ecdsa.h>

#define SSH_SK_USER_VERIFICATION_REQD	0x04

#define SK_WEBAUTHN_TIMEOUT_MS	(60 * 1000)

// authenticatorData = rpIdHash(32) || flags(1) || signCount(4) [|| extensions]
#define AUTHDATA_FLAGS_OFFSET	32
#define AUTHDATA_COUNTER_OFFSET	33
#define AUTHDATA_MIN_LEN	37

typedef DWORD (WINAPI *PFN_WebAuthNGetApiVersionNumber)(void);
typedef HRESULT (WINAPI *PFN_WebAuthNAuthenticatorGetAssertion)(
	HWND hWnd, LPCWSTR pwszRpId, PCWEBAUTHN_CLIENT_DATA pWebAuthNClientData,
	PCWEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS pWebAuthNGetAssertionOptions,
	PWEBAUTHN_ASSERTION *ppWebAuthNAssertion);
typedef void (WINAPI *PFN_WebAuthNFreeAssertion)(PWEBAUTHN_ASSERTION pWebAuthNAssertion);
typedef PCWSTR (WINAPI *PFN_WebAuthNGetErrorName)(HRESULT hr);

static struct {
	BOOL tried;
	HMODULE dll;
	PFN_WebAuthNGetApiVersionNumber GetApiVersionNumber;
	PFN_WebAuthNAuthenticatorGetAssertion AuthenticatorGetAssertion;
	PFN_WebAuthNFreeAssertion FreeAssertion;
	PFN_WebAuthNGetErrorName GetErrorName;
} webauthn;

static BOOL load_webauthn(void)
{
	if (webauthn.tried) {
		return webauthn.AuthenticatorGetAssertion != NULL && webauthn.FreeAssertion != NULL;
	}
	webauthn.tried = TRUE;

	webauthn.dll = LoadLibraryExW(L"webauthn.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (webauthn.dll == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: webauthn.dll is not available (error %lu)",
		          __FUNCTION__, GetLastError());
		return FALSE;
	}
	webauthn.GetApiVersionNumber = (PFN_WebAuthNGetApiVersionNumber)
		GetProcAddress(webauthn.dll, "WebAuthNGetApiVersionNumber");  // API version 2 以降
	webauthn.AuthenticatorGetAssertion = (PFN_WebAuthNAuthenticatorGetAssertion)
		GetProcAddress(webauthn.dll, "WebAuthNAuthenticatorGetAssertion");
	webauthn.FreeAssertion = (PFN_WebAuthNFreeAssertion)
		GetProcAddress(webauthn.dll, "WebAuthNFreeAssertion");
	webauthn.GetErrorName = (PFN_WebAuthNGetErrorName)
		GetProcAddress(webauthn.dll, "WebAuthNGetErrorName");

	if (webauthn.AuthenticatorGetAssertion == NULL || webauthn.FreeAssertion == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: webauthn.dll does not export the required functions",
		          __FUNCTION__);
		return FALSE;
	}
	return TRUE;
}

BOOL sk_webauthn_available(void)
{
	return load_webauthn();
}

// OS が対応している WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS の版 (webauthn.h の表を参照)
static DWORD assertion_options_version(DWORD api_version)
{
	if (api_version >= WEBAUTHN_API_VERSION_9)
		return WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_9;
	if (api_version >= WEBAUTHN_API_VERSION_8)
		return WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_8;
	if (api_version >= WEBAUTHN_API_VERSION_7)
		return WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_7;
	if (api_version >= WEBAUTHN_API_VERSION_4)
		return WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_6;
	if (api_version >= WEBAUTHN_API_VERSION_3)
		return WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_5;
	if (api_version >= WEBAUTHN_API_VERSION_2)
		return WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_4;
	return WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_1;
}

typedef struct {
	LPCWSTR rp_id;
	PCWEBAUTHN_CLIENT_DATA client_data;
	PCWEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS opt;
	PWEBAUTHN_ASSERTION assertion;
	HRESULT hr;
} get_assertion_req_t;

// UTIL_call_with_owner_window() から別スレッドで呼ばれる。owner は WebAuthn のダイアログの親。
static void get_assertion(HWND owner, void *arg)
{
	get_assertion_req_t *req = (get_assertion_req_t *)arg;

	req->hr = webauthn.AuthenticatorGetAssertion(owner, req->rp_id, req->client_data,
	                                             req->opt, &req->assertion);
}

/*
 * セキュリティキーが返した署名を SSH の形式で b に追加する
 *   ECDSA:   string (mpint r, mpint s)  ※WebAuthn は DER (ECDSA-Sig-Value) で返す
 *   Ed25519: string signature (64 バイト)
 */
static int put_signature(buffer_t *b, ssh_keytype type, const u_char *sig, DWORD siglen)
{
	switch (type) {
	case KEY_ECDSA256_SK:
	{
		const u_char *p = sig;
		ECDSA_SIG *esig;
		const BIGNUM *sig_r, *sig_s;
		buffer_t *inner;
		int r = SSH_ERR_ALLOC_FAIL;

		esig = d2i_ECDSA_SIG(NULL, &p, siglen);
		if (esig == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: cannot decode ECDSA signature (%lu bytes)",
			          __FUNCTION__, siglen);
			return SSH_ERR_INVALID_FORMAT;
		}
		ECDSA_SIG_get0(esig, &sig_r, &sig_s);
		inner = buffer_init();
		if (inner != NULL &&
		    buffer_put_bignum2(inner, sig_r) == 0 &&
		    buffer_put_bignum2(inner, sig_s) == 0 &&
		    buffer_put_string(b, buffer_ptr(inner), buffer_len(inner)) == 0) {
			r = 0;
		}
		buffer_free(inner);
		ECDSA_SIG_free(esig);
		return r;
	}

	case KEY_ED25519_SK:
		if (siglen != crypto_sign_ed25519_BYTES) {
			logprintf(LOG_LEVEL_ERROR, "%s: unexpected Ed25519 signature length (%lu bytes)",
			          __FUNCTION__, siglen);
			return SSH_ERR_INVALID_FORMAT;
		}
		return buffer_put_string(b, sig, siglen) == 0 ? 0 : SSH_ERR_ALLOC_FAIL;

	default:
		return SSH_ERR_KEY_TYPE_UNKNOWN;
	}
}

static wchar_t *utf8_to_wide(const char *s)
{
	int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	wchar_t *w;

	if (len <= 0) {
		return NULL;
	}
	w = malloc(len * sizeof(wchar_t));
	if (w == NULL) {
		return NULL;
	}
	MultiByteToWideChar(CP_UTF8, 0, s, -1, w, len);
	return w;
}

int sk_webauthn_sign(Key *key, HWND hwnd, const char *hint, const char *data, int datalen, char **sigp, int *lenp)
{
	WEBAUTHN_CLIENT_DATA client_data;
	WEBAUTHN_CREDENTIAL cred;
	WEBAUTHN_CREDENTIAL_EX cred_ex;
	PWEBAUTHN_CREDENTIAL_EX cred_ex_list[1];
	WEBAUTHN_CREDENTIAL_LIST allow_list;
	LPCWSTR hints[1] = { WEBAUTHN_CREDENTIAL_HINT_SECURITY_KEY };
	WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS opt;
	get_assertion_req_t req;
	PWEBAUTHN_ASSERTION assertion = NULL;
	wchar_t *rp_id = NULL;
	buffer_t *b = NULL;
	DWORD api_version;
	HRESULT hr;
	const u_char *authdata;
	u_char flags;
	u_int counter;
	BOOL direct_security_key;
	int len, r = SSH_ERR_INTERNAL_ERROR;

	if (key == NULL || (key->type != KEY_ECDSA256_SK && key->type != KEY_ED25519_SK) ||
	    key->sk_application == NULL || key->sk_key_handle == NULL) {
		return SSH_ERR_INVALID_ARGUMENT;
	}

	// sk 鍵は作成した認証器でしか使えないが、本コード実装時点では内蔵 TPM (Windows Hello) は
	// OpenSSH の sk 鍵作成を拒否する挙動 (Win32-OpenSSH#2408) となっている。
	// 一方 sk 鍵署名時の Windows 既定の手順では「認証器選択」→「署名の案内」と進む。
	// ただし上述の理由から、現状では内蔵 TPM が選択されるケースが無いため、 hint=="security-key" で
	// セキュリティキー (USB/NFC) の案内に直接進むことが出来るようにしておく。
	direct_security_key = hint != NULL && _stricmp(hint, "security-key") == 0;
	if (hint != NULL && hint[0] != '\0' && !direct_security_key) {
		logprintf(LOG_LEVEL_WARNING, "%s: unknown SecurityKeyHint \"%s\", using the Windows default selection",
		          __FUNCTION__, hint);
	}
	if (!load_webauthn()) {
		return SSH_ERR_FEATURE_UNSUPPORTED;
	}
	api_version = webauthn.GetApiVersionNumber != NULL
		? webauthn.GetApiVersionNumber() : WEBAUTHN_API_VERSION_1;

	rp_id = utf8_to_wide(key->sk_application);
	if (rp_id == NULL) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}

	ZeroMemory(&client_data, sizeof(client_data));
	client_data.dwVersion = WEBAUTHN_CLIENT_DATA_CURRENT_VERSION;
	client_data.cbClientDataJSON = (DWORD)datalen;
	client_data.pbClientDataJSON = (PBYTE)data;
	client_data.pwszHashAlgId = WEBAUTHN_HASH_ALGORITHM_SHA_256;

	ZeroMemory(&cred, sizeof(cred));
	cred.dwVersion = WEBAUTHN_CREDENTIAL_CURRENT_VERSION;
	cred.cbId = (DWORD)key->sk_key_handle_len;
	cred.pbId = key->sk_key_handle;
	cred.pwszCredentialType = WEBAUTHN_CREDENTIAL_TYPE_PUBLIC_KEY;

	// transports とヒントでセキュリティキーに絞ると、
	// 「iPhone/Android かセキュリティキーか」の選択画面を省略できる
	ZeroMemory(&cred_ex, sizeof(cred_ex));
	cred_ex.dwVersion = WEBAUTHN_CREDENTIAL_EX_CURRENT_VERSION;
	cred_ex.cbId = cred.cbId;
	cred_ex.pbId = cred.pbId;
	cred_ex.pwszCredentialType = WEBAUTHN_CREDENTIAL_TYPE_PUBLIC_KEY;
	cred_ex.dwTransports = WEBAUTHN_CTAP_TRANSPORT_USB | WEBAUTHN_CTAP_TRANSPORT_NFC;
	cred_ex_list[0] = &cred_ex;
	allow_list.cCredentials = 1;
	allow_list.ppCredentials = cred_ex_list;

	ZeroMemory(&opt, sizeof(opt));
	opt.dwVersion = assertion_options_version(api_version);
	opt.dwTimeoutMilliseconds = SK_WEBAUTHN_TIMEOUT_MS;
	opt.CredentialList.cCredentials = 1;
	opt.CredentialList.pCredentials = &cred;
	opt.dwUserVerificationRequirement = (key->sk_flags & SSH_SK_USER_VERIFICATION_REQD)
		? WEBAUTHN_USER_VERIFICATION_REQUIREMENT_REQUIRED
		: WEBAUTHN_USER_VERIFICATION_REQUIREMENT_DISCOURAGED;
	if (direct_security_key) {
		opt.dwAuthenticatorAttachment = WEBAUTHN_AUTHENTICATOR_ATTACHMENT_CROSS_PLATFORM;
		if (opt.dwVersion >= WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_4) {
			opt.pAllowCredentialList = &allow_list;  // CredentialList より優先される
		}
		if (opt.dwVersion >= WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_8) {
			opt.cCredentialHints = 1;
			opt.ppwszCredentialHints = hints;
		}
	}
	else {
		// Windows に任せる (最初に認証器の選択画面が出る)
		opt.dwAuthenticatorAttachment = WEBAUTHN_AUTHENTICATOR_ATTACHMENT_ANY;
	}

	if (hwnd == NULL) {
		hwnd = GetForegroundWindow();
	}

	logprintf(LOG_LEVEL_VERBOSE, "%s: requesting assertion (api version %lu, options version %lu, application %s, hint \"%s\")",
	          __FUNCTION__, api_version, opt.dwVersion, key->sk_application,
	          direct_security_key ? "security-key" : "");
	logprintf(LOG_LEVEL_VERBOSE, "%s: parent window %p, foreground window %p",
	          __FUNCTION__, (void *)hwnd, (void *)GetForegroundWindow());

	// 「セキュリティキーをタッチ」のダイアログは別プロセスが表示するので、
	// Tera Term のウィンドウの前面に出るようにして呼ぶ。
	ZeroMemory(&req, sizeof(req));
	req.rp_id = rp_id;
	req.client_data = &client_data;
	req.opt = &opt;
	UTIL_call_with_owner_window(hwnd, get_assertion, &req);
	hr = req.hr;
	assertion = req.assertion;
	if (FAILED(hr) || assertion == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: WebAuthNAuthenticatorGetAssertion failed: 0x%08lx (%ls)",
		          __FUNCTION__, (unsigned long)hr,
		          webauthn.GetErrorName != NULL ? webauthn.GetErrorName(hr) : L"");
		r = SSH_ERR_INTERNAL_ERROR;
		goto out;
	}

	if (assertion->cbAuthenticatorData < AUTHDATA_MIN_LEN) {
		logprintf(LOG_LEVEL_ERROR, "%s: authenticator data too short (%lu bytes)",
		          __FUNCTION__, assertion->cbAuthenticatorData);
		r = SSH_ERR_INVALID_FORMAT;
		goto out;
	}
	authdata = assertion->pbAuthenticatorData;
	flags = authdata[AUTHDATA_FLAGS_OFFSET];
	counter = ((u_int)authdata[AUTHDATA_COUNTER_OFFSET] << 24) |
	          ((u_int)authdata[AUTHDATA_COUNTER_OFFSET + 1] << 16) |
	          ((u_int)authdata[AUTHDATA_COUNTER_OFFSET + 2] << 8) |
	          (u_int)authdata[AUTHDATA_COUNTER_OFFSET + 3];

	b = buffer_init();
	if (b == NULL) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if (buffer_put_cstring(b, get_ssh2_hostkey_type_name(key->type)) != 0) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if ((r = put_signature(b, key->type, assertion->pbSignature, assertion->cbSignature)) != 0) {
		goto out;
	}
	if (buffer_put_char(b, flags) != 0 ||
	    buffer_put_int(b, counter) != 0) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}

	len = buffer_len(b);
	*sigp = malloc(len);
	if (*sigp == NULL) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	memcpy(*sigp, buffer_ptr(b), len);
	*lenp = len;

	logprintf(LOG_LEVEL_VERBOSE, "%s: signed by security key (flags 0x%02x, counter %u)",
	          __FUNCTION__, flags, counter);
	r = 0;

out:
	if (assertion != NULL) {
		webauthn.FreeAssertion(assertion);
	}
	buffer_free(b);
	free(rp_id);
	return r;
}
