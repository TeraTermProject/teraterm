/*
 * Copyright (C) 1994-1998 T. Teranishi
 * (C) 2006- TeraTerm Project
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

/* TTMACRO.EXE, main */

#include <stdio.h>
#include <crtdbg.h>
#include <windows.h>
#include <commctrl.h>

#include "teraterm.h"
#include "compat_win.h"
#include "ttmdlg.h"
#include "tmfc.h"
#include "dlglib.h"
#include "dllutil.h"
#include "codeconv.h"
#include "win32helper.h"
#include "ttdebug.h"

#include "ttm_res.h"
#include "ttmmain.h"
#include "ttl.h"
#include "ttmacro.h"
#include "ttmlib.h"
#include "ttlib.h"
#include "ttmdlg.h"

#if defined(_MSC_VER) && defined(_DEBUG)
#define new new(_NORMAL_BLOCK, __FILE__, __LINE__)
#endif

wchar_t *UILanguageFileW;
static wchar_t *SetupFNameW;
static HWND CtrlWnd;
static HINSTANCE hInst;
static DWORD BoostTimeMs;

static BOOL Busy;
static CCtrlWindow *pCCtrlWindow;

DPI_AWARENESS_CONTEXT DPIAware;

HINSTANCE GetInstance()
{
	return hInst;
}

HWND GetHWND()
{
	return CtrlWnd;
}

static void init()
{
	DebugSetException(L"ttpmacro");

	HomeDirW = GetHomeDirW(hInst);
	SetupFNameW = GetDefaultFNameW(HomeDirW, L"TERATERM.INI");

	UILanguageFileW = GetUILanguageFileFullW(SetupFNameW);

	DLLInit();
	WinCompatInit();

	// DPI Aware (高DPI対応)
	DPIAware = DPI_AWARENESS_CONTEXT_UNAWARE;
	if (pIsValidDpiAwarenessContext != NULL && pSetThreadDpiAwarenessContext != NULL) {
		wchar_t Temp[4];
		GetPrivateProfileStringW(L"Tera Term", L"DPIAware", NULL, Temp, _countof(Temp), SetupFNameW);
		if (_wcsicmp(Temp, L"on") == 0) {
			if (pIsValidDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) == TRUE) {
				pSetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
				DPIAware = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2;
			}
		}
	}

	// UILanguageFileの "Tera Term" セクション "DLG_SYSTEM_FONT" のフォントに設定する
	LOGFONTW logfont;
	GetI18nLogfontW(L"Tera Term", L"DlgFont", &logfont, 0, SetupFNameW);
	SetDialogFont(logfont.lfFaceName, logfont.lfHeight, logfont.lfCharSet,
				  UILanguageFileW, "Tera Term", "DLG_SYSTEM_FONT");

	int boost_time = (int)GetPrivateProfileIntW(L"Macro", L"BoostTime", 0, SetupFNameW);
	if (boost_time < 0) {
		// マイナスの時は 0 として扱う
		boost_time = 0;
	}
	BoostTimeMs = (DWORD)boost_time;

	// マクロの正規表現エンジンの種類
	//   エントリがない, 知らない名前のときは変更しない(Oniguruma のまま)
	wchar_t regex_engine[32];
	GetPrivateProfileStringW(L"Macro", L"RegexEngine", L"", regex_engine,
							 _countof(regex_engine), SetupFNameW);
	if (regex_engine[0] != 0) {
		char *regex_engineA = ToCharW(regex_engine);
		TTRegexEngineType type;
		if (TTRegexStrToEngine(regex_engineA, &type)) {
			TTLSetRegexEngineType(type);
		}
		free(regex_engineA);
	}
}

// TTMACRO main engine
static BOOL OnIdle(LONG lCount)
{
	BOOL Continue;

	// Avoid multi entry
	if (Busy) {
		return FALSE;
	}
	Busy = TRUE;
	if (pCCtrlWindow != NULL) {
		Continue = pCCtrlWindow->OnIdle();
	}
	else {
		Continue = FALSE;
	}
	Busy = FALSE;
	return Continue;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPreInst,
                   LPSTR lpszCmdLine, int nCmdShow)
{
	hInst = hInstance;
	LONG lCount = 0;

#ifdef _DEBUG
	_CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif

//	InitCommonControls();
	init();

	Busy = TRUE;
	pCCtrlWindow = new CCtrlWindow(hInst);
	pCCtrlWindow->Create();

	if (!VOption) {
		if (IOption) {
			nCmdShow = SW_SHOWMINIMIZED;
		}
		ShowWindow(pCCtrlWindow->m_hWnd, nCmdShow);
	}

	Busy = FALSE;

	HWND hWnd = pCCtrlWindow->GetSafeHwnd();
	CtrlWnd = hWnd;

	// message pump
	MSG msg;
	DWORD idle_enter_tick = GetTickCount();
	BOOL sleep_enable = FALSE;
	for (;;) {
		// Windowsのメッセージがない場合のループ
		for(;;) {
			if (PeekMessageA(&msg, NULL, 0, 0, PM_NOREMOVE) != FALSE) {
				// メッセージが存在した、ループを抜ける
				break;
			}

			if (!OnIdle(lCount)) {
				// idle不要
				if (BoostTimeMs == 0) {
					// メッセージが来た時、即時に復帰する
					// メッセージが来ない時、最大 1ms 待ってポーリングに戻る
					MsgWaitForMultipleObjects(0, NULL, FALSE, 1, QS_ALLINPUT);
				} else {
					if (!sleep_enable) {
						if (GetTickCount() - idle_enter_tick > BoostTimeMs) {
							// idle不要時間がある程度継続したら、待ち時間を入れる
							sleep_enable = TRUE;
						}
					}
					if (sleep_enable) {
						// メッセージが来た時、即時に復帰する
						// メッセージが来ない時、最大 2ms 待ってポーリングに戻る
						MsgWaitForMultipleObjects(0, NULL, FALSE, 2, QS_ALLINPUT);
					}
				}
				lCount = 0;
			} else {
				// 要idle
				idle_enter_tick = GetTickCount();
				sleep_enable = FALSE;
			}
		}

		// Windowsのメッセージが空になるまで処理する
		for(;;) {
			if (GetMessageW(&msg, NULL, 0, 0) == FALSE) {
				// WM_QUIT
				goto exit_message_loop;
			}
			if (IsDialogMessageW(hWnd, &msg) != 0) {
				/* 処理された*/
			} else {
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}

			if (PeekMessageA(&msg, NULL, 0, 0, PM_NOREMOVE) == FALSE) {
				// メッセージがなくなった、ループを抜ける
				break;
			}
		}
	}
exit_message_loop:

	pCCtrlWindow->DestroyWindow();
	delete pCCtrlWindow;
	pCCtrlWindow = NULL;

	free(UILanguageFileW);
	free(SetupFNameW);
	free(HomeDirW);
	DLLExit();
	return ExitCode;
}
