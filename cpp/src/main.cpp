#include "MainWindow.hpp"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    PrinterFixer::MainWindow window(hInstance);
    if (!window.Create()) {
        MessageBoxW(nullptr,
                    L"Nao foi possivel inicializar a janela principal do aplicativo.",
                    L"Erro Fatal", MB_ICONERROR | MB_OK);
        return 1;
    }
    return window.RunMessageLoop();
}
