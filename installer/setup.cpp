// setup.cpp - SmolderSetup.exe: a normal Windows setup wizard for Smolder.
//
// Installs for the current Windows user only: no admin rights, no
// internet. The files to install are packed onto the end of this .exe
// by build_setup.ps1.
//
// Build:  installer\build_setup.bat
//
//   SmolderSetup.exe               the wizard
//   SmolderSetup.exe /S            install with the default choices, no windows
//   uninstall.exe /uninstall       remove Smolder (Settings > Apps runs this)
//   uninstall.exe /uninstall /S    the same, with no questions
//
// Pages: Welcome -> Options (folder, PATH, .smd icon, VS Code extension)
//        -> Installing (progress bar) -> Finished.

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

static const wchar_t* APP = L"Smolder";
static const wchar_t* VERSION = L"0.10.0";
static const wchar_t* PUBLISHER = L"Smolder";
static const wchar_t* EXTENSION_ID = L"smolder-lang.smolder";
static const wchar_t* UNINSTALL_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Smolder";

enum { IDI_APP = 1 };

// ---------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------

static std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::wstring env(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH * 2);
    return n ? std::wstring(buf, n) : L"";
}

static std::wstring self_path() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::wstring(buf, n);
}

static std::wstring parent_dir(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"" : p.substr(0, s);
}

static bool exists(const std::wstring& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static std::wstring trim_slash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    return p;
}

static bool same_path(const std::wstring& a, const std::wstring& b) {
    return lstrcmpiW(trim_slash(a).c_str(), trim_slash(b).c_str()) == 0;
}

static std::wstring default_dir() {
    return env(L"LOCALAPPDATA") + L"\\Programs\\Smolder";
}

// ---------------------------------------------------------------
// The packed files
// ---------------------------------------------------------------
//
// At the end of the .exe: the files, then an 8-byte offset of the
// first one, then the 8 bytes "SMDPAK01". Each file is a 2-byte name
// length, the name (UTF-8, with / between folders), an 8-byte size and
// the bytes.

struct Packed {
    std::wstring name;
    size_t at;
    size_t size;
};

static std::vector<char> g_exe;           // this .exe, read once
static std::vector<Packed> g_files;
static size_t g_stub_size = 0;           // the program without the files

static bool load_payload() {
    HANDLE h = CreateFileW(self_path().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    GetFileSizeEx(h, &size);
    g_exe.resize((size_t)size.QuadPart);
    DWORD got = 0;
    bool ok = ReadFile(h, g_exe.data(), (DWORD)g_exe.size(), &got, nullptr) && got == g_exe.size();
    CloseHandle(h);
    if (!ok || g_exe.size() < 16) return false;
    if (memcmp(g_exe.data() + g_exe.size() - 8, "SMDPAK01", 8) != 0) return false;

    uint64_t start;
    memcpy(&start, g_exe.data() + g_exe.size() - 16, 8);
    g_stub_size = (size_t)start;
    size_t at = (size_t)start, end = g_exe.size() - 16;
    while (at < end) {
        uint16_t len;
        memcpy(&len, &g_exe[at], 2);
        at += 2;
        std::string name(&g_exe[at], len);
        at += len;
        uint64_t bytes;
        memcpy(&bytes, &g_exe[at], 8);
        at += 8;
        g_files.push_back({widen(name), at, (size_t)bytes});
        at += (size_t)bytes;
    }
    return at == end;
}

static size_t payload_bytes() {
    size_t n = 0;
    for (const Packed& f : g_files) n += f.size;
    return n;
}

// ---------------------------------------------------------------
// The steps of installing and removing
// ---------------------------------------------------------------

struct Options {
    std::wstring dir;
    bool path = true;
    bool icon = true;
    bool vscode = true;
};

// Reports progress: 0..100 and what is happening.
using Progress = void (*)(int percent, const std::wstring& what);

static bool write_file(const std::wstring& path, const char* data, size_t n) {
    SHCreateDirectoryExW(nullptr, parent_dir(path).c_str(), nullptr);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    bool ok = WriteFile(h, data, (DWORD)n, &put, nullptr) && put == n;
    CloseHandle(h);
    return ok;
}

// VS Code's 'code' command (code.cmd), or "".
static std::wstring find_code() {
    wchar_t buf[MAX_PATH];
    if (SearchPathW(nullptr, L"code.cmd", nullptr, MAX_PATH, buf, nullptr)) return buf;
    std::wstring guess = env(L"LOCALAPPDATA") + L"\\Programs\\Microsoft VS Code\\bin\\code.cmd";
    return exists(guess) ? guess : L"";
}

// Run a command with no window and wait for it. Returns its exit code.
static DWORD run_hidden(std::wstring cmd, DWORD wait_ms = 180000) {
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi))
        return (DWORD)-1;
    WaitForSingleObject(pi.hProcess, wait_ms);
    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

static void tell_windows_path_changed() {
    DWORD_PTR r;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment",
                        SMTO_ABORTIFHUNG, 3000, &r);
}

// Add dir to (or remove it from) the user's PATH.
static bool set_path(const std::wstring& dir, bool add) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Environment", 0, nullptr, 0, KEY_READ | KEY_WRITE,
                        nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    DWORD type = REG_EXPAND_SZ, bytes = 0;
    std::wstring path;
    if (RegQueryValueExW(k, L"Path", nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS && bytes) {
        path.resize(bytes / sizeof(wchar_t));
        RegQueryValueExW(k, L"Path", nullptr, &type, (BYTE*)&path[0], &bytes);
        while (!path.empty() && path.back() == 0) path.pop_back();
    }
    // Split, drop our folder, put it back at the end if adding.
    std::vector<std::wstring> parts;
    size_t s = 0;
    while (s <= path.size()) {
        size_t e = path.find(L';', s);
        if (e == std::wstring::npos) e = path.size();
        std::wstring part = path.substr(s, e - s);
        if (!part.empty() && !same_path(part, dir)) parts.push_back(part);
        s = e + 1;
    }
    if (add) parts.push_back(dir);
    std::wstring out;
    for (size_t i = 0; i < parts.size(); i++) out += (i ? L";" : L"") + parts[i];
    LONG r = RegSetValueExW(k, L"Path", 0, type == REG_SZ ? REG_SZ : REG_EXPAND_SZ,
                            (const BYTE*)out.c_str(), (DWORD)((out.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    tell_windows_path_changed();
    return r == ERROR_SUCCESS;
}

static bool set_key(HKEY root, const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    HKEY k;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)value.c_str(),
                            (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static bool set_dword(HKEY root, const std::wstring& key, const wchar_t* name, DWORD value) {
    HKEY k;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&value, sizeof value);
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static std::wstring get_key(HKEY root, const std::wstring& key, const wchar_t* name) {
    wchar_t buf[1024];
    DWORD bytes = sizeof buf;
    if (RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, buf, &bytes) != ERROR_SUCCESS)
        return L"";
    return buf;
}

// .smd files: the icon, a name, and opening in VS Code.
static void register_smd(const std::wstring& dir) {
    std::wstring classes = L"Software\\Classes\\";
    set_key(HKEY_CURRENT_USER, classes + L".smd", nullptr, L"Smolder.Source");
    set_key(HKEY_CURRENT_USER, classes + L".smd", L"Content Type", L"text/plain");
    set_key(HKEY_CURRENT_USER, classes + L".smd", L"PerceivedType", L"text");
    set_key(HKEY_CURRENT_USER, classes + L"Smolder.Source", nullptr, L"Smolder source file");
    set_key(HKEY_CURRENT_USER, classes + L"Smolder.Source\\DefaultIcon", nullptr, dir + L"\\smolder.ico");
    std::wstring code = find_code();
    std::wstring exe = code.empty() ? env(L"LOCALAPPDATA") + L"\\Programs\\Microsoft VS Code\\Code.exe"
                                    : parent_dir(parent_dir(code)) + L"\\Code.exe";
    if (exists(exe))
        set_key(HKEY_CURRENT_USER, classes + L"Smolder.Source\\shell\\open\\command", nullptr,
                L"\"" + exe + L"\" \"%1\"");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

static void unregister_smd() {
    if (get_key(HKEY_CURRENT_USER, L"Software\\Classes\\.smd", nullptr) == L"Smolder.Source")
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\.smd");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Smolder.Source");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

// An entry in Settings > Apps, for this user.
static void register_uninstall(const std::wstring& dir) {
    HKEY r = HKEY_CURRENT_USER;
    set_key(r, UNINSTALL_KEY, L"DisplayName", APP);
    set_key(r, UNINSTALL_KEY, L"DisplayVersion", VERSION);
    set_key(r, UNINSTALL_KEY, L"Publisher", PUBLISHER);
    set_key(r, UNINSTALL_KEY, L"DisplayIcon", dir + L"\\smolder.ico");
    set_key(r, UNINSTALL_KEY, L"InstallLocation", dir);
    set_key(r, UNINSTALL_KEY, L"UninstallString", L"\"" + dir + L"\\uninstall.exe\" /uninstall");
    set_key(r, UNINSTALL_KEY, L"QuietUninstallString", L"\"" + dir + L"\\uninstall.exe\" /uninstall /S");
    set_dword(r, UNINSTALL_KEY, L"NoModify", 1);
    set_dword(r, UNINSTALL_KEY, L"NoRepair", 1);
    set_dword(r, UNINSTALL_KEY, L"EstimatedSize", (DWORD)(payload_bytes() / 1024));
}

// Install everything. Returns "" or what went wrong.
static std::wstring install(const Options& o, Progress progress) {
    std::wstring dir = trim_slash(o.dir);
    progress(2, L"Making " + dir);
    if (SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr) != ERROR_SUCCESS && !exists(dir))
        return L"Could not make the folder " + dir;

    size_t total = payload_bytes(), done = 0;
    for (const Packed& f : g_files) {
        std::wstring name = f.name;
        for (wchar_t& ch : name)
            if (ch == L'/') ch = L'\\';
        progress(5 + (int)(70.0 * done / (total ? total : 1)), L"Copying " + name);
        if (!write_file(dir + L"\\" + name, &g_exe[f.at], f.size)) {
            return L"Could not write " + dir + L"\\" + name +
                   L".\n\nIf a Smolder program or game is running, close it and try again.";
        }
        done += f.size;
    }
    // The uninstaller: this program without the packed files.
    if (!write_file(dir + L"\\uninstall.exe", g_exe.data(), g_stub_size))
        return L"Could not write the uninstaller.";

    if (o.path) {
        progress(78, L"Adding Smolder to your PATH");
        if (!set_path(dir, true)) return L"Could not change your PATH.";
    }
    if (o.icon) {
        progress(82, L"Giving .smd files the Smolder icon");
        register_smd(dir);
    }
    progress(85, L"Adding Smolder to Settings > Apps");
    register_uninstall(dir);
    set_key(HKEY_CURRENT_USER, L"Software\\Smolder", L"VSCodeExtension", o.vscode ? L"1" : L"0");

    if (o.vscode) {
        std::wstring code = find_code();
        if (!code.empty()) {
            progress(88, L"Installing the VS Code extension");
            std::wstring vsix = dir + L"\\vscode\\smolder.vsix";
            DWORD r = run_hidden(L"cmd.exe /d /c \"\"" + code + L"\" --install-extension \"" + vsix + L"\" --force\"");
            if (r != 0) return L"VS Code could not install the extension (code " + std::to_wstring(r) + L").";
        }
    }
    progress(100, L"Done");
    return L"";
}

// Remove everything. Returns "" or what went wrong.
static std::wstring uninstall(const std::wstring& dir_in, Progress progress) {
    std::wstring dir = trim_slash(dir_in);
    if (get_key(HKEY_CURRENT_USER, L"Software\\Smolder", L"VSCodeExtension") != L"0") {
        std::wstring code = find_code();
        if (!code.empty()) {
            progress(10, L"Removing the VS Code extension");
            run_hidden(L"cmd.exe /d /c \"\"" + code + L"\" --uninstall-extension " + EXTENSION_ID + L"\"");
        }
    }
    progress(40, L"Removing the .smd file type");
    unregister_smd();
    progress(50, L"Removing Smolder from your PATH");
    set_path(dir, false);
    RegDeleteTreeW(HKEY_CURRENT_USER, UNINSTALL_KEY);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Smolder");

    // Only delete the folder if it is clearly Smolder's.
    progress(70, L"Removing files");
    if (exists(dir + L"\\smolder.exe") || exists(dir + L"\\lib\\raylib.smd")) {
        std::wstring from = dir + L'\0';  // double 0 at the end
        SHFILEOPSTRUCTW op = {};
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_NO_UI;
        if (SHFileOperationW(&op) != 0 || exists(dir))
            return L"Some files in " + dir + L" could not be removed. Close any running Smolder programs and delete the folder.";
    }
    progress(100, L"Done");
    return L"";
}

// ---------------------------------------------------------------
// The wizard window
// ---------------------------------------------------------------

enum Page { WELCOME, OPTIONS, INSTALLING, FINISHED };

enum {
    ID_BACK = 100, ID_NEXT, ID_CANCEL, ID_DIR, ID_BROWSE, ID_PATH, ID_ICON, ID_VSCODE,
    ID_OPEN, WM_PROGRESS = WM_APP + 1, WM_DONE
};

struct Ui {
    HWND win = nullptr;
    HFONT font = nullptr, bold = nullptr, title = nullptr;
    HICON icon = nullptr;
    HBRUSH white = nullptr;
    double scale = 1.0;
    Page page = WELCOME;
    Options opt;
    bool code_found = false;
    std::wstring error;

    // controls
    HWND back, next, cancel;
    HWND text;                                     // welcome / finish text
    HWND dir_label, dir, browse, path, icon_box, vscode, space;  // options
    HWND bar, status;                              // installing
    HWND open_box;                                 // finished
} ui;

static int S(int px) { return (int)(px * ui.scale + 0.5); }

static const int W = 560, H = 420, HEADER = 70, FOOTER = 52;

static HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h,
                 int id, HFONT font) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | style, S(x), S(y), S(w), S(h), ui.win,
                             (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static void show(HWND c, bool on) { ShowWindow(c, on ? SW_SHOW : SW_HIDE); }

static const wchar_t* heading(Page p) {
    switch (p) {
    case WELCOME: return L"Welcome to Smolder Setup";
    case OPTIONS: return L"Where and what to install";
    case INSTALLING: return L"Installing Smolder";
    default: return ui.error.empty() ? L"Smolder is installed" : L"Smolder was not installed";
    }
}

static const wchar_t* subheading(Page p) {
    switch (p) {
    case WELCOME: return L"A small, fast programming language for Windows.";
    case OPTIONS: return L"Choose a folder and what to set up for you.";
    case INSTALLING: return L"Please wait a moment.";
    default: return ui.error.empty() ? L"Everything is ready." : L"Something went wrong.";
    }
}

static void set_page(Page p) {
    ui.page = p;
    bool welcome = p == WELCOME, options = p == OPTIONS, installing = p == INSTALLING,
         finished = p == FINISHED;
    show(ui.text, welcome || finished);
    for (HWND c : {ui.dir_label, ui.dir, ui.browse, ui.path, ui.icon_box, ui.vscode, ui.space})
        show(c, options);
    show(ui.bar, installing);
    show(ui.status, installing);
    show(ui.open_box, finished && ui.error.empty());

    if (welcome) {
        std::wstring t = std::wstring(L"This installs Smolder ") + VERSION +
            L" for your Windows account. You don't need to be an administrator, "
            L"and nothing is downloaded.\n\n"
            L"You get the smolder compiler, the raylib library for games with a "
            L"window, examples, and (if you like) the VS Code extension with Run, "
            L"Build and Profile buttons.\n\nClick Next to continue.";
        SetWindowTextW(ui.text, t.c_str());
    }
    if (finished) {
        std::wstring t = ui.error.empty()
            ? L"Open a new terminal (and restart VS Code if it is open), then try:\n\n"
              L"      smolder run hello.smd\n\n"
              L"The examples are in " + ui.opt.dir + L"\\examples.\n\n"
              L"You can remove Smolder from Settings > Apps, like any other program."
            : ui.error;
        SetWindowTextW(ui.text, t.c_str());
    }

    EnableWindow(ui.back, options);
    show(ui.back, !finished);
    show(ui.next, true);
    // Finish sits where Cancel was.
    SetWindowPos(ui.next, nullptr, S(finished ? W - 108 : W - 206), S(H - FOOTER + 13), 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER);
    EnableWindow(ui.next, !installing);
    EnableWindow(ui.cancel, !installing);
    show(ui.cancel, !finished);
    SetWindowTextW(ui.next, options ? L"Install" : finished ? L"Finish" : L"Next >");
    InvalidateRect(ui.win, nullptr, TRUE);
}

static void on_progress(int percent, const std::wstring& what) {
    PostMessageW(ui.win, WM_PROGRESS, (WPARAM)percent, (LPARAM)new std::wstring(what));
}

static DWORD WINAPI install_thread(void*) {
    std::wstring err = install(ui.opt, on_progress);
    PostMessageW(ui.win, WM_DONE, 0, (LPARAM)new std::wstring(err));
    return 0;
}

static void browse() {
    BROWSEINFOW bi = {};
    bi.hwndOwner = ui.win;
    bi.lpszTitle = L"Choose a folder. Smolder goes in a 'Smolder' folder inside it.";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
    if (!id) return;
    wchar_t buf[MAX_PATH];
    if (SHGetPathFromIDListW(id, buf)) {
        std::wstring d = trim_slash(buf);
        size_t s = d.find_last_of(L'\\');
        if (lstrcmpiW(d.substr(s + 1).c_str(), L"Smolder") != 0) d += L"\\Smolder";
        SetWindowTextW(ui.dir, d.c_str());
    }
    CoTaskMemFree(id);
}

static void next() {
    if (ui.page == WELCOME) {
        set_page(OPTIONS);
    } else if (ui.page == OPTIONS) {
        wchar_t buf[MAX_PATH];
        GetWindowTextW(ui.dir, buf, MAX_PATH);
        ui.opt.dir = trim_slash(buf);
        if (ui.opt.dir.size() < 3 || ui.opt.dir[1] != L':') {
            MessageBoxW(ui.win, L"Please choose a full folder path, like C:\\Smolder.", APP, MB_ICONWARNING);
            return;
        }
        ui.opt.path = IsDlgButtonChecked(ui.win, ID_PATH) == BST_CHECKED;
        ui.opt.icon = IsDlgButtonChecked(ui.win, ID_ICON) == BST_CHECKED;
        ui.opt.vscode = ui.code_found && IsDlgButtonChecked(ui.win, ID_VSCODE) == BST_CHECKED;
        set_page(INSTALLING);
        CloseHandle(CreateThread(nullptr, 0, install_thread, nullptr, 0, nullptr));
    } else if (ui.page == FINISHED) {
        if (ui.error.empty() && IsDlgButtonChecked(ui.win, ID_OPEN) == BST_CHECKED)
            ShellExecuteW(nullptr, L"open", (ui.opt.dir + L"\\examples").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        DestroyWindow(ui.win);
    }
}

static void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    RECT r;
    GetClientRect(w, &r);

    // White header with the heading, a line under it, and the icon.
    RECT head = {0, 0, r.right, S(HEADER)};
    FillRect(dc, &head, ui.white);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, ui.title);
    SetTextColor(dc, RGB(20, 20, 20));
    RECT t1 = {S(20), S(14), r.right - S(80), S(40)};
    DrawTextW(dc, heading(ui.page), -1, &t1, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX);
    SelectObject(dc, ui.font);
    SetTextColor(dc, RGB(90, 90, 90));
    RECT t2 = {S(34), S(42), r.right - S(80), S(64)};
    DrawTextW(dc, subheading(ui.page), -1, &t2, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX);
    DrawIconEx(dc, r.right - S(62), S(11), ui.icon, S(48), S(48), 0, nullptr, DI_NORMAL);

    RECT line = {0, S(HEADER), r.right, S(HEADER) + 2};
    DrawEdge(dc, &line, EDGE_ETCHED, BF_TOP);
    RECT foot = {0, r.bottom - S(FOOTER), r.right, r.bottom - S(FOOTER) + 2};
    DrawEdge(dc, &foot, EDGE_ETCHED, BF_TOP);
    SelectObject(dc, ui.font);
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    RECT brand = {S(14), r.bottom - S(FOOTER) + S(18), S(200), r.bottom};
    DrawTextW(dc, (std::wstring(APP) + L" " + VERSION).c_str(), -1, &brand, DT_SINGLELINE | DT_NOPREFIX);
    EndPaint(w, &ps);
}

static void create_controls() {
    int top = HEADER + 18, left = 34, width = W - 2 * left - 10;
    ui.text = make(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, left, top, width, 220, 0, ui.font);

    ui.dir_label = make(L"STATIC", L"Install Smolder in this folder:", SS_LEFT, left, top, width, 18, 0, ui.font);
    ui.dir = make(L"EDIT", ui.opt.dir.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, left, top + 22,
                  width - 96, 24, ID_DIR, ui.font);
    ui.browse = make(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, left + width - 88, top + 21,
                     88, 26, ID_BROWSE, ui.font);
    ui.path = make(L"BUTTON", L"Add Smolder to my PATH, so 'smolder' works in any terminal",
                   WS_TABSTOP | BS_AUTOCHECKBOX, left, top + 66, width, 22, ID_PATH, ui.font);
    ui.icon_box = make(L"BUTTON", L"Give .smd files the Smolder icon and open them in VS Code",
                       WS_TABSTOP | BS_AUTOCHECKBOX, left, top + 92, width, 22, ID_ICON, ui.font);
    ui.vscode = make(L"BUTTON",
                     ui.code_found ? L"Install the VS Code extension (colors, Run, Build, Profile)"
                                   : L"Install the VS Code extension (VS Code was not found)",
                     WS_TABSTOP | BS_AUTOCHECKBOX, left, top + 118, width, 22, ID_VSCODE, ui.font);
    std::wstring space = L"Space needed: about " + std::to_wstring(payload_bytes() / (1024 * 1024) + 1) +
                         L" MB. No admin rights needed.";
    ui.space = make(L"STATIC", space.c_str(), SS_LEFT, left, top + 162, width, 18, 0, ui.font);
    CheckDlgButton(ui.win, ID_PATH, BST_CHECKED);
    CheckDlgButton(ui.win, ID_ICON, BST_CHECKED);
    CheckDlgButton(ui.win, ID_VSCODE, ui.code_found ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(ui.vscode, ui.code_found);

    ui.bar = make(PROGRESS_CLASSW, L"", 0, left, top + 40, width, 22, 0, ui.font);
    SendMessageW(ui.bar, PBM_SETRANGE32, 0, 100);
    ui.status = make(L"STATIC", L"", SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, left, top + 70, width, 18, 0, ui.font);

    ui.open_box = make(L"BUTTON", L"Open the examples folder", WS_TABSTOP | BS_AUTOCHECKBOX, left,
                       H - FOOTER - 40, width, 22, ID_OPEN, ui.font);

    int by = H - FOOTER + 13;
    ui.back = make(L"BUTTON", L"< Back", WS_TABSTOP | BS_PUSHBUTTON, W - 296, by, 84, 28, ID_BACK, ui.font);
    ui.next = make(L"BUTTON", L"Next >", WS_TABSTOP | BS_DEFPUSHBUTTON, W - 206, by, 84, 28, ID_NEXT, ui.font);
    ui.cancel = make(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, W - 108, by, 84, 28, ID_CANCEL, ui.font);
}

static LRESULT CALLBACK wnd_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        ui.win = w;
        create_controls();
        return 0;
    case WM_PAINT:
        paint(w);
        return 0;
    case WM_CTLCOLORSTATIC: {
        // Static text on the normal background.
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_NEXT: next(); break;
        case ID_BACK: set_page(WELCOME); break;
        case ID_BROWSE: browse(); break;
        case ID_CANCEL: SendMessageW(w, WM_CLOSE, 0, 0); break;
        }
        return 0;
    case WM_PROGRESS: {
        std::wstring* what = (std::wstring*)lp;
        SendMessageW(ui.bar, PBM_SETPOS, wp, 0);
        SetWindowTextW(ui.status, what->c_str());
        delete what;
        return 0;
    }
    case WM_DONE: {
        std::wstring* err = (std::wstring*)lp;
        ui.error = *err;
        delete err;
        set_page(FINISHED);
        return 0;
    }
    case WM_CLOSE:
        if (ui.page == INSTALLING) return 0;  // let it finish
        if (ui.page != FINISHED &&
            MessageBoxW(w, L"Stop installing Smolder?", APP, MB_YESNO | MB_ICONQUESTION) != IDYES)
            return 0;
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static int run_wizard(int start_page) {
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HDC screen = GetDC(nullptr);
    ui.scale = GetDeviceCaps(screen, LOGPIXELSY) / 96.0;
    ReleaseDC(nullptr, screen);

    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    ui.font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW lf = ncm.lfMessageFont;
    lf.lfWeight = FW_BOLD;
    ui.bold = CreateFontIndirectW(&lf);
    lf.lfHeight = (LONG)(lf.lfHeight * 1.35);
    ui.title = CreateFontIndirectW(&lf);
    ui.white = CreateSolidBrush(RGB(255, 255, 255));
    ui.icon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                256, 256, LR_DEFAULTCOLOR);
    ui.opt.dir = default_dir();
    ui.code_found = !find_code().empty();

    WNDCLASSW wc = {};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = ui.icon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"SmolderSetup";
    RegisterClassW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = {0, 0, S(W), S(H)};
    AdjustWindowRect(&r, style, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    HWND w = CreateWindowW(L"SmolderSetup", L"Smolder Setup", style,
                           (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2,
                           ww, wh, nullptr, nullptr, wc.hInstance, nullptr);
    set_page((Page)start_page);
    ShowWindow(w, SW_SHOW);
    UpdateWindow(w);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        if (!IsDialogMessageW(w, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return ui.error.empty() ? 0 : 1;
}

// ---------------------------------------------------------------
// Entry
// ---------------------------------------------------------------

static void quiet_progress(int, const std::wstring&) {}

// Run uninstall.exe from a temporary copy, so the install folder (with
// uninstall.exe in it) can be deleted.
static bool relaunch_from_temp(const std::wstring& args) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring copy = std::wstring(tmp) + L"smolder_uninstall_" + std::to_wstring(GetCurrentProcessId()) + L".exe";
    if (!CopyFileW(self_path().c_str(), copy.c_str(), FALSE)) return false;
    std::wstring cmd = L"\"" + copy + L"\" " + args + L" /fromtemp";
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static int run_uninstall(bool quiet, bool from_temp, const std::wstring& args) {
    std::wstring dir = get_key(HKEY_CURRENT_USER, UNINSTALL_KEY, L"InstallLocation");
    if (dir.empty()) dir = default_dir();

    // Running from inside the folder: start a copy elsewhere and stop.
    if (!from_temp && lstrcmpiW(parent_dir(self_path()).c_str(), trim_slash(dir).c_str()) == 0)
        return relaunch_from_temp(args) ? 0 : 1;
    if (from_temp) Sleep(800);  // let the first one finish exiting

    if (!quiet && MessageBoxW(nullptr, (L"Remove Smolder from this computer?\n\n" + dir +
                                        L"\n\nYour own .smd files are not touched.").c_str(),
                              L"Smolder Setup", MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 1;
    std::wstring err = uninstall(dir, quiet_progress);
    if (!quiet) {
        MessageBoxW(nullptr, err.empty() ? L"Smolder was removed." : err.c_str(), L"Smolder Setup",
                    err.empty() ? MB_ICONINFORMATION : MB_ICONWARNING);
    }
    if (from_temp) {
        // Delete this temporary copy a moment after it exits.
        std::wstring cmd = L"cmd.exe /d /c ping -n 3 127.0.0.1 >nul & del \"" + self_path() + L"\"";
        STARTUPINFOW si = {};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return err.empty() ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool quiet = false, remove = false, from_temp = false;
    int page = WELCOME;
    std::wstring dir_arg;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"/S" || a == L"/s") quiet = true;
        else if (a == L"/uninstall") remove = true;
        else if (a == L"/fromtemp") from_temp = true;
        else if (a.rfind(L"/D=", 0) == 0) dir_arg = a.substr(3);
        else if (a.rfind(L"/page:", 0) == 0) page = _wtoi(a.c_str() + 6);  // for screenshots
    }

    if (remove) {
        std::wstring args = quiet ? L"/uninstall /S" : L"/uninstall";
        return run_uninstall(quiet, from_temp, args);
    }

    if (!load_payload()) {
        MessageBoxW(nullptr, L"This setup program is damaged (its files are missing). Please download it again.",
                    L"Smolder Setup", MB_ICONERROR);
        return 2;
    }
    if (quiet) {
        Options o;
        o.dir = dir_arg.empty() ? default_dir() : dir_arg;
        o.vscode = !find_code().empty();
        return install(o, quiet_progress).empty() ? 0 : 1;
    }
    if (!dir_arg.empty()) ui.opt.dir = dir_arg;
    return run_wizard(page);
}
