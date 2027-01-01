/*
 * Copyright (C) 2026- TeraTerm Project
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

// 正規表現ライブラリのラッパー, バージョン
//   ヘッダのバージョン番号だけを使うので,
//   このファイルだけなら正規表現ライブラリをリンクしなくてよい
//   Tera Term 本体のバージョンダイアログが使う

// Oniguruma: Regular expression library
#define ONIG_STATIC
#include "oniguruma.h"

// PCRE2: Perl Compatible Regular Expressions
#define PCRE2_STATIC
#define PCRE2_CODE_UNIT_WIDTH 8
#include "pcre2.h"

#include "ttmregex.h"

#define STR_(s)	#s
#define STR(s)	STR_(s)

/**
 *	正規表現ライブラリの名前とバージョンを返す
 *
 *	@param	type	エンジンの種類
 *	@return	名前とバージョン, 例 "Oniguruma 6.9.10", "PCRE2 10.49"
 *			知らない種類のとき NULL
 */
const char *TTRegexGetVersion(TTRegexEngineType type)
{
	switch (type) {
	case TT_REGEX_ENGINE_ONIGURUMA:
		return "Oniguruma "
			STR(ONIGURUMA_VERSION_MAJOR) "."
			STR(ONIGURUMA_VERSION_MINOR) "."
			STR(ONIGURUMA_VERSION_TEENY);
	case TT_REGEX_ENGINE_PCRE2:
		return "PCRE2 " STR(PCRE2_MAJOR) "." STR(PCRE2_MINOR);
	}
	return NULL;
}
