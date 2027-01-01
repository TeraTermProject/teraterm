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

// 正規表現ライブラリのラッパー, Oniguruma 版

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Oniguruma: Regular expression library
#define ONIG_STATIC
#include "oniguruma.h"

#include "ttmregex.h"
#include "ttmregex_engine.h"

typedef struct {
	TTRegex base;
	regex_t *reg;
	OnigRegion *region;
} OnigHandle;

// エンジン, 設定を持つ
typedef struct {
	TTRegexEngine base;
	TTRegexEncoding encoding;
	TTRegexSyntax syntax;
	unsigned int options;		// TT_REGEX_OPT_* の組み合わせ
} OnigEngine;

static OnigEncoding GetEncoding(TTRegexEncoding encoding)
{
	switch (encoding) {
	case TT_REGEX_ENC_ASCII:		return ONIG_ENCODING_ASCII;
	case TT_REGEX_ENC_ISO_8859_1:	return ONIG_ENCODING_ISO_8859_1;
	case TT_REGEX_ENC_ISO_8859_2:	return ONIG_ENCODING_ISO_8859_2;
	case TT_REGEX_ENC_ISO_8859_3:	return ONIG_ENCODING_ISO_8859_3;
	case TT_REGEX_ENC_ISO_8859_4:	return ONIG_ENCODING_ISO_8859_4;
	case TT_REGEX_ENC_ISO_8859_5:	return ONIG_ENCODING_ISO_8859_5;
	case TT_REGEX_ENC_ISO_8859_6:	return ONIG_ENCODING_ISO_8859_6;
	case TT_REGEX_ENC_ISO_8859_7:	return ONIG_ENCODING_ISO_8859_7;
	case TT_REGEX_ENC_ISO_8859_8:	return ONIG_ENCODING_ISO_8859_8;
	case TT_REGEX_ENC_ISO_8859_9:	return ONIG_ENCODING_ISO_8859_9;
	case TT_REGEX_ENC_ISO_8859_10:	return ONIG_ENCODING_ISO_8859_10;
	case TT_REGEX_ENC_ISO_8859_11:	return ONIG_ENCODING_ISO_8859_11;
	case TT_REGEX_ENC_ISO_8859_13:	return ONIG_ENCODING_ISO_8859_13;
	case TT_REGEX_ENC_ISO_8859_14:	return ONIG_ENCODING_ISO_8859_14;
	case TT_REGEX_ENC_ISO_8859_15:	return ONIG_ENCODING_ISO_8859_15;
	case TT_REGEX_ENC_ISO_8859_16:	return ONIG_ENCODING_ISO_8859_16;
	case TT_REGEX_ENC_UTF8:			return ONIG_ENCODING_UTF8;
	case TT_REGEX_ENC_UTF16_BE:		return ONIG_ENCODING_UTF16_BE;
	case TT_REGEX_ENC_UTF16_LE:		return ONIG_ENCODING_UTF16_LE;
	case TT_REGEX_ENC_UTF32_BE:		return ONIG_ENCODING_UTF32_BE;
	case TT_REGEX_ENC_UTF32_LE:		return ONIG_ENCODING_UTF32_LE;
	case TT_REGEX_ENC_EUC_JP:		return ONIG_ENCODING_EUC_JP;
	case TT_REGEX_ENC_EUC_TW:		return ONIG_ENCODING_EUC_TW;
	case TT_REGEX_ENC_EUC_KR:		return ONIG_ENCODING_EUC_KR;
	case TT_REGEX_ENC_EUC_CN:		return ONIG_ENCODING_EUC_CN;
	case TT_REGEX_ENC_SJIS:			return ONIG_ENCODING_SJIS;
	case TT_REGEX_ENC_KOI8_R:		return ONIG_ENCODING_KOI8_R;
	case TT_REGEX_ENC_CP1251:		return ONIG_ENCODING_CP1251;
	case TT_REGEX_ENC_BIG5:			return ONIG_ENCODING_BIG5;
	case TT_REGEX_ENC_GB18030:		return ONIG_ENCODING_GB18030;
	}
	return ONIG_ENCODING_UNDEF;
}

static OnigSyntaxType *GetSyntax(TTRegexSyntax syntax)
{
	switch (syntax) {
	case TT_REGEX_SYNTAX_DEFAULT:		return ONIG_SYNTAX_DEFAULT;
	case TT_REGEX_SYNTAX_ASIS:			return ONIG_SYNTAX_ASIS;
	case TT_REGEX_SYNTAX_POSIX_BASIC:	return ONIG_SYNTAX_POSIX_BASIC;
	case TT_REGEX_SYNTAX_POSIX_EXTENDED:
		return ONIG_SYNTAX_POSIX_EXTENDED;
	case TT_REGEX_SYNTAX_EMACS:			return ONIG_SYNTAX_EMACS;
	case TT_REGEX_SYNTAX_GREP:			return ONIG_SYNTAX_GREP;
	case TT_REGEX_SYNTAX_GNU_REGEX:		return ONIG_SYNTAX_GNU_REGEX;
	case TT_REGEX_SYNTAX_JAVA:			return ONIG_SYNTAX_JAVA;
	case TT_REGEX_SYNTAX_PERL:			return ONIG_SYNTAX_PERL;
	case TT_REGEX_SYNTAX_PERL_NG:		return ONIG_SYNTAX_PERL_NG;
	case TT_REGEX_SYNTAX_RUBY:			return ONIG_SYNTAX_RUBY;
	}
	return NULL;
}

static OnigOptionType GetOptions(unsigned int options)
{
	static const struct {
		unsigned int opt;
		OnigOptionType onig_opt;
	} table[] = {
		{ TT_REGEX_OPT_SINGLELINE, ONIG_OPTION_SINGLELINE },
		{ TT_REGEX_OPT_MULTILINE, ONIG_OPTION_MULTILINE },
		{ TT_REGEX_OPT_IGNORECASE, ONIG_OPTION_IGNORECASE },
		{ TT_REGEX_OPT_EXTEND, ONIG_OPTION_EXTEND },
		{ TT_REGEX_OPT_FIND_LONGEST, ONIG_OPTION_FIND_LONGEST },
		{ TT_REGEX_OPT_FIND_NOT_EMPTY, ONIG_OPTION_FIND_NOT_EMPTY },
		{ TT_REGEX_OPT_NEGATE_SINGLELINE, ONIG_OPTION_NEGATE_SINGLELINE },
		{ TT_REGEX_OPT_DONT_CAPTURE_GROUP, ONIG_OPTION_DONT_CAPTURE_GROUP },
		{ TT_REGEX_OPT_CAPTURE_GROUP, ONIG_OPTION_CAPTURE_GROUP },
	};
	OnigOptionType onig_opt = ONIG_OPTION_NONE;
	size_t i;

	for (i = 0; i < _countof(table); i++) {
		if (options & table[i].opt) {
			onig_opt |= table[i].onig_opt;
		}
	}
	return onig_opt;
}

static int OnigSearch(TTRegex *handle, const char *str, size_t str_len)
{
	OnigHandle *re = (OnigHandle *)handle->private_data;
	const UChar *start = (const UChar *)str;
	const UChar *end = start + str_len;
	int r;

	r = onig_search(re->reg, start, end, start, end, re->region,
					ONIG_OPTION_NONE);
	if (r >= 0) {
		return r;
	}
	if (r == ONIG_MISMATCH) {
		return TT_REGEX_MISMATCH;
	}
	else {
		UChar s[ONIG_MAX_ERROR_MESSAGE_LEN];
		onig_error_code_to_str(s, r);
		fprintf(stderr, "ERROR: %s\n", s);
		return TT_REGEX_ERROR;
	}
}

static int OnigGetGroupCount(const TTRegex *handle)
{
	const OnigHandle *re = (const OnigHandle *)handle->private_data;

	return re->region->num_regs;
}

static BOOL OnigGetGroup(const TTRegex *handle, int index,
						 int *beg, int *end)
{
	const OnigHandle *re = (const OnigHandle *)handle->private_data;
	const OnigRegion *region = re->region;

	if (index < 0 || index >= region->num_regs ||
		region->beg[index] == ONIG_REGION_NOTPOS) {
		*beg = 0;
		*end = 0;
		return FALSE;
	}
	*beg = region->beg[index];
	*end = region->end[index];
	return TRUE;
}

static void OnigDestroy(TTRegex *handle)
{
	OnigHandle *re = (OnigHandle *)handle->private_data;

	onig_region_free(re->region, 1 /* 1:free self, 0:free contents only */);
	onig_free(re->reg);
	onig_end();
	free(re);
}

static const TTRegexOpe OnigOpe = {
	OnigSearch,
	OnigGetGroupCount,
	OnigGetGroup,
	OnigDestroy,
};

static TTRegex *OnigCompile(const char *pattern, size_t pattern_len,
							const OnigEngine *engine)
{
	const UChar *p = (const UChar *)pattern;
	OnigErrorInfo einfo;
	int r;
	OnigHandle *re = (OnigHandle *)calloc(1, sizeof(*re));
	if (re == NULL) {
		return NULL;
	}

	r = onig_new(&re->reg, p, p + pattern_len,
				 GetOptions(engine->options),
				 GetEncoding(engine->encoding),
				 GetSyntax(engine->syntax), &einfo);
	if (r != ONIG_NORMAL) {
		UChar s[ONIG_MAX_ERROR_MESSAGE_LEN];
		onig_error_code_to_str(s, r, &einfo);
		fprintf(stderr, "ERROR: %s\n", s);
		free(re);
		return NULL;
	}

	re->region = onig_region_new();
	if (re->region == NULL) {
		onig_free(re->reg);
		free(re);
		return NULL;
	}

	re->base.ope = &OnigOpe;
	re->base.private_data = re;
	return &re->base;
}

static BOOL OnigEngineGetSetting(TTRegexEngine *base,
								 TTRegexSettingType type, void *value)
{
	const OnigEngine *engine = (const OnigEngine *)base->private_data;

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

// Oniguruma はすべての値を扱える
static BOOL OnigEngineSetSetting(TTRegexEngine *base,
								 TTRegexSettingType type, const void *value)
{
	OnigEngine *engine = (OnigEngine *)base->private_data;

	switch (type) {
	case TT_REGEX_SETTING_ENCODING:
		engine->encoding = *(const TTRegexEncoding *)value;
		return TRUE;
	case TT_REGEX_SETTING_SYNTAX:
		engine->syntax = *(const TTRegexSyntax *)value;
		return TRUE;
	case TT_REGEX_SETTING_OPTIONS:
		engine->options = *(const unsigned int *)value;
		return TRUE;
	}
	return FALSE;
}

static TTRegex *OnigEngineCompile(TTRegexEngine *base,
								  const char *pattern, size_t pattern_len)
{
	const OnigEngine *engine = (const OnigEngine *)base->private_data;

	return OnigCompile(pattern, pattern_len, engine);
}

static void OnigEngineDestroy(TTRegexEngine *base)
{
	free(base->private_data);
}

static const TTRegexEngineOpe OnigEngineOpe = {
	OnigEngineGetSetting,
	OnigEngineSetSetting,
	OnigEngineCompile,
	OnigEngineDestroy,
};

/**
 *	Oniguruma のエンジンを作る
 *
 *	設定の初期値は UTF-8, Ruby 文法, オプションなし
 *
 *	@return	エンジン, NULL のときエラー
 */
TTRegexEngine *TTRegexCreateOnig(void)
{
	OnigEngine *engine = (OnigEngine *)calloc(1, sizeof(*engine));
	if (engine == NULL) {
		return NULL;
	}
	engine->encoding = TT_REGEX_ENC_UTF8;
	engine->syntax = TT_REGEX_SYNTAX_RUBY;
	engine->options = TT_REGEX_OPT_NONE;
	engine->base.ope = &OnigEngineOpe;
	engine->base.private_data = engine;
	return &engine->base;
}
