/*
 * Copyright (c) 1998-2001, Robert O'Callahan
 * (C) 2004- TeraTerm Project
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

#include "ttxssh.h"
#include "util.h"
#include "resource.h"
#include "libputty.h"
#include "key.h"
#include "ttcommon.h"
#include "ssherr.h"
#include "codeconv.h"
#include "ttxssh-version.h"

#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/dh.h>
#include <openssl/engine.h>
#include <openssl/rsa.h>
#include <openssl/dsa.h>
#include <openssl/md5.h>

#include <string.h>
#if !defined(_CRTDBG_MAP_ALLOC)
#define _CRTDBG_MAP_ALLOC
#endif
#include <stdlib.h>
#include <crtdbg.h>
#include <process.h>
#include <commctrl.h>
#include <sys/utime.h>
#include <assert.h>

#include <io.h>
#ifdef _DEBUG	// KEX logging
#include <fcntl.h>
#endif


#include "ssh.h"
#include "crypt.h"
#include "fwd.h"
#include "sftp.h"
#include "kex.h"
#include "dlglib.h"
#include "win32helper.h"
#include "ttlib_types.h"
#include "makeoutputstring.h"
#include "win32helper_u8.h"
#include "ttlib.h"

#ifndef MAX
# define MAX(a,b) (((a)>(b))?(a):(b))
# define MIN(a,b) (((a)<(b))?(a):(b))
#endif

// SSH2 macro
#ifdef _DEBUG
#define SSH2_DEBUG
#endif

//#define DONT_WANTCONFIRM 1  // (2005.3.28 yutaka)
#undef DONT_WANTCONFIRM // (2008.11.25 maya)

//
// SSH2 data structure
//

//
// msg が NULL では無い事の保証。NULL の場合は "(null)" を返す。
//
#define NonNull(msg) ((msg)?(msg):"(null)")

typedef enum {
	GetPayloadError = 0, // grab_payload() に失敗
	GetPayloadOK = 1,
	GetPayloadTruncate = 2,
	GetPayloadAllocError = 3 // malloc() に失敗 ... get_string_from_payload(), get_stringb_from_payload() のみ
} PayloadStat;

static struct global_confirm global_confirms;

static Channel_t *channels = NULL;  // チャネル構造体の配列
static int channel_max_num = 0;     // channelsの要素数
static int channel_used_num = 0;    // 使用チャネル数

static char ssh_ttymodes[] = "\x01\x03\x02\x1c\x03\x08\x04\x15\x05\x04";

static CRITICAL_SECTION g_ssh_scp_lock;			/* SCP受信用ロック */
static CRITICAL_SECTION g_ssh_scp_thread_lock;	/* SCPスレッド待ち合わせ用ロック */

static int g_scp_sending;  /* SCP送信中か? */

static void try_send_credentials(PTInstVar pvar);
static void prep_compression(PTInstVar pvar);

// 関数プロトタイプ宣言
void SSH2_send_kexinit(PTInstVar pvar);
static BOOL handle_SSH2_kexinit(PTInstVar pvar);
static void SSH2_dh_kex_init(PTInstVar pvar);
static void SSH2_dh_gex_kex_init(PTInstVar pvar);
static void SSH2_ecdh_kex_init(PTInstVar pvar);
static void SSH2_curve25519_kex_init(PTInstVar pvar);
static void SSH2_kem_sntrup761x25519_kex_init(PTInstVar pvar);
static void SSH2_kem_mlkem768x25519_kex_init(PTInstVar pvar);
static BOOL handle_SSH2_dh_common_reply(PTInstVar pvar);
static BOOL handle_SSH2_dh_gex_reply(PTInstVar pvar);
static BOOL handle_SSH2_newkeys(PTInstVar pvar);
static BOOL handle_SSH2_service_accept(PTInstVar pvar);
static BOOL handle_SSH2_ext_info(PTInstVar pvar);
static BOOL handle_SSH2_userauth_success(PTInstVar pvar);
static BOOL handle_SSH2_userauth_failure(PTInstVar pvar);
static BOOL handle_SSH2_userauth_banner(PTInstVar pvar);
static BOOL handle_SSH2_open_confirm(PTInstVar pvar);
static BOOL handle_SSH2_open_failure(PTInstVar pvar);
static BOOL handle_SSH2_client_global_request(PTInstVar pvar);
static BOOL handle_SSH2_request_success(PTInstVar pvar);
static BOOL handle_SSH2_request_failure(PTInstVar pvar);
static BOOL handle_SSH2_channel_success(PTInstVar pvar);
static BOOL handle_SSH2_channel_failure(PTInstVar pvar);
static BOOL handle_SSH2_channel_data(PTInstVar pvar);
static BOOL handle_SSH2_channel_extended_data(PTInstVar pvar);
static BOOL handle_SSH2_channel_eof(PTInstVar pvar);
static BOOL handle_SSH2_channel_close(PTInstVar pvar);
static BOOL handle_SSH2_channel_open(PTInstVar pvar);
static BOOL handle_SSH2_window_adjust(PTInstVar pvar);
static BOOL handle_SSH2_channel_request(PTInstVar pvar);
void SSH2_dispatch_init(PTInstVar pvar, int stage);
int SSH2_dispatch_enabled_check(unsigned char message);
void SSH2_dispatch_add_message(unsigned char message);
void SSH2_dispatch_add_range_message(unsigned char begin, unsigned char end);
static void start_ssh_heartbeat_thread(PTInstVar pvar);
void ssh2_channel_send_close(PTInstVar pvar, Channel_t *c);
static BOOL SSH_agent_response(PTInstVar pvar, Channel_t *c, int local_channel_num, unsigned char *data, unsigned int buflen);
static void ssh2_scp_get_packetlist(PTInstVar pvar, Channel_t *c, unsigned char **buf, unsigned int *buflen);
static void ssh2_scp_free_packetlist(PTInstVar pvar, Channel_t *c);
static void get_window_pixel_size(PTInstVar pvar, int *x, int *y);
static void do_SSH2_dispatch_setup_for_transfer(PTInstVar pvar);
static void ssh2_prep_userauth(PTInstVar pvar);
static void ssh2_send_newkeys(PTInstVar pvar);

// マクロ
#define remained_payload(pvar) ((pvar)->ssh_state.payload + payload_current_offset(pvar))
#define remained_payloadlen(pvar) \
	(((pvar)->ssh_state.payloadlen > (pvar)->ssh_state.payload_grabbed) \
	 ? ((pvar)->ssh_state.payloadlen - (pvar)->ssh_state.payload_grabbed) \
	 : 0)
#define payload_current_offset(pvar) \
	(((pvar)->ssh_state.payload_grabbed > 0)       \
	 ? ((pvar)->ssh_state.payload_grabbed - 1) \
	 : 0)

//
// Global request confirm
//
static void client_init_global_confirm(void)
{
	memset(&global_confirms, 0, sizeof(global_confirms));
	global_confirms.ref_count = 0;
}

void client_register_global_confirm(global_confirm_cb *cb, void *ctx)
{
	struct global_confirm *gc = &global_confirms;

	if (gc->ref_count == 0) {
		gc->cb = cb;
		gc->ctx = ctx;
		gc->ref_count = 1;
	}
}

static int client_global_request_reply(PTInstVar pvar, int type, unsigned int seq, void *ctxt)
{
	struct global_confirm *gc = &global_confirms;

	if (gc->ref_count >= 1) {
		if (gc->cb)
			gc->cb(pvar, type, seq, gc->ctx);
		gc->ref_count = 0;
	}

	return 0;
}

//
// channel function
//
static Channel_t *ssh2_channel_new(PTInstVar pvar, unsigned int window, unsigned int maxpack,
                                   enum channel_type type, int local_num)
{
	int i, found;
	Channel_t *c;
	logprintf(LOG_LEVEL_VERBOSE, "%s: local_num %d", __FUNCTION__, local_num);

	if (pvar->settings.MaxChannel != 0 && channel_used_num + 1 > pvar->settings.MaxChannel) {
		logprintf(LOG_LEVEL_VERBOSE, "%s: channel_used_num %d: upper limit exceeded", __FUNCTION__, channel_used_num);
		return (NULL);
	}

	found = -1;
	for (i = 0 ; i < channel_max_num ; i++) {
		if (channels[i].used == 0) { // free channel
			found = i;
			break;
		}
	}
	if (found == -1) { // no free channels
		Channel_t *p = realloc(channels, sizeof(Channel_t) * (channel_max_num + CHANNEL_ADD_NUM));
		if (p == NULL) {
			return (NULL);
		}
		channels = p;
		found = i;
		channel_max_num += CHANNEL_ADD_NUM;
		memset(&channels[i], 0, sizeof(Channel_t) * CHANNEL_ADD_NUM);
		logprintf(LOG_LEVEL_VERBOSE, "%s: new channel_max_num %d", __FUNCTION__, channel_max_num);
	}

	// setup
	c = &channels[found];
	memset(c, 0, sizeof(Channel_t));
	channel_used_num++;
	c->used = 1;
	c->self_id = i;
	c->remote_id = SSH_CHANNEL_INVALID;
	c->local_window = window;
	c->local_window_max = window;
	c->local_consumed = 0;
	c->local_maxpacket = maxpack;
	c->remote_window = 0;
	c->remote_maxpacket = 0;
	c->type = type;
	c->local_num = local_num;  // alloc_channel()の返値を保存しておく
	c->bufchain = NULL;
	c->bufchain_amount = 0;
	c->bufchain_recv_suspended = FALSE;
	if (type == TYPE_SCP) {
		c->scp.state = SCP_INIT;
		c->scp.progress_window = NULL;
		c->scp.thread = INVALID_HANDLE_VALUE;
		c->scp.localfp = NULL;
		c->scp.filemtime = 0;
		c->scp.fileatime = 0;
		c->scp.pktlist_cursize = 0;
		c->scp.ScpStartThreadEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
		c->scp.ScpSendThreadEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
		c->scp.ScpReceiveThreadEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
		c->scp.sendsize = SIZE_MAX;
	}
	if (type == TYPE_AGENT) {
		c->agent_msg = buffer_init();
		c->agent_request_len = 0;
	}
	c->state = 0;

	return (c);
}

// remote_windowの空きがない場合に、送れなかったバッファをリスト（入力順）へつないでおく。
// ここで確保したメモリは ssh2_channel_retry_send_bufchain() で解放する。
static void ssh2_channel_add_bufchain(PTInstVar pvar, Channel_t *c, unsigned char *buf, unsigned int buflen)
{
	bufchain_t *p, *old;

	// allocate new buffer
	p = malloc(sizeof(bufchain_t));
	if (p == NULL)
		return;
	p->msg = buffer_init();
	if (p == NULL) {
		free(p);
		return;
	}
	if (buffer_put(p->msg, buf, buflen) != 0)
		return;
	p->next = NULL;

	if (c->bufchain == NULL) {
		c->bufchain = p;
	} else {
		old = c->bufchain;
		while (old->next)
			old = old->next;
		old->next = p;
	}

	// バッファサイズの合計を更新する(記録用)
	c->bufchain_amount += buflen;

	// remote_windowの空きがないので、local connectionからのパケット受信の
	// 停止指示を出す。すぐに通知が止まるわけではない。
	FWD_suspend_resume_local_connection(pvar, c, FALSE);
}

// remote_windowの空きができたら、リストに残っているデータを順番に送る。
// 送信ができたらメモリを解放する。
static void ssh2_channel_retry_send_bufchain(PTInstVar pvar, Channel_t *c)
{
	bufchain_t *ch;
	unsigned int size;
	bufchain_t* ch_origin = c->bufchain;

	while (c->bufchain) {
		// 先頭から先に送る
		ch = c->bufchain;
		size = buffer_len(ch->msg);
		if (size >= c->remote_window)
			break;

		if (c->local_num == -1) { // shell or SCP
			SSH2_send_channel_data(pvar, c, buffer_ptr(ch->msg), size, TRUE);
		} else { // port-forwarding
			SSH_channel_send(pvar, c->local_num, -1, buffer_ptr(ch->msg), size, TRUE);
		}

		c->bufchain = ch->next;

		buffer_free(ch->msg);
		free(ch);

		// バッファサイズの合計を更新する(記録用)
		c->bufchain_amount -= size;
	}

	// 元々あったリストが空になったら、
	// local connectionからのパケット通知を再開する。
	if (ch_origin && c->bufchain == NULL) {
		FWD_suspend_resume_local_connection(pvar, c, TRUE);
	}
}

// channel close時にチャネル構造体をリストへ返却する
// (2007.4.26 yutaka)

#define WM_REQUEST_CLOSE (WM_USER + 3)

static void ssh2_channel_delete(Channel_t *c)
{
	bufchain_t *ch, *ptr;
	enum scp_state prev_state;

	ch = c->bufchain;
	while (ch) {
		if (ch->msg)
			buffer_free(ch->msg);
		ptr = ch;
		ch = ch->next;
		free(ptr);
	}

	if (c->type == TYPE_SCP) {
		// SCP処理の最後の状態を保存する。
		prev_state = c->scp.state;
		c->scp.state = SCP_CLOSING;

		if (c->scp.progress_window != NULL) {
			SendMessage(c->scp.progress_window, WM_REQUEST_CLOSE, 0, 0);
		}
		if (c->scp.thread != INVALID_HANDLE_VALUE) {
			WaitForSingleObject(c->scp.thread, INFINITE);
			CloseHandle(c->scp.thread);
			c->scp.thread = INVALID_HANDLE_VALUE;
		}
		if (c->scp.ScpStartThreadEvent != NULL &&
			c->scp.ScpStartThreadEvent != INVALID_HANDLE_VALUE) {
			CloseHandle(c->scp.ScpStartThreadEvent);
			c->scp.ScpStartThreadEvent = NULL;
		}
		if (c->scp.ScpSendThreadEvent != NULL &&
			c->scp.ScpSendThreadEvent != INVALID_HANDLE_VALUE) {
			CloseHandle(c->scp.ScpSendThreadEvent);
			c->scp.ScpSendThreadEvent = NULL;
		}
		if (c->scp.ScpReceiveThreadEvent != NULL &&
			c->scp.ScpReceiveThreadEvent != INVALID_HANDLE_VALUE) {
			CloseHandle(c->scp.ScpReceiveThreadEvent);
			c->scp.ScpReceiveThreadEvent = NULL;
		}

		if (c->scp.localfp != NULL) {
			fclose(c->scp.localfp);
			if (c->scp.dir == FROMREMOTE) {
				if (c->scp.fileatime > 0 && c->scp.filemtime > 0) {
					struct _utimbuf filetime;
					filetime.actime = c->scp.fileatime;
					filetime.modtime = c->scp.filemtime;
					_utime(c->scp.localfilefull, &filetime);
				}

				// SCP受信が成功していなければ、ローカルに作ったファイルの残骸を削除する。
				// (2017.2.12 yutaka)
				if (prev_state != SCP_CLOSING)
					remove(c->scp.localfilefull);
			}
		}

		// SCP受信の場合のみ、SCP用リストの開放を行う。
		// Windows9xで落ちる問題を修正した。
		if (c->scp.dir == FROMREMOTE) {
			PTInstVar pvar = c->scp.pvar;
			ssh2_scp_free_packetlist(pvar, c);
		}

		g_scp_sending = FALSE;
	}
	if (c->type == TYPE_AGENT) {
		buffer_free(c->agent_msg);
	}

	memset(c, 0, sizeof(Channel_t));
	c->used = 0;
	channel_used_num--;
}

// connection close時に呼ばれる
void ssh2_channel_free(void)
{
	int i;
	Channel_t *c;

	for (i = 0 ; i < channel_max_num ; i++) {
		c = &channels[i];
		ssh2_channel_delete(c);
	}
}

static Channel_t *ssh2_channel_lookup(int id)
{
	Channel_t *c;

	if (id < 0 || id >= channel_max_num) {
		logprintf(LOG_LEVEL_VERBOSE, "%s: invalid channel id. (%d)", __FUNCTION__, id);
		return (NULL);
	}
	c = &channels[id];
	if (c->used == 0) { // already freed
		logprintf(LOG_LEVEL_VERBOSE, "%s: channel was already freed. id:%d", __FUNCTION__, id);
		return (NULL);
	}
	return (c);
}

// SSH1で管理しているchannel構造体から、SSH2向けのChannel_tへ変換する。
// TODO: 将来的にはチャネル構造体は1つに統合する。
// (2005.6.12 yutaka)
Channel_t *ssh2_local_channel_lookup(int local_num)
{
	int i;
	Channel_t *c;

	for (i = 0 ; i < channel_max_num ; i++) {
		c = &channels[i];
		if (c->type != TYPE_PORTFWD)
			continue;
		if (c->local_num == local_num)
			return (c);
	}
	return (NULL);
}

//
// SCP thread mutex
//
void ssh_scp_thread_lock_initialize(void)
{
	InitializeCriticalSection(&g_ssh_scp_lock);
	InitializeCriticalSection(&g_ssh_scp_thread_lock);
}

void ssh_scp_thread_lock_finalize(void)
{
	DeleteCriticalSection(&g_ssh_scp_lock);
	DeleteCriticalSection(&g_ssh_scp_thread_lock);
}

//
// SSH heartbeat mutex
//
// TTSSHは thread-safe ではないため、マルチスレッドからのパケット送信はできない。
// シングルスレッドではコンテキストスイッチが発生することはないため、
// ロックを取る必要もないため、削除する。(2007.12.26 yutaka)
//
static CRITICAL_SECTION g_ssh_heartbeat_lock;   /* 送受信用ロック */

void ssh_heartbeat_lock_initialize(void)
{
	//InitializeCriticalSection(&g_ssh_heartbeat_lock);
}

void ssh_heartbeat_lock_finalize(void)
{
	//DeleteCriticalSection(&g_ssh_heartbeat_lock);
}

void ssh_heartbeat_lock(void)
{
	//EnterCriticalSection(&g_ssh_heartbeat_lock);
}

void ssh_heartbeat_unlock(void)
{
	//LeaveCriticalSection(&g_ssh_heartbeat_lock);
}

//
// SSH memory dump (for debug)
//
// (2005.3.7 yutaka)
//
#define MEMTAG_MAX 300
#define LOGDUMP L"ssh2connect.log"
#define LOG_PACKET_DUMP L"ssh2packet.log"
#define SENDTOME L"Please send '" LOGDUMP L"' file to Tera Term developer team."

typedef struct memtag {
	char *name;
	char *desc;
	time_t time;
	int len;
	char *data;
} memtag_t;

static memtag_t memtags[MEMTAG_MAX];
static int memtag_count = 0;
static int memtag_use = 0;

/* ダンプラインをフォーマット表示する */
static void displine_memdump(FILE *fp, int addr, int *bytes, int byte_cnt)
{
	int i, c;

	/* 先頭のアドレス表示 */
	fprintf(fp, "%08X : ", addr);

	/* バイナリ表示（4バイトごとに空白を挿入）*/
	for (i = 0 ; i < byte_cnt ; i++) {
		if (i > 0 && i % 4 == 0)
			fprintf(fp, " ");

		fprintf(fp, "%02X", bytes[i]);
	}

	/* ASCII表示部分までの空白を補う */
	fprintf(fp, "   %*s%*s", (16-byte_cnt)*2+1, " ", (16-byte_cnt+3)/4, " ");

	/* ASCII表示 */
	for (i = 0 ; i < byte_cnt ; i++) {
		c = bytes[i];
		if (isprint(c)) {
			fprintf(fp, "%c", c);
		} else {
			fprintf(fp, ".");
		}
	}

	fprintf(fp, "\n");
}


/* ダンプルーチン */
static void dump_memdump(FILE *fp, char *data, int len)
{
	int c, addr;
	int bytes[16], *ptr;
	int byte_cnt;
	int i;

	addr = 0;
	byte_cnt = 0;
	ptr = bytes;
	for (i = 0 ; i < len ; i++) {
		c = data[i];
		*ptr++ = c & 0xff;
		byte_cnt++;

		if (byte_cnt == 16) {
			displine_memdump(fp, addr, bytes, byte_cnt);

			addr += 16;
			byte_cnt = 0;
			ptr = bytes;
		}
	}

	if (byte_cnt > 0) {
		displine_memdump(fp, addr, bytes, byte_cnt);
	}
}

void init_memdump(void)
{
	int i;

	if (memtag_use > 0)
		return;

	for (i = 0 ; i < MEMTAG_MAX ; i++) {
		memtags[i].name = NULL;
		memtags[i].desc = NULL;
		memtags[i].data = NULL;
		memtags[i].len = 0;
	}
	memtag_use++;
}

void finish_memdump(void)
{
	int i;

	// initializeされてないときは何もせずに戻る。(2005.4.3 yutaka)
	if (memtag_use <= 0)
		return;
	memtag_use--;

	for (i = 0 ; i < MEMTAG_MAX ; i++) {
		free(memtags[i].name);
		free(memtags[i].desc);
		free(memtags[i].data);
		memtags[i].len = 0;
	}
	memtag_count = 0;
}

void save_memdump(wchar_t *filename)
{
	FILE *fp;
	int i;
	time_t t;
	struct tm *tm;
	wchar_t *dumpfile = NULL;

	dumpfile = get_log_dir_relative_nameW(filename);
	_wfopen_s(&fp, dumpfile, L"w");
	free(dumpfile);
	if (fp == NULL)
		return;

	t = time(NULL);
	tm = localtime(&t);

	fprintf(fp, "<<< Tera Term SSH2 log dump >>>\n");
	fprintf(fp, "saved time: %04d/%02d/%02d %02d:%02d:%02d\n",
	        tm->tm_year + 1900,
	        tm->tm_mon + 1,
	        tm->tm_mday,
	        tm->tm_hour,
	        tm->tm_min,
	        tm->tm_sec);
	fprintf(fp, "\n");

	for (i = 0 ; i < memtag_count ; i++) {
		fprintf(fp, "============================================\n");
		fprintf(fp, "name: %s\n", memtags[i].name);
		fprintf(fp, "--------------------------------------------\n");
		fprintf(fp, "description: %s\n", memtags[i].desc);
		fprintf(fp, "--------------------------------------------\n");
		fprintf(fp, "time: %s", ctime(&memtags[i].time));
		fprintf(fp, "============================================\n");
		dump_memdump(fp, memtags[i].data, memtags[i].len);
		fprintf(fp, "\n\n\n");
	}

	fprintf(fp, "[EOF]\n");

	fclose(fp);
}

void push_memdump(char *name, char *desc, char *data, int len)
{
	memtag_t *ptr;
	char *dp;

	dp = malloc(len);
	if (dp == NULL)
		return;
	memcpy(dp, data, len);

	if (memtag_count >= MEMTAG_MAX)
		return;

	ptr = &memtags[memtag_count];
	memtag_count++;
	ptr->name = _strdup(name);
	ptr->desc = _strdup(desc);
	ptr->time = time(NULL);
	ptr->data = dp;
	ptr->len = len;
}

void push_bignum_memdump(char *name, char *desc, BIGNUM *bignum)
{
	int len;
	char *buf;

	len = BN_num_bytes(bignum);
	buf = malloc(len); // allocate
	if (buf == NULL)
		return;
	BN_bn2bin(bignum, buf);
	push_memdump(name, desc, buf, len); // at push_bignum_memdump()
	free(buf); // free
}

void log_kex_key(PTInstVar pvar, const BIGNUM *secret, const u_char *p, size_t p_len)
{
#ifdef _DEBUG	// KEX logging
	int fd, i;
	unsigned char buff[4], *cookie;
	char *hexstr = NULL;
	wchar_t *fname;

	if (pvar->settings.KexKeyLogging && pvar->settings.KexKeyLogFile[0] != 0) {
		if (secret != NULL) {
			hexstr = BN_bn2hex(secret);
			if (hexstr == NULL) {
				return;
			}
		}
		else if (p != NULL) {
			size_t i;
			hexstr = calloc(sizeof(char), p_len*2 + 1);
			if (hexstr == NULL) {
				return;
			}

			// hexify
			for (i = 0; i < p_len; i++) {
				_snprintf_s(hexstr + i*2, p_len*2 - i*2 + 1, _TRUNCATE,
				            "%02X", p[i]);
			}
		}
		else {
			return;
		}

		fname = get_log_dir_relative_nameW(pvar->settings.KexKeyLogFile);
		if (fname == NULL) {
			goto out;
		}

		fd = _wopen(fname,
			_O_RDWR | _O_APPEND | _O_CREAT | _O_TEXT,
			_S_IREAD | _S_IWRITE);
		if (fd >= 0) {
			cookie = pvar->crypt_state.client_cookie;
			for (i=0; i<16; i++) {
				_snprintf_s(buff, sizeof(buff), _TRUNCATE, "%02x", cookie[i]);
				_write(fd, buff, 2);
			}
			_write(fd, " ", 1);
			_write(fd, hexstr, strlen(hexstr));
			_write(fd, "\n", 1);
			_close(fd);
		}
		free(fname);
	}

out:
	if (secret != NULL) {
		OPENSSL_free(hexstr);
	}
	if (p != NULL && hexstr != NULL) {
		free(hexstr);
	}
#endif
}

static unsigned int get_predecryption_amount(PTInstVar pvar)
{
	static int small_block_decryption_sizes[] = { 5, 5, 6, 6, 8 };

	if (SSHv1(pvar)) {
		return 0;
	} else {
		unsigned int block_size = CRYPT_get_decryption_block_size(pvar);

		if (block_size < 5) {
			return small_block_decryption_sizes[block_size];
		} else {
			return block_size;
		}
	}
}

/* Get up to 'limit' bytes into the payload buffer.
   'limit' is counted from the start of the payload data.
   Returns TRUE on success, FALSE if there is an error.
   The amount of data in the payload buffer is stored in *len,
   We can return more than limit in some cases. */
static BOOL buffer_packet_data(PTInstVar pvar, unsigned int limit, unsigned int *len)
{
	if (SSHv2(pvar) ||
	    !pvar->ssh_state.decompressing) {
		*len = pvar->ssh_state.payloadlen;
		return TRUE;
	} else { // SSH1 decompressing
		unsigned int cur_decompressed_bytes =
			pvar->ssh_state.decompress_stream.next_out - pvar->ssh_state.postdecompress_inbuf;

		while (limit > cur_decompressed_bytes) {
			int result;

			pvar->ssh_state.payload = pvar->ssh_state.postdecompress_inbuf + 1;
			if (pvar->ssh_state.postdecompress_inbuflen == cur_decompressed_bytes) {
				buf_ensure_size(&pvar->ssh_state.postdecompress_inbuf,
				                &pvar->ssh_state.postdecompress_inbuflen,
				                min(limit, cur_decompressed_bytes * 2));
			}

			pvar->ssh_state.decompress_stream.next_out =
				pvar->ssh_state.postdecompress_inbuf + cur_decompressed_bytes;
			pvar->ssh_state.decompress_stream.avail_out =
				min(limit, pvar->ssh_state.postdecompress_inbuflen) - cur_decompressed_bytes;

			result = inflate(&pvar->ssh_state.decompress_stream, Z_SYNC_FLUSH);
			cur_decompressed_bytes =
				pvar->ssh_state.decompress_stream.next_out - pvar->ssh_state.postdecompress_inbuf;

			switch (result) {
			case Z_OK:
				break;
			case Z_BUF_ERROR:
				pvar->ssh_state.payloadlen = cur_decompressed_bytes;
				*len = cur_decompressed_bytes;
				return TRUE;
			default:
				UTIL_get_lang_msg("MSG_SSH_INVALID_COMPDATA_ERROR", pvar,
				                  "Invalid compressed data in received packet");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
				return FALSE;
			}
		}

		*len = cur_decompressed_bytes;
		return TRUE;
	}
}

/* For use by the protocol processing code.
   Gets N bytes of uncompressed payload. Returns FALSE if data not available
   and a fatal error has been signaled.
   The data is available in the payload buffer. This buffer address
   can change during a call to grab_payload, so take care!
   The payload pointer is set to point to the first byte of the actual data
   (after the packet type byte).
*/
static BOOL grab_payload(PTInstVar pvar, unsigned int num_bytes)
{
	unsigned int in_buffer = 0;

	/* 進める長さや累積長さが PACKET_MAX_SIZE を超える場合はエラー */
	if (num_bytes > PACKET_MAX_SIZE ||
	    num_bytes > PACKET_MAX_SIZE - pvar->ssh_state.payload_grabbed) {
		char buf[128];
		UTIL_get_lang_msg("MSG_SSH_INVALID_PKT_SIZE_ERROR", pvar,
		                  "Received invalid packet size (%u) @ grab_payload()");
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg, num_bytes);
		notify_fatal_error(pvar, buf, TRUE);
		return FALSE;
	}

	/* SSH1で圧縮が有効なら、最大 4MB を解凍する */
	if (!buffer_packet_data(pvar, PACKET_MAX_SIZE, &in_buffer)) {
		return FALSE;
	}

	/* 実際にデータが来ていない場合はエラー */
	if (pvar->ssh_state.payload_grabbed + num_bytes > in_buffer) {
		char buf[128];
		UTIL_get_lang_msg("MSG_SSH_TRUNCATED_PKT_ERROR", pvar,
		                  "Received truncated packet (%u > %u) @ grab_payload()");
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg,
		            pvar->ssh_state.payload_grabbed + num_bytes, in_buffer);
		notify_fatal_error(pvar, buf, TRUE);
		return FALSE;
	}

	pvar->ssh_state.payload_grabbed += num_bytes;
	return TRUE;
}

static BOOL grab_payload_limited(PTInstVar pvar, unsigned int num_bytes)
{
	unsigned int in_buffer = 0;

	/* 進める長さや累積長さが PACKET_MAX_SIZE を超える場合はエラー */
	if (num_bytes > PACKET_MAX_SIZE ||
	    num_bytes > PACKET_MAX_SIZE - pvar->ssh_state.payload_grabbed) {
		char buf[128];
		UTIL_get_lang_msg("MSG_SSH_INVALID_PKT_SIZE_LIM_ERROR", pvar,
		                  "Received invalid packet size (%u) @ grab_payload_limited()");
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg, num_bytes);
		notify_fatal_error(pvar, buf, TRUE);
		return FALSE;
	}

	/* SSH1で圧縮が有効なら、num_bytes バイトを解凍する */
	if (!buffer_packet_data(pvar, pvar->ssh_state.payload_grabbed + num_bytes, &in_buffer)) {
		return FALSE;
	}

	/* 実際にデータが来ていない場合はエラー */
	if (pvar->ssh_state.payload_grabbed + num_bytes > in_buffer) {
		char buf[128];
		UTIL_get_lang_msg("MSG_SSH_TRUNCATED_PKT_LIM_ERROR", pvar,
		                  "Received truncated packet (%u > %u) @ grab_payload_limited()");
		_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg,
		            pvar->ssh_state.payload_grabbed + num_bytes, in_buffer);
		notify_fatal_error(pvar, buf, TRUE);
		return FALSE;
	}

	pvar->ssh_state.payload_grabbed += num_bytes;
	return TRUE;
}

static PayloadStat get_byte_from_payload(PTInstVar pvar, unsigned char *val)
{
	unsigned char *data;

	data = remained_payload(pvar);
	if (!grab_payload(pvar, 1)) {
		return GetPayloadError;
	}

	*val = *data;
	return GetPayloadOK;
}

// BOOL にしてもいいが、boolean を int で保持しているところがあるため int で受け取る
static PayloadStat get_boolean_from_payload(PTInstVar pvar, int* val)
{
	unsigned char data;

	PayloadStat ret = get_byte_from_payload(pvar, &data);
	if (ret != GetPayloadOK) {
		return ret;
	}

	if (data == 0) { // The value 0 represents FALSE,
		*val = 0;
	}
	else { // and the value 1 represents TRUE. All non-zero values MUST be interpreted as TRUE
		*val = 1;
	}
	return GetPayloadOK;
}

static PayloadStat get_bytearray_from_payload(PTInstVar pvar, unsigned char *buff, unsigned int len)
{
	unsigned char *data;

	data = remained_payload(pvar);
	if (!grab_payload(pvar, len)) {
		return GetPayloadError;
	}

	memcpy_s(buff, len, data, len);
	return GetPayloadOK;
}

static PayloadStat get_uint32_from_payload(PTInstVar pvar, unsigned int *val)
{
	unsigned char *data;

	data = remained_payload(pvar);
	if (!grab_payload(pvar, 4)) {
		return  GetPayloadError;
	}

	*val = get_uint32(data);
	return GetPayloadOK;
}

// NOTE: You should free the return pointer if it's unused.
static PayloadStat get_string_from_payload(
	PTInstVar pvar, unsigned char **buff, unsigned int *len, BOOL null_terminate)
{
	unsigned int size;
	unsigned char *data;
	unsigned int alloc_size;

	if (!get_uint32_from_payload(pvar, &size)) {
		*buff = NULL;
		*len = 0;
		return GetPayloadError;
	}

	data = remained_payload(pvar);
	if (!grab_payload(pvar, size)) {
		*buff = NULL;
		*len = 0;
		return GetPayloadError;
	}

	*len = size;
	alloc_size = size + (null_terminate ? 1 : 0);
	*buff = (unsigned char *)malloc(alloc_size);
	if (*buff == NULL) {
		*len = 0;
		return GetPayloadAllocError;
	}
	if (size > 0) {
		memcpy_s(*buff, alloc_size, data, size);
	}
	if (null_terminate) {
		(*buff)[size] = 0;
	}
	return GetPayloadOK;
}
#define get_namelist_from_payload(pvar, buff, size) get_string_from_payload(pvar, buff, size, TRUE)

static PayloadStat get_stringb_from_payload(PTInstVar pvar, buffer_t **buff)
{
	unsigned int size;
	unsigned char *data;

	if (!get_uint32_from_payload(pvar, &size)) {
		return GetPayloadError;
	}

	data = remained_payload(pvar);
	if (!grab_payload(pvar, size)) {
		return GetPayloadError;
	}

	buffer_free(*buff);
	*buff = buffer_init();
	if (*buff == NULL) {
		return GetPayloadAllocError;
	}
	if (buffer_put(*buff, data, size) != 0) {
		return GetPayloadAllocError;
	}

	return GetPayloadOK;
}

static PayloadStat get_mpint_from_payload(PTInstVar pvar, BIGNUM *bn)
{
	unsigned int len;
	unsigned char *data;

	if (!get_uint32_from_payload(pvar, &len)) {
		return GetPayloadError;
	}

	data = remained_payload(pvar);
	if (!grab_payload(pvar, len)) {
		return GetPayloadError;
	}

	BN_bin2bn(data, len, bn);

	return GetPayloadOK;
}

#define do_crc(buf, len) (~(uint32)crc32(0xFFFFFFFF, (buf), (len)))

/*
 * Decrypt the payload, checksum it, eat the padding, get the packet type and return it.
 * 'data' points to the start of the packet --- its length field.
 * 'len' is the length of the * payload + padding (+ length of CRC for SSHv1).
 * 'padding' is the length of the padding alone.
 */
static int prep_packet_ssh1(PTInstVar pvar, char *data, unsigned int len, unsigned int padding)
{
	pvar->ssh_state.payload = data + 4;
	pvar->ssh_state.payloadlen = len;

	if (CRYPT_detect_attack(pvar, pvar->ssh_state.payload, len)) {
		UTIL_get_lang_msg("MSG_SSH_COREINS_ERROR", pvar, "'CORE insertion attack' detected.  Aborting connection.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
	}

	if (!CRYPT_decrypt(pvar, pvar->ssh_state.payload, len)) {
		// 復号に失敗 (エラーは通知済み)
		return SSH_MSG_NONE;
	}
	/* PKT guarantees that the data is always 4-byte aligned */
	if (do_crc(pvar->ssh_state.payload, len - 4) != get_uint32_MSBfirst(pvar->ssh_state.payload + len - 4)) {
		UTIL_get_lang_msg("MSG_SSH_CORRUPTDATA_ERROR", pvar, "Detected corrupted data; connection terminating.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		return SSH_MSG_NONE;
	}

	pvar->ssh_state.payload += padding;
	pvar->ssh_state.payloadlen -= padding + 4;

	pvar->ssh_state.payload_grabbed = 0;

	if (pvar->ssh_state.decompressing) {
		if (pvar->ssh_state.decompress_stream.avail_in != 0) {
			UTIL_get_lang_msg("MSG_SSH_DECOMPRESS_ERROR", pvar,
			                  "Internal error: a packet was not fully decompressed.\n"
			                  "This is a bug, please report it.");
			notify_nonfatal_error(pvar, pvar->UIMsg);
		}

		pvar->ssh_state.decompress_stream.next_in = pvar->ssh_state.payload;
		pvar->ssh_state.decompress_stream.avail_in = pvar->ssh_state.payloadlen;
		pvar->ssh_state.decompress_stream.next_out = pvar->ssh_state.postdecompress_inbuf;
	} else {
		pvar->ssh_state.payload++;
	}

	if (!grab_payload_limited(pvar, 1)) {
		return SSH_MSG_NONE;
	}

	pvar->ssh_state.receiver_sequence_number++;

	return pvar->ssh_state.payload[-1];
}

/*
 * パケット処理の為の以下の準備を行う。(SSHv2用)
 * ・データ復号
 * ・MAC の検証
 * ・padding を取り除く
 * ・メッセージタイプを判別して返す
 *
 * 引数:
 *   data - ssh パケットの先頭を指すポインタ
 *   len - パケット長 (先頭のパケット長領域(4バイト)を除いた値)
 *   aadlen - 暗号化されていないが認証の対象となっているデータの長さ
 *            chacha20-poly1305 では暗号化されるパケット長部分の長さ
 *   authlen - 認証データ(AEAD tag)長
 */

// SSH2 のパケット長 (先頭のパケット長領域を除く) の最小値
//   padding_length (1バイト) + 最小の padding (4バイト)
#define SSH2_PACKET_LENGTH_MIN 5

static int prep_packet_ssh2(PTInstVar pvar, char *data, unsigned int len, unsigned int aadlen, unsigned int authlen)
{
	unsigned int padding_length;

	// パケット長は padding_length (1バイト) と最小の padding (4バイト) を
	// 含むので、5 未満にはならない。 cf. RFC 4253 6. Binary Packet Protocol
	// 短いパケットを通すと、復号と MAC (認証データ) の検証を行わないまま
	// 中身を処理してしまう。
	if (len < SSH2_PACKET_LENGTH_MIN) {
		UTIL_get_lang_msg("MSG_SSH_CORRUPTDATA_ERROR", pvar, "Detected corrupted data; connection terminating.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		return SSH_MSG_NONE;
	}

	if (authlen > 0) {
		if (!CRYPT_decrypt_aead(pvar, data, len, aadlen, authlen)) {
			UTIL_get_lang_msg("MSG_SSH_CORRUPTDATA_ERROR", pvar, "Detected corrupted data; connection terminating.");
			notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			return SSH_MSG_NONE;
		}
	}
	else if (aadlen > 0) {
		// EtM の場合は先に MAC の検証を行う
		if (!CRYPT_verify_receiver_MAC(pvar, pvar->ssh_state.receiver_sequence_number, data, len + 4, data + len + 4)) {
			UTIL_get_lang_msg("MSG_SSH_CORRUPTDATA_ERROR", pvar, "Detected corrupted data; connection terminating.");
			notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			return SSH_MSG_NONE;
		}

		// パケット長部分(先頭4バイト)は暗号化されていないので、そこをスキップして復号する。
		if (!CRYPT_decrypt(pvar, data + 4, len)) {
			// 復号に失敗 (エラーは通知済み)
			return SSH_MSG_NONE;
		}
	}
	else {
		// E&M では先頭部分が事前復号されている。
		// 事前復号された長さを取得する。
		unsigned int already_decrypted = get_predecryption_amount(pvar);

		// 事前復号された部分をスキップして、残りの部分を復号する。
		if (!CRYPT_decrypt(pvar, data + already_decrypted,
		                   (4 + len) - already_decrypted)) {
			// 復号に失敗 (エラーは通知済み)
			return SSH_MSG_NONE;
		}

		// E&M では復号後に MAC の検証を行う。
		if (!CRYPT_verify_receiver_MAC(pvar, pvar->ssh_state.receiver_sequence_number, data, len + 4, data + len + 4)) {
			UTIL_get_lang_msg("MSG_SSH_CORRUPTDATA_ERROR", pvar, "Detected corrupted data; connection terminating.");
			notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			return SSH_MSG_NONE;
		}
	}

	// パディング長の取得
	padding_length = (unsigned char)data[4];

	// 長さを検証
	// - パケット長が padding_length(1) + 最低ペイロード長(1) + 最低パディング長(4) より小さい
	// - パディング長が最低パディング長(4) より小さい
	// - パディング長が パケット長 - padding_length(1) - 最低ペイロード長(1) より大きい
	if (len < 1 + 1 + 4 ||
	    padding_length < 4 ||
	    padding_length > len - 1 - 1) {
		UTIL_get_lang_msg("MSG_SSH_CORRUPTDATA_ERROR", pvar, "Detected corrupted data; connection terminating.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		return SSH_MSG_NONE;
	}

	// パケット長(4バイト)部分とパディング長(1バイト)部分をスキップした SSH ペイロードの先頭
	pvar->ssh_state.payload = data + 4 + 1;

	// パディング長部分(1バイト)とパディング長を除いた実際のペイロード長
	pvar->ssh_state.payloadlen = len - 1 - padding_length;

	pvar->ssh_state.payload_grabbed = 0;

	// data compression
	if (pvar->ssh2_keys[MODE_IN].comp.enabled &&
	   (pvar->kex->stoc_compression == COMP_ZLIB ||
	    pvar->kex->stoc_compression == COMP_DELAYED && pvar->userauth_success)) {

		if (pvar->decomp_buffer == NULL) {
			pvar->decomp_buffer = buffer_init();
			if (pvar->decomp_buffer == NULL)
				return SSH_MSG_NONE;
		}
		// 一度確保したバッファは使い回すので初期化を忘れずに。
		buffer_clear(pvar->decomp_buffer);

		// packet sizeとpaddingを取り除いたペイロード部分のみを展開する。
		buffer_decompress(&pvar->ssh_state.decompress_stream,
		                  pvar->ssh_state.payload,
		                  pvar->ssh_state.payloadlen,
		                  pvar->decomp_buffer);

		// ポインタの更新。
		pvar->ssh_state.payload = buffer_ptr(pvar->decomp_buffer);
		pvar->ssh_state.payload++; // メッセージタイプのぶん進める
		pvar->ssh_state.payloadlen = buffer_len(pvar->decomp_buffer);
	} else {
		pvar->ssh_state.payload++; // メッセージタイプのぶん進める
	}

	if (!grab_payload_limited(pvar, 1)) {
		return SSH_MSG_NONE;
	}

	pvar->ssh_state.receiver_sequence_number++;

	return pvar->ssh_state.payload[-1];
}

/* Create a packet to be sent. The SSH protocol packet type is in 'type';
   'len' contains the length of the packet payload, in bytes (this
   does not include the space for any of the packet headers or padding,
   or for the packet type byte).
   Returns a pointer to the payload data area, a region of length 'len',
   to be filled by the caller. */
unsigned char *begin_send_packet(PTInstVar pvar, int type, int len)
{
	unsigned char *buf;

	pvar->ssh_state.outgoing_packet_len = len + 1;

	if (pvar->ssh_state.compressing) {
		buf_ensure_size(&pvar->ssh_state.precompress_outbuf,
		                &pvar->ssh_state.precompress_outbuflen,
		                (unsigned int)(1 + len));
		buf = pvar->ssh_state.precompress_outbuf;
	} else {
		/* For SSHv2,
		   Encrypted_length is 4(packetlength) + 1(paddinglength) + 1(packettype)
		   + len(payload) + 4(minpadding), rounded up to nearest block_size
		   We only need a reasonable upper bound for the buffer size */
		buf_ensure_size(&pvar->ssh_state.outbuf,
		                &pvar->ssh_state.outbuflen,
		                (int)(len + 30 + CRYPT_get_sender_MAC_size(pvar) +
		                CRYPT_get_encryption_block_size(pvar)));
		buf = pvar->ssh_state.outbuf + 12;
	}

	buf[0] = (unsigned char) type;
	return buf + 1;
}


// 送信リトライ関数の追加
//
// WinSockの send() はバッファサイズ(len)よりも少ない値を正常時に返してくる
// ことがあるので、その場合はエラーとしない。
// これにより、TCPコネクション切断の誤検出を防ぐ。
// (2006.12.9 yutaka)
static int retry_send_packet(PTInstVar pvar, char *data, int len)
{
	int n;
	int err;

	while (len > 0) {
		n = (pvar->Psend)(pvar->socket, data, len, 0);

		if (n < 0) {
			err = WSAGetLastError();
			if (err < WSABASEERR || err == WSAEWOULDBLOCK) {
				// send()の返値が0未満で、かつエラー番号が 10000 未満の場合は、
				// 成功したものと見なす。
				// PuTTY 0.58の実装を参考。
				// (2007.2.4 yutak)
				return 0; // success
			}
			return 1; // error
		}

		len -= n;
		data += n;
	}

	return 0; // success
}

static BOOL send_packet_blocking(PTInstVar pvar, char *data, int len)
{
	// パケット送信後にバッファを使いまわすため、ブロッキングで送信してしまう必要がある。
	// ノンブロッキングで送信してWSAEWOULDBLOCKが返ってきた場合、そのバッファは送信完了する
	// まで保持しておかなくてはならない。(2007.10.30 yutaka)
	u_long do_block = 0;
	int code = 0;
	char *kind = NULL, buf[256];

	if ((pvar->PWSAAsyncSelect) (pvar->socket, pvar->NotificationWindow, 0, 0) == SOCKET_ERROR) {
		code = WSAGetLastError();
		kind = "WSAAsyncSelect1";
		goto error;
	}
	if (ioctlsocket(pvar->socket, FIONBIO, &do_block) == SOCKET_ERROR) {
		code = WSAGetLastError();
		kind = "ioctlsocket";
		goto error;
	}
	if (retry_send_packet(pvar, data, len) != 0) {
		code = WSAGetLastError();
		kind = "retry_send_packet";
		goto error;
	}
	if ((pvar->PWSAAsyncSelect) (pvar->socket, pvar->NotificationWindow,
	                             pvar->notification_msg,
	                             pvar->notification_events) == SOCKET_ERROR) {
		code = WSAGetLastError();
		kind = "WSAAsyncSelect2";
		goto error;
	}
	return TRUE;

error:
	UTIL_get_lang_msg("MSG_SSH_SEND_PKT_ERROR", pvar,
	                  "A communications error occurred while sending an SSH packet.\n"
	                  "The connection will close. (%s:%d)");
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg,
	            kind, code);
	notify_fatal_error(pvar, buf, TRUE);
	return FALSE;
}

/* if skip_compress is true, then the data has already been compressed
   into outbuf + 12 */
void finish_send_packet_special(PTInstVar pvar, int skip_compress)
{
	unsigned int len = pvar->ssh_state.outgoing_packet_len;
	unsigned char *data;
	unsigned int data_length;
	buffer_t *msg = NULL; // for SSH2 packet compression

	if (pvar->ssh_state.compressing) {
		if (!skip_compress) {
			buf_ensure_size(&pvar->ssh_state.outbuf,
			                &pvar->ssh_state.outbuflen,
			                (int)(len + (len >> 6) + 50 + CRYPT_get_sender_MAC_size(pvar)));
			pvar->ssh_state.compress_stream.next_in = pvar->ssh_state.precompress_outbuf;
			pvar->ssh_state.compress_stream.avail_in = len;
			pvar->ssh_state.compress_stream.next_out = pvar->ssh_state.outbuf + 12;
			pvar->ssh_state.compress_stream.avail_out = pvar->ssh_state.outbuflen - 12;

			if (deflate(&pvar->ssh_state.compress_stream, Z_SYNC_FLUSH) != Z_OK) {
				UTIL_get_lang_msg("MSG_SSH_COMP_ERROR", pvar,
				                  "An error occurred while compressing packet data.\n"
				                  "The connection will close.");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
				return;
			}
		}

		len = pvar->ssh_state.outbuflen - 12 - pvar->ssh_state.compress_stream.avail_out;
	}

	if (SSHv1(pvar)) {
		unsigned int padding = 8 - ((len + 4) % 8);

		data = pvar->ssh_state.outbuf + 8 - padding;
		data_length = padding + len + 8;

		set_uint32(data, len + 4);
		if (CRYPT_get_receiver_cipher(pvar) != SSH_CIPHER_NONE) {
			CRYPT_set_random_data(pvar, data + 4, padding);
		} else {
			memset(data + 4, 0, padding);
		}
		set_uint32(data + data_length - 4, do_crc(data + 4, data_length - 8));
		if (!CRYPT_encrypt(pvar, data + 4, data_length - 4)) {
			// 暗号化に失敗したパケットは送信しない (エラーは通知済み)
			return;
		}
	} else { //for SSH2(yutaka)
		unsigned int block_size = CRYPT_get_encryption_block_size(pvar);
		unsigned int packet_length;
		unsigned int encryption_size;
		unsigned int padding_size;
		BOOL ret;
		struct Mac *mac = &pvar->ssh2_keys[MODE_OUT].mac;
		struct Enc *enc = &pvar->ssh2_keys[MODE_OUT].enc;
		unsigned int aadlen = 0, maclen = 0, authlen = 0;

		/*
		 データ構造
		 pvar->ssh_state.outbuf:
		 offset: 0 1 2 3 4 5 6 7 8 9 10 11 12 ...         EOD
		         <--ignore---> ^^^^^^^^    <---- payload --->
		                       packet length

		                                ^^padding_size

		                       <---------------------------->
		                          SSH2 sending data on TCP

		 NOTE:
		   payload = type(1) + raw-data
		   len = ssh_state.outgoing_packet_len = payload size
		 */
		// パケット圧縮が有効の場合、パケットを圧縮してから送信パケットを構築する。(2005.7.9 yutaka)
		// support of "Compression delayed" (2006.6.23 maya)
		if ((pvar->kex->ctos_compression == COMP_ZLIB ||
		     pvar->kex->ctos_compression == COMP_DELAYED && pvar->userauth_success) &&
		    pvar->ssh2_keys[MODE_OUT].comp.enabled) {
			// このバッファは packet-length(4) + padding(1) + payload(any) を示す。
			msg = buffer_init();
			if (msg == NULL) {
				// TODO: error check
				logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
				return;
			}

			// 圧縮対象はヘッダを除くペイロードのみ。
			if (buffer_put(msg, "\0\0\0\0\0", 5) != 0) // 5 = packet-length(4) + padding(1)
				return;
			if (buffer_compress(&pvar->ssh_state.compress_stream, pvar->ssh_state.outbuf + 12, len, msg) == -1) {
				UTIL_get_lang_msg("MSG_SSH_COMP_ERROR", pvar,
				                  "An error occurred while compressing packet data.\n"
				                  "The connection will close.");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
				return;
			}
			data = buffer_ptr(msg);
			len = buffer_len(msg) - 5;  // 'len' is overwritten.

		} else {
			// 無圧縮
			data = pvar->ssh_state.outbuf + 7;
		}

		// 送信パケット構築(input parameter: data, len)
		if (block_size < 8) {
			block_size = 8;
		}

		if (enc) {
			authlen = enc->auth_len;
		}

		if (mac && mac->etm || authlen > 0) {
			// 暗号化対象ではないが、MAC の対象となるパケット長部分の長さ
			// または chacha20-poly1305 で暗号化されるパケット長部分の長さ
			// cf. PKT_recv 内のコメント
			aadlen = 4;
		}

		packet_length = 1 + len; // パディング長のサイズ + ペイロード長
		encryption_size = 4 + packet_length - aadlen; // パケット長のサイズ + packet_length - addlen
		padding_size = block_size - (encryption_size % block_size);
		if (padding_size < 4)
			padding_size += block_size;
		packet_length += padding_size;
		encryption_size += padding_size;
		set_uint32(data, packet_length);
		data[4] = (unsigned char) padding_size;
		if (msg) {
			// パケット圧縮の場合、バッファを拡張する。
			buffer_reserve(msg, padding_size + SSH_DIGEST_MAX_LENGTH, NULL);
			// realloc()されると、ポインタが変わる可能性があるので、再度取り直す。
			data = buffer_ptr(msg);
		}

		CRYPT_set_random_data(pvar, data + 5 + len, padding_size);

		if (authlen > 0) {
			// パケット暗号化と MAC の計算
			if (!CRYPT_encrypt_aead(pvar, data, encryption_size, aadlen, authlen)) {
				// 暗号化に失敗したパケットは送信しない
				buffer_free(msg);
				return;
			}
			maclen = authlen;
		}
		else if (aadlen) {
			// パケット暗号化（aadlenより後ろだけ）
			if (!CRYPT_encrypt(pvar, data + aadlen, encryption_size)) {
				// 暗号化に失敗したパケットは送信しない (エラーは通知済み)
				buffer_free(msg);
				return;
			}

			// EtM では暗号化後に MAC を計算する
			ret = CRYPT_build_sender_MAC(pvar, pvar->ssh_state.sender_sequence_number,
			                             data, aadlen + encryption_size, data + aadlen + encryption_size);
			if (ret) {
				maclen = CRYPT_get_sender_MAC_size(pvar);
			}
		}
		else {
			// E&M では暗号化前に MAC を計算する
			ret = CRYPT_build_sender_MAC(pvar, pvar->ssh_state.sender_sequence_number,
			                             data, encryption_size, data + encryption_size);
			if (ret) {
				maclen = CRYPT_get_sender_MAC_size(pvar);
			}

			// パケット暗号化
			if (!CRYPT_encrypt(pvar, data, encryption_size)) {
				// 暗号化に失敗したパケットは送信しない (エラーは通知済み)
				buffer_free(msg);
				return;
			}
		}

		data_length = encryption_size + aadlen + maclen;

		logprintf(150,
		          "%s: built packet info: "
		          "aadlen:%d, enclen:%d, padlen:%d, datalen:%d, maclen:%d, "
		          "Encrypt Mode:%s, MAC mode:%s",
		          __FUNCTION__,
		          aadlen, encryption_size, padding_size, data_length, maclen,
		          authlen ? "AEAD" : "not AEAD", aadlen ? "EtM" : "E&M");
	}

	send_packet_blocking(pvar, data, data_length);

	buffer_free(msg);

	pvar->ssh_state.sender_sequence_number++;

	// 送信時刻を記録
	pvar->ssh_heartbeat_tick = time(NULL);
}

static void destroy_packet_buf(PTInstVar pvar)
{
	memset(pvar->ssh_state.outbuf, 0, pvar->ssh_state.outbuflen);
	if (pvar->ssh_state.compressing) {
		memset(pvar->ssh_state.precompress_outbuf, 0,
		       pvar->ssh_state.precompress_outbuflen);
	}
}

/* The handlers are added to the queue for each message. When one of the
   handlers fires, if it returns FALSE, then all handlers in the set are
   removed from their queues. */
static void enque_handlers(PTInstVar pvar, int num_msgs,
                           const int *messages,
                           const SSHPacketHandler *handlers)
{
	SSHPacketHandlerItem *first_item;
	SSHPacketHandlerItem *last_item = NULL;
	int i;

	for (i = 0; i < num_msgs; i++) {
		SSHPacketHandlerItem *item =
			(SSHPacketHandlerItem *)
			malloc(sizeof(SSHPacketHandlerItem));
		SSHPacketHandlerItem *cur_item =
			pvar->ssh_state.packet_handlers[messages[i]];

		item->handler = handlers[i];

		if (cur_item == NULL) {
			pvar->ssh_state.packet_handlers[messages[i]] = item;
			item->next_for_message = item;
			item->last_for_message = item;
			item->active_for_message = messages[i];
		} else {
			item->next_for_message = cur_item;
			item->last_for_message = cur_item->last_for_message;
			cur_item->last_for_message->next_for_message = item;
			cur_item->last_for_message = item;
			item->active_for_message = -1;
		}

		if (last_item != NULL) {
			last_item->next_in_set = item;
		} else {
			first_item = item;
		}
		last_item = item;
	}

	if (last_item != NULL) {
		last_item->next_in_set = first_item;
	}
}

static SSHPacketHandler get_handler(PTInstVar pvar, int message)
{
	SSHPacketHandlerItem *cur_item =
		pvar->ssh_state.packet_handlers[message];

	if (cur_item == NULL) {
		return NULL;
	} else {
		return cur_item->handler;
	}
}

/* Called only by SSH_handle_packet */
static void deque_handlers(PTInstVar pvar, int message)
{
	SSHPacketHandlerItem *cur_item =
		pvar->ssh_state.packet_handlers[message];
	SSHPacketHandlerItem *first_item_in_set = cur_item;

	if (cur_item == NULL)
		return;

	do {
		SSHPacketHandlerItem *next_in_set = cur_item->next_in_set;

		if (cur_item->active_for_message >= 0) {
			SSHPacketHandlerItem *replacement =
				cur_item->next_for_message;

			if (replacement == cur_item) {
				replacement = NULL;
			} else {
				replacement->active_for_message =
					cur_item->active_for_message;
			}
			pvar->ssh_state.packet_handlers[cur_item->active_for_message] =
				replacement;
		}
		cur_item->next_for_message->last_for_message =
			cur_item->last_for_message;
		cur_item->last_for_message->next_for_message =
			cur_item->next_for_message;

		free(cur_item);
		cur_item = next_in_set;
	} while (cur_item != first_item_in_set);
}

static void enque_handler(PTInstVar pvar, int message,
                          SSHPacketHandler handler)
{
	enque_handlers(pvar, 1, &message, &handler);
}

static void chop_newlines(char *buf)
{
	int len = strlen(buf);

	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
		buf[len - 1] = 0;
		len--;
	}
}

/********************/
/* Message handlers */
/********************/

static BOOL handle_forwarding_success(PTInstVar pvar)
{
	return FALSE;
}

static BOOL handle_forwarding_failure(PTInstVar pvar)
{
	return FALSE;
}

static void enque_forwarding_request_handlers(PTInstVar pvar)
{
	static const int msgs[] = { SSH_SMSG_SUCCESS, SSH_SMSG_FAILURE };
	static const SSHPacketHandler handlers[]
	= { handle_forwarding_success, handle_forwarding_failure };

	enque_handlers(pvar, 2, msgs, handlers);
}

static BOOL handle_auth_failure(PTInstVar pvar)
{
	logputs(LOG_LEVEL_VERBOSE, "Authentication failed");

	// retry countの追加 (2005.7.15 yutaka)
	pvar->userauth_retry_count++;

	AUTH_set_generic_mode(pvar);
	AUTH_advance_to_next_cred(pvar);
	pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_CREDENTIALS;
	try_send_credentials(pvar);
	return FALSE;
}

static BOOL handle_rsa_auth_refused(PTInstVar pvar)
{
	if (pvar->auth_state.cur_cred.method == SSH_AUTH_PAGEANT) {
		if (pvar->pageant_keycount <= pvar->pageant_keycurrent) {
			// 全ての鍵を試し終わった
			safefree(pvar->pageant_key);
		}
		else {
			// まだ鍵がある
			pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_CREDENTIALS;
			try_send_credentials(pvar);
			return TRUE;
		}
	}
	AUTH_destroy_cur_cred(pvar);
	return handle_auth_failure(pvar);
}

static BOOL handle_TIS_challenge(PTInstVar pvar)
{
	if (grab_payload(pvar, 4)) {
		unsigned int len = get_payload_uint32(pvar, 0);

		if (grab_payload(pvar, len)) {
			logputs(LOG_LEVEL_VERBOSE, "Received TIS challenge");

			AUTH_set_TIS_mode(pvar, pvar->ssh_state.payload + 4, len, 0);
			AUTH_advance_to_next_cred(pvar);
			pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_CREDENTIALS;
			try_send_credentials(pvar);
		}
	}
	return FALSE;
}

static BOOL handle_auth_required(PTInstVar pvar)
{
	logputs(LOG_LEVEL_VERBOSE, "Server requires authentication");

	pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_CREDENTIALS;
	try_send_credentials(pvar);
	/* the first AUTH_advance_to_next_cred is issued early by ttxssh.c */

	return FALSE;
}

static BOOL handle_ignore(PTInstVar pvar)
{
	if (SSHv1(pvar)) {
		logputs(LOG_LEVEL_VERBOSE, "SSH_MSG_IGNORE was received.");

		if (grab_payload(pvar, 4)
		 && grab_payload(pvar, get_payload_uint32(pvar, 0))) {
			/* ignore it! but it must be decompressed */
		}
	}
	else {
		logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_IGNORE was received.");

		// メッセージが SSH2_MSG_IGNORE の時は何もしない
		// Cisco ルータ対策 (2006.11.28 maya)
	}
	return TRUE;
}

static BOOL handle_debug(PTInstVar pvar)
{
	int always_display = 1;
	char *description = NULL;
	unsigned int description_len;
	char buf[2048];

	if (SSHv1(pvar)) {
		logputs(LOG_LEVEL_VERBOSE, "SSH_MSG_DEBUG was received.");

		if (get_string_from_payload(pvar, &description, &description_len, TRUE) != 1) {
			goto out;
		}
		always_display = 0;
	} else {
		logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_DEBUG was received.");

		if (get_boolean_from_payload(pvar, &always_display) != 1) {
			goto out;
		}
		if (get_string_from_payload(pvar, &description, &description_len, TRUE) != 1) {
			goto out;
		}
	}

	chop_newlines(description);
	_snprintf_s(buf, sizeof(buf), _TRUNCATE, "DEBUG message from server: %s",
	            description);
	if (always_display) {
		notify_nonfatal_error(pvar, buf);
	} else {
		logputs(LOG_LEVEL_VERBOSE, buf);
	}

out:
	free(description);

	return TRUE;
}

static BOOL handle_disconnect(PTInstVar pvar)
{
	int reason_code;
	char *description = NULL;
	unsigned int description_len;
	char buf[2048];
	char *explanation = "";
	char uimsg[MAX_UIMSG];

	if (SSHv1(pvar)) {
		logputs(LOG_LEVEL_VERBOSE, "SSH_MSG_DISCONNECT was received.");

		if (get_string_from_payload(pvar, &description, &description_len, TRUE) != 1) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (description)", __FUNCTION__);
			goto out;
		}
		reason_code = -1;
	} else {
		logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_DISCONNECT was received.");

		if (!get_uint32_from_payload(pvar, &reason_code)) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (reason code)", __FUNCTION__);
			goto out;
		}
		if (get_string_from_payload(pvar, &description, &description_len, TRUE) != 1) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (description)", __FUNCTION__);
			goto out;
		}
	}

	chop_newlines(description);

	if (get_handler(pvar, SSH_SMSG_FAILURE) == handle_forwarding_failure) {
		UTIL_get_lang_msg("MSG_SSH_UNABLE_FWD_ERROR", pvar,
		                  "\nIt may have disconnected because it was unable to forward a port you requested to be forwarded from the server.\n"
		                  "This often happens when someone is already forwarding that port from the server.");
		strncpy_s(uimsg, sizeof(uimsg), pvar->UIMsg, _TRUNCATE);
		explanation = uimsg;
	}

	if (description[0] != '\0') {
		UTIL_get_lang_msg("MSG_SSH_SERVER_DISCON_ERROR", pvar,
		                  "Server disconnected with message '%s'%s");
		_snprintf_s(buf, sizeof(buf), _TRUNCATE,
		            pvar->UIMsg, description,
		            explanation);
	} else {
		UTIL_get_lang_msg("MSG_SSH_SERVER_DISCON_NORES_ERROR", pvar,
		                  "Server disconnected (no reason given).%s");
		_snprintf_s(buf, sizeof(buf), _TRUNCATE,
		            pvar->UIMsg, explanation);
	}

	if (SSHv2(pvar)) {
		// SSH2_MSG_DISCONNECT を受け取ったあとは何も送信してはいけない
		notify_fatal_error(pvar, buf, FALSE);
	}
	else {
		// SSH1 の場合の仕様が分からないので、以前のままにしておく
		notify_fatal_error(pvar, buf, TRUE);
	}

out:
	free(description);

	return TRUE;
}

static BOOL handle_unimplemented(PTInstVar pvar)
{
	/* Should never receive this since we only send base 2.0 protocol messages */
	// grab_payload(pvar, 4);
	return TRUE;
}

static BOOL handle_crypt_success(PTInstVar pvar)
{
	logputs(LOG_LEVEL_VERBOSE, "Secure mode successfully achieved");
	return FALSE;
}

static BOOL handle_noauth_success(PTInstVar pvar)
{
	logputs(LOG_LEVEL_VERBOSE, "Server does not require authentication");
	prep_compression(pvar);
	return FALSE;
}

static BOOL handle_auth_success(PTInstVar pvar)
{
	logputs(LOG_LEVEL_VERBOSE, "Authentication accepted");
	prep_compression(pvar);

	// ハートビート・スレッドの開始 (2004.12.11 yutaka)
	start_ssh_heartbeat_thread(pvar);

	return FALSE;
}

/*
 * SSH1サーバから送られてきた鍵をチェックして、最後にknown_hostsダイアログを表示する。
 */
static BOOL handle_server_public_key(PTInstVar pvar)
{
	unsigned int server_key_public_exponent_len;
	unsigned int server_key_public_modulus_pos;
	unsigned int server_key_public_modulus_len;
	unsigned int host_key_bits_pos;
	unsigned int host_key_public_exponent_len;
	unsigned int host_key_public_modulus_pos;
	unsigned int host_key_public_modulus_len;
	unsigned int protocol_flags_pos;
	unsigned int supported_ciphers;
	char *inmsg;
	Key hostkey;
	unsigned int supported_types;
	int ret;

	logputs(LOG_LEVEL_VERBOSE, "SSH_SMSG_PUBLIC_KEY was received.");

	if (!grab_payload(pvar, 14))
		return FALSE;
	server_key_public_exponent_len = get_mpint_len(pvar, 12);

	if (!grab_payload(pvar, server_key_public_exponent_len + 2))
		return FALSE;
	server_key_public_modulus_pos = 14 + server_key_public_exponent_len;
	server_key_public_modulus_len =
		get_mpint_len(pvar, server_key_public_modulus_pos);

	if (!grab_payload(pvar, server_key_public_modulus_len + 6))
		return FALSE;
	host_key_bits_pos =
		server_key_public_modulus_pos + 2 + server_key_public_modulus_len;
	host_key_public_exponent_len =
		get_mpint_len(pvar, host_key_bits_pos + 4);

	if (!grab_payload(pvar, host_key_public_exponent_len + 2))
		return FALSE;
	host_key_public_modulus_pos =
		host_key_bits_pos + 6 + host_key_public_exponent_len;
	host_key_public_modulus_len =
		get_mpint_len(pvar, host_key_public_modulus_pos);

	if (!grab_payload(pvar, host_key_public_modulus_len + 12))
		return FALSE;
	protocol_flags_pos =
		host_key_public_modulus_pos + 2 + host_key_public_modulus_len;

	inmsg = pvar->ssh_state.payload;

	CRYPT_set_server_cookie(pvar, inmsg);
	if (!CRYPT_set_server_RSA_key(pvar,
	                              get_uint32(inmsg + 8),
	                              pvar->ssh_state.payload + 12,
	                              inmsg + server_key_public_modulus_pos))
		return FALSE;
	if (!CRYPT_set_host_RSA_key(pvar,
	                            get_uint32(inmsg + host_key_bits_pos),
	                            inmsg + host_key_bits_pos + 4,
	                            inmsg + host_key_public_modulus_pos))
		return FALSE;
	pvar->ssh_state.server_protocol_flags =
		get_uint32(inmsg + protocol_flags_pos);

	supported_ciphers = get_uint32(inmsg + protocol_flags_pos + 4);
	if (!CRYPT_set_supported_ciphers(pvar,
	                                 supported_ciphers,
	                                 supported_ciphers))
		return FALSE;

	// SSH1 サーバは、サポートされている認証方式を送ってくる
	// RSA が有効なら PAGEANT を有効にする
	supported_types = get_uint32(inmsg + protocol_flags_pos + 8);
	if ((supported_types & (1 << SSH_AUTH_RSA)) > 0) {
		supported_types |= (1 << SSH_AUTH_PAGEANT);
	}
	if (!AUTH_set_supported_auth_types(pvar,
	                                   supported_types))
		return FALSE;

	/* this must be the LAST THING in this function, since it can cause
	   host_is_OK to be called. */
	hostkey.type = KEY_RSA1;
	hostkey.bits = get_uint32(inmsg + host_key_bits_pos);
	hostkey.exp = inmsg + host_key_bits_pos + 4;
	hostkey.mod = inmsg + host_key_public_modulus_pos;

	ret = HOSTS_check_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport, &hostkey);
	if (ret == TRUE) {
		// known_hostsダイアログの呼び出しは不要なので、続きの処理を実行する。
		SSH_notify_host_OK(pvar);

	} else {
		// known_hostsダイアログの呼び出したので、以降、何もしない。

	}

	return FALSE;
}

/*
The ID must have already been found to start with "SSH-". It must
be null-terminated.
*/
static BOOL parse_protocol_ID(PTInstVar pvar, char *ID)
{
	char *str;

	for (str = ID + 4; *str >= '0' && *str <= '9'; str++) {
	}

	if (*str != '.') {
		return FALSE;
	}

	pvar->protocol_major = atoi(ID + 4);
	pvar->protocol_minor = atoi(str + 1);

	for (str = str + 1; *str >= '0' && *str <= '9'; str++) {
	}

	return *str == '-';
}

/*
On entry, the pvar->protocol_xxx fields hold the server's advertised
protocol number. We replace the fields with the protocol number we will
actually use, or return FALSE if there is no usable protocol version.
*/
static int negotiate_protocol(PTInstVar pvar)
{
	switch (pvar->protocol_major) {
	case 1:
		if (pvar->protocol_minor == 99 &&
		    pvar->settings.ssh_protocol_version == 2) {
			// サーバが 1.99 でユーザが SSH2 を選択しているのならば
			// 2.0 接続とする
			pvar->protocol_major = 2;
			pvar->protocol_minor = 0;
			return 0;
		}

		if (pvar->settings.ssh_protocol_version == 2) {
			// バージョン違い
			return -1;
		}

		if (pvar->protocol_minor > 5) {
			pvar->protocol_minor = 5;
		}

		return 0;

	// for SSH2(yutaka)
	case 2:
		if (pvar->settings.ssh_protocol_version == 1) {
			// バージョン違い
			return -1;
		}

		return 0;			// SSH2 support

	default:
		return 1;
	}
}

static void init_protocol(PTInstVar pvar)
{
	CRYPT_initialize_random_numbers(pvar);

	// known_hostsファイルからホスト公開鍵を先読みしておく
	HOSTS_prefetch_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport);

	/* while we wait for a response from the server... */

	if (SSHv1(pvar)) {
		enque_handler(pvar, SSH_MSG_DISCONNECT, handle_disconnect);
		enque_handler(pvar, SSH_MSG_IGNORE, handle_ignore);
		enque_handler(pvar, SSH_MSG_DEBUG, handle_debug);
		enque_handler(pvar, SSH_SMSG_PUBLIC_KEY, handle_server_public_key);

	} else {  // for SSH2(yutaka)
		enque_handler(pvar, SSH2_MSG_DISCONNECT, handle_disconnect);
		enque_handler(pvar, SSH2_MSG_IGNORE, handle_ignore);
		enque_handler(pvar, SSH2_MSG_DEBUG, handle_debug);
		enque_handler(pvar, SSH2_MSG_KEXINIT, handle_SSH2_kexinit);
		enque_handler(pvar, SSH2_MSG_KEXDH_INIT, handle_unimplemented);
		enque_handler(pvar, SSH2_MSG_KEXDH_REPLY, handle_SSH2_dh_common_reply);
		enque_handler(pvar, SSH2_MSG_KEX_DH_GEX_REPLY, handle_SSH2_dh_gex_reply);
		enque_handler(pvar, SSH2_MSG_NEWKEYS, handle_SSH2_newkeys);
		enque_handler(pvar, SSH2_MSG_SERVICE_ACCEPT, handle_SSH2_service_accept);
		enque_handler(pvar, SSH2_MSG_EXT_INFO, handle_SSH2_ext_info);
		enque_handler(pvar, SSH2_MSG_USERAUTH_SUCCESS, handle_SSH2_userauth_success);
		enque_handler(pvar, SSH2_MSG_USERAUTH_FAILURE, handle_SSH2_userauth_failure);
		enque_handler(pvar, SSH2_MSG_USERAUTH_BANNER, handle_SSH2_userauth_banner);
		enque_handler(pvar, SSH2_MSG_USERAUTH_INFO_REQUEST, handle_SSH2_userauth_msg60);

		enque_handler(pvar, SSH2_MSG_UNIMPLEMENTED, handle_unimplemented);

		// ユーザ認証後のディスパッチルーチン
		enque_handler(pvar, SSH2_MSG_CHANNEL_CLOSE, handle_SSH2_channel_close);
		enque_handler(pvar, SSH2_MSG_CHANNEL_DATA, handle_SSH2_channel_data);
		enque_handler(pvar, SSH2_MSG_CHANNEL_EOF, handle_SSH2_channel_eof);
		enque_handler(pvar, SSH2_MSG_CHANNEL_EXTENDED_DATA, handle_SSH2_channel_extended_data);
		enque_handler(pvar, SSH2_MSG_CHANNEL_OPEN, handle_SSH2_channel_open);
		enque_handler(pvar, SSH2_MSG_CHANNEL_OPEN_CONFIRMATION, handle_SSH2_open_confirm);
		enque_handler(pvar, SSH2_MSG_CHANNEL_OPEN_FAILURE, handle_SSH2_open_failure);
		enque_handler(pvar, SSH2_MSG_CHANNEL_REQUEST, handle_SSH2_channel_request);
		enque_handler(pvar, SSH2_MSG_CHANNEL_WINDOW_ADJUST, handle_SSH2_window_adjust);
		enque_handler(pvar, SSH2_MSG_CHANNEL_SUCCESS, handle_SSH2_channel_success);
		enque_handler(pvar, SSH2_MSG_CHANNEL_FAILURE, handle_SSH2_channel_failure);
		enque_handler(pvar, SSH2_MSG_GLOBAL_REQUEST, handle_SSH2_client_global_request);
		enque_handler(pvar, SSH2_MSG_REQUEST_FAILURE, handle_SSH2_request_failure);
		enque_handler(pvar, SSH2_MSG_REQUEST_SUCCESS, handle_SSH2_request_success);

		client_init_global_confirm();

	}
}

void server_version_check(PTInstVar pvar)
{
	char *server_swver;

	pvar->server_compat_flag = 0;

	if ((server_swver = strchr(pvar->ssh_state.server_ID + 4, '-')) == NULL) {
		logputs(LOG_LEVEL_WARNING, "Can't get server software version string.");
		return;
	}
	server_swver++;

	if (strncmp(server_swver, "Cisco-1", 7) == 0) {
		pvar->server_compat_flag |= SSH_BUG_DHGEX_LARGE;
		logputs(LOG_LEVEL_INFO, "Server version string is matched to \"Cisco-1\", compatibility flag SSH_BUG_DHGEX_LARGE is enabled.");
	}
}

BOOL SSH_handle_server_ID(PTInstVar pvar, char *ID, int ID_len)
{
	static char prefix[64];
	int negotiate;
	char uimsg[MAX_UIMSG];

	// initialize SSH2 memory dump (2005.3.7 yutaka)
	init_memdump();
	push_memdump("pure server ID", "start protocol version exchange", ID, ID_len);

	if (ID_len <= 0) {
		return FALSE;
	} else {
		int buf_len;
		char *buf;

		strncpy_s(prefix, sizeof(prefix), "Received server identification string: ", _TRUNCATE);
		buf_len = strlen(prefix) + ID_len + 1;
		buf = (char *) malloc(buf_len);
		strncpy_s(buf, buf_len, prefix, _TRUNCATE);
		strncat_s(buf, buf_len, ID, _TRUNCATE);
		chop_newlines(buf);
		logputs(LOG_LEVEL_VERBOSE, buf);
		free(buf);

		if (ID[ID_len - 1] != '\n') {
			pvar->ssh_state.status_flags |= STATUS_IN_PARTIAL_ID_STRING;
			return FALSE;
		} else if ((pvar->ssh_state.status_flags & STATUS_IN_PARTIAL_ID_STRING) != 0) {
			pvar->ssh_state.status_flags &= ~STATUS_IN_PARTIAL_ID_STRING;
			return FALSE;
		} else if (strncmp(ID, "SSH-", 4) != 0) {
			return FALSE;
		} else {
			// 改行の除去
			ID[ID_len - 1] = 0;
			if (ID_len > 1 && ID[ID_len - 2] == '\r') {
				ID[ID_len - 2] = 0;
			}

			pvar->ssh_state.server_ID = _strdup(ID);

			if (!parse_protocol_ID(pvar, ID)) {
				UTIL_get_lang_msg("MSG_SSH_VERSION_ERROR", pvar,
				                  "This program does not understand the server's version of the protocol.");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			}
			else if ((negotiate = negotiate_protocol(pvar)) == 1) {
				UTIL_get_lang_msg("MSG_SSH_VERSION_ERROR", pvar,
				                  "This program does not understand the server's version of the protocol.");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			}
			else if (negotiate == -1) {
				UTIL_get_lang_msg("MSG_SSH_VERSION_MISMATCH", pvar,
				                  "Protocol version mismatch. server:%d.%d client:%d");
				_snprintf_s(uimsg, sizeof(uimsg), _TRUNCATE, pvar->UIMsg,
				            pvar->protocol_major, pvar->protocol_minor, pvar->settings.ssh_protocol_version);
				notify_fatal_error(pvar, uimsg, TRUE);
			}
			else {
				char TTSSH_ID[1024], TTSSH_ID_send[1024];
				int TTSSH_ID_send_len;

				// SSH バージョンを teraterm 側にセットする
				// SCP コマンドのため (2008.2.3)
				pvar->cv->isSSH = pvar->protocol_major;

				// 自分自身のバージョンを取得する (2005.3.3)
				_snprintf_s(TTSSH_ID, sizeof(TTSSH_ID), _TRUNCATE,
				            "SSH-%d.%d-TTSSH/%d.%d.%d Win32",
				            pvar->protocol_major, pvar->protocol_minor,
				            TTSSH_VERSION_MAJOR, TTSSH_VERSION_MINOR, TTSSH_VERSION_PATCH);
				pvar->ssh_state.client_ID = _strdup(TTSSH_ID);

				// 送信用（改行あり）
				_snprintf_s(TTSSH_ID_send, sizeof(TTSSH_ID_send), _TRUNCATE,
				            "%s\r\n", TTSSH_ID);
				TTSSH_ID_send_len = strlen(TTSSH_ID_send);

				// for SSH2 KEX
				//   クライアントバージョンの保存
				buffer_clear(pvar->kex->client_version);
				buffer_put(pvar->kex->client_version, TTSSH_ID, strlen(TTSSH_ID));

				//   サーババージョンの保存 (2005.3.9)
				buffer_clear(pvar->kex->server_version);
				buffer_put(pvar->kex->server_version, ID, strlen(ID));

				// サーババージョンのチェック
				server_version_check(pvar);

				if ((pvar->Psend)(pvar->socket, TTSSH_ID_send, TTSSH_ID_send_len, 0) != TTSSH_ID_send_len) {
					UTIL_get_lang_msg("MSG_SSH_SEND_ID_ERROR", pvar,
					                  "An error occurred while sending the SSH ID string.\n"
					                  "The connection will close.");
					notify_fatal_error(pvar, pvar->UIMsg, TRUE);
				} else {
					logprintf(LOG_LEVEL_VERBOSE, "Sent client identification string: %s", pvar->ssh_state.client_ID);

					push_memdump("server ID", NULL, pvar->ssh_state.server_ID, strlen(pvar->ssh_state.server_ID));
					push_memdump("client ID", NULL, pvar->ssh_state.client_ID, strlen(pvar->ssh_state.client_ID));

					// SSHハンドラの登録を行う
					init_protocol(pvar);

					SSH2_dispatch_init(pvar, 1);
					SSH2_dispatch_add_message(SSH2_MSG_KEXINIT);
				}
			}

			return TRUE;
		}
	}
}

static BOOL handle_exit(PTInstVar pvar)
{
	if (grab_payload(pvar, 4)) {
		begin_send_packet(pvar, SSH_CMSG_EXIT_CONFIRMATION, 0);
		finish_send_packet(pvar);
		notify_closed_connection(pvar, "disconnected by server request");
	}
	return TRUE;
}

static BOOL handle_data(PTInstVar pvar)
{
	if (grab_payload_limited(pvar, 4)) {
		pvar->ssh_state.payload_datalen = get_payload_uint32(pvar, 0);
		pvar->ssh_state.payload_datastart = 4;
	}
	return TRUE;
}

static BOOL handle_channel_open(PTInstVar pvar)
{
	unsigned int host_len;
	unsigned int originator_len;

	if ((pvar->ssh_state.
		 server_protocol_flags & SSH_PROTOFLAG_HOST_IN_FWD_OPEN) != 0) {
		if (grab_payload(pvar, 8)
		 && grab_payload(pvar,
		                 8 + (host_len = get_payload_uint32(pvar, 4)))
		 && grab_payload(pvar, originator_len =
		                 get_payload_uint32(pvar, host_len + 12))) {
			int local_port = get_payload_uint32(pvar, 8 + host_len);

			pvar->ssh_state.payload[8 + host_len] = 0;
			FWD_open(pvar, get_payload_uint32(pvar, 0),
			         pvar->ssh_state.payload + 8, local_port,
			         pvar->ssh_state.payload + 16 + host_len,
			         originator_len,
			         NULL);
		}
	} else {
		if (grab_payload(pvar, 8)
		 && grab_payload(pvar,
		                 4 + (host_len = get_payload_uint32(pvar, 4)))) {
			int local_port = get_payload_uint32(pvar, 8 + host_len);

			pvar->ssh_state.payload[8 + host_len] = 0;
			FWD_open(pvar, get_payload_uint32(pvar, 0),
			         pvar->ssh_state.payload + 8, local_port, NULL, 0,
			         NULL);
		}
	}

	return TRUE;
}

static BOOL handle_X11_channel_open(PTInstVar pvar)
{
	unsigned int originator_len;

	if ((pvar->ssh_state.server_protocol_flags & SSH_PROTOFLAG_HOST_IN_FWD_OPEN) != 0) {
		if (grab_payload(pvar, 8)
		 && grab_payload(pvar, originator_len = get_payload_uint32(pvar, 4))) {
			FWD_X11_open(pvar, get_payload_uint32(pvar, 0),
			             pvar->ssh_state.payload + 8, originator_len, NULL);
		}
	} else {
		if (grab_payload(pvar, 4)) {
			FWD_X11_open(pvar, get_payload_uint32(pvar, 0), NULL, 0, NULL);
		}
	}

	return TRUE;
}

static BOOL handle_channel_open_confirmation(PTInstVar pvar)
{
	if (grab_payload(pvar, 8)) {
		FWD_confirmed_open(pvar, get_payload_uint32(pvar, 0),
		                   get_payload_uint32(pvar, 4));
	}
	return FALSE;
}

static BOOL handle_channel_open_failure(PTInstVar pvar)
{
	if (grab_payload(pvar, 4)) {
		FWD_failed_open(pvar, get_payload_uint32(pvar, 0), -1);
	}
	return FALSE;
}

static BOOL handle_channel_data(PTInstVar pvar)
{
	unsigned int len;

	if (grab_payload(pvar, 8)
	 && grab_payload(pvar, len = get_payload_uint32(pvar, 4))) {
		FWDChannel *channel;
		int local_channel_num = get_payload_uint32(pvar, 0);
		if (!FWD_check_local_channel_num(pvar, local_channel_num)) {
			return FALSE;
		}
		channel = pvar->fwd_state.channels + local_channel_num;
		if (channel->type == TYPE_AGENT) {
			SSH_agent_response(pvar, NULL, local_channel_num,
			                   pvar->ssh_state.payload + 8, len);
		}
		else {
			FWD_received_data(pvar, local_channel_num,
			                  pvar->ssh_state.payload + 8, len);
		}
	}
	return TRUE;
}

static BOOL handle_channel_input_eof(PTInstVar pvar)
{
	if (grab_payload(pvar, 4)) {
		int local_channel_num = get_payload_uint32(pvar, 0);
		FWDChannel *channel;
		if (!FWD_check_local_channel_num(pvar, local_channel_num)) {
			return FALSE;
		}
		channel = pvar->fwd_state.channels + local_channel_num;
		if (channel->type == TYPE_AGENT) {
			channel->status |= FWD_CLOSED_REMOTE_IN;
			SSH_channel_input_eof(pvar, channel->remote_num, local_channel_num);
		}
		else {
			FWD_channel_input_eof(pvar, local_channel_num);
		}
	}
	return TRUE;
}

static BOOL handle_channel_output_eof(PTInstVar pvar)
{
	if (grab_payload(pvar, 4)) {
		int local_channel_num = get_payload_uint32(pvar, 0);
		FWDChannel *channel;
		if (!FWD_check_local_channel_num(pvar, local_channel_num)) {
			return FALSE;
		}
		channel = pvar->fwd_state.channels + local_channel_num;
		if (channel->type == TYPE_AGENT) {
			channel->status |= FWD_CLOSED_REMOTE_OUT;
			SSH_channel_output_eof(pvar, channel->remote_num);
			FWD_free_channel(pvar, local_channel_num);
		}
		else {
			FWD_channel_output_eof(pvar, local_channel_num);
		}
	}
	return TRUE;
}

static BOOL handle_agent_open(PTInstVar pvar)
{
	if (grab_payload(pvar, 4)) {
		int remote_id = get_payload_uint32(pvar, 0);
		int local_id;

		if (pvar->agentfwd_enable && FWD_agent_forward_confirm(pvar)) {
			local_id = FWD_agent_open(pvar, remote_id);
			if (local_id == -1) {
				SSH_fail_channel_open(pvar, remote_id);
			}
			else {
				SSH_confirm_channel_open(pvar, remote_id, local_id);
			}
		}
		else {
			SSH_fail_channel_open(pvar, remote_id);
		}
	}
	/*
	else {
		// 通知する相手channelが分からないので何もできない
	}
	*/

	return TRUE;
}



// ハンドリングするメッセージを決定する

#define HANDLE_MESSAGE_MAX 30
static unsigned char handle_messages[HANDLE_MESSAGE_MAX];
static int handle_message_count = 0;
static int handle_message_stage = 0;

void SSH2_dispatch_init(PTInstVar pvar, int stage)
{
	handle_message_count = 0;
	handle_message_stage = stage;

	// DISCONNECTは常に受け入れる
	SSH2_dispatch_add_message(SSH2_MSG_DISCONNECT);

	// Strict KEX が有効、かつ初回の KEX 時は受け入れるメッセージを制限する
	if (pvar->kex->kex_strict && pvar->kex->kex_status == 0) {
		return;
	}

	SSH2_dispatch_add_message(SSH2_MSG_IGNORE);
	SSH2_dispatch_add_message(SSH2_MSG_DEBUG);
	SSH2_dispatch_add_message(SSH2_MSG_UNIMPLEMENTED);
}

int SSH2_dispatch_enabled_check(unsigned char message)
{
	int i;

	for (i = 0 ; i < handle_message_count ; i++) {
		if (handle_messages[i] == message)
			return 1;
	}
	return 0;
}

void SSH2_dispatch_add_message(unsigned char message)
{
	int i;

	if (handle_message_count >= HANDLE_MESSAGE_MAX) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: too many handlers. handlers:%d, max:%d", __FUNCTION__,
			handle_message_count, HANDLE_MESSAGE_MAX);
		return;
	}

	// すでに登録されているメッセージは追加しない
	for (i=0; i<handle_message_count; i++) {
		if (handle_messages[i] == message) {
			return;
		}
	}

	handle_messages[handle_message_count++] = message;
}

void SSH2_dispatch_add_range_message(unsigned char begin, unsigned char end)
{
	unsigned char c;

	for (c = begin ; c <= end ; c++) {
		SSH2_dispatch_add_message(c);
	}
}

void SSH1_handle_packet(PTInstVar pvar, char *data, unsigned int len, unsigned int padding)
{
	unsigned char message = prep_packet_ssh1(pvar, data, len, padding);

	// SSHのメッセージタイプをチェック
	if (message != SSH_MSG_NONE) {
		// メッセージタイプに応じたハンドラを起動
		SSHPacketHandler handler = get_handler(pvar, message);

		if (handler == NULL) {
			char buf[1024];

			UTIL_get_lang_msg("MSG_SSH_UNEXP_MSG_ERROR", pvar, "Unexpected packet type received: %d");
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg, message, handle_message_stage);
			notify_fatal_error(pvar, buf, TRUE);
		} else {
			if (!handler(pvar)) {
				deque_handlers(pvar, message);
			}
		}
	}
}

void SSH2_handle_packet(PTInstVar pvar, char *data, unsigned int len, unsigned int aadlen, unsigned int authlen)
{
	unsigned char message = prep_packet_ssh2(pvar, data, len, aadlen, authlen);

	// SSHのメッセージタイプをチェック
	if (message != SSH_MSG_NONE) {
		// メッセージタイプに応じたハンドラを起動
		SSHPacketHandler handler = get_handler(pvar, message);

		// 想定外のメッセージタイプが到着したらアボートさせる。
		if (!SSH2_dispatch_enabled_check(message) || handler == NULL) {
			char buf[1024];

			UTIL_get_lang_msg("MSG_SSH_UNEXP_MSG2_ERROR", pvar, "Unexpected SSH2 message(%d) on current stage(%d)");
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg, message, handle_message_stage);
			notify_fatal_error(pvar, buf, TRUE);
			return;
		}

		if (handler == NULL) {
			unsigned char *outmsg = begin_send_packet(pvar, SSH2_MSG_UNIMPLEMENTED, 4);

			set_uint32(outmsg, pvar->ssh_state.receiver_sequence_number - 1);
			finish_send_packet(pvar);

			logprintf(LOG_LEVEL_VERBOSE, "%s: SSH2_MSG_UNIMPLEMENTED was sent.", __FUNCTION__);
			/* XXX need to decompress incoming packet, but how? */
		} else {
			if (!handler(pvar)) {
				deque_handlers(pvar, message);
			}
		}
	}
}

static BOOL handle_pty_success(PTInstVar pvar)
{
	FWD_enter_interactive_mode(pvar);
	enque_handler(pvar, SSH_SMSG_EXITSTATUS, handle_exit);
	enque_handler(pvar, SSH_SMSG_STDOUT_DATA, handle_data);
	enque_handler(pvar, SSH_SMSG_STDERR_DATA, handle_data);
	enque_handler(pvar, SSH_MSG_CHANNEL_DATA, handle_channel_data);
	enque_handler(pvar, SSH_MSG_CHANNEL_INPUT_EOF, handle_channel_input_eof);
	enque_handler(pvar, SSH_MSG_CHANNEL_OUTPUT_CLOSED, handle_channel_output_eof);
	enque_handler(pvar, SSH_MSG_PORT_OPEN, handle_channel_open);
	enque_handler(pvar, SSH_SMSG_X11_OPEN, handle_X11_channel_open);
	enque_handler(pvar, SSH_SMSG_AGENT_OPEN, handle_agent_open);
	return FALSE;
}

static BOOL handle_pty_failure(PTInstVar pvar)
{
	UTIL_get_lang_msg("MSG_SSH_ALLOC_TERMINAL_ERROR", pvar,
	                  "The server cannot allocate a pseudo-terminal. "
	                  "You may encounter some problems with the terminal.");
	notify_nonfatal_error(pvar, pvar->UIMsg);
	return handle_pty_success(pvar);
}

static void prep_pty(PTInstVar pvar)
{
	int len = strlen(pvar->ts->TermType);
	unsigned char *outmsg = begin_send_packet(pvar, SSH_CMSG_REQUEST_PTY, 4 + len + 16 + sizeof(ssh_ttymodes));
	static const int msgs[] = { SSH_SMSG_SUCCESS, SSH_SMSG_FAILURE };
	static const SSHPacketHandler handlers[]
	= { handle_pty_success, handle_pty_failure };
	int x, y;

	get_window_pixel_size(pvar, &x, &y);

	set_uint32(outmsg, len);
	memcpy(outmsg + 4, pvar->ts->TermType, len);
	set_uint32(outmsg + 4 + len, pvar->ssh_state.win_rows);
	set_uint32(outmsg + 4 + len + 4, pvar->ssh_state.win_cols);
	set_uint32(outmsg + 4 + len + 8, x);
	set_uint32(outmsg + 4 + len + 12, y);
	memcpy(outmsg + 4 + len + 16, ssh_ttymodes, sizeof(ssh_ttymodes));
	finish_send_packet(pvar);

	enque_handlers(pvar, 2, msgs, handlers);

	begin_send_packet(pvar, SSH_CMSG_EXEC_SHELL, 0);
	finish_send_packet(pvar);
}

static BOOL handle_agent_request_success(PTInstVar pvar)
{
	pvar->agentfwd_enable = TRUE;
	prep_pty(pvar);
	return FALSE;
}

static BOOL handle_agent_request_failure(PTInstVar pvar)
{
	prep_pty(pvar);
	return FALSE;
}

static void prep_agent_request(PTInstVar pvar)
{
	static const int msgs[] = { SSH_SMSG_SUCCESS, SSH_SMSG_FAILURE };
	static const SSHPacketHandler handlers[] = { handle_agent_request_success, handle_agent_request_failure };

	enque_handlers(pvar, 2, msgs, handlers);

	begin_send_packet(pvar, SSH_CMSG_AGENT_REQUEST_FORWARDING, 0);
	finish_send_packet(pvar);
}

static void prep_forwarding(PTInstVar pvar)
{
	FWD_prep_forwarding(pvar);

	if (pvar->session_settings.ForwardAgent) {
		prep_agent_request(pvar);
	}
	else {
		prep_pty(pvar);
	}
}

//
//
// (2005.7.10 yutaka)
static void enable_send_compression(PTInstVar pvar)
{
	static int initialize = 0;

	if (initialize) {
		deflateEnd(&pvar->ssh_state.compress_stream);
	}
	initialize = 1;

	pvar->ssh_state.compress_stream.zalloc = NULL;
	pvar->ssh_state.compress_stream.zfree = NULL;
	pvar->ssh_state.compress_stream.opaque = NULL;
	if (deflateInit(&pvar->ssh_state.compress_stream, pvar->ssh_state.compression_level) != Z_OK) {
		UTIL_get_lang_msg("MSG_SSH_SETUP_COMP_ERROR", pvar,
		                  "An error occurred while setting up compression.\n"
		                  "The connection will close.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		return;
	} else {
		// SSH2では圧縮・展開処理をSSH1とは別に行うので、下記フラグは落としておく。(2005.7.9 yutaka)
		if (SSHv2(pvar)) {
			pvar->ssh_state.compressing = FALSE;
		} else {
			pvar->ssh_state.compressing = TRUE;
		}
	}
}

static void enable_recv_compression(PTInstVar pvar)
{
	static int initialize = 0;

	if (initialize) {
		deflateEnd(&pvar->ssh_state.decompress_stream);
	}
	initialize = 1;

	pvar->ssh_state.decompress_stream.zalloc = NULL;
	pvar->ssh_state.decompress_stream.zfree = NULL;
	pvar->ssh_state.decompress_stream.opaque = NULL;
	if (inflateInit(&pvar->ssh_state.decompress_stream) != Z_OK) {
		deflateEnd(&pvar->ssh_state.compress_stream);
		UTIL_get_lang_msg("MSG_SSH_SETUP_COMP_ERROR", pvar,
		                  "An error occurred while setting up compression.\n"
		                  "The connection will close.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		return;
	} else {
		// SSH2では圧縮・展開処理をSSH1とは別に行うので、下記フラグは落としておく。(2005.7.9 yutaka)
		if (SSHv2(pvar)) {
			pvar->ssh_state.decompressing = FALSE;
		} else {
			pvar->ssh_state.decompressing = TRUE;
		}

		buf_ensure_size(&pvar->ssh_state.postdecompress_inbuf, &pvar->ssh_state.postdecompress_inbuflen, 1000);
	}
}

static void enable_compression(PTInstVar pvar)
{
	enable_send_compression(pvar);
	enable_recv_compression(pvar);

	// SSH2では圧縮・展開処理をSSH1とは別に行うので、下記フラグは落としておく。(2005.7.9 yutaka)
	if (SSHv2(pvar)) {
		pvar->ssh_state.compressing = FALSE;
		pvar->ssh_state.decompressing = FALSE;
	}
}

static BOOL handle_enable_compression(PTInstVar pvar)
{
	enable_compression(pvar);
	prep_forwarding(pvar);
	return FALSE;
}

static BOOL handle_disable_compression(PTInstVar pvar)
{
	prep_forwarding(pvar);
	return FALSE;
}

static void prep_compression(PTInstVar pvar)
{
	if (pvar->session_settings.CompressionLevel > 0) {
		// added if statement (2005.7.10 yutaka)
		if (SSHv1(pvar)) {
			static const int msgs[] = { SSH_SMSG_SUCCESS, SSH_SMSG_FAILURE };
			static const SSHPacketHandler handlers[] = { handle_enable_compression, handle_disable_compression };

			unsigned char *outmsg = begin_send_packet(pvar, SSH_CMSG_REQUEST_COMPRESSION, 4);

			set_uint32(outmsg, pvar->session_settings.CompressionLevel);
			finish_send_packet(pvar);

			enque_handlers(pvar, 2, msgs, handlers);
		}

		pvar->ssh_state.compression_level = pvar->session_settings.CompressionLevel;

	} else {
		// added if statement (2005.7.10 yutaka)
		if (SSHv1(pvar)) {
			prep_forwarding(pvar);
		}
	}
}

static void enque_simple_auth_handlers(PTInstVar pvar)
{
	static const int msgs[] = { SSH_SMSG_SUCCESS, SSH_SMSG_FAILURE };
	static const SSHPacketHandler handlers[] = { handle_auth_success, handle_auth_failure };

	enque_handlers(pvar, 2, msgs, handlers);
}

static BOOL handle_rsa_challenge(PTInstVar pvar)
{
	unsigned int challenge_bytes;

	if (!grab_payload(pvar, 2)) {
		return FALSE;
	}

	challenge_bytes = get_mpint_len(pvar, 0);

	if (grab_payload(pvar, challenge_bytes)) {
		unsigned char *outmsg = begin_send_packet(pvar, SSH_CMSG_AUTH_RSA_RESPONSE, 16);

		// rhosts認証(SSH1)ができるように SSH_AUTH_RHOSTS_RSA を条件に追加する。
		if (pvar->auth_state.cur_cred.method == SSH_AUTH_RSA ||
			pvar->auth_state.cur_cred.method == SSH_AUTH_RHOSTS_RSA
			) {
			if (CRYPT_generate_RSA_challenge_response
				(pvar, pvar->ssh_state.payload + 2, challenge_bytes, outmsg)) {

				// セッション複製時にパスワードを使い回したいので、ここでのリソース解放はやめる。
				// socket close時にもこの関数は呼ばれているので、たぶん問題ない。(2005.4.8 yutaka)
				//AUTH_destroy_cur_cred(pvar);

				finish_send_packet(pvar);

				enque_simple_auth_handlers(pvar);
			} else {
				UTIL_get_lang_msg("MSG_SSH_DECRYPT_RSA_ERROR", pvar,
								  "An error occurred while decrypting the RSA challenge.\n"
								  "Perhaps the key file is corrupted.");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			}
		}
		else if (pvar->auth_state.cur_cred.method == SSH_AUTH_PAGEANT) {
			int server_key_bits;
			int host_key_bits;
			int server_key_bytes;
			int host_key_bytes;
			int session_buf_len;
			char *session_buf;
			unsigned char session_id[16];

			unsigned char *hash;
			int pubkeylen, hashlen;
			BIGNUM *server_n, *host_n;

			RSA_get0_key(pvar->crypt_state.server_key.RSA_key, &server_n, NULL, NULL);
			RSA_get0_key(pvar->crypt_state.host_key.RSA_key, &host_n, NULL, NULL);
			server_key_bits = BN_num_bits(server_n);
			host_key_bits = BN_num_bits(host_n);
			server_key_bytes = (server_key_bits + 7) / 8;
			host_key_bytes = (host_key_bits + 7) / 8;
			session_buf_len = server_key_bytes + host_key_bytes + 8;
			session_buf = (char *) malloc(session_buf_len);

			/* Pageant にハッシュを計算してもらう */
			// 公開鍵の長さ
			pubkeylen = putty_get_ssh1_keylen(pvar->pageant_curkey, pvar->pageant_keylistlen);
			// セッションIDを作成
			BN_bn2bin(host_n, session_buf);
			BN_bn2bin(server_n, session_buf + host_key_bytes);
			memcpy(session_buf + server_key_bytes + host_key_bytes, pvar->crypt_state.server_cookie, 8);
			MD5(session_buf, session_buf_len, session_id);
			// ハッシュを受け取る
			hash = putty_hash_ssh1_challenge(pvar->pageant_curkey,
			                                 pubkeylen,
			                                 pvar->ssh_state.payload,
			                                 challenge_bytes + 2,
			                                 session_id,
			                                 &hashlen);

			// ハッシュを送信
			memcpy(outmsg, hash, 16);
			free(hash);

			finish_send_packet(pvar);

			enque_simple_auth_handlers(pvar);
		}
	}

	return FALSE;
}

static void try_send_credentials(PTInstVar pvar)
{
	BIGNUM *e, *n;

	if ((pvar->ssh_state.status_flags & STATUS_DONT_SEND_CREDENTIALS) == 0) {
		AUTHCred *cred = AUTH_get_cur_cred(pvar);
		static const int RSA_msgs[] =
			{ SSH_SMSG_AUTH_RSA_CHALLENGE, SSH_SMSG_FAILURE };
		static const SSHPacketHandler RSA_handlers[]
		= { handle_rsa_challenge, handle_rsa_auth_refused };
		static const int TIS_msgs[] =
			{ SSH_SMSG_AUTH_TIS_CHALLENGE, SSH_SMSG_FAILURE };
		static const SSHPacketHandler TIS_handlers[]
		= { handle_TIS_challenge, handle_auth_failure };

		// SSH2の場合は以下の処理をスキップ
		if (SSHv2(pvar))
			goto skip_ssh2;

		switch (cred->method) {
		case SSH_AUTH_NONE:
			return;
		case SSH_AUTH_PASSWORD:{
				int len = strlen(cred->password);
				unsigned char *outmsg =
					begin_send_packet(pvar, SSH_CMSG_AUTH_PASSWORD,
					                  4 + len);

				logputs(LOG_LEVEL_VERBOSE, "Trying PASSWORD authentication...");

				set_uint32(outmsg, len);
				memcpy(outmsg + 4, cred->password, len);

				// セッション複製時にパスワードを使い回したいので、ここでのリソース解放はやめる。
				// socket close時にもこの関数は呼ばれているので、たぶん問題ない。(2005.4.8 yutaka)
				//AUTH_destroy_cur_cred(pvar);

				enque_simple_auth_handlers(pvar);
				break;
			}
		case SSH_AUTH_RHOSTS:{
				int len = strlen(cred->rhosts_client_user);
				unsigned char *outmsg =
					begin_send_packet(pvar, SSH_CMSG_AUTH_RHOSTS, 4 + len);

				logputs(LOG_LEVEL_VERBOSE, "Trying RHOSTS authentication...");

				set_uint32(outmsg, len);
				memcpy(outmsg + 4, cred->rhosts_client_user, len);
				AUTH_destroy_cur_cred(pvar);
				enque_simple_auth_handlers(pvar);
				break;
			}
		case SSH_AUTH_RSA:{
				int len;
				unsigned char *outmsg;

				RSA_get0_key(cred->key_pair->rsa, &n, NULL, NULL);
				len = BN_num_bytes(n);
				outmsg = begin_send_packet(pvar, SSH_CMSG_AUTH_RSA, 2 + len);

				logputs(LOG_LEVEL_VERBOSE, "Trying RSA authentication...");

				set_ushort16_MSBfirst(outmsg, len * 8);
				BN_bn2bin(n, outmsg + 2);
				/* don't destroy the current credentials yet */
				enque_handlers(pvar, 2, RSA_msgs, RSA_handlers);
				break;
			}
		case SSH_AUTH_RHOSTS_RSA:{
				int mod_len;
				int name_len;
				int exp_len;
				int index;
				unsigned char *outmsg;

				RSA_get0_key(cred->key_pair->rsa, &n, &e, NULL);
				mod_len = BN_num_bytes(n);
				name_len = strlen(cred->rhosts_client_user);
				exp_len = BN_num_bytes(e);
				outmsg = begin_send_packet(pvar, SSH_CMSG_AUTH_RHOSTS_RSA,
					                       12 + mod_len + name_len + exp_len);

				logputs(LOG_LEVEL_VERBOSE, "Trying RHOSTS+RSA authentication...");

				set_uint32(outmsg, name_len);
				memcpy(outmsg + 4, cred->rhosts_client_user, name_len);
				index = 4 + name_len;

				set_uint32(outmsg + index, 8 * mod_len);
				set_ushort16_MSBfirst(outmsg + index + 4, 8 * exp_len);
				BN_bn2bin(e, outmsg + index + 6);
				index += 6 + exp_len;

				set_ushort16_MSBfirst(outmsg + index, 8 * mod_len);
				BN_bn2bin(n, outmsg + index + 2);
				/* don't destroy the current credentials yet */
				enque_handlers(pvar, 2, RSA_msgs, RSA_handlers);
				break;
			}
		case SSH_AUTH_PAGEANT:{
				unsigned char *outmsg;
				unsigned char *pubkey;
				int len, bn_bytes;

				if (pvar->pageant_keycurrent != 0) {
					// 直前の鍵をスキップ
					pvar->pageant_curkey += 4;
					len = get_ushort16_MSBfirst(pvar->pageant_curkey);
					bn_bytes = (len + 7) / 8;
					pvar->pageant_curkey += 2 + bn_bytes;
					len = get_ushort16_MSBfirst(pvar->pageant_curkey);
					bn_bytes = (len + 7) / 8;
					pvar->pageant_curkey += 2 + bn_bytes;
					// 直前の鍵のコメントをスキップ
					len = get_uint32_MSBfirst(pvar->pageant_curkey);
					pvar->pageant_curkey += 4 + len;
					// 次の鍵の位置へ来る
				}
				pubkey = pvar->pageant_curkey + 4;
				len = get_ushort16_MSBfirst(pubkey);
				bn_bytes = (len + 7) / 8;
				pubkey += 2 + bn_bytes;
				len = get_ushort16_MSBfirst(pubkey);
				bn_bytes = (len + 7) / 8;
				pubkey += 2;
				outmsg = begin_send_packet(pvar, SSH_CMSG_AUTH_RSA, 2 + bn_bytes);

				logputs(LOG_LEVEL_VERBOSE, "Trying RSA authentication...");

				set_ushort16_MSBfirst(outmsg, bn_bytes * 8);
				memcpy(outmsg + 2, pubkey, bn_bytes);
				/* don't destroy the current credentials yet */

				pvar->pageant_keycurrent++;

				enque_handlers(pvar, 2, RSA_msgs, RSA_handlers);
				break;
			}
		case SSH_AUTH_TIS:{
				if (cred->password == NULL) {
					unsigned char *outmsg =
						begin_send_packet(pvar, SSH_CMSG_AUTH_TIS, 0);

					logputs(LOG_LEVEL_VERBOSE, "Trying TIS authentication...");
					enque_handlers(pvar, 2, TIS_msgs, TIS_handlers);
				} else {
					int len = strlen(cred->password);
					unsigned char *outmsg =
						begin_send_packet(pvar, SSH_CMSG_AUTH_TIS_RESPONSE,
						                  4 + len);

					logputs(LOG_LEVEL_VERBOSE, "Sending TIS response");

					set_uint32(outmsg, len);
					memcpy(outmsg + 4, cred->password, len);
					enque_simple_auth_handlers(pvar);
				}

				AUTH_destroy_cur_cred(pvar);
				break;
			}
		default:
			UTIL_get_lang_msg("MSG_SSH_UNSUPPORT_AUTH_METHOD_ERROR", pvar,
			                  "Internal error: unsupported authentication method");
			notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			return;
		}

		finish_send_packet(pvar);

skip_ssh2:;
		destroy_packet_buf(pvar);

		pvar->ssh_state.status_flags |= STATUS_DONT_SEND_CREDENTIALS;
	}
}

static void try_send_user_name(PTInstVar pvar)
{
	if ((pvar->ssh_state.status_flags & STATUS_DONT_SEND_USER_NAME) == 0) {
		char *username = AUTH_get_user_name(pvar);

		if (username != NULL) {
			int len = strlen(username);
			unsigned char *outmsg =
				begin_send_packet(pvar, SSH_CMSG_USER, 4 + len);
			static const int msgs[] =
				{ SSH_SMSG_SUCCESS, SSH_SMSG_FAILURE };
			static const SSHPacketHandler handlers[]
			= { handle_noauth_success, handle_auth_required };

			set_uint32(outmsg, len);
			memcpy(outmsg + 4, username, len);
			finish_send_packet(pvar);

			pvar->ssh_state.status_flags |= STATUS_DONT_SEND_USER_NAME;

			logprintf(LOG_LEVEL_VERBOSE, "Sending user name: %s", username);

			enque_handlers(pvar, 2, msgs, handlers);
		}
	}
}

static void send_session_key(PTInstVar pvar)
{
	int encrypted_session_key_len;
	unsigned char *outmsg;

	if (SSHv1(pvar)) {
		encrypted_session_key_len =
			CRYPT_get_encrypted_session_key_len(pvar);
	}

	if (!CRYPT_choose_ciphers(pvar))
		return;

	if (SSHv1(pvar)) {
		outmsg =
			begin_send_packet(pvar, SSH_CMSG_SESSION_KEY,
			                  15 + encrypted_session_key_len);
		outmsg[0] = (unsigned char) CRYPT_get_sender_cipher(pvar);
		memcpy(outmsg + 1, CRYPT_get_server_cookie(pvar), 8);	/* antispoofing cookie */
		outmsg[9] = (unsigned char) (encrypted_session_key_len >> 5);
		outmsg[10] = (unsigned char) (encrypted_session_key_len << 3);
		if (!CRYPT_choose_session_key(pvar, outmsg + 11))
			return;
		set_uint32(outmsg + 11 + encrypted_session_key_len,
		           SSH_PROTOFLAG_SCREEN_NUMBER |
		           SSH_PROTOFLAG_HOST_IN_FWD_OPEN);
		finish_send_packet(pvar);
	}

	if (!CRYPT_start_encryption(pvar, 1, 1))
		return;
	notify_established_secure_connection(pvar);

	if (SSHv1(pvar)) {
		enque_handler(pvar, SSH_SMSG_SUCCESS, handle_crypt_success);
	}

	pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_USER_NAME;

	if (SSHv1(pvar)) {
		try_send_user_name(pvar);
	}
}

/*************************
   END of message handlers
   ************************/

void SSH_init(PTInstVar pvar)
{
	int i;

	buf_create(&pvar->ssh_state.outbuf, &pvar->ssh_state.outbuflen);
	buf_create(&pvar->ssh_state.precompress_outbuf,
	           &pvar->ssh_state.precompress_outbuflen);
	buf_create(&pvar->ssh_state.postdecompress_inbuf,
	           &pvar->ssh_state.postdecompress_inbuflen);
	pvar->ssh_state.payload = NULL;
	pvar->ssh_state.compressing = FALSE;
	pvar->ssh_state.decompressing = FALSE;
	pvar->ssh_state.status_flags =
		STATUS_DONT_SEND_USER_NAME | STATUS_DONT_SEND_CREDENTIALS;
	pvar->ssh_state.payload_datalen = 0;
	pvar->ssh_state.hostname = NULL;
	pvar->ssh_state.server_ID = NULL;
	pvar->ssh_state.client_ID = NULL;
	pvar->ssh_state.receiver_sequence_number = 0;
	pvar->ssh_state.sender_sequence_number = 0;
	for (i = 0; i < NUM_ELEM(pvar->ssh_state.packet_handlers); i++) {
		pvar->ssh_state.packet_handlers[i] = NULL;
	}

	// for SSH2
	memset(pvar->ssh2_keys, 0, sizeof(pvar->ssh2_keys));
	pvar->userauth_success = 0;
	pvar->shell_id = SSH_CHANNEL_INVALID;
	pvar->session_nego_status = 0;
	pvar->settings.ssh_protocol_version = 2;  // SSH2(default)
	pvar->kex = kex_new();
	pvar->kex->kex_status = 0;
	pvar->kex->server_sig_algs = NULL;
	pvar->kex->kex_strict = FALSE;
	pvar->ssh2_autologin = 0;  // autologin disabled(default)
	pvar->ask4passwd = 0; // disabled(default)
	pvar->userauth_retry_count = 0;
	pvar->decomp_buffer = NULL;
	pvar->authbanner_buffer = NULL;
	pvar->ssh2_authlist = NULL;
	pvar->tryed_ssh2_authlist = FALSE;
	pvar->agentfwd_enable = FALSE;
	pvar->use_subsystem = FALSE;
	pvar->nosession = FALSE;
	pvar->userauth_inforeq_num = 0;
	pvar->userauth_inforeq_index = 0;
	pvar->userauth_inforeq_prompts = NULL;
	pvar->userauth_infores = NULL;
}

void SSH_open(PTInstVar pvar)
{
	pvar->ssh_state.hostname = ToU8W(pvar->ts->HostNameW);
	pvar->ssh_state.tcpport  = pvar->ts->TCPPort;
	pvar->ssh_state.win_cols = pvar->ts->TerminalWidth;
	pvar->ssh_state.win_rows = pvar->ts->TerminalHeight;
}

void SSH_notify_disconnecting(PTInstVar pvar, char *reason)
{
	if (SSHv1(pvar)) {
		int len = reason == NULL ? 0 : strlen(reason);
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_MSG_DISCONNECT, len + 4);

		set_uint32(outmsg, len);
		if (reason != NULL) {
			memcpy(outmsg + 4, reason, len);
		}
		finish_send_packet(pvar);

	} else { // for SSH2(yutaka)
		buffer_t *msg;
		unsigned char *outmsg;
		char *s;
		int len;

		// SSH2 serverにdisconnectを伝える
		msg = buffer_init();
		if (msg == NULL) {
			// TODO: error check
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			goto out;
		}
		s = "";
		if (buffer_put_int(msg, SSH2_DISCONNECT_BY_APPLICATION) != 0 ||
		    buffer_put_string(msg, reason, strlen(reason)) != 0 ||
		    buffer_put_string(msg, s, strlen(s)) != 0) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer put error", __FUNCTION__);
			goto out;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_DISCONNECT, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_DISCONNECT was sent at SSH_notify_disconnecting().");

out:
		buffer_free(msg);
	}
}

void ssh2_finish_encryption_setup(PTInstVar pvar)
{
	notify_established_secure_connection(pvar);
	pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_USER_NAME;
}

void SSH_notify_host_OK(PTInstVar pvar)
{
	if ((pvar->ssh_state.status_flags & STATUS_HOST_OK) == 0) {
		pvar->ssh_state.status_flags |= STATUS_HOST_OK;

		if (SSHv1(pvar)) {
			send_session_key(pvar);
			// ユーザ認証を行ってよいタイミングになってから、認証ダイアログを出現させる。
			// STATUS_HOST_OKが立ち、STATUS_DONT_SEND_USER_NAMEが落ちていないと、
			// 認証ダイアログは実質使えないので、このタイミングで問題ない。
			AUTH_advance_to_next_cred(pvar);
		}
	}

	if (SSHv2(pvar)) {
		// SSH2_MSG_NEWKEYS が未送信ならば送る
		if ((pvar->kex->kex_status & KEX_FLAG_NEWKEYS_SENT) == 0) {
			ssh2_send_newkeys(pvar);
		}
	}
}

static void get_window_pixel_size(PTInstVar pvar, int *x, int *y)
{
	RECT r;

	if (pvar->cv->HWin && GetWindowRect(pvar->cv->HWin, &r)) {
		*x = r.right - r.left;
		*y = r.bottom - r.top;
	}
	else {
		*x = 0;
		*y = 0;
	}

	return;
}

void SSH_notify_win_size(PTInstVar pvar, int cols, int rows)
{
	int x, y;

	pvar->ssh_state.win_cols = cols;
	pvar->ssh_state.win_rows = rows;

	get_window_pixel_size(pvar, &x, &y);

	if (SSHv1(pvar)) {
		if (get_handler(pvar, SSH_SMSG_STDOUT_DATA) == handle_data) {
			unsigned char *outmsg =
				begin_send_packet(pvar, SSH_CMSG_WINDOW_SIZE, 16);

			set_uint32(outmsg, rows);     // window height (characters)
			set_uint32(outmsg + 4, cols); // window width  (characters)
			set_uint32(outmsg + 8, x);    // window width  (pixels)
			set_uint32(outmsg + 12, y);   // window height (pixels)
			finish_send_packet(pvar);
			logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH_CMSG_WINDOW_SIZE. "
			          "cols: %d, rows: %d, x: %d, y: %d", __FUNCTION__, cols, rows, x, y);
		}

	} else if (SSHv2(pvar)) {
		// ターミナルサイズ変更通知の追加 (2005.1.4 yutaka)
		// SSH2かどうかのチェックも行う。(2005.1.5 yutaka)
		buffer_t *msg;
		char *req_type = "window-change";
		unsigned char *outmsg;
		int len;
		Channel_t *c;

		c = ssh2_channel_lookup(pvar->shell_id);
		if (c == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: shell channel not found.", __FUNCTION__);
			return;
		}
		if (c->remote_id == SSH_CHANNEL_INVALID) {
			// この状況は認証完了直後にウィンドウサイズを変更すると発生する。
			// まだシェルのチャネルに対する SSH_MSG_OPEN_CONFIRMATION を受けていないので、
			// 相手側のチャネル番号が判らないので window-change メッセージは送らない。
			logprintf(LOG_LEVEL_WARNING, "%s: remote shell channel number is unknown.", __FUNCTION__);
			return;
		}

		msg = buffer_init();
		if (msg == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}
		if (buffer_put_int(msg, c->remote_id) != 0 ||
		    buffer_put_string(msg, req_type, strlen(req_type)) != 0 ||
		    buffer_put_char(msg, 0) != 0 ||   // want_reply
		    buffer_put_int(msg, cols) != 0 || // columns
		    buffer_put_int(msg, rows) != 0 || // lines
		    buffer_put_int(msg, x) != 0 ||    // window width (pixel):
		    buffer_put_int(msg, y) != 0) {    // window height (pixel):
			logprintf(LOG_LEVEL_ERROR, "%s: buffer put error", __FUNCTION__);
			return;
		}
		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_REQUEST, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH2_MSG_CHANNEL_REQUEST. "
		          "local: %d, remote: %d, request-type: %s, cols: %d, rows: %d, x: %d, y: %d", __FUNCTION__,
		          c->self_id, c->remote_id, req_type, cols, rows, x, y);

	} else {
		// SSHでない場合は何もしない。
	}
}

// ブレーク信号を送る -- RFC 4335
// OpenSSH の"~B"に相当する。
// (2010.9.27 yutaka)
int SSH_notify_break_signal(PTInstVar pvar)
{
	int ret = 0;

	if (SSHv2(pvar)) { // SSH2 のみ対応
		buffer_t *msg;
		char *req_type = "break";
		unsigned char *outmsg;
		int len;
		Channel_t *c;

		c = ssh2_channel_lookup(pvar->shell_id);
		if (c == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: shell channel not found.", __FUNCTION__);
			goto error;
		}
		if (c->remote_id == SSH_CHANNEL_INVALID) {
			// 認証直後に send break を行うと発生する
			// まだシェルのチャネルに対する SSH_MSG_OPEN_CONFIRMATION を受けていないので、
			// 相手側のチャネル番号が判らないので break メッセージは送らない。
			logprintf(LOG_LEVEL_WARNING, "%s: remote shell channel number is unknown.", __FUNCTION__);
			goto error;
		}

		msg = buffer_init();
		if (msg == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			goto error;
		}
		if (buffer_put_int(msg, c->remote_id) != 0 ||
		    buffer_put_string(msg, req_type, strlen(req_type)) != 0 ||
		    buffer_put_char(msg, 0) != 0 ||   // want_reply
		    buffer_put_int(msg, 1000) != 0) { // break-length (msec)
			logprintf(LOG_LEVEL_ERROR, "%s: buffer put error", __FUNCTION__);
			goto error;
		}
		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_REQUEST, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH2_MSG_CHANNEL_REQUEST. "
		          "local: %d, remote: %d, request-type: %s, break-length: %d", __FUNCTION__,
		          c->self_id, c->remote_id, req_type, 1000);

		ret = 1;
	}

error:
	return (ret);
}

unsigned int SSH_get_min_packet_size(PTInstVar pvar)
{
	if (SSHv1(pvar)) {
		return 12;
	} else {
		return max(16, CRYPT_get_decryption_block_size(pvar));
	}
}

/* data is guaranteed to be at least SSH_get_min_packet_size bytes long
   at least 5 bytes must be decrypted
   戻り値: TRUE で成功、FALSE で失敗 (エラーは通知済み) */
BOOL SSH_predecrypt_packet(PTInstVar pvar, char *data)
{
	if (SSHv2(pvar)) {
		return CRYPT_decrypt(pvar, data, get_predecryption_amount(pvar));
	}
	return TRUE;
}

unsigned int SSH_get_clear_MAC_size(PTInstVar pvar)
{
	if (SSHv1(pvar)) {
		return 0;
	} else {
		return CRYPT_get_receiver_MAC_size(pvar);
	}
}

unsigned int SSH_get_authdata_size(PTInstVar pvar, int direction)
{
	if (SSHv1(pvar)) {
		return 0;
	}
	else {
		struct Mac *mac = &pvar->ssh2_keys[direction].mac;
		struct Enc *enc = &pvar->ssh2_keys[direction].enc;

		if (enc && enc->auth_len > 0) {
			// AEAD
			return enc->auth_len;
		}
		else if (mac && mac->enabled) {
			return mac->mac_len;
		}
		else {
			return 0;
		}
	}
}

void SSH_notify_user_name(PTInstVar pvar)
{
	try_send_user_name(pvar);
}

void SSH_notify_cred(PTInstVar pvar)
{
	try_send_credentials(pvar);
}

void SSH_send(PTInstVar pvar, unsigned char const *buf, unsigned int buflen)
{
	// RAWパケットダンプを追加 (2008.8.15 yutaka)
	if (LogLevel(pvar, LOG_LEVEL_SSHDUMP)) {
		init_memdump();
		push_memdump("SSH sending packet", "SSH_send", (char *)buf, buflen);
	}

	if (SSHv1(pvar)) {
		if (get_handler(pvar, SSH_SMSG_STDOUT_DATA) != handle_data) {
			return;
		}

		while (buflen > 0) {
			int len =
				buflen >
				SSH_MAX_SEND_PACKET_SIZE ? SSH_MAX_SEND_PACKET_SIZE : buflen;
			unsigned char *outmsg =
				begin_send_packet(pvar, SSH_CMSG_STDIN_DATA, 4 + len);

			set_uint32(outmsg, len);

			if (pvar->ssh_state.compressing) {
				buf_ensure_size(&pvar->ssh_state.outbuf,
				                &pvar->ssh_state.outbuflen,
				                len + (len >> 6) + 50);
				pvar->ssh_state.compress_stream.next_in =
					pvar->ssh_state.precompress_outbuf;
				pvar->ssh_state.compress_stream.avail_in = 5;
				pvar->ssh_state.compress_stream.next_out =
					pvar->ssh_state.outbuf + 12;
				pvar->ssh_state.compress_stream.avail_out =
					pvar->ssh_state.outbuflen - 12;

				if (deflate(&pvar->ssh_state.compress_stream, Z_NO_FLUSH) != Z_OK) {
					UTIL_get_lang_msg("MSG_SSH_COMP_ERROR", pvar,
									  "Error compressing packet data");
					notify_fatal_error(pvar, pvar->UIMsg, TRUE);
					return;
				}

				pvar->ssh_state.compress_stream.next_in =
					(unsigned char *) buf;
				pvar->ssh_state.compress_stream.avail_in = len;

				if (deflate(&pvar->ssh_state.compress_stream, Z_SYNC_FLUSH) != Z_OK) {
					UTIL_get_lang_msg("MSG_SSH_COMP_ERROR", pvar,
					                  "Error compressing packet data");
					notify_fatal_error(pvar, pvar->UIMsg, TRUE);
					return;
				}
			} else {
				memcpy(outmsg + 4, buf, len);
			}

			finish_send_packet_special(pvar, 1);

			buflen -= len;
			buf += len;
		}

	} else { // for SSH2(yutaka)
		Channel_t *c = ssh2_channel_lookup(pvar->shell_id);
		if (c == NULL || c->remote_id == SSH_CHANNEL_INVALID) {
			logprintf(LOG_LEVEL_ERROR, "%s: shell channel not found.", __FUNCTION__);
		}
		else {
			SSH2_send_channel_data(pvar, c, (unsigned char *)buf, buflen, 0);
		}
	}

}

int SSH_extract_payload(PTInstVar pvar, unsigned char *dest, int len)
{
	int num_bytes = pvar->ssh_state.payload_datalen;

	if (num_bytes > len) {
		num_bytes = len;
	}

	if (!pvar->ssh_state.decompressing) {
		memcpy(dest,
		       pvar->ssh_state.payload + pvar->ssh_state.payload_datastart,
		       num_bytes);
		pvar->ssh_state.payload_datastart += num_bytes;
	} else if (num_bytes > 0) {
		pvar->ssh_state.decompress_stream.next_out = dest;
		pvar->ssh_state.decompress_stream.avail_out = num_bytes;

		if (inflate(&pvar->ssh_state.decompress_stream, Z_SYNC_FLUSH) != Z_OK) {
			UTIL_get_lang_msg("MSG_SSH_INVALID_COMPDATA_ERROR", pvar,
			                  "Invalid compressed data in received packet");
			notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			return 0;
		}
	}

	pvar->ssh_state.payload_datalen -= num_bytes;

	return num_bytes;
}

void SSH_get_compression_info(PTInstVar pvar, char *dest, int len)
{
	char buf[1024];
	char buf2[1024];

	if (pvar->ssh_state.compressing || // SSH1
		pvar->kex->ctos_compression == COMP_ZLIB || // SSH2
		pvar->kex->ctos_compression == COMP_DELAYED && pvar->userauth_success) { // SSH2 compression delayed
		unsigned long total_in = pvar->ssh_state.compress_stream.total_in;
		unsigned long total_out =
			pvar->ssh_state.compress_stream.total_out;

		if (total_out > 0) {
			UTIL_get_lang_msgU8("DLG_ABOUT_COMP_INFO", pvar,
			                    "level %d; ratio %.1f (%ld:%ld)");
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg,
			            pvar->ssh_state.compression_level,
			            ((double) total_in) / total_out, total_in,
			            total_out);
		} else {
			UTIL_get_lang_msgU8("DLG_ABOUT_COMP_INFO2", pvar, "level %d");
			_snprintf_s(buf, sizeof(buf), _TRUNCATE, pvar->UIMsg,
			            pvar->ssh_state.compression_level);
		}
	} else {
		UTIL_get_lang_msgU8("DLG_ABOUT_COMP_NONE", pvar, "none");
		strncpy_s(buf, sizeof(buf), pvar->UIMsg, _TRUNCATE);
	}

	if (pvar->ssh_state.decompressing || // SSH1
		pvar->kex->stoc_compression == COMP_ZLIB || // SSH2
		pvar->kex->stoc_compression == COMP_DELAYED && pvar->userauth_success) { // SSH2 compression delayed
		unsigned long total_in =
			pvar->ssh_state.decompress_stream.total_in;
		unsigned long total_out =
			pvar->ssh_state.decompress_stream.total_out;

		if (total_in > 0) {
			UTIL_get_lang_msgU8("DLG_ABOUT_COMP_INFO", pvar,
			                    "level %d; ratio %.1f (%ld:%ld)");
			_snprintf_s(buf2, sizeof(buf2), _TRUNCATE, pvar->UIMsg,
			            pvar->ssh_state.compression_level,
			            ((double) total_out) / total_in, total_out,
			            total_in);
		} else {
			UTIL_get_lang_msgU8("DLG_ABOUT_COMP_INFO2", pvar, "level %d");
			_snprintf_s(buf2, sizeof(buf2), _TRUNCATE, pvar->UIMsg,
			            pvar->ssh_state.compression_level);
		}
	} else {
		UTIL_get_lang_msgU8("DLG_ABOUT_COMP_NONE", pvar, "none");
		strncpy_s(buf2, sizeof(buf2), pvar->UIMsg, _TRUNCATE);
	}

	UTIL_get_lang_msgU8("DLG_ABOUT_COMP_UPDOWN", pvar,
	                    "Upstream %s; Downstream %s");
	_snprintf_s(dest, len, _TRUNCATE, pvar->UIMsg, buf, buf2);
}

void SSH_get_server_ID_info(PTInstVar pvar, char *dest, int len)
{
	strncpy_s(dest, len,
	          pvar->ssh_state.server_ID == NULL ? "Unknown"
	                                            : pvar->ssh_state.server_ID,
	          _TRUNCATE);
}

void SSH_get_client_ID_info(PTInstVar pvar, char *dest, int len)
{
	strncpy_s(dest, len,
	          pvar->ssh_state.client_ID == NULL ? "Unknown"
	                                            : pvar->ssh_state.client_ID,
	          _TRUNCATE);
}

void SSH_get_protocol_version_info(PTInstVar pvar, char *dest,
                                   int len)
{
	if (pvar->protocol_major == 0) {
		strncpy_s(dest, len, "Unknown", _TRUNCATE);
	} else {
		_snprintf_s(dest, len, _TRUNCATE, "%d.%d", pvar->protocol_major,
		            pvar->protocol_minor);
	}
}

void SSH_get_mac_info(PTInstVar pvar, char *dest, int len)
{
	UTIL_get_lang_msgU8("DLG_ABOUT_MAC_INFO", pvar,
	                    "%s to server, %s from server");
	_snprintf_s(dest, len, _TRUNCATE, pvar->UIMsg,
	            get_ssh2_mac_name(pvar->kex->macs[MODE_OUT]),
	            get_ssh2_mac_name(pvar->kex->macs[MODE_IN]));
}

void SSH_end(PTInstVar pvar)
{
	int i;
	int mode;

	for (i = 0; i < 256; i++) {
		SSHPacketHandlerItem *first_item =
			pvar->ssh_state.packet_handlers[i];

		if (first_item != NULL) {
			SSHPacketHandlerItem *item = first_item;

			do {
				SSHPacketHandlerItem *cur_item = item;

				item = item->next_for_message;
				free(cur_item);
			} while (item != first_item);
		}
		pvar->ssh_state.packet_handlers[i] = NULL;
	}

	free(pvar->ssh_state.hostname);
	pvar->ssh_state.hostname = NULL;
	free(pvar->ssh_state.server_ID);
	pvar->ssh_state.server_ID = NULL;
	free(pvar->ssh_state.client_ID);
	pvar->ssh_state.client_ID = NULL;
	buf_destroy(&pvar->ssh_state.outbuf, &pvar->ssh_state.outbuflen);
	buf_destroy(&pvar->ssh_state.precompress_outbuf,
	            &pvar->ssh_state.precompress_outbuflen);
	buf_destroy(&pvar->ssh_state.postdecompress_inbuf,
	            &pvar->ssh_state.postdecompress_inbuflen);
	pvar->agentfwd_enable = FALSE;
	pvar->use_subsystem = FALSE;
	pvar->nosession = FALSE;

	if (pvar->ssh_state.compressing || // SSH1
		pvar->kex->ctos_compression == COMP_ZLIB || // SSH2
		pvar->kex->ctos_compression == COMP_DELAYED && pvar->userauth_success) { // SSH2 compression delayed
		deflateEnd(&pvar->ssh_state.compress_stream);
		pvar->ssh_state.compressing = FALSE;
	}
	if (pvar->ssh_state.decompressing || // SSH1
		pvar->kex->stoc_compression == COMP_ZLIB || // SSH2
		pvar->kex->stoc_compression == COMP_DELAYED && pvar->userauth_success) { // SSH2 compression delayed
		inflateEnd(&pvar->ssh_state.decompress_stream);
		pvar->ssh_state.decompressing = FALSE;
	}

	// SSH2のデータを解放する
	if (SSHv2(pvar)) {
		pvar->userauth_success = 0;
		pvar->shell_id = SSH_CHANNEL_INVALID;
		pvar->session_nego_status = 0;


		pvar->kex->we_need = 0;
		pvar->kex->kex_status = 0;

		if (pvar->kex->session_id != NULL) {
			free(pvar->kex->session_id);
			pvar->kex->session_id = NULL;
		}
		pvar->kex->session_id_len = 0;

		free(pvar->kex->server_sig_algs);
		pvar->kex->server_sig_algs = NULL;


		pvar->ssh_heartbeat_tick = 0;

		if (pvar->decomp_buffer != NULL) {
			buffer_free(pvar->decomp_buffer);
			pvar->decomp_buffer = NULL;
		}

		if (pvar->authbanner_buffer != NULL) {
			buffer_free(pvar->authbanner_buffer);
			pvar->authbanner_buffer = NULL;
		}

		if (pvar->ssh2_authlist != NULL) {
			free(pvar->ssh2_authlist);
			pvar->ssh2_authlist = NULL;
		}

		pvar->tryed_ssh2_authlist = FALSE;

		for (mode = 0 ; mode < MODE_MAX ; mode++) {
			if (pvar->ssh2_keys[mode].enc.iv != NULL) {
				SecureZeroMemory(pvar->ssh2_keys[mode].enc.iv,
				                 pvar->ssh2_keys[mode].enc.iv_len);
				free(pvar->ssh2_keys[mode].enc.iv);
				pvar->ssh2_keys[mode].enc.iv = NULL;
			}
			if (pvar->ssh2_keys[mode].enc.key != NULL) {
				SecureZeroMemory(pvar->ssh2_keys[mode].enc.key,
				                 pvar->ssh2_keys[mode].enc.key_len);
				free(pvar->ssh2_keys[mode].enc.key);
				pvar->ssh2_keys[mode].enc.key = NULL;
			}
			mac_clear(&pvar->ssh2_keys[mode].mac);
			if (pvar->ssh2_keys[mode].mac.key != NULL) {
				SecureZeroMemory(pvar->ssh2_keys[mode].mac.key,
				                 pvar->ssh2_keys[mode].mac.key_len);
				free(pvar->ssh2_keys[mode].mac.key);
				pvar->ssh2_keys[mode].mac.key = NULL;
			}
		}
	}

	pvar->userauth_inforeq_num = 0;
	pvar->userauth_inforeq_index = 0;
	buffer_free(pvar->userauth_inforeq_prompts);
	buffer_free(pvar->userauth_infores);

	// SSH2 で使われるものだが、まだ SSH2 かどうか分からない時点の
	// SSH_init() で初期化されるので、必ず解放する。
	kex_free(pvar->kex);

	free(channels);
	channels = NULL;
	channel_max_num = 0;
	channel_used_num = 0;
}

void SSH2_send_channel_data(PTInstVar pvar, Channel_t *c, unsigned char *buf, unsigned int buflen, int retry)
{
	buffer_t *msg;
	unsigned char *outmsg;
	unsigned int len;

	// SSH2鍵交換中の場合は、パケットを送れないのでいったん保存しておく
	if (pvar->kex->kex_status & KEX_FLAG_REKEYING) {
		ssh2_channel_add_bufchain(pvar, c, buf, buflen);
		return;
	}

	if (c == NULL)
		return;

	// リトライではない、通常のパケット送信の際、以前送れなかったデータが
	// リンクドリストに残っているようであれば、リストの末尾に繋ぐ。
	// これによりパケットが壊れたように見える現象が改善される。
	// (2012.10.14 yutaka)
	if (retry == 0 && c->bufchain) {
		ssh2_channel_add_bufchain(pvar, c, buf, buflen);
		return;
	}

	if ((unsigned int)buflen > c->remote_window) {
		unsigned int offset = 0;
		// 送れないデータはいったん保存しておく
		ssh2_channel_add_bufchain(pvar, c, buf + offset, buflen - offset);
		buflen = offset;
		return;
	}
	if (buflen > 0) {
		msg = buffer_init();
		if (msg == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}
		if (buffer_put_int(msg, c->remote_id) != 0 ||
		    buffer_put_string(msg, (char *)buf, buflen) != 0) {
			return;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_DATA, len);
		//if (len + 12 >= pvar->ssh_state.outbuflen) *(int *)0 = 0;
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logprintf(LOG_LEVEL_SSHDUMP, "%s: sending SSH2_MSG_CHANNEL_DATA. "
				  "local:%d remote:%d len:%d", __FUNCTION__, c->self_id, c->remote_id, buflen);

		// remote window sizeの調整
		if (buflen <= c->remote_window) {
			c->remote_window -= buflen;
		}
		else {
			c->remote_window = 0;
		}
	}
}

/* support for port forwarding */
void SSH_channel_send(PTInstVar pvar, int channel_num,
                      uint32 remote_channel_num,
                      unsigned char *buf, int len, int retry)
{
	if (SSHv1(pvar)) {
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_MSG_CHANNEL_DATA, 8 + len);

		set_uint32(outmsg, remote_channel_num);
		set_uint32(outmsg + 4, len);

		if (pvar->ssh_state.compressing) {
			buf_ensure_size(&pvar->ssh_state.outbuf,
			                &pvar->ssh_state.outbuflen, len + (len >> 6) + 50);
			pvar->ssh_state.compress_stream.next_in =
				pvar->ssh_state.precompress_outbuf;
			pvar->ssh_state.compress_stream.avail_in = 9;
			pvar->ssh_state.compress_stream.next_out =
				pvar->ssh_state.outbuf + 12;
			pvar->ssh_state.compress_stream.avail_out =
				pvar->ssh_state.outbuflen - 12;

			if (deflate(&pvar->ssh_state.compress_stream, Z_NO_FLUSH) != Z_OK) {
				UTIL_get_lang_msg("MSG_SSH_COMP_ERROR", pvar,
				                  "Error compressing packet data");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
				return;
			}

			pvar->ssh_state.compress_stream.next_in =
				(unsigned char *) buf;
			pvar->ssh_state.compress_stream.avail_in = len;

			if (deflate(&pvar->ssh_state.compress_stream, Z_SYNC_FLUSH) !=
				Z_OK) {
				UTIL_get_lang_msg("MSG_SSH_COMP_ERROR", pvar,
				                  "Error compressing packet data");
				notify_fatal_error(pvar, pvar->UIMsg, TRUE);
				return;
			}
		} else {
			memcpy(outmsg + 8, buf, len);
		}

		finish_send_packet_special(pvar, 1);

	} else {
		// ポートフォワーディングにおいてクライアントからの送信要求を、SSH通信に乗せてサーバまで送り届ける。
		Channel_t *c = ssh2_local_channel_lookup(channel_num);
		SSH2_send_channel_data(pvar, c, buf, len, retry);
	}

}

void SSH_fail_channel_open(PTInstVar pvar, uint32 remote_channel_num)
{
	if (SSHv1(pvar)) {
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_MSG_CHANNEL_OPEN_FAILURE, 4);

		set_uint32(outmsg, remote_channel_num);
		finish_send_packet(pvar);

	} else { // SSH2 (2005.6.26 yutaka)
		int len;
		Channel_t *c = NULL;
		buffer_t *msg;
		unsigned char *outmsg;

		msg = buffer_init();
		if (msg == NULL) {
			// TODO: error check
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}
		if (buffer_put_int(msg, remote_channel_num) != 0 ||
		    buffer_put_int(msg, SSH2_OPEN_ADMINISTRATIVELY_PROHIBITED) != 0 ||
		    buffer_put_string(msg, "", 0) != 0 || // description
		    buffer_put_string(msg, "", 0) != 0) { // language tag
			return;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_OPEN_FAILURE, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN_FAILURE was sent at SSH_fail_channel_open().");
	}
}

void SSH2_confirm_channel_open(PTInstVar pvar, Channel_t *c)
{
	buffer_t *msg;
	unsigned char *outmsg;
	int len;

	if (c == NULL)
		return;

	msg = buffer_init();
	if (msg == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		return;
	}
	if (buffer_put_int(msg, c->remote_id) != 0 ||
	    buffer_put_int(msg, c->self_id) != 0 ||
	    buffer_put_int(msg, c->local_window) != 0 ||
	    buffer_put_int(msg, c->local_maxpacket) != 0) {
		return;
	}

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_OPEN_CONFIRMATION, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	buffer_free(msg);

	logprintf(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN_CONFIRMATION was sent at SSH_confirm_channel_open(). local:%d remote:%d", c->self_id, c->remote_id);
}

void SSH_confirm_channel_open(PTInstVar pvar, uint32 remote_channel_num,
							  uint32 local_channel_num)
{
	if (SSHv1(pvar)) {
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_MSG_CHANNEL_OPEN_CONFIRMATION, 8);

		set_uint32(outmsg, remote_channel_num);
		set_uint32(outmsg + 4, local_channel_num);
		finish_send_packet(pvar);

	} else {
		Channel_t *c;

		// port-forwarding(remote to local)のローカル接続への成功をサーバへ返す。(2005.7.2 yutaka)
		c = ssh2_local_channel_lookup(local_channel_num);
		if (c == NULL) {
			// It is sure to be successful as long as it's not a program bug either.
			return;
		}
		SSH2_confirm_channel_open(pvar, c);
	}
}

void SSH_channel_output_eof(PTInstVar pvar, uint32 remote_channel_num)
{
	if (SSHv1(pvar)){
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_MSG_CHANNEL_OUTPUT_CLOSED, 4);

		set_uint32(outmsg, remote_channel_num);
		finish_send_packet(pvar);

	} else {
		// SSH2: 特になし。

	}
}

void SSH2_channel_input_eof(PTInstVar pvar, Channel_t *c)
{
	buffer_t *msg;
	unsigned char *outmsg;
	int len;

	if (c == NULL)
		return;

	// SSH2鍵交換中の場合、パケットを捨てる。(2005.6.21 yutaka)
	if (pvar->kex->kex_status & KEX_FLAG_REKEYING) {
		// TODO: 理想としてはパケット破棄ではなく、パケット読み取り遅延にしたいところだが、
		// 将来直すことにする。
		logprintf(LOG_LEVEL_INFO, "%s: now rekeying. data is not sent.", __FUNCTION__);

		c = NULL;

		return;
	}

	msg = buffer_init();
	if (msg == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		return;
	}
	if (buffer_put_int(msg, c->remote_id) != 0) { // remote ID
		return;
	}

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_EOF, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	buffer_free(msg);

	logprintf(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_EOF was sent at SSH2_channel_input_eof(). local:%d remote:%d", c->self_id, c->remote_id);
}

void SSH_channel_input_eof(PTInstVar pvar, uint32 remote_channel_num, uint32 local_channel_num)
{
	if (SSHv1(pvar)){
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_MSG_CHANNEL_INPUT_EOF, 4);

		set_uint32(outmsg, remote_channel_num);
		finish_send_packet(pvar);

	} else {
		// SSH2: チャネルクローズをサーバへ通知
		Channel_t *c;

		c = ssh2_local_channel_lookup(local_channel_num);
		if (c == NULL)
			return;

		SSH2_channel_input_eof(pvar, c);
	}
}

void SSH_request_forwarding(PTInstVar pvar, char *bind_address, int from_server_port,
                            char *to_local_host, int to_local_port)
{
	if (SSHv1(pvar)) {
		int host_len = strlen(to_local_host);
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_CMSG_PORT_FORWARD_REQUEST, 12 + host_len);

		logprintf(LOG_LEVEL_VERBOSE, "%s: Forwarding request (SSH1 RtoL): "
				  "remote_port=%d, to_host=%s, to_port=%d", __FUNCTION__,
			from_server_port, to_local_host, to_local_port);

		set_uint32(outmsg, from_server_port);
		set_uint32(outmsg + 4, host_len);
		memcpy(outmsg + 8, to_local_host, host_len);
		set_uint32(outmsg + 8 + host_len, to_local_port);
		finish_send_packet(pvar);

		enque_forwarding_request_handlers(pvar);

		logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH_CMSG_PORT_FORWARD_REQUEST."
				  "remote_port=%d, to_host=%s, to_port=%d", __FUNCTION__,
			from_server_port, to_local_host, to_local_port);

	} else {
		// SSH2 port-forwading remote to local (2005.6.21 yutaka)
		buffer_t *msg;
		char *req;
		unsigned char *outmsg;
		int len;

		logprintf(LOG_LEVEL_VERBOSE, "%s: Forwarding request (SSH2 RtoL): "
				  "bind_addr=%s, remote_port=%d, to_host=%s, to_port=%d", __FUNCTION__,
			bind_address, from_server_port, to_local_host, to_local_port);

		msg = buffer_init();
		if (msg == NULL) {
			// TODO: error check
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}
		req = "tcpip-forward";
		if (buffer_put_string(msg, req, strlen(req)) != 0 || // ctype
		    buffer_put_char(msg, 1) != 0 ||                  // want reply
		    buffer_put_string(msg, bind_address, strlen(bind_address)) != 0 ||
			buffer_put_int(msg, from_server_port) != 0) {    // listening port
			return;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_GLOBAL_REQUEST, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH2_MSG_GLOBAL_REQUEST. "
				  "request=%s, want_reply=%d, bind_address=%s, remote_port=%d", __FUNCTION__,
			req, 1, bind_address, from_server_port);
	}
}

void SSH_cancel_request_forwarding(PTInstVar pvar, char *bind_address, int from_server_port, int reply)
{
	if (SSHv2(pvar)) {
		buffer_t *msg;
		char *req;
		unsigned char *outmsg;
		int len;

		msg = buffer_init();
		if (msg == NULL) {
			// TODO: error check
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}
		req = "cancel-tcpip-forward";
		if (buffer_put_string(msg, req, strlen(req)) != 0 || // ctype
		    buffer_put_char(msg, reply) != 0 ||              // want reply
		    buffer_put_string(msg, bind_address, strlen(bind_address)) != 0 ||
		    buffer_put_int(msg, from_server_port) != 0) {    // listening port
			return;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_GLOBAL_REQUEST, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_GLOBAL_REQUEST was sent at SSH_cancel_request_forwarding().");
	}
}

void SSH_request_X11_forwarding(PTInstVar pvar,
                                char *auth_protocol,
                                unsigned char *auth_data,
                                int auth_data_len, int screen_num)
{
	if (SSHv1(pvar)) {
		int protocol_len = strlen(auth_protocol);
		int data_len = auth_data_len * 2;
		int outmsg_len = 12 + protocol_len + data_len;
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_CMSG_X11_REQUEST_FORWARDING, outmsg_len);
		int i;
		char *auth_data_ptr;

		set_uint32(outmsg, protocol_len);
		memcpy(outmsg + 4, auth_protocol, protocol_len);
		set_uint32(outmsg + 4 + protocol_len, data_len);
		auth_data_ptr = outmsg + 8 + protocol_len;
		for (i = 0; i < auth_data_len; i++) {
			_snprintf_s(auth_data_ptr + i * 2,
			            outmsg_len - ((UINT_PTR)auth_data_ptr - (UINT_PTR)outmsg) - i * 2,
			            _TRUNCATE, "%.2x", auth_data[i]);
		}
		set_uint32(outmsg + 8 + protocol_len + data_len, screen_num);

		finish_send_packet(pvar);

		enque_forwarding_request_handlers(pvar);

	} else {
		// SSH2: X11 port-forwarding (2005.7.2 yutaka)
		buffer_t *msg;
		char *req_type = "x11-req";
		unsigned char *outmsg;
		int len;
		Channel_t *c;
		int newlen;
		char *newdata;
		int i;

		msg = buffer_init();
		if (msg == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}

		c = ssh2_channel_lookup(pvar->shell_id);
		if (c == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: shell channel not found.", __FUNCTION__);
			return;
		}
		if (c->remote_id == SSH_CHANNEL_INVALID) {
			logprintf(LOG_LEVEL_ERROR, "%s: remote shell channel number is unknown.", __FUNCTION__);
			return;
		}

		// making the fake data
		newlen = 2 * auth_data_len + 1;
		newdata = malloc(newlen);
		if (newdata == NULL)
			return;
		for (i = 0 ; i < auth_data_len ; i++) {
			_snprintf_s(newdata + i*2, newlen - i*2, _TRUNCATE, "%02x", auth_data[i]);
		}
		newdata[newlen - 1] = '\0';

		if (buffer_put_int(msg, c->remote_id) != 0 ||
		    buffer_put_string(msg, req_type, strlen(req_type)) != 0 ||           // service name
		    buffer_put_char(msg, 0) != 0 ||                                      // want_reply (false)
		    buffer_put_char(msg, 0) != 0 ||                                      // single connection
		    buffer_put_string(msg, auth_protocol, strlen(auth_protocol)) != 0 || // protocol ("MIT-MAGIC-COOKIE-1")
		    buffer_put_string(msg, newdata, strlen(newdata)) != 0 ||             // cookie
		    buffer_put_int(msg, screen_num) != 0) {
			return;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_REQUEST, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH2_MSG_CHANNEL_REQUEST. "
		          "local: %d, remote: %d, request-type: %s, proto: %s, cookie: %s, screen: %d", __FUNCTION__,
		          c->self_id, c->remote_id, req_type, auth_protocol, newdata, screen_num);

		free(newdata);
	}

}

void SSH_open_channel(PTInstVar pvar, uint32 local_channel_num,
                      char *to_remote_host, int to_remote_port,
                      char *originator, unsigned short originator_port)
{
	static const int msgs[]
	= { SSH_MSG_CHANNEL_OPEN_CONFIRMATION, SSH_MSG_CHANNEL_OPEN_FAILURE };
	static const SSHPacketHandler handlers[]
	= { handle_channel_open_confirmation, handle_channel_open_failure };

	int host_len = strlen(to_remote_host);

	if ((pvar->ssh_state.
		 server_protocol_flags & SSH_PROTOFLAG_HOST_IN_FWD_OPEN) != 0) {
		int originator_len = strlen(originator);
		unsigned char *outmsg =
			begin_send_packet(pvar, SSH_MSG_PORT_OPEN,
			                  16 + host_len + originator_len);

		set_uint32(outmsg, local_channel_num);
		set_uint32(outmsg + 4, host_len);
		memcpy(outmsg + 8, to_remote_host, host_len);
		set_uint32(outmsg + 8 + host_len, to_remote_port);
		set_uint32(outmsg + 12 + host_len, originator_len);
		memcpy(outmsg + 16 + host_len, originator, originator_len);
	} else {

		if (SSHv1(pvar)) {
			unsigned char *outmsg =
				begin_send_packet(pvar, SSH_MSG_PORT_OPEN,
				                  12 + host_len);

			set_uint32(outmsg, local_channel_num);
			set_uint32(outmsg + 4, host_len);
			memcpy(outmsg + 8, to_remote_host, host_len);
			set_uint32(outmsg + 8 + host_len, to_remote_port);

		} else {
			// SSH2 port-fowarding (2005.2.26 yutaka)
			buffer_t *msg;
			char *s;
			unsigned char *outmsg;
			int len;
			Channel_t *c;

			// SSH2鍵交換中の場合、パケットを捨てる。(2005.6.21 yutaka)
			if (pvar->kex->kex_status & KEX_FLAG_REKEYING) {
				// TODO: 理想としてはパケット破棄ではなく、パケット読み取り遅延にしたいところだが、
				// 将来直すことにする。
				logprintf(LOG_LEVEL_INFO, "%s: now rekeying. channel open request is not sent.", __FUNCTION__);

				c = NULL;

				return;
			}

			c = ssh2_channel_new(pvar, CHAN_TCP_WINDOW_DEFAULT, CHAN_TCP_PACKET_DEFAULT, TYPE_PORTFWD, local_channel_num);
			if (c == NULL) {
				// 転送チャネル内にあるソケットの解放漏れを修正 (2007.7.26 maya)
				FWD_free_channel(pvar, local_channel_num);
				UTIL_get_lang_msg("MSG_SSH_NO_FREE_CHANNEL", pvar,
				                  "Could not open new channel. TTSSH is already opening too many channels.");
				notify_nonfatal_error(pvar, pvar->UIMsg);
				return;
			}

			msg = buffer_init();
			if (msg == NULL) {
				// TODO: error check
				logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
				return;
			}
			s = "direct-tcpip";
			if (buffer_put_string(msg, s, strlen(s)) != 0 ||    // ctype
			    buffer_put_int(msg, c->self_id) != 0 ||         // self
			    buffer_put_int(msg, c->local_window) != 0 ||    // local_window
			    buffer_put_int(msg, c->local_maxpacket) != 0) { // local_maxpacket
				return;
			}

			s = to_remote_host;
			if (buffer_put_string(msg, s, strlen(s)) != 0 || // target host
			    buffer_put_int(msg, to_remote_port) != 0) {  // target port
				return;
			}

			s = originator;
			if (buffer_put_string(msg, s, strlen(s)) != 0 || // originator host
				buffer_put_int(msg, originator_port) != 0) { // originator port
				return;
			}

			len = buffer_len(msg);
			outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_OPEN, len);
			memcpy(outmsg, buffer_ptr(msg), len);
			finish_send_packet(pvar);
			buffer_free(msg);

			logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN was sent at SSH_open_channel().");

			return;

			/* NOT REACHED */
		}

	}

	if (SSHv1(pvar)) { // SSH1のみ
		finish_send_packet(pvar);
		enque_handlers(pvar, 2, msgs, handlers);
	}

}

/**
 *	fopen utf-8 wrapper
 */
static FILE *fopenU8(const char *filenameU8, const char *mode)
{
	wchar_t *filenameW = ToWcharU8(filenameU8);
	wchar_t *modeW = ToWcharU8(mode);
	FILE *fp;
	_wfopen_s(&fp, filenameW, modeW);
	free(modeW);
	free(filenameW);
	return fp;
}

/**
 * stat UTF-8 wrapper
 */
static int statU8(const char *filenameU8, struct __stat64 *st)
{
	wchar_t *filenameW = ToWcharU8(filenameU8);
	int r = _wstat64(filenameW, st);
	free(filenameW);
	return r;
}

/**
 *	ExtractFileName() UTF-8版
 */
static void ExtractFileNameU8(const char *PathName, char *FileName, size_t destlen)
{
	const char *sep = strrchr(PathName, '/');
	if (sep == NULL) {
		sep = strrchr(PathName, '\\');
	}
	if (sep != NULL) {
		strncpy_s(FileName, destlen, sep + 1, _TRUNCATE);
	}
	else {
		strncpy_s(FileName, destlen, PathName, _TRUNCATE);
	}
}

static int accessU8(const char *pathU8, int mode)
{
	wchar_t *pathW = ToWcharU8(pathU8);
	int r = _waccess(pathW, mode);
	free(pathW);
	return r;
}

/**
 *	SCP support
 *
 *	@param filename		ローカル(Windows上の)ファイル名,UTF-8
 *						TOREMOTEのとき、読み込みファイル名
 *						FROMREMOTE のとき、書き込みファイル名
 *	@param dest			フォルダ名またはファイル名,UTF-8
 *						TOREMOTE のとき、
 *							NULL のとき、ホームフォルダ
 *							相対パス、ホームフォルダからの相対?
 *							絶対パス
 *						FROMREMOTE のとき
 *							NULL のとき、ダウンロードフォルダ
 *							相対パス、カレントフォルダからの相対?
 *							絶対パス
 *	@param direction	TOREMOTE	copy local to remote
 *						FROMREMOTE	copy remote to local
 *
 */
static int SSH_scp_transaction(PTInstVar pvar, const char *filename, const char *dest, enum scp_dir direction)
{
	Channel_t *c = NULL;
	FILE *fp = NULL;

	// ソケットがクローズされている場合は何もしない。
	if (pvar->socket == INVALID_SOCKET)
		goto error;

	if (SSHv1(pvar))      // SSH1サポートはTBD
		goto error;

	// チャネル設定
	c = ssh2_channel_new(pvar, CHAN_SES_WINDOW_DEFAULT, CHAN_SES_PACKET_DEFAULT, TYPE_SCP, -1);
	if (c == NULL) {
		UTIL_get_lang_msg("MSG_SSH_NO_FREE_CHANNEL", pvar,
		                  "Could not open new channel. TTSSH is already opening too many channels.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		goto error;
	}
	if (c->type == TYPE_SCP) {
		c->scp.pvar = pvar;
		pvar->recv.suspended = FALSE;
		pvar->recv.data_finished = FALSE;
	}

	if (direction == TOREMOTE) {  // copy local to remote
		struct __stat64 st;
		fp = fopenU8(filename, "rbS");
		if (fp == NULL) {
			static const TTMessageBoxInfoW info = {
				"TTSSH",
				"MSG_SSH_SCP_FILEOPEN_ERROR_TITLE", L"TTSSH: file open error",
				"MSG_SSH_SCP_FILEOPEN_READ_ERROR", L"Can't open file for reading: %s %s",
				MB_OK | MB_ICONERROR
			};
			DWORD error = GetLastError();
			wchar_t *err_str;
			hFormatMessageW(error, &err_str);
			wchar_t *fname = ToWcharU8(filename);
			TTMessageBoxW(pvar->cv->HWin, &info, pvar->ts->UILanguageFileW, err_str, fname);
			free(fname);
			free(err_str);
			goto error;
		}

		strncpy_s(c->scp.localfilefull, sizeof(c->scp.localfilefull), filename, _TRUNCATE);  // full path
		ExtractFileNameU8(filename, c->scp.localfile, sizeof(c->scp.localfile));             // file name only
		if (dest == NULL || dest[0] == '\0') { // remote file path
			strncpy_s(c->scp.remotefile, sizeof(c->scp.remotefile), ".", _TRUNCATE);   // full path
		} else {
			strncpy_s(c->scp.remotefile, sizeof(c->scp.remotefile), dest, _TRUNCATE);  // full path
		}
		c->scp.localfp = fp; // file pointer

		if (statU8(c->scp.localfilefull, &st) == 0) {
			c->scp.filestat = st;
		} else {
			goto error;
		}
	} else { // copy remote to local
		strncpy_s(c->scp.remotefile, sizeof(c->scp.remotefile), filename, _TRUNCATE);

		if (dest == NULL || dest[0] == '\0') { // local file path is empty.
			char *fn;
			wchar_t *FileDirExpanded, *FileDirExpandedDS;
			char *FileDirExpandedU8;

			fn = strrchr(filename, '/');
			if (fn && fn[1] == '\0')
				goto error;

			FileDirExpanded = GetFileDir(pvar->ts);
			FileDirExpandedDS = DeleteSlashW(FileDirExpanded);
			FileDirExpandedU8 = ToU8W(FileDirExpandedDS);
			_snprintf_s(c->scp.localfilefull, sizeof(c->scp.localfilefull), _TRUNCATE,
			            "%s\\%s", FileDirExpandedU8, fn ? fn + 1: filename);
			free(FileDirExpanded);
			free(FileDirExpandedDS);
			free(FileDirExpandedU8);
			ExtractFileName(c->scp.localfilefull, c->scp.localfile, sizeof(c->scp.localfile));  // file name only
		} else {
			wchar_t *FileDirExpanded = ToWcharU8(dest);
			if (DoesFolderExistW(FileDirExpanded)) { // local file path is a directory.
				char *fn;
				wchar_t *FileDirExpandedDS;
				char *FileDirExpandedU8;

				fn = strrchr(filename, '/');
				if (fn && fn[1] == '\0') {
					free(FileDirExpanded);
					goto error;
				}

				FileDirExpandedDS = DeleteSlashW(FileDirExpanded);
				FileDirExpandedU8 = ToU8W(FileDirExpandedDS);
				_snprintf_s(c->scp.localfilefull, sizeof(c->scp.localfilefull), _TRUNCATE,
							"%s\\%s", FileDirExpandedU8, fn ? fn + 1: filename);
				free(FileDirExpandedDS);
				free(FileDirExpandedU8);
				ExtractFileName(c->scp.localfilefull, c->scp.localfile, sizeof(c->scp.localfile));  // file name only
			} else {
				_snprintf_s(c->scp.localfilefull, sizeof(c->scp.localfilefull), _TRUNCATE, "%s", dest);
				ExtractFileName(dest, c->scp.localfile, sizeof(c->scp.localfile));  // file name only
			}
			free(FileDirExpanded);
		}

		if (accessU8(c->scp.localfilefull, 0x00) == 0) {
			int dlgresult;
			if (accessU8(c->scp.localfilefull, 0x02) == -1) { // 0x02 == writable
				static const TTMessageBoxInfoW info = {
					"TTSSH",
					"MSG_SSH_SCP_FILEOPEN_ERROR_TITLE", L"TTSSH: file open error",
					"MSG_SSH_SCP_FILEOPEN_READONLY_ERROR", L"`%s' file is read only.",
					MB_OK | MB_ICONERROR
				};
				wchar_t *fname = ToWcharU8(c->scp.localfilefull);
				TTMessageBoxW(pvar->cv->HWin, &info, pvar->ts->UILanguageFileW, fname);
				free(fname);
				goto error;
			}
			static const TTMessageBoxInfoW info = {
				"TTSSH",
				"MSG_SSH_SCP_CONFIRM_TITLE", L"TTSSH: confirm",
				"MSG_SSH_SCP_FILEOPEN_OVERWRITE_CONFIRM", L"`%s' file exists.\noverwrite it?",
				MB_YESNO | MB_ICONQUESTION
			};
			wchar_t *fname = ToWcharU8(c->scp.localfilefull);
			dlgresult = TTMessageBoxW(pvar->cv->HWin, &info, pvar->ts->UILanguageFileW, fname);
			free(fname);
			if (dlgresult == IDNO) {
				goto error;
			}
		}

		fp = fopenU8(c->scp.localfilefull, "wbS");
		if (fp == NULL) {
			static const TTMessageBoxInfoW info = {
				"TTSSH",
				"MSG_SSH_SCP_FILEOPEN_ERROR_TITLE", L"TTSSH: file open error",
				"MSG_SSH_SCP_FILEOPEN_WRITE_ERROR", L"Can't open file for writing: %s %s",
				MB_OK | MB_ICONERROR
			};
			DWORD error = GetLastError();
			wchar_t *err_str;
			hFormatMessageW(error, &err_str);
			wchar_t *fname = ToWcharU8(c->scp.localfilefull);
			TTMessageBoxW(pvar->cv->HWin, &info, pvar->ts->UILanguageFileW, err_str, fname);
			free(fname);
			free(err_str);
			goto error;
		}

		c->scp.localfp = fp;    // file pointer
	}

	// setup SCP data
	c->scp.dir = direction;
	c->scp.state = SCP_INIT;

	{
		buffer_t *msg;
		char *s;
		unsigned char *outmsg;
		int len;

		// session open
		msg = buffer_init();
		if (msg == NULL) {
			goto error;
		}
		s = "session";
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||    // ctype
		    buffer_put_int(msg, c->self_id) != 0 ||         // self (channel number)
		    buffer_put_int(msg, c->local_window) != 0 ||    // local_window
		    buffer_put_int(msg, c->local_maxpacket) != 0) { // local_maxpacket
			goto error;
		}
		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_OPEN, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);
	}

	g_scp_sending = TRUE;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN was sent at SSH_scp_transaction().");

	return TRUE;

error:
	if (c != NULL)
		ssh2_channel_delete(c);
	if (fp != NULL)
		fclose(fp);

	return FALSE;
}

int SSH_start_scp_send(PTInstVar pvar, const char *sendfile, const char *dest)
{
	return SSH_scp_transaction(pvar, sendfile, dest, TOREMOTE);
}

int SSH_scp_sending_status(void)
{
	return g_scp_sending;
}

/**
 *	@param	pvar
 *	@param	recfile		受信ファイル名(リモートのファイル名),UTF-8
 *	@param	dest		受信フォルダ/ファイル名,UTF-8
 *				NULL
 *					FileDir 又は ダウンロードフォルダ に元ファイル名でダウンロードされる
 *				フルパス（フォルダ名）
 *					指定したフォルダに元ファイル名でダウンロードされる
 *				相対パス（フォルダ名）
 *					指定したフォルダ（roaming\teraterm5 からの相対）に元ファイル名でダウンロードされる
 *				フルパス（ファイル名）
 *					指定したフォルダに指定したファイル名でダウンロードされる
 *				相対パス（ファイル名）
 *					指定したフォルダ（roaming\teraterm5 からの相対）に指定したファイル名でダウンロードされる
 */
int SSH_start_scp_receive(PTInstVar pvar, const char *recfile, const char *dest)
{
	return SSH_scp_transaction(pvar, recfile, dest, FROMREMOTE);
}


int SSH_sftp_transaction(PTInstVar pvar)
{
	buffer_t *msg;
	char *s;
	unsigned char *outmsg;
	int len;
	Channel_t *c = NULL;
//	FILE *fp = NULL;
//	struct __stat64 st;

	// ソケットがクローズされている場合は何もしない。
	if (pvar->socket == INVALID_SOCKET)
		goto error;

	if (SSHv1(pvar))      // SSH1サポートはTBD
		goto error;

	// チャネル設定
	c = ssh2_channel_new(pvar, CHAN_SES_WINDOW_DEFAULT, CHAN_SES_PACKET_DEFAULT, TYPE_SFTP, -1);
	if (c == NULL) {
		UTIL_get_lang_msg("MSG_SSH_NO_FREE_CHANNEL", pvar,
		                  "Could not open new channel. TTSSH is already opening too many channels.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		goto error;
	}

	// session open
	msg = buffer_init();
	if (msg == NULL) {
		goto error;
	}
	s = "session";
	if (buffer_put_string(msg, s, strlen(s)) != 0 ||    // ctype
	    buffer_put_int(msg, c->self_id) != 0 ||         // self (channel number)
	    buffer_put_int(msg, c->local_window) != 0 ||    // local_window
	    buffer_put_int(msg, c->local_maxpacket) != 0) { // local_maxpacket
		goto error;
	}
	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_OPEN, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN was sent at SSH_sftp_transaction().");

	return TRUE;

error:
	if (c != NULL)
		ssh2_channel_delete(c);

	return FALSE;
}


/////////////////////////////////////////////////////////////////////////////
//
// SSH2 protocol procedure in the following code:
//
/////////////////////////////////////////////////////////////////////////////

void debug_print(int no, char *msg, int len)
{
#ifdef _DEBUG
	FILE *fp;
	char file[128];

	_snprintf_s(file, sizeof(file), _TRUNCATE, "dump%d.bin", no);

	fp = fopen(file, "wb");
	if (fp == NULL)
		return;

	fwrite(msg, 1, len, fp);

	fclose(fp);
#endif
}


#define write_buffer_file(buf,len) do_write_buffer_file(buf,len,__FILE__,__LINE__)


static void do_write_buffer_file(void *buf, int len, char *file, int lineno)
{
	FILE *fp;
	char filename[256];

	_snprintf_s(filename, sizeof(filename), _TRUNCATE, "data%d.bin", lineno);

	fp = fopen(filename, "wb");
	if (fp == NULL)
		return;

	fwrite(buf, 1, len, fp);

	fclose(fp);
}

void SSH2_packet_start(buffer_t *msg, unsigned char type)
{
	unsigned char buf[9];
	int len = 6;

	memset(buf, 0, sizeof(buf));
	buf[len - 1] = type;
	buffer_clear(msg);
	buffer_put(msg, buf, len);
}

// クライアントからサーバへのキー交換開始要求
void SSH2_send_kexinit(PTInstVar pvar)
{
	char cookie[SSH2_COOKIE_LENGTH];
	buffer_t *msg;
	unsigned char *outmsg;
	int len, i;

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		return;
	}
	if (pvar->kex->my != NULL)
		buffer_free(pvar->kex->my);
	pvar->kex->my = msg;

	// メッセージタイプ
	//SSH2_packet_start(msg, SSH2_MSG_KEXINIT);

	// cookieのセット
	CRYPT_set_random_data(pvar, cookie, sizeof(cookie));
	CRYPT_set_client_cookie(pvar, cookie);
	if (buffer_put(msg, cookie, sizeof(cookie)) != 0)
		return;

	// クライアントのキー情報
	for (i = 0 ; i < PROPOSAL_MAX ; i++) {
		if (buffer_put_string(msg, myproposal[i], strlen(myproposal[i])) != 0) {
			return;
		}
	}
	if (buffer_put_char(msg, 0) != 0 ||
		buffer_put_int(msg, 0) != 0) {
		return;
	}


	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: KEX algorithm: %s",
		myproposal[0]);

	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: server host key algorithm: %s",
		myproposal[1]);

	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: encryption algorithm client to server: %s",
		myproposal[2]);

	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: encryption algorithm server to client: %s",
		myproposal[3]);

	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: MAC algorithm client to server: %s",
		myproposal[4]);

	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: MAC algorithm server to client: %s",
		myproposal[5]);

	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: compression algorithm client to server: %s",
		myproposal[6]);

	logprintf(LOG_LEVEL_VERBOSE,
		"client proposal: compression algorithm server to client: %s",
		myproposal[7]);


	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEXINIT, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	// kex->my に取っておくため、free() してはいけない。
	//buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEXINIT was sent at SSH2_send_kexinit().");
}


void normalize_generic_order(char *buf, char default_strings[], int default_strings_len)
{
	char listed[max((unsigned int)KEX_DH_MAX,
	                max((unsigned int)SSH_CIPHER_MAX,
	                    max((unsigned int)KEY_ALGO_MAX,
	                        max((unsigned int)HMAC_MAX,
	                            (unsigned int)COMP_MAX)))) + 1];
	char allowed[max((unsigned int)KEX_DH_MAX,
	                 max((unsigned int)SSH_CIPHER_MAX,
	                     max((unsigned int)KEY_ALGO_MAX,
	                         max((unsigned int)HMAC_MAX,
	                             (unsigned int)COMP_MAX)))) + 1];
	int i, j, k=-1;

	memset(listed, 0, sizeof(listed));
	memset(allowed, 0, sizeof(allowed));

	// 許可されている文字のリストを作る。
	for (i = 0; i < default_strings_len ; i++) {
		allowed[default_strings[i]] = 1;
	}

	// 指定された文字列を走査し、許可されていない文字、重複する文字は削除する。
	//
	// ex. (i=5 の文字を削除する)
	// i=012345
	//   >:=9<87;A@?B3026(\0)
	//         i+1
	//         <------------>
	//       ↓
	//   >:=9<7;A@?B3026(\0)
	//
	for (i = 0; buf[i] != 0; i++) {
		int num = buf[i] - '0';

		if (num < 0 || num > default_strings_len
			|| !allowed[num]
			|| listed[num]) {
			memmove(buf + i, buf + i + 1, strlen(buf + i + 1) + 1);
			i--;
		} else {
			listed[num] = 1;
		}

		// disabled lineがあれば、位置を覚えておく。
		if (num == 0) {
			k = i;
		}
	}

	// 指定されていない文字があれば、disabled lineの直前に挿入する。
	//
	// ex. (Zを挿入する)
	//                k
	//   >:=9<87;A@?B3026(\0)
	//                 k+1
	//                 <---->
	//       ↓       k
	//   >:=9<87;A@?B30026(\0)
	//       ↓        k
	//   >:=9<87;A@?B3Z026(\0)
	//
	for (j = 0; j < default_strings_len && default_strings[j] != 0; j++) {
		int num = default_strings[j];

		if (!listed[num] && k >= 0) {
			int copylen = strlen(buf + k + 1) + 1;

			memmove(buf + k + 1, buf + k, copylen);
			buf[k + 1 + copylen] = '\0';   // 終端を忘れずに付ける。
			buf[k] = num + '0';
			k++;
			i++;
		}
	}
	if (k < 0) {
		j = 0;
	}
	else {
		j++;
	}

	// disabled lineが存在しない場合は、そのまま末尾に追加する。
	for (; j < default_strings_len ; j++) {
		int num = default_strings[j];

		if (!listed[num]) {
			buf[i] = num + '0';
			listed[num] = 1;
			i++;
		}
	}

	buf[i] = 0;
}

void choose_SSH2_proposal(char *server_proposal,
                          char *my_proposal,
                          char *dest,
                          int dest_len)
{
	char tmp_cli[1024], *ptr_cli, *ctc_cli;
	char tmp_svr[1024], *ptr_svr, *ctc_svr;

	strncpy_s(tmp_cli, sizeof(tmp_cli), my_proposal, _TRUNCATE);
	ptr_cli = strtok_s(tmp_cli, ",", &ctc_cli);
	while (ptr_cli != NULL) {
		// server_proposalにはサーバのproposalがカンマ文字列で格納されている
		strncpy_s(tmp_svr, sizeof(tmp_svr), server_proposal, _TRUNCATE);
		ptr_svr = strtok_s(tmp_svr, ",", &ctc_svr);
		while (ptr_svr != NULL) {
			if (strcmp(ptr_svr, ptr_cli) == 0) { // match
				goto found;
			}
			ptr_svr = strtok_s(NULL, ",", &ctc_svr);
		}
		ptr_cli = strtok_s(NULL, ",", &ctc_cli);
	}

found:
	if (ptr_cli != NULL) {
		strncpy_s(dest, dest_len, ptr_cli, _TRUNCATE);
	}
	else {
		strncpy_s(dest, dest_len, "", _TRUNCATE);
	}
}

/*
 * 鍵交換アルゴリズム・ホスト鍵アルゴリズム・暗号アルゴリズム・MACアルゴリズム・圧縮アルゴリズムの決定
 *
 * サーバからはカンマ区切りでのリストが送られて来る。
 * クライアントとサーバ両方がサポートしている物のうち、クライアント側で最も前に指定した物が使われる。
 */
static int
choose_SSH2_kex_choose_conf(PTInstVar pvar, char *msg, int msg_size)
{
	char *p = NULL;
	unsigned int u;
	unsigned char c;
	char tmp[1024+512];
	int mode, r;
	unsigned int need = 0;
	const ssh2_kex_algorithm_t *kexalg;
	const struct ssh2cipher *cipher;
	const struct ssh2_mac_t *mac;

	// 鍵交換アルゴリズム
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (kex_algorithms)", __FUNCTION__);
		r = -1;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: KEX algorithm: %s", p);

	pvar->kex->kex_type = choose_SSH2_kex_algorithm(p, myproposal[PROPOSAL_KEX_ALGS]);
	if (pvar->kex->kex_type == KEX_DH_UNKNOWN) { // not match
		strncpy_s(msg, msg_size, "unknown KEX algorithm: ", _TRUNCATE);
		strncat_s(msg, msg_size, p, _TRUNCATE);
		r = -2;
		goto error;
	}
	kexalg = get_kex_algorithm_by_type(pvar->kex->kex_type);
	if (kexalg == NULL) {
		strncpy_s(msg, msg_size, "unknown KEX algorithm: ", _TRUNCATE);
		strncat_s(msg, msg_size, p, _TRUNCATE);
		r = -2;
		goto error;
	}
	pvar->kex->hash_alg = kexalg->hash_alg;
	pvar->kex->ec_nid = kexalg->ec_nid;

	if (pvar->kex->kex_status == 0) {
		// サーバー側がStrict KEXに対応しているかの確認
		choose_SSH2_proposal(p, "kex-strict-s-v00@openssh.com", tmp, sizeof(tmp));
		if (tmp[0] != '\0') {
			pvar->kex->kex_strict = TRUE;
			logprintf(LOG_LEVEL_INFO, "Server supports strict kex. Strict kex will be enabled.");
		}
	}

	free(p);
	p = NULL;

	// ホスト鍵アルゴリズム
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (server_host_key_algorithms)", __FUNCTION__);
		r = -3;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: server host key algorithm: %s", p);

	pvar->kex->hostkey_type = choose_SSH2_host_key_algorithm(p, myproposal[PROPOSAL_SERVER_HOST_KEY_ALGS]);
	if (pvar->kex->hostkey_type == KEY_ALGO_UNSPEC) {
		strncpy_s(msg, msg_size, "unknown host KEY algorithm: ", _TRUNCATE);
		strncat_s(msg, msg_size, p, _TRUNCATE);
		r = -4;
		goto error;
	}

	free(p);
	p = NULL;

	// 暗号アルゴリズム(クライアント -> サーバ)
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (encryption_algorithms_client_to_server)", __FUNCTION__);
		r = -5;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: encryption algorithm client to server: %s", p);

	pvar->kex->ciphers[MODE_OUT] = choose_SSH2_cipher_algorithm(p, myproposal[PROPOSAL_ENC_ALGS_CTOS]);
	if (pvar->kex->ciphers[MODE_OUT] == NULL) {
		strncpy_s(msg, msg_size, "unknown Encrypt algorithm(client to server): ", _TRUNCATE);
		strncat_s(msg, msg_size, p, _TRUNCATE);
		r = -6;
		goto error;
	}

	free(p);
	p = NULL;

	// 暗号アルゴリズム(サーバ -> クライアント)
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (encryption_algorithms_server_to_client)", __FUNCTION__);
		r = -7;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: encryption algorithm server to client: %s", p);

	pvar->kex->ciphers[MODE_IN] = choose_SSH2_cipher_algorithm(p, myproposal[PROPOSAL_ENC_ALGS_STOC]);
	if (pvar->kex->ciphers[MODE_IN] == NULL) {
		strncpy_s(msg, msg_size, "unknown Encrypt algorithm(server to client): ", _TRUNCATE);
		strncat_s(msg, msg_size, p, _TRUNCATE);
		r = -8;
		goto error;
	}

	free(p);
	p = NULL;

	// MACアルゴリズム(クライアント -> サーバ)
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (mac_algorithms_client_to_server)", __FUNCTION__);
		r = -9;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: MAC algorithm client to server: %s", p);

	if (get_cipher_auth_len(pvar->kex->ciphers[MODE_OUT]) > 0) {
		logputs(LOG_LEVEL_VERBOSE, "AEAD cipher is selected, ignoring MAC algorithms. (client to server)");
		pvar->kex->macs[MODE_OUT] = get_ssh2_mac(HMAC_IMPLICIT);
	}
	else {
		pvar->kex->macs[MODE_OUT] = choose_SSH2_mac_algorithm(p, myproposal[PROPOSAL_MAC_ALGS_CTOS]);
		if (pvar->kex->macs[MODE_OUT] == NULL) { // not match
			strncpy_s(msg, msg_size, "unknown MAC algorithm: ", _TRUNCATE);
			strncat_s(msg, msg_size, p, _TRUNCATE);
			r = -10;
			goto error;
		}
	}

	free(p);
	p = NULL;

	// MACアルゴリズム(サーバ -> クライアント)
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (mac_algorithms_server_to_client)", __FUNCTION__);
		r = -11;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: MAC algorithm server to client: %s", p);

	if (get_cipher_auth_len(pvar->kex->ciphers[MODE_IN]) > 0) {
		logputs(LOG_LEVEL_VERBOSE, "AEAD cipher is selected, ignoring MAC algorithms. (server to client)");
		pvar->kex->macs[MODE_IN] = get_ssh2_mac(HMAC_IMPLICIT);
	}
	else {
		pvar->kex->macs[MODE_IN] = choose_SSH2_mac_algorithm(p, myproposal[PROPOSAL_MAC_ALGS_STOC]);
		if (pvar->kex->macs[MODE_IN] == NULL) { // not match
			strncpy_s(msg, msg_size, "unknown MAC algorithm: ", _TRUNCATE);
			strncat_s(msg, msg_size, p, _TRUNCATE);
			r = -12;
			goto error;
		}
	}

	free(p);
	p = NULL;

	// 圧縮アルゴリズム(クライアント -> サーバ)
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (compression_algorithms_client_to_server)", __FUNCTION__);
		r = -13;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: compression algorithm client to server: %s", p);

	pvar->kex->ctos_compression = choose_SSH2_compression_algorithm(p, myproposal[PROPOSAL_COMP_ALGS_CTOS]);
	if (pvar->kex->ctos_compression == COMP_UNKNOWN) { // not match
		strncpy_s(msg, msg_size, "unknown Packet Compression algorithm: ", _TRUNCATE);
		strncat_s(msg, msg_size, p, _TRUNCATE);
		r = -14;
		goto error;
	}

	free(p);
	p = NULL;

	// 圧縮アルゴリズム(サーバ -> クライアント)
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		_snprintf_s(msg, msg_size, _TRUNCATE,
		            "%s: payload corrupted. (compression_algorithms_server_to_client)", __FUNCTION__);
		r = -15;
		goto error;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: compression algorithm server to client: %s", p);

	pvar->kex->stoc_compression = choose_SSH2_compression_algorithm(p, myproposal[PROPOSAL_COMP_ALGS_STOC]);
	if (pvar->kex->stoc_compression == COMP_UNKNOWN) { // not match
		strncpy_s(msg, msg_size, "unknown Packet Compression algorithm: ", _TRUNCATE);
		strncat_s(msg, msg_size, p, _TRUNCATE);
		r = -16;
		goto error;
	}

	free(p);
	p = NULL;

	// 言語(クライアント -> サーバ)
	// 現状では未使用。ログに記録するだけ。
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		// 言語の name-list が取れないという事は KEXINIT パケットのフォーマット自体が想定外であり
		// 異常な状態であるが、通信に必要なアルゴリズムはすでにネゴ済みで通信自体は行える。
		// 今まではこの部分のチェックを行っていなかったので、警告を記録するのみで処理を続行する。
		logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (languages_client_to_server)", __FUNCTION__);
		goto skip;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: language client to server: %s", p);

	free(p);
	p = NULL;

	// 言語(サーバ -> クライアント)
	// 現状では未使用。ログに記録するだけ。
	if (get_namelist_from_payload(pvar, &p, &u) != 1) {
		// 言語(クライアント -> サーバ) と同様に、問題があっても警告のみとする。
		logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (languages_server_to_client)", __FUNCTION__);
		goto skip;
	}

	logprintf(LOG_LEVEL_VERBOSE, "server proposal: language server to client: %s", p);

	free(p);
	p = NULL;

	// first_kex_packet_follows:
	// KEXINIT パケットの後に、アルゴリズムのネゴ結果を推測して鍵交換パケットを送っているか。
	// SSH_MSG_KEXINIT の後の鍵交換はクライアント側から送るのでサーバ側が 1 にする事はないはず。
	if (!get_byte_from_payload(pvar, &c)) {
		// 言語(クライアント -> サーバ) と同様に、問題があっても警告のみとする。
		logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (first_kex_packet_follows)", __FUNCTION__);
		goto skip;
	}
	if (c != 0) {
		// 前述のようにサーバ側は 0 以外にする事はないはずなので、警告を記録する。
		logprintf(LOG_LEVEL_WARNING, "%s: first_kex_packet_follows is not 0. (%d)", __FUNCTION__, c);
	}

	// reserved: 現状は常に 0 となる。
	if (!get_uint32_from_payload(pvar, &u)) {
		// 言語(クライアント -> サーバ) と同様に、問題があっても警告のみとする。
		logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (reserved)", __FUNCTION__ );
		goto skip;
	}
	if (u != 0) {
		logprintf(LOG_LEVEL_INFO, "%s: reserved data is not 0. (%d)", __FUNCTION__, u);
	}

skip:
	// 決定した方式をログに出力
	logprintf(LOG_LEVEL_VERBOSE, "KEX algorithm: %s",
		get_kex_algorithm_name(pvar->kex->kex_type));
	logprintf(LOG_LEVEL_VERBOSE, "server host key algorithm: %s",
		get_ssh2_hostkey_algorithm_name(pvar->kex->hostkey_type));
	logprintf(LOG_LEVEL_VERBOSE, "encryption algorithm client to server: %s",
		get_cipher_string(pvar->kex->ciphers[MODE_OUT]));
	logprintf(LOG_LEVEL_VERBOSE, "encryption algorithm server to client: %s",
		get_cipher_string(pvar->kex->ciphers[MODE_IN]));
	logprintf(LOG_LEVEL_VERBOSE, "MAC algorithm client to server: %s",
		get_ssh2_mac_name(pvar->kex->macs[MODE_OUT]));
	logprintf(LOG_LEVEL_VERBOSE, "MAC algorithm server to client: %s",
		get_ssh2_mac_name(pvar->kex->macs[MODE_IN]));
	logprintf(LOG_LEVEL_VERBOSE, "compression algorithm client to server: %s",
		get_ssh2_comp_name(pvar->kex->ctos_compression));
	logprintf(LOG_LEVEL_VERBOSE, "compression algorithm server to client: %s",
		get_ssh2_comp_name(pvar->kex->stoc_compression));

	for (mode = 0; mode < MODE_MAX; mode++) {
		cipher = pvar->kex->ciphers[mode];
		mac = pvar->kex->macs[mode];

		// current_keys[] に設定しておいて、あとで pvar->ssh2_keys[] へコピーする。
		mac_setup_by_alg(&pvar->kex->current_keys[mode].mac, mac);

		// キーサイズとブロックサイズもここで設定しておく
		pvar->kex->current_keys[mode].enc.key_len = get_cipher_key_len(cipher);
		pvar->kex->current_keys[mode].enc.block_size = get_cipher_block_size(cipher);
		pvar->kex->current_keys[mode].enc.iv_len = get_cipher_iv_len(cipher);
		pvar->kex->current_keys[mode].enc.auth_len = get_cipher_auth_len(cipher);

		pvar->kex->current_keys[mode].mac.enabled = 0;
		pvar->kex->current_keys[mode].comp.enabled = 0;

		// 暗号アルゴリズムのキーサイズ、ブロックサイズ、MACサイズのうち最大値(we_need)を決定する
		need = max(need, pvar->kex->current_keys[mode].enc.key_len);
		need = max(need, pvar->kex->current_keys[mode].enc.block_size);
		need = max(need, pvar->kex->current_keys[mode].enc.iv_len);
		need = max(need, pvar->kex->current_keys[mode].mac.key_len);
	}
	pvar->kex->we_need = need;

	r = 0;

error:
	free(p);
	p = NULL;

	return r;
}


/*
 * キー交換開始前のチェック (SSH2_MSG_KEXINIT)
 * ※当該関数はデータ通信中にも呼ばれてくる可能性あり
 *
 * SSH2_MSG_KEXINIT:
 *   byte         SSH_MSG_KEXINIT
 *   byte[16]     cookie (random bytes)
 *   name-list    kex_algorithms
 *   name-list    server_host_key_algorithms
 *   name-list    encryption_algorithms (c2s)
 *   name-list    encryption_algorithms (s2c)
 *   name-list    mac_algorithms (c2s)
 *   name-list    mac_algorithms (s2c)
 *   name-list    compression_algorithms (c2s)
 *   name-list    compression_algorithms (s2c)
 *   name-list    languages (c2s)
 *   name-list    languages (s2c)
 *   boolean      first_kex_packet_follows
 *   uint32       0 (reserved for future extension)
 */
static BOOL handle_SSH2_kexinit(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	char buf[1024];
	int r;
	char *emsg = NULL, emsg_tmp[1024 + 512]; // error message

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEXINIT was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	// すでにキー交換が終わっているにも関わらず、サーバから SSH2_MSG_KEXINIT が
	// 送られてくる場合は、キー再作成を行う。(2004.10.24 yutaka)
	if (pvar->kex->kex_status == KEX_FLAG_KEXDONE) {
		pvar->kex->kex_status = KEX_FLAG_REKEYING;

		// キー再作成時は myproposal から ",ext-info-c,kex-strict-c-v00@openssh.com" を削除する
		// 更新するのは KEX のみでよい
		SSH2_update_kex_myproposal(pvar);

		// サーバへSSH2_MSG_KEXINIT を送る
		SSH2_send_kexinit(pvar);
	}

	// KEX の最後で exchange-hash (session-id) を計算するのに使うので保存しておく
	if (pvar->kex->peer != NULL) {
		// already allocated
		buffer_clear(pvar->kex->peer);
	}
	else {
		pvar->kex->peer = buffer_init();
		if (pvar->kex->peer == NULL) {
			_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
			            "%s: Out of memory", __FUNCTION__);
			emsg = emsg_tmp;
			goto error;
		}
	}
	// buffer_put() しているが、メッセージデータ全体なので grab_payload() していない。
	// grab_payload() は続く処理で各フィールドに対して個別に行う。
	// pvar->kex->peer に格納されるが、各フィールドがエラーになったら使われない。
	if (buffer_put(pvar->kex->peer, data, len) != 0)
		goto error;

	push_memdump("KEXINIT", "exchange algorithm list: receiving", data, len);

	// cookie
	if (! get_bytearray_from_payload(pvar, buf, SSH2_COOKIE_LENGTH)) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: payload corrupted. (cookie)", __FUNCTION__);
		emsg = emsg_tmp;
		goto error;
	}
	CRYPT_set_server_cookie(pvar, buf);

	// 使用するアルゴリズムの決定
	r = choose_SSH2_kex_choose_conf(pvar, emsg_tmp, sizeof(emsg_tmp));
	if (r != 0) {
		emsg = emsg_tmp;
		goto error;
	}

	// send DH kex init
	switch (pvar->kex->kex_type) {
		case KEX_DH_GRP1_SHA1:
		case KEX_DH_GRP14_SHA1:
		case KEX_DH_GRP14_SHA256:
		case KEX_DH_GRP16_SHA512:
		case KEX_DH_GRP18_SHA512:
			SSH2_dh_kex_init(pvar);
			break;
		case KEX_DH_GEX_SHA1:
		case KEX_DH_GEX_SHA256:
			SSH2_dh_gex_kex_init(pvar);
			break;
		case KEX_ECDH_SHA2_256:
		case KEX_ECDH_SHA2_384:
		case KEX_ECDH_SHA2_521:
			SSH2_ecdh_kex_init(pvar);
			break;
		case KEX_CURVE25519_SHA256_OLD:
		case KEX_CURVE25519_SHA256:
			SSH2_curve25519_kex_init(pvar);
			break;
		case KEX_SNTRUP761X25519_SHA512_OLD:
		case KEX_SNTRUP761X25519_SHA512:
			SSH2_kem_sntrup761x25519_kex_init(pvar);
			break;
		case KEX_MLKEM768X25519_SHA256:
			SSH2_kem_mlkem768x25519_kex_init(pvar);
			break;
		default:
			// TODO
			break;
	}

	return TRUE;

error:;
	buffer_free(pvar->kex->peer);
	pvar->kex->peer = NULL;

	if (emsg)
		notify_fatal_error(pvar, emsg, TRUE);

	return FALSE;
}


/*
 * Fixed DH Groups (RFC 4253, RFC 8268)
 *
 * SSH_MSG_KEYDH_INIT:
 *   byte    SSH_MSG_KEYDH_INIT (30)
 *   mpint   e
 */
static void SSH2_dh_kex_init(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	unsigned char *outmsg;
	int len;
	kex *kex = pvar->kex;

	if (kex_dh_keypair(kex) != 0)
		goto error;

	{
		BIGNUM *priv_key;
		DH_get0_key(kex->dh, NULL, &priv_key);
		log_kex_key(pvar, priv_key, NULL, 0);
	}

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto error;
	}

	if (buffer_put(msg, buffer_ptr(kex->client_pub), buffer_len(kex->client_pub)) != 0)
		goto error;

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEXDH_INIT, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	SSH2_dispatch_init(pvar, 2);
	SSH2_dispatch_add_message(SSH2_MSG_KEXDH_REPLY);

	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEXDH_INIT was sent at SSH2_dh_kex_init().");

	return;

error:;
	DH_free(kex->dh);
	buffer_free(msg);

	notify_fatal_error(pvar, "error occurred @ SSH2_dh_kex_init()", TRUE);
}


/*
 * DH-GEX (RFC 4419)
 *
 * SSH_MSG_KEY_DH_GEX_REQUEST:
 *   byte    SSH_MSG_KEY_DH_GEX_REQUEST (34)
 *   uint32  min, minimal size in bits of an acceptable group
 *   uint32  n, preferred size in bits of the group the server will send
 *   uint32  max, maximal size in bits of an acceptable group
 */
static void SSH2_dh_gex_kex_init(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	unsigned char *outmsg;
	int len;
	kex *kex = pvar->kex;
	u_int nbits;

	// サーバに要求する group size の min, n(preferred), max を決定する。
	if (pvar->settings.GexMinimalGroupSize == 0) {
		// 0 (未設定) だった時は最新の推奨値を使う
		kex->min = GEX_GRP_DEFAULT_MIN;
	}
	else if (pvar->settings.GexMinimalGroupSize < GEX_GRP_LIMIT_MIN) {
		kex->min = GEX_GRP_LIMIT_MIN;
		logprintf(LOG_LEVEL_NOTICE,
			"%s: small GexMinimalGroupSize is too small (%d), use minimum limit (%d)", __FUNCTION__,
			pvar->settings.GexMinimalGroupSize, GEX_GRP_LIMIT_MIN);
	}
	else if (pvar->settings.GexMinimalGroupSize > GEX_GRP_LIMIT_MAX) {
		kex->min = GEX_GRP_LIMIT_MAX;
		logprintf(LOG_LEVEL_NOTICE,
			"%s: small GexMinimalGroupSize is too large (%d), use maximum limit (%d)", __FUNCTION__,
			pvar->settings.GexMinimalGroupSize, GEX_GRP_LIMIT_MAX);
	}
	else {
		kex->min = pvar->settings.GexMinimalGroupSize;
	}

	// max は常に上限いっぱい
	kex->max = GEX_GRP_LIMIT_MAX;

	// preferred は使用する各暗号要素の鍵長/ブロック長のうち、最大のものを使う
	nbits = dh_estimate(kex->we_need * 8);
	if (nbits < kex->min) {
		nbits = kex->min;
	}
	else if (nbits > kex->max) {
		nbits = kex->max;
	}
	if (pvar->server_compat_flag & SSH_BUG_DHGEX_LARGE && nbits > 4096) {
		logprintf(LOG_LEVEL_NOTICE,
			"SSH_BUG_DHGEX_LARGE is enabled. DH-GEX group size is limited to 4096. "
			"(Original size is %d)", nbits);
		nbits = 4096;
	}
	kex->nbits = nbits;

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto error;
	}

	// サーバへgroup sizeを送って、p と g を作ってもらう。
	if (buffer_put_int(msg, kex->min) != 0 ||
	    buffer_put_int(msg, kex->nbits) != 0 ||
	    buffer_put_int(msg, kex->max) != 0) {
		goto error;
	}
	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEX_DH_GEX_REQUEST, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	{
		char tmp[128];
		_snprintf_s(tmp, sizeof(tmp), _TRUNCATE,
		            "we_need %d min %d nbits %d max %d",
		            kex->we_need,
		            kex->min, kex->nbits, kex->max);
		push_memdump("DH_GEX_REQUEST", "requested key bits", tmp, strlen(tmp));
	}

	SSH2_dispatch_init(pvar, 2);
	SSH2_dispatch_add_message(SSH2_MSG_KEX_DH_GEX_GROUP);

	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_DH_GEX_REQUEST was sent at SSH2_dh_gex_kex_init().");

	return;

error:;
	buffer_free(msg);

	notify_fatal_error(pvar, "error occurred @ SSH2_dh_gex_kex_init()", TRUE);
}

/*
 * SSH2_MSG_KEX_DH_GEX_GROUP:
 *   byte    SSH_MSG_KEX_DH_GEX_GROUP (31)
 *   mpint   p, safe prime
 *   mpint   g, generator for subgroup in GF(p)
 */
static BOOL handle_SSH2_dh_gex_group(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	unsigned char *outmsg;
	int len;
	kex *kex = pvar->kex;
	BIGNUM *p = NULL, *g = NULL;
	BIGNUM *pub_key;
	u_int bits;
	char tmpbuf[256];

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_DH_GEX_GROUP was received.");

	p = BN_new();
	g = BN_new();
	if (p == NULL || g == NULL)
		goto error;

	if (!get_mpint_from_payload(pvar, p)) {
		_snprintf_s(tmpbuf, sizeof(tmpbuf), _TRUNCATE,
		            "%s: payload corrupted. (p, safe prime)", __FUNCTION__);
		notify_fatal_error(pvar, tmpbuf, FALSE);
		return FALSE;
	}
	if (!get_mpint_from_payload(pvar, g)) {
		_snprintf_s(tmpbuf, sizeof(tmpbuf), _TRUNCATE,
		            "%s: payload corrupted. (g, generator for subgroup in GF(p))", __FUNCTION__);
		notify_fatal_error(pvar, tmpbuf, FALSE);
		return FALSE;
	}

	bits = BN_num_bits(p);
	logprintf(LOG_LEVEL_VERBOSE, "DH-GEX: Request: %d / %d / %d, Received: %d",
	          kex->min, kex->nbits, kex->max, BN_num_bits(p));

	//
	// (1) < GEX_GRP_LIMIT_MIN <= (2) < kexgex_min <= (3) < kexgex_bits <= (4) <= kexgex_max < (5) <= GEX_GRP_LIMIT_MAX < (6)
	//
	if (bits < GEX_GRP_LIMIT_MIN || bits > GEX_GRP_LIMIT_MAX) {
	// (1), (6) プロトコルで認められている範囲(1024 <= bits <= 8192)の外。強制切断。
		UTIL_get_lang_msg("MSG_SSH_GEX_SIZE_OUTOFRANGE", pvar,
		                  "Received group size is out of range: %d");
		_snprintf_s(tmpbuf, sizeof(tmpbuf), _TRUNCATE, pvar->UIMsg, bits);
		notify_fatal_error(pvar, tmpbuf, FALSE);
		goto error;
	}
	else if (bits < kex->min) {
	// (2) プロトコルで認められている範囲内だが、こちらの設定した最小値より小さい。確認ダイアログを出す。
		logprintf(LOG_LEVEL_WARNING,
		    "DH-GEX: bits(%d) < kexgex_min(%d)", bits, kex->min);
		UTIL_get_lang_msg("MSG_SSH_GEX_SIZE_SMALLER", pvar,
		                  "Received group size is smaller than the requested minimal size.\nrequested: %d, received: %d\nAre you sure that you want to accecpt received group?");
		_snprintf_s(tmpbuf, sizeof(tmpbuf), _TRUNCATE,
		            pvar->UIMsg, kex->min, bits);
	}
	else if (bits < kex->nbits) {
	// (3) 要求の最小値は満たすが、要求値よりは小さい。確認ダイアログは出さない。
		logprintf(LOG_LEVEL_NOTICE,
		          "DH-GEX: bits(%d) < kexgex_bits(%d)", bits, kex->nbits);
		tmpbuf[0] = 0; // no message
	}
	else if (bits <= kex->max) {
	// (4) 要求値以上、かつ要求の最大値以下。問題なし。
		tmpbuf[0] = 0; // no message
	}
	else {
	// (5) こちらの設定した最大値より大きい。確認ダイアログを出す。
	//     ただし現状では kexgex_max == GEX_GRP_LIMIT_MAX(8192) である為この状況になる事は無い。
		logprintf(LOG_LEVEL_WARNING,
		          "DH-GEX: bits(%d) > kexgex_max(%d)", bits, kex->max);
		UTIL_get_lang_msg("MSG_SSH_GEX_SIZE_LARGER", pvar,
		                  "Received group size is larger than the requested maximal size.\nrequested: %d, received: %d\nAre you sure that you want to accecpt received group?");
		_snprintf_s(tmpbuf, sizeof(tmpbuf), _TRUNCATE,
		            pvar->UIMsg, kex->max, bits);
	}

	if (tmpbuf[0] != 0) {
		UTIL_get_lang_msg("MSG_SSH_GEX_SIZE_TITLE", pvar,
		                  "TTSSH: Confirm GEX group size");
		if (MessageBox(NULL, tmpbuf, pvar->UIMsg, MB_YESNO | MB_ICONERROR) == IDNO) {
			UTIL_get_lang_msg("MSG_SSH_GEX_SIZE_CANCEL", pvar,
			                  "New connection is cancelled.");
			notify_fatal_error(pvar, pvar->UIMsg, FALSE);
			goto error;
		}
	}

	if ((kex->dh = dh_new_group(g, p)) == NULL) {
		goto error;
	}
	p = g = NULL; /* belong to kex->dh now */

	// 秘密にすべき乱数(X)を生成
	if (dh_gen_key(kex->dh, kex->we_need * 8) != 0)
		goto error;
	{
		BIGNUM *priv_key;
		DH_get0_key(kex->dh, NULL, &priv_key);
		log_kex_key(pvar, priv_key, NULL, 0);
	}
	DH_get0_key(kex->dh, &pub_key, NULL);

	// 公開鍵をサーバへ送信
	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto error;
	}

	if (buffer_put_bignum2(msg, pub_key) != 0) {
		goto error;
	}

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEX_DH_GEX_INIT, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	{
		BIGNUM *p, *g, *pub_key;

		DH_get0_pqg(kex->dh, &p, NULL, &g);
		DH_get0_key(kex->dh, &pub_key, NULL);

		push_bignum_memdump("DH_GEX_GROUP", "p", p);
		push_bignum_memdump("DH_GEX_GROUP", "g", g);
		push_bignum_memdump("DH_GEX_GROUP", "pub_key", pub_key);
	}

	SSH2_dispatch_init(pvar, 2);
	SSH2_dispatch_add_message(SSH2_MSG_KEX_DH_GEX_REPLY);

	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_DH_GEX_INIT was sent at handle_SSH2_dh_gex_group().");

	return TRUE;

error:;
	BN_clear_free(p);
	BN_clear_free(g);
	return FALSE;
}


/*
 * ECDH (RFC 5656)
 *   KEX_ECDH_SHA2_256 or KEX_ECDH_SHA2_384 or KEX_ECDH_SHA2_521
 *
 * SSH2_MSG_KEX_ECDH_INIT:
 *   byte    SSH_MSG_KEX_ECDH_INIT (31)
 *   string  Q_C, client's ephemeral public key octet string
 */
static void SSH2_ecdh_kex_init(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	unsigned char *outmsg;
	int len;
	kex *kex = pvar->kex;

	if (kex_ecdh_keypair(kex) != 0)
		goto error;

	{
		const BIGNUM *priv_key = EC_KEY_get0_private_key(kex->ec_client_key);
		log_kex_key(pvar, priv_key, NULL, 0);
	}

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto error;
	}

	if (buffer_put(msg, buffer_ptr(kex->client_pub), buffer_len(kex->client_pub)) != 0)
		goto error;

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEX_ECDH_INIT, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	SSH2_dispatch_init(pvar, 2);
	SSH2_dispatch_add_message(SSH2_MSG_KEX_ECDH_REPLY);

	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_ECDH_INIT was sent at SSH2_ecdh_kex_init().");

	return;

error:;
	EC_KEY_free(kex->ec_client_key);
	buffer_free(msg);

	notify_fatal_error(pvar, "error occurred @ SSH2_ecdh_kex_init()", TRUE);
}


/*
 * curve25519 (RFC 8731)
 *   KEX_CURVE25519_SHA256_OLD or KEX_CURVE25519_SHA256
 *
 * SSH2_MSG_KEX_ECDH_INIT:
 *   byte    SSH_MSG_KEX_ECDH_INIT (31)
 *   string  Q_C, client's ephemeral public key octet string
 */
static void SSH2_curve25519_kex_init(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	unsigned char *outmsg;
	int len;
	kex *kex = pvar->kex;

	if (kex_c25519_keypair(kex) != 0)
		goto error;

	{
		log_kex_key(pvar, NULL, kex->c25519_client_key, CURVE25519_SIZE);
	}

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto error;
	}

	if (buffer_put(msg, buffer_ptr(kex->client_pub), buffer_len(kex->client_pub)) != 0)
		goto error;

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEX_ECDH_INIT, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	SSH2_dispatch_init(pvar, 2);
	SSH2_dispatch_add_message(SSH2_MSG_KEX_ECDH_REPLY);

	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_ECDH_INIT was sent at SSH2_curve25519_kex_init().");

	return;

error:;
	buffer_free(msg);

	notify_fatal_error(pvar, "error occurred @ SSH2_curve25519_kex_init()", TRUE);
}


/*
 * sntrup761x25519 (RFC 9941)
 *   KEX_SNTRUP761X25519_SHA512_OLD or KEX_SNTRUP761X25519_SHA512
 *
 * SSH2_MSG_KEX_ECDH_INIT:
 *   byte    SSH_MSG_KEX_ECDH_INIT (31)
 *   string  Q_C, client's ephemeral public key octet string
 */

static void SSH2_kem_sntrup761x25519_kex_init(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	unsigned char *outmsg;
	int len;
	kex *kex = pvar->kex;

	if (kex_kem_sntrup761x25519_keypair(kex) != 0)
		goto error;

	{
		// log_kex_key(pvar, priv_key);
	}

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto error;
	}

	if (buffer_put(msg, buffer_ptr(kex->client_pub), buffer_len(kex->client_pub)) != 0)
		goto error;

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEX_ECDH_INIT, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	SSH2_dispatch_init(pvar, 2);
	SSH2_dispatch_add_message(SSH2_MSG_KEX_ECDH_REPLY);

	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_ECDH_INIT was sent at SSH2_kem_sntrup761x25519_kex_init().");

	return;

error:;
	buffer_free(msg);

	notify_fatal_error(pvar, "error occurred @ SSH2_kem_sntrup761x25519_kex_init()", TRUE);
}


/*
 * mlkem761x25519 (draft-ietf-sshm-mlkem-hybrid-kex)
 *   KEX_MLKEM768X25519_SHA256
 *
 * SSH_MSG_KEX_HYBRID_INIT:
 *   byte    SSH_MSG_KEX_HYBRID_INIT (31)
 *   string  Q_C, client's ephemeral public key octet string
 */
static void SSH2_kem_mlkem768x25519_kex_init(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	unsigned char *outmsg;
	int len;
	kex *kex = pvar->kex;

	if (kex_kem_mlkem768x25519_keypair(kex) != 0)
		goto error;

	{
		// log_kex_key(pvar, priv_key);
	}

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto error;
	}

	if (buffer_put(msg, buffer_ptr(kex->client_pub), buffer_len(kex->client_pub)) != 0)
		goto error;

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_KEX_ECDH_INIT, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);

	SSH2_dispatch_init(pvar, 2);
	SSH2_dispatch_add_message(SSH2_MSG_KEX_ECDH_REPLY);

	buffer_free(msg);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_HYBRID_INIT was sent at SSH2_kem_mlkem768x25519_kex_init().");

	return;

error:;
	buffer_free(msg);

	notify_fatal_error(pvar, "error occurred @ SSH2_kem_mlkem761x25519_kex_init()", TRUE);
}


static void ssh2_set_newkeys(PTInstVar pvar, int mode)
{
	// free already allocated buffer
	if (pvar->ssh2_keys[mode].enc.iv != NULL) {
		SecureZeroMemory(pvar->ssh2_keys[mode].enc.iv,
		                 pvar->ssh2_keys[mode].enc.iv_len);
		free(pvar->ssh2_keys[mode].enc.iv);
	}
	if (pvar->ssh2_keys[mode].enc.key != NULL) {
		SecureZeroMemory(pvar->ssh2_keys[mode].enc.key,
		                 pvar->ssh2_keys[mode].enc.key_len);
		free(pvar->ssh2_keys[mode].enc.key);
	}
	mac_clear(&pvar->ssh2_keys[mode].mac);
	if (pvar->ssh2_keys[mode].mac.key != NULL) {
		SecureZeroMemory(pvar->ssh2_keys[mode].mac.key,
		                 pvar->ssh2_keys[mode].mac.key_len);
		free(pvar->ssh2_keys[mode].mac.key);
	}

	pvar->ssh2_keys[mode] = pvar->kex->current_keys[mode];

	pvar->kex->current_keys[mode].enc.iv = NULL;
	pvar->kex->current_keys[mode].enc.key = NULL;
	pvar->kex->current_keys[mode].mac.key = NULL;

	if (pvar->ssh2_keys[mode].enc.auth_len == 0) {
		mac_init(&pvar->ssh2_keys[mode].mac);
	}
}

static BOOL ssh2_kex_finish(PTInstVar pvar, char *hash, int hashlen, buffer_t *shared_secret, Key *hostkey, char *signature, int siglen)
{
	int ret;
	char emsg[1024];  // error message

	//debug_print(30, hash, hashlen);
	//debug_print(31, buffer_ptr(pvar->kex->client_version), buffer_len(pvar->kex->client_version));
	//debug_print(32, buffer_ptr(pvar->kex->server_version), buffer_len(pvar->kex->server_version));
	//debug_print(33, buffer_ptr(pvar->kex->my), buffer_len(pvar->kex->my));
	//debug_print(34, buffer_ptr(pvar->kex->peer), buffer_len(pvar->kex->peer));
	//debug_print(35, server_host_key_blob, bloblen);

	// EnableRsaShortKeyServer が有効なときは短い RSA 鍵を許すが、
	// 署名の検証は行う
	ret = key_verify(hostkey, signature, siglen, hash, hashlen,
	                 pvar->kex->hostkey_type,
	                 pvar->settings.EnableRsaShortKeyServer);
	if (ret != 0) {
		if (ret == SSH_ERR_KEY_LENGTH) {
			BIGNUM *n;
			RSA_get0_key(hostkey->rsa, &n, NULL, NULL);
			_snprintf_s(emsg, sizeof(emsg), _TRUNCATE,
				"%s: key verify error. "
				"remote rsa key length is too short (%d-bit)",
				__FUNCTION__, BN_num_bits(n));
		}
		else {
			char *buf = NULL;
			buf = ToCharW(SENDTOME);
			_snprintf_s(emsg, sizeof(emsg), _TRUNCATE, "%s: key verify error (%d)\r\n%s", __FUNCTION__, ret, buf);
			free(buf);
		}

		save_memdump(LOGDUMP);
		notify_fatal_error(pvar, emsg, TRUE);
		return FALSE;
	}

	// session idの保存（初回接続時のみ）
	if (pvar->kex->session_id == NULL) {
		pvar->kex->session_id_len = hashlen;
		pvar->kex->session_id = malloc(pvar->kex->session_id_len);
		if (pvar->kex->session_id == NULL) {
			pvar->kex->session_id_len = 0;
			_snprintf_s(emsg, sizeof(emsg), _TRUNCATE,
				"%s: Out of memory", __FUNCTION__);
			notify_fatal_error(pvar, emsg, TRUE);
			return FALSE;
		}
		memcpy(pvar->kex->session_id, hash, pvar->kex->session_id_len);
	}

	ret = kex_derive_keys(pvar, pvar->kex->current_keys, hash, hashlen, shared_secret);
	if (ret != 0) {
		_snprintf_s(emsg, sizeof(emsg), _TRUNCATE,
		            "%s: kex_derive_keys (%d)", __FUNCTION__, ret);
		notify_fatal_error(pvar, emsg, TRUE);
		return FALSE;
	}

	prep_compression(pvar);

	SSH2_dispatch_init(pvar, 3);
	SSH2_dispatch_add_message(SSH2_MSG_NEWKEYS);

	return TRUE;
}

static void ssh2_send_newkeys(PTInstVar pvar)
{
	// send SSH2_MSG_NEWKEYS
	begin_send_packet(pvar, SSH2_MSG_NEWKEYS, 0);
	finish_send_packet(pvar);

	logprintf(LOG_LEVEL_VERBOSE, "%s: SSH2_MSG_NEWKEYS was sent.", __FUNCTION__);

	// SSH2_MSG_NEWKEYS を送り終わった以降のパケットは暗号化される必要が有る為、
	// 送信方向の暗号化を開始する。
	ssh2_set_newkeys(pvar, MODE_OUT);
	if (!CRYPT_start_encryption(pvar, 1, 0)) {
		// エラーは CRYPT_start_encryption() が通知済み
		// 暗号化を開始できなかったので、送信側を有効にしない
		return;
	}

	// 同様に、MACおよび圧縮を有効にする。
	pvar->ssh2_keys[MODE_OUT].mac.enabled = 1;
	pvar->ssh2_keys[MODE_OUT].comp.enabled = 1;
	enable_send_compression(pvar);

	pvar->kex->kex_status |= KEX_FLAG_NEWKEYS_SENT;

	if (pvar->kex->kex_strict) {
		logprintf(LOG_LEVEL_INFO, "%s: Strict kex is enabled, resetting sender sequence number %d", __FUNCTION__, pvar->ssh_state.sender_sequence_number);
		pvar->ssh_state.sender_sequence_number = 0;
	}

	// SSH2_MSG_NEWKEYS を既に受け取っていたらKEXは完了。次の処理に移る。
	if (pvar->kex->kex_status & KEX_FLAG_NEWKEYS_RECEIVED) {
		if ((pvar->kex->kex_status & KEX_FLAG_REKEYING)) {
			do_SSH2_dispatch_setup_for_transfer(pvar);
		}
		else {
			// 初回の SSH2_MSG_NEWKEYS の送受信が完了し、以降の通信は暗号化された状態になる
			ssh2_finish_encryption_setup(pvar);

			// 初回の鍵交換後はユーザ認証を開始する
			ssh2_prep_userauth(pvar);
		}
		pvar->kex->kex_status = KEX_FLAG_KEXDONE;
	}

	return;
}

/*
 * Diffie-Hellman Key Exchange Reply (SSH2_MSG_KEXDH_REPLY:31)
 *
 * return TRUE: 成功
 *        FALSE: 失敗
 */
static BOOL handle_SSH2_dh_kex_reply(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int bloblen, pklen;
	kex *kex = pvar->kex;
	Key *server_host_key = NULL;
	buffer_t *shared_secret = NULL;
	buffer_t *server_blob = NULL;
	buffer_t *server_host_key_blob = NULL;
	char *signature = NULL;
	char hash[SSH_DIGEST_MAX_LENGTH];
	int slen, hashlen;
	int r;

	u_char *server_public = NULL;
	BIGNUM *dh_server_pub = NULL;
	BIGNUM *pub_key = NULL;
	BIGNUM *dh_p = NULL;
	BOOL result = FALSE;
	char *emsg = NULL, emsg_tmp[1024]; // error message

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEXDH_REPLY was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	push_memdump("KEXDH_REPLY", "key exchange: receiving", data, len);

	/* K_S, server's public host key */
	if (get_stringb_from_payload(pvar, &server_host_key_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (K_S, server's public host key)", __FUNCTION__);
		goto out;
	}
	data = buffer_ptr(server_host_key_blob);
	bloblen = buffer_len(server_host_key_blob);

	push_memdump("KEXDH_REPLY", "server_host_key_blob", data, bloblen);

	memset(&server_host_key, 0, sizeof(server_host_key));
	server_host_key = key_from_blob(buffer_ptr(server_host_key_blob),
	                                buffer_len(server_host_key_blob));
	if (server_host_key == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: key_from_blob error", __FUNCTION__);
		emsg = emsg_tmp;
		goto out;
	}

	// known_hosts対応 (2006.3.20)
	if (server_host_key->type != get_ssh2_hostkey_type_from_algorithm(kex->hostkey_type)) {  // ホストキーの種別比較
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: type mismatch for decoded server_host_key_blob (kex:%s(%s) blob:%s)",
		            "handle_SSH2_dh_kex_reply",
		            get_ssh2_hostkey_type_name_from_algorithm(kex->hostkey_type),
		            get_ssh2_hostkey_algorithm_name(kex->hostkey_type),
		            get_ssh2_hostkey_type_name(server_host_key->type));
		emsg = emsg_tmp;
		goto out;
	}

	/* DH parameter f, server public DH key */
	if (get_stringb_from_payload(pvar, &server_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (DH parameter f, server public DH key)", __FUNCTION__);
		goto out;
	}
	server_public = buffer_ptr(server_blob); // data part of mpint
	pklen = buffer_len(server_blob);

	/* signed H */
	if (get_string_from_payload(pvar, &signature, &slen, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (signature of H)", __FUNCTION__);
		goto out;
	}

	push_memdump("KEXDH_REPLY", "signature", signature, slen);

	/* calc shared secret K */
	// 共通鍵の生成
	//   K = B^a mod p = g^(a*b) mod p
	// Writing using RFC 4253 notation:
	//   K = f^x mod p
	r = kex_dh_dec(kex, server_blob, &shared_secret);
	if (r != 0)
		goto out;

	/* calc and verify H */
	// ハッシュの計算
	// verify は ssh2_kex_finish() で行う
	hashlen = sizeof(hash);
	r = kex_dh_hash(
		kex->hash_alg,
		kex->client_version,
		kex->server_version,
		kex->my,
		kex->peer,
		server_host_key_blob,
		kex->client_pub,
		server_blob,
		shared_secret,
		hash, &hashlen);
	if (r != 0)
		goto out;

	{
		push_memdump("KEXDH_REPLY kex_dh_kex_hash", "my_kex", buffer_ptr(kex->my), buffer_len(kex->my));
		push_memdump("KEXDH_REPLY kex_dh_kex_hash", "peer_kex", buffer_ptr(kex->peer), buffer_len(kex->peer));

		push_memdump("KEXDH_REPLY kex_dh_kex_hash", "server_public", server_public, pklen);
		push_memdump("KEXDH_REPLY kex_dh_kex_hash", "shared_secret", buffer_ptr(shared_secret), buffer_len(shared_secret));

		push_memdump("KEXDH_REPLY kex_dh_kex_hash", "hash", hash, hashlen);
	}

	// TTSSHバージョン情報に表示するビット数を求めておく
	/*
	DH_get0_key(kex->dh, &pub_key, NULL);
	kex->client_key_bits = BN_num_bits(pub_key);
	dh_server_pub = BN_new();
	if (dh_server_pub == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE, "%s: Out of memory (1)", __FUNCTION__);
		emsg = emsg_tmp;
		goto out;
	}
	buffer_clear(server_blob);
	buffer_put_string(server_blob, server_public, pklen);
	buffer_rewind(server_blob);
	buffer_get_bignum2(server_blob, dh_server_pub);
	kex->server_key_bits = BN_num_bits(dh_server_pub);
	*/
	DH_get0_pqg(kex->dh, &dh_p, NULL, NULL);
	kex->dh_group_bits = BN_num_bits(dh_p);

	result = ssh2_kex_finish(pvar, hash, hashlen, shared_secret, server_host_key, signature, slen);
	if (!result) {
		// ホスト鍵の署名を検証できなかった。
		// 鍵を生成していないので、後続の処理を行わない
		goto out;
	}

	r = HOSTS_check_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport, server_host_key);
	if (r == TRUE) {
		// ホスト鍵の確認が成功したので、後続の処理を行う
		SSH_notify_host_OK(pvar);
		// known_hostsダイアログの呼び出したので、以降、何もしない。
	}

 out:
	SecureZeroMemory(hash, sizeof(hash));
	buffer_free(server_host_key_blob);
	free(signature);
	BN_clear_free(dh_server_pub);
	key_free(server_host_key);
	buffer_free(server_blob);
	buffer_free(shared_secret);
	buffer_free(kex->client_pub);
	kex->client_pub = NULL;
	DH_free(kex->dh);
	kex->dh = NULL;

	if (emsg)
		notify_fatal_error(pvar, emsg, TRUE);

	return result;
}

/*
 * Diffie-Hellman Group and Key Exchange Reply (SSH2_MSG_KEX_DH_GEX_REPLY:33)
 *
 * return TRUE: 成功
 *        FALSE: 失敗
 */
static BOOL handle_SSH2_dh_gex_reply(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int bloblen;
	kex *kex = pvar->kex;
	BIGNUM *dh_server_pub = NULL;
	BIGNUM *pub_key, *dh_p, *dh_g;
	buffer_t *shared_secret = NULL;
	buffer_t *server_host_key_blob = NULL;
	Key *server_host_key = NULL;
	char *signature = NULL;
	char hash[SSH_DIGEST_MAX_LENGTH];
	int slen, hashlen;
	int r;

	BOOL result = FALSE;
	char *emsg = NULL, emsg_tmp[1024]; // error message

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_DH_GEX_REPLY was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	push_memdump("DH_GEX_REPLY", "key exchange: receiving", data, len);

	/* K_S, server's public host key */
	if (get_stringb_from_payload(pvar, &server_host_key_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (K_S, server's public host key)", __FUNCTION__);
		goto error;
	}
	data = buffer_ptr(server_host_key_blob);
	bloblen = buffer_len(server_host_key_blob);

	push_memdump("DH_GEX_REPLY", "server_host_key_blob", data, bloblen);

	memset(&server_host_key, 0, sizeof(server_host_key));
	server_host_key = key_from_blob(buffer_ptr(server_host_key_blob),
	                                buffer_len(server_host_key_blob));
	if (server_host_key == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: key_from_blob error", __FUNCTION__);
		emsg = emsg_tmp;
		goto error;
	}

	// known_hosts対応 (2006.3.20)
	if (server_host_key->type != get_ssh2_hostkey_type_from_algorithm(kex->hostkey_type)) {  // ホストキーの種別比較
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: type mismatch for decoded server_host_key_blob (kex:%s(%s) blob:%s)",
		            "handle_SSH2_dh_gex_reply",
		            get_ssh2_hostkey_type_name_from_algorithm(kex->hostkey_type),
		            get_ssh2_hostkey_algorithm_name(kex->hostkey_type),
		            get_ssh2_hostkey_type_name(server_host_key->type));
		emsg = emsg_tmp;
		goto error;
	}

	/* DH parameter f, server public DH key */
	dh_server_pub = BN_new();
	if (dh_server_pub == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: Out of memory (1)", __FUNCTION__);
		emsg = emsg_tmp;
		goto error;
	}
	if (get_mpint_from_payload(pvar, dh_server_pub) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (DH parameter f, server public DH key)", __FUNCTION__);
		goto error;
	}

	/* signed H */
	if (get_string_from_payload(pvar, &signature, &slen, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (signature of H)", __FUNCTION__);
		goto error;
	}

	push_memdump("DH_GEX_REPLY", "signature", signature, slen);

	/* calc shared secret K */
	// 共通鍵の生成
	//   K = B^a mod p = g^(a*b) mod p
	// Writing using RFC 4253 notation:
	//   K = f^x mod p
	shared_secret = buffer_init();
	if (shared_secret == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: Out of memory (2)", __FUNCTION__);
		emsg = emsg_tmp;
		goto error;
	}
	if ((r = kex_dh_compute_key(kex, dh_server_pub, shared_secret)) != 0) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: kex_dh_compute_key (%d)", __FUNCTION__, r);
		emsg = emsg_tmp;
		goto error;
	}

	/* calc and verify H */
	// ハッシュの計算
	// verify は ssh2_kex_finish() で行う
	DH_get0_pqg(kex->dh, &dh_p, NULL, &dh_g);
	DH_get0_key(kex->dh, &pub_key, NULL);
	hashlen = sizeof(hash);
	r = kexgex_hash(
		kex->hash_alg,
		kex->client_version,
		kex->server_version,
		kex->my,
		kex->peer,
		server_host_key_blob,
		kex->min,
		kex->nbits,
		kex->max,
		dh_p, dh_g,
		pub_key,
		dh_server_pub,
		buffer_ptr(shared_secret), buffer_len(shared_secret),
		hash, &hashlen);
	if (r < 0) {
		goto error;
	}

	{
		push_memdump("DH_GEX_REPLY kexgex_hash", "my_kex", buffer_ptr(kex->my), buffer_len(kex->my));
		push_memdump("DH_GEX_REPLY kexgex_hash", "peer_kex", buffer_ptr(kex->peer), buffer_len(kex->peer));

		push_bignum_memdump("DH_GEX_REPLY kexgex_hash", "dh_server_pub", dh_server_pub);
		push_memdump("DH_GEX_REPLY kexgex_hash", "shared_secret", buffer_ptr(shared_secret), buffer_len(shared_secret));

		push_memdump("DH_GEX_REPLY kexgex_hash", "hash", hash, hashlen);
	}

	// TTSSHバージョン情報に表示するビット数を求めておく
	/*
	DH_get0_key(kex->dh, &pub_key, NULL);
	kex->client_key_bits = BN_num_bits(pub_key);
	kex->server_key_bits = BN_num_bits(dh_server_pub);
	*/
	kex->dh_group_bits = BN_num_bits(dh_p);

	result = ssh2_kex_finish(pvar, hash, hashlen, shared_secret, server_host_key, signature, slen);
	if (!result) {
		// ホスト鍵の署名を検証できなかった。
		// 鍵を生成していないので、後続の処理を行わない
		goto error;
	}

	r = HOSTS_check_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport, server_host_key);
	if (r == TRUE) {
		// ホスト鍵の確認が成功したので、後続の処理を行う
		SSH_notify_host_OK(pvar);
		// known_hostsダイアログの呼び出したので、以降、何もしない。
	}

error:
	SecureZeroMemory(hash, sizeof(hash));
	DH_free(kex->dh);
	kex->dh = NULL;
	BN_clear_free(dh_server_pub);
	buffer_free(shared_secret);
	key_free(server_host_key);
	buffer_free(server_host_key_blob);
	free(signature);

	if (emsg)
		notify_fatal_error(pvar, emsg, TRUE);

	return result;
}


/*
 * Elliptic Curve Diffie-Hellman Key Exchange Reply (SSH2_MSG_KEX_ECDH_REPLY:31)
 *
 * return TRUE: 成功
 *        FALSE: 失敗
 */
static BOOL handle_SSH2_ecdh_kex_reply(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int bloblen, pklen;
	kex *kex = pvar->kex;
	Key *server_host_key = NULL;
	buffer_t *shared_secret = NULL;
	buffer_t *server_blob = NULL;
	buffer_t *server_host_key_blob = NULL;
	char *signature = NULL;
	char hash[SSH_DIGEST_MAX_LENGTH];
	int slen, hashlen;
	int r;

	u_char *server_public = NULL;
	BOOL result = FALSE;
	char *emsg = NULL, emsg_tmp[1024]; // error message

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_ECDH_REPLY was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	push_memdump("KEX_ECDH_REPLY", "key exchange: receiving", data, len);

	/* K_S, server's public host key */
	if (get_stringb_from_payload(pvar, &server_host_key_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (K_S, server's public host key)", __FUNCTION__);
		goto out;
	}
	data = buffer_ptr(server_host_key_blob);
	bloblen = buffer_len(server_host_key_blob);

	push_memdump("KEX_ECDH_REPLY", "server_host_key_blob", data, bloblen);

	memset(&server_host_key, 0, sizeof(server_host_key));
	server_host_key = key_from_blob(buffer_ptr(server_host_key_blob),
	                                buffer_len(server_host_key_blob));
	if (server_host_key == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: key_from_blob error", __FUNCTION__);
		emsg = emsg_tmp;
		goto out;
	}

	// known_hosts対応 (2006.3.20)
	if (server_host_key->type != get_ssh2_hostkey_type_from_algorithm(kex->hostkey_type)) {  // ホストキーの種別比較
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: type mismatch for decoded server_host_key_blob (kex:%s(%s) blob:%s)",
		            "handle_SSH2_ecdh_kex_reply",
		            get_ssh2_hostkey_type_name_from_algorithm(kex->hostkey_type),
		            get_ssh2_hostkey_algorithm_name(kex->hostkey_type),
		            get_ssh2_hostkey_type_name(server_host_key->type));
		emsg = emsg_tmp;
		goto out;
	}

	/* Q_S, server public key */
	if (get_stringb_from_payload(pvar, &server_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (Q_S, server public key)", __FUNCTION__);
		goto out;
	}
	server_public = buffer_ptr(server_blob); // octet string (form, X, Y)
	pklen = buffer_len(server_blob);

	/* signed H */
	if (get_string_from_payload(pvar, &signature, &slen, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (signature of H)", __FUNCTION__);
		goto out;
	}

	push_memdump("KEX_ECDH_REPLY", "signature", signature, slen);

	/* calc shared secret K */
	// 共通鍵の生成
	//   (xk, yk) = dA * QB
	//   xk is a shared secret
	// Writing using RFC 5656 notation:
	//   (x', y') = d_C * Q_S
	//   x' is a shared secret K
	r = kex_ecdh_dec(kex, server_blob, &shared_secret);
	if (r != 0)
		goto out;

	/* calc and verify H */
	// ハッシュの計算
	// verify は ssh2_kex_finish() で行う
	hashlen = sizeof(hash);
	r = kex_ecdh_hash(
		kex->hash_alg,
		kex->client_version,
		kex->server_version,
		kex->my,
		kex->peer,
		server_host_key_blob,
		kex->client_pub,
		server_blob,
		shared_secret,
		hash, &hashlen);
	if (r < 0) {
		goto out;
	}

	{
		push_memdump("KEX_ECDH_REPLY ecdh_kex_reply", "my_kex", buffer_ptr(kex->my), buffer_len(kex->my));
		push_memdump("KEX_ECDH_REPLY ecdh_kex_reply", "peer_kex", buffer_ptr(kex->peer), buffer_len(kex->peer));

		push_memdump("KEX_ECDH_REPLY ecdh_kex_reply", "server_public", server_public, pklen);
		push_memdump("KEX_ECDH_REPLY ecdh_kex_reply", "shared_secret", buffer_ptr(shared_secret), buffer_len(shared_secret));

		push_memdump("KEX_ECDH_REPLY ecdh_kex_reply", "hash", hash, hashlen);
	}

	result = ssh2_kex_finish(pvar, hash, hashlen, shared_secret, server_host_key, signature, slen);
	if (!result) {
		// ホスト鍵の署名を検証できなかった。
		// 鍵を生成していないので、後続の処理を行わない
		goto out;
	}

	r = HOSTS_check_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport, server_host_key);
	if (r == TRUE) {
		// ホスト鍵の確認が成功したので、後続の処理を行う
		SSH_notify_host_OK(pvar);
		// known_hostsダイアログの呼び出したので、以降、何もしない。
	}

 out:
	SecureZeroMemory(hash, sizeof(hash));
	buffer_free(server_host_key_blob);
	free(signature);
	EC_KEY_free(kex->ec_client_key);
	kex->ec_client_key = NULL;
	key_free(server_host_key);
	buffer_free(server_blob);
	buffer_free(shared_secret);
	buffer_free(kex->client_pub);
	kex->client_pub = NULL;

	if (emsg)
		notify_fatal_error(pvar, emsg, TRUE);

	return result;
}


/*
 * Elliptic Curve Diffie-Hellman Key Exchange Reply (SSH2_MSG_KEX_ECDH_REPLY:31)
 *
 * return TRUE: 成功
 *        FALSE: 失敗
 */
static BOOL handle_SSH2_curve25519_kex_reply(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int bloblen, pklen;
	kex *kex = pvar->kex;
	Key *server_host_key = NULL;
	buffer_t *shared_secret = NULL;
	buffer_t *server_blob = NULL;
	buffer_t *server_host_key_blob = NULL;
	char *signature = NULL;
	char hash[SSH_DIGEST_MAX_LENGTH];
	int slen, hashlen;
	int r;

	u_char *server_public = NULL;
	BOOL result = FALSE;
	char *emsg = NULL, emsg_tmp[1024]; // error message

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_ECDH_REPLY was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	push_memdump("KEX_ECDH_REPLY", "key exchange: receiving", data, len);

	/* K_S, server's public host key */
	if (get_stringb_from_payload(pvar, &server_host_key_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (K_S, server's public host key)", __FUNCTION__);
		goto out;
	}
	data = buffer_ptr(server_host_key_blob);
	bloblen = buffer_len(server_host_key_blob);

	push_memdump("KEX_ECDH_REPLY", "server_host_key_blob", data, bloblen);

	memset(&server_host_key, 0, sizeof(server_host_key));
	server_host_key = key_from_blob(buffer_ptr(server_host_key_blob),
	                                buffer_len(server_host_key_blob));
	if (server_host_key == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: key_from_blob error", __FUNCTION__);
		emsg = emsg_tmp;
		goto out;
	}
	data += bloblen;

	// known_hosts対応
	if (server_host_key->type != get_ssh2_hostkey_type_from_algorithm(kex->hostkey_type)) {  // ホストキーの種別比較
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: type mismatch for decoded server_host_key_blob (kex:%s(%s) blob:%s)",
		            "handle_SSH2_curve25519_kex_reply",
		            get_ssh2_hostkey_type_name_from_algorithm(kex->hostkey_type),
		            get_ssh2_hostkey_algorithm_name(kex->hostkey_type),
		            get_ssh2_hostkey_type_name(server_host_key->type));
		emsg = emsg_tmp;
		goto out;
	}

	/* Q_S, server public key */
	if (get_stringb_from_payload(pvar, &server_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (Q_S, server public key)", __FUNCTION__);
		goto out;
	}
	server_public = buffer_ptr(server_blob); // 32 bytes public key
	pklen = buffer_len(server_blob);

	/* signed H */
	if (get_string_from_payload(pvar, &signature, &slen, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (signature of H)", __FUNCTION__);
		goto out;
	}

	push_memdump("KEX_ECDH_REPLY", "signature", signature, slen);

	/* calc shared secret K */
	// 共通鍵の生成
	//   (xk, yk) = dA * QB
	//   xk is a shared secret
	// Writing using RFC 5656 notation:
	//   (x', y') = d_C * Q_S
	//   K = stringify(x') ... x25519 shared secret
	r = kex_c25519_dec(kex, server_blob, &shared_secret);
	if (r != 0)
		goto out;

	/* calc and verify H */
	// ハッシュの計算
	// verify は ssh2_kex_finish() で行う
	hashlen = sizeof(hash);
	r = kex_c25519_hash(
		kex->hash_alg,
		kex->client_version,
		kex->server_version,
		kex->my,
		kex->peer,
		server_host_key_blob,
		kex->client_pub,
		server_blob,
		shared_secret,
		hash, &hashlen);
	if (r < 0) {
		goto out;
	}

	{
		push_memdump("KEX_ECDH_REPLY curve25519_kex_reply", "my_kex", buffer_ptr(kex->my), buffer_len(kex->my));
		push_memdump("KEX_ECDH_REPLY curve25519_kex_reply", "peer_kex", buffer_ptr(kex->peer), buffer_len(kex->peer));

		push_memdump("KEX_ECDH_REPLY curve25519_kex_reply", "server_public", server_public, pklen);
		push_memdump("KEX_ECDH_REPLY curve25519_kex_reply", "shared_secret", buffer_ptr(shared_secret), buffer_len(shared_secret));

		push_memdump("KEX_ECDH_REPLY curve25519_kex_reply", "hash", hash, hashlen);
	}

	result = ssh2_kex_finish(pvar, hash, hashlen, shared_secret, server_host_key, signature, slen);
	if (!result) {
		// ホスト鍵の署名を検証できなかった。
		// 鍵を生成していないので、後続の処理を行わない
		goto out;
	}

	r = HOSTS_check_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport, server_host_key);
	if (r == TRUE) {
		// ホスト鍵の確認が成功したので、後続の処理を行う
		SSH_notify_host_OK(pvar);
		// known_hostsダイアログの呼び出したので、以降、何もしない。
	}

 out:
	SecureZeroMemory(hash, sizeof(hash));
	buffer_free(server_host_key_blob);
	free(signature);
	key_free(server_host_key);
	SecureZeroMemory(kex->c25519_client_key, sizeof(kex->c25519_client_key));
	buffer_free(server_blob);
	buffer_free(shared_secret);
	buffer_free(kex->client_pub);
	kex->client_pub = NULL;

	if (emsg)
		notify_fatal_error(pvar, emsg, TRUE);

	return result;
}

/*
 * Key Exchange Method Using Hybrid Streamlined NTRU Prime sntrup761 and X25519 with SHA-512
 *   Reply (SSH2_MSG_KEX_ECDH_REPLY:31)
 *
 * return TRUE: 成功
 *        FALSE: 失敗
 */
static BOOL handle_SSH2_kem_sntrup761x25519_kex_reply(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int bloblen, pklen;
	kex *kex = pvar->kex;
	Key *server_host_key = NULL;
	buffer_t *shared_secret = NULL;
	buffer_t *server_blob = NULL;
	buffer_t *server_host_key_blob = NULL;
	char *signature = NULL;
	char hash[SSH_DIGEST_MAX_LENGTH];
	int slen, hashlen;
	int r;

	u_char *server_public = NULL;
	BOOL result = FALSE;
	char *emsg = NULL, emsg_tmp[1024]; // error message

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_ECDH_REPLY was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	push_memdump("KEX_ECDH_REPLY", "key exchange: receiving", data, len);

	/* K_S, server's public host key */
	if (get_stringb_from_payload(pvar, &server_host_key_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (K_S, server's public host key)", __FUNCTION__);
		goto out;
	}
	data = buffer_ptr(server_host_key_blob);
	bloblen = buffer_len(server_host_key_blob);

	push_memdump("KEX_ECDH_REPLY", "server_host_key_blob", data, bloblen);

	memset(&server_host_key, 0, sizeof(server_host_key));
	server_host_key = key_from_blob(buffer_ptr(server_host_key_blob), buffer_len(server_host_key_blob));
	if (server_host_key == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE, "%s: key_from_blob error", __FUNCTION__);
		emsg = emsg_tmp;
		goto out;
	}

	// known_hosts対応
	if (server_host_key->type != get_ssh2_hostkey_type_from_algorithm(kex->hostkey_type)) {  // ホストキーの種別比較
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: type mismatch for decoded server_host_key_blob (kex:%s(%s) blob:%s)",
		            "handle_SSH2_kem_sntrup761x25519_kex_reply",
		            get_ssh2_hostkey_type_name_from_algorithm(kex->hostkey_type),
		            get_ssh2_hostkey_algorithm_name(kex->hostkey_type),
		            get_ssh2_hostkey_type_name(server_host_key->type));
		emsg = emsg_tmp;
		goto out;
	}

	/* Q_S, server public key */
	if (get_stringb_from_payload(pvar, &server_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (Q_S, server public key)", __FUNCTION__);
		goto out;
	}
	server_public = buffer_ptr(server_blob); // 1039 byte sntrup761 public key + 32 bytes X25519 public key
	pklen = buffer_len(server_blob);

	/* signed H */
	if (get_string_from_payload(pvar, &signature, &slen, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (signature of H)", __FUNCTION__);
		goto out;
	}

	push_memdump("KEX_ECDH_REPLY", "signature", signature, slen);

	/* calc shared secret K */
	// 共通鍵の生成
	// Writing using RFC 9941 notation:
	//   Q_S --+-- c   ... sntrup761 ciphertext
	//         +-- K_B ... x25519 public key
	//   d_C           ... x25519 private key
	//   sk_C          ... sntrup761 private key
	//   (x', y') = d_C * K_B
	//   k_x25519 = stringify(x')       ... x25519 shared secret
	//   k_sntrup = Decaps(c, sk_C)     ... sntrup761 shared secret
	//   K = HASH(k_sntrup || k_x25519) ... hybrid shared secret
	r = kex_kem_sntrup761x25519_dec(kex, server_blob, &shared_secret);
	if (r != 0)
		goto out;

	/* calc and verify H */
	// ハッシュの計算
	// verify は ssh2_kex_finish() で行う
	hashlen = sizeof(hash);
	r = kex_kem_sntrup761x25519_hash(
		kex->hash_alg,
		kex->client_version,
		kex->server_version,
		kex->my,
		kex->peer,
		server_host_key_blob,
		kex->client_pub,
		server_blob,
		shared_secret,
		hash, &hashlen);
	if (r < 0) {
		goto out;
	}

	{
		push_memdump("KEX_ECDH_REPLY kem_sntrup761x25519_kex_reply", "my_kex", buffer_ptr(kex->my), buffer_len(kex->my));
		push_memdump("KEX_ECDH_REPLY kem_sntrup761x25519_kex_reply", "peer_kex", buffer_ptr(kex->peer), buffer_len(kex->peer));

		push_memdump("KEX_ECDH_REPLY kem_sntrup761x25519_kex_reply", "server_public", server_public, pklen);
		push_memdump("KEX_ECDH_REPLY kem_sntrup761x25519_kex_reply", "shared_secret", buffer_ptr(shared_secret),
		             buffer_len(shared_secret));

		push_memdump("KEX_ECDH_REPLY kem_sntrup761x25519_kex_reply", "hash", hash, hashlen);
	}

	// TTSSHバージョン情報に表示するキービット数を求めておく
	//   アルゴリズムから曲線サイズ・暗号学的強度が確定するので、ビット数は表示しない
	kex->client_key_bits = 0;
	kex->server_key_bits = 0;

	result = ssh2_kex_finish(pvar, hash, hashlen, shared_secret, server_host_key, signature, slen);
	if (!result) {
		// ホスト鍵の署名を検証できなかった。
		// 鍵を生成していないので、後続の処理を行わない
		goto out;
	}

	r = HOSTS_check_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport, server_host_key);
	if (r == TRUE) {
		// ホスト鍵の確認が成功したので、後続の処理を行う
		SSH_notify_host_OK(pvar);
		// known_hostsダイアログの呼び出したので、以降、何もしない。
	}

 out:
	SecureZeroMemory(hash, sizeof(hash));
	buffer_free(server_host_key_blob);
	free(signature);
	key_free(server_host_key);
	SecureZeroMemory(kex->c25519_client_key, sizeof(kex->c25519_client_key));
	SecureZeroMemory(kex->sntrup761_client_key, sizeof(kex->sntrup761_client_key));
	buffer_free(server_blob);
	buffer_free(shared_secret);
	buffer_free(kex->client_pub);
	kex->client_pub = NULL;

	if (emsg)
		notify_fatal_error(pvar, emsg, TRUE);

	return result;
}

/*
 * PQ/T Hybrid Key Exchange with ML-KEM
 *   Reply (SSH_MSG_KEX_HYBRID_REPLY:31)
 *
 * return TRUE: 成功
 *        FALSE: 失敗
 */
static BOOL handle_SSH2_kem_mlkem768x25519_kex_reply(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int bloblen, pklen;
	kex *kex = pvar->kex;
	Key *server_host_key = NULL;
	buffer_t *shared_secret = NULL;
	buffer_t *server_blob = NULL;
	buffer_t *server_host_key_blob = NULL;
	char *signature = NULL;
	char hash[SSH_DIGEST_MAX_LENGTH];
	int slen, hashlen;
	int r;

	u_char *server_public = NULL;
	BOOL result = FALSE;
	char *emsg = NULL, emsg_tmp[1024]; // error message

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_KEX_HYBRID_REPLY was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	push_memdump("KEX_HYBRID_REPLY", "key exchange: receiving", data, len);

	/* K_S, server's public host key */
	if (get_stringb_from_payload(pvar, &server_host_key_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (K_S, server's public host key)", __FUNCTION__);
		goto out;
	}
	data = buffer_ptr(server_host_key_blob);
	bloblen = buffer_len(server_host_key_blob);

	push_memdump("KEX_HYBRID_REPLY", "server_host_key_blob", data, bloblen);

	memset(&server_host_key, 0, sizeof(server_host_key));
	server_host_key = key_from_blob(buffer_ptr(server_host_key_blob), buffer_len(server_host_key_blob));
	if (server_host_key == NULL) {
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE, "%s: key_from_blob error", __FUNCTION__);
		emsg = emsg_tmp;
		goto out;
	}

	// known_hosts対応
	if (server_host_key->type != get_ssh2_hostkey_type_from_algorithm(kex->hostkey_type)) {  // ホストキーの種別比較
		_snprintf_s(emsg_tmp, sizeof(emsg_tmp), _TRUNCATE,
		            "%s: type mismatch for decoded server_host_key_blob (kex:%s(%s) blob:%s)",
		            "handle_SSH2_kem_mlkem768x25519_kex_reply",
		            get_ssh2_hostkey_type_name_from_algorithm(kex->hostkey_type),
		            get_ssh2_hostkey_algorithm_name(kex->hostkey_type),
		            get_ssh2_hostkey_type_name(server_host_key->type));
		emsg = emsg_tmp;
		goto out;
	}

	/* S_REPLY, server public key */
	if (get_stringb_from_payload(pvar, &server_blob) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (S_REPLY, server public key)", __FUNCTION__);
		goto out;
	}
	server_public = buffer_ptr(server_blob); // 1088 byte mlkem768 public key + 32 bytes X25519 public key
	pklen = buffer_len(server_blob);

	/* signed H */
	if (get_string_from_payload(pvar, &signature, &slen, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (signature of H)", __FUNCTION__);
		goto out;
	}

	push_memdump("KEX_HYBRID_REPLY", "signature", signature, slen);

	/* calc shared secret K */
	// 共通鍵の生成
	// Writing using draft-ietf-sshm-mlkem-hybrid-kex notation:
	//   S_REPLY --+-- S_CT2 ... mlkem768 ciphertext
	//             +-- S_PK1 ... x25519 public key
	//   d_C                 ... x25519 private key
	//   sk_C                ... mlkem768 private key
	//   (x', y') = d_C * S_PK1
	//   K_CL = stringify(x')       ... x25519 shared secret
	//   K_PQ = Decaps(S_CT2, sk_C) ... mlkem768 shared secret
	//   K = HASH(K_PQ || K_CL)     ... hybrid shared secret
	r = kex_kem_mlkem768x25519_dec(kex, server_blob, &shared_secret);
	if (r != 0)
		goto out;

	/* calc and verify H */
	// ハッシュの計算
	// verify は ssh2_kex_finish() で行う
	hashlen = sizeof(hash);
	r = kex_kem_mlkem768x25519_hash(
		kex->hash_alg,
		kex->client_version,
		kex->server_version,
		kex->my,
		kex->peer,
		server_host_key_blob,
		kex->client_pub,
		server_blob,
		shared_secret,
		hash, &hashlen);
	if (r < 0) {
		goto out;
	}

	{
		push_memdump("KEX_HYBRID_REPLY kem_mlkem768x25519_kex_reply", "my_kex", buffer_ptr(kex->my), buffer_len(kex->my));
		push_memdump("KEX_HYBRID_REPLY kem_mlkem768x25519_kex_reply", "peer_kex", buffer_ptr(kex->peer), buffer_len(kex->peer));

		push_memdump("KEX_HYBRID_REPLY kem_mlkem768x25519_kex_reply", "server_public", server_public, pklen);
		push_memdump("KEX_HYBRID_REPLY kem_mlkem768x25519_kex_reply", "shared_secret", buffer_ptr(shared_secret),
		             buffer_len(shared_secret));

		push_memdump("KEX_HYBRID_REPLY kem_mlkem768x25519_kex_reply", "hash", hash, hashlen);
	}

	result = ssh2_kex_finish(pvar, hash, hashlen, shared_secret, server_host_key, signature, slen);
	if (!result) {
		// ホスト鍵の署名を検証できなかった。
		// 鍵を生成していないので、後続の処理を行わない
		goto out;
	}

	r = HOSTS_check_host_key(pvar, pvar->ssh_state.hostname, pvar->ssh_state.tcpport, server_host_key);
	if (r == TRUE) {
		// ホスト鍵の確認が成功したので、後続の処理を行う
		SSH_notify_host_OK(pvar);
		// known_hostsダイアログの呼び出したので、以降、何もしない。
	}

 out:
	SecureZeroMemory(hash, sizeof(hash));
	buffer_free(server_host_key_blob);
	free(signature);
	key_free(server_host_key);
	SecureZeroMemory(kex->c25519_client_key, sizeof(kex->c25519_client_key));
	SecureZeroMemory(kex->mlkem768_client_key, sizeof(kex->mlkem768_client_key));
	buffer_free(server_blob);
	buffer_free(shared_secret);
	buffer_free(kex->client_pub);
	kex->client_pub = NULL;

	if (emsg)
		notify_fatal_error(pvar, emsg, TRUE);

	return result;
}


// KEXにおいてサーバから返ってくる 31 番メッセージに対するハンドラ
static BOOL handle_SSH2_dh_common_reply(PTInstVar pvar)
{
	switch (pvar->kex->kex_type) {
		case KEX_DH_GRP1_SHA1:
		case KEX_DH_GRP14_SHA1:
		case KEX_DH_GRP14_SHA256:
		case KEX_DH_GRP16_SHA512:
		case KEX_DH_GRP18_SHA512:
			handle_SSH2_dh_kex_reply(pvar);
			break;
		case KEX_DH_GEX_SHA1:
		case KEX_DH_GEX_SHA256:
			handle_SSH2_dh_gex_group(pvar);
			break;
		case KEX_ECDH_SHA2_256:
		case KEX_ECDH_SHA2_384:
		case KEX_ECDH_SHA2_521:
			handle_SSH2_ecdh_kex_reply(pvar);
			break;
		case KEX_CURVE25519_SHA256_OLD:
		case KEX_CURVE25519_SHA256:
			handle_SSH2_curve25519_kex_reply(pvar);
			break;
		case KEX_SNTRUP761X25519_SHA512_OLD:
		case KEX_SNTRUP761X25519_SHA512:
			handle_SSH2_kem_sntrup761x25519_kex_reply(pvar);
			break;
		case KEX_MLKEM768X25519_SHA256:
			handle_SSH2_kem_mlkem768x25519_kex_reply(pvar);
			break;
		default:
			// TODO
			break;
	}

	return TRUE;
}


static void do_SSH2_dispatch_setup_for_transfer(PTInstVar pvar)
{
	pvar->kex->kex_status = KEX_FLAG_KEXDONE;

	SSH2_dispatch_init(pvar, 6);
	SSH2_dispatch_add_range_message(SSH2_MSG_GLOBAL_REQUEST, SSH2_MSG_CHANNEL_FAILURE);
	SSH2_dispatch_add_message(SSH2_MSG_KEXINIT);
}


static BOOL handle_SSH2_newkeys(PTInstVar pvar)
{
	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_NEWKEYS was received(DH key generation is completed).");

	// ログ採取の終了 (2005.3.7 yutaka)
	if (LogLevel(pvar, LOG_LEVEL_SSHDUMP)) {
		save_memdump(LOGDUMP);
	}
	finish_memdump();

	pvar->kex->kex_status |= KEX_FLAG_NEWKEYS_RECEIVED;

	// SSH2_MSG_NEWKEYS 受信後は相手からのパケットは暗号化されてくるので、
	// 受信方向の暗号化(復号)を有効にする。
	ssh2_set_newkeys(pvar, MODE_IN);
	if (!CRYPT_start_encryption(pvar, 0, 1)) {
		// エラーは CRYPT_start_encryption() が通知済み
		// 復号を開始できなかったので、受信側を有効にしない
		return FALSE;
	}

	// 同様に、MACおよび圧縮を有効にする。
	pvar->ssh2_keys[MODE_IN].mac.enabled = 1;
	pvar->ssh2_keys[MODE_IN].comp.enabled = 1;
	enable_recv_compression(pvar);

	if (pvar->kex->kex_strict) {
		logprintf(LOG_LEVEL_INFO, "%s: Strict kex is enabled, resetting receiver sequence number %d", __FUNCTION__, pvar->ssh_state.receiver_sequence_number);
		pvar->ssh_state.receiver_sequence_number = 0;
	}

	SSH2_dispatch_add_message(SSH2_MSG_EXT_INFO);

	// SSH2_MSG_NEWKEYS を既に送っていたらKEXは完了。次の処理に移る。
	if (pvar->kex->kex_status & KEX_FLAG_NEWKEYS_SENT) {
		if (pvar->kex->kex_status & KEX_FLAG_REKEYING) {
			int i;
			Channel_t *c;

			do_SSH2_dispatch_setup_for_transfer(pvar);

			// 送らずバッファに保存しておいたデータを送る
			for (i = 0 ; i < channel_max_num ; i++) {
				c = &channels[i];
				if (c->used) {
					ssh2_channel_retry_send_bufchain(pvar, c);
				}
			}
		}
		else {
			// 初回の SSH2_MSG_NEWKEYS の送受信が完了し、以降の通信は暗号化された状態になる
			ssh2_finish_encryption_setup(pvar);

			// 初回の鍵交換後はユーザ認証を開始する
			ssh2_prep_userauth(pvar);
		}
		pvar->kex->kex_status = KEX_FLAG_KEXDONE;
	}

	return TRUE;
}

static void ssh2_prep_userauth(PTInstVar pvar)
{
	unsigned int type = (1 << SSH_AUTH_PASSWORD) | (1 << SSH_AUTH_RSA) |
	                    (1 << SSH_AUTH_TIS) | (1 << SSH_AUTH_PAGEANT);

	// 認証方式の設定
	AUTH_set_supported_auth_types(pvar, type);

	// 認証ダイアログを表示する
	AUTH_advance_to_next_cred(pvar);
}

// ユーザ認証の開始
BOOL do_SSH2_userauth(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	char *s;
	unsigned char *outmsg;
	int len;

	// すでにログイン処理を行っている場合は、SSH2_MSG_SERVICE_REQUESTの送信は
	// しないことにする。OpenSSHでは支障ないが、Tru64 UNIXではサーバエラーとなってしまうため。
	// (2005.3.10 yutaka)
	// Cisco 12.4.11T でもこの現象が発生する模様。
	// 認証メソッド none の時点で SSH2_MSG_SERVICE_REQUEST を送信している。
	// (2007.10.26 maya)
	if (pvar->userauth_retry_count > 0
	 || pvar->tryed_ssh2_authlist == TRUE) {
		return do_SSH2_authrequest(pvar);
		/* NOT REACHED */
	}

	// start user authentication
	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		return FALSE;
	}
	s = "ssh-userauth";
	if (buffer_put_string(msg, s, strlen(s)) != 0) {
		goto error;
	}
	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_SERVICE_REQUEST, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	buffer_free(msg);

	SSH2_dispatch_init(pvar, 4);
	SSH2_dispatch_add_message(SSH2_MSG_SERVICE_ACCEPT);

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_SERVICE_REQUEST was sent at do_SSH2_userauth().");

	return TRUE;

error:
	buffer_free(msg);
	return FALSE;
}


static BOOL handle_SSH2_service_accept(PTInstVar pvar)
{
	char *svc = NULL;
	int svc_len;

	if (get_string_from_payload(pvar, &svc, &svc_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (service name)", __FUNCTION__);
	}
	logprintf(LOG_LEVEL_VERBOSE, "SSH2_MSG_SERVICE_ACCEPT was received. service-name=%s", NonNull(svc));

	SSH2_dispatch_init(pvar, 5);
	if (pvar->auth_state.cur_cred.method == SSH_AUTH_TIS) {
		// keyboard-interactive method
		SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_INFO_REQUEST);
	}
	else if (pvar->auth_state.cur_cred.method == SSH_AUTH_PAGEANT) {
		// Pageant
		SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_PK_OK);
	}
	else if (pvar->auth_state.cur_cred.method == SSH_AUTH_PASSWORD) {
		SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_PASSWD_CHANGEREQ);
	}
	SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_SUCCESS);
	SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_FAILURE);
	SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_BANNER);
	SSH2_dispatch_add_message(SSH2_MSG_EXT_INFO);

	free(svc);

	return do_SSH2_authrequest(pvar);
}


/*
 * SSH_MSG_EXT_INFO:
 *     byte       SSH_MSG_EXT_INFO (value 7)
 *     uint32     nr-extensions
 *     repeat the following 2 fields "nr-extensions" times:
 *       string   extension-name
 *       string   extension-value (binary)
 */

static BOOL handle_SSH2_ext_info(PTInstVar pvar)
{
	unsigned int num_of_exts, i;
	unsigned char *ext_name = NULL, *ext_val = NULL;
	unsigned int ext_name_len, ext_val_len;
	char *new_payload_buffer = NULL;

	logputs(LOG_LEVEL_INFO, "SSH2_EXT_INFO was received.");

	if (!get_uint32_from_payload(pvar, &num_of_exts)) {
		logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (nr-extensions)", __FUNCTION__);
		goto err;
	}
	logprintf(LOG_LEVEL_VERBOSE, "%s: %d extensions", __FUNCTION__, num_of_exts);

	for (i=0; i<num_of_exts; i++) {
		if (!get_string_from_payload(pvar, &ext_name, &ext_name_len, TRUE)) {
			logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (extension-name)", __FUNCTION__);
			goto err;
		}
		if (strcmp(ext_name, "server-sig-algs") == 0) {
			if (!get_namelist_from_payload(pvar, &ext_val, &ext_val_len)) {
				logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (extension-value)", __FUNCTION__);
				goto err;
			}
			if (pvar->kex->server_sig_algs) {
				logprintf(LOG_LEVEL_WARNING, "%s: update server-sig-algs, old=%s, new=%s",
				          __FUNCTION__, pvar->kex->server_sig_algs, ext_val);
				free(pvar->kex->server_sig_algs);
			}
			pvar->kex->server_sig_algs = _strdup(ext_val);
			logprintf(LOG_LEVEL_VERBOSE, "%s: extension: server-sig-algs, value: %s", __FUNCTION__, ext_val);
		}
		else {
			if (!get_string_from_payload(pvar, &ext_val, &ext_val_len, TRUE)) {
				logprintf(LOG_LEVEL_WARNING, "%s: payload corrupted. (extension-value)", __FUNCTION__);
				goto err;
			}
			logprintf(LOG_LEVEL_VERBOSE, "%s: extension: %s, value: %s", __FUNCTION__, ext_name, ext_val);
		}

		free(ext_name);
		free(ext_val);
		ext_name = NULL;
		ext_val = NULL;
	}


	return TRUE;

err:
	free(ext_name);
	free(ext_val);
	return FALSE;
}

/*
 * ユーザ認証の試行が失敗したあとの処理
 *   自動ログインのときはエラーを表示して終了する
 *   そうでなければ、ユーザ名は固定して認証ダイアログを再表示する (SSH1 と同じ)
 * サーバから SSH2_MSG_USERAUTH_FAILURE を受け取ったときのほか、
 * 手元で署名を作れなかったとき (セキュリティキーの操作がキャンセルされたなど) にも使う
 */
static void ssh2_userauth_failed(PTInstVar pvar)
{
	if (pvar->ssh2_autologin == 1 && !pvar->auth_state.partial_success) {
		char uimsg[MAX_UIMSG];
		// SSH2自動ログインが有効の場合は、リトライは行わない。
		UTIL_get_lang_msg("MSG_SSH_AUTH_FAILURE_ERROR", pvar,
		                  "SSH2 auto-login error: user authentication failed.");
		strncpy_s(uimsg, sizeof(uimsg), pvar->UIMsg, _TRUNCATE);

		if (pvar->ssh2_authlist != NULL || strlen(pvar->ssh2_authlist) != 0) {
			if ((pvar->auth_state.supported_types & (1 << pvar->ssh2_authmethod)) == 0) {
				// 使用した認証メソッドはサポートされていなかった
				UTIL_get_lang_msg("MSG_SSH_SERVER_UNSUPPORT_AUTH_METHOD_ERROR", pvar,
				                  "\nAuthentication method is not supported by server.");
				strncat_s(uimsg, sizeof(uimsg), pvar->UIMsg, _TRUNCATE);
			}
		}
		notify_fatal_error(pvar, uimsg, TRUE);
		return;
	}

	// 認証ダイアログは PostMessage で表示されるので、ここで再入することはない
	AUTH_set_generic_mode(pvar);
	AUTH_advance_to_next_cred(pvar);
	pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_CREDENTIALS;
	try_send_credentials(pvar);
}

// ユーザ認証パケットの構築
BOOL do_SSH2_authrequest(PTInstVar pvar)
{
	buffer_t *msg = NULL;
	char *s, *username;
	unsigned char *outmsg;
	int len;
	char *connect_id = "ssh-connection";

	msg = buffer_init();
	if (msg == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		return FALSE;
	}

	// ペイロードの構築
	username = pvar->auth_state.user;  // ユーザ名
	if (buffer_put_string(msg, username, strlen(username)) != 0 ||
	    buffer_put_string(msg, connect_id, strlen(connect_id)) != 0) {
		goto error;
	}

	if (!pvar->tryed_ssh2_authlist) { // "none"メソッドの送信
		// 認証リストをサーバから取得する。
		// SSH2_MSG_USERAUTH_FAILUREが返るが、サーバにはログは残らない。
		// (2007.4.27 yutaka)
		s = "none";  // method name
		if (buffer_put_string(msg, s, strlen(s)) != 0) {
			goto error;
		}

	} else if (pvar->auth_state.cur_cred.method == SSH_AUTH_PASSWORD) { // パスワード認証
		// password authentication method
		s = "password";
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||
		    buffer_put_char(msg, 0) != 0) {
			goto error;
		}

		if (pvar->ssh2_autologin == 1) { // SSH2自動ログイン
			s = pvar->ssh2_password;
		} else {
			s = pvar->auth_state.cur_cred.password;  // パスワード
		}
		if (buffer_put_string(msg, s, strlen(s)) != 0) {
			goto error;
		}

	} else if (pvar->auth_state.cur_cred.method == SSH_AUTH_TIS) { // keyboard-interactive (2005.3.12 yutaka)
		s = "keyboard-interactive";  // method name
		if (buffer_put_string(msg, s, strlen(s)) != 0) {
			goto error;
		}
		s = "";  // language tag
		if (buffer_put_string(msg, s, strlen(s)) != 0) {
			goto error;
		}
		s = "";  // submethods
		if (buffer_put_string(msg, s, strlen(s)) != 0) {
			goto error;
		}

		SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_INFO_REQUEST);

	} else if (pvar->auth_state.cur_cred.method == SSH_AUTH_RSA) { // 公開鍵認証
		buffer_t *signbuf = NULL;
		buffer_t *blob = NULL;
		int bloblen;
		char *signature = NULL;
		int siglen;
		Key *keypair = pvar->auth_state.cur_cred.key_pair;
		ssh_keyalgo keyalgo;
		char *keyalgo_name;

		if (get_SSH2_publickey_blob(pvar, &blob, &bloblen) != 0) {
			goto error;
		}

		keyalgo = choose_SSH2_keysign_algorithm(pvar, keypair->type);
		keyalgo_name = get_ssh2_hostkey_algorithm_name(keyalgo);

		// step1
		signbuf = buffer_init();
		if (signbuf == NULL) {
			buffer_free(blob);
			goto error;
		}
		// セッションID
		if (buffer_put_string(signbuf, pvar->kex->session_id, pvar->kex->session_id_len) != 0 ||
		    buffer_put_char(signbuf, SSH2_MSG_USERAUTH_REQUEST) != 0) {
			goto error;
		}
		s = username;  // ユーザ名
		if (buffer_put_string(signbuf, s, strlen(s)) != 0) {
			goto error;
		}
		s = connect_id;
		if (buffer_put_string(signbuf, s, strlen(s)) != 0) {
			goto error;
		}
		s = "publickey";
		if (buffer_put_string(signbuf, s, strlen(s)) != 0 ||
		    buffer_put_char(signbuf, 1) != 0) { // true
			goto error;
		}

		s = keyalgo_name;
		if (buffer_put_string(signbuf, s, strlen(s)) != 0) {
			goto error;
		}

		s = buffer_ptr(blob);
		if (buffer_put_string(signbuf, s, bloblen) != 0) {
			goto error;
		}

		// 署名の作成
		if (generate_SSH2_keysign(keypair, &signature, &siglen, buffer_ptr(signbuf), buffer_len(signbuf), keyalgo, pvar->cv->HWin, pvar->settings.SecurityKeyHint) == FALSE) {
			// 署名を作れなかった (セキュリティキーの操作がキャンセルされた、タイムアウトしたなど)。
			// 何も送らずに戻ると認証が先へ進まなくなるので、認証の失敗として扱う。
			logprintf(LOG_LEVEL_ERROR, "%s: cannot sign with the %s key. Treat as an authentication failure.",
			          __FUNCTION__, ssh_key_type(keypair->type));
			buffer_free(blob);
			buffer_free(signbuf);
			buffer_free(msg);
			pvar->userauth_retry_count++;
			ssh2_userauth_failed(pvar);
			return TRUE;
		}

		// step3
		s = "publickey";
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||
		    buffer_put_char(msg, 1) != 0) { // true
			goto error;
		}

		s = keyalgo_name;
		if (buffer_put_string(msg, s, strlen(s)) != 0) {
			goto error;
		}

		s = buffer_ptr(blob);
		if (buffer_put_string(msg, s, bloblen) != 0 ||
		    buffer_put_string(msg, signature, siglen) != 0) {
			goto error;
		}

		buffer_free(blob);
		buffer_free(signbuf);
		free(signature);

	} else if (pvar->auth_state.cur_cred.method == SSH_AUTH_PAGEANT) { // Pageant
		unsigned char *puttykey;
		unsigned char *keytype_name, *keyalgo_name;
		ssh_keytype keytype;
		ssh_keyalgo keyalgo;

		s = "publickey";
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||
		    buffer_put_char(msg, 0) != 0) { // false
			goto error;
		}

		if (pvar->pageant_keycurrent != 0) {
			// 直前の鍵をスキップ
			len = get_uint32_MSBfirst(pvar->pageant_curkey);
			pvar->pageant_curkey += 4 + len;
			// 直前の鍵のコメントをスキップ
			len = get_uint32_MSBfirst(pvar->pageant_curkey);
			pvar->pageant_curkey += 4 + len;
			// 次の鍵の位置へ来る
		}
		puttykey = pvar->pageant_curkey;

		// 鍵種別から利用する署名アルゴリズムを決定する
		len = get_uint32_MSBfirst(puttykey+4);
		keytype_name = puttykey + 8;
		keytype = get_hostkey_type_from_name(keytype_name);
		keyalgo = choose_SSH2_keysign_algorithm(pvar, keytype);
		keyalgo_name = get_ssh2_hostkey_algorithm_name(keyalgo);

		// アルゴリズムをコピーする
		len = strlen(keyalgo_name);
		if (buffer_put_string(msg, keyalgo_name, len) != 0) {
			goto error;
		}

		// 鍵をコピーする
		len = get_uint32_MSBfirst(puttykey);
		puttykey += 4;
		if (buffer_put_string(msg, puttykey, len) != 0) {
			goto error;
		}
		puttykey += len;

		pvar->pageant_keycurrent++;

		SSH2_dispatch_add_message(SSH2_MSG_USERAUTH_PK_OK);

	} else {
		goto error;

	}

	// パケット送信
	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_USERAUTH_REQUEST, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	{
		logprintf(LOG_LEVEL_VERBOSE,
				  "SSH2_MSG_USERAUTH_REQUEST was sent %s(). (method %d)",
				  __FUNCTION__,
				  pvar->auth_state.cur_cred.method);
#if defined(SSH2_DEBUG)
		logprintf_hexdump(LOG_LEVEL_SSHDUMP,
						  buffer_ptr(msg), len,
						  "send %s:%d %s() len=%d",
						  __FILE__, __LINE__,
						  __FUNCTION__, len);
#endif
	}
	buffer_free(msg);

	return TRUE;

error:
	buffer_free(msg);

	return FALSE;
}


//
// SSH2 heartbeat procedure
//
// NAT環境において、SSHクライアントとサーバ間で通信が発生しなかった場合、
// ルータが勝手にNATテーブルをクリアすることがあり、SSHコネクションが
// 切れてしまうことがある。定期的に、クライアントからダミーパケットを
// 送信することで対処する。(2004.12.10 yutaka)
//
// モードレスダイアログからパケット送信するように変更。(2007.12.26 yutaka)
//
#define WM_SEND_HEARTBEAT (WM_USER + 1)

static LRESULT CALLBACK ssh_heartbeat_dlg_proc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp)
{

	switch (msg) {
		case WM_INITDIALOG:
			return FALSE;

		case WM_SEND_HEARTBEAT:
			{
			PTInstVar pvar = (PTInstVar)wp;
			buffer_t *msg;
			char *s;
			unsigned char *outmsg;
			int len;

			msg = buffer_init();
			if (msg == NULL) {
				// TODO: error check
				logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
				return FALSE;
			}
			s = "ssh-heartbeat";
			buffer_put_string(msg, s, strlen(s));
			len = buffer_len(msg);
			if (SSHv1(pvar)) {
				outmsg = begin_send_packet(pvar, SSH_MSG_IGNORE, len);
			} else {
				outmsg = begin_send_packet(pvar, SSH2_MSG_IGNORE, len);
			}
			memcpy(outmsg, buffer_ptr(msg), len);
			finish_send_packet(pvar);
			buffer_free(msg);
			if (SSHv1(pvar)) {
				logputs(LOG_LEVEL_SSHDUMP, "SSH_MSG_IGNORE was sent at ssh_heartbeat_dlg_proc().");
			} else {
				logputs(LOG_LEVEL_SSHDUMP, "SSH2_MSG_IGNORE was sent at ssh_heartbeat_dlg_proc().");
			}
			}
			return TRUE;
			break;

		case WM_COMMAND:
			switch (wp) {
			}

			switch (LOWORD(wp)) {
				case IDOK:
					{
					return TRUE;
					}

				case IDCANCEL:
					TTEndDialog(hWnd, 0);
					return TRUE;
				default:
					return FALSE;
			}
			break;

		case WM_CLOSE:
			// closeボタンが押下されても window が閉じないようにする。
			return TRUE;

		case WM_DESTROY:
			return TRUE;

		default:
			return FALSE;
	}
	return TRUE;
}


static unsigned __stdcall ssh_heartbeat_thread(void *p)
{
	static int instance = 0;
	PTInstVar pvar = (PTInstVar)p;
	time_t tick;

	// すでに実行中なら何もせずに返る。
	if (instance > 0)
		return 0;
	instance++;

	for (;;) {
		// ソケットがクローズされたらスレッドを終わる
		if (pvar->socket == INVALID_SOCKET)
			break;

		// 一定時間無通信であれば、サーバへダミーパケットを送る
		// 閾値が0であれば何もしない。
		tick = time(NULL) - pvar->ssh_heartbeat_tick;
		if (pvar->session_settings.ssh_heartbeat_overtime > 0 &&
			tick > pvar->session_settings.ssh_heartbeat_overtime) {

			SendMessage(pvar->ssh_hearbeat_dialog, WM_SEND_HEARTBEAT, (WPARAM)pvar, 0);
		}

		Sleep(100); // yield
	}

	instance = 0;

	return 0;
}

static void start_ssh_heartbeat_thread(PTInstVar pvar)
{
	HANDLE thread = INVALID_HANDLE_VALUE;
	unsigned tid;
	HWND hDlgWnd;

	// モードレスダイアログを作成。ハートビート用なのでダイアログは非表示のままと
	// するので、リソースIDはなんでもよい。
	hDlgWnd = CreateDialog(hInst, MAKEINTRESOURCE(IDD_SSHSCP_PROGRESS),
               pvar->cv->HWin, (DLGPROC)ssh_heartbeat_dlg_proc);
	pvar->ssh_hearbeat_dialog = hDlgWnd;

	// TTSSHは thread-safe ではないのでスレッド内からのパケット送信は不可。(2007.12.26 yutaka)
	thread = (HANDLE)_beginthreadex(NULL, 0, ssh_heartbeat_thread, pvar, 0, &tid);
	if (thread == 0) {
		// TODO:
		thread = INVALID_HANDLE_VALUE;
	}
	pvar->ssh_heartbeat_thread = thread;
}

// スレッドの停止 (2004.12.27 yutaka)
void halt_ssh_heartbeat_thread(PTInstVar pvar)
{
	if (pvar->ssh_heartbeat_thread != INVALID_HANDLE_VALUE) {
		WaitForSingleObject(pvar->ssh_heartbeat_thread, INFINITE);
		CloseHandle(pvar->ssh_heartbeat_thread);
		pvar->ssh_heartbeat_thread = INVALID_HANDLE_VALUE;

		DestroyWindow(pvar->ssh_hearbeat_dialog);
	}
}


static BOOL handle_SSH2_userauth_success(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	buffer_t *msg;
	char *s;
	unsigned char *outmsg;
	Channel_t *c;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_USERAUTH_SUCCESS was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	logprintf_hexdump(LOG_LEVEL_SSHDUMP,
						data, len - 1,
						"receive %s:%d %s() len=%d",
						__FILE__, __LINE__,
						__FUNCTION__, len - 1);

	// パスワードの破棄 (2006.8.22 yutaka)
	if (pvar->settings.remember_password == 0) {
		destroy_malloced_string(&pvar->auth_state.cur_cred.password);
	}

	// 認証OK
	pvar->userauth_success = 1;
	pvar->auth_state.partial_success = 0;

	// ディスパッチルーチンの再設定
	do_SSH2_dispatch_setup_for_transfer(pvar);

	if (pvar->nosession) {
		// start forwarding
		FWD_prep_forwarding(pvar);
		FWD_enter_interactive_mode(pvar);
	}
	else {
		// チャネル設定
		// FWD_prep_forwarding()でshell IDを使うので、先に設定を持ってくる。(2005.7.3 yutaka)
		if (pvar->use_subsystem) {
			c = ssh2_channel_new(pvar, CHAN_SES_WINDOW_DEFAULT, CHAN_SES_PACKET_DEFAULT, TYPE_SUBSYSTEM_GEN, -1);
		}
		else {
			c = ssh2_channel_new(pvar, CHAN_SES_WINDOW_DEFAULT, CHAN_SES_PACKET_DEFAULT, TYPE_SHELL, -1);
		}

		if (c == NULL) {
			UTIL_get_lang_msg("MSG_SSH_NO_FREE_CHANNEL", pvar,
					  "Could not open new channel. TTSSH is already opening too many channels.");
			notify_fatal_error(pvar, pvar->UIMsg, TRUE);
			return FALSE;
		}
		// シェルのIDを取っておく
		pvar->shell_id = c->self_id;

		// シェルオープン
		msg = buffer_init();
		if (msg == NULL) {
			// TODO: error check
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return FALSE;
		}
		s = "session";
		if (buffer_put_string(msg, s, strlen(s)) != 0 ||    // ctype
		    buffer_put_int(msg, c->self_id) != 0 ||         // self (channel number)
		    buffer_put_int(msg, c->local_window) != 0 ||    // local_window
		    buffer_put_int(msg, c->local_maxpacket) != 0) { // local_maxpacket
			return FALSE;
		}
		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_OPEN, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		{
			logprintf(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN was sent at %s().", __FUNCTION__);
			logprintf_hexdump(LOG_LEVEL_SSHDUMP,
							  buffer_ptr(msg), len,
							  "send %s:%d %s() len=%d",
							  __FILE__, __LINE__,
							  __FUNCTION__, len);
		}
		buffer_free(msg);
	}

	// ハートビート・スレッドの開始 (2004.12.11 yutaka)
	start_ssh_heartbeat_thread(pvar);

	logputs(LOG_LEVEL_VERBOSE, "User authentication is successful and SSH heartbeat thread is starting.");

	return TRUE;
}


static BOOL handle_SSH2_userauth_failure(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	char *auth_method_list = NULL;
	int auth_method_list_len;
	int partial;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_USERAUTH_FAILURE was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	logprintf_hexdump(LOG_LEVEL_SSHDUMP,
					  data, len - 1,
					  "receive %s:%d %s() len=%d",
					  __FILE__, __LINE__,
					  __FUNCTION__, len - 1);

	// 認証方式リストの取得
	if (get_string_from_payload(pvar, &auth_method_list, &auth_method_list_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (authentications that can continue)", __FUNCTION__);
		goto err;
	}
	// partial success
	if (get_boolean_from_payload(pvar, &partial) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (partial success)", __FUNCTION__);
		goto err;
	}

	// 有効な認証方式がない場合
	if (auth_method_list == NULL || strlen(auth_method_list) == 0) {
		UTIL_get_lang_msg("MSG_SSH_SERVER_NO_AUTH_METHOD_ERROR", pvar,
		                  "The server doesn't have valid authentication method.");
		notify_fatal_error(pvar, pvar->UIMsg, TRUE);
		goto err;
	}

	// partial が TRUE のときは次の認証の準備をする
	if (partial) {
		logprintf(LOG_LEVEL_VERBOSE, "Authenticated using \"%s\" with partial success.", auth_method_list);

		// はじめて次の認証を要するとき
		if (!pvar->auth_state.partial_success) {
			// autologin を無効にする
			pvar->ssh2_autologin = 0;

			// この接続は複数認証要求をしている
			pvar->auth_state.multiple_required_auth = 1;
		}

		// 覚えている password をクリアして次の認証に備える
		SecureZeroMemory(pvar->ssh2_password, sizeof(pvar->ssh2_password));

		// 次の認証の認証方式が、直前に成功した認証方式にならないよう初期化する
		pvar->ssh2_authmethod = SSH_AUTH_NONE;
	}

	// 認証ダイアログの準備
	//   tryed_ssh2_authlist が FALSE のとき = まだ実際の認証を試行をしていない（none の返事が帰ってきたところ）
	//     CheckAuthListFirst が TRUE のときは、表示中のダイアログが変更される
	//   partial が TRUE のとき
	//     "次の認証" のために、このあと表示されるダイアログで利用される
	if (!pvar->tryed_ssh2_authlist || partial) {
		unsigned int type = 0;

		pvar->tryed_ssh2_authlist = TRUE;
		pvar->auth_state.partial_success = partial;

		// 認証ダイアログのラジオボタンを更新
		if (strstr(auth_method_list, "password")) {
			type |= (1 << SSH_AUTH_PASSWORD);
		}
		if (strstr(auth_method_list, "publickey")) {
			type |= (1 << SSH_AUTH_RSA);
			type |= (1 << SSH_AUTH_PAGEANT);
		}
		if (strstr(auth_method_list, "keyboard-interactive")) {
			type |= (1 << SSH_AUTH_TIS);
		}
		if (!AUTH_set_supported_auth_types(pvar, type))
			return FALSE;

		pvar->ssh2_authlist = _strdup(auth_method_list);  // 不要になったらフリーすること
		logprintf(LOG_LEVEL_VERBOSE, "method list from server: %s", auth_method_list);

		if (pvar->auth_state.partial_success) {
			// 複数認証時、ダイアログを出す処理へ
			goto auth;
		}

		if (pvar->ssh2_authmethod == SSH_AUTH_TIS &&
		    pvar->ask4passwd &&
		    pvar->session_settings.CheckAuthListFirst &&
		    pvar->auth_state.auth_dialog != NULL) {
			// challenge で ask4passwd のとき、認証メソッド一覧を自動取得した後
			// 自動的に TIS ダイアログを出すために OK を押す
			SendMessage(pvar->auth_state.auth_dialog, WM_COMMAND, IDOK, 0);
		}
		else {
			// ひとまず none で試行して返ってきたところなので、実際のログイン処理へ
			//   CheckAuthListFirst が TRUE の場合は認証方式が確定していないので、ログイン処理は行われない
			do_SSH2_authrequest(pvar);
		}

		goto out;
	}

	// none ではない実際の認証の試行に失敗した

	// TCP connection closed
	//notify_closed_connection(pvar);

	// retry countの追加
	if (pvar->auth_state.cur_cred.method != SSH_AUTH_PAGEANT) {
		pvar->userauth_retry_count++;
	}
	else {
		if (pvar->pageant_keycount <= pvar->pageant_keycurrent ||
		    pvar->pageant_keyfinal) {
			// 全ての鍵を試し終わった
			// または、TRUE でのログインに失敗してここに来た
			safefree(pvar->pageant_key);
			pvar->userauth_retry_count++;
		}
		else {
			// まだ鍵がある
			do_SSH2_authrequest(pvar);
			goto out;
		}
	}

	// 追加認証のとき
	// またはユーザ認証に失敗したとき
auth:
	free(auth_method_list);

	ssh2_userauth_failed(pvar);

	return TRUE;

out:
	free(auth_method_list);
	return TRUE;

err:
	free(auth_method_list);
	return FALSE;
}

void sanitize_str(buffer_t *buff, unsigned char *src, size_t srclen)
{
	unsigned char *start = src;
	int cplen = 0;
	unsigned int i;

	if (srclen == 0)
		return;

	for (i=0; i<srclen; i++) {
		if (src[i] < 0x20 && src[i] != '\t') {
			if (cplen > 0) {
				buffer_put(buff, start, cplen);
			}

			if (src[i] == '\r') {
				buffer_put(buff, "\r\n", 2);

				if (i < srclen - 1 && src[i+1] == '\n') {
					i++;
				}
			}
			else if (src[i] == '\n') {
				buffer_put(buff, "\r\n", 2);
			}

			start = src + i + 1;
			cplen = 0;
		}
		else {
			cplen++;
		}
	}

	if (cplen > 0) {
		buffer_put(buff, start, cplen);
	}

	buffer_put(buff, "\0", 1);
}

/**
 *	UTF-8 文字列を受信文字列に変換する
 */
static char *ConvertReceiveStr(TComVar *cv, char *strU8, size_t *len)
{
	TTTSet *pts = cv->ts;
	return MakeOutputStringConvU8(strU8, pts->KanjiCode, pts->KanjiIn, pts->KanjiOut, pts->JIS7KatakanaSend, len);
}

/*
 * SSH_MSG_USERAUTH_BANNER:
 *    byte      SSH_MSG_USERAUTH_BANNER
 *    string    message in ISO-10646 UTF-8 encoding
 *    string    language tag
 */
static BOOL handle_SSH2_userauth_banner(PTInstVar pvar)
{
	char *message = NULL, *ltag = NULL;
	int message_len, ltag_len;
	char *new_payload_buffer = NULL;

	logputs(LOG_LEVEL_INFO, "SSH2_MSG_USERAUTH_BANNER was received.");

	if (!get_string_from_payload(pvar, &message, &message_len, TRUE)) {
		logprintf(LOG_LEVEL_WARNING, "%s: banner payload corrupted.", __FUNCTION__);
		goto out;
	}

	if (message_len > 0) {
		char *msg;
		wchar_t *msgW;

		if (pvar->authbanner_buffer == NULL) {
			pvar->authbanner_buffer = buffer_init();
		}
		else {
			buffer_clear(pvar->authbanner_buffer);
		}

		if (pvar->authbanner_buffer != NULL) {
			sanitize_str(pvar->authbanner_buffer, message, message_len);
			msg = buffer_ptr(pvar->authbanner_buffer);
			message_len = buffer_len(pvar->authbanner_buffer) - 1;	// NUL Terminate 分は数えない
		}
		else {
			// メモリ確保失敗時は変換前の文字列を表示する。
			// ただ、C0 制御文字をそのまま表示しようとするので望ましくないかも。
			msg = message;
		}

		switch (pvar->settings.AuthBanner) {
		case 0:
			break;
		case 1:
			if (pvar->authbanner_buffer != NULL) {
				// 受信文字列に変換する
				size_t msglen_s;
				msg = ConvertReceiveStr(pvar->cv, msg, &msglen_s);
				message_len = (int)msglen_s;
				new_payload_buffer = msg;
				pvar->ssh_state.payload_datastart = 0;
				pvar->ssh_state.payload_datalen = message_len;
			}
			else {
				pvar->ssh_state.payload_datastart = 4;
				pvar->ssh_state.payload_datalen = message_len;
			}
			break;
		case 2:
			msgW = ToWcharU8(msg);
			if (msgW) {
				MessageBoxW(pvar->cv->HWin, msgW, L"Authentication Banner", MB_OK | MB_ICONINFORMATION);
				free(msgW);
			}
			break;
		case 3:
			msgW = ToWcharU8(msg);
			if (msgW) {
				NotifySetIconID(pvar->cv, hInst, pvar->settings.IconID);
				NotifyInfoMessageW(pvar->cv, msgW, L"Authentication Banner");
				NotifySetIconID(pvar->cv, NULL, 0);
				free(msgW);
			}
			break;
		}
		logprintf(LOG_LEVEL_NOTICE, "Banner len: %d, Banner message: %s.", message_len, msg);
	}
	else {
		logprintf(LOG_LEVEL_VERBOSE, "Empty banner");
	}

	if (!get_string_from_payload(pvar, &ltag, &ltag_len, TRUE)) {
		logprintf(LOG_LEVEL_WARNING, "%s: langtag payload corrupted.", __FUNCTION__);
		goto out;
	}

	if (ltag_len > 0) {
		logprintf(LOG_LEVEL_NOTICE, "Banner ltag len: %d, Banner Language Tag: %s", ltag_len, ltag);
	}
	else {
		logprintf(LOG_LEVEL_VERBOSE, "Empty Language Tag");
	}

	if (new_payload_buffer) {
		pvar->ssh_state.payload = new_payload_buffer;
	}

out:
	free(message);
	free(ltag);

	return TRUE;
}


// SSH2 メッセージ 60 番の処理関数
//
// SSH2 では以下のメッセージが 60 番へ重複して割り当てられている。
//
// * SSH2_MSG_USERAUTH_INFO_REQUEST (keyboard-interactive)
// * SSH2_MSG_USERAUTH_PK_OK (publickey / Tera Term では Pageant 認証のみ)
// * SSH2_MSG_USERAUTH_PASSWD_CHANGEREQ (password)
//
// 現状の実装では同じメッセージ番号が存在できないので、
// 60 番はこの関数で受け、method によって対応するハンドラ関数に振り分ける。
//
BOOL handle_SSH2_userauth_msg60(PTInstVar pvar)
{
	if (pvar->auth_state.cur_cred.method == SSH_AUTH_TIS) {
		return handle_SSH2_userauth_inforeq(pvar);
	}
	else if (pvar->auth_state.cur_cred.method == SSH_AUTH_PAGEANT) {
		return handle_SSH2_userauth_pkok(pvar);
	}
	else if (pvar->auth_state.cur_cred.method == SSH_AUTH_PASSWORD) {
		return handle_SSH2_userauth_passwd_changereq(pvar);
	}
	else {
		return FALSE;
	}

	return TRUE; // not reached
}

BOOL handle_SSH2_userauth_inforeq(PTInstVar pvar)
{
	// SSH2_MSG_USERAUTH_INFO_REQUEST
	char *data;
	unsigned int len;
	unsigned int echo;
	unsigned int i;
	char *name = NULL, *inst = NULL, *lang = NULL;
	int name_len, inst_len, lang_len;
	char lprompt[512] = "";
	char *prompt = NULL;
	int prompt_len = 0;
	char *prompt_disp = NULL;
	size_t prompt_disp_len = 0;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_USERAUTH_INFO_REQUEST was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	logprintf_hexdump(LOG_LEVEL_SSHDUMP,
					  data, len,
					  "receive %s:%d %s() len=%d",
					  __FILE__, __LINE__,
					  __FUNCTION__, len);

	///////// step1
	// get string
	if (get_string_from_payload(pvar, &name, &name_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (name)", __FUNCTION__);
		goto err;
	}
	if (get_string_from_payload(pvar, &inst, &inst_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (instruction)", __FUNCTION__);
		goto err;
	}
	if (get_string_from_payload(pvar, &lang, &lang_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (language tag)", __FUNCTION__);
		goto err;
	}
	if (strlen(inst) > 0) {
		strncat_s(lprompt, sizeof(lprompt), inst, _TRUNCATE);
		strncat_s(lprompt, sizeof(lprompt), "\r\n", _TRUNCATE);
	}
	if (strlen(lang) > 0) {
		strncat_s(lprompt, sizeof(lprompt), lang, _TRUNCATE);
		strncat_s(lprompt, sizeof(lprompt), "\r\n", _TRUNCATE);
	}

	logprintf(LOG_LEVEL_VERBOSE, "%s: user=%s, inst=%s, lang=%s", __FUNCTION__,
	          NonNull(name), NonNull(inst), NonNull(lang));

	// num-prompts
	if (!get_uint32_from_payload(pvar, &pvar->userauth_inforeq_num)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (num-prompts)", __FUNCTION__);
		goto err;
	}

	logprintf(LOG_LEVEL_VERBOSE, "%s: prompts=%d", __FUNCTION__, pvar->userauth_inforeq_num);

	///////// step2
	// サーバへパスフレーズを送る
	buffer_free(pvar->userauth_infores);
	pvar->userauth_infores = buffer_init();
	if (pvar->userauth_infores == NULL) {
		// TODO: error check
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto err;
	}
	if (buffer_put_int(pvar->userauth_infores, pvar->userauth_inforeq_num) != 0) {
		goto err;
	}

	// パスワード変更の場合、メッセージがあれば、表示する。(2010.11.11 yutaka)
	if (pvar->userauth_inforeq_num == 0) {
		if (strlen(lprompt) > 0)
			MessageBox(pvar->cv->HWin, lprompt, "USERAUTH INFO_REQUEST", MB_OK | MB_ICONINFORMATION);
	}

	if (pvar->userauth_inforeq_num > 0) {
		// すべてのプロンプトをここで読み込む
		buffer_free(pvar->userauth_inforeq_prompts);
		pvar->userauth_inforeq_prompts = buffer_init();

		for (i = 0; i < pvar->userauth_inforeq_num; i++) {
			// get string
			if (get_string_from_payload(pvar, &prompt, &prompt_len, TRUE) != 1) {
				logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (prompt %d)", __FUNCTION__, i);
				goto err;
			}

			// get boolean
			if (get_boolean_from_payload(pvar, &echo) != 1) {
				logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (echo %d)", __FUNCTION__, i);
				goto err;
			}

			logprintf(LOG_LEVEL_VERBOSE, "%s:   prompt[%d]=\"%s\", echo=%d", __FUNCTION__,
			          i, prompt, prompt_len);

			// バッファに保存
			if (buffer_put_string(pvar->userauth_inforeq_prompts, prompt, prompt_len) != 0 ||
			    buffer_put_int(pvar->userauth_inforeq_prompts, echo) != 0) {
				goto err;
			}

			free(prompt);
		}
		buffer_rewind(pvar->userauth_inforeq_prompts);

		// 1個目のプロンプトでダイアログを表示
		if (buffer_get_string(pvar->userauth_inforeq_prompts, &prompt_disp, &prompt_disp_len) != 0) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer put error", __FUNCTION__);
			goto err;
		}
		if (buffer_get_int(pvar->userauth_inforeq_prompts, &echo) != 0) {
			logprintf(LOG_LEVEL_ERROR, "%s: missing echo.", __FUNCTION__);
			free(prompt_disp);
			goto err;
		}

		// keyboard-interactive method
		if (pvar->auth_state.cur_cred.method == SSH_AUTH_TIS) {
			AUTH_set_TIS_mode(pvar, prompt_disp, (int)prompt_disp_len, echo);
			AUTH_advance_to_next_cred(pvar);
			pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_CREDENTIALS;
			//try_send_credentials(pvar);
		}

		free(prompt_disp);
	}
	else {
		// プロンプトがない場合はすぐに送信する
		SSH2_send_userauth_infores(pvar);
	}

	return TRUE;

err:
	free(prompt);
	free(prompt_disp);

	return FALSE;
}

void SSH2_send_userauth_infores(PTInstVar pvar)
{
	int len;
	int echo;
	char *s;
	char *prompt_disp = NULL;
	size_t prompt_disp_len = 0;
	unsigned char *outmsg;

	if (pvar->userauth_inforeq_num) {
		// ダイアログへの入力（レスポンス）を保持
		s = pvar->auth_state.cur_cred.password;
		if (buffer_put_string(pvar->userauth_infores, s, strlen(s)) != 0) {
			return;
		}
	}

	pvar->userauth_inforeq_index++;

	if (pvar->userauth_inforeq_index < pvar->userauth_inforeq_num) {
		// 次のプロンプトでダイアログを表示
		if (buffer_get_string(pvar->userauth_inforeq_prompts, &prompt_disp, &prompt_disp_len) != 0) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer put error", __FUNCTION__);
			return;
		}
		if (buffer_get_int(pvar->userauth_inforeq_prompts, &echo) != 0) {
			logprintf(LOG_LEVEL_ERROR, "%s: missing echo.", __FUNCTION__);
			free(prompt_disp);
			return;
		}

		// keyboard-interactive method
		if (pvar->auth_state.cur_cred.method == SSH_AUTH_TIS) {
			AUTH_set_TIS_mode(pvar, prompt_disp, (int)prompt_disp_len, echo);
			AUTH_advance_to_next_cred(pvar);
			pvar->ssh_state.status_flags &= ~STATUS_DONT_SEND_CREDENTIALS;
			//try_send_credentials(pvar);
		}

		free(prompt_disp);
		return;
	}

	len = buffer_len(pvar->userauth_infores);
	outmsg = begin_send_packet(pvar, SSH2_MSG_USERAUTH_INFO_RESPONSE, len);
	memcpy(outmsg, buffer_ptr(pvar->userauth_infores), len);
	finish_send_packet(pvar);
	{
		logprintf(LOG_LEVEL_VERBOSE,
		          "SSH2_MSG_USERAUTH_INFO_RESPONSE was sent %s().",
		          __FUNCTION__);
		logprintf_hexdump(LOG_LEVEL_SSHDUMP,
		                  buffer_ptr(pvar->userauth_infores), buffer_len(pvar->userauth_infores),
		                  "send %s:%d %s() len=%d",
		                  __FILE__, __LINE__,
		                  __FUNCTION__, buffer_len(pvar->userauth_infores));
	}

	pvar->userauth_inforeq_num = 0;
	pvar->userauth_inforeq_index = 0;
	buffer_free(pvar->userauth_inforeq_prompts);
	pvar->userauth_inforeq_prompts = NULL;
	buffer_free(pvar->userauth_infores);
	pvar->userauth_infores = NULL;

	return;
}

typedef struct {
	unsigned char *pubkey;
	unsigned char *data;
	int datalen;
	int *outlen;
	int signflags;
	unsigned char *signedmsg;
} pageant_sign_req_t;

// UTIL_call_with_owner_window() から別スレッドで呼ばれる。
static void pageant_sign(HWND owner, void *arg)
{
	pageant_sign_req_t *req = (pageant_sign_req_t *)arg;

	(void)owner;  // Pageant には渡せない
	req->signedmsg = putty_sign_ssh2_key(req->pubkey, req->data, req->datalen,
	                                     req->outlen, req->signflags);
}

BOOL handle_SSH2_userauth_pkok(PTInstVar pvar)
{
	// SSH2_MSG_USERAUTH_PK_OK
	char *data;
	unsigned int len;
	buffer_t *msg = NULL;
	char *s, *username;
	unsigned char *outmsg;
	char *connect_id = "ssh-connection";

	unsigned char *puttykey;
	buffer_t *signbuf;
	unsigned char *signedmsg;
	int signedlen;
	pageant_sign_req_t sign_req;

	unsigned char *keytype_name, *keyalgo_name;
	ssh_keytype keytype;
	ssh_keyalgo keyalgo;
	ssh_agentflag signflag;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_USERAUTH_PK_OK was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	logprintf_hexdump(LOG_LEVEL_SSHDUMP,
					  data, len,
					  "receive %s:%d %s() len=%d",
					  __FILE__, __LINE__,
					  __FUNCTION__, len);

	username = pvar->auth_state.user;  // ユーザ名

	// 署名するデータを作成
	signbuf = buffer_init();
	if (signbuf == NULL) {
		safefree(pvar->pageant_key);
		return FALSE;
	}
	if (buffer_put_string(signbuf, pvar->kex->session_id, pvar->kex->session_id_len) != 0 ||
	    buffer_put_char(signbuf, SSH2_MSG_USERAUTH_REQUEST) != 0) {
		return FALSE;
	}
	s = username;  // ユーザ名
	if (buffer_put_string(signbuf, s, strlen(s)) != 0) {
		return FALSE;
	}
	s = connect_id;
	if (buffer_put_string(signbuf, s, strlen(s)) != 0) {
		return FALSE;
	}
	s = "publickey";
	if (buffer_put_string(signbuf, s, strlen(s)) != 0 ||
	    buffer_put_char(signbuf, 1) != 0) { // true
		return FALSE;
	}

	puttykey = pvar->pageant_curkey;

	// 鍵種別から利用する署名アルゴリズムを決定する
	len = get_uint32_MSBfirst(puttykey+4);
	keytype_name = puttykey + 8;
	keytype = get_hostkey_type_from_name(keytype_name);
	keyalgo = choose_SSH2_keysign_algorithm(pvar, keytype);
	keyalgo_name = get_ssh2_hostkey_algorithm_name(keyalgo);
	signflag = get_ssh2_agent_flag(keyalgo);

	// アルゴリズムをコピーする
	len = strlen(keyalgo_name);
	if (buffer_put_string(signbuf, keyalgo_name, len) != 0) {
		return FALSE;
	}

	// 鍵をコピーする
	len = get_uint32_MSBfirst(puttykey);
	puttykey += 4;
	if (buffer_put_string(signbuf, puttykey, len) != 0) {
		return FALSE;
	}
	puttykey += len;

	// Pageant に署名してもらう
	// Pageant がセキュリティキーの操作などでダイアログを表示することがある。
	// PuTTY-CAC はその時点の前面ウィンドウをダイアログの親にするので、
	// Tera Term の前面にダイアログが出るよう、見えないウィンドウを前面に出して待つ。
	// 待っている間も Tera Term が「応答なし」にならない。
	ZeroMemory(&sign_req, sizeof(sign_req));
	sign_req.pubkey = pvar->pageant_curkey;
	sign_req.data = buffer_ptr(signbuf);
	sign_req.datalen = buffer_len(signbuf);
	sign_req.outlen = &signedlen;
	sign_req.signflags = signflag;
	UTIL_call_with_owner_window(pvar->cv->HWin, pageant_sign, &sign_req);
	signedmsg = sign_req.signedmsg;
	buffer_free(signbuf);
	if (signedmsg == NULL) {
		// Pageant が署名を返さなかった (セキュリティキーの操作がキャンセルされたなど)。
		// FALSE を返すと何も送らずに止まってしまうので、サーバに鍵を拒否されたときと
		// 同じように扱う。まだ鍵があれば次の鍵を試し、なければ認証の失敗とする。
		if (pvar->pageant_keycurrent < pvar->pageant_keycount) {
			logprintf(LOG_LEVEL_ERROR, "%s: Pageant did not sign with the %s key. Try the next key.",
			          __FUNCTION__, ssh_key_type(keytype));
			do_SSH2_authrequest(pvar);
		}
		else {
			logprintf(LOG_LEVEL_ERROR, "%s: Pageant did not sign with the %s key. Treat as an authentication failure.",
			          __FUNCTION__, ssh_key_type(keytype));
			safefree(pvar->pageant_key);
			pvar->userauth_retry_count++;
			ssh2_userauth_failed(pvar);
		}
		return TRUE;
	}


	// ペイロードの構築
	msg = buffer_init();
	if (msg == NULL) {
		safefree(pvar->pageant_key);
		safefree(signedmsg);
		return FALSE;
	}
	s = username;  // ユーザ名
	if (buffer_put_string(msg, s, strlen(s)) != 0) {
		return FALSE;
	}
	s = connect_id;
	if (buffer_put_string(msg, s, strlen(s)) != 0) {
		return FALSE;
	}
	s = "publickey";
	if (buffer_put_string(msg, s, strlen(s)) != 0 ||
	    buffer_put_char(msg, 1) != 0) { // true
		return FALSE;
	}

	puttykey = pvar->pageant_curkey;

	// アルゴリズムをコピーする
	len = strlen(keyalgo_name);
	if (buffer_put_string(msg, keyalgo_name, len) != 0) {
		return FALSE;
	}

	// 鍵をコピーする
	len = get_uint32_MSBfirst(puttykey);
	puttykey += 4;
	if (buffer_put_string(msg, puttykey, len) != 0) {
		return FALSE;
	}
	puttykey += len;

	// 署名されたデータ
	len  = get_uint32_MSBfirst(signedmsg);
	if (buffer_put_string(msg, signedmsg + 4, len) != 0) {
		return FALSE;
	}
	free(signedmsg);

	// パケット送信
	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_USERAUTH_REQUEST, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	{
		logprintf(LOG_LEVEL_VERBOSE,
				  "%s: sending SSH2_MSG_USERAUTH_REQUEST method=publickey",
				  __FUNCTION__);
		logprintf_hexdump(LOG_LEVEL_SSHDUMP,
						  buffer_ptr(msg), len,
						  "send %s:%d %s() len=%d",
						  __FILE__, __LINE__,
						  __FUNCTION__, len);
	}
	buffer_free(msg);

	pvar->pageant_keyfinal = TRUE;

	return TRUE;
}

#define PASSWD_MAXLEN 150

struct change_password {
	PTInstVar pvar;
	const char *prompt;		// サーバからのメッセージ(UTF-8)
	char passwd[PASSWD_MAXLEN];
	char new_passwd[PASSWD_MAXLEN];
};

static INT_PTR CALLBACK passwd_change_dialog(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
	char old_passwd[PASSWD_MAXLEN];
	char new_passwd[PASSWD_MAXLEN];
	char retype_passwd[PASSWD_MAXLEN];
	static struct change_password *cp;
	char uimsg[MAX_UIMSG];
	static PTInstVar pvar;
	wchar_t *promptW;

	switch (msg) {
	case WM_INITDIALOG:
		cp = (struct change_password *)lParam;
		pvar = cp->pvar;

		GetWindowText(dlg, uimsg, sizeof(uimsg));
		UTIL_get_lang_msg("DLG_PASSCHG_TITLE", pvar, uimsg);
		SetWindowText(dlg, pvar->UIMsg);

		GetDlgItemText(dlg, IDC_PASSWD_CHANGEREQ_MSG, uimsg, sizeof(uimsg));
		UTIL_get_lang_msg("DLG_PASSCHG_MESSAGE", pvar, uimsg);
		SetDlgItemText(dlg, IDC_PASSWD_CHANGEREQ_MSG, pvar->UIMsg);

		GetDlgItemText(dlg, IDC_OLD_PASSWD_LABEL, uimsg, sizeof(uimsg));
		UTIL_get_lang_msg("DLG_PASSCHG_OLDPASSWD", pvar, uimsg);
		SetDlgItemText(dlg, IDC_OLD_PASSWD_LABEL, pvar->UIMsg);

		GetDlgItemText(dlg, IDC_NEW_PASSWD_LABEL, uimsg, sizeof(uimsg));
		UTIL_get_lang_msg("DLG_PASSCHG_NEWPASSWD", pvar, uimsg);
		SetDlgItemText(dlg, IDC_NEW_PASSWD_LABEL, pvar->UIMsg);

		GetDlgItemText(dlg, IDC_CONFIRM_PASSWD_LABEL, uimsg, sizeof(uimsg));
		UTIL_get_lang_msg("DLG_PASSCHG_CONFIRMPASSWD", pvar, uimsg);
		SetDlgItemText(dlg, IDC_CONFIRM_PASSWD_LABEL, pvar->UIMsg);

		// サーバからのメッセージ(パスワードの条件など)を表示する
		// 内側の余白をなくし、上の文字と左端をそろえる
		SendDlgItemMessage(dlg, IDC_PASSWD_CHANGEREQ_PROMPT, EM_SETMARGINS,
		                   EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(0, 0));
		promptW = ToWcharU8(cp->prompt);
		if (promptW != NULL) {
			wchar_t *crlf = NormalizeLineBreakCRLF(promptW);
			SetDlgItemTextW(dlg, IDC_PASSWD_CHANGEREQ_PROMPT, crlf);
			free(crlf);
			free(promptW);
		}

		SetFocus(GetDlgItem(dlg, IDC_OLD_PASSWD));

		CenterWindow(dlg, GetParent(dlg));

		return FALSE;

	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDOK:
			SendMessage(GetDlgItem(dlg, IDC_OLD_PASSWD), WM_GETTEXT , sizeof(old_passwd), (LPARAM)old_passwd);
			SendMessage(GetDlgItem(dlg, IDC_NEW_PASSWD), WM_GETTEXT , sizeof(new_passwd), (LPARAM)new_passwd);
			SendMessage(GetDlgItem(dlg, IDC_CONFIRM_PASSWD), WM_GETTEXT , sizeof(retype_passwd), (LPARAM)retype_passwd);

			if (strcmp(new_passwd, retype_passwd) != 0) {
				UTIL_get_lang_msg("MSG_PASSCHG_MISMATCH", pvar, "Mismatch; try again.");
				MessageBox(NULL, pvar->UIMsg, "ERROR", MB_OK | MB_ICONEXCLAMATION);
				return FALSE;
			}

			if (new_passwd[0] == 0) {
				// ダイアログを開いてすぐに Return を押してしまった時の対策の為、
				// とりあえず新パスワードが空の場合をはじいておく。
				// c.f. Ticket: #38970
				return FALSE;
			}

			strncpy_s(cp->passwd, sizeof(cp->passwd), old_passwd, _TRUNCATE);
			strncpy_s(cp->new_passwd, sizeof(cp->new_passwd), new_passwd, _TRUNCATE);

			TTEndDialog(dlg, 1); // dialog close
			return TRUE;

		case IDCANCEL:
			// 接続を切る
			notify_closed_connection(pvar, "authentication cancelled");
			TTEndDialog(dlg, 0); // dialog close
			return TRUE;
		}
	}

	return FALSE;
}

BOOL handle_SSH2_userauth_passwd_changereq(PTInstVar pvar)
{
	int len;
	INT_PTR ret;
	buffer_t *msg = NULL;
	char *s, *username;
	unsigned char *outmsg;
	char *connect_id = "ssh-connection";
	char *info = NULL, *lang = NULL;
	int info_len, lang_len;
	struct change_password cp;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_USERAUTH_PASSWD_CHANGEREQ was received.");

	if (get_string_from_payload(pvar, &info, &info_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (prompt)", __FUNCTION__);
		goto err;
	}
	if (get_string_from_payload(pvar, &lang, &lang_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (language tag)", __FUNCTION__);
		goto err;
	}

	logprintf(LOG_LEVEL_VERBOSE, "%s: info=%s, lang=%s\n", __FUNCTION__,
		NonNull(info), NonNull(lang));

	memset(&cp, 0, sizeof(cp));
	cp.pvar = pvar;
	cp.prompt = info;
	ret = TTDialogBoxParam(hInst, MAKEINTRESOURCEW(IDD_SSHPASSWD_INPUT), pvar->cv->HWin, passwd_change_dialog, (LPARAM)&cp);

	if (ret == -1) {
		logprintf(LOG_LEVEL_WARNING, "%s: DialogBoxParam failed.", __FUNCTION__);
		goto err;
	}
	else if (ret == 0) {
		logprintf(LOG_LEVEL_NOTICE, "%s: dialog cancelled.", __FUNCTION__);
		goto err;
	}

	msg = buffer_init();
	if (msg == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		goto err;
	}

	// ペイロードの構築
	username = pvar->auth_state.user;  // ユーザ名
	if (buffer_put_string(msg, username, strlen(username)) != 0) {
		goto err;
	}

	// password authentication method
	s = connect_id;
	if (buffer_put_string(msg, s, strlen(s)) != 0) {
		goto err;
	}
	s = "password";
	if (buffer_put_string(msg, s, strlen(s)) != 0 ||
	    buffer_put_char(msg, 1) != 0) { // additional info
		goto err;
	}

	s = cp.passwd;
	if (buffer_put_string(msg, s, strlen(s)) != 0) {
		goto err;
	}

	s = cp.new_passwd;
	if (buffer_put_string(msg, s, strlen(s)) != 0) {
		goto err;
	}

	// パケット送信
	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_USERAUTH_REQUEST, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	{
		logprintf(LOG_LEVEL_VERBOSE,
				  "%s: sending SSH2_MSG_USERAUTH_REQUEST",
				  __FUNCTION__);
		logprintf_hexdump(LOG_LEVEL_SSHDUMP,
						  buffer_ptr(msg), len,
						  "send %s:%d %s() len=%d",
						  __FILE__, __LINE__,
						  __FUNCTION__, len);
	}
	buffer_free(msg);

	free(info);
	free(lang);

	return TRUE;

err:
	free(info);
	free(lang);
	return FALSE;
}

/*
 * SSH_MSG_CHANNEL_REQUEST 送信関数
 * type-specific data が string で 0 - 2 の物に対応。
 * 使用しないメッセージは NULL にする。
 * type-specific data が他の形式には対応していないので、自前で送る事。
 */
static BOOL send_channel_request_gen(PTInstVar pvar, Channel_t *c, unsigned char *req, int want_reply, unsigned char *msg1, unsigned char *msg2)
{
	buffer_t *msg;
	unsigned char *outmsg;
	int len;

	msg = buffer_init();
	if (msg == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
		return FALSE;
	}
	if (c->remote_id == SSH_CHANNEL_INVALID) {
		logprintf(LOG_LEVEL_ERROR, "%s: invalid remote channel number (%d).", __FUNCTION__, c->remote_id);
		return FALSE;
	}

	if (buffer_put_int(msg, c->remote_id) != 0 ||
	    buffer_put_string(msg, req, strlen(req)) != 0 ||
	    buffer_put_char(msg, want_reply) != 0) {
		return FALSE;
	}

	if (msg1) {
		if (buffer_put_string(msg, msg1, strlen(msg1)) != 0)
			return FALSE;
	}
	if (msg2) {
		if (buffer_put_string(msg, msg2, strlen(msg2)) != 0)
			return FALSE;
	}

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_REQUEST, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	buffer_free(msg);

	logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH2_MSG_CHANNEL_REQUEST. "
	          "local: %d, remote: %d, request-type: %s, msg1=%s, msg2=%s", __FUNCTION__,
	          c->self_id, c->remote_id, req, msg1 ? msg1 : "none", msg2 ? msg2 : "none");
	return TRUE;
}

BOOL send_pty_request(PTInstVar pvar, Channel_t *c)
{
	buffer_t *msg, *ttymsg;
	char *req_type = "pty-req";  // pseudo terminalのリクエスト
	unsigned char *outmsg;
	int len, x, y;
#ifdef DONT_WANTCONFIRM
	int want_reply = 0; // false
#else
	int want_reply = 1; // true
#endif

	// pty open
	msg = buffer_init();
	if (msg == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL. (msg)", __FUNCTION__);
		return FALSE;
	}
	ttymsg = buffer_init();
	if (ttymsg == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL. (ttymsg)", __FUNCTION__);
		buffer_free(msg);
		return FALSE;
	}

	if (buffer_put_int(msg, c->remote_id) != 0 ||
	    buffer_put_string(msg, req_type, strlen(req_type)) != 0 ||
	    buffer_put_char(msg, want_reply) != 0) {
		return FALSE;
	}

	if (buffer_put_string(msg, pvar->ts->TermType, strlen(pvar->ts->TermType)) != 0 ||
	    buffer_put_int(msg, pvar->ssh_state.win_cols) != 0 || // columns
	    buffer_put_int(msg, pvar->ssh_state.win_rows) != 0) { // lines
		return FALSE;
	}
	get_window_pixel_size(pvar, &x, &y);
	if (buffer_put_int(msg, x) != 0 || // window width (pixel):
	    buffer_put_int(msg, y) != 0) { // window height (pixel):
		return FALSE;
	}

	// TTY modeはここで渡す (2005.7.17 yutaka)
	if (buffer_put_char(ttymsg, SSH2_TTY_OP_OSPEED) != 0 ||
	    buffer_put_int(ttymsg, pvar->ts->TerminalOutputSpeed) != 0 || // baud rate
	    buffer_put_char(ttymsg, SSH2_TTY_OP_ISPEED) != 0 ||
	    buffer_put_int(ttymsg, pvar->ts->TerminalInputSpeed) != 0) {  // baud rate
		return FALSE;
	}

	// VERASE
	if (buffer_put_char(ttymsg, SSH2_TTY_KEY_VERASE) != 0) {
		return FALSE;
	}
	if (pvar->ts->BSKey == IdBS) {
		if (buffer_put_int(ttymsg, 0x08) != 0) { // BS key
			return FALSE;
		}
	} else {
		if (buffer_put_int(ttymsg, 0x7F) != 0) { // DEL key
			return FALSE;
		}
	}

	switch (pvar->ts->CRReceive) {
	  case IdLF:
		if (buffer_put_char(ttymsg, SSH2_TTY_OP_ONLCR) != 0 ||
		    buffer_put_int(ttymsg, 0) != 0) {
			return FALSE;
		}
		break;
	  case IdCR:
		if (buffer_put_char(ttymsg, SSH2_TTY_OP_ONLCR) != 0 ||
		    buffer_put_int(ttymsg, 1) != 0) {
			return FALSE;
		}
		break;
	  default:
		break;
	}

	if (buffer_put_char(ttymsg, SSH2_TTY_OP_END) != 0 || // End of terminal modes
	    buffer_put_string(msg, buffer_ptr(ttymsg), buffer_len(ttymsg)) != 0) {
		return FALSE;
	}

	len = buffer_len(msg);
	outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_REQUEST, len);
	memcpy(outmsg, buffer_ptr(msg), len);
	finish_send_packet(pvar);
	buffer_free(msg);
	buffer_free(ttymsg);

	logprintf(LOG_LEVEL_VERBOSE, "%s: sending SSH2_MSG_CHANNEL_REQUEST. "
	          "local: %d, remote: %d, request-type: %s, "
	          "term: %s, cols: %d, rows: %d, x: %d, y: %d, "
	          "out-speed: %d, in-speed: %d, verase: %s, onlcr: %s", __FUNCTION__,
	          c->self_id, c->remote_id, req_type, pvar->ts->TermType,
	          pvar->ssh_state.win_cols, pvar->ssh_state.win_rows, x, y,
	          pvar->ts->TerminalOutputSpeed, pvar->ts->TerminalInputSpeed,
	          (pvar->ts->BSKey==IdBS)?"^h":"^?", (pvar->ts->CRReceive==IdBS)?"on":"off");

	pvar->session_nego_status = 2;

	if (want_reply == 0) {
		handle_SSH2_channel_success(pvar);
	}

	return TRUE;
}

static BOOL handle_SSH2_open_confirm(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int id, remote_id;
	Channel_t *c;
	char buff[MAX_PATH + 30];

#ifdef DONT_WANTCONFIRM
	int want_reply = 0; // false
#else
	int want_reply = 1; // true
#endif

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN_CONFIRMATION was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	logprintf_hexdump(LOG_LEVEL_SSHDUMP,
					  data, len,
					  "receive %s:%d %s() len=%d",
					  __FILE__, __LINE__,
					  __FUNCTION__, len);

	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, id);
		return FALSE;
	}

	if (!get_uint32_from_payload(pvar, &remote_id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (sender channel)", __FUNCTION__);
		return FALSE;
	}

	c->remote_id = remote_id;
	if (c->self_id == pvar->shell_id) {
		// 最初のチャネル以外でリセットしてはいけない (2008.12.19 maya)
		pvar->session_nego_status = 1;
	}

	// remote window size
	if (!get_uint32_from_payload(pvar, &c->remote_window)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (initial window size)", __FUNCTION__);
		return FALSE;
	}
	if (!get_uint32_from_payload(pvar, &c->remote_maxpacket)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (maximum packet size)", __FUNCTION__);
		return FALSE;
	}

	switch (c->type) {
	case TYPE_PORTFWD:
		// port-forwadingの"direct-tcpip"が成功。
		FWD_confirmed_open(pvar, c->local_num, -1);
		break;

	case TYPE_SHELL:
		// ポートフォワーディングの準備 (2005.2.26, 2005.6.21 yutaka)
		// シェルオープンしたあとに X11 の要求を出さなくてはならない。(2005.7.3 yutaka)
		FWD_prep_forwarding(pvar);
		FWD_enter_interactive_mode(pvar);

		// エージェント転送 (2008.11.25 maya)
		if (pvar->session_settings.ForwardAgent) {
			// pty-req より前にリクエストしないとエラーになる模様
			return send_channel_request_gen(pvar, c, "auth-agent-req@openssh.com", 1, NULL, NULL);
		}
		else {
			return send_pty_request(pvar, c);
		}
		break;

	case TYPE_SCP:
		if (c->scp.dir == TOREMOTE) {
			_snprintf_s(buff, sizeof(buff), _TRUNCATE, "scp -t %s", c->scp.remotefile);

		} else {
			// ファイル名に空白を含まれていてもよいように、ファイル名を二重引用符で囲む。
			// (2014.7.13 yutaka)
			_snprintf_s(buff, sizeof(buff), _TRUNCATE, "scp -p -f \"%s\"", c->scp.remotefile);
		}

		if (!send_channel_request_gen(pvar, c, "exec", want_reply, buff, NULL)) {
			return FALSE;
		}

		// SCPで remote-to-local の場合は、サーバからのファイル送信要求を出す。
		// この時点では remote window size が"0"なので、すぐには送られないが、遅延送信処理で送られる。
		// (2007.12.27 yutaka)
		if (c->scp.dir == FROMREMOTE) {
			char ch = '\0';
			SSH2_send_channel_data(pvar, c, &ch, 1, 0);
		}
		break;

	case TYPE_SFTP:
		if (!send_channel_request_gen(pvar, c, "subsystem", want_reply, "sftp", NULL)) {
			return FALSE;
		}

		// SFTPセッションを開始するためのネゴシエーションを行う。
		// (2012.5.3 yutaka)
		sftp_do_init(pvar, c);
		break;

	case TYPE_SUBSYSTEM_GEN:
		if (!send_channel_request_gen(pvar, c, "subsystem", want_reply, pvar->subsystem_name, NULL)) {
			return FALSE;
		}
		pvar->session_nego_status = 0;
		break;

	default: // NOT REACHED
		logprintf(LOG_LEVEL_ERROR, "%s: Invalid channel-type. (%d)", __FUNCTION__, c->type);
		return FALSE;
	}
	return TRUE;
}

// SSH2 port-forwarding においてセッションがオープンできない場合のサーバからのリプライ（失敗）
static BOOL handle_SSH2_open_failure(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int id;
	Channel_t *c;
	int reason;
	char *description = NULL;
	int description_len;
	char tmpbuf[256];
	char *rmsg;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN_FAILURE was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, id);
		return FALSE;
	}

	if (!get_uint32_from_payload(pvar, &reason)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (reason code)", __FUNCTION__);
		return FALSE;
	}

	if (reason == SSH2_OPEN_ADMINISTRATIVELY_PROHIBITED) {
		rmsg = "administratively prohibited";
	} else if (reason == SSH2_OPEN_CONNECT_FAILED) {
		rmsg = "connect failed";
	} else if (reason == SSH2_OPEN_UNKNOWN_CHANNEL_TYPE) {
		rmsg = "unknown channel type";
	} else if (reason == SSH2_OPEN_RESOURCE_SHORTAGE) {
		rmsg = "resource shortage";
	} else {
		rmsg = "unknown reason";
	}

	if (get_string_from_payload(pvar, &description, &description_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (description)", __FUNCTION__);
		goto err;
	}

	UTIL_get_lang_msg("MSG_SSH_CHANNEL_OPEN_ERROR", pvar,
	                  "SSH2_MSG_CHANNEL_OPEN_FAILURE was received.\r\nchannel [%d]: reason: %s(%d) message: %s");
	_snprintf_s(tmpbuf, sizeof(tmpbuf), _TRUNCATE, pvar->UIMsg,
	            id, rmsg, reason, NonNull(description));
	if ((pvar->settings.DisablePopupMessage & POPUP_MSG_FWD_channel_open) == 0) {
		notify_nonfatal_error(pvar, tmpbuf);
	}
	else {
		logputs(LOG_LEVEL_ERROR, tmpbuf);
	}

	if (c->type == TYPE_PORTFWD) {
		FWD_failed_open(pvar, c->local_num, reason);
	}

	// チャネルの解放漏れを修正 (2007.5.1 maya)
	ssh2_channel_delete(c);

	free(description);

	return TRUE;

err:
	free(description);
	return TRUE;
}

// SSH2_MSG_GLOBAL_REQUEST for OpenSSH 6.8
static BOOL handle_SSH2_client_global_request(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	char *rtype = NULL;
	int rtype_len;
	int want_reply;
	int success = 0;
	buffer_t *msg;
	unsigned char *outmsg;
	int type;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_GLOBAL_REQUEST was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	if (get_string_from_payload(pvar, &rtype, &rtype_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (request name)", __FUNCTION__);
		if (rtype != NULL)
			free(rtype);
		return TRUE;
	}

	if (get_boolean_from_payload(pvar, &want_reply) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (want reply)", __FUNCTION__);
		return TRUE;
	}

	if (rtype == NULL) {
		// rtype が NULL で無い事の保証
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_get_string returns NULL.", __FUNCTION__);
	}
	else if (strcmp(rtype, "hostkeys-00@openssh.com") == 0) {
		// OpenSSH 6.8では、サーバのホスト鍵が更新されると、この通知が来る。
		// OpenSSH 6.8の実装では、常に成功で返すようになっているため、
		// それに合わせて Tera Term でも成功と返すことにする。
		success = update_client_input_hostkeys(pvar, data, len);

	}

	if (want_reply) {
		msg = buffer_init();
		if (msg) {
			len = buffer_len(msg);
			type = success ? SSH2_MSG_REQUEST_SUCCESS : SSH2_MSG_REQUEST_FAILURE;
			outmsg = begin_send_packet(pvar, type, len);
			memcpy(outmsg, buffer_ptr(msg), len);
			finish_send_packet(pvar);
			buffer_free(msg);
		}
	}

	free(rtype);

	return TRUE;
}


// SSH2 port-forwarding (remote -> local)に対するリプライ（成功）
static BOOL handle_SSH2_request_success(PTInstVar pvar)
{
	// 必要であればログを取る。特に何もしなくてもよい。
	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_REQUEST_SUCCESS was received.");

	client_global_request_reply(pvar, SSH2_MSG_REQUEST_SUCCESS, 0, NULL);

	return TRUE;
}

// SSH2 port-forwarding (remote -> local)に対するリプライ（失敗）
static BOOL handle_SSH2_request_failure(PTInstVar pvar)
{
	// 必要であればログを取る。特に何もしなくてもよい。
	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_REQUEST_FAILURE was received.");

	client_global_request_reply(pvar, SSH2_MSG_REQUEST_FAILURE, 0, NULL);

	return TRUE;
}

static BOOL handle_SSH2_channel_success(PTInstVar pvar)
{
	Channel_t *c;
#ifdef DONT_WANTCONFIRM
	int want_reply = 0; // false
#else
	int want_reply = 1; // true
#endif

	logprintf(LOG_LEVEL_VERBOSE,
		"SSH2_MSG_CHANNEL_SUCCESS was received(nego_status %d).",
		pvar->session_nego_status);

	if (pvar->session_nego_status == 1) {
		c = ssh2_channel_lookup(pvar->shell_id);
		if (c == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: shell channel not found.", __FUNCTION__);
			return FALSE;
		}
		if (c->remote_id == SSH_CHANNEL_INVALID) {
			logprintf(LOG_LEVEL_ERROR, "%s: remote shell channel number is unknown.", __FUNCTION__);
			return FALSE;
		}
		pvar->agentfwd_enable = TRUE;
		return send_pty_request(pvar, c);

	} else if (pvar->session_nego_status == 2) {
		pvar->session_nego_status = 3;

		c = ssh2_channel_lookup(pvar->shell_id);
		if (c == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: shell channel not found.", __FUNCTION__);
			return FALSE;
		}
		if (c->remote_id == SSH_CHANNEL_INVALID) {
			logprintf(LOG_LEVEL_ERROR, "%s: remote shell channel number is unknown.", __FUNCTION__);
			return FALSE;
		}

		if (!send_channel_request_gen(pvar, c, "shell", want_reply, NULL, NULL)) {
			return FALSE;
		}

		if (want_reply == 0) {
			handle_SSH2_channel_success(pvar);
		}

	} else if (pvar->session_nego_status == 3) {
		pvar->session_nego_status = 4;

	} else {

	}

	return TRUE;
}

static BOOL handle_SSH2_channel_failure(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int channel_id;
	Channel_t *c;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_FAILURE was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	if (!get_uint32_from_payload(pvar, &channel_id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(channel_id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, channel_id);
		return FALSE;
	}

	if (pvar->shell_id == channel_id) {
		if (c->type == TYPE_SUBSYSTEM_GEN) {
			// サブシステムの起動に失敗したので切る。
			char errmsg[MAX_UIMSG];
			UTIL_get_lang_msg("MSG_SSH_SUBSYSTEM_REQUEST_ERROR", pvar, "subsystem request failed. (%s)");
			_snprintf_s(errmsg, sizeof(errmsg), _TRUNCATE, pvar->UIMsg, pvar->subsystem_name);
			notify_fatal_error(pvar, errmsg, TRUE);
			return TRUE;
		}
		else { // TYPE_SHELL
			if (pvar->session_nego_status == 1) {
				// リモートで auth-agent-req@openssh.com がサポートされてないので
				// エラーは気にせず次へ進む
				logputs(LOG_LEVEL_VERBOSE, "auth-agent-req@openssh.com is not supported by remote host.");

				return send_pty_request(pvar, c);
			}
		}
	}

	ssh2_channel_delete(c);
	return TRUE;
}



// クライアントのwindow sizeをサーバへ知らせる
static void do_SSH2_adjust_window_size(PTInstVar pvar, Channel_t *c)
{
	buffer_t *msg;
	unsigned char *outmsg;
	int len;

	// ローカルのwindow sizeにまだ余裕があるなら、何もしない。
	if (c->local_window >= SCPRCV_LOW_WATER_MARK)
		return;

	{
		// pty open
		msg = buffer_init();
		if (msg == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}
		if (buffer_put_int(msg, c->remote_id) != 0 ||
		    buffer_put_int(msg, c->local_window_max - c->local_window) != 0) {
			return;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_WINDOW_ADJUST, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		logputs(LOG_LEVEL_SSHDUMP, "SSH2_MSG_CHANNEL_WINDOW_ADJUST was sent at do_SSH2_adjust_window_size().");
		// クライアントのwindow sizeを増やす
		c->local_window = c->local_window_max;
	}

}


void ssh2_channel_send_close(PTInstVar pvar, Channel_t *c)
{
	if (SSHv2(pvar)) {
		buffer_t *msg;
		unsigned char *outmsg;
		int len;

		// このchannelについてcloseを送信済みなら送らない
		if (c->state & SSH_CHANNEL_STATE_CLOSE_SENT) {
			return;
		}

		// SSH2 serverにchannel closeを伝える
		msg = buffer_init();
		if (msg == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			return;
		}
		if (buffer_put_int(msg, c->remote_id) != 0) {
			return;
		}

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_CLOSE, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		c->state |= SSH_CHANNEL_STATE_CLOSE_SENT;

		logprintf(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_CLOSE was sent at ssh2_channel_send_close(). local:%d remote:%d", c->self_id, c->remote_id);
	}
}


#define WM_SENDING_FILE (WM_USER + 1)
#define WM_CHANNEL_CLOSE (WM_USER + 2)

typedef struct scp_dlg_parm {
	Channel_t *c;
	PTInstVar pvar;
	char *buf;
	size_t buflen;
} scp_dlg_parm_t;

static INT_PTR CALLBACK ssh_scp_dlg_proc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
		case WM_INITDIALOG:
			CenterWindow(hWnd, GetParent(hWnd));
			return FALSE;

		// SCPファイル受信(remote-to-local)時、使用する。
		case WM_CHANNEL_CLOSE:
			{
			scp_dlg_parm_t *parm = (scp_dlg_parm_t *)wp;

			ssh2_channel_send_close(parm->pvar, parm->c);
			}
			return TRUE;
			break;

		case WM_SENDING_FILE:
			{
			scp_dlg_parm_t *parm = (scp_dlg_parm_t *)wp;

			SSH2_send_channel_data(parm->pvar, parm->c, parm->buf, parm->buflen, 0);
			}
			return TRUE;
			break;

		case WM_COMMAND:
			switch (wp) {
			}

			switch (LOWORD(wp)) {
				case IDOK:
					{
					return TRUE;
					}

				case IDCANCEL:
					// ウィンドウをいきなり破棄するのではなく、非表示にするのみとして、
					// スレッドからのメッセージを処理できるようにする。
					// (2011.6.8 yutaka)
					//TTEndDialog(hWnd, 0);
					//DestroyWindow(hWnd);
					Channel_t *c = (Channel_t *)GetWindowLongPtr(hWnd, GWLP_USERDATA);
					c->scp.canceled = TRUE;
					return TRUE;
				default:
					return FALSE;
			}
			break;

		case WM_CLOSE:
			// closeボタンが押下されても window が閉じないようにする。
			return TRUE;

		case WM_DESTROY:
			return TRUE;

		default:
			return FALSE;
	}
	return TRUE;
}

//
// SCP 進捗ダイアログの描画スレッドのウィンドウプロシージャ
//
static INT_PTR CALLBACK ssh_scp_dlg_thread_proc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp)
{
	Channel_t *c;

	switch (msg) {
		case WM_INITDIALOG:
			// 閉じるボタンをグレーアウトする
			HMENU hSysMenu = GetSystemMenu(hWnd, FALSE);
			EnableMenuItem(hSysMenu, SC_CLOSE, MF_BYCOMMAND | MF_DISABLED | MF_GRAYED);
			// 最小化時、タスクバーにアイコンが表示されるようにする
			DWORD dwExStyle = GetWindowLong(hWnd, GWL_EXSTYLE);
			dwExStyle |= WS_EX_APPWINDOW;
			SetWindowLong(hWnd, GWL_EXSTYLE, dwExStyle);
			CenterWindow(hWnd, GetParent(hWnd));
			return FALSE;

		case WM_TIMER:
			// socket or channelがクローズされていたら何もしない
			c = (Channel_t *)GetWindowLongPtr(hWnd, GWLP_USERDATA);
			PTInstVar pvar = c->scp.pvar;
			if (pvar == NULL || pvar->socket == INVALID_SOCKET || c->scp.state == SCP_CLOSING || c->used == 0) {
				return FALSE;
			}

			long long transfered;
			long long filesize;
			if (c->scp.dir == TOREMOTE) {
				// 送信
				transfered = c->scp.filesndsize;
				filesize = c->scp.filestat.st_size;
			} else {
				// 受信
				transfered = c->scp.filercvsize;
				filesize = c->scp.filetotalsize;
			}

			int rate = (int)(100 * transfered / filesize);
			char s[80];
			_snprintf_s(s, sizeof(s), _TRUNCATE, "%lld / %lld (%d%%)", transfered, filesize, rate);
			SendMessage(GetDlgItem(hWnd, IDC_PROGRESS), WM_SETTEXT, 0, (LPARAM)s);
			if (c->scp.ProgStat != rate) {
				c->scp.ProgStat = rate;
				SendDlgItemMessage(hWnd, IDC_PROGBAR, PBM_SETPOS, (WPARAM)c->scp.ProgStat, 0);
			}

			int elapsed = (GetTickCount() - c->scp.stime) / 1000;
			if (elapsed > c->scp.prev_elapsed) {
				if (elapsed > 2) {
					rate = (int)(transfered / elapsed);
					if (rate < 1200) {
						_snprintf_s(s, sizeof(s), _TRUNCATE, "%d:%02d (%d %s)", elapsed / 60, elapsed % 60, rate, "Bytes/s");
					} else if (rate < 1200000) {
						_snprintf_s(s, sizeof(s), _TRUNCATE, "%d:%02d (%d.%02d %s)", elapsed / 60, elapsed % 60, rate / 1000, rate / 10 % 100, "KBytes/s");
					} else {
						_snprintf_s(s, sizeof(s), _TRUNCATE, "%d:%02d (%d.%02d %s)", elapsed / 60, elapsed % 60, rate / (1000 * 1000), rate / 10000 % 100, "MBytes/s");
					}
				} else {
					_snprintf_s(s, sizeof(s), _TRUNCATE, "%d:%02d", elapsed / 60, elapsed % 60);
				}
				SendDlgItemMessage(hWnd, IDC_PROGTIME, WM_SETTEXT, 0, (LPARAM)s);
				c->scp.prev_elapsed = elapsed;
			}
			c->scp.ProcessedTime = GetTickCount();
			return FALSE;

		case WM_COMMAND:
			switch (LOWORD(wp)) {
				case IDOK:
					return TRUE;

				case IDCANCEL:
					// SCP送信スレッドにIDCANCELを送信する
					c = (Channel_t *)GetWindowLongPtr(hWnd, GWLP_USERDATA);
					SendMessage(c->scp.progress_window, WM_COMMAND, IDCANCEL, 0);
					KillTimer(hWnd, c->self_id);
					TTEndDialog(hWnd, 0);
					ShowWindow(hWnd, SW_HIDE); // ちらつき防止
					DestroyWindow(hWnd);
					return TRUE;

				default:
					return FALSE;
			}
			break;

		case WM_CLOSE:
			// closeボタンが押下されても window が閉じないようにする。
			return TRUE;

		case WM_REQUEST_CLOSE:
			ShowWindow(hWnd, SW_HIDE); // ちらつき防止
			DestroyWindow(hWnd);
			return TRUE;

		case WM_DESTROY:
			c = (Channel_t *)GetWindowLongPtr(hWnd, GWLP_USERDATA);
			c->scp.progress_window = NULL;
			return FALSE;

		default:
			return FALSE;
	}
	return TRUE;
}

//
//  SCP 進捗ダイアログの描画スレッド
//
static unsigned __stdcall ssh_scp_dlg_thread(void *p)
{
	Channel_t *c = (Channel_t *)p;
	PTInstVar pvar = c->scp.pvar;
	BOOL bRet;
	MSG msg;

#if 1 // 高負荷対策
	// スレッドの優先度を上げる
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
	HWND hDlgWnd = TTCreateDialog(hInst, MAKEINTRESOURCEW(IDD_SSHSCP_PROGRESS),
							 pvar->cv->HWin, ssh_scp_dlg_thread_proc);
	if (hDlgWnd == NULL) {
		return 1;
	}

	if (c->scp.dir == TOREMOTE) {
		// 送信
		static const DlgTextInfo text_info[] = {
			{ 0, "DLG_SCP_PROGRESS_TITLE_SENDFILE" },
			{ IDC_SCP_PROGRESS_FILENAME_LABEL, "DLG_SCP_PROGRESS_FILENAME_LABEL" },
			{ IDC_SCP_PROGRESS_BYTE_LABEL, "DLG_SCP_PROGRESS_BYTES_LABEL" },
			{ IDC_SCP_PROGRESS_TIME_LABEL, "DLG_SCP_PROGRESS_TIME_LABEL" },
		};
		SetI18nDlgStrsW(hDlgWnd, "TTSSH", text_info, _countof(text_info), pvar->ts->UILanguageFileW);
	} else {
		// 受信
		static const DlgTextInfo text_info[] = {
			{ 0, "DLG_SCP_PROGRESS_TITLE_RECEIVEFILE" },
			{ IDC_SCP_PROGRESS_FILENAME_LABEL, "DLG_SCP_PROGRESS_FILENAME_LABEL" },
			{ IDC_SCP_PROGRESS_BYTE_LABEL, "DLG_SCP_PROGRESS_BYTES_LABEL" },
			{ IDC_SCP_PROGRESS_TIME_LABEL, "DLG_SCP_PROGRESS_TIME_LABEL" },
		};
		SetWindowText(hDlgWnd, "TTSSH: SCP receiving file");
		SetI18nDlgStrsW(hDlgWnd, "TTSSH", text_info, _countof(text_info), pvar->ts->UILanguageFileW);
	}

	SetDlgItemTextU8(hDlgWnd, IDC_FILENAME, c->scp.localfilefull);
	InitDlgProgress(hDlgWnd, IDC_PROGBAR, &(c->scp.ProgStat));
	c->scp.prev_elapsed = 0;
	c->scp.filesndsize = 0;
	c->scp.canceled = FALSE;
	c->scp.stime = GetTickCount();
	c->scp.ProcessedTime = c->scp.stime;
	SetWindowLongPtr(hDlgWnd, GWLP_USERDATA, (LONG_PTR)c);
	SetTimer(hDlgWnd, c->self_id, SCPDLG_UPDATE_INTERVAL, NULL);
	ShowWindow(hDlgWnd, SW_SHOW);
	SetEvent(c->scp.ScpStartThreadEvent);

	while ((bRet = GetMessage(&msg, hDlgWnd, 0, 0)) != 0) {
		if (bRet == -1) {
			break;
		}
		// キャンセルボタン押下 or socket or channelがクローズされたらスレッドを終わる
		if (c->scp.canceled == TRUE || pvar == NULL || pvar->socket == INVALID_SOCKET || c->scp.state == SCP_CLOSING || c->used == 0) {
			break;
		}
		TranslateMessage(&msg);
		DispatchMessage(&msg);
		Sleep(0);
	}

	// VT Window をアクティブ化する
	if (pvar != NULL && pvar->NotificationWindow != NULL) {
		HWND hVTWin = pvar->NotificationWindow;
		SetActiveWindow(hVTWin);
		SetFocus(hVTWin);
	}

	return 0;
}

//
//  SCP 進捗ダイアログの描画スレッドを起動
//
static HANDLE start_ssh_scp_dlg_thread(Channel_t *c)
{
	unsigned int tid;

	HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, ssh_scp_dlg_thread, c, 0, &tid);
	if (thread == 0) {
		return 0;
	}
	// スレッド起動待ち
	WaitForSingleObject(c->scp.ScpStartThreadEvent, 5000 /*msec*/);
	ResetEvent(c->scp.ScpStartThreadEvent);
	c->scp.stime = GetTickCount();
	return thread;
}

//
//  SCP ファイル送信スレッド
//
static unsigned __stdcall ssh_scp_thread(void *p)
{
	Channel_t *c = (Channel_t *)p;
	PTInstVar pvar = c->scp.pvar;
	char *buf = NULL;
	size_t buflen;
	size_t ret;
	HWND hWnd = c->scp.progress_window;
	scp_dlg_parm_t parm;

	HANDLE thread = start_ssh_scp_dlg_thread(c);
	if (thread == 0) {
		// TODO:
		return 0;
	}

	buflen = min(c->remote_window, 8192*4); // max 32KB
	buf = malloc(buflen);

	do {
		int readlen, count = 0;

		// Cancelボタンが押下されたらウィンドウが消える。
		if (c->scp.canceled == TRUE) {
			goto cancel_abort;
		}

		// ファイルから読み込んだデータはかならずサーバへ送信する。
		readlen = max(4096, min(buflen, c->remote_window)); // min 4KB
		ret = fread(buf, 1, readlen, c->scp.localfp);
		if (ret == 0)
			break;

		EnterCriticalSection(&g_ssh_scp_thread_lock);
		if (ret > c->remote_window) {
			// remote_window が回復するまで最大10秒待つ
			c->scp.sendsize = ret;
			ResetEvent(c->scp.ScpSendThreadEvent);
			LeaveCriticalSection(&g_ssh_scp_thread_lock);
			WaitForSingleObject(c->scp.ScpSendThreadEvent, 10000 /*msec*/);
			c->scp.sendsize = SIZE_MAX;
		} else {
			LeaveCriticalSection(&g_ssh_scp_thread_lock);
		}

		// socket or channelがクローズされたらスレッドを終わる
		if (pvar == NULL || pvar->socket == INVALID_SOCKET || c->scp.state == SCP_CLOSING || c->used == 0) {
			goto abort;
		}

		// sending data
		parm.buf = buf;
		parm.buflen = ret;
		parm.c = c;
		parm.pvar = pvar;
		SendMessage(hWnd, WM_SENDING_FILE, (WPARAM)&parm, 0);

		c->scp.filesndsize += ret;
#if 1 // 高負荷対策
		// 進捗ダイアログの描画が間に合わない場合は、負荷が下がるまで待つ
		while (GetTickCount() - c->scp.ProcessedTime > SCPDLG_UPDATE_INTERVAL * 3) {
			Sleep(20);
			if (pvar == NULL || pvar->socket == INVALID_SOCKET || c->scp.state == SCP_CLOSING || c->used == 0) {
				goto cancel_abort;
			}
			if (c->scp.canceled == TRUE) {
				pvar->recv.close_request = TRUE;
				goto cancel_abort;
			}
		}
#endif
	} while (ret <= buflen);

	// eof
	c->scp.state = SCP_DATA;

	buf[0] = '\0';
	parm.buf = buf;
	parm.buflen = 1;
	parm.c = c;
	parm.pvar = pvar;
	SendMessage(hWnd, WM_SENDING_FILE, (WPARAM)&parm, 0);

	free(buf);
	CloseHandle(thread);
	return 0;

cancel_abort:
	// チャネルのクローズを行いたいが、直接 ssh2_channel_send_close() を呼び出すと、
	// 当該関数がスレッドセーフではないため、SCP処理が正常に終了しない場合がある。
	// (2011.6.8 yutaka)
	parm.c = c;
	parm.pvar = pvar;
	SendMessage(hWnd, WM_CHANNEL_CLOSE, (WPARAM)&parm, 0);

abort:
	free(buf);
	CloseHandle(thread);
	return 0;
}


static void SSH2_scp_toremote(PTInstVar pvar, Channel_t *c, unsigned char *data, unsigned int buflen)
{
	if (c->scp.state == SCP_INIT) {
		char buf[128];

		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "T%lu 0 %lu 0\n",
			(unsigned long)c->scp.filestat.st_mtime,  (unsigned long)c->scp.filestat.st_atime);

		c->scp.state = SCP_TIMESTAMP;
		SSH2_send_channel_data(pvar, c, buf, strlen(buf), 0);

	} else if (c->scp.state == SCP_TIMESTAMP) {
		char buf[128];

		_snprintf_s(buf, sizeof(buf), _TRUNCATE, "C0644 %lld %s\n",
			c->scp.filestat.st_size, c->scp.localfile);

		c->scp.state = SCP_FILEINFO;
		SSH2_send_channel_data(pvar, c, buf, strlen(buf), 0);

	} else if (c->scp.state == SCP_FILEINFO) {
		HWND hDlgWnd;
		HANDLE thread;
		unsigned int tid;

		c->scp.pvar = pvar;
		hDlgWnd = TTCreateDialog(hInst, MAKEINTRESOURCEW(IDD_SSHSCP_PROGRESS),
								 pvar->cv->HWin, ssh_scp_dlg_proc);
		if (hDlgWnd != NULL) {
			c->scp.progress_window = hDlgWnd;
			SetWindowLongPtr(hDlgWnd, GWLP_USERDATA, (LONG_PTR)c);
		}

		thread = (HANDLE)_beginthreadex(NULL, 0, ssh_scp_thread, c, 0, &tid);
		if (thread == 0) {
			// TODO:
			thread = INVALID_HANDLE_VALUE;
		}
		c->scp.thread = thread;

	} else if (c->scp.state == SCP_DATA) {
		// 送信完了
		ssh2_channel_send_close(pvar, c);
		//ssh2_channel_delete(c);  // free channel

		//MessageBox(NULL, "SCP sending done.", "TTSSH", MB_OK);
	}
}


//
//  SCP ファイル受信スレッド
//

#define WM_RECEIVING_FILE (WM_USER + 2)

static unsigned __stdcall ssh_scp_receive_thread(void *p)
{
	Channel_t *c = (Channel_t *)p;
	PTInstVar pvar = c->scp.pvar;
	HWND hWnd = c->scp.progress_window;
	MSG msg;
	unsigned char *data;
	unsigned int buflen;
	int eof = 0;
	scp_dlg_parm_t parm;

	HANDLE thread = start_ssh_scp_dlg_thread(c);
	if (thread == 0) {
		// TODO:
		return 0;
	}

	for (;;) {
		WaitForSingleObject(c->scp.ScpReceiveThreadEvent, 100);
		do {
			ssh2_scp_get_packetlist(pvar, c, &data, &buflen);
			if (data && buflen) {
				msg.message = WM_RECEIVING_FILE;

				switch (msg.message) {
				case WM_RECEIVING_FILE:
					//data = (unsigned char *)msg.wParam;
					//buflen = (unsigned int)msg.lParam;

					if (c->scp.filercvsize >= c->scp.filetotalsize) { // EOF
						free(data);  // free!
						goto done;
					}

					if (c->scp.filercvsize + buflen > c->scp.filetotalsize) { // overflow (include EOF)
						buflen = (unsigned int)(c->scp.filetotalsize - c->scp.filercvsize);
						eof = 1;
					}

					c->scp.filercvsize += buflen;

					if (fwrite(data, 1, buflen, c->scp.localfp) < buflen) { // error
						// TODO:
					}

					free(data);  // free!

					if (eof)
						goto done;

					break;
				}
			}

			// socket or channelがクローズされたらスレッドを終わる
			if (pvar == NULL || pvar->socket == INVALID_SOCKET || c->scp.state == SCP_CLOSING || c->used == 0) {
				goto cancel_abort;
			}

			// Cancelボタンが押下されたらウィンドウが消える。
			if (c->scp.canceled == TRUE) {
				pvar->recv.close_request = TRUE;
				goto cancel_abort;
			}
#if 1 // 高負荷対策
			// 進捗ダイアログの描画が間に合わない場合は、負荷が下がるまで待つ
			while (GetTickCount() - c->scp.ProcessedTime > SCPDLG_UPDATE_INTERVAL * 3) {
				Sleep(20);
				if (pvar == NULL || pvar->socket == INVALID_SOCKET || c->scp.state == SCP_CLOSING || c->used == 0) {
					goto cancel_abort;
				}
				if (c->scp.canceled == TRUE) {
					pvar->recv.close_request = TRUE;
					goto cancel_abort;
				}
			}
#endif
		} while (c->scp.pktlist_head);
		ResetEvent(c->scp.ScpReceiveThreadEvent);
	}

done:
	c->scp.state = SCP_CLOSING;

cancel_abort:
	// チャネルのクローズを行いたいが、直接 ssh2_channel_send_close() を呼び出すと、
	// 当該関数がスレッドセーフではないため、SCP処理が正常に終了しない場合がある。
	// (2011.6.1 yutaka)
	parm.c = c;
	parm.pvar = pvar;
	SendMessage(hWnd, WM_CHANNEL_CLOSE, (WPARAM)&parm, 0);

	CloseHandle(thread);
	return 0;
}

// SSHサーバから送られてきたファイルのデータをリストにつなぐ。
// リストの取り出しは ssh_scp_receive_thread スレッドで行う。
static void ssh2_scp_add_packetlist(PTInstVar pvar, Channel_t *c, unsigned char *buf, unsigned int buflen)
{
	PacketList_t *p, *old;

	// allocate new buffer
	p = malloc(sizeof(PacketList_t));
	if (p == NULL)
		return;
	p->buf = buf;
	p->buflen = buflen;
	p->next = NULL;

	EnterCriticalSection(&g_ssh_scp_lock);

	if (c->scp.pktlist_head == NULL) {
		c->scp.pktlist_head = p;
		c->scp.pktlist_tail = p;
	}
	else {
		old = c->scp.pktlist_tail;
		old->next = p;
		c->scp.pktlist_tail = p;
	}

	// キューに詰んだデータの総サイズを加算する。
	c->scp.pktlist_cursize += buflen;

	// キューに詰んだデータの総サイズが上限閾値を超えた場合、
	// SSHサーバのwindows sizeの更新を停止する
	// これによりリストエントリが増え続け、消費メモリの肥大化を
	// 回避できる。
	if (c->scp.pktlist_cursize >= SCPRCV_HIGH_WATER_MARK) {
		logprintf(LOG_LEVEL_NOTICE,
			"%s: enter suspend", __FUNCTION__);
		pvar->recv.suspended = TRUE;
	}

	LeaveCriticalSection(&g_ssh_scp_lock);
	SetEvent(c->scp.ScpReceiveThreadEvent);

	logprintf(LOG_LEVEL_NOTICE,
		"%s: channel=#%d SCP recv %u(bytes) and enqueued.%s",
		__FUNCTION__, c->self_id, c->scp.pktlist_cursize,
		pvar->recv.suspended ? "(suspended)" : ""
	);
}

static void ssh2_scp_get_packetlist(PTInstVar pvar, Channel_t *c, unsigned char **buf, unsigned int *buflen)
{
	PacketList_t *p;

	EnterCriticalSection(&g_ssh_scp_lock);

	if (c->scp.pktlist_head == NULL) {
		*buf = NULL;
		*buflen = 0;
		LeaveCriticalSection(&g_ssh_scp_lock);
		return;
	}

	p = c->scp.pktlist_head;
	*buf = p->buf;
	*buflen = p->buflen;

	c->scp.pktlist_head = p->next;

	if (c->scp.pktlist_head == NULL)
		c->scp.pktlist_tail = NULL;

	// キューに詰んだデータの総サイズを減算する。
	c->scp.pktlist_cursize -= *buflen;

	// キューに詰んだデータの総サイズが下限閾値を下回った場合、
	// SSHサーバへwindow sizeの更新を再開する
	if (c->scp.pktlist_cursize < SCPRCV_LOW_WATER_MARK) {
		logprintf(LOG_LEVEL_NOTICE, "%s: SCP receive resumed", __FUNCTION__);
		// ブロックしている場合
		if (pvar->recv.suspended) {
			// SCP受信のブロックを解除する。
			pvar->recv.suspended = FALSE;
			if (c->scp.filercvsize < c->scp.filetotalsize) {
				// windowサイズを調整する
				do_SSH2_adjust_window_size(pvar, c);
			}
		}
	}

	unsigned long pktlist_cursize = c->scp.pktlist_cursize;
	BOOL suspended = pvar->recv.suspended;

	LeaveCriticalSection(&g_ssh_scp_lock);

	free(p);

	logprintf(LOG_LEVEL_NOTICE,
		"%s: channel=#%d SCP recv %u(bytes) and dequeued.%s",
		__FUNCTION__, c->self_id, pktlist_cursize,
		suspended ? "(suspended)" : ""
	);
}

static void ssh2_scp_alloc_packetlist(PTInstVar pvar, Channel_t *c)
{
	c->scp.pktlist_head = NULL;
	c->scp.pktlist_tail = NULL;
	c->scp.pktlist_cursize = 0;
	pvar->recv.suspended = FALSE;
	pvar->recv.close_request = FALSE;
}

static void ssh2_scp_free_packetlist(PTInstVar pvar, Channel_t *c)
{
	PacketList_t *p, *old;

	p = c->scp.pktlist_head;
	while (p) {
		old = p;
		p = p->next;

		free(old->buf);
		free(old);
	}

	c->scp.pktlist_head = NULL;
	c->scp.pktlist_tail = NULL;
}

static BOOL SSH2_scp_fromremote(PTInstVar pvar, Channel_t *c, unsigned char *data, unsigned int buflen)
{
	if (buflen == 0)
		return FALSE;

	if (c->scp.state == SCP_INIT) {
		if (data[0] == '\01' || data[0] == '\02') {  // error
			return FALSE;
		}

		if (data[0] == 'T') {  // Tmtime.sec mtime.usec atime.sec atime.usec
			DWORD mtime, atime;

			sscanf_s(data, "T%ld 0 %ld 0", &mtime, &atime);

			// タイムスタンプを記録
			c->scp.filemtime = mtime;
			c->scp.fileatime = atime;

			// リプライを返す
			goto reply;

		} else if (data[0] == 'C') {  // C0666 size file
			HWND hDlgWnd;
			HANDLE thread;
			unsigned int tid;
			int permission;
			long long size;
			char filename[MAX_PATH];

			sscanf_s(data, "C%o %lld %s", &permission, &size, filename, (unsigned int)sizeof(filename));
			logprintf(LOG_LEVEL_NOTICE, "%s: SCP '%s', size=%lld, perm=0x%08x",
					  __FUNCTION__,
					  filename, size, permission);

			// Windowsなのでパーミッションは無視。サイズのみ記録。
			c->scp.filetotalsize = size;
			c->scp.filercvsize = 0;
			c->scp.recv.received_size = 0;

			c->scp.state = SCP_DATA;

			// 進捗ウィンドウ
			c->scp.pvar = pvar;
			hDlgWnd = TTCreateDialog(hInst, MAKEINTRESOURCEW(IDD_SSHSCP_PROGRESS),
									 pvar->cv->HWin, ssh_scp_dlg_proc);
			if (hDlgWnd != NULL) {
				c->scp.progress_window = hDlgWnd;
				SetWindowLongPtr(hDlgWnd, GWLP_USERDATA, (LONG_PTR)c);
			}

			ssh2_scp_alloc_packetlist(pvar, c);
			thread = (HANDLE)_beginthreadex(NULL, 0, ssh_scp_receive_thread, c, 0, &tid);
			if (thread == 0) {
				// TODO:
				thread = INVALID_HANDLE_VALUE;
			}
			c->scp.thread = thread;

			goto reply;

		} else {
			// サーバからのデータが不定の場合は、エラー表示を行う。
			// (2014.7.13 yutaka)
			char msg[256];
			int copylen;

			copylen = min(buflen, sizeof(msg));
			memcpy(msg, data, copylen);
			msg[copylen - 1] = 0;

			UTIL_get_lang_msg("MSG_SSH_SCP_ERROR_INIT_TITLE", pvar,
			                  "TTSSH: SCP error (SCP_INIT)");
			MessageBox(NULL, msg, pvar->UIMsg, MB_OK | MB_ICONEXCLAMATION);
		}

	} else if (c->scp.state == SCP_DATA) {  // payloadの受信
		logprintf(LOG_LEVEL_VERBOSE, "%s: SCP_DATA size=%u",
				  __FUNCTION__,
				  buflen);
		if (pvar->recv.close_request) {
			// キャンセルボタンを押された
			ssh2_channel_send_close(pvar, c);
		}
		else {
			unsigned char *newdata = malloc(buflen);
			if (newdata != NULL) {
				memcpy(newdata, data, buflen);

				// この中で suspended が TRUE になることがある
				ssh2_scp_add_packetlist(pvar, c, newdata, buflen);
			}

			c->scp.recv.received_size += buflen;

			if (c->scp.recv.received_size >= c->scp.filetotalsize) {
				// 受信終了
				PTInstVar pvar = c->scp.pvar;
				pvar->recv.data_finished = TRUE;
			}
			else if (pvar->recv.suspended) {
				// フロー制御中
				logprintf(LOG_LEVEL_NOTICE, "%s: scp receive suspended", __FUNCTION__);
			}
			else {
				// ローカルのwindow sizeをチェック
				if (c->local_window < SCPRCV_LOW_WATER_MARK) {
					// windowサイズを調整する
					do_SSH2_adjust_window_size(pvar, c);
				}
			}
		}

	} else if (c->scp.state == SCP_CLOSING) {  // EOFの受信
		ssh2_channel_send_close(pvar, c);

	}

	return TRUE;

reply:
	{
		char ch;
		ch = '\0';
		SSH2_send_channel_data(pvar, c, &ch, 1, 0);
	}
	return TRUE;
}

// cf. response()#scp.c
static void SSH2_scp_response(PTInstVar pvar, Channel_t *c, unsigned char *data, unsigned int buflen)
{
	if (buflen == 0) {
		// 長さ 0 の CHANNEL_DATA は RFC 4254 上は正しいパケット、何もしない
		return;
	}

	if (c->scp.dir == FROMREMOTE) {
		if (SSH2_scp_fromremote(pvar, c, data, buflen) == FALSE)
			goto error;

	} else	if (c->scp.dir == TOREMOTE) {
		if (buflen == 1 && data[0] == '\0') {  // OK
			SSH2_scp_toremote(pvar, c, data, buflen);
		} else {
			goto error;
		}
	}
	return;

error:
	{  // error
		char msg[2048];
		unsigned int max, len;
		int offset, resp;

		resp = data[0];

		// エラーコードにより文字列の格納場所が若干異なる。
		if (resp == 1 || /* error, followed by error msg */
			resp == 2) {  /* fatal error, "" */
			offset = 1;
		} else {
			offset = 0;
		}

		len = (buflen > (unsigned int)offset) ? buflen - offset : 0;// データ長
		max = (len > sizeof(msg) - 1) ? sizeof(msg) - 1 : len;		// コピー長(最大 バッファ長-1)
		memcpy(msg, &data[offset], max);
		msg[max] = '\0';

		// よく分からないエラーの場合は、自身でチャネルをクローズする。
		// .bashrc に"stty stop undef"が定義されていると、TTSSHが落ちる問題への暫定処置。
		// 落ちる原因は分かっていない。
		// (2013.4.5 yutaka)
		if (resp == 1) {
			ssh2_channel_send_close(pvar, c);
		} else {
			//ssh2_channel_delete(c);  // free channel
			//ssh2_channel_send_close(pvar, c);
		}
		static const TTMessageBoxInfoW info = {
				"TTSSH",
				"MSG_SSH_SCP_ERROR_TITLE", L"TTSSH: SCP error",
				"MSG_SSH_SCP_ERROR_MISC", L"%s",
				MB_OK | MB_ICONEXCLAMATION
		};
		wchar_t *msgW = ToWcharU8(msg);
		TTMessageBoxW(pvar->cv->HWin, &info, pvar->ts->UILanguageFileW, msgW);
		free(msgW);
	}
}


static BOOL handle_SSH2_channel_data(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int id;
	Channel_t *c;
	unsigned int str_len;

	// logputs(LOG_LEVEL_SSHDUMP, "SSH2_MSG_CHANNEL_DATA was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	// channel number
	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, id);
		return FALSE;
	}
	if (c->remote_id == SSH_CHANNEL_INVALID) {
		logprintf(LOG_LEVEL_ERROR, "%s: remote shell channel number is unknown.", __FUNCTION__);
		return FALSE;
	}

	// string length
	if (!get_uint32_from_payload(pvar, &str_len)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (data length)", __FUNCTION__);
		return FALSE;
	}

	// check data
	data = remained_payload(pvar);
	if (!grab_payload(pvar, str_len)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (data)", __FUNCTION__);
		return FALSE;
	}

	if (LogLevel(pvar, LOG_LEVEL_SSHDUMP)) {
		logprintf(LOG_LEVEL_SSHDUMP,
		          "SSH2_MSG_CHANNEL_DATA was received. local:%d remote:%d len:%d",
		          c->self_id, c->remote_id, str_len);
		init_memdump();
		push_memdump("SSH receiving packet", "PKT_recv", (char *)data, str_len);
	}

	// バッファサイズのチェック
	if (str_len > c->local_maxpacket) {
		logprintf(LOG_LEVEL_WARNING, "%s: Data length is larger than local_maxpacket. "
			"len:%d local_maxpacket:%d", __FUNCTION__, str_len, c->local_maxpacket);
	}
	if (str_len > c->local_window) {
		// local window sizeより大きなパケットは捨てる
		logprintf(LOG_LEVEL_WARNING, "%s: Data length is larger than local_window. "
			"len:%d local_window:%d", __FUNCTION__, str_len, c->local_window);
		return FALSE;
	}

	// ペイロードとしてクライアント(Tera Term)へ渡す
	if (c->type == TYPE_SHELL || c->type == TYPE_SUBSYSTEM_GEN) {
		pvar->ssh_state.payload_datalen = str_len;
		pvar->ssh_state.payload_datastart = 8; // id + strlen

	} else if (c->type == TYPE_PORTFWD) {
		//debug_print(0, data, strlen);
		FWD_received_data(pvar, c->local_num, data, str_len);

	} else if (c->type == TYPE_SCP) {  // SCP
		SSH2_scp_response(pvar, c, data, str_len);
		// ウィンドウサイズの調整
		c->local_window -= str_len;
		return TRUE;

	} else if (c->type == TYPE_SFTP) {  // SFTP
		sftp_response(pvar, c, data, str_len);

	} else if (c->type == TYPE_AGENT) {  // agent forward
		if (!SSH_agent_response(pvar, c, 0, data, str_len)) {
			return FALSE;
		}
	}

	// ウィンドウサイズの調整
	c->local_window -= str_len;

	do_SSH2_adjust_window_size(pvar, c);

	return TRUE;
}


// Tectia Server の Windows 版は、DOSコマンドが失敗したときにstderrに出力される
// エラーメッセージを SSH2_MSG_CHANNEL_EXTENDED_DATA で送信してくる。
// SSH2_MSG_CHANNEL_EXTENDED_DATA を処理するようにした。(2006.10.30 maya)
static BOOL handle_SSH2_channel_extended_data(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int id;
	Channel_t *c;
	unsigned int str_len;
	int data_type;

	// logputs(LOG_LEVEL_SSHDUMP, "SSH2_MSG_CHANNEL_EXTENDED_DATA was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	//debug_print(80, data, len);

	// channel number
	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, id);
		return FALSE;
	}
	if (c->remote_id == SSH_CHANNEL_INVALID) {
		logprintf(LOG_LEVEL_ERROR, "%s: remote shell channel number is unknown.", __FUNCTION__);
		return FALSE;
	}

	// data_type_code
	if (!get_uint32_from_payload(pvar, &data_type)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (data_type_code)", __FUNCTION__);
		return FALSE;
	}

	// string length
	if (!get_uint32_from_payload(pvar, &str_len)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (data length)", __FUNCTION__);
		return FALSE;
	}

	// check data
	data = remained_payload(pvar);
	if (!grab_payload(pvar, str_len)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (data)", __FUNCTION__);
		return FALSE;
	}

	if (LogLevel(pvar, LOG_LEVEL_SSHDUMP)) {
		logprintf(LOG_LEVEL_SSHDUMP,
		          "SSH2_MSG_CHANNEL_EXTENDED_DATA was received. local:%d remote:%d data_type_code:%d len:%d",
		          c->self_id, c->remote_id, data_type, str_len);
		init_memdump();
		push_memdump("SSH receiving packet", "PKT_recv", (char *)data, str_len);
	}

	// バッファサイズのチェック
	if (str_len > c->local_maxpacket) {
		logprintf(LOG_LEVEL_WARNING, "%s: Data length is larger than local_maxpacket. "
			"len:%d local_maxpacket:%d", __FUNCTION__, str_len, c->local_maxpacket);
	}
	if (str_len > c->local_window) {
		// local window sizeより大きなパケットは捨てる
		logprintf(LOG_LEVEL_WARNING, "%s: Data length is larger than local_window. "
			"len:%d local_window:%d", __FUNCTION__, str_len, c->local_window);
		return FALSE;
	}

	// ペイロードとしてクライアント(Tera Term)へ渡す
	if (c->type == TYPE_SHELL || c->type == TYPE_SUBSYSTEM_GEN) {
		pvar->ssh_state.payload_datalen = str_len;
		pvar->ssh_state.payload_datastart = 12; // id + data_type + strlen

	} else if (c->type == TYPE_PORTFWD) {
		//debug_print(0, data, strlen);
		FWD_received_data(pvar, c->local_num, data, str_len);

	} else if (c->type == TYPE_SCP) {  // SCP
		char *msg = (char *)malloc(str_len+1);
		wchar_t *msgW;
		memcpy(msg, data, str_len);
		msg[str_len] = '\0';
		msgW = ToWcharU8(msg);
		if (msgW) {
			NotifySetIconID(pvar->cv, hInst, pvar->settings.IconID);
			NotifyWarnMessageW(pvar->cv, msgW, L"SSH_MSG_CHANNEL_EXTENDED_DATA");
			NotifySetIconID(pvar->cv, NULL, 0);
			free(msgW);
		}
		free(msg);

	} else if (c->type == TYPE_SFTP) {  // SFTP

	} else if (c->type == TYPE_AGENT) {  // agent forward
		if (!SSH_agent_response(pvar, c, 0, data, str_len)) {
			return FALSE;
		}
	}

	//debug_print(200, data, strlen);

	// ウィンドウサイズの調整
	c->local_window -= str_len;

	if (c->type == TYPE_SCP && pvar->recv.suspended) {
		logprintf(LOG_LEVEL_NOTICE, "%s: SCP suspended", __FUNCTION__);
	}
	else {
		do_SSH2_adjust_window_size(pvar, c);
	}

	return TRUE;
}


static BOOL handle_SSH2_channel_eof(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int id;
	Channel_t *c;

	// 切断時にサーバが SSH2_MSG_CHANNEL_EOF を送ってくるので、チャネルを解放する。(2005.6.19 yutaka)

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	// channel number
	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, id);
		return FALSE;
	}

	logprintf(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_EOF was received. local:%d remote:%d", c->self_id, c->remote_id);

	if (c->type == TYPE_PORTFWD) {
		FWD_channel_input_eof(pvar, c->local_num);
	}
	else if (c->type == TYPE_AGENT) {
		ssh2_channel_send_close(pvar, c);
	}
	else {
		// どうするのが正しい？
	}

	return TRUE;
}

static BOOL handle_SSH2_channel_open(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	Channel_t *c = NULL;
	char *ctype = NULL;
	int ctype_len;
	int remote_id;
	int remote_window;
	int remote_maxpacket;
	char *listen_addr = NULL, *orig_addr = NULL, *orig_str = NULL;
	int listen_addr_len, orig_addr_len, orig_str_len;
	int listen_port, orig_port;
	int chan_num = -1;
	buffer_t *msg;
	unsigned char *outmsg;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_OPEN was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	// get string
	if (get_string_from_payload(pvar, &ctype, &ctype_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (channel type)", __FUNCTION__);
		goto err;
	}

	// get value
	if (!get_uint32_from_payload(pvar, &remote_id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (sender channel)", __FUNCTION__);
		goto err;
	}
	if (!get_uint32_from_payload(pvar, &remote_window)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (initial window size)", __FUNCTION__);
		goto err;
	}
	if (!get_uint32_from_payload(pvar, &remote_maxpacket)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (maximum packet size)", __FUNCTION__);
		goto err;
	}

	logprintf(LOG_LEVEL_VERBOSE,
		"%s: type=%s, channel=%d, init_winsize=%d, max_packetsize:%d", __FUNCTION__,
		NonNull(ctype), remote_id, remote_window, remote_maxpacket);

	// check Channel Type(string)
	if (ctype == NULL) {
		// ctype が NULL で無い事の保証の為、先にチェックする
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_get_string returns NULL. (ctype)", __FUNCTION__);
	}
	else if (strcmp(ctype, "forwarded-tcpip") == 0) { // port-forwarding(remote to local)
		// 0.0.0.0
		if (get_string_from_payload(pvar, &listen_addr, &listen_addr_len, TRUE) != 1) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (address that was connected)", __FUNCTION__);
			goto err;
		}
		// 5000
		if (!get_uint32_from_payload(pvar, &listen_port)) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (port that was connected)", __FUNCTION__);
			goto err;
		}

		// 127.0.0.1
		if (get_string_from_payload(pvar, &orig_addr, &orig_addr_len, TRUE) != 1) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (originator IP address)", __FUNCTION__);
			goto err;
		}
		// 32776
		if (!get_uint32_from_payload(pvar, &orig_port)) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (originator port)", __FUNCTION__);
			goto err;
		}

		if (listen_addr != NULL && orig_addr != NULL) {
			logprintf(LOG_LEVEL_VERBOSE,
				"%s: %s: listen_addr=%s, listen_port=%d, orig_addr=%s, orig_port=%d", __FUNCTION__,
				ctype, listen_addr, listen_port, orig_addr, orig_port);
			// searching request entry by listen_port & create_local_channel
			FWD_open(pvar, remote_id, listen_addr, listen_port, orig_addr, orig_port, &chan_num);

			// channelをアロケートし、必要な情報（remote window size）をここで取っておく。
			c = ssh2_channel_new(pvar, CHAN_TCP_WINDOW_DEFAULT, CHAN_TCP_PACKET_DEFAULT, TYPE_PORTFWD, chan_num);
			if (c == NULL) {
				// 転送チャネル内にあるソケットの解放漏れを修正 (2007.7.26 maya)
				FWD_free_channel(pvar, chan_num);
				UTIL_get_lang_msg("MSG_SSH_NO_FREE_CHANNEL", pvar,
				                  "Could not open new channel. TTSSH is already opening too many channels.");
				notify_nonfatal_error(pvar, pvar->UIMsg);
				goto err;
			}
			c->remote_id = remote_id;
			c->remote_window = remote_window;
			c->remote_maxpacket = remote_maxpacket;
		}
		else {
			logprintf(LOG_LEVEL_ERROR, "%s: %s: buffer_get_string returns NULL. "
				"linsten_addr=%s, orig_addr=%s", __FUNCTION__,
				ctype, NonNull(listen_addr), NonNull(orig_addr));
		}

	} else if (strcmp(ctype, "x11") == 0) { // port-forwarding(X11)
		// X applicationをターミナル上で実行すると、SSH2_MSG_CHANNEL_OPEN が送られてくる。

		// "127.0.0.1"
		if (get_string_from_payload(pvar, &orig_str, &orig_str_len, TRUE) != 1) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (originator address)", __FUNCTION__);
			goto err;
		}
		if (!get_uint32_from_payload(pvar, &orig_port)) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (originator port)", __FUNCTION__);
			goto err;
		}

		logprintf(LOG_LEVEL_VERBOSE, "%s: %s: orig_addr=%s, orig_port=%d", __FUNCTION__,
			ctype, orig_str, orig_port);


		// X server へ接続する。
		FWD_X11_open(pvar, remote_id, NULL, 0, &chan_num);

		// channelをアロケートし、必要な情報（remote window size）をここで取っておく。
		c = ssh2_channel_new(pvar, CHAN_TCP_WINDOW_DEFAULT, CHAN_TCP_PACKET_DEFAULT, TYPE_PORTFWD, chan_num);
		if (c == NULL) {
			// 転送チャネル内にあるソケットの解放漏れを修正 (2007.7.26 maya)
			FWD_free_channel(pvar, chan_num);
			UTIL_get_lang_msg("MSG_SSH_NO_FREE_CHANNEL", pvar,
			                  "Could not open new channel. TTSSH is already opening too many channels.");
			notify_nonfatal_error(pvar, pvar->UIMsg);
			goto err;
		}
		c->remote_id = remote_id;
		c->remote_window = remote_window;
		c->remote_maxpacket = remote_maxpacket;

	} else if (strcmp(ctype, "auth-agent@openssh.com") == 0) { // agent forwarding
		if (pvar->agentfwd_enable && FWD_agent_forward_confirm(pvar)) {
			c = ssh2_channel_new(pvar, CHAN_TCP_WINDOW_DEFAULT, CHAN_TCP_PACKET_DEFAULT, TYPE_AGENT, -1);
			if (c == NULL) {
				UTIL_get_lang_msg("MSG_SSH_NO_FREE_CHANNEL", pvar,
				                  "Could not open new channel. TTSSH is already opening too many channels.");
				notify_nonfatal_error(pvar, pvar->UIMsg);
				goto err;
			}
			c->remote_id = remote_id;
			c->remote_window = remote_window;
			c->remote_maxpacket = remote_maxpacket;

			SSH2_confirm_channel_open(pvar, c);
		}
		else {
			msg = buffer_init();
			if (msg == NULL) {
				logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
				goto err;
			}
			if (buffer_put_int(msg, remote_id) != 0 ||
			    buffer_put_int(msg, SSH2_OPEN_ADMINISTRATIVELY_PROHIBITED) != 0 ||
			    buffer_put_string(msg, "", 0) != 0 || // description
			    buffer_put_string(msg, "", 0) != 0) { // language tag
				goto err;
			}

			len = buffer_len(msg);
			outmsg = begin_send_packet(pvar, SSH2_MSG_CHANNEL_OPEN_FAILURE, len);
			memcpy(outmsg, buffer_ptr(msg), len);
			finish_send_packet(pvar);
			buffer_free(msg);

			logprintf(LOG_LEVEL_VERBOSE, "%s: SSH2_MSG_CHANNEL_OPEN_FAILURE was sent.", __FUNCTION__ );
		}

	} else {
		// unknown type(unsupported)
	}

	free(ctype);
	free(listen_addr);
	free(orig_addr);
	free(orig_str);

	return TRUE;

err:
	free(ctype);
	free(listen_addr);
	free(orig_addr);
	free(orig_str);
	return FALSE;
}


static BOOL handle_SSH2_channel_close(PTInstVar pvar)
{
	int id;
	Channel_t *c;

	// コネクション切断時に、パケットダンプをファイルへ掃き出す。
	if (LOG_LEVEL_SSHDUMP <= pvar->session_settings.LogLevel) {
		save_memdump(LOG_PACKET_DUMP);
		finish_memdump();
	}

	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, id);
		return FALSE;
	}

	logprintf(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_CLOSE was received. local:%d remote:%d", c->self_id, c->remote_id);

	if (c->type == TYPE_SHELL || c->type == TYPE_SUBSYSTEM_GEN) {
		ssh2_channel_send_close(pvar, c);

		// TCP connection closed
		notify_closed_connection(pvar, "disconnected by server request");

	} else if (c->type == TYPE_PORTFWD) {
		// CHANNEL_CLOSE を送り返さないとリモートのchannelが開放されない
		// c.f. RFC 4254 5.3. Closing a Channel
		ssh2_channel_send_close(pvar, c);

		// 転送チャネル内にあるソケットの解放漏れを修正 (2007.7.26 maya)
		FWD_free_channel(pvar, c->local_num);

		// チャネルの解放漏れを修正 (2007.4.26 yutaka)
		ssh2_channel_delete(c);

	} else if (c->type == TYPE_SCP) {
		// 受信終了
		PTInstVar pvar = c->scp.pvar;
		pvar->recv.data_finished = TRUE;

		ssh2_channel_delete(c);

	} else if (c->type == TYPE_AGENT) {
		ssh2_channel_delete(c);

	} else {
		ssh2_channel_delete(c);

	}

	return TRUE;
}

static BOOL handle_SSH2_channel_request(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int id;
	Channel_t *c;
	char *request = NULL;
	int request_len;
	int want_reply;
	int success = 0;

	logputs(LOG_LEVEL_VERBOSE, "SSH2_MSG_CHANNEL_REQUEST was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	// channel number
	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		goto err;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		logprintf(LOG_LEVEL_ERROR, "%s: channel not found. (%d)", __FUNCTION__, id);
		goto err;
	}
	if (c->remote_id == SSH_CHANNEL_INVALID) {
		logprintf(LOG_LEVEL_ERROR, "%s: remote shell channel number is unknown.", __FUNCTION__);
		goto err;
	}

	// request type
	if (get_string_from_payload(pvar, &request, &request_len, TRUE) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (request)", __FUNCTION__);
		goto err;
	}

	// want reply
	if (get_boolean_from_payload(pvar, &want_reply) != 1) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (want reply)", __FUNCTION__);
		goto err;
	}

	logprintf(LOG_LEVEL_VERBOSE,
		"%s: local=%d, remote=%d, request=%s, want_reply=%d",  __FUNCTION__,
		c->self_id, c->remote_id, NonNull(request), want_reply);

	if (request == NULL) {
		// request が NULL で無い事の保証
		logprintf(LOG_LEVEL_ERROR, "%s: buffer_get_string returns NULL. (request)", __FUNCTION__);
	}
	else if (strcmp(request, "exit-status") == 0) {
		// 終了コードが含まれているならば
		int exit_status;
		if (!get_uint32_from_payload(pvar, &exit_status)) {
			logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (exit_status)", __FUNCTION__);
			goto err;
		}
		success = 1;
		logprintf(LOG_LEVEL_VERBOSE, "%s: exit-status=%d", __FUNCTION__, exit_status);
	}
	else if (strcmp(request, "keepalive@openssh.com") == 0) {
		// 古い OpenSSH では SUCCESS を返しても keepalive に
		// 応答したと看做されないので FAILURE を返す。[teraterm:1278]
		success = 0;
	}

	if (want_reply) {
		buffer_t *msg;
		unsigned char *outmsg;
		int len;
		int type;

		if (success) {
			type = SSH2_MSG_CHANNEL_SUCCESS;
		} else {
			type = SSH2_MSG_CHANNEL_FAILURE;
		}

		msg = buffer_init();
		if (msg == NULL) {
			logprintf(LOG_LEVEL_ERROR, "%s: buffer_init returns NULL.", __FUNCTION__);
			goto err;
		}
		buffer_put_int(msg, c->remote_id);

		len = buffer_len(msg);
		outmsg = begin_send_packet(pvar, type, len);
		memcpy(outmsg, buffer_ptr(msg), len);
		finish_send_packet(pvar);
		buffer_free(msg);

		if (success) {
			logprintf(LOG_LEVEL_VERBOSE, "%s: SSH2_MSG_CHANNEL_SUCCESS was sent.", __FUNCTION__);
		} else {
			logprintf(LOG_LEVEL_VERBOSE, "%s: SSH2_MSG_CHANNEL_FAILURE was sent.", __FUNCTION__);
		}
	}

	free(request);

	return TRUE;

err:
	free(request);
	return FALSE;
}


static BOOL handle_SSH2_window_adjust(PTInstVar pvar)
{
	char *data;
	unsigned int len;
	int id;
	unsigned int adjust;
	Channel_t *c;

	logputs(LOG_LEVEL_SSHDUMP, "SSH2_MSG_CHANNEL_WINDOW_ADJUST was received.");

	data = remained_payload(pvar);
	len = remained_payloadlen(pvar);

	//debug_print(80, data, len);

	// channel number
	if (!get_uint32_from_payload(pvar, &id)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (recipient channel)", __FUNCTION__);
		return FALSE;
	}

	c = ssh2_channel_lookup(id);
	if (c == NULL) {
		// channel close後にadjust messageが遅れてやってくるケースもあるため、
		// FALSEでは返さないようにする。(2007.12.26 yutaka)
		logprintf(LOG_LEVEL_WARNING, "%s: channel not found. (%d)", __FUNCTION__, id);
		return TRUE;
	}
	if (c->remote_id == SSH_CHANNEL_INVALID) {
		logprintf(LOG_LEVEL_ERROR, "%s: remote shell channel number is unknown.", __FUNCTION__);
		return FALSE;
	}

	if (!get_uint32_from_payload(pvar, &adjust)) {
		logprintf(LOG_LEVEL_ERROR, "%s: payload corrupted. (bytes to add)", __FUNCTION__);
		return FALSE;
	}

	// window sizeの調整
	c->remote_window += adjust;

	// 送らずバッファに保存しておいたデータを送る
	ssh2_channel_retry_send_bufchain(pvar, c);

	EnterCriticalSection(&g_ssh_scp_thread_lock);
	if (c->remote_window >= c->scp.sendsize) {
		SetEvent(c->scp.ScpSendThreadEvent);
	}
	LeaveCriticalSection(&g_ssh_scp_thread_lock);

	return TRUE;
}

// Channel_t ........... SSH2のチャネル構造体
// local_channel_num ... SSH1のローカルチャネル番号
static BOOL SSH_agent_response(PTInstVar pvar, Channel_t *c, int local_channel_num,
                               unsigned char *data, unsigned int buflen)
{
	unsigned int req_len;
	FWDChannel *fc;
	buffer_t *agent_msg;
	unsigned int *agent_request_len;
	unsigned char *response = NULL;
	unsigned int resplen = 0;


	// 分割された CHANNEL_DATA の受信に対応 (2008.11.30 maya)
	if (SSHv2(pvar)) {
		agent_msg = c->agent_msg;
		agent_request_len = &c->agent_request_len;
	}
	else {
		fc = pvar->fwd_state.channels + local_channel_num;
		agent_msg = fc->agent_msg;
		agent_request_len = &fc->agent_request_len;
	}

	// 受信データを蓄積する。分割された CHANNEL_DATA は agent_msg 上で結合する。
	if (buffer_put(agent_msg, data, buflen) != 0)
		goto error;

	if (*agent_request_len == 0) {
		// 要求の長さフィールド (4 バイト) がそろうまで待つ
		if (buffer_len(agent_msg) < 4) {
			return TRUE;
		}
		req_len = get_uint32_MSBfirst(buffer_ptr(agent_msg));
		if (req_len > AGENT_MAX_MSGLEN - 4) {
			logprintf(LOG_LEVEL_NOTICE,
				"%s: Agent Forwarding Error: server request is too large. size=%u, allowd max=%u.",
				__FUNCTION__ , req_len, AGENT_MAX_MSGLEN-4);
			if (pvar->session_settings.ForwardAgentNotify) {
				char title[MAX_UIMSG];
				UTIL_get_lang_msg("MSG_SSH_AGENTERROR_TITLE", pvar, "Bad agent request");
				strncpy_s(title, sizeof(title), pvar->UIMsg, _TRUNCATE);
				UTIL_get_lang_msg("MSG_SSH_AGENTERROR_TOOLARGE", pvar,
					"Agent request size is too large, ignore it.");

				NotifySetIconID(pvar->cv, hInst, pvar->settings.IconID);
				NotifyInfoMessage(pvar->cv, pvar->UIMsg, title);
				NotifySetIconID(pvar->cv, NULL, 0);
			}

			goto error;
		}

		*agent_request_len = req_len + 4;
	}

	// 要求全体がそろうまで待つ
	if (*agent_request_len > buffer_len(agent_msg)) {
		return TRUE;
	}
	data = buffer_ptr(agent_msg);

	putty_agent_query_synchronous(data, *agent_request_len, (void **)&response, &resplen);
	if (response == NULL || resplen < 5) {
		logprintf(LOG_LEVEL_NOTICE, "%s Agent Forwarding Error: putty_agent_query_synchronous is failed.", __FUNCTION__);
		goto error;
	}

	if (SSHv2(pvar)) {
		SSH2_send_channel_data(pvar, c, response, resplen, 0);
	}
	else {
		SSH_channel_send(pvar, local_channel_num, fc->remote_num,
		                 response, resplen, 0);
	}
	safefree(response);

	// 使い終わったバッファをクリア
	buffer_clear(agent_msg);
	*agent_request_len = 0;
	return TRUE;

error:
	// エラー時は SSH_AGENT_FAILURE を返す
	if (SSHv2(pvar)) {
		SSH2_send_channel_data(pvar, c, SSH_AGENT_FAILURE_MSG, sizeof(SSH_AGENT_FAILURE_MSG), 0);
	}
	else {
		SSH_channel_send(pvar, local_channel_num, fc->remote_num,
		                 SSH_AGENT_FAILURE_MSG, sizeof(SSH_AGENT_FAILURE_MSG), 0);
	}
	if (response) {
		safefree(response);
	}

	// 使い終わったバッファをクリア
	buffer_clear(agent_msg);
	*agent_request_len = 0;
	return TRUE;
}
