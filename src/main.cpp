#include "ui/app.h"
#include <objbase.h>
#include <shellapi.h>
#include <cstdio>

static LONG WINAPI HosEWPilotUnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    std::wstring logPath = hp::get_app_data_dir() + L"\\crash.log";
    hp::UniqueHandle f(CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (f.valid() && ep && ep->ExceptionRecord) {
        char buf[512];
        int n = sprintf_s(buf,
            "HosEW Pilot Crash Report\r\n"
            "ExceptionCode: 0x%08lX\r\n"
            "ExceptionAddress: 0x%p\r\n",
            ep->ExceptionRecord->ExceptionCode,
            ep->ExceptionRecord->ExceptionAddress
        );
        DWORD written = 0;
        WriteFile(f.get(), buf, (DWORD)n, &written, nullptr);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    SetUnhandledExceptionFilter(HosEWPilotUnhandledExceptionFilter);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT oleHr = OleInitialize(nullptr);

    std::wstring initialPath;
    if (lpCmdLine && lpCmdLine[0]) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            if (argc >= 2 && argv[1] && argv[1][0]) {
                initialPath = argv[1];
            }
            LocalFree(argv);
        }
    }

    int exitCode = 0;
    {
        hp::App app;
        if (app.init(hInst, initialPath)) {
            exitCode = app.run();
        } else {
            MessageBoxW(nullptr, L"Failed to initialize Direct2D/Direct3D11 graphics.", L"HosEW Pilot", MB_ICONERROR);
            exitCode = 1;
        }
    }

    if (SUCCEEDED(oleHr)) OleUninitialize();
    return exitCode;
}
