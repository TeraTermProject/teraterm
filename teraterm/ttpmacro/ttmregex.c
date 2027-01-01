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

// 正規表現ライブラリのラッパー
//   エンジンの作成と, 文字列から値への変換
//   エンジンの実装は正規表現ライブラリごとのファイル(ttmregex_*.c)

#include <stdlib.h>
#include <string.h>

#include "ttmregex.h"
#include "ttmregex_engine.h"

typedef struct {
	const char *name;
	int value;
} NameValue;

// "ENGINE_" を付けた名前, 付けない名前のどちらでも指定できる
static const NameValue EngineNames[] = {
	{ "ONIGURUMA", TT_REGEX_ENGINE_ONIGURUMA },
	{ "PCRE2", TT_REGEX_ENGINE_PCRE2 },
};

// "ENCODING_" を付けた名前, 付けない名前のどちらでも指定できる
static const NameValue EncodingNames[] = {
	{ "ASCII", TT_REGEX_ENC_ASCII },
	{ "ISO_8859_1", TT_REGEX_ENC_ISO_8859_1 },
	{ "ISO_8859_2", TT_REGEX_ENC_ISO_8859_2 },
	{ "ISO_8859_3", TT_REGEX_ENC_ISO_8859_3 },
	{ "ISO_8859_4", TT_REGEX_ENC_ISO_8859_4 },
	{ "ISO_8859_5", TT_REGEX_ENC_ISO_8859_5 },
	{ "ISO_8859_6", TT_REGEX_ENC_ISO_8859_6 },
	{ "ISO_8859_7", TT_REGEX_ENC_ISO_8859_7 },
	{ "ISO_8859_8", TT_REGEX_ENC_ISO_8859_8 },
	{ "ISO_8859_9", TT_REGEX_ENC_ISO_8859_9 },
	{ "ISO_8859_10", TT_REGEX_ENC_ISO_8859_10 },
	{ "ISO_8859_11", TT_REGEX_ENC_ISO_8859_11 },
	{ "ISO_8859_13", TT_REGEX_ENC_ISO_8859_13 },
	{ "ISO_8859_14", TT_REGEX_ENC_ISO_8859_14 },
	{ "ISO_8859_15", TT_REGEX_ENC_ISO_8859_15 },
	{ "ISO_8859_16", TT_REGEX_ENC_ISO_8859_16 },
	{ "UTF8", TT_REGEX_ENC_UTF8 },
	{ "UTF16_BE", TT_REGEX_ENC_UTF16_BE },
	{ "UTF16_LE", TT_REGEX_ENC_UTF16_LE },
	{ "UTF32_BE", TT_REGEX_ENC_UTF32_BE },
	{ "UTF32_LE", TT_REGEX_ENC_UTF32_LE },
	{ "EUC_JP", TT_REGEX_ENC_EUC_JP },
	{ "EUC_TW", TT_REGEX_ENC_EUC_TW },
	{ "EUC_KR", TT_REGEX_ENC_EUC_KR },
	{ "EUC_CN", TT_REGEX_ENC_EUC_CN },
	{ "SJIS", TT_REGEX_ENC_SJIS },
	{ "CP932", TT_REGEX_ENC_SJIS },
	{ "KOI8_R", TT_REGEX_ENC_KOI8_R },
	{ "CP1251", TT_REGEX_ENC_CP1251 },
	{ "BIG5", TT_REGEX_ENC_BIG5 },
	{ "GB18030", TT_REGEX_ENC_GB18030 },
};

// "SYNTAX_" を付けた名前, 付けない名前のどちらでも指定できる
//   "SYNTAX_DEFAULT" は "SYNTAX_" を省略できないので
//   TTRegexStrToSyntax() で扱う
static const NameValue SyntaxNames[] = {
	{ "ASIS", TT_REGEX_SYNTAX_ASIS },
	{ "POSIX_BASIC", TT_REGEX_SYNTAX_POSIX_BASIC },
	{ "POSIX_EXTENDED", TT_REGEX_SYNTAX_POSIX_EXTENDED },
	{ "EMACS", TT_REGEX_SYNTAX_EMACS },
	{ "GREP", TT_REGEX_SYNTAX_GREP },
	{ "GNU_REGEX", TT_REGEX_SYNTAX_GNU_REGEX },
	{ "JAVA", TT_REGEX_SYNTAX_JAVA },
	{ "PERL", TT_REGEX_SYNTAX_PERL },
	{ "PERL_NG", TT_REGEX_SYNTAX_PERL_NG },
	{ "RUBY", TT_REGEX_SYNTAX_RUBY },
};

// "OPTION_" を付けた名前, 付けない名前のどちらでも指定できる
//   "OPTION_NONE" は "OPTION_" を省略できないので
//   TTRegexStrToOption() で扱う
static const NameValue OptionNames[] = {
	{ "SINGLELINE", TT_REGEX_OPT_SINGLELINE },
	{ "MULTILINE", TT_REGEX_OPT_MULTILINE },
	{ "IGNORECASE", TT_REGEX_OPT_IGNORECASE },
	{ "EXTEND", TT_REGEX_OPT_EXTEND },
	{ "FIND_LONGEST", TT_REGEX_OPT_FIND_LONGEST },
	{ "FIND_NOT_EMPTY", TT_REGEX_OPT_FIND_NOT_EMPTY },
	{ "NEGATE_SINGLELINE", TT_REGEX_OPT_NEGATE_SINGLELINE },
	{ "DONT_CAPTURE_GROUP", TT_REGEX_OPT_DONT_CAPTURE_GROUP },
	{ "CAPTURE_GROUP", TT_REGEX_OPT_CAPTURE_GROUP },
};

/**
 *	名前が一致するか調べる(大文字小文字は区別しない)
 *
 *	@param	str		調べる文字列
 *	@param	prefix	省略できる接頭辞 ("ENCODING_" など)
 *	@param	name	接頭辞を除いた名前
 */
static BOOL IsName(const char *str, const char *prefix, const char *name)
{
	const size_t prefix_len = strlen(prefix);

	if (_stricmp(str, name) == 0) {
		return TRUE;
	}
	return _strnicmp(str, prefix, prefix_len) == 0 &&
		_stricmp(str + prefix_len, name) == 0;
}

/**
 *	名前の表から値を探す
 *
 *	@param	str		調べる文字列
 *	@param	prefix	省略できる接頭辞
 *	@param	table	名前の表
 *	@param	count	表の要素数
 *	@param	value	見つけた値
 *	@retval	TRUE	見つけた
 *	@retval	FALSE	表にない名前
 */
static BOOL FindName(const char *str, const char *prefix,
					 const NameValue *table, size_t count, int *value)
{
	size_t i;

	for (i = 0; i < count; i++) {
		if (IsName(str, prefix, table[i].name)) {
			*value = table[i].value;
			return TRUE;
		}
	}
	return FALSE;
}

/**
 *	文字列を正規表現エンジンの種類にする
 *
 *	@param	str		エンジンの名前 ("oniguruma", "pcre2")
 *					大文字小文字は区別しない, "ENGINE_" を付けてもよい
 *	@param	type	エンジンの種類
 *	@retval	TRUE	種類を返した
 *	@retval	FALSE	知らない名前
 */
BOOL TTRegexStrToEngine(const char *str, TTRegexEngineType *type)
{
	int value;

	if (!FindName(str, "ENGINE_", EngineNames, _countof(EngineNames),
				  &value)) {
		return FALSE;
	}
	*type = (TTRegexEngineType)value;
	return TRUE;
}

/**
 *	文字列をエンコーディングにする
 *
 *	@param	str			エンコーディングの名前 ("UTF8" など)
 *						大文字小文字は区別しない,
 *						"ENCODING_" を付けてもよい
 *	@param	encoding	エンコーディング
 *	@retval	TRUE		エンコーディングを返した
 *	@retval	FALSE		知らない名前
 */
BOOL TTRegexStrToEncoding(const char *str, TTRegexEncoding *encoding)
{
	int value;

	if (!FindName(str, "ENCODING_", EncodingNames,
				  _countof(EncodingNames), &value)) {
		return FALSE;
	}
	*encoding = (TTRegexEncoding)value;
	return TRUE;
}

/**
 *	文字列を文法にする
 *
 *	@param	str		文法の名前 ("RUBY" など)
 *					大文字小文字は区別しない, "SYNTAX_" を付けてもよい
 *					"SYNTAX_DEFAULT" は "SYNTAX_" を省略できない
 *	@param	syntax	文法
 *	@retval	TRUE	文法を返した
 *	@retval	FALSE	知らない名前
 */
BOOL TTRegexStrToSyntax(const char *str, TTRegexSyntax *syntax)
{
	int value;

	if (_stricmp(str, "SYNTAX_DEFAULT") == 0) {
		*syntax = TT_REGEX_SYNTAX_DEFAULT;
		return TRUE;
	}
	if (!FindName(str, "SYNTAX_", SyntaxNames, _countof(SyntaxNames),
				  &value)) {
		return FALSE;
	}
	*syntax = (TTRegexSyntax)value;
	return TRUE;
}

/**
 *	文字列をオプションにする
 *
 *	@param	str		オプションの名前 ("IGNORECASE" など)
 *					大文字小文字は区別しない, "OPTION_" を付けてもよい
 *					"OPTION_NONE" は "OPTION_" を省略できない
 *	@param	option	オプション (TT_REGEX_OPT_* のどれか1つ)
 *					"OPTION_NONE" のとき TT_REGEX_OPT_NONE
 *	@retval	TRUE	オプションを返した
 *	@retval	FALSE	知らない名前
 */
BOOL TTRegexStrToOption(const char *str, unsigned int *option)
{
	int value;

	if (_stricmp(str, "OPTION_NONE") == 0) {
		*option = TT_REGEX_OPT_NONE;
		return TRUE;
	}
	if (!FindName(str, "OPTION_", OptionNames, _countof(OptionNames),
				  &value)) {
		return FALSE;
	}
	*option = (unsigned int)value;
	return TRUE;
}

/**
 *	正規表現エンジンを作る
 *
 *	エンジンは設定(エンコーディング, 文法, オプション)を持つ
 *	設定の初期値はエンジンごとに決まっている
 *		Oniguruma	UTF-8, Ruby 文法, オプションなし
 *		PCRE2		UTF-8, SYNTAX_DEFAULT, オプションなし
 *
 *	@param	type	エンジンの種類
 *	@return	エンジン, 不要になったら TTRegexEngineOpe::Destroy() すること
 *			NULL のときエラー
 */
TTRegexEngine *TTRegexCreate(TTRegexEngineType type)
{
	switch (type) {
	case TT_REGEX_ENGINE_ONIGURUMA:
		return TTRegexCreateOnig();
	case TT_REGEX_ENGINE_PCRE2:
		return TTRegexCreatePcre2();
	}
	return NULL;
}
