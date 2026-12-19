/*
 * Copyright (C) 2021- TeraTerm Project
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

#include <stdio.h>
#define _CRTDBG_MAP_ALLOC
#include <stdlib.h>
#include <crtdbg.h>

#include "codeconv.h"
#include "win32helper.h"

#include "inifile_com.h"

/*検証用*/
static void dbg_printW(const wchar_t *appW, const wchar_t *keyW, const wchar_t *strW, wchar_t *s)
{
#if 0
	wprintf_s(L"%-10s [%s] k=%s, v=%s\n", s,
		appW==NULL?L"<NULL>":appW,
		keyW==NULL?L"<NULL>":keyW,
		strW==NULL?L"<NULL>":strW);
#endif
}

/**
 *	書き込みが必要な時だけ、WritePrivateProfileStringW() を呼び出す
 */
BOOL WritePrivateProfileStringWifNeeded(const wchar_t *appW, const wchar_t *keyW, const wchar_t *strW, const wchar_t *filenameW)
{
	//キー削除・追加・更新以外の場合
	if (NULL == appW || NULL == keyW || NULL == filenameW) {
		return WritePrivateProfileStringW(appW, keyW, strW, filenameW);
	}

	//キー削除の場合
	if (strW == NULL) {
		wchar_t buf1W[2];
		DWORD dwSize = GetPrivateProfileStringW(appW, keyW, L"", buf1W, _countof(buf1W), filenameW);
		//strWはNULLかつファイルが無い場合は削除しない(キーがなくてもここに来るらしい)
		if (0x02 == GetLastError()) {
			return TRUE;
		}
		//strWはNULLかつiniキーなしの場合は書き込みしない
		if (0 == dwSize) {
			if (0 != GetPrivateProfileStringW(appW, keyW, L"*", buf1W, _countof(buf1W), filenameW)) {
				return TRUE;
			}
		}
		//strWはNULLかつiniキーありの場合は書き込む(キー削除)
		return WritePrivateProfileStringW(appW, keyW, strW, filenameW);
	}

	//キー追加・更新の場合
	else {
		DWORD lenW_max = (DWORD)(wcslen(strW) + 2);
		wchar_t *buf2W = (wchar_t *)malloc(sizeof(wchar_t) * lenW_max);
#if 0
		//初期バージョン("","*"で条件分岐)
		DWORD dwSize = GetPrivateProfileStringW(appW, keyW, L"", buf2W, lenW_max, filenameW);
		//ファイルが無い場合は書き込む(キーがなくてもここに来るらしい)
		if (0x02 == GetLastError()) {
			dbg_printW(appW, keyW, strW, L"5_NEW_FILE");
			free(buf2W);
			return WritePrivateProfileStringW(appW, keyW, strW, filenameW);
		}
		//iniキーなしの場合は書き込む
		if (0 == dwSize) {
			if (0 != GetPrivateProfileStringW(appW, keyW, L"*", buf2W, lenW_max, filenameW)) {
				dbg_printW(appW, keyW, strW, L"6_ADD");
				free(buf2W);
				return WritePrivateProfileStringW(appW, keyW, strW, filenameW);
			}
		}
		//strWとiniキーの値が同じ場合は書き込みしない
		if (wcsncmp(strW, buf2W, lenW_max) == 0) {
			//dbg_printW(appW, keyW, strW, L"7_EQUAL");
			free(buf2W);
			return TRUE;
		}
#endif
#if 0
		//int バージョン
		GetPrivateProfileStringW(appW, keyW, L"", buf2W, lenW_max, filenameW);
		int v1 = GetPrivateProfileIntW(appW, keyW, 1, filenameW);
		int v2 = GetPrivateProfileIntW(appW, keyW, 2, filenameW);
		if (v1 != v2) {
			// ファイルなし・キーなし
			// またはキーあって値がない ...
			// GetPrivarteProfileStringを使えば判定できそうだが、このケースを分ける必要はない？
			// 書き込む
			dbg_printW(appW, keyW, strW, L"6_ADD");
			//wprintf_s(L"%d,%d\n", v1, v2);
			free(buf2W);
			return WritePrivateProfileStringW(appW, keyW, strW, filenameW);
		}
		else if (wcsncmp(strW, buf2W, lenW_max) == 0) {
			// strWとiniキーの値が同じ
			// 書き込みしない
			// dbg_printW(appW, keyW, strW, L"7_EQUAL");
			free(buf2W);
			return TRUE;
		}
		else {
			// 異なるので書き込む
		}
#endif
#if 1
		//string バージョン
		wchar_t *defW = L"{0E177175-4B1B-44DE-AB8B-33E41CDCC19C}";
		GetPrivateProfileStringW(appW, keyW, defW, buf2W, lenW_max, filenameW);
		if (wcsncmp(defW, buf2W, lenW_max) == 0) {
			// ファイルなし・キーなし
			// 書き込む
			dbg_printW(appW, keyW, strW, L"6_ADD");
			free(buf2W);
			return WritePrivateProfileStringW(appW, keyW, strW, filenameW);
		}
		else if (wcsncmp(strW, buf2W, lenW_max) == 0) {
			// strWとiniキーの値が同じ
			// 書き込みしない
			//dbg_printW(appW, keyW, strW, L"7_EQUAL");
			free(buf2W);
			return TRUE;
		}
		else {
			// 異なるので書き込む
		}
#endif
		free(buf2W);
	}

	dbg_printW(appW, keyW, strW, L"8_UPDATE");
	return WritePrivateProfileStringW(appW, keyW, strW, filenameW);
}

#define WritePrivateProfileStringW(p1, p2, p3, p4) WritePrivateProfileStringWifNeeded(p1, p2, p3, p4)

/**
 *	GetPrivateProfileStringA() のファイル名だけが wchar_t 版
 */
DWORD GetPrivateProfileStringAFileW(const char *appA, const char *keyA, const char* defA, char *strA, DWORD size, const wchar_t *filenameW)
{
	DWORD lenA;
	wchar_t *appW = ToWcharA(appA);
	wchar_t *keyW = ToWcharA(keyA);
	wchar_t *defW = ToWcharA(defA);
	DWORD lenW_max = size;
	wchar_t *strW = (wchar_t *)malloc(sizeof(wchar_t) * lenW_max);
	DWORD lenW = GetPrivateProfileStringW(appW, keyW, defW, strW, lenW_max, filenameW);
	free(appW);
	free(keyW);
	free(defW);
	if (lenW == 0) {
		free(strW);
		*strA = '\0';
		return 0;
	}
	if (lenW < lenW_max) {
		lenW++;	// for L'\0'
	}
	lenA = WideCharToMultiByte(CP_ACP, 0, strW, lenW, strA, size, NULL, NULL);
	// GetPrivateProfileStringW() の戻り値は '\0' を含まない文字列長
	// WideCharToMultiByte() の戻り値は '\0' を含む文字列長
	if (lenW != 0 && strA[lenA-1] == 0) {
		lenA--;
	}
	free(strW);
	return lenA;
}

/**
 *	WritePrivateProfileStringA() のファイル名だけが wchar_t 版
 */
BOOL WritePrivateProfileStringAFileW(const char *appA, const char *keyA, const char *strA, const wchar_t *filenameW)
{
	wchar_t *appW = ToWcharA(appA);
	wchar_t *keyW = ToWcharA(keyA);
	wchar_t *strW = ToWcharA(strA);
	BOOL r = WritePrivateProfileStringW(appW, keyW, strW, filenameW);
	free(appW);
	free(keyW);
	free(strW);
	return r;
}

/**
 *	GetPrivateProfileIntFileA() のファイル名だけが wchar_t 版
 */
UINT GetPrivateProfileIntAFileW(const char *appA, const char *keyA, int def, const wchar_t *filenameW)
{
	wchar_t *appW = ToWcharA(appA);
	wchar_t *keyW = ToWcharA(keyA);
	UINT r = GetPrivateProfileIntW(appW, keyW, def, filenameW);
	free(appW);
	free(keyW);
	return r;
}

BOOL WritePrivateProfileIntW(const wchar_t *app, const wchar_t *key, int val, const wchar_t *filenameW)
{
	// intでは12桁あればok			123456789012
	// INT_MIN(int最小値)			-2147483648
	// INT_MAX(int最大値)			2147483647
	wchar_t str[16];
	_snwprintf_s(str, _countof(str), _TRUNCATE, L"%d", val);
	return WritePrivateProfileStringW(app, key, str, filenameW);
}

/**
 *	WritePrivateProfileIntA() のファイル名だけが wchar_t 版
 */
BOOL WritePrivateProfileIntAFileW(const char *appA, const char *keyA, int val, const wchar_t *filenameW)
{
	wchar_t strW[MAX_PATH];
	wchar_t *appW = ToWcharA(appA);
	wchar_t *keyW = ToWcharA(keyA);
	BOOL r;
	_snwprintf_s(strW, _countof(strW), _TRUNCATE, L"%d", val);
	r = WritePrivateProfileStringW(appW, keyW, strW, filenameW);
	free(appW);
	free(keyW);
	return r;
}

/**
 *	ファイルがないなら BOM だけを書き込む
 *
 *	@param	filename
 *	@param	overwrite	TRUE	上書きする
 *						FALSE	ファイルがあればなにもしない
 */
void WriteIniBom(const wchar_t *filename, BOOL overwrite)
{
	if (!overwrite) {
		const DWORD attr = GetFileAttributesW(filename);
		if (attr != INVALID_FILE_ATTRIBUTES) {
			// ファイルがあるならなにもしない
			return;
		}
	}

	FILE *fp;
	errno_t e = _wfopen_s(&fp, filename, L"wb");
	if (e == 0 && fp != NULL) {
		const char *bom = "\xff\xfe";
		fwrite(bom, 1, 2, fp);
		fclose(fp);
	}
}

DWORD GetPrivateProfileOnOffW(const wchar_t *section, const wchar_t *key, const wchar_t *filenameW, BOOL def, BOOL *val)
{
	wchar_t *str;
	DWORD e = hGetPrivateProfileStringW(section, key, L"", filenameW, &str);
	if (e != NO_ERROR) {
		*val = def;
		return e;
	}

	if (_wcsicmp(str, L"off") == 0) {
		*val = FALSE;
	} else if (_wcsicmp(str, L"on") == 0) {
		*val = TRUE;
	} else {
		*val = def;
	}
	free(str);
	return NO_ERROR;
}

DWORD WritePrivateProfileOnOffW(const wchar_t *section, const wchar_t *key, BOOL val, const wchar_t *filenameW)
{
	const wchar_t *on_off = val ? L"on" : L"off";
	return WritePrivateProfileStringW(section, key, on_off, filenameW);
}
