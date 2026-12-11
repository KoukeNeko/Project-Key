// Linked into the engine tests: a crash prints its exception and stack, symbols from the tests'
// PDBs, where Windows would end the process with only an exit code for CI to show.
#include <windows.h>
#include <dbghelp.h>

#include <cstdio>

#pragma comment(lib, "dbghelp.lib")

namespace {

LONG WINAPI PrintCrash(EXCEPTION_POINTERS* info) {
  std::fprintf(stderr, "exception 0x%08lx at %p\n", info->ExceptionRecord->ExceptionCode, info->ExceptionRecord->ExceptionAddress);
  HANDLE process = GetCurrentProcess(), thread = GetCurrentThread();
  SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
  SymInitialize(process, nullptr, TRUE);
  CONTEXT context = *info->ContextRecord;
  STACKFRAME64 frame{};
#if defined(_M_ARM64) || defined(__aarch64__)
  DWORD machine = IMAGE_FILE_MACHINE_ARM64;
  frame.AddrPC.Offset = context.Pc;
  frame.AddrStack.Offset = context.Sp;
  frame.AddrFrame.Offset = context.Fp;
#else
  DWORD machine = IMAGE_FILE_MACHINE_AMD64;
  frame.AddrPC.Offset = context.Rip;
  frame.AddrStack.Offset = context.Rsp;
  frame.AddrFrame.Offset = context.Rbp;
#endif
  frame.AddrPC.Mode = frame.AddrStack.Mode = frame.AddrFrame.Mode = AddrModeFlat;
  for (int depth = 0; depth < 64 && StackWalk64(machine, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64,
                                                SymGetModuleBase64, nullptr);
       depth++) {
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;
    DWORD64 displacement = 0;
    DWORD column = 0;
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    bool named = SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol);
    bool placed = SymGetLineFromAddr64(process, frame.AddrPC.Offset, &column, &line);
    std::fprintf(stderr, "  %p %s %s:%lu\n", reinterpret_cast<void*>(frame.AddrPC.Offset), named ? symbol->Name : "?",
                 placed ? line.FileName : "?", placed ? line.LineNumber : 0ul);
  }
  std::fflush(stderr);
  return EXCEPTION_EXECUTE_HANDLER;
}

const bool kInstalled = (SetUnhandledExceptionFilter(PrintCrash), true);

}  // namespace
