/*
 * (C) 2011- TeraTerm Project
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
#include "key.h"
#include "resource.h"
#include "dlglib.h"
#include "ssherr.h"
#include "codeconv.h"
#include "asprintf.h"
#include "win32helper.h"
#include "sk-webauthn.h"

#include <openssl/rsa.h>
#include <openssl/dsa.h>
#include <openssl/ecdsa.h>
#include <openssl/buffer.h>

#define INTBLOB_LEN 20
#define SIGBLOB_LEN (2*INTBLOB_LEN)


struct hostkeys_update_ctx {
	/* The hostname and (optionally) IP address string for the server */
	char *host_str, *ip_str;

	/*
	* Keys received from the server and a flag for each indicating
	* whether they already exist in known_hosts.
	* keys_seen is filled in by hostkeys_find() and later (for new
	* keys) by client_global_hostkeys_private_confirm().
	*/
	Key **keys;
	int *keys_seen;
	size_t nkeys;

	size_t nnew;

	/*
	* Keys that are in known_hosts, but were not present in the update
	* from the server (i.e. scheduled to be deleted).
	* Filled in by hostkeys_find().
	*/
	Key **old_keys;
	size_t nold;
};


//////////////////////////////////////////////////////////////////////////////
//
// Key verify function
//
//////////////////////////////////////////////////////////////////////////////

//
// DSS
//

// from OpenSSH 9.9p1 ssh-dss.c
int ssh_dss_verify(Key *key,
                   u_char *sig, u_int siglen,
                   u_char *data, u_int dlen)
{
	DSA_SIG *dsig = NULL;
	BIGNUM *sig_r = NULL, *sig_s = NULL;
	u_char digest[SSH_DIGEST_MAX_LENGTH], *sigblob = NULL;
	size_t len = 0, hlen = ssh_digest_bytes(SSH_DIGEST_SHA1);
	int ret = SSH_ERR_INTERNAL_ERROR;
	buffer_t *b = NULL;
	char *ktype = NULL;

	if (key == NULL || key->dsa == NULL ||
	    key->type != KEY_DSA ||
	    sig == NULL || siglen == 0)
		return SSH_ERR_INVALID_ARGUMENT;
	if (hlen == 0)
		return SSH_ERR_INTERNAL_ERROR;

	if (siglen == SIGBLOB_LEN) {
		// workaround for SSH-2.0-2.0* and SSH-2.0-2.1*
		if ((sigblob = malloc(SIGBLOB_LEN)) == NULL)
			return SSH_ERR_ALLOC_FAIL;

		memcpy(sigblob, sig, SIGBLOB_LEN);
		len = SIGBLOB_LEN;
	}
	else {
		/* fetch signature */
		if ((b = buffer_init()) == NULL)
			return SSH_ERR_ALLOC_FAIL;
		if ((ret = buffer_put(b, sig, siglen)) != 0)
			goto out;
		buffer_rewind(b);

		if (buffer_get_cstring(b, &ktype, NULL) != 0 ||
		    buffer_get_string(b, &sigblob, &len) != 0) {
			ret = SSH_ERR_INVALID_FORMAT;
			goto out;
		}
		if (strcmp("ssh-dss", ktype) != 0) {
			ret = SSH_ERR_KEY_TYPE_MISMATCH;
			goto out;
		}
		if (buffer_remain_len(b) != 0) {
			ret = SSH_ERR_UNEXPECTED_TRAILING_DATA;
			goto out;
		}
	}

	if (len != SIGBLOB_LEN) {
		ret = SSH_ERR_INVALID_FORMAT;
		goto out;
	}

	/* parse signature */
	if ((dsig = DSA_SIG_new()) == NULL ||
	    (sig_r = BN_new()) == NULL ||
	    (sig_s = BN_new()) == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if ((BN_bin2bn(sigblob, INTBLOB_LEN, sig_r) == NULL) ||
	    (BN_bin2bn(sigblob + INTBLOB_LEN, INTBLOB_LEN, sig_s) == NULL)) {
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}
	if (!DSA_SIG_set0(dsig, sig_r, sig_s)) {
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}
	sig_r = sig_s = NULL; /* transferred */

	/* sha1 the data */
	if ((ret = ssh_digest_memory(SSH_DIGEST_SHA1, data, dlen,
	    digest, sizeof(digest))) != 0)
		goto out;

	switch (DSA_do_verify(digest, (int)hlen, dsig, key->dsa)) {
		case 1:
			ret = 0;
			break;
		case 0:
			ret = SSH_ERR_SIGNATURE_INVALID;
			goto out;
		default:
			ret = SSH_ERR_LIBCRYPTO_ERROR;
			goto out;
	}

  out:
	SecureZeroMemory(digest, sizeof(digest));
	DSA_SIG_free(dsig);
	BN_clear_free(sig_r);
	BN_clear_free(sig_s);
	buffer_free(b);
	free(ktype);
	if (sigblob != NULL) {
		SecureZeroMemory(sigblob, len);
		free(sigblob);
	}

	return ret;
}


//
// RSA
//

/*
 * See:
 * http://www.rsasecurity.com/rsalabs/pkcs/pkcs-1/
 * ftp://ftp.rsasecurity.com/pub/pkcs/pkcs-1/pkcs-1v2-1.asn
 */

/*
 * id-sha1 OBJECT IDENTIFIER ::= { iso(1) identified-organization(3)
 *	oiw(14) secsig(3) algorithms(2) 26 }
 */
static const u_char id_sha1[] = {
	0x30, 0x21, /* type Sequence, length 0x21 (33) */
	0x30, 0x09, /* type Sequence, length 0x09 */
	0x06, 0x05, /* type OID, length 0x05 */
	0x2b, 0x0e, 0x03, 0x02, 0x1a, /* id-sha1 OID */
	0x05, 0x00, /* NULL */
	0x04, 0x14  /* Octet string, length 0x14 (20), followed by sha1 hash */
};

/*
 * See http://csrc.nist.gov/groups/ST/crypto_apps_infra/csor/algorithms.html
 * id-sha256 OBJECT IDENTIFIER ::= { joint-iso-itu-t(2) country(16) us(840)
 *	organization(1) gov(101) csor(3) nistAlgorithm(4) hashAlgs(2)
 *	id-sha256(1) }
 */
static const u_char id_sha256[] = {
	0x30, 0x31, /* type Sequence, length 0x31 (49) */
	0x30, 0x0d, /* type Sequence, length 0x0d (13) */
	0x06, 0x09, /* type OID, length 0x09 */
	0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, /* id-sha256 */
	0x05, 0x00, /* NULL */
	0x04, 0x20  /* Octet string, length 0x20 (32), followed by sha256 hash */
};

/*
 * See http://csrc.nist.gov/groups/ST/crypto_apps_infra/csor/algorithms.html
 * id-sha512 OBJECT IDENTIFIER ::= { joint-iso-itu-t(2) country(16) us(840)
 *	organization(1) gov(101) csor(3) nistAlgorithm(4) hashAlgs(2)
 *	id-sha256(3) }
 */
static const u_char id_sha512[] = {
	0x30, 0x51, /* type Sequence, length 0x51 (81) */
	0x30, 0x0d, /* type Sequence, length 0x0d (13) */
	0x06, 0x09, /* type OID, length 0x09 */
	0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, /* id-sha512 */
	0x05, 0x00, /* NULL */
	0x04, 0x40  /* Octet string, length 0x40 (64), followed by sha512 hash */
};

/*
 * id-md5 OBJECT IDENTIFIER ::= { iso(1) member-body(2) us(840)
 *	rsadsi(113549) digestAlgorithm(2) 5 }
 */
static const u_char id_md5[] = {
	0x30, 0x20, /* type Sequence, length 0x20 (32) */
	0x30, 0x0c, /* type Sequence, length 0x09 */
	0x06, 0x08, /* type OID, length 0x05 */
	0x2a, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x02, 0x05, /* id-md5 */
	0x05, 0x00, /* NULL */
	0x04, 0x10  /* Octet string, length 0x10 (16), followed by md5 hash */
};

// from OpenSSH 10.4p1 sshkey.c
static const EVP_MD *
ssh_digest_to_md(int hash_alg)
{
	switch (hash_alg) {
	case SSH_DIGEST_SHA1:
		return EVP_sha1();
	case SSH_DIGEST_SHA256:
		return EVP_sha256();
	case SSH_DIGEST_SHA384:
		return EVP_sha384();
	case SSH_DIGEST_SHA512:
		return EVP_sha512();
	case SSH_DIGEST_RIPEMD160:
		return EVP_ripemd160();
	}
	return NULL;
}

// from OpenSSH 10.4p1 sshkey.c
int
sshkey_pkey_digest_verify(EVP_PKEY *pkey, int hash_alg, const u_char *data,
    size_t datalen, u_char *sigbuf, size_t siglen)
{
	EVP_MD_CTX *ctx = NULL;
	int ret = SSH_ERR_INTERNAL_ERROR;
	const EVP_MD *evpmd;

	if ((evpmd = ssh_digest_to_md(hash_alg)) == NULL)
		return SSH_ERR_INVALID_ARGUMENT;
	if ((ctx = EVP_MD_CTX_new()) == NULL)
		return SSH_ERR_ALLOC_FAIL;
	if (EVP_DigestVerifyInit(ctx, NULL, evpmd, NULL, pkey) != 1) {
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}
	switch (EVP_DigestVerify(ctx, sigbuf, siglen, data, datalen)) {
	case 1:
		ret = 0;
		break;
	case 0:
		ret = SSH_ERR_SIGNATURE_INVALID;
		break;
	default:
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		break;
	}

 out:
	EVP_MD_CTX_free(ctx);
	return ret;
}

// from OpenSSH 10.4p1 ssh-rsa.c
/*
 * Returns the hash algorithm ID for a given algorithm identifier as used
 * inside the signature blob,
 */
static int
rsa_hash_id_from_ident(const char *ident)
{
	if (strcmp(ident, "ssh-rsa") == 0)
		return SSH_DIGEST_SHA1;
	if (strcmp(ident, "rsa-sha2-256") == 0)
		return SSH_DIGEST_SHA256;
	if (strcmp(ident, "rsa-sha2-512") == 0)
		return SSH_DIGEST_SHA512;
	return -1;
}

// from OpenSSH 10.4p1 ssh-rsa.c
int ssh_rsa_verify(Key *key,
                   u_char *sig, u_int siglen,
                   u_char *data, u_int dlen,
                   ssh_keyalgo keyalgo, BOOL allow_short)
{
	char *sigtype = NULL;
	// digest_algorithm hash_alg;
	int hash_alg, ret = SSH_ERR_INTERNAL_ERROR;
	size_t len = 0, diff, modlen, rsasize;
	buffer_t *b = NULL;
	u_char *osigblob, *sigblob = NULL;
	EVP_PKEY *pkey = NULL;

	if (key == NULL || key->rsa == NULL ||
	    key->type != KEY_RSA ||
	    sig == NULL || siglen == 0) {
		return SSH_ERR_INVALID_ARGUMENT;
	}

	// 渡されるのが RSA なので変換
	if ((pkey = EVP_PKEY_new()) == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if (EVP_PKEY_set1_RSA(pkey, key->rsa) != 1) {
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}

	/*
	 * allow_short が TRUE のとき、鍵が SSH_RSA_MINIMUM_MODULUS_SIZE より短くても
	 * エラーにしない。署名の検証は行う。
	 */
	if (!allow_short && EVP_PKEY_bits(pkey) < SSH_RSA_MINIMUM_MODULUS_SIZE) {
		ret = SSH_ERR_KEY_LENGTH;
		goto out;
	}

	b = buffer_init();
	if (b == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if ((ret = buffer_put(b, sig, siglen)) != 0) {
		goto out;
	}
	buffer_rewind(b);

	if (buffer_get_cstring(b, &sigtype, NULL) != 0) {
		ret = SSH_ERR_INVALID_FORMAT;
		goto out;
	}
	if ((hash_alg = rsa_hash_id_from_ident(sigtype)) == -1) {
		ret = SSH_ERR_KEY_TYPE_MISMATCH;
		goto out;
	}
	if (hash_alg != get_ssh2_key_hash_alg(keyalgo)) {
		ret = SSH_ERR_SIGNATURE_INVALID;
		goto out;
	}

	if (buffer_get_string(b, &sigblob, &len) != 0) {
		ret = SSH_ERR_INVALID_FORMAT;
		goto out;
	}
	if (buffer_remain_len(b) != 0) {
		ret = SSH_ERR_UNEXPECTED_TRAILING_DATA;
		goto out;
	}

	/* RSA_verify expects a signature of RSA_size */
	modlen = EVP_PKEY_size(pkey);
	if (len > modlen) {
		ret = SSH_ERR_KEY_BITS_MISMATCH;
		goto out;
	} else if (len < modlen) {
		diff = modlen - len;
		osigblob = sigblob;
		if ((sigblob = realloc(sigblob, modlen)) == NULL) {
			sigblob = osigblob; /* put it back for clear/free */
			ret = SSH_ERR_ALLOC_FAIL;
			goto out;
		}
		memmove(sigblob + diff, sigblob, len);
		SecureZeroMemory(sigblob, diff);
		len = modlen;
	}

	rsasize = EVP_PKEY_size(pkey);
	if (rsasize <= 0 || rsasize > BUFFER_MAX_BIGNUM ||
	    len == 0 || len > rsasize) {
		ret = SSH_ERR_INVALID_ARGUMENT;
		goto out;
	}
	ret = sshkey_pkey_digest_verify(pkey, hash_alg, data, dlen,
	    sigblob, len);

 out:
	if (sigblob != NULL) {
		SecureZeroMemory(sigblob, len);
		free(sigblob);
	}
	free(sigtype);
	buffer_free(b);
	EVP_PKEY_free(pkey);

	return ret;
}

// from OpenSSH 10.4p1 ssh-ecdsa.c
int ssh_ecdsa_verify(Key *key,
                     u_char *sig, u_int siglen,
                     u_char *data, u_int dlen)
{
	ECDSA_SIG *esig = NULL;
	BIGNUM *sig_r = NULL, *sig_s = NULL;
	digest_algorithm hash_alg;
	int len = 0;
	int ret = SSH_ERR_INTERNAL_ERROR;
	buffer_t *b = NULL, *sigbuf = NULL;
	char *ktype = NULL;
	unsigned char *sigb = NULL, *cp;
	EVP_PKEY *pkey = NULL;

	if (key == NULL || key->ecdsa == NULL ||
	    (key->type != KEY_ECDSA256 &&
	     key->type != KEY_ECDSA384 &&
	     key->type != KEY_ECDSA521) ||
	    sig == NULL || siglen == 0) {
		ret = SSH_ERR_INVALID_ARGUMENT;
		goto out;
	}
	if ((hash_alg = keytype_to_hash_alg(key->type)) == SSH_DIGEST_MAX) {
		ret = SSH_ERR_INTERNAL_ERROR;
		goto out;
	}

	// 渡されるのが EC_KEY なので変換
	if ((pkey = EVP_PKEY_new()) == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if (EVP_PKEY_set1_EC_KEY(pkey, key->ecdsa) != 1) {
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}

	/* fetch signature */
	b = buffer_init();
	sigbuf = buffer_init();
	if (b == NULL || sigbuf == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if ((ret = buffer_put(b, sig, siglen)) != 0) {
		goto out;
	}
	buffer_rewind(b);

	if (buffer_get_cstring(b, &ktype, NULL) != 0 ||
	    buffer_get_stringb(b, sigbuf) != 0) {
		ret = SSH_ERR_INVALID_FORMAT;
		goto out;
	}
	if (strcmp(get_ssh2_hostkey_type_name(key->type), ktype) != 0) {
		ret = SSH_ERR_KEY_TYPE_MISMATCH;
		goto out;
	}
	if (buffer_remain_len(b) != 0) {
		ret = SSH_ERR_UNEXPECTED_TRAILING_DATA;
		goto out;
	}

	/* parse signature */
	if ((ret = buffer_get_bignum2(sigbuf, &sig_r)) != 0 ||
	    (ret = buffer_get_bignum2(sigbuf, &sig_s)) != 0) {
		ret = SSH_ERR_INVALID_FORMAT;
		goto out;
	}
	if (buffer_remain_len(sigbuf) != 0) {
		ret = SSH_ERR_UNEXPECTED_TRAILING_DATA;
		goto out;
	}

	if ((esig = ECDSA_SIG_new()) == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if (!ECDSA_SIG_set0(esig, sig_r, sig_s)) {
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}
	sig_r = sig_s = NULL; /* transferred */

	if ((len = i2d_ECDSA_SIG(esig, NULL)) <= 0) {
		len = 0;
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}
	if ((sigb = calloc(1, len)) == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	cp = sigb; /* ASN1_item_i2d increments the pointer past the object */
	if (i2d_ECDSA_SIG(esig, &cp) != len) {
		ret = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}
	if ((ret = sshkey_pkey_digest_verify(pkey, hash_alg, data, dlen, sigb, len)) != 0)
		goto out;
	/* success */
out:
	if (sigb != NULL) {
		SecureZeroMemory(sigb, len);
		free(sigb);
	}
	buffer_free(sigbuf);
	buffer_free(b);
	ECDSA_SIG_free(esig);
	BN_clear_free(sig_r);
	BN_clear_free(sig_s);
	free(ktype);
	EVP_PKEY_free(pkey);

	return ret;
}

// from OpenSSH 10.4p1 ssh-ed25519.c
static int ssh_ed25519_verify(Key *key, unsigned char *sig, unsigned int siglen,
                              unsigned char *data, unsigned int dlen)
{
	buffer_t *b = NULL;
	char *ktype = NULL;
	const u_char *sigblob = NULL;
	unsigned char *sm = NULL, *m = NULL;
	size_t len;
	unsigned long long smlen = 0, mlen = 0;
	int r, ret;

	if (key == NULL ||
	    key->type != KEY_ED25519 ||
	    key->ed25519_pk == NULL ||
	    dlen >= INT_MAX - crypto_sign_ed25519_BYTES ||
	    sig == NULL || siglen == 0) {
		return SSH_ERR_INVALID_ARGUMENT;
	}

	b = buffer_init();
	if (b == NULL) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if ((r = buffer_put(b, sig, siglen)) != 0) {
		goto out;
	}
	buffer_rewind(b);

	if ((r = buffer_get_cstring(b, &ktype, NULL)) != 0 ||
	    (r = buffer_get_string_direct(b, &sigblob, &len)) != 0) {
		goto out;
	}
	if (strcmp("ssh-ed25519", ktype) != 0) {
		r = SSH_ERR_KEY_TYPE_MISMATCH;
		goto out;
	}
	if (buffer_remain_len(b) != 0) {
		r = SSH_ERR_UNEXPECTED_TRAILING_DATA;
		goto out;
	}
	if (len > crypto_sign_ed25519_BYTES) {
		r = SSH_ERR_INVALID_FORMAT;
		goto out;
	}
	if (dlen >= SIZE_MAX - len) {
		r = SSH_ERR_INVALID_ARGUMENT;
		goto out;
	}
	smlen = len + dlen;
	mlen = smlen;
	if ((sm = malloc((size_t)smlen)) == NULL || (m = malloc((size_t)mlen)) == NULL) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	memcpy(sm, sigblob, len);
	memcpy(sm + len, data, dlen);
	if ((ret = crypto_sign_ed25519_open(m, &mlen, sm, smlen,
	    key->ed25519_pk)) != 0) {
		//debug2("%s: crypto_sign_ed25519_open failed: %d",
		//    __func__, ret);
	}
	if (ret != 0 || mlen != dlen) {
		r = SSH_ERR_SIGNATURE_INVALID;
		goto out;
	}
	/* XXX compare 'm' and 'data' ? */
	/* success */
	r = 0;
 out:
	if (sm != NULL) {
		SecureZeroMemory(sm, (size_t)smlen);
		free(sm);
	}
	if (m != NULL) {
		SecureZeroMemory(m, (size_t)smlen); /* NB. mlen may be invalid if r != 0 */
		free(m);
	}
	buffer_free(b);
	free(ktype);

	return r;
}

/*
 * allow_short_rsa が TRUE のとき、短い RSA 鍵でもエラーにしない。
 * 署名の検証は行う。
 */
int key_verify(Key *key,
               unsigned char *signature, unsigned int signaturelen,
               unsigned char *data, unsigned int datalen,
               ssh_keyalgo keyalgo, BOOL allow_short_rsa)
{
	int ret = SSH_ERR_INTERNAL_ERROR;

	switch (key->type) {
	case KEY_RSA:
		ret = ssh_rsa_verify(key, signature, signaturelen, data, datalen, keyalgo, allow_short_rsa);
		break;
	case KEY_DSA:
		ret = ssh_dss_verify(key, signature, signaturelen, data, datalen);
		break;
	case KEY_ECDSA256:
	case KEY_ECDSA384:
	case KEY_ECDSA521:
		ret = ssh_ecdsa_verify(key, signature, signaturelen, data, datalen);
		break;
	case KEY_ED25519:
		ret = ssh_ed25519_verify(key, signature, signaturelen, data, datalen);
		break;
	default:
		ret = SSH_ERR_KEY_TYPE_UNKNOWN;
	}

	return ret;
}

static char *copy_mp_int(char *num)
{
	int len = (get_ushort16_MSBfirst(num) + 7) / 8 + 2;
	char *result = (char *) malloc(len);

	if (result != NULL) {
		memcpy(result, num, len);
	}

	return result;
}

//
// RSA構造体の複製
//
RSA *duplicate_RSA(RSA *src)
{
	RSA *rsa = NULL;
	BIGNUM *e = NULL, *n = NULL;
	BIGNUM *se = NULL, *sn = NULL;

	rsa = RSA_new();
	if (rsa == NULL)
		goto error;
	n = BN_new();
	e = BN_new();
	RSA_set0_key(rsa, n, e, NULL);
	if (n == NULL || e == NULL) {
		RSA_free(rsa);
		goto error;
	}

	RSA_get0_key(src, &sn, &se, NULL);

	// 深いコピー(deep copy)を行う。浅いコピー(shallow copy)はNG。
	BN_copy(n, sn);
	BN_copy(e, se);

error:
	return (rsa);
}


//
// DSA構造体の複製
//
DSA *duplicate_DSA(DSA *src)
{
	DSA *dsa = NULL;
	BIGNUM *p, *q, *g, *pub_key;
	BIGNUM *sp, *sq, *sg, *spub_key;

	dsa = DSA_new();
	if (dsa == NULL)
		goto error;
	p = BN_new();
	q = BN_new();
	g = BN_new();
	pub_key = BN_new();
	DSA_set0_pqg(dsa, p, q, g);
	DSA_set0_key(dsa, pub_key, NULL);
	if (p == NULL ||
	    q == NULL ||
	    g == NULL ||
	    pub_key == NULL) {
		DSA_free(dsa);
		// メモリを解放しているのでNULLを返すようにする。
		// 呼び元でのチェックはticket#39335で処置予定。
		dsa = NULL;
		goto error;
	}

	// 深いコピー(deep copy)を行う。浅いコピー(shallow copy)はNG。
	DSA_get0_pqg(src, &sp, &sq, &sg);
	DSA_get0_key(src, &spub_key, NULL);
	BN_copy(p, sp);
	BN_copy(q, sq);
	BN_copy(g, sg);
	BN_copy(pub_key, spub_key);

error:
	return (dsa);
}

unsigned char *duplicate_ED25519_PK(unsigned char *src)
{
	unsigned char *ptr = NULL;

	ptr = malloc(ED25519_PK_SZ);
	if (ptr) {
		memcpy(ptr, src, ED25519_PK_SZ);
	}
	return (ptr);
}

// セキュリティキー(sk)の鍵に固有の情報をコピーする
static BOOL key_copy_sk(Key *dest, Key *src)
{
	dest->sk_flags = src->sk_flags;
	if (src->sk_application != NULL) {
		dest->sk_application = _strdup(src->sk_application);
		if (dest->sk_application == NULL) {
			return FALSE;
		}
	}
	if (src->sk_key_handle != NULL) {
		dest->sk_key_handle = malloc(src->sk_key_handle_len);
		if (dest->sk_key_handle == NULL) {
			return FALSE;
		}
		memcpy(dest->sk_key_handle, src->sk_key_handle, src->sk_key_handle_len);
		dest->sk_key_handle_len = src->sk_key_handle_len;
	}
	return TRUE;
}

BOOL key_copy(Key *dest, Key *src)
{
	key_init(dest);
	switch (src->type) {
	case KEY_RSA1: // SSH1
		dest->type = KEY_RSA1;
		dest->bits = src->bits;
		dest->exp = copy_mp_int(src->exp);
		dest->mod = copy_mp_int(src->mod);
		break;
	case KEY_RSA: // SSH2 RSA
		dest->type = KEY_RSA;
		dest->rsa = duplicate_RSA(src->rsa);
		break;
	case KEY_DSA: // SSH2 DSA
		dest->type = KEY_DSA;
		dest->dsa = duplicate_DSA(src->dsa);
		break;
	case KEY_ECDSA256:
	case KEY_ECDSA384:
	case KEY_ECDSA521:
		dest->type = src->type;
		dest->ecdsa = EC_KEY_dup(src->ecdsa);
		break;
	case KEY_ED25519:
		dest->type = src->type;
		dest->ed25519_pk = duplicate_ED25519_PK(src->ed25519_pk);
		break;
	case KEY_ED25519_SK:
		dest->type = src->type;
		dest->ed25519_pk = duplicate_ED25519_PK(src->ed25519_pk);
		return key_copy_sk(dest, src);
	case KEY_ECDSA256_SK:
		dest->type = src->type;
		dest->ecdsa = EC_KEY_dup(src->ecdsa);
		return key_copy_sk(dest, src);
	default:
		return FALSE;
	}
	return TRUE;
}

char* key_fingerprint_raw(Key *k, digest_algorithm hash_alg, int *dgst_raw_length)
{
	char *blob = NULL;
	char *retval = NULL;
	int len = 0;
	int nlen, elen;
	RSA *rsa;
	BIGNUM *e = NULL, *n = NULL;

	*dgst_raw_length = 0;

	switch (k->type) {
	case KEY_RSA1:
		rsa = make_key(NULL, k->bits, k->exp, k->mod);
		RSA_get0_key(rsa, &n, &e, NULL);
		nlen = BN_num_bytes(n);
		elen = BN_num_bytes(e);
		len = nlen + elen;
		blob = malloc(len);
		if (blob == NULL) {
			return retval;
		}
		BN_bn2bin(n, blob);
		BN_bn2bin(e, blob + nlen);
		RSA_free(rsa);
		break;

	case KEY_DSA:
	case KEY_RSA:
	case KEY_ECDSA256:
	case KEY_ECDSA384:
	case KEY_ECDSA521:
	case KEY_ED25519:
	case KEY_ED25519_SK:
	case KEY_ECDSA256_SK:
		if (key_to_blob(k, &blob, &len) != 0) {
			return retval;
		}
		break;

	case KEY_UNSPEC:
		return retval;
		break;

	default:
		//fatal("key_fingerprint_raw: bad key type %d", dgst_alg);
		break;
	}

	if (blob != NULL) {
		retval = malloc(SSH_DIGEST_MAX_LENGTH);
		if (retval == NULL) {
			// TODO:
		}
		if ((ssh_digest_memory(hash_alg, blob, len,
		    retval, SSH_DIGEST_MAX_LENGTH)) != 0)
			goto error;
		SecureZeroMemory(blob, len);
		free(blob);
		*dgst_raw_length = ssh_digest_bytes(hash_alg);
	} else {
		//fatal("key_fingerprint_raw: blob is null");
	}

error:
	return retval;
}


const char *
ssh_key_type(ssh_keytype type)
{
	switch (type) {
	case KEY_RSA1:
		return "RSA1";
	case KEY_RSA:
		return "RSA";
	case KEY_DSA:
		return "DSA";
	case KEY_ECDSA256:
	case KEY_ECDSA384:
	case KEY_ECDSA521:
		return "ECDSA";
	case KEY_ED25519:
		return "ED25519";
	case KEY_ED25519_SK:
		return "ED25519-SK";
	case KEY_ECDSA256_SK:
		return "ECDSA-SK";
	}
	return "unknown";
}

unsigned int
key_size(const Key *k)
{
	BIGNUM *n = NULL;
	BIGNUM *p = NULL;

	switch (k->type) {
	case KEY_RSA1:
		// SSH1の場合は key->rsa と key->dsa は NULL であるので、使わない。
		return k->bits;
	case KEY_RSA:
		RSA_get0_key(k->rsa, &n, NULL, NULL);
		return BN_num_bits(n);
	case KEY_DSA:
		DSA_get0_pqg(k->dsa, &p, NULL, NULL);
		return BN_num_bits(p);
	case KEY_ECDSA256:
		return 256;
	case KEY_ECDSA384:
		return 384;
	case KEY_ECDSA521:
		return 521;
	case KEY_ED25519:
	case KEY_ED25519_SK:
		return 256;	/* XXX */
	case KEY_ECDSA256_SK:
		return 256;
	}
	return 0;
}

// based on OpenSSH 7.1
static char *
key_fingerprint_b64(const char *alg, u_char *dgst_raw, u_int dgst_raw_len)
{
	char *retval;
	unsigned int i, retval_len;
	BIO *bio, *b64;
	BUF_MEM *bufferPtr;

	retval_len = strlen(alg) + 1 + ((dgst_raw_len + 2) / 3) * 4 + 1;
	retval = malloc(retval_len);
	retval[0] = '\0';

	strncat_s(retval, retval_len, alg, _TRUNCATE);
	strncat_s(retval, retval_len, ":", _TRUNCATE);

	b64 = BIO_new(BIO_f_base64());
	bio = BIO_new(BIO_s_mem());
	bio = BIO_push(b64, bio);

	BIO_set_flags(bio, BIO_FLAGS_BASE64_NO_NL);
	BIO_write(bio, dgst_raw, dgst_raw_len);
	BIO_flush(bio);
	BIO_get_mem_ptr(bio, &bufferPtr);
	strncat_s(retval, retval_len, bufferPtr->data, _TRUNCATE);
	BIO_set_close(bio, BIO_NOCLOSE);
	BIO_free_all(bio);

	/* Remove the trailing '=' character */
	for (i = strlen(retval) - 1; retval[i] == '='; i--) {
		retval[i] = '\0';
	}

	return (retval);
}

static char *
key_fingerprint_hex(const char *alg, u_char *dgst_raw, u_int dgst_raw_len)
{
	char *retval;
	unsigned int i, retval_len;

	retval_len = strlen(alg) + 1 + dgst_raw_len * 3 + 1;
	retval = malloc(retval_len);
	retval[0] = '\0';

	strncat_s(retval, retval_len, alg, _TRUNCATE);
	strncat_s(retval, retval_len, ":", _TRUNCATE);

	for (i = 0; i < dgst_raw_len; i++) {
		char hex[4];
		_snprintf_s(hex, sizeof(hex), _TRUNCATE, "%02x:", dgst_raw[i]);
		strncat_s(retval, retval_len, hex, _TRUNCATE);
	}

	/* Remove the trailing ':' character */
	retval[retval_len - 2] = '\0';

	return (retval);
}

#define	FLDBASE		8
#define	FLDSIZE_Y	(FLDBASE + 1)
#define	FLDSIZE_X	(FLDBASE * 2 + 1)
static char *
key_fingerprint_randomart(const char *alg, u_char *dgst_raw, u_int dgst_raw_len, const Key *k)
{
	/*
	* Chars to be used after each other every time the worm
	* intersects with itself.  Matter of taste.
	*/
	char	*augmentation_string = " .o+=*BOX@%&#/^SE";
	char	*retval, *p, title[FLDSIZE_X], hash[FLDSIZE_X];
	unsigned char	 field[FLDSIZE_X][FLDSIZE_Y];
	size_t	 i, tlen, hlen;
	unsigned int	 b;
	int	 x, y, r;
	size_t	 len = strlen(augmentation_string) - 1;

	retval = calloc((FLDSIZE_X + 3 + 1), (FLDSIZE_Y + 2));

	/* initialize field */
	memset(field, 0, FLDSIZE_X * FLDSIZE_Y * sizeof(char));
	x = FLDSIZE_X / 2;
	y = FLDSIZE_Y / 2;

	/* process raw key */
	for (i = 0; i < dgst_raw_len; i++) {
		int input;
		/* each byte conveys four 2-bit move commands */
		input = dgst_raw[i];
		for (b = 0; b < 4; b++) {
			/* evaluate 2 bit, rest is shifted later */
			x += (input & 0x1) ? 1 : -1;
			y += (input & 0x2) ? 1 : -1;

			/* assure we are still in bounds */
			x = max(x, 0);
			y = max(y, 0);
			x = min(x, FLDSIZE_X - 1);
			y = min(y, FLDSIZE_Y - 1);

			/* augment the field */
			if (field[x][y] < len - 2)
				field[x][y]++;
			input = input >> 2;
		}
	}

	/* mark starting point and end point*/
	field[FLDSIZE_X / 2][FLDSIZE_Y / 2] = (unsigned char)(len - 1);
	field[x][y] = (unsigned char)len;

	/* assemble title */
	r = _snprintf_s(title, sizeof(title), _TRUNCATE, "[%s %u]",
	                ssh_key_type(k->type), key_size(k));
	/* If [type size] won't fit, then try [type]; fits "[ED25519-CERT]" */
	if (r < 0 || r >(int)sizeof(title))
		r = _snprintf_s(title, sizeof(title), _TRUNCATE, "[%s]",
		                ssh_key_type(k->type));
	tlen = (r <= 0) ? 0 : strlen(title);

	/* assemble hash ID. */
	r = _snprintf_s(hash, sizeof(hash), _TRUNCATE, "[%s]", alg);
	hlen = (r <= 0) ? 0 : strlen(hash);

	/* output upper border */
	p = retval;
	*p++ = '+';
	for (i = 0; i < (FLDSIZE_X - tlen) / 2; i++)
		*p++ = '-';
	memcpy(p, title, tlen);
	p += tlen;
	for (i += tlen; i < FLDSIZE_X; i++)
		*p++ = '-';
	*p++ = '+';
	*p++ = '\r';
	*p++ = '\n';

	/* output content */
	for (y = 0; y < FLDSIZE_Y; y++) {
		*p++ = '|';
		for (x = 0; x < FLDSIZE_X; x++)
			*p++ = augmentation_string[min(field[x][y], len)];
		*p++ = '|';
		*p++ = '\r';
		*p++ = '\n';
	}

	/* output lower border */
	*p++ = '+';
	for (i = 0; i < (FLDSIZE_X - hlen) / 2; i++)
		*p++ = '-';
	memcpy(p, hash, hlen);
	p += hlen;
	for (i += hlen; i < FLDSIZE_X; i++)
		*p++ = '-';
	*p++ = '+';

	return retval;
}
#undef	FLDBASE
#undef	FLDSIZE_Y
#undef	FLDSIZE_X

//
// fingerprint（指紋：ホスト公開鍵のハッシュ）を生成する
//
char *key_fingerprint(Key *key, fp_rep dgst_rep, digest_algorithm dgst_alg)
{
	char *retval = NULL, *alg;
	unsigned char *dgst_raw;
	int dgst_raw_len;

	// fingerprintのハッシュ値（バイナリ）を求める
	dgst_raw = key_fingerprint_raw(key, dgst_alg, &dgst_raw_len);
	if (dgst_raw == NULL)
		return NULL;

	alg = get_digest_algorithm_name(dgst_alg);

	switch (dgst_rep) {
	case SSH_FP_HEX:
		retval = key_fingerprint_hex(alg, dgst_raw, dgst_raw_len);
		break;
	case SSH_FP_BASE64:
		retval = key_fingerprint_b64(alg, dgst_raw, dgst_raw_len);
		break;
	case SSH_FP_RANDOMART:
		retval = key_fingerprint_randomart(alg, dgst_raw, dgst_raw_len, key);
		break;
	}

	SecureZeroMemory(dgst_raw, dgst_raw_len);
	free(dgst_raw);

	return (retval);
}

//
// キーのメモリ領域確保
//
static void key_add_private(Key *k)
{
	BIGNUM *d, *iqmp, *q, *p, *dmq1, *dmp1;
	BIGNUM *priv_key = NULL;

	d = iqmp = q = p = dmq1 = dmp1 = NULL;

	switch (k->type) {
		case KEY_RSA1:
		case KEY_RSA:
			d = BN_new();
			RSA_set0_key(k->rsa, NULL, NULL, d);

			iqmp = BN_new();
			q = BN_new();
			p = BN_new();
			RSA_set0_factors(k->rsa, p, q);

			dmq1 = BN_new();
			dmp1 = BN_new();
			RSA_set0_crt_params(k->rsa, dmp1, dmq1, iqmp);

			if (d == NULL || iqmp == NULL || q == NULL ||
				p == NULL || dmq1 == NULL || dmp1 == NULL)
				goto error;
			break;

		case KEY_DSA:
			priv_key = BN_new();
			DSA_set0_key(k->dsa, NULL, priv_key);
			if (priv_key == NULL)
				goto error;
			break;

		case KEY_ECDSA256:
		case KEY_ECDSA384:
		case KEY_ECDSA521:
			/* Cannot do anything until we know the group */
			break;

		case KEY_ED25519:
		case KEY_ED25519_SK:
		case KEY_ECDSA256_SK:
			/* no need to prealloc */
			break;

		case KEY_UNSPEC:
			break;

		default:
			goto error;
			break;
	}
	return;

error:
	if (d) {
		BN_free(d);
		// k->rsa->dに NULL をセットすることはできない。
		// RSA_set0_key()では NULL を渡しても何もしない。
	}
	if (iqmp) {
		BN_free(iqmp);
	}
	if (q) {
		BN_free(q);
	}
	if (p) {
		BN_free(p);
	}
	if (dmq1) {
		BN_free(dmq1);
	}
	if (dmp1) {
		BN_free(dmp1);
	}


	if (priv_key == NULL) {
		BN_free(priv_key);
	}

}

Key *key_new_private(int type)
{
	Key *k = key_new(type);

	key_add_private(k);
	return (k);
}


Key *key_new(int type)
{
	int success = 0;
	Key *k = NULL;
	RSA *rsa;
	DSA *dsa;
	BIGNUM *e = NULL, *n = NULL;
	BIGNUM *p, *q, *g, *pub_key;

	k = calloc(1, sizeof(Key));
	if (k == NULL)
		goto error;
	k->type = type;
	k->ecdsa = NULL;
	k->dsa = NULL;
	k->rsa = NULL;
	k->ed25519_pk = NULL;
	k->ed25519_sk = NULL;

	switch (k->type) {
		case KEY_RSA1:
		case KEY_RSA:
			rsa = RSA_new();
			if (rsa == NULL)
				goto error;
			n = BN_new();
			e = BN_new();
			RSA_set0_key(rsa, n, e, NULL);
			if (n == NULL || e == NULL)
				goto error;
			k->rsa = rsa;
			break;

		case KEY_DSA:
			dsa = DSA_new();
			if (dsa == NULL)
				goto error;
			p = BN_new();
			q = BN_new();
			g = BN_new();
			DSA_set0_pqg(dsa, p, q, g);
			pub_key = BN_new();
			DSA_set0_key(dsa, pub_key, NULL);
			if (p == NULL || q == NULL || g == NULL || pub_key == NULL)
				goto error;
			k->dsa = dsa;
			break;

		case KEY_ECDSA256:
		case KEY_ECDSA384:
		case KEY_ECDSA521:
			/* Cannot do anything until we know the group */
			break;

		case KEY_ED25519:
		case KEY_ED25519_SK:
		case KEY_ECDSA256_SK:
			/* no need to prealloc */
			break;

		case KEY_UNSPEC:
			break;

		default:
			goto error;
			break;
	}
	success = 1;

error:
	if (success == 0) {
		key_free(k);
		k = NULL;
	}
	return (k);
}


//
// Key 構造体のメンバのメモリ領域と key 自体を解放する
//   key_new() などで malloc された結果のポインタを渡す
//   Key 構造体を渡してはいけない
//
void key_free(Key *key)
{
	if (key == NULL) {
		return;
	}

	key_init(key);

	free(key);
}

//
// Key 構造体のメンバのメモリ領域解放
//   メンバのみを解放し、key 自体は解放しない
//
void key_init(Key *key)
{
	key->type = KEY_UNSPEC;

	// SSH1
	key->bits = 0;
	if (key->exp != NULL) {
		free(key->exp);
		key->exp = NULL;
	}
	if (key->mod != NULL) {
		free(key->mod);
		key->mod = NULL;
	}

	// SSH2
	if (key->dsa != NULL) {
		DSA_free(key->dsa);
		key->dsa = NULL;
	}
	if (key->rsa != NULL) {
		RSA_free(key->rsa);
		key->rsa = NULL;
	}
	if (key->ecdsa != NULL) {
		EC_KEY_free(key->ecdsa);
		key->ecdsa = NULL;
	}
	if (key->ed25519_pk != NULL) {
		SecureZeroMemory(key->ed25519_pk, ED25519_PK_SZ);
		free(key->ed25519_pk);
		key->ed25519_pk = NULL;
	}
	if (key->ed25519_sk) {
		SecureZeroMemory(key->ed25519_sk, ED25519_SK_SZ);
		free(key->ed25519_sk);
		key->ed25519_sk = NULL;
	}
	if (key->sk_application != NULL) {
		free(key->sk_application);
		key->sk_application = NULL;
	}
	if (key->sk_key_handle != NULL) {
		SecureZeroMemory(key->sk_key_handle, key->sk_key_handle_len);
		free(key->sk_key_handle);
		key->sk_key_handle = NULL;
	}
	key->sk_key_handle_len = 0;
	key->sk_flags = 0;
}

ssh_keytype key_curve_name_to_keytype(char *name)
{
	if (strcmp(name, "nistp256") == 0) {
		return KEY_ECDSA256;
	} else if (strcmp(name, "nistp384") == 0) {
		return KEY_ECDSA384;
	} else if (strcmp(name, "nistp521") == 0) {
		return KEY_ECDSA521;
	}
	return KEY_UNSPEC;
}

char *curve_keytype_to_name(ssh_keytype type)
{
	switch (type) {
		case KEY_ECDSA256:
			return "nistp256";
			break;
		case KEY_ECDSA384:
			return "nistp384";
			break;
		case KEY_ECDSA521:
			return "nistp521";
			break;
	}
	return NULL;
}

//
// キー情報からバッファへ変換する (for SSH2)
// NOTE:
//
int key_to_blob(Key *key, char **blobp, int *lenp)
{
	buffer_t *b;
	char *sshname, *tmp;
	int len;
	int ret = 0;
	BIGNUM *e = NULL, *n = NULL;
	BIGNUM *p, *q, *g, *pub_key;

	b = buffer_init();
	sshname = get_ssh2_hostkey_type_name_from_key(key);

	switch (key->type) {
	case KEY_RSA:
		RSA_get0_key(key->rsa, &n, &e, NULL);
		if ((ret = buffer_put_string(b, sshname, strlen(sshname))) != 0 ||
		    (ret = buffer_put_bignum2(b, e)) != 0 ||
		    (ret = buffer_put_bignum2(b, n)) != 0) {
			goto error;
		}
		break;
	case KEY_DSA:
		DSA_get0_pqg(key->dsa, &p, &q, &g);
		DSA_get0_key(key->dsa, &pub_key, NULL);
		if ((ret = buffer_put_string(b, sshname, strlen(sshname))) != 0 ||
		    (ret = buffer_put_bignum2(b, p)) != 0 ||
		    (ret = buffer_put_bignum2(b, q)) != 0 ||
		    (ret = buffer_put_bignum2(b, g)) != 0 ||
		    (ret = buffer_put_bignum2(b, pub_key)) != 0) {
			goto error;
		}
		break;
	case KEY_ECDSA256:
	case KEY_ECDSA384:
	case KEY_ECDSA521:
		tmp = curve_keytype_to_name(key->type);
		if ((ret = buffer_put_string(b, sshname, strlen(sshname))) != 0 ||
		    (ret = buffer_put_string(b, tmp, strlen(tmp))) != 0 ||
		    (ret = buffer_put_ec(b, EC_KEY_get0_public_key(key->ecdsa),
		                            EC_KEY_get0_group(key->ecdsa))) != 0) {
			goto error;
		}
		break;
	case KEY_ED25519:
		if ((ret = buffer_put_cstring(b, sshname)) != 0 ||
		    (ret = buffer_put_string(b, key->ed25519_pk, ED25519_PK_SZ)) != 0) {
			goto error;
		}
		break;
	case KEY_ED25519_SK:
		if ((ret = buffer_put_cstring(b, sshname)) != 0 ||
		    (ret = buffer_put_string(b, key->ed25519_pk, ED25519_PK_SZ)) != 0 ||
		    (ret = buffer_put_cstring(b, key->sk_application)) != 0) {
			goto error;
		}
		break;
	case KEY_ECDSA256_SK:
		tmp = curve_keytype_to_name(KEY_ECDSA256);
		if ((ret = buffer_put_cstring(b, sshname)) != 0 ||
		    (ret = buffer_put_cstring(b, tmp)) != 0 ||
		    (ret = buffer_put_ec(b, EC_KEY_get0_public_key(key->ecdsa),
		                            EC_KEY_get0_group(key->ecdsa))) != 0 ||
		    (ret = buffer_put_cstring(b, key->sk_application)) != 0) {
			goto error;
		}
		break;

	default:
		ret = SSH_ERR_KEY_TYPE_UNKNOWN;
		goto error;
	}

	len = buffer_len(b);
	if (lenp != NULL)
		*lenp = len;
	if (blobp != NULL) {
		*blobp = malloc(len);
		if (*blobp == NULL) {
			ret = SSH_ERR_ALLOC_FAIL;
			goto error;
		}
		memcpy(*blobp, buffer_ptr(b), len);
	}

error:
	buffer_free(b);

	return ret;
}


//
// バッファからキー情報を取り出す(for SSH2)
// NOTE: 返値はアロケート領域になるので、呼び出し側で解放すること。
//
Key *key_from_blob(char *data, int blen)
{
	buffer_t *b = NULL;
	char *ktype = NULL;
	size_t len;
	RSA *rsa = NULL;
	DSA *dsa = NULL;
	EC_KEY *ecdsa = NULL;
	EC_POINT *q = NULL;
	char *curve = NULL;
	Key *hostkey = NULL;  // hostkey
	ssh_keytype type;
	unsigned char *pk = NULL;
	BIGNUM *e = NULL, *n = NULL;
	BIGNUM *p = NULL, *dsa_q = NULL, *g = NULL, *pub_key = NULL;

	if (data == NULL)
		goto error;

	hostkey = malloc(sizeof(Key));
	if (hostkey == NULL)
		goto error;

	memset(hostkey, 0, sizeof(Key));

	b = buffer_init();
	if (b == NULL)
		goto error;

	if (buffer_put(b, data, blen) != 0)
		goto error;
	buffer_rewind(b);

	if (buffer_get_string(b, &ktype, NULL) != 0)
		goto error;
	type = get_hostkey_type_from_name(ktype);

	switch (type) {
	case KEY_RSA: // RSA key
		rsa = RSA_new();
		if (rsa == NULL) {
			goto error;
		}

		if (buffer_get_bignum2(b, &e) != 0 ||
		    buffer_get_bignum2(b, &n) != 0) {
			goto error;
		}

		if (!RSA_set0_key(rsa, n, e, NULL)) {
			goto error;
		}
		e = n = NULL; /* transferred */

		hostkey->type = type;
		hostkey->rsa = rsa;
		break;

	case KEY_DSA: // DSA key
		dsa = DSA_new();
		if (dsa == NULL) {
			goto error;
		}

		if (buffer_get_bignum2(b, &p) != 0 ||
		    buffer_get_bignum2(b, &dsa_q) != 0 ||
		    buffer_get_bignum2(b, &g) != 0 ||
		    buffer_get_bignum2(b, &pub_key) != 0) {
			goto error;
		}

		if (!DSA_set0_pqg(dsa, p, dsa_q, g)) {
			goto error;
		}
		p = dsa_q = g = NULL; /* transferred */
		if (!DSA_set0_key(dsa, pub_key, NULL)) {
			goto error;
		}
		pub_key = NULL; /* transferred */

		hostkey->type = type;
		hostkey->dsa = dsa;
		break;

	case KEY_ECDSA256: // ECDSA
	case KEY_ECDSA384:
	case KEY_ECDSA521:
		if (buffer_get_string(b, &curve, NULL) != 0)
			goto error;
		if (type != key_curve_name_to_keytype(curve)) {
			goto error;
		}

		ecdsa = EC_KEY_new_by_curve_name(keytype_to_cipher_nid(type));
		if (ecdsa == NULL) {
			goto error;
		}

		q = EC_POINT_new(EC_KEY_get0_group(ecdsa));
		if (q == NULL) {
			goto error;
		}

		if (buffer_get_ec(b, q, EC_KEY_get0_group(ecdsa)) != 0) {
			goto error;
		}
		if (key_ec_validate_public(EC_KEY_get0_group(ecdsa), q) == -1) {
			goto error;
		}

		if (EC_KEY_set_public_key(ecdsa, q) != 1) {
			goto error;
		}

		hostkey->type = type;
		hostkey->ecdsa = ecdsa;
		break;

	case KEY_ED25519:
		if (buffer_get_string(b, &pk, &len) != 0)
			goto error;
		if (pk == NULL)
			goto error;
		if (len != ED25519_PK_SZ)
			goto error;

		hostkey->type = type;
		hostkey->ed25519_pk = pk;
		pk = NULL;
		break;

	case KEY_ED25519_SK:
		if (buffer_get_string(b, &pk, &len) != 0)
			goto error;
		if (pk == NULL)
			goto error;
		if (len != ED25519_PK_SZ) {
			free(pk);
			goto error;
		}
		if (buffer_get_cstring(b, &hostkey->sk_application, NULL) != 0) {
			free(pk);
			goto error;
		}

		hostkey->type = type;
		hostkey->ed25519_pk = pk;
		pk = NULL;
		break;

	case KEY_ECDSA256_SK:
		if (buffer_get_string(b, &curve, NULL) != 0)
			goto error;
		if (key_curve_name_to_keytype(curve) != KEY_ECDSA256) {
			goto error;
		}

		ecdsa = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
		if (ecdsa == NULL) {
			goto error;
		}
		q = EC_POINT_new(EC_KEY_get0_group(ecdsa));
		if (q == NULL) {
			goto error;
		}
		if (buffer_get_ec(b, q, EC_KEY_get0_group(ecdsa)) != 0) {
			goto error;
		}
		if (key_ec_validate_public(EC_KEY_get0_group(ecdsa), q) == -1) {
			goto error;
		}
		if (EC_KEY_set_public_key(ecdsa, q) != 1) {
			goto error;
		}
		if (buffer_get_cstring(b, &hostkey->sk_application, NULL) != 0) {
			goto error;
		}

		hostkey->type = type;
		hostkey->ecdsa = ecdsa;
		break;

	default: // unknown key
		goto error;
	}

	return (hostkey);

error:
	buffer_free(b);
	free(ktype);

	BN_clear_free(e);
	BN_clear_free(n);
	if (rsa != NULL)
		RSA_free(rsa);

	BN_clear_free(p);
	BN_clear_free(dsa_q);
	BN_clear_free(g);
	BN_clear_free(pub_key);
	if (dsa != NULL)
		DSA_free(dsa);

	if (ecdsa != NULL)
		EC_KEY_free(ecdsa);

	free(hostkey);

	return NULL;
}


static int ssh_ed25519_sign(Key *key, char **sigp, int *lenp, char *data, int datalen)
{
	char *sig = NULL;
	int slen, len;
	unsigned long long smlen;
	int r, ret;
	buffer_t *b;

	smlen = slen = datalen + crypto_sign_ed25519_BYTES;
	sig = malloc(slen);
	if (sig == NULL)
		return SSH_ERR_ALLOC_FAIL;

	if ((ret = crypto_sign_ed25519(sig, &smlen, data, datalen,
	    key->ed25519_sk)) != 0 || smlen <= datalen) {
		//error("%s: crypto_sign_ed25519 failed: %d", __func__, ret);
		r = SSH_ERR_INVALID_ARGUMENT;
		goto out;
	}
	/* encode signature */
	b = buffer_init();
	if (b == NULL) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	if (buffer_put_cstring(b, "ssh-ed25519") != 0 ||
	    buffer_put_string(b, sig, (int)(smlen - datalen)) != 0) {
		goto out;
	}
	len = buffer_len(b);
	if (lenp != NULL)
		*lenp = len;
	if (sigp != NULL) {
		*sigp = malloc(len);
		memcpy(*sigp, buffer_ptr(b), len);
	}
	/* success */
	r = 0;
out:
	buffer_free(b);
	if (sig != NULL) {
		SecureZeroMemory(sig, slen);
		free(sig);
	}

	return r;
}


BOOL generate_SSH2_keysign(Key *keypair, char **sigptr, int *siglen, char *data, int datalen, ssh_keyalgo keyalgo, HWND hwnd, const char *sk_hint)
{
	buffer_t *msg = NULL;
	char *s;
	int ret;

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		return FALSE;
	}

	switch (keypair->type) {
	case KEY_RSA: // RSA
	{
		u_char digest[SSH_DIGEST_MAX_LENGTH], *sig;
		u_int slen, dlen, len;
		int ok, nid;
		digest_algorithm hash_alg;

		// ダイジェスト値の計算
		hash_alg = get_ssh2_key_hash_alg(keyalgo);
		if (ssh_digest_memory(hash_alg, data, datalen, digest, sizeof(digest)) != 0)
			goto error;
		dlen = ssh_digest_bytes(hash_alg);

		slen = RSA_size(keypair->rsa);
		sig = malloc(slen);
		if (sig == NULL)
			goto error;

		// 電子署名を計算
		nid = get_ssh2_key_hashtype(keyalgo); // ssh-rsa, rsa-sha2-256, rsa-sha2-512 の可能性がある
		ok = RSA_sign(nid, digest, dlen, sig, &len, keypair->rsa);
		SecureZeroMemory(digest, sizeof(digest));
		if (ok != 1) { // error
			free(sig);
			goto error;
		}
		// 署名のサイズがバッファより小さい場合、後ろへずらす。先頭はゼロで埋める。
		if (len < slen) {
			u_int diff = slen - len;
			memmove(sig + diff, sig, len);
			memset(sig, 0, diff);

		} else if (len > slen) {
			free(sig);
			goto error;

		} else {
			// do nothing

		}

		s = get_ssh2_hostkey_algorithm_name(keyalgo);
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||
		    buffer_put_string(msg, sig, slen) != 0) {
			goto error;
		}
		len = buffer_len(msg);

		// setting
		*siglen = len;
		*sigptr = malloc(len);
		if (*sigptr == NULL) {
			free(sig);
			goto error;
		}
		memcpy(*sigptr, buffer_ptr(msg), len);
		free(sig);

		break;
	}
	case KEY_DSA: // DSA
	{
		DSA_SIG *sig;
		u_char digest[SSH_DIGEST_MAX_LENGTH], sigblob[SIGBLOB_LEN];
		u_int rlen, slen, len, dlen;
		BIGNUM *bignum_r, *bignum_s;

		// ダイジェストの計算
		if (ssh_digest_memory(SSH_DIGEST_SHA1, data, datalen, digest, sizeof(digest)) != 0)
			goto error;
		dlen = ssh_digest_bytes(SSH_DIGEST_SHA1);

		// DSA電子署名を計算
		sig = DSA_do_sign(digest, dlen, keypair->dsa);
		SecureZeroMemory(digest, sizeof(digest));
		if (sig == NULL) {
			goto error;
		}

		// BIGNUMからバイナリ値への変換
		DSA_SIG_get0(sig, &bignum_r, &bignum_s);
		rlen = BN_num_bytes(bignum_r);
		slen = BN_num_bytes(bignum_s);
		if (rlen > INTBLOB_LEN || slen > INTBLOB_LEN) {
			DSA_SIG_free(sig);
			goto error;
		}
		memset(sigblob, 0, SIGBLOB_LEN);
		BN_bn2bin(bignum_r, sigblob+ SIGBLOB_LEN - INTBLOB_LEN - rlen);
		BN_bn2bin(bignum_s, sigblob+ SIGBLOB_LEN - slen);
		DSA_SIG_free(sig);

		// setting
		s = get_ssh2_hostkey_type_name_from_key(keypair);
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||
		    buffer_put_string(msg, sigblob, sizeof(sigblob)) != 0) {
			goto error;
		}
		len = buffer_len(msg);

		// setting
		*siglen = len;
		*sigptr = malloc(len);
		if (*sigptr == NULL) {
			goto error;
		}
		memcpy(*sigptr, buffer_ptr(msg), len);

		break;
	}
	case KEY_ECDSA256: // ECDSA
	case KEY_ECDSA384:
	case KEY_ECDSA521:
	{
		ECDSA_SIG *sig;
		u_char digest[SSH_DIGEST_MAX_LENGTH];
		u_int len, dlen;
		buffer_t *buf2 = NULL;
		BIGNUM *br, *bs;
		digest_algorithm hash_alg;

		// ダイジェストの計算
		hash_alg = keytype_to_hash_alg(keypair->type);
		if (ssh_digest_memory(hash_alg, data, datalen, digest, sizeof(digest)) != 0)
			goto error;
		dlen = ssh_digest_bytes(hash_alg);

		// 電子署名を計算
		sig = ECDSA_do_sign(digest, dlen, keypair->ecdsa);
		SecureZeroMemory(digest, sizeof(digest));

		if (sig == NULL) {
			goto error;
		}

		buf2 = buffer_init();
		if (buf2 == NULL) {
			// TODO: error check
			goto error;
		}
		ECDSA_SIG_get0(sig, &br, &bs);
		if (buffer_put_bignum2(buf2, br) != 0 ||
		    buffer_put_bignum2(buf2, bs) != 0) {
			goto error;
		}
		ECDSA_SIG_free(sig);

		s = get_ssh2_hostkey_type_name_from_key(keypair);
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||
		    buffer_put_string(msg, buffer_ptr(buf2), buffer_len(buf2)) != 0) {
			goto error;
		}
		buffer_free(buf2);
		len = buffer_len(msg);

		*siglen = len;
		*sigptr = malloc(len);
		if (*sigptr == NULL) {
			goto error;
		}
		memcpy(*sigptr, buffer_ptr(msg), len);

		break;
	}

	case KEY_ED25519:
		ret = ssh_ed25519_sign(keypair, sigptr, siglen, data, datalen);
		if (ret != 0)
			goto error;
		break;

	case KEY_ED25519_SK:
	case KEY_ECDSA256_SK:
		// 署名はセキュリティキーが行う
		ret = sk_webauthn_sign(keypair, hwnd, sk_hint, data, datalen, sigptr, siglen);
		if (ret != 0)
			goto error;
		break;

	default:
		buffer_free(msg);
		return FALSE;
		break;
	}

	buffer_free(msg);
	return TRUE;

error:
	buffer_free(msg);

	return FALSE;
}


int get_SSH2_publickey_blob(PTInstVar pvar, buffer_t **blobptr, int *bloblen)
{
	buffer_t *msg = NULL;
	Key *keypair;
	char *s, *tmp;
	BIGNUM *e = NULL, *n = NULL;
	BIGNUM *p, *q, *g, *pub_key;
	int ret = 0;

	msg = buffer_init();
	if (msg == NULL) {
		ret = SSH_ERR_ALLOC_FAIL;
		goto out;
	}

	keypair = pvar->auth_state.cur_cred.key_pair;

	switch (keypair->type) {
	case KEY_RSA: // RSA
		s = get_ssh2_hostkey_type_name_from_key(keypair);
		RSA_get0_key(keypair->rsa, &n, &e, NULL);
		if ((ret = buffer_put_string(msg, s, strlen(s))) != 0 ||
		    (ret = buffer_put_bignum2(msg, e)) != 0 || // 公開指数
		    (ret = buffer_put_bignum2(msg, n)) != 0) { // p×q
			goto out;
		}
		break;
	case KEY_DSA: // DSA
		s = get_ssh2_hostkey_type_name_from_key(keypair);
		DSA_get0_pqg(keypair->dsa, &p, &q, &g);
		DSA_get0_key(keypair->dsa, &pub_key, NULL);
		if ((ret = buffer_put_string(msg, s, strlen(s))) != 0 ||
		    (ret = buffer_put_bignum2(msg, p)) != 0 ||       // 素数
		    (ret = buffer_put_bignum2(msg, q)) != 0 ||       // (p-1)の素因数
		    (ret = buffer_put_bignum2(msg, g)) != 0 ||       // 整数
		    (ret = buffer_put_bignum2(msg, pub_key)) != 0) { // 公開鍵
			goto out;
		}
		break;
	case KEY_ECDSA256: // ECDSA
	case KEY_ECDSA384:
	case KEY_ECDSA521:
		s = get_ssh2_hostkey_type_name_from_key(keypair);
		tmp = curve_keytype_to_name(keypair->type);
		if ((ret = buffer_put_string(msg, s, strlen(s))) != 0 ||
		    (ret = buffer_put_string(msg, tmp, strlen(tmp))) != 0 ||
		    (ret = buffer_put_ec(msg, EC_KEY_get0_public_key(keypair->ecdsa),
		                              EC_KEY_get0_group(keypair->ecdsa))) != 0) {
			goto out;
		}
		break;
	case KEY_ED25519:
		s = get_ssh2_hostkey_type_name_from_key(keypair);
		if ((ret = buffer_put_cstring(msg, s)) != 0 ||
			(ret = buffer_put_string(msg, keypair->ed25519_pk, ED25519_PK_SZ)) != 0) {
			goto out;
		}
		break;
	case KEY_ED25519_SK:
		s = get_ssh2_hostkey_type_name_from_key(keypair);
		if ((ret = buffer_put_cstring(msg, s)) != 0 ||
			(ret = buffer_put_string(msg, keypair->ed25519_pk, ED25519_PK_SZ)) != 0 ||
			(ret = buffer_put_cstring(msg, keypair->sk_application)) != 0) {
			goto out;
		}
		break;
	case KEY_ECDSA256_SK:
		s = get_ssh2_hostkey_type_name_from_key(keypair);
		tmp = curve_keytype_to_name(KEY_ECDSA256);
		if ((ret = buffer_put_cstring(msg, s)) != 0 ||
		    (ret = buffer_put_cstring(msg, tmp)) != 0 ||
		    (ret = buffer_put_ec(msg, EC_KEY_get0_public_key(keypair->ecdsa),
		                              EC_KEY_get0_group(keypair->ecdsa))) != 0 ||
		    (ret = buffer_put_cstring(msg, keypair->sk_application)) != 0) {
			goto out;
		}
		break;
	default:
		ret = SSH_ERR_KEY_TYPE_UNKNOWN;
		goto out;
	}

	*blobptr = msg;
	*bloblen = buffer_len(msg);

out:
	return ret;
}

digest_algorithm keytype_to_hash_alg(ssh_keytype type)
{
	switch (type) {
		case KEY_ECDSA256:
			return SSH_DIGEST_SHA256;
		case KEY_ECDSA384:
			return SSH_DIGEST_SHA384;
		case KEY_ECDSA521:
			return SSH_DIGEST_SHA512;
	}
	return SSH_DIGEST_MAX;
}

int keytype_to_hash_nid(ssh_keytype type)
{
	switch (type) {
		case KEY_ECDSA256:
			return NID_sha256;
		case KEY_ECDSA384:
			return NID_sha384;
		case KEY_ECDSA521:
			return NID_sha512;
	}
	return NID_undef;
}

int keytype_to_cipher_nid(ssh_keytype type)
{
	switch (type) {
		case KEY_ECDSA256:
			return NID_X9_62_prime256v1;
		case KEY_ECDSA384:
			return NID_secp384r1;
		case KEY_ECDSA521:
			return NID_secp521r1;
	}
	return NID_undef;
}

ssh_keytype nid_to_keytype(int nid)
{
	switch (nid) {
		case NID_X9_62_prime256v1:
			return KEY_ECDSA256;
		case NID_secp384r1:
			return KEY_ECDSA384;
		case NID_secp521r1:
			return KEY_ECDSA521;
	}
	return KEY_UNSPEC;
}

int key_private_serialize(Key *key, buffer_t *b)
{
	char *s;
	BIGNUM *e, *n, *d, *iqmp, *p, *q;
	BIGNUM *g, *pub_key, *priv_key;
	int r = SSH_ERR_INTERNAL_ERROR;

	s = get_ssh2_hostkey_type_name_from_key(key);
	if ((r = buffer_put_cstring(b, s)) != 0) {
		goto out;
	}

	switch (key->type) {
		case KEY_RSA:
			RSA_get0_key(key->rsa, &n, &e, &d);
			RSA_get0_factors(key->rsa, &p, &q);
			RSA_get0_crt_params(key->rsa, NULL, NULL, &iqmp);

			if ((r = buffer_put_bignum2(b, n)) != 0 ||
			    (r = buffer_put_bignum2(b, e)) != 0 ||
			    (r = buffer_put_bignum2(b, d)) != 0 ||
			    (r = buffer_put_bignum2(b, iqmp)) != 0 ||
			    (r = buffer_put_bignum2(b, p)) != 0 ||
			    (r = buffer_put_bignum2(b, q)) != 0) {
				goto out;
			}
			break;

		case KEY_DSA:
			DSA_get0_pqg(key->dsa, &p, &q, &g);
			DSA_get0_key(key->dsa, &pub_key, &priv_key);

			if ((r = buffer_put_bignum2(b, p)) != 0 ||
			    (r = buffer_put_bignum2(b, q)) != 0 ||
			    (r = buffer_put_bignum2(b, g)) != 0 ||
			    (r = buffer_put_bignum2(b, pub_key)) != 0 ||
			    (r = buffer_put_bignum2(b, priv_key)) != 0) {
				goto out;
			}
			break;

		case KEY_ECDSA256:
		case KEY_ECDSA384:
		case KEY_ECDSA521:
			if ((r = buffer_put_cstring(b, curve_keytype_to_name(key->type))) != 0 ||
			    (r = buffer_put_ec(b, EC_KEY_get0_public_key(key->ecdsa),
			                          EC_KEY_get0_group(key->ecdsa))) != 0 ||
			    (r = buffer_put_bignum2(b, (BIGNUM *)EC_KEY_get0_private_key(key->ecdsa))) != 0) {
				goto out;
			}
			break;

		case KEY_ED25519:
			if ((r = buffer_put_string(b, key->ed25519_pk, ED25519_PK_SZ)) != 0 ||
			    (r = buffer_put_string(b, key->ed25519_sk, ED25519_SK_SZ)) != 0) {
				goto out;
			}
			break;

		default:
			break;
	}

out:
	return r;
}

// from OpenSSH 10.4p1 ssh-rsa.c
int
ssh_rsa_complete_crt_parameters(const BIGNUM *rsa_d, const BIGNUM *rsa_p,
    const BIGNUM *rsa_q, const BIGNUM *rsa_iqmp, BIGNUM **rsa_dmp1,
    BIGNUM **rsa_dmq1)
{
	BIGNUM *aux = NULL, *d_consttime = NULL;
	BN_CTX *ctx = NULL;
	int r;

	*rsa_dmq1 = *rsa_dmp1 = NULL;
	if ((ctx = BN_CTX_new()) == NULL)
		return SSH_ERR_ALLOC_FAIL;
	if ((aux = BN_new()) == NULL ||
	    (*rsa_dmq1 = BN_new()) == NULL ||
	    (*rsa_dmp1 = BN_new()) == NULL)
		return SSH_ERR_ALLOC_FAIL;
	if ((d_consttime = BN_dup(rsa_d)) == NULL) {
		r = SSH_ERR_ALLOC_FAIL;
		goto out;
	}
	BN_set_flags(aux, BN_FLG_CONSTTIME);
	BN_set_flags(d_consttime, BN_FLG_CONSTTIME);

	if ((BN_sub(aux, rsa_q, BN_value_one()) == 0) ||
	    (BN_mod(*rsa_dmq1, d_consttime, aux, ctx) == 0) ||
	    (BN_sub(aux, rsa_p, BN_value_one()) == 0) ||
	    (BN_mod(*rsa_dmp1, d_consttime, aux, ctx) == 0)) {
		r = SSH_ERR_LIBCRYPTO_ERROR;
		goto out;
	}
	/* success */
	r = 0;
out:
	BN_clear_free(aux);
	BN_clear_free(d_consttime);
	BN_CTX_free(ctx);
	return r;
}

Key *key_private_deserialize(buffer_t *blob)
{
	int success = 0;
	char *type_name = NULL;
	Key *k = NULL;
	size_t pklen, sklen;
	int type;
	BIGNUM *e = NULL, *n = NULL, *d = NULL;
	BIGNUM *dmp1 = NULL, *dmq1 = NULL, *iqmp = NULL;
	BIGNUM *p = NULL, *q = NULL;
	BIGNUM *g = NULL, *pub_key = NULL, *priv_key = NULL;

	if (buffer_get_string(blob, &type_name, NULL) != 0)
		goto error;
	if (type_name == NULL)
		goto error;
	type = get_hostkey_type_from_name(type_name);

	k = key_new_private(type);
	if (k == NULL)
		goto error;

	switch (type) {
		case KEY_RSA:
			// from OpenSSH 10.4p1 ssh-rsa.c
			if (buffer_get_bignum2(blob, &n) != 0 ||
				buffer_get_bignum2(blob, &e) != 0) {
				goto error;
			}
			if (!RSA_set0_key(k->rsa, n, e, NULL)) {
				goto error;
			}
			n = e = NULL; /* transferred */
			if (buffer_get_bignum2(blob, &d) != 0 ||
			    buffer_get_bignum2(blob, &iqmp) != 0 ||
			    buffer_get_bignum2(blob, &p) != 0 ||
			    buffer_get_bignum2(blob, &q) != 0) {
				goto error;
			}
			if (ssh_rsa_complete_crt_parameters(d, p, q, iqmp, &dmp1, &dmq1) != 0) {
				goto error;
			}
			if (!RSA_set0_key(k->rsa, NULL, NULL, d)) {
				goto error;
			}
			d = NULL; /* transferred */
			if (!RSA_set0_factors(k->rsa, p, q)) {
				goto error;
			}
			p = q = NULL; /* transferred */
			if (!RSA_set0_crt_params(k->rsa, dmp1, dmq1, iqmp)) {
				goto error;
			}
			dmp1 = dmq1 = iqmp = NULL;
			if (RSA_blinding_on(k->rsa, NULL) != 1) {
				goto error;
			}

			break;

		case KEY_DSA:
			// from OpenSSH 9.9p1 ssh-dss.c
			if (buffer_get_bignum2(blob, &p) != 0 ||
			    buffer_get_bignum2(blob, &q) != 0 ||
			    buffer_get_bignum2(blob, &g) != 0 ||
			    buffer_get_bignum2(blob, &pub_key) != 0 ||
			    buffer_get_bignum2(blob, &priv_key) != 0) {
				goto error;
			}
			if (!DSA_set0_pqg(k->dsa, p, q, g)) {
				goto error;
			}
			p = q = g = NULL; /* transferred */
			if (!DSA_set0_key(k->dsa, pub_key, NULL)) {
				goto error;
			}
			pub_key = NULL; /* transferred */
			if (!DSA_set0_key(k->dsa, NULL, priv_key)) {
				goto error;
			}
			priv_key = NULL; /* transferred */

			break;

		case KEY_ECDSA256:
		case KEY_ECDSA384:
		case KEY_ECDSA521:
			{
			int success = 0;
			unsigned int nid;
			char *curve = NULL;
			ssh_keytype skt;
			BIGNUM *exponent = NULL;
			EC_POINT *q = NULL;

			nid = keytype_to_cipher_nid(type);
			if (buffer_get_string(blob, &curve, NULL) != 0)
				goto ecdsa_error;
			skt = key_curve_name_to_keytype(curve);
			if (nid != keytype_to_cipher_nid(skt))
				goto ecdsa_error;

			if ((k->ecdsa = EC_KEY_new_by_curve_name(nid)) == NULL)
				goto ecdsa_error;
			if ((q = EC_POINT_new(EC_KEY_get0_group(k->ecdsa))) == NULL)
				goto ecdsa_error;

			if (buffer_get_ec(blob, q, EC_KEY_get0_group(k->ecdsa)) != 0 ||
			    buffer_get_bignum2(blob, &exponent) != 0)
				goto ecdsa_error;
			if (EC_KEY_set_public_key(k->ecdsa, q) != 1)
				goto ecdsa_error;
			if (EC_KEY_set_private_key(k->ecdsa, exponent) != 1)
				goto ecdsa_error;
			if (key_ec_validate_public(EC_KEY_get0_group(k->ecdsa),
			                           EC_KEY_get0_public_key(k->ecdsa)) != 0)
				goto ecdsa_error;
			if (key_ec_validate_private(k->ecdsa) != 0)
				goto ecdsa_error;

			success = 1;

ecdsa_error:
			free(curve);
			if (exponent)
				BN_clear_free(exponent);
			if (q)
				EC_POINT_free(q);
			if (success == 0)
				goto error;
			}
			break;

		case KEY_ED25519:
			if (buffer_get_string(blob, &k->ed25519_pk, &pklen) != 0 ||
			    buffer_get_string(blob, &k->ed25519_sk, &sklen) != 0)
				goto error;
			if (pklen != ED25519_PK_SZ)
				goto error;
			if (sklen != ED25519_SK_SZ)
				goto error;
			break;

		case KEY_ED25519_SK:
			{
			u_char *reserved = NULL;

			// 秘密鍵はセキュリティキーの中にあり、ファイルには key handle だけがある
			if (buffer_get_string(blob, &k->ed25519_pk, &pklen) != 0 ||
			    buffer_get_cstring(blob, &k->sk_application, NULL) != 0 ||
			    buffer_get_char(blob, &k->sk_flags) != 0 ||
			    buffer_get_string(blob, &k->sk_key_handle, &k->sk_key_handle_len) != 0 ||
			    buffer_get_string(blob, &reserved, NULL) != 0)
				goto error;
			free(reserved);
			if (pklen != ED25519_PK_SZ)
				goto error;
			if (k->sk_key_handle_len == 0)
				goto error;
			}
			break;

		case KEY_ECDSA256_SK:
			{
			int success = 0;
			char *curve = NULL;
			u_char *reserved = NULL;
			EC_POINT *q = NULL;

			// 秘密鍵はセキュリティキーの中にあり、ファイルには key handle だけがある
			if (buffer_get_string(blob, &curve, NULL) != 0)
				goto ecdsa_sk_error;
			if (key_curve_name_to_keytype(curve) != KEY_ECDSA256)
				goto ecdsa_sk_error;
			if ((k->ecdsa = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1)) == NULL)
				goto ecdsa_sk_error;
			if ((q = EC_POINT_new(EC_KEY_get0_group(k->ecdsa))) == NULL)
				goto ecdsa_sk_error;
			if (buffer_get_ec(blob, q, EC_KEY_get0_group(k->ecdsa)) != 0)
				goto ecdsa_sk_error;
			if (key_ec_validate_public(EC_KEY_get0_group(k->ecdsa), q) != 0)
				goto ecdsa_sk_error;
			if (EC_KEY_set_public_key(k->ecdsa, q) != 1)
				goto ecdsa_sk_error;
			if (buffer_get_cstring(blob, &k->sk_application, NULL) != 0 ||
			    buffer_get_char(blob, &k->sk_flags) != 0 ||
			    buffer_get_string(blob, &k->sk_key_handle, &k->sk_key_handle_len) != 0 ||
			    buffer_get_string(blob, &reserved, NULL) != 0)
				goto ecdsa_sk_error;
			if (k->sk_key_handle_len == 0)
				goto ecdsa_sk_error;

			success = 1;

ecdsa_sk_error:
			free(curve);
			free(reserved);
			if (q)
				EC_POINT_free(q);
			if (success == 0)
				goto error;
			}
			break;

		default:
			goto error;
			break;
	}

	success = 1;

error:
	free(type_name);

	BN_clear_free(n);
	BN_clear_free(e);
	BN_clear_free(d);
	BN_clear_free(iqmp);
	BN_clear_free(p);
	BN_clear_free(q);
	BN_clear_free(dmp1);
	BN_clear_free(dmq1);

	BN_clear_free(g);
	BN_clear_free(pub_key);
	BN_clear_free(priv_key);

	if (success == 0) {
		key_free(k);
		k = NULL;
	}

	return (k);
}

// from OpenSSH 10.0p2 sshkey.c
int key_ec_validate_public(const EC_GROUP *group, const EC_POINT *public)
{
	EC_POINT *nq = NULL;
	BIGNUM *order = NULL, *x = NULL, *y = NULL, *tmp = NULL;
	int ret = -1;

	/*
	 * NB. This assumes OpenSSL has already verified that the public
	 * point lies on the curve. This is done by EC_POINT_oct2point()Add commentMore actions
	 * implicitly calling EC_POINT_is_on_curve(). If this code is ever
	 * reachable with public points not unmarshalled using
	 * EC_POINT_oct2point then the caller will need to explicitly check.
	 */

	/* Q != infinity */
	if (EC_POINT_is_at_infinity(group, public)) {
		goto out;
	}

	if ((x = BN_new()) == NULL ||
	    (y = BN_new()) == NULL ||
	    (order = BN_new()) == NULL ||
	    (tmp = BN_new()) == NULL) {
		goto out;
	}

	/* log2(x) > log2(order)/2, log2(y) > log2(order)/2 */
	if (EC_GROUP_get_order(group, order, NULL) != 1 ||
	    EC_POINT_get_affine_coordinates_GFp(group, public,
	    x, y, NULL) != 1) {
		goto out;
	}
	if (BN_num_bits(x) <= BN_num_bits(order) / 2 ||
	    BN_num_bits(y) <= BN_num_bits(order) / 2) {
		goto out;
	}

	/* nQ == infinity (n == order of subgroup) */
	if ((nq = EC_POINT_new(group)) == NULL) {
		goto out;
	}
	if (EC_POINT_mul(group, nq, NULL, public, order, NULL) != 1) {
		goto out;
	}
	if (EC_POINT_is_at_infinity(group, nq) != 1) {
		goto out;
	}

	/* x < order - 1, y < order - 1 */
	if (!BN_sub(tmp, order, BN_value_one())) {
		goto out;
	}
	if (BN_cmp(x, tmp) >= 0 || BN_cmp(y, tmp) >= 0) {
		goto out;
	}
	ret = 0;
out:
	BN_clear_free(x);
	BN_clear_free(y);
	BN_clear_free(order);
	BN_clear_free(tmp);
	EC_POINT_free(nq);
	return ret;
}

// from OpenSSH 10.0p2 sshkey.c
int key_ec_validate_private(EC_KEY *key)
{
	BIGNUM *order = NULL, *tmp = NULL;
	int ret = -1;

	if ((order = BN_new()) == NULL || (tmp = BN_new()) == NULL) {
		goto out;
	}

	/* log2(private) > log2(order)/2 */
	if (EC_GROUP_get_order(EC_KEY_get0_group(key), order, NULL) != 1) {
		goto out;
	}
	if (BN_num_bits(EC_KEY_get0_private_key(key)) <=
	    BN_num_bits(order) / 2) {
		goto out;
	}

	/* private < order - 1 */
	if (!BN_sub(tmp, order, BN_value_one())) {
		goto out;
	}
	if (BN_cmp(EC_KEY_get0_private_key(key), tmp) >= 0) {
		goto out;
	}
	ret = 0;
out:
	BN_clear_free(order);
	BN_clear_free(tmp);
	return ret;
}

static void hostkeys_update_ctx_free(struct hostkeys_update_ctx *ctx)
{
	size_t i;

	if (ctx == NULL)
		return;
	for (i = 0; i < ctx->nkeys; i++)
		key_free(ctx->keys[i]);
	free(ctx->keys);
	free(ctx->keys_seen);
	for (i = 0; i < ctx->nold; i++)
		key_free(ctx->old_keys[i]);
	free(ctx->old_keys);
	free(ctx->host_str);
	free(ctx->ip_str);
	free(ctx);
}


// 許可されたホスト鍵アルゴリズムかをチェックする。
//
// return 1: matched
//        0: not matched
//
static int check_hostkey_algorithm(PTInstVar pvar, Key *key)
{
	int i, index;

	for (i = 0; pvar->settings.HostKeyOrder[i] != 0; i++) {
		index = pvar->settings.HostKeyOrder[i] - '0';
		if (index == KEY_ALGO_NONE) // disabled line
			break;

		if (key->type == get_ssh2_hostkey_type_from_algorithm(index))
			return 1;
	}

	return 0;
}

// Callback function
//
// argument:
//   key: known_hostsに登録されている鍵
//   _ctx: サーバから送られてきた鍵候補群
//
// return:
//   1: deprecated keyのため、呼び元でkey領域の解放禁止。
//   0: 呼び元でのkey領域の解放が必要。
static int hostkeys_find(Key *key, void *_ctx)
{
	struct hostkeys_update_ctx *ctx = (struct hostkeys_update_ctx *)_ctx;
	int ret = 0;
	size_t i;
	Key **tmp;

	// SSH1は対象外。
	if (key->type == KEY_RSA1)
		goto error;

	// すでに登録済みの鍵がないかを探す。
	for (i = 0; i < ctx->nkeys; i++) {
		if (HOSTS_compare_public_key(key, ctx->keys[i]) == 1) {
			ctx->keys_seen[i] = 1;
			goto error;
		}
	}

	// deprecatedな鍵は、古いものリストに入れておく。
	tmp = realloc(ctx->old_keys, (ctx->nold + 1)*sizeof(*ctx->old_keys));
	if (tmp != NULL) {
		ctx->old_keys = tmp;
		ctx->old_keys[ctx->nold++] = key;
	}

	ret = 1;

error:
	return (ret);
}

static void hosts_updatekey_dlg_set_fingerprint(PTInstVar pvar, HWND dlg, digest_algorithm dgst_alg)
{
	char *fp, *buf;
	size_t i;
	int buf_len;
	struct hostkeys_update_ctx *ctx;

	ctx = pvar->hostkey_ctx;

	if (ctx->nkeys > 0) {
		buf_len = 100 * ctx->nkeys;
		buf = calloc(100, ctx->nkeys);
		for (i = 0; i < ctx->nkeys; i++) {
			if (ctx->keys_seen[i])
				continue;
			switch (dgst_alg) {
			case SSH_DIGEST_MD5:
				fp = key_fingerprint(ctx->keys[i], SSH_FP_HEX, dgst_alg);
				break;
			case SSH_DIGEST_SHA256:
			default:
				fp = key_fingerprint(ctx->keys[i], SSH_FP_BASE64, SSH_DIGEST_SHA256);
				break;
			}
			strncat_s(buf, buf_len, get_ssh2_hostkey_type_name_from_key(ctx->keys[i]), _TRUNCATE);
			strncat_s(buf, buf_len, " ", _TRUNCATE);
			if (fp != NULL) {
				strncat_s(buf, buf_len, fp, _TRUNCATE);
				free(fp);
			}
			if (i < ctx->nkeys - 1) {
				strncat_s(buf, buf_len, "\r\n", _TRUNCATE);
			}
		}
		SetDlgItemTextA(dlg, IDC_ADDKEY_EDIT, buf);
		free(buf);
	}

	if (ctx->nold > 0) {
		buf_len = 100 * ctx->nold;
		buf = calloc(100, ctx->nold);
		SetDlgItemTextA(dlg, IDC_REMOVEKEY_EDIT, "");
		for (i = 0; i < ctx->nold; i++) {
			switch (dgst_alg) {
			case SSH_DIGEST_MD5:
				fp = key_fingerprint(ctx->old_keys[i], SSH_FP_HEX, dgst_alg);
				break;
			case SSH_DIGEST_SHA256:
			default:
				fp = key_fingerprint(ctx->old_keys[i], SSH_FP_BASE64, SSH_DIGEST_SHA256);
				break;
			}
			strncat_s(buf, buf_len, get_ssh2_hostkey_type_name_from_key(ctx->old_keys[i]), _TRUNCATE);
			strncat_s(buf, buf_len, " ", _TRUNCATE);
			if (fp != NULL) {
				strncat_s(buf, buf_len, fp, _TRUNCATE);
				free(fp);
			}
			if (i < ctx->nold - 1) {
				strncat_s(buf, buf_len, "\r\n", _TRUNCATE);
			}
		}
		SetDlgItemTextA(dlg, IDC_REMOVEKEY_EDIT, buf);
		free(buf);
	}
}

static INT_PTR CALLBACK hosts_updatekey_dlg_proc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
	static const DlgTextInfo text_info[] = {
		{ 0, "DLG_HOSTKEY_ROTATION_TITLE" },
		{ IDC_HOSTKEY_MESSAGE, "DLG_HOSTKEY_ROTATION_WARNING" },
		{ IDC_FP_HASH_ALG, "DLG_HOSTKEY_ROTATION_FP_HASH_ALGORITHM" },
		{ IDC_ADDKEY_TEXT, "DLG_HOSTKEY_ROTATION_ADD" },
		{ IDC_REMOVEKEY_TEXT, "DLG_HOSTKEY_ROTATION_REMOVE" },
		{ IDOK, "BTN_YES" },
		{ IDCANCEL, "BTN_NO" },
	};
	PTInstVar pvar;

	switch (msg) {
	case WM_INITDIALOG: {
		struct hostkeys_update_ctx *ctx;
		wchar_t *fmt;
		wchar_t *buf;
		wchar_t *hostW;

		pvar = (PTInstVar)lParam;
		SetWindowLongPtrW(dlg, DWLP_USER, lParam);
		ctx = pvar->hostkey_ctx;

		SetI18nDlgStrsW(dlg, "TTSSH", text_info, _countof(text_info),
		                pvar->ts->UILanguageFileW);

		hostW = ToWcharU8(pvar->ssh_state.hostname);
		hGetDlgItemTextW(dlg, IDC_HOSTKEY_MESSAGE, &fmt);
		aswprintf(&buf, fmt, hostW, ctx->nnew, ctx->nold);
		SetDlgItemTextW(dlg, IDC_HOSTKEY_MESSAGE, buf);
		free(buf);
		free(fmt);
		free(hostW);

		hGetDlgItemTextW(dlg, IDC_ADDKEY_TEXT, &fmt);
		aswprintf(&buf, fmt, ctx->nnew);
		SetDlgItemTextW(dlg, IDC_ADDKEY_TEXT, buf);
		free(buf);
		free(fmt);

		hGetDlgItemTextW(dlg, IDC_REMOVEKEY_TEXT, &fmt);
		aswprintf(&buf, fmt, ctx->nold);
		SetDlgItemTextW(dlg, IDC_REMOVEKEY_TEXT, buf);
		free(buf);
		free(fmt);

		CheckDlgButton(dlg, IDC_FP_HASH_ALG_SHA256, TRUE);
		hosts_updatekey_dlg_set_fingerprint(pvar, dlg, SSH_DIGEST_SHA256);

		CenterWindow(dlg, GetParent(dlg));
		return TRUE;			/* because we do not set the focus */
	}

	case WM_COMMAND:
		pvar = (PTInstVar)GetWindowLongPtrW(dlg, DWLP_USER);

		switch (LOWORD(wParam)) {
		case IDOK:
			TTEndDialog(dlg, 1);
			return TRUE;

		case IDCANCEL:			/* kill the connection */
			TTEndDialog(dlg, 0);
			return TRUE;

		case IDC_FP_HASH_ALG_MD5:
			hosts_updatekey_dlg_set_fingerprint(pvar, dlg, SSH_DIGEST_MD5);
			return TRUE;

		case IDC_FP_HASH_ALG_SHA256:
			hosts_updatekey_dlg_set_fingerprint(pvar, dlg, SSH_DIGEST_SHA256);
			return TRUE;

		default:
			return FALSE;
		}

	default:
		return FALSE;
	}
}

static void update_known_hosts(PTInstVar pvar, struct hostkeys_update_ctx *ctx)
{
	size_t i;

	// "/nosecuritywarning"が指定されている場合、更新は一切行わない。
	if (pvar->nocheck_known_hosts) {
		logputs(LOG_LEVEL_VERBOSE, "Hostkey was not updated because `/nosecuritywarning' option was specified.");
		goto error;
	}

	// known_hostsファイルの更新を行うため、ユーザに問い合わせを行う。
	if (pvar->settings.UpdateHostkeys == SSH_UPDATE_HOSTKEYS_ASK) {
		INT_PTR dlgresult;
		HWND cur_active = GetActiveWindow();

		pvar->hostkey_ctx = ctx;
		dlgresult = TTDialogBoxParam(hInst, MAKEINTRESOURCEW(IDD_SSHUPDATE_HOSTKEY),
			cur_active != NULL ? cur_active : pvar->NotificationWindow,
			hosts_updatekey_dlg_proc, (LPARAM)pvar);
		if (dlgresult != 1) {
			logputs(LOG_LEVEL_VERBOSE, "Hostkey was not updated because a user cancelled.");
			goto error;
		}
	}

	// 古いキーをすべて削除する。
	HOSTS_delete_all_hostkeys(pvar);

	// 新しいキーをすべて登録する。
	for (i = 0; i < ctx->nkeys; i++) {
		HOSTS_add_host_key(pvar, ctx->keys[i]);
	}
	logputs(LOG_LEVEL_VERBOSE, "Hostkey was successfully updated to known_hosts file.");

error:
	return;
}

static void client_global_hostkeys_private_confirm(PTInstVar pvar, int type, u_int32_t seq, void *_ctx)
{
	struct hostkeys_update_ctx *ctx = (struct hostkeys_update_ctx *)_ctx;
	char *data;
	int len;
	unsigned char *blob = NULL;
	int bloblen;
	buffer_t *b = NULL;
	buffer_t *bsig = NULL;
	char *cp, *sig;
	size_t i, ndone, siglen;
	int ret;

	data = pvar->ssh_state.payload;
	len = pvar->ssh_state.payloadlen - 1; // メッセージデータの長さ

	bsig = buffer_init();
	if (bsig == NULL)
		goto error;
	if (buffer_reserve(bsig, len, &cp) != 0) {
		logprintf(LOG_LEVEL_FATAL, "buffer_reserve() error");
		goto error;
	}
	memcpy(cp, data, len);

	if (ctx->nnew == 0) {
		logprintf(LOG_LEVEL_FATAL,
			"Hostkey can not be updated because ctx->nnew %d(program bug).", ctx->nnew);
		goto error;
	}
	if (type != SSH2_MSG_REQUEST_SUCCESS) {
		logprintf(LOG_LEVEL_ERROR,
			"Server failed to confirm ownership of private host keys(type %d)", type);
		goto error;
	}
	if (pvar->kex->session_id_len == 0) {
		logprintf(LOG_LEVEL_FATAL,
			"Hostkey can not be updated because pvar->session_id_len %d(program bug).",
			pvar->kex->session_id_len);
		goto error;
	}

	b = buffer_init();
	if (b == NULL)
		goto error;

	ndone = 0;
	for (i = 0; i < ctx->nkeys; i++) {
		if (ctx->keys_seen[i])
			continue;

		buffer_clear(b);
		if (buffer_put_cstring(b, "hostkeys-prove-00@openssh.com") != 0 ||
		    buffer_put_string(b, pvar->kex->session_id, pvar->kex->session_id_len) != 0) {
			logprintf(LOG_LEVEL_FATAL, "buffer put error");
			goto error;
		}
		if (key_to_blob(ctx->keys[i], (char **)&blob, &bloblen) != 0 ||
		    buffer_put_string(b, blob, bloblen) != 0) {
			logprintf(LOG_LEVEL_FATAL, "buffer put error");
			goto error;
		}
		free(blob);
		blob = NULL;

		if (buffer_get_string(bsig, &sig, &siglen) != 0) {
			logprintf(LOG_LEVEL_FATAL, "buffer put error");
			goto error;
		}
		// 手抜き。hostkey algorithm を使うのは RSA の時のみなので、
		// とりあえず KEY_ALGO_RSA を指定しておく。
		ret = key_verify(ctx->keys[i], sig, siglen,
		                 buffer_ptr(b), buffer_len(b), KEY_ALGO_RSA,
		                 pvar->settings.EnableRsaShortKeyServer);
		free(sig);
		sig = NULL;
		if (ret != 0) {
			logprintf(LOG_LEVEL_ERROR,
				"server gave bad signature for %s key %u",
				get_ssh2_hostkey_type_name_from_key(ctx->keys[i]), i);
			goto error;
		}
		ndone++;
	}

	if (ndone != ctx->nnew) {
		logprintf(LOG_LEVEL_FATAL,
			"Hostkey can not be updated because ndone != ctx->nnew (%u / %u)(program bug).",
			ndone, ctx->nnew);
		goto error;
	}

	update_known_hosts(pvar, ctx);

error:
	buffer_free(b);
	buffer_free(bsig);
	hostkeys_update_ctx_free(ctx);
}

//
// SSHサーバホスト鍵(known_hosts)の自動更新(OpenSSH 6.8 or later: host key rotation support)
//
// return 1: success
//        0: fail
//
int update_client_input_hostkeys(PTInstVar pvar, char *dataptr, int datalen)
{
	int success = 1;  // OpenSSH 6.8の実装では、常に成功で返すようになっているため、
	                  // それに合わせて Tera Term でも成功と返すことにする。
	size_t len;
	size_t i;
	char *cp, *fp;
	unsigned char *blob = NULL;
	int bloblen;
	buffer_t *b = NULL;
	struct hostkeys_update_ctx *ctx = NULL;
	Key *key = NULL, **tmp;
	unsigned char *outmsg;

	// Tera Termの設定で、当該機能のオンオフを制御できるようにする。
	if (pvar->settings.UpdateHostkeys == SSH_UPDATE_HOSTKEYS_NO) {
		logputs(LOG_LEVEL_VERBOSE, "Hostkey was not updated because ts.UpdateHostkeys is disabled.");
		return 1;
	}

	ctx = calloc(1, sizeof(struct hostkeys_update_ctx));
	if (ctx == NULL)
		goto error;

	b = buffer_init();
	if (b == NULL)
		goto error;

	if (buffer_reserve(b, datalen, &cp) != 0)
		goto error;
	memcpy(cp, dataptr, datalen);

	while (buffer_remain_len(b) > 0) {
		key_free(key);
		key = NULL;

		if (buffer_get_string(b, &blob, &len) != 0) {
			logprintf(LOG_LEVEL_FATAL, "buffer put error");
			goto error;
		}
		key = key_from_blob(blob, (int)len);
		if (key == NULL) {
			logprintf(LOG_LEVEL_ERROR, "Not found host key into blob %p (%d)", blob, (int)len);
			goto error;
		}
		free(blob);
		blob = NULL;

		fp = key_fingerprint(key, SSH_FP_HEX, SSH_DIGEST_MD5);
		logprintf(LOG_LEVEL_VERBOSE, "Received %s host key %s",
		          get_ssh2_hostkey_type_name_from_key(key), fp);
		free(fp);

		// 許可されたホストキーアルゴリズムかをチェックする。
		if (check_hostkey_algorithm(pvar, key) == 0) {
			logprintf(LOG_LEVEL_VERBOSE, "%s host key is not permitted by ts.HostKeyOrder",
			          get_ssh2_hostkey_type_name_from_key(key));
			continue;
		}

		// Skip certs: Tera Termでは証明書認証は未サポート。

		// 重複したキーを受信したらエラーとする。
		for (i = 0; i < ctx->nkeys; i++) {
			if (HOSTS_compare_public_key(key, ctx->keys[i]) == 1) {
				logprintf(LOG_LEVEL_ERROR, "Received duplicated %s host key",
				          get_ssh2_hostkey_type_name_from_key(key));
				goto error;
			}
		}

		// キーを登録する。
		tmp = realloc(ctx->keys, (ctx->nkeys + 1)*sizeof(*ctx->keys));
		if (tmp == NULL) {
			logprintf(LOG_LEVEL_FATAL, "Not memory: realloc ctx->keys %d",
				ctx->nkeys);
			goto error;
		}
		ctx->keys = tmp;
		ctx->keys[ctx->nkeys++] = key;
		key = NULL;
	}

	if (ctx->nkeys == 0) {
		logputs(LOG_LEVEL_VERBOSE, "No host rotation key");
		goto error;
	}

	if ((ctx->keys_seen = calloc(ctx->nkeys, sizeof(*ctx->keys_seen))) == NULL) {
		logprintf(LOG_LEVEL_FATAL, "Not memory: calloc ctx->keys %d",
			ctx->nkeys);
		goto error;
	}

	HOSTS_hostkey_foreach(pvar, hostkeys_find, ctx);

	// サーバが送ってきた鍵候補群から、いくつの鍵を新規追加するのかを数える。
	ctx->nnew = 0;
	for (i = 0; i < ctx->nkeys; i++) {
		if (!ctx->keys_seen[i])
			ctx->nnew++;
	}
	logprintf(LOG_LEVEL_VERBOSE, "%u keys from server: %u new, %u retained. %u to remove",
		ctx->nkeys, ctx->nnew, ctx->nkeys - ctx->nnew, ctx->nold);

	// 新規追加する鍵はゼロだが、deprecatedな鍵が存在する。
	if (ctx->nnew == 0 && ctx->nold != 0) {
		update_known_hosts(pvar, ctx);

	}
	else if (ctx->nnew != 0) { // 新規追加するべき鍵が存在する。
		buffer_clear(b);

		if (buffer_put_cstring(b, "hostkeys-prove-00@openssh.com") != 0 ||
		    buffer_put_char(b, 1) != 0) { /* bool: want reply */
			logprintf(LOG_LEVEL_FATAL, "buffer put error");
			goto error;
		}

		for (i = 0; i < ctx->nkeys; i++) {
			if (ctx->keys_seen[i])
				continue;
			if (key_to_blob(ctx->keys[i], (char **)&blob, &bloblen)  != 0 ||
			    buffer_put_string(b, blob, bloblen) != 0) {
				logprintf(LOG_LEVEL_FATAL, "buffer put error");
				goto error;
			}
			free(blob);
			blob = NULL;
		}

		len = buffer_len(b);
		outmsg = begin_send_packet(pvar, SSH2_MSG_GLOBAL_REQUEST, (int)len);
		memcpy(outmsg, buffer_ptr(b), len);
		finish_send_packet(pvar);

		// SSH2_MSG_GLOBAL_REQUESTのレスポンスに対応するハンドラを登録する。
		client_register_global_confirm(client_global_hostkeys_private_confirm, ctx);
		ctx = NULL;   // callbackで解放するので、ここではNULLでつぶしておく。
	}

	success = 1;

error:
	buffer_free(b);
	hostkeys_update_ctx_free(ctx);
	free(blob);

	return (success);
}
