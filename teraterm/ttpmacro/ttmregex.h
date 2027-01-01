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
#pragma once

// 正規表現ライブラリのラッパー
//   正規表現ライブラリに依存する型, 定数はこのヘッダに出さない

#include <stddef.h>
#include <windows.h>	// for BOOL

#ifdef __cplusplus
extern "C" {
#endif

// 正規表現エンジンの種類
typedef enum {
	TT_REGEX_ENGINE_ONIGURUMA,
	TT_REGEX_ENGINE_PCRE2,
} TTRegexEngineType;

// TTRegexOpe::Search() の戻り値
//   0 以上のときはマッチした位置を返すので, 戻り値の型は int
typedef enum {
	TT_REGEX_MISMATCH = -1,		// マッチしなかった
	TT_REGEX_ERROR = -2,		// エラー
} TTRegexSearchResult;

// エンコーディング
typedef enum {
	TT_REGEX_ENC_ASCII,
	TT_REGEX_ENC_ISO_8859_1,
	TT_REGEX_ENC_ISO_8859_2,
	TT_REGEX_ENC_ISO_8859_3,
	TT_REGEX_ENC_ISO_8859_4,
	TT_REGEX_ENC_ISO_8859_5,
	TT_REGEX_ENC_ISO_8859_6,
	TT_REGEX_ENC_ISO_8859_7,
	TT_REGEX_ENC_ISO_8859_8,
	TT_REGEX_ENC_ISO_8859_9,
	TT_REGEX_ENC_ISO_8859_10,
	TT_REGEX_ENC_ISO_8859_11,
	TT_REGEX_ENC_ISO_8859_13,
	TT_REGEX_ENC_ISO_8859_14,
	TT_REGEX_ENC_ISO_8859_15,
	TT_REGEX_ENC_ISO_8859_16,
	TT_REGEX_ENC_UTF8,
	TT_REGEX_ENC_UTF16_BE,
	TT_REGEX_ENC_UTF16_LE,
	TT_REGEX_ENC_UTF32_BE,
	TT_REGEX_ENC_UTF32_LE,
	TT_REGEX_ENC_EUC_JP,
	TT_REGEX_ENC_EUC_TW,
	TT_REGEX_ENC_EUC_KR,
	TT_REGEX_ENC_EUC_CN,
	TT_REGEX_ENC_SJIS,
	TT_REGEX_ENC_KOI8_R,
	TT_REGEX_ENC_CP1251,
	TT_REGEX_ENC_BIG5,
	TT_REGEX_ENC_GB18030,
} TTRegexEncoding;

// 文法
typedef enum {
	TT_REGEX_SYNTAX_DEFAULT,
	TT_REGEX_SYNTAX_ASIS,
	TT_REGEX_SYNTAX_POSIX_BASIC,
	TT_REGEX_SYNTAX_POSIX_EXTENDED,
	TT_REGEX_SYNTAX_EMACS,
	TT_REGEX_SYNTAX_GREP,
	TT_REGEX_SYNTAX_GNU_REGEX,
	TT_REGEX_SYNTAX_JAVA,
	TT_REGEX_SYNTAX_PERL,
	TT_REGEX_SYNTAX_PERL_NG,
	TT_REGEX_SYNTAX_RUBY,
} TTRegexSyntax;

// オプション
#define TT_REGEX_OPT_NONE				0
#define TT_REGEX_OPT_SINGLELINE			0x0001
#define TT_REGEX_OPT_MULTILINE			0x0002
#define TT_REGEX_OPT_IGNORECASE			0x0004
#define TT_REGEX_OPT_EXTEND				0x0008
#define TT_REGEX_OPT_FIND_LONGEST		0x0010
#define TT_REGEX_OPT_FIND_NOT_EMPTY		0x0020
#define TT_REGEX_OPT_NEGATE_SINGLELINE	0x0040
#define TT_REGEX_OPT_DONT_CAPTURE_GROUP	0x0080
#define TT_REGEX_OPT_CAPTURE_GROUP		0x0100

/**
 *	設定の項目
 *
 *	TTRegexEngineOpe::GetSetting(), SetSetting() で使う
 *	コメントは value の型
 */
typedef enum {
	TT_REGEX_SETTING_ENCODING,	///< TTRegexEncoding *
	TT_REGEX_SETTING_SYNTAX,	///< TTRegexSyntax *
	TT_REGEX_SETTING_OPTIONS,	///< unsigned int *, TT_REGEX_OPT_*
} TTRegexSettingType;

typedef struct TTRegexTag TTRegex;
typedef struct TTRegexEngineTag TTRegexEngine;

/**
 *	コンパイルした正規表現の関数
 *
 *	どの関数も第1引数に対象の正規表現を渡す
 *	例 re->ope->Destroy(re)
 */
typedef struct {
	/**
	 *	文字列から正規表現にマッチする部分を探す
	 *
	 *	マッチした範囲は GetGroup() で取得する
	 *
	 *	@param	str			探す対象の文字列
	 *	@param	str_len		文字列の長さ(バイト数)
	 *	@retval	0以上				マッチした位置
	 *								(str の先頭からのバイト数)
	 *	@retval	TT_REGEX_MISMATCH	マッチしなかった
	 *	@retval	TT_REGEX_ERROR		エラー
	 */
	int (*Search)(TTRegex *re, const char *str, size_t str_len);

	/**
	 *	直前の Search() のグループ数を返す
	 *
	 *	@return	グループ数, マッチ全体(グループ 0)を含む
	 */
	int (*GetGroupCount)(const TTRegex *re);

	/**
	 *	直前の Search() でマッチした範囲を返す
	 *
	 *	@param	index	グループ番号, 0 はマッチ全体
	 *	@param	beg		範囲の先頭(文字列の先頭からのバイト数)
	 *	@param	end		範囲の末尾の次(文字列の先頭からのバイト数)
	 *	@retval	TRUE	範囲を返した
	 *	@retval	FALSE	グループがない, またはマッチに使われなかった
	 *					(beg, end は 0 になる)
	 */
	BOOL (*GetGroup)(const TTRegex *re, int index, int *beg, int *end);

	/**
	 *	正規表現を破棄する
	 */
	void (*Destroy)(TTRegex *re);
} TTRegexOpe;

/**
 *	コンパイルした正規表現
 *
 *	TTRegexEngineOpe::Compile() で作る
 */
struct TTRegexTag {
	const TTRegexOpe *ope;
	void *private_data;
};

/**
 *	正規表現エンジンの関数
 *
 *	どの関数も第1引数に対象のエンジンを渡す
 *	例 engine->ope->Destroy(engine)
 */
typedef struct {
	/**
	 *	設定を取得する
	 *
	 *	@param	type	設定の項目
	 *	@param	value	現在の値を入れる変数へのポインタ
	 *					型は @ref TTRegexSettingType のコメントを参照
	 *	@retval	TRUE	値を取得した
	 *	@retval	FALSE	知らない項目
	 */
	BOOL (*GetSetting)(TTRegexEngine *engine, TTRegexSettingType type,
					   void *value);

	/**
	 *	設定を変更する
	 *
	 *	@param	type	設定の項目
	 *	@param	value	新しい値を入れた変数へのポインタ
	 *					型は @ref TTRegexSettingType のコメントを参照
	 *	@retval	TRUE	変更した
	 *	@retval	FALSE	知らない項目, またはエンジンが扱えない値
	 *					設定は変更しない
	 */
	BOOL (*SetSetting)(TTRegexEngine *engine, TTRegexSettingType type,
					   const void *value);

	/**
	 *	正規表現をコンパイルする
	 *
	 *	エンジンの設定を使う
	 *	返した正規表現は, エンジンを破棄したあとも使える
	 *
	 *	@param	pattern		正規表現
	 *	@param	pattern_len	正規表現の長さ(バイト数)
	 *	@return	正規表現, 不要になったら TTRegexOpe::Destroy() すること
	 *			NULL のときエラー
	 */
	TTRegex *(*Compile)(TTRegexEngine *engine,
						const char *pattern, size_t pattern_len);

	/**
	 *	正規表現エンジンを破棄する
	 */
	void (*Destroy)(TTRegexEngine *engine);
} TTRegexEngineOpe;

/**
 *	正規表現エンジン
 *
 *	設定(エンコーディング, 文法, オプション)を持つ
 *	TTRegexCreate() で作る, 種類は作ったあと変えられない
 */
struct TTRegexEngineTag {
	const TTRegexEngineOpe *ope;
	void *private_data;
};

/**
 *	正規表現エンジン生成
 */
TTRegexEngine *TTRegexCreate(TTRegexEngineType type);

/**
 *	正規表現ライブラリの名前とバージョン
 *	aboutbox用 ttmregex_version.c
 */
const char *TTRegexGetVersion(TTRegexEngineType type);

/**
 *	TTRegexStrTo*()
 *	文字列(regexoption コマンドの引数など)から値への変換
 *
 *	@param	str		解析する文字列
 *	@retval	TRUE	有効な文字列
 *	@retval	FALSE	無効な文字列
 */
BOOL TTRegexStrToEngine(const char *str, TTRegexEngineType *type);
BOOL TTRegexStrToEncoding(const char *str, TTRegexEncoding *encoding);
BOOL TTRegexStrToSyntax(const char *str, TTRegexSyntax *syntax);
BOOL TTRegexStrToOption(const char *str, unsigned int *option);

#ifdef __cplusplus
}
#endif
