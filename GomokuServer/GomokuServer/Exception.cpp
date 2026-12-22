#include "stdafx.h"
#include "ThreadLocal.h"
#include "Exception.h"
#include "Log.h"
#include <fstream>
#include <DbgHelp.h>
#include <TlHelp32.h>
#include <strsafe.h>

#define MAX_BUFF_SIZE 1024

void MakeDump(EXCEPTION_POINTERS* e)
{
	TCHAR tszFileName[MAX_BUFF_SIZE] = { 0 };
	SYSTEMTIME stTime = { 0 };
	GetSystemTime(&stTime);
	StringCbPrintf(tszFileName,
		_countof(tszFileName),
		_T("C:\\game\\crash.dmp"));

	HANDLE hFile = CreateFile(tszFileName, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
	if (hFile == INVALID_HANDLE_VALUE)
		return;

	MINIDUMP_EXCEPTION_INFORMATION exceptionInfo;
	exceptionInfo.ThreadId = GetCurrentThreadId();
	exceptionInfo.ExceptionPointers = e;
	exceptionInfo.ClientPointers = FALSE;

	MiniDumpWriteDump(
		GetCurrentProcess(),
		GetCurrentProcessId(),
		hFile,
		MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory | MiniDumpWithFullMemory),
		e ? &exceptionInfo : NULL,
		NULL,
		NULL);

	if (hFile)
	{
		CloseHandle(hFile);
		hFile = NULL;
	}
	
}


static void LogStackTrace(EXCEPTION_POINTERS* exceptionInfo, FILE* file)
{
	HANDLE process = GetCurrentProcess();
	HANDLE thread = GetCurrentThread();
	SymInitialize(process, "C:\\game", TRUE);
	SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME | SYMOPT_LOAD_LINES);
	CONTEXT context = *exceptionInfo->ContextRecord;
	STACKFRAME64 frame = {};
	DWORD machine = IMAGE_FILE_MACHINE_AMD64;
	frame.AddrPC.Offset = context.Rip;
	frame.AddrPC.Mode = AddrModeFlat;
	frame.AddrFrame.Offset = context.Rbp;
	frame.AddrFrame.Mode = AddrModeFlat;
	frame.AddrStack.Offset = context.Rsp;
	frame.AddrStack.Mode = AddrModeFlat;
	char symbolBuffer[sizeof(SYMBOL_INFO) + MAX_SYM_NAME * sizeof(TCHAR)];
	for (int i = 0; i < 64; ++i)
	{
		if (!StackWalk64(machine, process, thread, &frame, &context, NULL,
			SymFunctionTableAccess64, SymGetModuleBase64, NULL))
			break;
		if (frame.AddrPC.Offset == 0)
			break;
		SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(symbolBuffer);
		symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
		symbol->MaxNameLen = MAX_SYM_NAME;
		DWORD64 displacement = 0;
		const char* symbolName = "(unknown)";
		if (SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol))
			symbolName = symbol->Name;
		IMAGEHLP_MODULE64 module = {};
		module.SizeOfStruct = sizeof(module);
		const char* moduleName = SymGetModuleInfo64(process, frame.AddrPC.Offset, &module)
			? module.ModuleName : "?";
		fprintf(file, "  %s!%s + 0x%llX [0x%llX]\n", moduleName, symbolName,
			static_cast<unsigned long long>(displacement),
			static_cast<unsigned long long>(frame.AddrPC.Offset));
	}
	SymCleanup(process);
}

LONG WINAPI ExceptionFilter(EXCEPTION_POINTERS* exceptionInfo)
{
	FILE* crashFile = nullptr;
	if (0 == fopen_s(&crashFile, "C:\\game\\crash.log", "a") && crashFile)
	{
		fprintf(crashFile, "Unhandled exception code: 0x%08X\n",
			exceptionInfo && exceptionInfo->ExceptionRecord ? exceptionInfo->ExceptionRecord->ExceptionCode : 0);
		if (exceptionInfo)
			LogStackTrace(exceptionInfo, crashFile);
		fclose(crashFile);
	}
	if ( IsDebuggerPresent() )
		return EXCEPTION_CONTINUE_SEARCH ;

	
	THREADENTRY32 te32;
	DWORD myThreadId = GetCurrentThreadId();
	DWORD myProcessId = GetCurrentProcessId();

	HANDLE hThreadSnap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (hThreadSnap != INVALID_HANDLE_VALUE)
	{
		te32.dwSize = sizeof(THREADENTRY32);

		if (Thread32First(hThreadSnap, &te32))
		{
			do
			{
				/// except myself
				if (te32.th32OwnerProcessID == myProcessId && te32.th32ThreadID != myThreadId)
				{
					HANDLE hThread = OpenThread(THREAD_ALL_ACCESS, FALSE, te32.th32ThreadID);
					if (hThread)
					{
						SuspendThread(hThread);
					}
				}

			} while (Thread32Next(hThreadSnap, &te32));

		}

		CloseHandle(hThreadSnap);
	}
		
	
	std::ofstream historyOut("logs\\exception_eventlog.txt", std::ofstream::out);

	LoggerUtil::EventLogDumpOut(historyOut);

	historyOut.flush();
	historyOut.close();

	/// dump file
	MakeDump(exceptionInfo);

	ExitProcess(1);

	/// the end here

	return EXCEPTION_EXECUTE_HANDLER;
	
}