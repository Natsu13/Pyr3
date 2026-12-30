//Shows variables as debuggers in Windows see them, for pdb.ps1: reader program commands..., "go" runs the program to the next breakpoint
#include <windows.h>
#include <dbgeng.h>
#include <stdio.h>
#include <string.h>

struct Printer : IDebugOutputCallbacks {
	STDMETHOD(QueryInterface)(REFIID id, void** result) {
		*result = id == __uuidof(IUnknown) || id == __uuidof(IDebugOutputCallbacks) ? this : NULL;
		return *result != NULL ? S_OK : E_NOINTERFACE;
	}
	STDMETHOD_(ULONG, AddRef)() { return 1; }
	STDMETHOD_(ULONG, Release)() { return 1; }
	STDMETHOD(Output)(ULONG, PCSTR text) { fputs(text, stdout); return S_OK; }
};

int main(int count, char** arguments) {
	const ULONG TIMEOUT = 10000;
	IDebugClient* client;
	IDebugControl* control;
	IDebugSymbols* symbols;
	Printer output;
	if (count < 2 || DebugCreate(__uuidof(IDebugClient), (void**)&client) != S_OK) return 1;
	if (client->QueryInterface(__uuidof(IDebugControl), (void**)&control) != S_OK || client->QueryInterface(__uuidof(IDebugSymbols), (void**)&symbols) != S_OK) return 1;
	client->SetOutputCallbacks(&output);
	control->AddEngineOptions(DEBUG_ENGOPT_INITIAL_BREAK);
	symbols->SetSymbolPath(".");
	if (client->CreateProcess(0, arguments[1], DEBUG_ONLY_THIS_PROCESS | CREATE_NO_WINDOW) != S_OK) return 1;
	int result = control->WaitForEvent(0, TIMEOUT) == S_OK ? 0 : 1;
	control->Execute(DEBUG_OUTCTL_THIS_CLIENT, ".lines -e", DEBUG_EXECUTE_NOT_LOGGED);
	for (int i = 2; i < count && result == 0; i++) {
		bool is_go = strcmp(arguments[i], "go") == 0;
		control->Execute(DEBUG_OUTCTL_THIS_CLIENT, is_go ? "g" : arguments[i], DEBUG_EXECUTE_NOT_LOGGED);
		if (is_go && control->WaitForEvent(0, TIMEOUT) != S_OK) result = 1;
	}
	client->TerminateProcesses();
	fflush(stdout);
	ExitProcess(result);
}
