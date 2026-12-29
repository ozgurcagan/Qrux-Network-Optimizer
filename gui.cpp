#include "gui.h"

#include "core.h"

#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <map>
#include <thread>

std::wstring Wide(const std::string& utf8) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), &wide[0], length);
    return wide;
}

namespace {

std::wstring W(const char* turkish, const char* english) { return Wide(T(turkish, english)); }

// ---------------- OLCULER (96 dpi) ----------------

const int WIDTH = 640, HEIGHT = 672, MARGIN = 32, ROW = 54;
const int NETWORK_TOP = 118, SYSTEM_TOP = 318, PING_TOP = 548, FOOTER_TOP = 604;
const int TOGGLE_WIDTH = 42, TOGGLE_HEIGHT = 24;

enum ControlId { ID_TOGGLE = 100, ID_APPLY = 200, ID_RESTORE, ID_PING, ID_LANGUAGE, ID_DEFAULTS, ID_ELEVATE };
enum Message { WM_ITEM_DONE = WM_APP + 1, WM_WORK_DONE, WM_PING_STEP, WM_PING_DONE };

struct Palette {
    COLORREF background, ink, muted, line, accent, onAccent, track, warning, danger, pressed;
};
const Palette LIGHT = {RGB(247, 246, 242), RGB(29, 37, 41),    RGB(98, 108, 112), RGB(224, 222, 214), RGB(23, 69, 79),
                       RGB(255, 255, 255), RGB(178, 184, 184), RGB(150, 92, 12),  RGB(172, 52, 36),   RGB(234, 232, 225)};
const Palette DARK = {RGB(27, 31, 33),  RGB(235, 233, 227), RGB(158, 167, 169), RGB(51, 58, 61),    RGB(112, 184, 196),
                      RGB(16, 32, 36),  RGB(94, 103, 106),  RGB(232, 172, 84),  RGB(240, 132, 114), RGB(42, 48, 51)};

struct Row {
    Item item;
    ItemState state;
    bool wanted = false;
    bool hasNote = false;
    Result note;  // son islemin sonucu, aciklamanin yerinde gosterilir
    HWND toggle = nullptr;
};

HWND g_window;
std::vector<Row> g_rows;
std::map<int, HWND> g_buttons;
std::map<int, HFONT> g_fonts;
Palette g_colors = LIGHT;
double g_scale = 1;
bool g_admin = false, g_busy = false, g_closeWhenDone = false;
std::wstring g_status, g_ping;
bool g_statusIsError = false;

int S(double value) { return static_cast<int>(value * g_scale + 0.5); }

RECT Box(int left, int top, int right, int bottom) { return {S(left), S(top), S(right), S(bottom)}; }

enum FontId { FONT_TITLE, FONT_HEAD, FONT_BODY, FONT_SMALL, FONT_LINK, FONT_BUTTON };

void CreateFonts() {
    for (auto& f : g_fonts) DeleteObject(f.second);
    const auto make = [](double size, int weight, bool underline = false) {
        return CreateFontW(-S(size), 0, 0, 0, weight, 0, underline, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    };
    g_fonts[FONT_TITLE] = make(22, FW_SEMIBOLD);
    g_fonts[FONT_HEAD] = make(13, FW_SEMIBOLD);
    g_fonts[FONT_BODY] = make(15, FW_NORMAL);
    g_fonts[FONT_SMALL] = make(12.5, FW_NORMAL);
    g_fonts[FONT_LINK] = make(12.5, FW_NORMAL, true);
    g_fonts[FONT_BUTTON] = make(14, FW_SEMIBOLD);
}

void ReadTheme() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    g_colors = light ? LIGHT : DARK;
    // Baslik cubugu da ayni temada olsun (Windows 10 2004 ve sonrasi).
    if (HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        const auto set = reinterpret_cast<SetAttribute>(
            reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
        const BOOL dark = !light;
        if (set) set(g_window, 20, &dark, sizeof(dark));
        FreeLibrary(dwm);
    }
}

// ---------------- CIZIM ----------------

void Text(HDC dc, const std::wstring& text, FontId font, COLORREF color, RECT box, UINT format = DT_LEFT) {
    SelectObject(dc, g_fonts[font]);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), -1, &box, format | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

int TextWidth(const std::wstring& text, FontId font) {
    HDC dc = GetDC(g_window);
    const HGDIOBJ old = SelectObject(dc, g_fonts[font]);
    SIZE size = {};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(g_window, dc);
    return size.cx;
}

void Fill(HDC dc, const RECT& box, COLORREF color) {
    SetBkColor(dc, color);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &box, nullptr, 0, nullptr);
}

Gdiplus::Color Paint(COLORREF c) { return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); }

void RoundPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    path.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    path.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    path.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    path.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    path.CloseFigure();
}

void DrawToggle(const DRAWITEMSTRUCT& d, const Row& row) {
    const float w = static_cast<float>(d.rcItem.right), h = static_cast<float>(d.rcItem.bottom);
    const float pad = static_cast<float>(S(2));
    const bool off = (d.itemState & ODS_DISABLED) != 0;
    Gdiplus::Graphics g(d.hDC);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    COLORREF track = row.wanted ? g_colors.accent : g_colors.track;
    if (off) track = row.wanted ? g_colors.track : g_colors.line;
    Gdiplus::GraphicsPath path;
    RoundPath(path, pad, pad, w - 2 * pad, h - 2 * pad, (h - 2 * pad) / 2);
    Gdiplus::SolidBrush brush(Paint(track));
    g.FillPath(&brush, &path);
    const float knob = h - 2 * pad - static_cast<float>(S(6));
    const float x = row.wanted ? w - pad - S(3) - knob : pad + S(3);
    Gdiplus::SolidBrush white(Paint(row.wanted ? g_colors.onAccent : g_colors.background));
    g.FillEllipse(&white, x, (h - knob) / 2, knob, knob);
    if ((d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT)) {
        Gdiplus::GraphicsPath ring;
        RoundPath(ring, 0.5f, 0.5f, w - 1, h - 1, (h - 1) / 2);
        Gdiplus::Pen pen(Paint(g_colors.ink), static_cast<float>(S(1)));
        g.DrawPath(&pen, &ring);
    }
}

void DrawButton(const DRAWITEMSTRUCT& d) {
    wchar_t text[128];
    GetWindowTextW(d.hwndItem, text, 128);
    const bool off = (d.itemState & ODS_DISABLED) != 0, down = (d.itemState & ODS_SELECTED) != 0;
    const bool link = d.CtlID == ID_LANGUAGE || d.CtlID == ID_DEFAULTS;
    const bool primary = d.CtlID == ID_APPLY || d.CtlID == ID_ELEVATE;
    const float w = static_cast<float>(d.rcItem.right), h = static_cast<float>(d.rcItem.bottom);
    Gdiplus::Graphics g(d.hDC);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    COLORREF ink = off ? g_colors.track : g_colors.ink;
    if (!link) {
        Gdiplus::GraphicsPath path;
        RoundPath(path, 0.5f, 0.5f, w - 1.5f, h - 1.5f, static_cast<float>(S(5)));
        if (primary && !off) {
            Gdiplus::SolidBrush brush(Paint(g_colors.accent));
            g.FillPath(&brush, &path);
            ink = g_colors.onAccent;
        } else {
            if (down) {
                Gdiplus::SolidBrush brush(Paint(g_colors.pressed));
                g.FillPath(&brush, &path);
            }
            Gdiplus::Pen pen(Paint(off ? g_colors.line : g_colors.track), static_cast<float>(std::max(1, S(1))));
            g.DrawPath(&pen, &path);
        }
    } else {
        ink = off ? g_colors.track : g_colors.muted;
    }
    RECT box = d.rcItem;
    if (down) OffsetRect(&box, 0, 1);
    Text(d.hDC, text, link ? FONT_LINK : FONT_BUTTON, ink, box, link ? DT_RIGHT : DT_CENTER);
    if ((d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT)) {
        Gdiplus::GraphicsPath ring;
        const float in = static_cast<float>(link ? 0 : S(3));
        RoundPath(ring, in + 0.5f, in + 0.5f, w - 2 * in - 1.5f, h - 2 * in - 1.5f, static_cast<float>(S(3)));
        Gdiplus::Pen pen(Paint(primary && !off ? g_colors.onAccent : g_colors.ink), 1.0f);
        g.DrawPath(&pen, &ring);
    }
}

int RowTop(size_t index) {
    return index < 3 ? NETWORK_TOP + static_cast<int>(index) * ROW : SYSTEM_TOP + static_cast<int>(index - 3) * ROW;
}

void PaintWindow(HDC dc) {
    Fill(dc, Box(0, 0, WIDTH + 1, HEIGHT + 1), g_colors.background);
    Text(dc, L"Network Optimizer", FONT_TITLE, g_colors.ink, Box(MARGIN, 22, 460, 52));
    Text(dc, g_status, FONT_SMALL, g_statusIsError ? g_colors.danger : g_colors.muted, Box(MARGIN, 52, WIDTH - MARGIN, 72));
    Text(dc, W("Ağ", "Network"), FONT_HEAD, g_colors.accent, Box(MARGIN, NETWORK_TOP - 28, 300, NETWORK_TOP - 6));
    Text(dc, W("Sistem", "System"), FONT_HEAD, g_colors.accent, Box(MARGIN, SYSTEM_TOP - 28, 300, SYSTEM_TOP - 6));

    const int right = WIDTH - MARGIN, valueRight = right - TOGGLE_WIDTH - 16;
    for (size_t i = 0; i < g_rows.size(); ++i) {
        const Row& row = g_rows[i];
        const int top = RowTop(i);
        Fill(dc, {S(MARGIN), S(top), S(right), S(top) + std::max(1, S(1))}, g_colors.line);
        const std::wstring value = Wide(row.state.value);
        const int valueWidth = std::min(TextWidth(value, FONT_SMALL) + S(2), S(230));
        RECT valueBox = Box(0, top + 8, valueRight, top + 28);
        valueBox.left = valueBox.right - valueWidth;
        RECT titleBox = Box(MARGIN, top + 7, valueRight, top + 28);
        titleBox.right = valueBox.left - S(12);
        Text(dc, Wide(ItemTitle(row.item)), FONT_BODY, row.state.available ? g_colors.ink : g_colors.muted, titleBox);
        Text(dc, value, FONT_SMALL, row.state.applied ? g_colors.accent : g_colors.muted, valueBox, DT_RIGHT);

        std::wstring detail = Wide(ItemDescription(row.item));
        COLORREF color = g_colors.muted;
        if (row.hasNote) {
            detail = Wide(row.note.text);
            color = row.note.outcome == Outcome::Failed ? g_colors.danger
                    : row.note.outcome == Outcome::Done ? g_colors.accent
                                                        : g_colors.warning;
        }
        Text(dc, detail, FONT_SMALL, color, Box(MARGIN, top + 28, valueRight, top + 47));
    }
    Fill(dc, {S(MARGIN), S(PING_TOP - 14), S(right), S(PING_TOP - 14) + std::max(1, S(1))}, g_colors.line);
    Text(dc, g_ping, FONT_SMALL, g_colors.muted, Box(MARGIN + 132, PING_TOP, right, PING_TOP + 32));
}

// ---------------- DURUM ----------------

size_t PendingCount() {
    return static_cast<size_t>(
        std::count_if(g_rows.begin(), g_rows.end(), [](const Row& r) { return r.wanted != r.state.applied; }));
}

void PlaceButton(int id, int left, int top, int width, int height) {
    SetWindowPos(g_buttons[id], nullptr, S(left), S(top), S(width), S(height), SWP_NOZORDER | SWP_NOACTIVATE);
}

void SetTextIfChanged(HWND window, const std::wstring& text) {
    wchar_t now[256];
    GetWindowTextW(window, now, 256);
    if (text != now) SetWindowTextW(window, text.c_str());
}

void UpdateControls() {
    const size_t pending = PendingCount(), backups = BackupCount();
    for (Row& row : g_rows) {
        // Yedegi olmayan ve zaten istenen degerde duran bir ayarin donecegi bir yer yok.
        const bool locked = !row.state.available || (row.state.applied && !row.state.hasBackup);
        EnableWindow(row.toggle, g_admin && !g_busy && !locked);
        // Ekran okuyucular dugmenin adini ve durumunu buradan okur.
        SetTextIfChanged(row.toggle, Wide(ItemTitle(row.item)) + (row.wanted ? W(", açık", ", on") : W(", kapalı", ", off")));
        InvalidateRect(row.toggle, nullptr, FALSE);
    }
    std::wstring apply = W("Uygula", "Apply");
    if (pending == 1) apply = W("1 değişikliği uygula", "Apply 1 change");
    if (pending > 1) apply = std::to_wstring(pending) + W(" değişikliği uygula", " changes");
    if (pending > 1 && !g_turkish) apply = L"Apply " + apply;
    SetTextIfChanged(g_buttons[ID_APPLY], apply);
    SetTextIfChanged(g_buttons[ID_RESTORE], W("Eski hâline döndür", "Restore old settings"));
    SetTextIfChanged(g_buttons[ID_PING], W("Ping testi", "Ping test"));
    SetTextIfChanged(g_buttons[ID_LANGUAGE], g_turkish ? L"English" : L"Türkçe");
    SetTextIfChanged(g_buttons[ID_DEFAULTS], W("Windows varsayılanları", "Windows defaults"));
    SetTextIfChanged(g_buttons[ID_ELEVATE], W("Yönetici olarak aç", "Open as administrator"));
    EnableWindow(g_buttons[ID_APPLY], g_admin && !g_busy && pending > 0);
    EnableWindow(g_buttons[ID_RESTORE], g_admin && !g_busy && backups > 0);
    EnableWindow(g_buttons[ID_DEFAULTS], g_admin && !g_busy);
    EnableWindow(g_buttons[ID_PING], !g_busy);
    EnableWindow(g_buttons[ID_LANGUAGE], !g_busy);
    ShowWindow(g_buttons[ID_APPLY], g_admin ? SW_SHOW : SW_HIDE);
    ShowWindow(g_buttons[ID_RESTORE], g_admin ? SW_SHOW : SW_HIDE);
    ShowWindow(g_buttons[ID_ELEVATE], g_admin ? SW_HIDE : SW_SHOW);
    for (auto& b : g_buttons) InvalidateRect(b.second, nullptr, FALSE);
    InvalidateRect(g_window, nullptr, FALSE);
}

void SetIdleStatus() {
    g_statusIsError = false;
    const size_t backups =
        static_cast<size_t>(std::count_if(g_rows.begin(), g_rows.end(), [](const Row& r) { return r.state.hasBackup; }));
    if (!g_admin)
        g_status = W("Yalnızca bakabilirsin. Değiştirmek için yönetici izni gerekiyor.",
                     "View only. Changing settings needs administrator rights.");
    else if (backups == 0)
        g_status = W("Bir ayar değişmeden önce eski değeri kaydedilir.", "The old value is saved before a setting changes.");
    else
        g_status = std::to_wstring(backups) + W(" ayar değiştirildi, eski değerleri kayıtlı.",
                                                backups == 1 ? " setting changed, the old value is saved."
                                                             : " settings changed, the old values are saved.");
}

void Refresh() {
    for (Row& row : g_rows) {
        row.state = ReadItem(row.item);
        row.wanted = row.state.applied;
    }
}

void ClearNotes() {
    for (Row& row : g_rows) row.hasNote = false;
}

// ---------------- ISLEMLER ----------------

struct Job {
    size_t row;
    Result (*action)(Item);
};

// Servis kapatmak saniyeler surebilir, pencere donmasin diye is ayri kolda yapilir.
void Start(const std::vector<Job>& jobs) {
    if (jobs.empty() || g_busy) return;
    g_busy = true;
    g_statusIsError = false;
    g_status = W("Çalışıyor…", "Working…");
    ClearNotes();
    UpdateControls();
    std::thread([jobs] {
        int failures = 0;
        for (const Job& job : jobs) {
            auto* result = new Result(job.action(g_rows[job.row].item));
            if (result->outcome == Outcome::Failed) ++failures;
            PostMessageW(g_window, WM_ITEM_DONE, job.row, reinterpret_cast<LPARAM>(result));
        }
        PostMessageW(g_window, WM_WORK_DONE, static_cast<WPARAM>(failures), 0);
    }).detach();
}

void ApplyPending() {
    std::vector<Job> jobs;
    for (size_t i = 0; i < g_rows.size(); ++i)
        if (g_rows[i].wanted != g_rows[i].state.applied) jobs.push_back({i, g_rows[i].wanted ? ApplyItem : RestoreItem});
    Start(jobs);
}

void RestoreAll() {
    std::vector<Job> jobs;
    for (size_t i = 0; i < g_rows.size(); ++i)
        if (g_rows[i].state.hasBackup) jobs.push_back({i, RestoreItem});
    Start(jobs);
}

void ResetAll() {
    const std::wstring question =
        W("Yedi ayarın hepsi Windows'un kendi değerlerine döner. Elle girdiğin DNS adresleri de silinir.\n\n"
          "Bunu yalnızca 1.x sürümünü kullandıysan ya da yedeğin yoksa seç. Devam edilsin mi?",
          "All seven settings go back to Windows' own values. DNS servers you entered by hand are cleared too.\n\n"
          "Choose this only if you used version 1.x or have no backup. Continue?");
    if (MessageBoxW(g_window, question.c_str(), W("Windows varsayılanları", "Windows defaults").c_str(),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    std::vector<Job> jobs;
    for (size_t i = 0; i < g_rows.size(); ++i) jobs.push_back({i, ResetItem});
    Start(jobs);
}

void StartPing() {
    if (g_busy) return;
    g_busy = true;
    g_ping = L"1.1.1.1";
    UpdateControls();
    std::thread([] {
        auto* result = new PingResult(Ping(5, [](int step) { PostMessageW(g_window, WM_PING_STEP, step, 0); }));
        PostMessageW(g_window, WM_PING_DONE, 0, reinterpret_cast<LPARAM>(result));
    }).detach();
}

void Finish() {
    g_busy = false;
    UpdateControls();
    if (g_closeWhenDone) DestroyWindow(g_window);
}

bool RestartAsAdmin() {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(g_window, L"runas", path, nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

void Toggle(size_t index) {
    Row& row = g_rows[index];
    if (!IsWindowEnabled(row.toggle)) return;
    row.wanted = !row.wanted;
    ClearNotes();
    SetIdleStatus();
    UpdateControls();
}

void Layout() {
    CreateFonts();
    for (size_t i = 0; i < g_rows.size(); ++i)
        SetWindowPos(g_rows[i].toggle, nullptr, S(WIDTH - MARGIN - TOGGLE_WIDTH), S(RowTop(i) + (ROW - TOGGLE_HEIGHT) / 2),
                     S(TOGGLE_WIDTH), S(TOGGLE_HEIGHT), SWP_NOZORDER | SWP_NOACTIVATE);
    PlaceButton(ID_LANGUAGE, WIDTH - MARGIN - 70, 28, 70, 22);
    PlaceButton(ID_PING, MARGIN, PING_TOP, 116, 32);
    PlaceButton(ID_APPLY, MARGIN, FOOTER_TOP, 196, 38);
    PlaceButton(ID_ELEVATE, MARGIN, FOOTER_TOP, 196, 38);
    PlaceButton(ID_RESTORE, MARGIN + 208, FOOTER_TOP, 180, 38);
    PlaceButton(ID_DEFAULTS, WIDTH - MARGIN - 160, FOOTER_TOP + 8, 160, 22);
}

// Kucuk ekranlarda pencere gorev cubugunun altina tasmasin.
void ResizeFor(UINT dpi, const RECT* suggested) {
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(MonitorFromWindow(g_window, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT work = monitor.rcWork;
    RECT frame = {0, 0, 0, 0};
    AdjustWindowRect(&frame, static_cast<DWORD>(GetWindowLongW(g_window, GWL_STYLE)), FALSE);
    const int extraW = frame.right - frame.left, extraH = frame.bottom - frame.top;
    g_scale = std::min(dpi / 96.0, static_cast<double>(work.bottom - work.top - extraH) / HEIGHT);
    const int w = S(WIDTH) + extraW, h = S(HEIGHT) + extraH;
    const int x = suggested ? suggested->left : work.left + (work.right - work.left - w) / 2;
    const int y = suggested ? suggested->top : work.top + (work.bottom - work.top - h) / 2;
    Layout();
    SetWindowPos(g_window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g_window, nullptr, TRUE);
}

HWND MakeButton(int id, HINSTANCE instance) {
    return CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 10, 10, g_window,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
}

void OnCommand(int id) {
    if (id >= ID_TOGGLE && id < ID_TOGGLE + static_cast<int>(g_rows.size())) Toggle(static_cast<size_t>(id - ID_TOGGLE));
    else if (id == ID_APPLY) ApplyPending();
    else if (id == ID_RESTORE) RestoreAll();
    else if (id == ID_DEFAULTS) ResetAll();
    else if (id == ID_PING) StartPing();
    else if (id == ID_ELEVATE) {
        if (RestartAsAdmin()) DestroyWindow(g_window);
    } else if (id == ID_LANGUAGE) {
        g_turkish = !g_turkish;
        g_ping.clear();
        ClearNotes();
        for (Row& row : g_rows) row.state = ReadItem(row.item);
        SetIdleStatus();
        UpdateControls();
    }
}

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(window, &paint);
            RECT client;
            GetClientRect(window, &client);
            HDC memory = CreateCompatibleDC(dc);
            HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
            const HGDIOBJ old = SelectObject(memory, bitmap);
            Fill(memory, client, g_colors.background);
            PaintWindow(memory);
            BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteObject(bitmap);
            DeleteDC(memory);
            EndPaint(window, &paint);
            return 0;
        }
        case WM_DRAWITEM: {
            auto item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            HDC target = item.hDC;
            HDC memory = CreateCompatibleDC(target);
            HBITMAP bitmap = CreateCompatibleBitmap(target, item.rcItem.right, item.rcItem.bottom);
            const HGDIOBJ old = SelectObject(memory, bitmap);
            Fill(memory, item.rcItem, g_colors.background);
            item.hDC = memory;
            if (item.CtlID >= ID_TOGGLE && item.CtlID < ID_TOGGLE + g_rows.size()) DrawToggle(item, g_rows[item.CtlID - ID_TOGGLE]);
            else DrawButton(item);
            BitBlt(target, 0, 0, item.rcItem.right, item.rcItem.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteObject(bitmap);
            DeleteDC(memory);
            return TRUE;
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) OnCommand(LOWORD(wParam));
            return 0;
        case WM_LBUTTONDOWN: {  // satirin tamami tiklanabilir
            const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            for (size_t i = 0; i < g_rows.size(); ++i)
                if (x >= S(MARGIN) && x < S(WIDTH - MARGIN) && y >= S(RowTop(i)) && y < S(RowTop(i) + ROW)) Toggle(i);
            return 0;
        }
        case WM_ITEM_DONE: {
            auto* result = reinterpret_cast<Result*>(lParam);
            g_rows[wParam].note = *result;
            g_rows[wParam].hasNote = true;
            delete result;
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        case WM_WORK_DONE:
            Refresh();
            SetIdleStatus();
            if (wParam > 0) {
                g_statusIsError = true;
                g_status = std::to_wstring(wParam) + W(" ayarda hata oldu, kırmızı satırlara bak.",
                                                       wParam == 1 ? " setting failed, see the red line."
                                                                   : " settings failed, see the red lines.");
            }
            Finish();
            return 0;
        case WM_PING_STEP:
            g_ping = L"1.1.1.1: " + std::to_wstring(wParam) + L"/5";
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_PING_DONE: {
            auto* result = reinterpret_cast<PingResult*>(lParam);
            g_ping = L"1.1.1.1: " + Wide(PingText(*result));
            delete result;
            Finish();
            return 0;
        }
        case WM_DPICHANGED:
            ResizeFor(HIWORD(wParam), reinterpret_cast<const RECT*>(lParam));
            return 0;
        case WM_SETTINGCHANGE:
            ReadTheme();
            InvalidateRect(window, nullptr, FALSE);
            for (Row& row : g_rows) InvalidateRect(row.toggle, nullptr, FALSE);
            for (auto& b : g_buttons) InvalidateRect(b.second, nullptr, FALSE);
            return 0;
        case WM_CLOSE:
            if (g_busy) {  // yarida kesilen bir ayar kalmasin
                g_closeWhenDone = true;
                return 0;
            }
            DestroyWindow(window);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

UINT WindowDpi(HWND window) {
    using GetDpi = UINT(WINAPI*)(HWND);
    const auto get = reinterpret_cast<GetDpi>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    if (get) return get(window);
    HDC dc = GetDC(window);
    const UINT dpi = static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSY));
    ReleaseDC(window, dc);
    return dpi;
}

}  // namespace

int RunWindow(HINSTANCE instance, int show) {
    g_admin = IsRunAsAdmin();
    if (!g_admin && RestartAsAdmin()) return 0;  // izin verilmezse yalniz goruntuleme acilir

    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);

    WNDCLASSEXW type = {};
    type.cbSize = sizeof(type);
    type.lpfnWndProc = Procedure;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    type.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                               GetSystemMetrics(SM_CYICON), 0));
    type.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                                 GetSystemMetrics(SM_CYSMICON), 0));
    type.lpszClassName = L"QruxNetworkOptimizer";
    RegisterClassExW(&type);
    g_window = CreateWindowExW(0, type.lpszClassName, L"Qrux Network Optimizer",
                               WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT,
                               CW_USEDEFAULT, WIDTH, HEIGHT, nullptr, nullptr, instance, nullptr);
    if (!g_window) return 1;

    g_buttons[ID_LANGUAGE] = MakeButton(ID_LANGUAGE, instance);
    int id = ID_TOGGLE;
    for (Item item : AllItems()) {
        Row row;
        row.item = item;
        row.toggle = MakeButton(id++, instance);
        g_rows.push_back(row);
    }
    for (int button : {ID_PING, ID_APPLY, ID_RESTORE, ID_ELEVATE, ID_DEFAULTS}) g_buttons[button] = MakeButton(button, instance);

    ReadTheme();
    Refresh();
    SetIdleStatus();
    ResizeFor(WindowDpi(g_window), nullptr);
    UpdateControls();
    ShowWindow(g_window, show);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(g_window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    Gdiplus::GdiplusShutdown(token);
    return 0;
}
