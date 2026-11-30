/*
 * Copyright (C) 1994-1998 T. Teranishi
 * (C) 2007- TeraTerm Project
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

/* TERATERM.EXE, Communication routines */
#ifdef __cplusplus
extern "C" {
#endif

void CommInit(PComVar cv);
void CommOpen(HWND HW, PTTSet ts, PComVar cv);
#ifndef NO_I18N
void CommStart(PComVar cv, LONG lParam, PTTSet ts);
#else
void CommStart(PComVar cv, LONG lParam);
#endif
BOOL CommCanClose(PComVar cv);
void CommClose(PComVar cv);
void CommProcRRQ(PComVar cv);
void CommReceive(PComVar cv);
void CommSend(PComVar cv);
void CommSendBreak(PComVar cv, int msec);
void CommResetSerial(PTTSet ts, PComVar cv, BOOL ClearBuffer);
void CommLock(PTTSet ts, PComVar cv, BOOL Lock);
DWORD PrnOpen(const wchar_t *DevName);
int PrnWrite(PCHAR b, int c);
void PrnCancel();
void PrnClose();

extern BOOL TCPIPClosed;

#ifdef __cplusplus
}
#endif
