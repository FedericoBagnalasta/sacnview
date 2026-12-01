#include "gtest/gtest.h"

#include <QApplication>
#include <QTimer>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>

// Diagnostics for CI, where only the test output is available: print the stack of the first
// access violations (gtest only reports "SEH exception with code 0xc0000005").
static LONG CALLBACK reportAccessViolation(PEXCEPTION_POINTERS info)
{
  if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  static LONG reports = 0;
  if (InterlockedIncrement(&reports) > 3) return EXCEPTION_CONTINUE_SEARCH;

  const HANDLE process = GetCurrentProcess();
  static bool symbolsReady = false;
  if (!symbolsReady)
  {
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);
    symbolsReady = true;
  }

  const EXCEPTION_RECORD * record = info->ExceptionRecord;
  fprintf(stderr, "ACCESS VIOLATION at %p, %s address %p, thread %lu\n",
    record->ExceptionAddress,
    record->ExceptionInformation[0] ? "writing" : "reading",
    reinterpret_cast<void *>(record->ExceptionInformation[1]),
    GetCurrentThreadId());

#ifdef _M_X64
  CONTEXT context = *info->ContextRecord;
  STACKFRAME64 frame = {};
  frame.AddrPC.Offset = context.Rip;
  frame.AddrPC.Mode = AddrModeFlat;
  frame.AddrFrame.Offset = context.Rbp;
  frame.AddrFrame.Mode = AddrModeFlat;
  frame.AddrStack.Offset = context.Rsp;
  frame.AddrStack.Mode = AddrModeFlat;
  for (int i = 0; i < 30; ++i)
  {
    if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context, nullptr,
          SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
      break;
    const DWORD64 address = frame.AddrPC.Offset;
    if (!address) break;

    char symbolBuffer[sizeof(SYMBOL_INFO) + 256] = {};
    auto * symbol = reinterpret_cast<PSYMBOL_INFO>(symbolBuffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;
    DWORD64 displacement = 0;
    const char * name = SymFromAddr(process, address, &displacement, symbol) ? symbol->Name : "?";

    IMAGEHLP_MODULE64 module = {};
    module.SizeOfStruct = sizeof(module);
    const char * moduleName = SymGetModuleInfo64(process, address, &module) ? module.ModuleName : "?";

    IMAGEHLP_LINE64 line = {};
    line.SizeOfStruct = sizeof(line);
    DWORD lineDisplacement = 0;
    if (SymGetLineFromAddr64(process, address, &lineDisplacement, &line))
      fprintf(stderr, "  #%d %s!%s (%s:%lu)\n", i, moduleName, name, line.FileName, line.LineNumber);
    else
      fprintf(stderr, "  #%d %s!%s +0x%llx\n", i, moduleName, name, static_cast<unsigned long long>(displacement));
  }
#endif
  fflush(stderr);
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif

GTEST_API_ int main(int argc, char* argv[])
{
#ifdef _WIN32
  AddVectoredExceptionHandler(1, reportAccessViolation);
#endif

  // Ensure that the tests run after QApplication is running its event loop
  // Prevents a crash at shutdown
  // Allows tests that require signals & slots to execute
  QApplication app(argc, argv);
  // Keep the preferences of the tests apart from those of the application
  QCoreApplication::setOrganizationName("sACNView-unittest");
  QCoreApplication::setApplicationName("unit_test_sACNView");

  // Invoke the test suite after exec()
  // Uses lambda to capture argc and argv
  QTimer::singleShot(0, [&]() {
    ::testing::InitGoogleTest(&argc, argv);
    int testResult = RUN_ALL_TESTS();
    app.exit(testResult);
    }
  );

  return app.exec();
}
