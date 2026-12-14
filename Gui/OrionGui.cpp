// Orion Dumper - Native Win32 GUI
// Giao diện cho RobloxDumper: chọn tiến trình, chạy dump, xem live log (std::cout
// được chuyển hướng vào ô log), và trạng thái (version/base/DataModel/offsets).
//
// Dùng lại nguyên logic trong Dumping/dumper_core.hpp (không viết lại thuật toán).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <string>
#include <sstream>
#include <fstream>
#include <regex>
#include <streambuf>

#include "dumper_core.hpp"   // class RobloxDumper

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

// ───── Control IDs ─────
enum {
    IDC_PROC = 1001, IDC_REFRESH, IDC_FINDROBLOX,
    IDC_OUTFILE, IDC_BROWSE,
    IDC_DUMP, IDC_INJECT, IDC_OPENOUT, IDC_OPENFOLDER,
    IDC_LOG,
    IDC_ST_VERSION, IDC_ST_BASE, IDC_ST_DM, IDC_ST_CLASSES, IDC_ST_OFFSETS,
    IDC_STATUSBAR
};
#define WM_APP_LOG  (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

static HWND g_hLog = nullptr, g_hProc = nullptr, g_hOut = nullptr;
static HWND g_hVersion, g_hBase, g_hDM, g_hClasses, g_hOffsets, g_hStatus, g_hDump;
static HFONT g_font = nullptr, g_mono = nullptr;
static bool g_running = false;

// ───── Chuyển std::cout -> ô log GUI (live) ─────
class GuiLogBuf : public std::streambuf {
    HWND hwnd; std::string buf;
public:
    explicit GuiLogBuf(HWND h) : hwnd(h) {}
protected:
    int overflow(int c) override {
        if (c != EOF) { char ch = (char)c; buf.push_back(ch); if (ch == '\n') flushLine(); }
        return c;
    }
    std::streamsize xsputn(const char* s, std::streamsize n) override {
        for (std::streamsize i = 0; i < n; ++i) { buf.push_back(s[i]); if (s[i] == '\n') flushLine(); }
        return n;
    }
    void flushLine() {
        // EDIT control cần \r\n để xuống dòng
        std::string line;
        for (char c : buf) { if (c == '\n') line += "\r\n"; else line.push_back(c); }
        PostMessageA(hwnd, WM_APP_LOG, 0, (LPARAM)new std::string(std::move(line)));
        buf.clear();
    }
};

static void AppendLog(const std::string& s) {
    int len = GetWindowTextLengthA(g_hLog);
    SendMessageA(g_hLog, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageA(g_hLog, EM_REPLACESEL, FALSE, (LPARAM)s.c_str());
}

// ───── Kết quả trả về UI thread khi xong ─────
struct DoneInfo {
    bool ok; std::string version; uintptr_t base; uintptr_t dm; size_t classes; long long offsets;
};

static long long ParseOffsetCount(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return -1;
    std::stringstream ss; ss << f.rdbuf();
    std::string c = ss.str();
    std::smatch m;
    if (std::regex_search(c, m, std::regex(R"(Offsets found\s+(\d+))")))
        return std::stoll(m[1].str());
    // fallback: đếm số hex
    long long n = 0; std::regex hx(R"(0x[0-9A-Fa-f]+)");
    for (auto it = std::sregex_iterator(c.begin(), c.end(), hx); it != std::sregex_iterator(); ++it) ++n;
    return n;
}

struct ThreadArgs { HWND hwnd; DWORD pid; std::string outfile; };

static DWORD WINAPI DumpThread(LPVOID p) {
    ThreadArgs* a = (ThreadArgs*)p;
    DoneInfo* info = new DoneInfo{ false, "Unknown", 0, 0, 0, -1 };

    GuiLogBuf gbuf(a->hwnd);
    std::streambuf* oldOut = std::cout.rdbuf(&gbuf);
    std::streambuf* oldErr = std::cerr.rdbuf(&gbuf);

    try {
        std::cout << "Orion Dumper (GUI)\n============================\n\n";
        RobloxDumper dumper;

        std::cout << "Attempting to connect to kernel driver...\n";
        if (dumper.ConnectKernel()) std::cout << "Using kernel driver for memory access\n";
        else std::cout << "Kernel driver not available, using user-mode API\n";

        if (!dumper.AttachToProcess(a->pid)) throw std::runtime_error("AttachToProcess failed");
        std::cout << "Attached to process " << a->pid << "\n";

        if (!dumper.FindRobloxBase()) throw std::runtime_error("Failed to find Roblox base address");

        std::cout << "Finding Roblox version...\n";   dumper.FindVersion();
        std::cout << "Finding DataModel...\n";         dumper.FindDataModel();
        std::cout << "Dumping classes...\n";           dumper.DumpClasses();
        std::cout << "Saving offsets to " << a->outfile << "...\n";
        dumper.SaveDump(a->outfile);
        std::cout << "\nDump complete!\n";

        info->ok = true;
        info->version = dumper.GetVersion();
        info->base = dumper.GetBase();
        info->dm = dumper.GetDataModel();
        info->classes = dumper.GetClassCount();
        info->offsets = ParseOffsetCount(a->outfile);
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
    } catch (...) {
        std::cerr << "Unknown error occurred\n";
    }

    std::cout.rdbuf(oldOut);
    std::cerr.rdbuf(oldErr);
    PostMessageA(a->hwnd, WM_APP_DONE, 0, (LPARAM)info);
    delete a;
    return 0;
}

// ───── Liệt kê tiến trình ─────
static void RefreshProcesses() {
    SendMessageA(g_hProc, CB_RESETCONTENT, 0, 0);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    int robloxIdx = -1, idx = 0;
    if (Process32First(snap, &pe)) {
        do {
            char item[320];
            wsprintfA(item, "%s  (PID %lu)", pe.szExeFile, pe.th32ProcessID);
            int i = (int)SendMessageA(g_hProc, CB_ADDSTRING, 0, (LPARAM)item);
            SendMessageA(g_hProc, CB_SETITEMDATA, i, (LPARAM)pe.th32ProcessID);
            if (_stricmp(pe.szExeFile, "RobloxPlayerBeta.exe") == 0) robloxIdx = i;
            idx++;
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    SendMessageA(g_hProc, CB_SETCURSEL, robloxIdx >= 0 ? robloxIdx : 0, 0);
}

static void SelectRoblox() {
    int n = (int)SendMessageA(g_hProc, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < n; ++i) {
        char buf[320]; SendMessageA(g_hProc, CB_GETLBTEXT, i, (LPARAM)buf);
        if (strstr(buf, "RobloxPlayerBeta.exe")) { SendMessageA(g_hProc, CB_SETCURSEL, i, 0); return; }
    }
    MessageBoxA(nullptr, "Khong tim thay RobloxPlayerBeta.exe.\nHay mo Roblox len truoc.", "Orion", MB_ICONWARNING);
}

static DWORD SelectedPid() {
    int i = (int)SendMessageA(g_hProc, CB_GETCURSEL, 0, 0);
    if (i == CB_ERR) return 0;
    return (DWORD)SendMessageA(g_hProc, CB_GETITEMDATA, i, 0);
}

static std::string GetOutFile() {
    char b[MAX_PATH]; GetWindowTextA(g_hOut, b, MAX_PATH);
    return b[0] ? std::string(b) : std::string("Offsets.hpp");
}

static void SetStatus(const char* s) { SetWindowTextA(g_hStatus, s); }

// ───── Dialog chọn file ─────
static std::string BrowseSave(const char* filter, const char* def) {
    char file[MAX_PATH]; strcpy_s(file, def);
    OPENFILENAMEA ofn{}; ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter; ofn.lpstrFile = file; ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    return GetSaveFileNameA(&ofn) ? std::string(file) : std::string();
}
static std::string BrowseOpen(const char* filter) {
    char file[MAX_PATH] = ""; OPENFILENAMEA ofn{}; ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter; ofn.lpstrFile = file; ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    return GetOpenFileNameA(&ofn) ? std::string(file) : std::string();
}

static HWND mk(const char* cls, const char* txt, DWORD style, int x, int y, int w, int h, HWND parent, int id) {
    HWND c = CreateWindowExA(0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                             parent, (HMENU)(INT_PTR)id, GetModuleHandle(nullptr), nullptr);
    SendMessageA(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_font = CreateFontA(-15, 0,0,0, FW_NORMAL, 0,0,0, DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0, "Segoe UI");
        g_mono = CreateFontA(-14, 0,0,0, FW_NORMAL, 0,0,0, DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0, "Consolas");
        int x = 16, y = 14, lblW = 110;

        mk("STATIC", "Tien trinh:", SS_LEFT, x, y+4, lblW, 20, hwnd, 0);
        g_hProc = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, x+lblW, y, 360, 260, hwnd, IDC_PROC);
        mk("BUTTON", "Lam moi", 0, x+lblW+372, y, 90, 26, hwnd, IDC_REFRESH);
        mk("BUTTON", "Tim Roblox", 0, x+lblW+470, y, 100, 26, hwnd, IDC_FINDROBLOX);
        y += 40;

        mk("STATIC", "File xuat:", SS_LEFT, x, y+4, lblW, 20, hwnd, 0);
        g_hOut = mk("EDIT", "Offsets.hpp", WS_BORDER | ES_AUTOHSCROLL, x+lblW, y, 360, 26, hwnd, IDC_OUTFILE);
        mk("BUTTON", "Chon...", 0, x+lblW+372, y, 90, 26, hwnd, IDC_BROWSE);
        y += 44;

        g_hDump = mk("BUTTON", "  BAT DAU DUMP", BS_DEFPUSHBUTTON, x, y, 170, 34, hwnd, IDC_DUMP);
        mk("BUTTON", "Inject DLL...", 0, x+182, y, 120, 34, hwnd, IDC_INJECT);
        mk("BUTTON", "Mo file xuat", 0, x+310, y, 120, 34, hwnd, IDC_OPENOUT);
        mk("BUTTON", "Mo thu muc", 0, x+438, y, 120, 34, hwnd, IDC_OPENFOLDER);
        y += 48;

        // Status group
        mk("STATIC", "Version:",   SS_LEFT, x,      y, 70, 18, hwnd, 0);
        g_hVersion = mk("STATIC", "-", SS_LEFT, x+72, y, 260, 18, hwnd, IDC_ST_VERSION);
        mk("STATIC", "Classes:",   SS_LEFT, x+340, y, 70, 18, hwnd, 0);
        g_hClasses = mk("STATIC", "-", SS_LEFT, x+412, y, 160, 18, hwnd, IDC_ST_CLASSES);
        y += 22;
        mk("STATIC", "Base:",      SS_LEFT, x,      y, 70, 18, hwnd, 0);
        g_hBase = mk("STATIC", "-", SS_LEFT, x+72, y, 260, 18, hwnd, IDC_ST_BASE);
        mk("STATIC", "Offsets:",   SS_LEFT, x+340, y, 70, 18, hwnd, 0);
        g_hOffsets = mk("STATIC", "-", SS_LEFT, x+412, y, 160, 18, hwnd, IDC_ST_OFFSETS);
        y += 22;
        mk("STATIC", "DataModel:", SS_LEFT, x,      y, 70, 18, hwnd, 0);
        g_hDM = mk("STATIC", "-", SS_LEFT, x+72, y, 500, 18, hwnd, IDC_ST_DM);
        y += 28;

        mk("STATIC", "Log:", SS_LEFT, x, y, 100, 18, hwnd, 0);
        y += 20;
        g_hLog = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            x, y, 588, 240, hwnd, (HMENU)IDC_LOG, GetModuleHandle(nullptr), nullptr);
        SendMessageA(g_hLog, WM_SETFONT, (WPARAM)g_mono, TRUE);

        g_hStatus = CreateWindowExA(0, "STATIC", "San sang.",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_SUNKEN, 0, 0, 10, 10, hwnd, (HMENU)IDC_STATUSBAR, nullptr, nullptr);
        SendMessageA(g_hStatus, WM_SETFONT, (WPARAM)g_font, TRUE);

        RefreshProcesses();
        return 0;
    }

    case WM_SIZE: {
        RECT rc; GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom;
        // log + status bar co giãn theo cửa sổ
        MoveWindow(g_hLog, 16, 262, w - 32, h - 262 - 26, TRUE);
        MoveWindow(g_hStatus, 0, h - 22, w, 22, TRUE);
        return 0;
    }

    case WM_COMMAND: {
        switch (LOWORD(wp)) {
        case IDC_REFRESH: RefreshProcesses(); return 0;
        case IDC_FINDROBLOX: SelectRoblox(); return 0;
        case IDC_BROWSE: {
            std::string f = BrowseSave("C++ Header\0*.hpp;*.h\0All\0*.*\0", "Offsets.hpp");
            if (!f.empty()) SetWindowTextA(g_hOut, f.c_str());
            return 0;
        }
        case IDC_DUMP: {
            if (g_running) return 0;
            DWORD pid = SelectedPid();
            if (!pid) { MessageBoxA(hwnd, "Hay chon mot tien trinh.", "Orion", MB_ICONWARNING); return 0; }
            SetWindowTextA(g_hLog, "");
            SetWindowTextA(g_hVersion, "-"); SetWindowTextA(g_hBase, "-");
            SetWindowTextA(g_hDM, "-"); SetWindowTextA(g_hClasses, "-"); SetWindowTextA(g_hOffsets, "-");
            g_running = true;
            EnableWindow(g_hDump, FALSE);
            SetStatus("Dang dump... (co the mat vai giay)");
            ThreadArgs* a = new ThreadArgs{ hwnd, pid, GetOutFile() };
            CloseHandle(CreateThread(nullptr, 0, DumpThread, a, 0, nullptr));
            return 0;
        }
        case IDC_INJECT: {
            DWORD pid = SelectedPid();
            if (!pid) { MessageBoxA(hwnd, "Hay chon mot tien trinh.", "Orion", MB_ICONWARNING); return 0; }
            std::string dll = BrowseOpen("DLL\0*.dll\0All\0*.*\0");
            if (dll.empty()) return 0;
            std::string args = std::to_string(pid) + " \"" + dll + "\"";
            HINSTANCE r = ShellExecuteA(hwnd, "runas", "Injector.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
            if ((INT_PTR)r <= 32) MessageBoxA(hwnd, "Khong chay duoc Injector.exe (co o cung thu muc khong?).", "Orion", MB_ICONERROR);
            return 0;
        }
        case IDC_OPENOUT: {
            std::string f = GetOutFile();
            if ((INT_PTR)ShellExecuteA(hwnd, "open", f.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32)
                MessageBoxA(hwnd, "Chua co file xuat. Hay dump truoc.", "Orion", MB_ICONINFORMATION);
            return 0;
        }
        case IDC_OPENFOLDER:
            ShellExecuteA(hwnd, "open", ".", nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        return 0;
    }

    case WM_APP_LOG: {
        std::string* s = (std::string*)lp;
        AppendLog(*s);
        delete s;
        return 0;
    }

    case WM_APP_DONE: {
        DoneInfo* i = (DoneInfo*)lp;
        char b[128];
        SetWindowTextA(g_hVersion, i->version.c_str());
        wsprintfA(b, "0x%llX", (unsigned long long)i->base);       SetWindowTextA(g_hBase, b);
        wsprintfA(b, "0x%llX", (unsigned long long)i->dm);          SetWindowTextA(g_hDM, b);
        wsprintfA(b, "%llu", (unsigned long long)i->classes);       SetWindowTextA(g_hClasses, b);
        if (i->offsets >= 0) { wsprintfA(b, "%lld", i->offsets); SetWindowTextA(g_hOffsets, b); }
        SetStatus(i->ok ? "Dump xong!" : "Dump that bai - xem log.");
        g_running = false;
        EnableWindow(g_hDump, TRUE);
        delete i;
        return 0;
    }

    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nShow) {
    WNDCLASSA wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "OrionDumperGui";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, "OrionDumperGui", "Orion Dumper - Roblox Offset Extractor",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 640, 580,
        nullptr, nullptr, hInst, nullptr);
    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessage(hwnd, &msg)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    }
    return 0;
}
