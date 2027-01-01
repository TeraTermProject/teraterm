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

// 正規表現ライブラリのラッパー, PCRE2 版

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// PCRE2: Perl Compatible Regular Expressions
#define PCRE2_STATIC
#define PCRE2_CODE_UNIT_WIDTH 8
#include "pcre2.h"

#include "ttmregex.h"
#include "ttmregex_engine.h"

// 扱えるオプション
//   TT_REGEX_OPT_FIND_LONGEST は扱えない
#define SUPPORTED_OPTIONS \
	(TT_REGEX_OPT_SINGLELINE | TT_REGEX_OPT_MULTILINE | \
	 TT_REGEX_OPT_IGNORECASE | TT_REGEX_OPT_EXTEND | \
	 TT_REGEX_OPT_FIND_NOT_EMPTY | TT_REGEX_OPT_NEGATE_SINGLELINE | \
	 TT_REGEX_OPT_DONT_CAPTURE_GROUP | TT_REGEX_OPT_CAPTURE_GROUP)

typedef struct {
	TTRegex base;
	pcre2_code *code;
	pcre2_match_data *match_data;
	uint32_t match_options;
} Pcre2Handle;

// エンジン, 設定を持つ
typedef struct {
	TTRegexEngine base;
	TTRegexEncoding encoding;
	TTRegexSyntax syntax;
	unsigned int options;		// TT_REGEX_OPT_* の組み合わせ
} Pcre2Engine;

/**
 *	エンコーディングを pcre2_compile() のオプションにする
 *
 *	UTF-8 だけを扱える
 *
 *	@retval	TRUE	扱えるエンコーディング
 *	@retval	FALSE	扱えないエンコーディング
 */
static BOOL GetEncodingOptions(TTRegexEncoding encoding, uint32_t *options)
{
	if (encoding != TT_REGEX_ENC_UTF8) {
		return FALSE;
	}
	// 不正な UTF-8 があってもエラーにしない
	*options = PCRE2_UTF | PCRE2_MATCH_INVALID_UTF;
	return TRUE;
}

/**
 *	文法を pcre2_compile() のオプションにする
 *
 *	PCRE2 の文法は Perl 互換の1種類だけ
 *	DEFAULT と PERL を扱える, 違いは '^', '$' の扱い
 *
 *	@retval	TRUE	扱える文法
 *	@retval	FALSE	扱えない文法
 */
static BOOL GetSyntaxOptions(TTRegexSyntax syntax, uint32_t *options)
{
	switch (syntax) {
	case TT_REGEX_SYNTAX_DEFAULT:
		// '^', '$' は行頭, 行末にマッチする
		//   Oniguruma の初期値(Ruby 文法)と同じ動作
		*options = PCRE2_MULTILINE;
		return TRUE;
	case TT_REGEX_SYNTAX_PERL:
		// '^', '$' は文字列の先頭, 末尾にマッチする
		//   Oniguruma の Perl 文法と同じ動作
		*options = 0;
		return TRUE;
	default:
		return FALSE;
	}
}

/**
 *	設定を PCRE2 のオプションにする
 *
 *	@param	engine			エンジン, 設定を使う
 *	@param	compile_options	pcre2_compile() のオプション
 *	@param	match_options	pcre2_match() のオプション
 *	@retval	TRUE	扱える設定
 *	@retval	FALSE	扱えない設定
 */
static BOOL GetOptions(const Pcre2Engine *engine,
					   uint32_t *compile_options, uint32_t *match_options)
{
	const unsigned int opt = engine->options;
	uint32_t enc_options;
	uint32_t options;

	if ((opt & ~SUPPORTED_OPTIONS) != 0 ||
		!GetEncodingOptions(engine->encoding, &enc_options) ||
		!GetSyntaxOptions(engine->syntax, &options)) {
		return FALSE;
	}
	options |= enc_options;

	if (opt & TT_REGEX_OPT_SINGLELINE) {
		options &= ~(uint32_t)PCRE2_MULTILINE;
	}
	if (opt & TT_REGEX_OPT_NEGATE_SINGLELINE) {
		options |= PCRE2_MULTILINE;
	}
	if (opt & TT_REGEX_OPT_MULTILINE) {
		// '.' が改行にマッチする
		options |= PCRE2_DOTALL;
	}
	if (opt & TT_REGEX_OPT_IGNORECASE) {
		options |= PCRE2_CASELESS;
	}
	if (opt & TT_REGEX_OPT_EXTEND) {
		options |= PCRE2_EXTENDED;
	}
	if (opt & TT_REGEX_OPT_DONT_CAPTURE_GROUP) {
		options |= PCRE2_NO_AUTO_CAPTURE;
	}
	// TT_REGEX_OPT_CAPTURE_GROUP
	//   名前付きグループ, 名前なしグループの両方をキャプチャする
	//   PCRE2 は常にこの動作

	*compile_options = options;
	*match_options =
		(opt & TT_REGEX_OPT_FIND_NOT_EMPTY) ? PCRE2_NOTEMPTY : 0;
	return TRUE;
}

static void PrintError(int errorcode)
{
	PCRE2_UCHAR s[256];

	pcre2_get_error_message(errorcode, s, _countof(s));
	fprintf(stderr, "ERROR: %s\n", (const char *)s);
}

static int Pcre2Search(TTRegex *handle, const char *str, size_t str_len)
{
	Pcre2Handle *re = (Pcre2Handle *)handle->private_data;
	const PCRE2_SIZE *ovector;
	int r;

	r = pcre2_match(re->code, (PCRE2_SPTR)str, str_len, 0,
					re->match_options, re->match_data, NULL);
	if (r == PCRE2_ERROR_NOMATCH) {
		return TT_REGEX_MISMATCH;
	}
	if (r < 0) {
		PrintError(r);
		return TT_REGEX_ERROR;
	}

	ovector = pcre2_get_ovector_pointer(re->match_data);
	if (ovector[0] > ovector[1]) {
		// \K でマッチの先頭が末尾より後ろになった
		return TT_REGEX_ERROR;
	}
	return (int)ovector[0];
}

static int Pcre2GetGroupCount(const TTRegex *handle)
{
	const Pcre2Handle *re = (const Pcre2Handle *)handle->private_data;

	return (int)pcre2_get_ovector_count(re->match_data);
}

static BOOL Pcre2GetGroup(const TTRegex *handle, int index,
						  int *beg, int *end)
{
	const Pcre2Handle *re = (const Pcre2Handle *)handle->private_data;
	const PCRE2_SIZE *ovector = pcre2_get_ovector_pointer(re->match_data);

	if (index < 0 ||
		(uint32_t)index >= pcre2_get_ovector_count(re->match_data) ||
		ovector[index * 2] == PCRE2_UNSET) {
		*beg = 0;
		*end = 0;
		return FALSE;
	}
	*beg = (int)ovector[index * 2];
	*end = (int)ovector[index * 2 + 1];
	return TRUE;
}

static void Pcre2Destroy(TTRegex *handle)
{
	Pcre2Handle *re = (Pcre2Handle *)handle->private_data;

	pcre2_match_data_free(re->match_data);
	pcre2_code_free(re->code);
	free(re);
}

static const TTRegexOpe Pcre2Ope = {
	Pcre2Search,
	Pcre2GetGroupCount,
	Pcre2GetGroup,
	Pcre2Destroy,
};

static TTRegex *Pcre2Compile(const char *pattern, size_t pattern_len,
							 const Pcre2Engine *engine)
{
	uint32_t compile_options;
	int errorcode;
	PCRE2_SIZE erroroffset;
	Pcre2Handle *re = (Pcre2Handle *)calloc(1, sizeof(*re));
	if (re == NULL) {
		return NULL;
	}

	if (!GetOptions(engine, &compile_options, &re->match_options)) {
		free(re);
		return NULL;
	}

	re->code = pcre2_compile((PCRE2_SPTR)pattern, pattern_len,
							 compile_options, &errorcode, &erroroffset,
							 NULL);
	if (re->code == NULL) {
		PrintError(errorcode);
		free(re);
		return NULL;
	}

	re->match_data = pcre2_match_data_create_from_pattern(re->code, NULL);
	if (re->match_data == NULL) {
		pcre2_code_free(re->code);
		free(re);
		return NULL;
	}

	re->base.ope = &Pcre2Ope;
	re->base.private_data = re;
	return &re->base;
}

static BOOL Pcre2EngineGetSetting(TTRegexEngine *base,
								  TTRegexSettingType type, void *value)
{
	const Pcre2Engine *engine = (const Pcre2Engine *)base->private_data;

	switch (type) {
	case TT_REGEX_SETTING_ENCODING:
		*(TTRegexEncoding *)value = engine->encoding;
		return TRUE;
	case TT_REGEX_SETTING_SYNTAX:
		*(TTRegexSyntax *)value = engine->syntax;
		return TRUE;
	case TT_REGEX_SETTING_OPTIONS:
		*(unsigned int *)value = engine->options;
		return TRUE;
	}
	return FALSE;
}

static BOOL Pcre2EngineSetSetting(TTRegexEngine *base,
								  TTRegexSettingType type,
								  const void *value)
{
	Pcre2Engine *engine = (Pcre2Engine *)base->private_data;
	TTRegexEncoding encoding;
	TTRegexSyntax syntax;
	unsigned int options;
	uint32_t pcre2_options;

	switch (type) {
	case TT_REGEX_SETTING_ENCODING:
		encoding = *(const TTRegexEncoding *)value;
		if (!GetEncodingOptions(encoding, &pcre2_options)) {
			return FALSE;
		}
		engine->encoding = encoding;
		return TRUE;
	case TT_REGEX_SETTING_SYNTAX:
		syntax = *(const TTRegexSyntax *)value;
		if (!GetSyntaxOptions(syntax, &pcre2_options)) {
			return FALSE;
		}
		engine->syntax = syntax;
		return TRUE;
	case TT_REGEX_SETTING_OPTIONS:
		options = *(const unsigned int *)value;
		if ((options & ~SUPPORTED_OPTIONS) != 0) {
			return FALSE;
		}
		engine->options = options;
		return TRUE;
	}
	return FALSE;
}

static TTRegex *Pcre2EngineCompile(TTRegexEngine *base,
								   const char *pattern, size_t pattern_len)
{
	const Pcre2Engine *engine = (const Pcre2Engine *)base->private_data;

	return Pcre2Compile(pattern, pattern_len, engine);
}

static void Pcre2EngineDestroy(TTRegexEngine *base)
{
	free(base->private_data);
}

static const TTRegexEngineOpe Pcre2EngineOpe = {
	Pcre2EngineGetSetting,
	Pcre2EngineSetSetting,
	Pcre2EngineCompile,
	Pcre2EngineDestroy,
};

/**
 *	PCRE2 のエンジンを作る
 *
 *	設定の初期値は UTF-8, SYNTAX_DEFAULT, オプションなし
 *
 *	@return	エンジン, NULL のときエラー
 */
TTRegexEngine *TTRegexCreatePcre2(void)
{
	Pcre2Engine *engine = (Pcre2Engine *)calloc(1, sizeof(*engine));
	if (engine == NULL) {
		return NULL;
	}
	engine->encoding = TT_REGEX_ENC_UTF8;
	engine->syntax = TT_REGEX_SYNTAX_DEFAULT;
	engine->options = TT_REGEX_OPT_NONE;
	engine->base.ope = &Pcre2EngineOpe;
	engine->base.private_data = engine;
	return &engine->base;
}
