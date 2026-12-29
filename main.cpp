// Secenek verilmezse pencere acilir, verilirse komut satirinda calisir.

#include "core.h"
#include "gui.h"

#include <windows.h>
#include <shellapi.h>

#include <string>

namespace {

void Print(const std::string& text) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    const std::string line = text + "\r\n";
    DWORD written = 0, mode = 0;
    if (GetConsoleMode(out, &mode)) {
        const std::wstring wide = Wide(line);
        WriteConsoleW(out, wide.c_str(), static_cast<DWORD>(wide.size()), &written, nullptr);
    } else {
        WriteFile(out, line.c_str(), static_cast<DWORD>(line.size()), &written, nullptr);
    }
}

// Pencereli programlar konsola bagli baslamaz. Cikti bir dosyaya ya da programa gitmiyorsa
// cagiran konsola baglan.
void ConnectConsole() {
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN) return;
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    SetStdHandle(STD_OUTPUT_HANDLE, CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    Print("");
}

using Action = Result (*)(Item);

int RunAll(Action action, bool network, bool system) {
    if (!IsRunAsAdmin()) {
        Print(T("Yönetici izni gerekiyor", "Administrator rights are needed"));
        return 1;
    }
    int failures = 0;
    for (Item item : AllItems()) {
        if (IsNetworkItem(item) ? !network : !system) continue;
        const Result r = action(item);
        const char* tag = r.outcome == Outcome::Done      ? T("[TAMAM]   ", "[OK]     ")
                          : r.outcome == Outcome::Skipped ? T("[ATLANDI] ", "[SKIPPED]")
                                                          : T("[HATA]    ", "[ERROR]  ");
        if (r.outcome == Outcome::Failed) ++failures;
        Print(std::string(tag) + " " + ItemTitle(item) + ": " + r.text);
    }
    return failures ? 1 : 0;
}

int CommandLine(const std::wstring& option) {
    if (option == L"--network") return RunAll(ApplyItem, true, false);
    if (option == L"--system") return RunAll(ApplyItem, false, true);
    if (option == L"--undo") return RunAll(RestoreItem, true, true);
    if (option == L"--defaults") return RunAll(ResetItem, true, true);
    if (option == L"--status") {
        for (Item item : AllItems()) {
            const ItemState s = ReadItem(item);
            Print(ItemTitle(item) + ": " + s.value + (s.hasBackup ? T(" (yedek var)", " (backup kept)") : ""));
        }
        return 0;
    }
    if (option == L"--ping") {
        const PingResult p = Ping(5);
        Print("1.1.1.1: " + PingText(p));
        return p.received ? 0 : 1;
    }
    Print(std::string("Qrux Network Optimizer ") + APP_VERSION);
    Print(T("  --network    ağ ayarlarını değiştir\r\n"
            "  --system     sistem ayarlarını değiştir\r\n"
            "  --undo       yedekteki eski ayarlara dön\r\n"
            "  --defaults   Windows varsayılanlarına dön (1.x kullananlar için)\r\n"
            "  --status     şu anki değerleri göster\r\n"
            "  --ping       ping testi\r\n"
            "Seçenek verilmezse pencere açılır. Hata olursa çıkış kodu 1 olur.",
            "  --network    change network settings\r\n"
            "  --system     change system settings\r\n"
            "  --undo       go back to the saved settings\r\n"
            "  --defaults   go back to Windows defaults (for 1.x users)\r\n"
            "  --status     show current values\r\n"
            "  --ping       ping test\r\n"
            "Without an option the window opens. Exit code is 1 on errors."));
    return option == L"--help" ? 0 : 2;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    g_turkish = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_TURKISH;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const std::wstring option = argc > 1 ? argv[1] : L"";
    LocalFree(argv);
    if (!option.empty()) {
        ConnectConsole();
        return CommandLine(argc > 2 ? L"--?" : option);
    }
    return RunWindow(instance, show);
}
