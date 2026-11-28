#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#include "tool.h"

#define ID_INSTALL 100
#define ID_RESTORE 101
#define MESSAGE_FINISHED (WM_APP + 1)
#define CLIENT_WIDTH 644
#define CLIENT_HEIGHT 252

enum Job { NO_JOB, CHECK_PATCH, INSTALL_PATCH, RESTORE_PATCH };

static const wchar_t app_title[] = L"SkyDrift 汉化工具";
static HWND app, install_button, restore_button;
static HFONT title_font, section_font, body_font, button_font;
static UINT dpi = 96;
static int patch_state = TRANSLATION_UNKNOWN;
static enum Job current_job;
static BOOL game_running;
static const wchar_t *feedback;

static const COLORREF paper = RGB(241, 245, 250);
static const COLORREF ink = RGB(20, 35, 53);
static const COLORREF muted = RGB(79, 97, 115);
static const COLORREF line = RGB(215, 224, 234);
static const COLORREF blue = RGB(24, 85, 185);
static const COLORREF white = RGB(255, 255, 255);

static int px(int size)
{
    return MulDiv(size, dpi, 96);
}

static RECT box(int x, int y, int width, int height)
{
    RECT r = { px(x), px(y), px(x + width), px(y + height) };
    return r;
}

static HFONT make_font(int size, int weight, const wchar_t *face)
{
    return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

static void update_fonts(void)
{
    HFONT previous[] = { title_font, section_font, body_font, button_font };
    title_font = make_font(33, 700, L"Segoe UI");
    section_font = make_font(20, 650, L"Microsoft YaHei UI");
    body_font = make_font(14, 400, L"Microsoft YaHei UI");
    button_font = make_font(14, 650, L"Microsoft YaHei UI");
    for (unsigned i = 0; i < sizeof(previous) / sizeof(previous[0]); i++) if (previous[i]) DeleteObject(previous[i]);
}

static void layout(void)
{
    const struct { HWND window; int x, y, width, height; } placement[] = {
        { install_button, 344, 151, 116, 41 },
        { restore_button, 472, 151, 124, 41 }
    };
    for (unsigned i = 0; i < sizeof(placement) / sizeof(placement[0]); i++) {
        RECT r = box(placement[i].x, placement[i].y, placement[i].width, placement[i].height);
        SetWindowPos(placement[i].window, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static void fill(HDC dc, RECT r, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

static void round_box(HDC dc, RECT r, COLORREF color, COLORREF border, int radius)
{
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_brush = SelectObject(dc, brush), old_pen = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, px(radius), px(radius));
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

static void label(HDC dc, const wchar_t *text, HFONT font, COLORREF color, RECT r, UINT flags)
{
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | flags);
    SelectObject(dc, old);
}

static const wchar_t *state_text(void)
{
    if (current_job == CHECK_PATCH) return L"正在检查安装状态…";
    if (current_job == INSTALL_PATCH) return L"正在应用汉化…";
    if (current_job == RESTORE_PATCH) return L"正在还原原版…";
    if (patch_state == TRANSLATION_INSTALLED) return L"已安装";
    if (patch_state == TRANSLATION_ORIGINAL) return L"未安装";
    return L"无法识别游戏资源";
}

static void paint_form(void)
{
    PAINTSTRUCT paint;
    HDC window_dc = BeginPaint(app, &paint);
    RECT client;
    GetClientRect(app, &client);
    HDC buffer = CreateCompatibleDC(window_dc);
    HBITMAP bitmap = buffer ? CreateCompatibleBitmap(window_dc, client.right, client.bottom) : NULL;
    HDC dc = bitmap ? buffer : window_dc;
    HGDIOBJ old = bitmap ? SelectObject(dc, bitmap) : NULL;

    fill(dc, client, paper);
    fill(dc, box(0, 0, CLIENT_WIDTH, 96), RGB(18, 35, 57));
    fill(dc, box(0, 93, CLIENT_WIDTH, 3), RGB(71, 131, 226));
    label(dc, L"SkyDrift", title_font, white, box(26, 13, 591, 44), DT_LEFT);
    label(dc, L"简体中文补丁", body_font, RGB(184, 202, 226), box(28, 60, 588, 20), DT_LEFT);

    round_box(dc, box(24, 113, 596, 103), white, line, 15);
    label(dc, L"安装状态", section_font, ink, box(47, 134, 267, 31), DT_LEFT);
    COLORREF status_color = patch_state == TRANSLATION_INSTALLED ? RGB(22, 112, 76) : muted;
    label(dc, state_text(), body_font, status_color, box(48, 171, 277, 22), DT_LEFT);

    const wchar_t *status = feedback;
    if (game_running && current_job == NO_JOB) status = L"请先退出正在运行的 SkyDrift。";
    if (status) label(dc, status, body_font, muted, box(26, 220, 588, 24), DT_LEFT | DT_END_ELLIPSIS);

    if (bitmap) {
        BitBlt(window_dc, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, old);
        DeleteObject(bitmap);
    }
    if (buffer) DeleteDC(buffer);
    EndPaint(app, &paint);
}

static BOOL draw_button(const DRAWITEMSTRUCT *item)
{
    if (item->CtlType != ODT_BUTTON) return FALSE;
    wchar_t text[80];
    GetWindowTextW(item->hwndItem, text, 80);
    BOOL secondary = item->CtlID == ID_RESTORE;
    BOOL disabled = (item->itemState & ODS_DISABLED) != 0;
    BOOL pressed = (item->itemState & ODS_SELECTED) != 0;
    COLORREF background = disabled ? RGB(234, 239, 245) : secondary ? (pressed ? RGB(222, 234, 253) : RGB(245, 249, 255)) : (pressed ? RGB(14, 62, 144) : blue);
    COLORREF border = secondary && !disabled ? RGB(184, 207, 241) : background;
    COLORREF foreground = disabled ? RGB(102, 119, 138) : secondary ? RGB(25, 75, 145) : white;
    fill(item->hDC, item->rcItem, white);
    round_box(item->hDC, item->rcItem, background, border, 9);
    label(item->hDC, text, button_font, foreground, item->rcItem, DT_CENTER);
    if (item->itemState & ODS_FOCUS) {
        RECT focus = item->rcItem;
        InflateRect(&focus, -px(5), -px(5));
        DrawFocusRect(item->hDC, &focus);
    }
    return TRUE;
}

static HWND make_button(const wchar_t *text, int id)
{
    return CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 1, 1, app, (HMENU) (INT_PTR) id, GetModuleHandleW(NULL), NULL);
}

static void refresh_controls(void)
{
    BOOL idle = current_job == NO_JOB && !game_running;
    EnableWindow(install_button, idle && patch_state != TRANSLATION_UNKNOWN);
    EnableWindow(restore_button, idle && patch_state == TRANSLATION_INSTALLED);
    InvalidateRect(app, NULL, FALSE);
}

static DWORD WINAPI worker(void *parameter)
{
    enum Job job = (enum Job) (UINT_PTR) parameter;
    BOOL success = TRUE;
    if (job == INSTALL_PATCH || job == RESTORE_PATCH) success = translation_change(app, job == RESTORE_PATCH);
    int state = translation_state();
    PostMessageW(app, MESSAGE_FINISHED, success, state);
    return 0;
}

static void start_job(enum Job job)
{
    if (current_job != NO_JOB) return;
    current_job = job;
    feedback = NULL;
    refresh_controls();
    HANDLE thread = CreateThread(NULL, 0, worker, (void *) (UINT_PTR) job, 0, NULL);
    if (thread) CloseHandle(thread);
    else {
        current_job = NO_JOB;
        feedback = L"无法开始操作，请重新打开工具。";
        refresh_controls();
    }
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_PAINT:
        paint_form();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DRAWITEM:
        if (draw_button((const DRAWITEMSTRUCT *) lparam)) return TRUE;
        break;
    case WM_DPICHANGED:
        dpi = HIWORD(wparam);
        const RECT *recommended = (const RECT *) lparam;
        SetWindowPos(window, NULL, recommended->left, recommended->top, recommended->right - recommended->left,
            recommended->bottom - recommended->top, SWP_NOZORDER | SWP_NOACTIVATE);
        update_fonts();
        layout();
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_COMMAND:
        if (current_job != NO_JOB || HIWORD(wparam) != BN_CLICKED) return 0;
        if (translation_game_running()) {
            game_running = TRUE;
            refresh_controls();
            return 0;
        }
        switch (LOWORD(wparam)) {
        case ID_INSTALL:
            if (patch_state != TRANSLATION_UNKNOWN) start_job(INSTALL_PATCH);
            break;
        case ID_RESTORE:
            if (patch_state == TRANSLATION_INSTALLED &&
                MessageBoxW(window, L"要还原原版游戏资源吗？", app_title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) start_job(RESTORE_PATCH);
            break;
        }
        return 0;
    case MESSAGE_FINISHED: {
        enum Job finished = current_job;
        current_job = NO_JOB;
        game_running = translation_game_running();
        patch_state = (int) lparam;
        if (finished == INSTALL_PATCH && wparam) feedback = L"汉化已应用。游戏使用英语语言选项时显示中文。";
        if (finished == RESTORE_PATCH && wparam) feedback = L"已还原原版游戏资源。";
        refresh_controls();
        return 0;
    }
    case WM_TIMER:
        if (current_job == NO_JOB) {
            BOOL running = translation_game_running();
            if (running != game_running) {
                game_running = running;
                if (!running && patch_state == TRANSLATION_UNKNOWN) start_job(CHECK_PATCH);
                else refresh_controls();
            }
        }
        return 0;
    case WM_CLOSE:
        if (current_job != NO_JOB) return 0;
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        KillTimer(window, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static BOOL open_form(void)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.hIcon = LoadIconW(NULL, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"SkyDriftToolWindow";
    if (!RegisterClassW(&wc)) return FALSE;
    typedef UINT (WINAPI *DpiForSystem)(void);
    DpiForSystem current_dpi = (DpiForSystem) GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem");
    if (current_dpi) dpi = current_dpi();
    const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD ext = WS_EX_CONTROLPARENT;
    RECT outer = { 0, 0, px(CLIENT_WIDTH), px(CLIENT_HEIGHT) };
    AdjustWindowRectEx(&outer, style, FALSE, ext);
    POINT cursor;
    GetCursorPos(&cursor);
    MONITORINFO monitor = { sizeof(monitor) };
    if (!GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor)) return FALSE;
    int width = outer.right - outer.left, height = outer.bottom - outer.top;
    int left = monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2;
    int top = monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2;
    app = CreateWindowExW(ext, wc.lpszClassName, app_title, style, left, top, width, height, NULL, NULL, wc.hInstance, NULL);
    if (!app) return FALSE;
    install_button = make_button(L"安装汉化", ID_INSTALL);
    restore_button = make_button(L"还原原版", ID_RESTORE);
    if (!install_button || !restore_button) {
        DestroyWindow(app);
        return FALSE;
    }
    update_fonts();
    layout();
    game_running = translation_game_running();
    ShowWindow(app, SW_SHOW);
    SetTimer(app, 1, 1500, NULL);
    start_job(CHECK_PATCH);
    return TRUE;
}

static HANDLE instance_lock(void)
{
    wchar_t path[1024], key[64];
    DWORD length = GetModuleFileNameW(NULL, path, sizeof(path) / sizeof(path[0]));
    if (length == 0 || length >= sizeof(path) / sizeof(path[0])) return NULL;
    wchar_t *end = wcsrchr(path, L'\\');
    if (!end) return NULL;
    *end = 0;
    CharLowerBuffW(path, (DWORD) wcslen(path));
    DWORD id = 2166136261u;
    for (const wchar_t *current = path; *current; current++) id = (id ^ *current) * 16777619u;
    wsprintfW(key, L"Local\\SkyDriftTool-%08lX", id);
    HANDLE lock = CreateMutexW(NULL, FALSE, key);
    if (lock && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(lock);
        return NULL;
    }
    return lock;
}

void WINAPI patch_entry(void)
{
    const wchar_t *args = GetCommandLineW();
    if (*args == L'"') {
        args++;
        while (*args && *args != L'"') args++;
        if (*args) args++;
    } else while (*args && *args != L' ' && *args != L'\t') args++;
    while (*args == L' ' || *args == L'\t') args++;
    int command_status = translation_command(args);
    if (command_status >= 0) ExitProcess((UINT) command_status);

    typedef BOOL (WINAPI *SetDpiContext)(HANDLE);
    SetDpiContext set_dpi = (SetDpiContext) GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!set_dpi || !set_dpi((HANDLE) (INT_PTR) -4)) SetProcessDPIAware();
    if (!translation_game_present()) {
        MessageBoxW(NULL, L"请将 SkyDrift-Tool.exe 放到 SkyDrift.exe 旁边，再双击运行。", app_title, MB_OK | MB_ICONINFORMATION);
        ExitProcess(2);
    }
    HANDLE lock = instance_lock();
    if (!lock) {
        MessageBoxW(NULL, L"请先关闭这个游戏目录中已打开的工具窗口。", app_title, MB_OK | MB_ICONINFORMATION);
        ExitProcess(2);
    }
    if (!open_form()) {
        MessageBoxW(NULL, L"无法打开工具窗口。", app_title, MB_OK | MB_ICONERROR);
        ExitProcess(3);
    }
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(app, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    CloseHandle(lock);
    ExitProcess(0);
}
